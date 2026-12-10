// SPDX-License-Identifier: MIT
// gate: binder event (kiln.repl: event:ReplMessage hook answers through the Gate's event writer; filters and tracking are behaviour hooks, D7)
// gate: raw-function jump targets repl/ServerMachineFree, repl/ServerPlayerFree, repl/ClientMachineFree, repl/ClientPlayerFree for receive message drop
// kiln.repl.net's message hooks and inject (kiln_repl.h message_hook / message_inject; the dossier's chapter 15 §4 M4
// "Receive", "Send", "Inject"; DESIGN slice C2). The plain logic is msgcore.h (host-tested); this file is the glue:
//   receive  mid hooks (kiln.hooks mid2) at the receive loops' dispatch sites, where rax holds the game channel: the
//            server's machine and player loops (a dedicated server; the same sites in a hosting client's own server
//            loop) and the client's two loops. The chain may PASS, DROP (rip := the loop's free site, the game's own
//            default case) or REWRITE in place (new size <= the old one, written back to the read result).
//   send     raw detours on the session's SessionAlloc (records the buffer and its socket: kind +0, composed channel +4,
//            peer index +8) and SessionCommit (the final bytes): PASS, REWRITE in place (size <= the old one) or DROP
//            (SessionAbort instead of the commit). The game's sends of channels 4/5 (job threads) and Kiln's channel 12
//            are never hooked.
//   inject   SessionAlloc + copy + SessionCommit on the machine socket of a server peer for the schema channels that
//            socket carries (1, 15, 19, 20). Player-socket channels such as 21 are outside the injection API.
// Handlers run where the game runs the loop: the server's tick thread (a hosted world: its server thread) and the
// client's main thread. A handler fault is a pass: the message goes on as it was, the hook is flagged, removed at the
// next Pre and logged once. The hooks are in only while a hook for that direction exists.
#include <windows.h>

#include <cstring>
#include <mutex>
#include <new>

#include "../../core/src/hooks_protect_internal.h"
#include "game_functions/net.g.h"
#include "msgcore.h"
#include "repl.h"

namespace repl {
namespace gf = kiln::gate::functions;
bool (*t_read_site)(uintptr_t, void*, size_t) = nullptr;
namespace {

constexpr uint32_t kMaxHooks = 64;
msg::HookEntry g_hooks[kMaxHooks];
uint64_t g_serial = 0;
std::mutex g_mu;  // registration (two threads in a hosted world)

const KilnHooksInternalApi* g_protect = nullptr;  // kiln.internal.hooks: the byte past each dispatch site (guard_site)
// resolved; a side's receive also goes off for the process when its sites cannot take a 5-byte jump (apply_hooks, under
// g_mu; t_message_hook and messages_caps read them on any world thread)
std::atomic<bool> g_recv_server{false}, g_recv_client{false};
bool g_send = false, g_inject = false;
msg::RxSite g_sites[4];   // server machine, server player, client machine, client player
uintptr_t g_site_at[4] = {};
struct MessageSubs {
    gf::Subscription mid[4];
    gf::Subscription alloc;
    gf::Subscription commit;
};
MessageSubs& msg_subs() {
    static auto* s = new MessageSubs;
    return *s;
}
bool g_mid_in[4] = {};
enum Guard : uint8_t { kGuardUntried = 0, kGuardOn, kGuardOff };
Guard g_guard[4] = {};

// ---- send: SessionAlloc / SessionCommit / SessionAbort ----
struct AllocRes {
    uint8_t status;
    uint8_t pad[7];
    uint64_t handle;
    uint64_t h1, h2;
    uint32_t size;
    uint32_t pad2;
    uint8_t* data;
    uint64_t capacity;
};
static_assert(sizeof(AllocRes) == 0x38 && offsetof(AllocRes, handle) == 8 && offsetof(AllocRes, size) == 0x20);
struct AllocSpec {
    uint64_t min_size, max_size;
    uint8_t explicit_size;
    uint8_t pad[7];
};
bool g_send_in = false;
int64_t c_channel = -1, c_gs_sockets = -1, c_sockets_machines = -1, c_machine_stride = -1, c_machine_sockets = -1;
int64_t c_rx_gs_register = -1, c_gs_records = -1, c_rec_stride = -1, c_rec_count = -1, c_rec_peer = -1;
bool g_player_peers = false;

// GameServer's socket set points to the player table (docs/re/network.md, ServerReceive's player loop). Each entry starts
// with its full player handle and points to Socket*[25], indexed by game channel. Since 0.2.0-dev.32.16 the table's layout is
// the build's, captured where that loop finds a player's sockets (@repl/ServerReceiveFn.players: and slot mask; shl stride;
// add [set+table]; mov [entry+sockets]): table +0x10, entries 1 << 5 apart, sockets +0x10, slot mask 0x3f on every build so
// far. Without them the player peers alone are unknown (g_player_peers), nothing else.
int64_t c_players_table = -1, c_players_shift = -1, c_players_sockets = -1, c_players_mask = -1;

// These table reads run under the caller's SEH guard, on the server tick thread.
uintptr_t player_entry(uintptr_t set, uint32_t slot) {
    const auto table = *reinterpret_cast<const uintptr_t*>(set + static_cast<uintptr_t>(c_players_table));
    return table ? table + (static_cast<uintptr_t>(slot) << c_players_shift) : 0;
}

uint32_t player_peer(uintptr_t gs, uintptr_t set, uint32_t slot, uint32_t player) {
    if (!player || (player & static_cast<uint32_t>(c_players_mask)) != slot) return 0;
    const uintptr_t record = gs + c_gs_records + slot * c_rec_stride;
    if (*reinterpret_cast<const uint32_t*>(record) != player) return 0;  // a slot may have been reused
    const auto peer = *reinterpret_cast<const uint32_t*>(record + c_rec_peer);
    const auto machines = *reinterpret_cast<const uintptr_t*>(set + c_sockets_machines);
    if (!peer || !machines) return 0;
    const uintptr_t machine = machines + (peer & 0x7f) * c_machine_stride;
    return *reinterpret_cast<const uint32_t*>(machine) == peer ? peer : 0;
}

uint32_t receive_player_peer(const KilnRegisters* r, uint32_t player) {
    const uintptr_t gs = c_rx_gs_register == 13 ? r->r13 : c_rx_gs_register == 15 ? r->r15 : 0;
    const uint32_t slot = player & static_cast<uint32_t>(c_players_mask);
    if (!g_player_peers || !gs || !player || slot >= c_rec_count) return 0;
    __try {
        const auto set = *reinterpret_cast<const uintptr_t*>(gs + c_gs_sockets);
        if (!set) return 0;
        const uintptr_t entry = player_entry(set, slot);
        if (!entry || *reinterpret_cast<const uint32_t*>(entry) != player) return 0;
        return player_peer(gs, set, slot, player);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

uint32_t send_player_peer(uintptr_t session, uintptr_t socket, uint32_t channel, uint32_t slot) {
    const uintptr_t gs = g_gs.load(std::memory_order_relaxed);
    if (!g_player_peers || !gs || !session || slot >= c_rec_count) return 0;
    __try {
        const auto set = *reinterpret_cast<const uintptr_t*>(gs + c_gs_sockets);
        if (!set || *reinterpret_cast<const uintptr_t*>(set) != session) return 0;
        const uintptr_t entry = player_entry(set, slot);
        if (!entry) return 0;
        const auto sockets = *reinterpret_cast<const uintptr_t* const*>(entry + static_cast<uintptr_t>(c_players_sockets));
        if (!sockets || sockets[channel] != socket) return 0;
        return player_peer(gs, set, slot, *reinterpret_cast<const uint32_t*>(entry));
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// The open allocations of this thread (review should 6): only successful ones, matched by result address and buffer, the
// oldest overwritten when full, so a refused or aborted allocation never stops the recording or tags another message.
thread_local msg::OpenAllocs t_open;
// A scratch per nesting depth (review should 5): a receive handler that injects runs the send chain inside the receive
// chain; one shared scratch let the inner chain overwrite the outer handler's rewrite. Made at a thread's first message.
thread_local msg::ScratchStack* t_stack = nullptr;
uint8_t* scratch_push() {
    if (!t_stack) t_stack = new (std::nothrow) msg::ScratchStack;
    return t_stack ? t_stack->push() : nullptr;
}
void scratch_pop() {
    if (t_stack) t_stack->pop();
}
struct ScratchGuard {
    uint8_t* buf;
    ScratchGuard() noexcept : buf(scratch_push()) {}
    ~ScratchGuard() noexcept {
        if (buf) scratch_pop();
    }
    ScratchGuard(const ScratchGuard&) = delete;
    ScratchGuard& operator=(const ScratchGuard&) = delete;
};

uint8_t side_here() {
    uint8_t s = 0;
    if (g_api->on_tick_thread()) s |= msg::kSideServer;
    if (side() == KILN_SIDE_CLIENT && g_api->on_world_thread(KILN_WORLD_CLIENT)) s |= msg::kSideClient;
    return s;
}

bool any_hook(uint32_t dir, uint8_t side_mask) {
    for (auto& h : g_hooks)
        if (h.handle.load(std::memory_order_acquire) && !h.removed.load(std::memory_order_relaxed) && (h.directions & dir) &&
            (h.side & side_mask))
            return true;
    return false;
}

std::atomic<uint32_t> g_refused_rewrites{0};  // bit per channel: logged once
void refused_rewrite(uint32_t channel) {
    if (channel < 32 && !(g_refused_rewrites.fetch_or(1u << channel) & (1u << channel)))
        logf(KILN_LOG_WARN, "repl: a send hook's rewrite on channel %u was refused: it does not decode as the channel's message "
             "(or the channel has no schema Kiln knows); the original was sent", channel);
}

void on_alloc_after(gf::net::sessionAlloc::AfterEvent& ev) {
    if (ev.cancelled()) return;
    auto* r = static_cast<AllocRes*>(ev.result());
    if (r) t_open.record(r, r->data, r->status, reinterpret_cast<uintptr_t>(ev.socket));
}

// The socket's game channel and peer (msgcore's layout notes: kind +0, composed channel +4, peer index +8).
bool socket_info(uintptr_t socket, uint32_t* channel, uint8_t* player, uint32_t* peer_index) {
    __try {
        const uint8_t kind = *reinterpret_cast<const uint8_t*>(socket);
        const uint32_t composed = *reinterpret_cast<const uint32_t*>(socket + 4);
        if (c_channel < 12 || composed < static_cast<uint32_t>(c_channel - 12)) return false;
        *channel = composed - static_cast<uint32_t>(c_channel - 12);
        *player = kind == msg::kPlayerSocket ? 1 : 0;
        *peer_index = *reinterpret_cast<const uint32_t*>(socket + 8);
        return *channel < 25;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void on_commit_before(gf::net::sessionCommit::BeforeEvent& ev) {
    const uintptr_t session = reinterpret_cast<uintptr_t>(ev.session);
    auto* handle = static_cast<uint64_t*>(ev.handle);
    AllocRes* res = handle ? reinterpret_cast<AllocRes*>(reinterpret_cast<uint8_t*>(handle) - offsetof(AllocRes, handle)) : nullptr;
    const uintptr_t socket = res ? t_open.take(res, res->data) : 0;
    uint32_t channel = 0, peer_index = 0;
    uint8_t player = 0;
    const uint8_t sides = socket ? side_here() : 0;
    if (sides && socket_info(socket, &channel, &player, &peer_index) && msg::hookable(channel) && res->data &&
        res->size && res->size <= msg::kMaxMessage) {
        // A machine socket names its machine as index + 16. A player socket names its player slot.
        uint32_t peer = 0;
        if (sides & msg::kSideServer)
            peer = player ? send_player_peer(session, socket, channel, peer_index)
                          : peer_of(peer_index >= 16 ? peer_index - 16 : peer_index, nullptr);
        msg::ChainResult cr{KILN_REPL_PASS, res->size, 0};  // too deep: the message goes on as it is
        {
            ScratchGuard original;
            if (original.buf) {
                ScratchGuard scratch;
                if (scratch.buf) {
                    std::memcpy(original.buf, res->data, res->size);
                    cr = msg::run_chain(g_hooks, kMaxHooks, sides, KILN_REPL_SEND, static_cast<uint8_t>(channel), peer, player, res->data, res->size,
                                        scratch.buf, msg::kMaxMessage);
                    // review should 7: rewritten bytes leave only when the game's own decoder takes them as the channel's message
                    // (a vanilla client decodes them with the same code); otherwise the original goes out
                    if (cr.action == KILN_REPL_REWRITE) {
                        const char* schema = msg::send_schema(channel, sides);
                        if (!schema || !schema_check(schema, res->data, cr.length)) {
                            std::memcpy(res->data, original.buf, res->size);
                            cr = msg::ChainResult{KILN_REPL_PASS, res->size, cr.calls};
                            refused_rewrite(channel);
                        }
                    }
                }
            }
        }
        if (cr.action == KILN_REPL_DROP) {
            gf::net::sessionAbort::call(g_owner, ev.session, ev.handle);  // the message is not sent
            ev.cancel();
            return;
        }
        if (cr.action == KILN_REPL_REWRITE) res->size = cr.length;
    }
}

// ---- receive: the dispatch sites ----
bool seh_rx_read(const KilnRegisters* r, const msg::RxSite& site, const uint8_t** data, uint64_t* size, uint32_t* peer) {
    __try {
        if (!msg::rx_read(r, site, data, size)) return false;
        *peer = msg::rx_peer_key(r, site);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void rx_dispatch(const msg::RxSite& site, uint32_t channel, void* frame_base, uintptr_t rdi_val, void* gs_r13,
                 void* gs_r15, void*& next_ip) {
    if (!msg::hookable(channel)) return;
    KilnRegisters r{};
    r.rax = channel;
    r.rbp = reinterpret_cast<uintptr_t>(frame_base);
    r.rdi = rdi_val;
    r.r13 = reinterpret_cast<uintptr_t>(gs_r13);
    r.r15 = reinterpret_cast<uintptr_t>(gs_r15);
    r.rip = reinterpret_cast<uintptr_t>(next_ip);
    const uint8_t side_mask = site.peer_kind == msg::kPeerServer ? msg::kSideClient : msg::kSideServer;
    const uint8_t* data = nullptr;
    uint64_t size = 0;
    uint32_t peer = 0;
    if (!seh_rx_read(&r, site, &data, &size, &peer)) return;
    if (site.peer_kind == msg::kPeerInEdi) peer = receive_player_peer(&r, peer);
    ScratchGuard scratch;
    if (!scratch.buf) return;  // too deep: the message goes on
    const msg::ChainResult cr = msg::run_chain(g_hooks, kMaxHooks, side_mask, KILN_REPL_RECEIVE, static_cast<uint8_t>(channel), peer,
                                               site.player, const_cast<uint8_t*>(data), static_cast<uint32_t>(size), scratch.buf,
                                               msg::kMaxMessage);
    if (cr.action == KILN_REPL_DROP) {
        msg::rx_drop(&r, site);
        next_ip = reinterpret_cast<void*>(r.rip);
    } else if (cr.action == KILN_REPL_REWRITE) {
        msg::rx_set_size(&r, site, cr.length);
    }
}

void on_srv_machine_rx(gf::net::serverReceive::tap_machineDispatch::ModifyEvent& ev) {
    rx_dispatch(g_sites[0], ev.channel, ev.frameBase, reinterpret_cast<uintptr_t>(ev.peerSlot), nullptr, nullptr, ev.nextIp);
}
void on_srv_player_rx(gf::net::serverReceive::tap_playerDispatch::ModifyEvent& ev) {
    rx_dispatch(g_sites[1], ev.channel, ev.frameBase, ev.playerIndex, ev.gameServerR13, ev.gameServerR15, ev.nextIp);
}
void on_cli_machine_rx(gf::net::clientReceive::tap_machineDispatch::ModifyEvent& ev) {
    rx_dispatch(g_sites[2], ev.channel, ev.frameBase, 0, nullptr, nullptr, ev.nextIp);
}
void on_cli_player_rx(gf::net::clientReceive::tap_playerDispatch::ModifyEvent& ev) {
    rx_dispatch(g_sites[3], ev.channel, ev.frameBase, 0, nullptr, nullptr, ev.nextIp);
}

// Before the first hook on site i: the byte kRxJumpRoom past it protected through kiln.internal.hooks, so kiln.hooks
// refuses a 14-byte jump there (no memory near the game) before it writes a byte. A jump that landed could not be taken
// out again: kiln.hooks keeps every detour it wrote, a revoke only leaves the trampoline. A 5-byte jump covers the site's
// first mov (7 or 8 bytes) and never reaches the byte. The guard must succeed before attempting the irreversible install.
void guard_site(int i, const char* label) {
    if (g_guard[i] != kGuardUntried) return;
    g_guard[i] = kGuardOff;
    if (!g_protect) return;
    static const char reason[] = "kiln.repl: the jmp rcx of a message receive dispatch site and the case after it (a 14-byte "
                                 "jump at the site would cover them)";
    const KilnCodeRange r{g_site_at[i] + msg::kRxJumpRoom, 1};
    const KilnResult rc = g_protect->protect_code_ranges(g_owner, &r, 1, KilnStr{reason, sizeof reason - 1});
    g_guard[i] = rc == KILN_OK ? kGuardOn : kGuardOff;
    if (rc != KILN_OK)
        logf(KILN_LOG_INFO, "repl: %s: the code after the site could not be protected (result %d); the receive hook will not be installed", label, static_cast<int>(rc));
}

// The first bytes at a dispatch site after kiln.hooks wrote its jump (game code: read inside a guard).
bool site_jump_ok(uintptr_t site) {
    uint8_t head[6] = {};
    if (t_read_site) return t_read_site(site, head, sizeof head) && msg::rx_jump_ok(head);
    __try {
        std::memcpy(head, reinterpret_cast<const void*>(site), sizeof head);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return msg::rx_jump_ok(head);
}

// Both sites of site i's side out, and that side's receive off for the process.
void refuse_side(int i) {
    auto& subs = msg_subs();
    const int first = i < 2 ? 0 : 2;
    for (int k = first; k < first + 2; ++k)
        if (g_mid_in[k]) {
            subs.mid[k].reset();
            g_mid_in[k] = false;
        }
    (i < 2 ? g_recv_server : g_recv_client) = false;
}

bool receive_on(uint8_t sides) {
    return ((sides & msg::kSideServer) && g_recv_server) || ((sides & msg::kSideClient) && g_recv_client);
}

gf::Subscription subscribe_rx_site(int i, const char* label) {
    switch (i) {
    case 0: return gf::net::serverReceive::tap_machineDispatch::modify<&on_srv_machine_rx>(g_owner, -100, 0, label);
    case 1: return gf::net::serverReceive::tap_playerDispatch::modify<&on_srv_player_rx>(g_owner, -100, 0, label);
    case 2: return gf::net::clientReceive::tap_machineDispatch::modify<&on_cli_machine_rx>(g_owner, -100, 0, label);
    case 3: return gf::net::clientReceive::tap_playerDispatch::modify<&on_cli_player_rx>(g_owner, -100, 0, label);
    default: return gf::Subscription{};
    }
}

void apply_hooks() {
    auto& subs = msg_subs();
    // receive: the sites of a side are in while a receive hook of that side exists
    const bool want_server = any_hook(KILN_REPL_RECEIVE, msg::kSideServer), want_client = any_hook(KILN_REPL_RECEIVE, msg::kSideClient);
    for (int i = 0; i < 4; ++i) {
        const bool want = g_site_at[i] && (i < 2 ? want_server && g_recv_server : want_client && g_recv_client);
        if (want && !g_mid_in[i] && gf::bound()) {
            static const char* labels[4] = {"repl/messages server machine", "repl/messages server player", "repl/messages client machine",
                                            "repl/messages client player"};
            guard_site(i, labels[i]);
            if (g_guard[i] != kGuardOn) {
                refuse_side(i);
                logf(KILN_LOG_WARN, "repl: %s: dispatch guard unavailable; message receive hooks on this side are off", labels[i]);
                continue;
            }
            subs.mid[i] = subscribe_rx_site(i, labels[i]);
            const KilnResult rc = subs.mid[i].status();
            g_mid_in[i] = subs.mid[i].ok();
            const char* side_name = i < 2 ? "server" : "client";
            if (!g_mid_in[i]) {
                // kiln.hooks refused it over the protected byte (a 14-byte jump: no memory near the game) or for a
                // reason of its own; nothing was written. That side's receive hooks go out and stay out.
                refuse_side(i);
                logf(KILN_LOG_WARN, "repl: %s hook refused by kiln.hooks (result %d), nothing written: without memory near "
                                    "the game its jump would cover the next case; %s message receive hooks are off",
                     labels[i], static_cast<int>(rc), side_name);
                continue;  // the side's other site: no longer wanted
            }
            if (g_mid_in[i] && !site_jump_ok(g_site_at[i])) {
                refuse_side(i);
                logf(KILN_LOG_WARN, "repl: %s: unexpected dispatch bytes after protected install; %s receive hooks are off",
                     labels[i], side_name);
                continue;
            }
            logf(g_mid_in[i] ? KILN_LOG_INFO : KILN_LOG_WARN, "repl: %s hook %s", labels[i], g_mid_in[i] ? "installed" : "refused by kiln.hooks");
        } else if (!want && g_mid_in[i]) {
            subs.mid[i].reset();
            g_mid_in[i] = false;
        }
    }
    // send: install consumer (commit) before producer (alloc), and remove producer before consumer
    const bool want_send = g_send && any_hook(KILN_REPL_SEND, msg::kSideServer | msg::kSideClient);
    if (want_send && !g_send_in) {
        subs.commit = gf::net::sessionCommit::before<&on_commit_before>(g_owner, 0, 0, "repl/messages SessionCommit");
        subs.alloc = subs.commit.ok() ? gf::net::sessionAlloc::after<&on_alloc_after>(g_owner, 0, 0, "repl/messages SessionAlloc")
                                      : gf::Subscription{};
        g_send_in = subs.alloc.ok() && subs.commit.ok();
        if (!g_send_in) {
            subs.alloc.reset();
            subs.commit.reset();
        }
        logf(g_send_in ? KILN_LOG_INFO : KILN_LOG_WARN, "repl: message send hooks %s", g_send_in ? "installed (session alloc, commit)" : "could not be installed");
    } else if (!want_send && g_send_in) {
        subs.alloc.reset();
        subs.commit.reset();
        g_send_in = false;
        logf(KILN_LOG_INFO, "repl: message send hooks removed (no send hook)");
    }
}

uintptr_t machine_socket(uintptr_t gs, uint32_t peer, uint32_t channel, uintptr_t* session) {
    if (!gs || c_gs_sockets < 0 || c_sockets_machines < 0 || c_machine_stride <= 0 || c_machine_sockets < 0) return 0;
    __try {
        const uintptr_t set = *reinterpret_cast<const uintptr_t*>(gs + c_gs_sockets);
        if (!set) return 0;
        const uintptr_t table = *reinterpret_cast<const uintptr_t*>(set + c_sockets_machines);
        if (!table) return 0;
        const uintptr_t entry = table + static_cast<uintptr_t>(peer & 0x7f) * static_cast<uintptr_t>(c_machine_stride);
        if (*reinterpret_cast<const uint32_t*>(entry) != peer) return 0;
        const uintptr_t sockets = *reinterpret_cast<const uintptr_t*>(entry + c_machine_sockets);
        const uint64_t count = *reinterpret_cast<const uint64_t*>(entry + c_machine_sockets + 8);
        const int idx = msg::socket_index(channel, c_channel, count);
        if (!sockets || idx < 0) return 0;
        const uintptr_t socket = reinterpret_cast<const uintptr_t*>(sockets)[idx];
        if (!socket) return 0;
        *session = *reinterpret_cast<const uintptr_t*>(set);
        return socket;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

bool seh_send(uintptr_t session, uintptr_t socket, const void* data, uint32_t length, uint32_t* status) {
    __try {
        AllocRes res{};
        const AllocSpec spec{length, length, 1, {}};
        const auto ar = gf::net::sessionAlloc::call(g_owner, &res, reinterpret_cast<void*>(session),
                                                    reinterpret_cast<void*>(socket), &spec);
        if (!ar.ok()) {
            *status = ar.status == KILN_GF_ERR_FAULTED ? 0xfeu : 0xffu;
            return false;
        }
        auto* r = static_cast<AllocRes*>(ar.value);
        if (!r || r->status != 0 || !r->data) {  // refused: nothing to abort (review should 6)
            *status = r ? r->status : 0xffu;
            return false;
        }
        if (r->capacity < length) {  // given, but too small: give it back
            *status = 0xfdu;
            gf::net::sessionAbort::call(g_owner, reinterpret_cast<void*>(session), &r->handle);
            return false;
        }
        std::memcpy(r->data, data, length);
        r->size = length;
        const auto cr = gf::net::sessionCommit::call(g_owner, reinterpret_cast<void*>(session), &r->handle);
        if (!cr.ok()) {
            *status = cr.status == KILN_GF_ERR_FAULTED ? 0xfeu : 0xffu;
            return false;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *status = 0xfe;
        return false;
    }
}

}  // namespace

void messages_start() {
    gf::bind_from(g_api);
    auto sym = [](const char* name, uintptr_t* out) { return g_api->symbol(KilnStr{name, std::strlen(name)}, out) == KILN_OK; };
    auto cst = [](const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; };
    auto feat = [](const char* name) { return g_api->feature(KilnStr{name, std::strlen(name)}); };
    const auto* internal = static_cast<const KilnHooksInternalApi*>(
        g_api->service(KilnStr{KILN_HOOKS_INTERNAL_SERVICE, sizeof(KILN_HOOKS_INTERNAL_SERVICE) - 1}, KILN_HOOKS_INTERNAL_VERSION));
    g_protect = internal && internal->header.size >= offsetof(KilnHooksInternalApi, protect_code_ranges) + sizeof(internal->protect_code_ranges) &&
                        internal->protect_code_ranges
                    ? internal
                    : nullptr;
    for (auto& g : g_guard) g = kGuardUntried;
    const bool gf_ok = gf::bound() != nullptr;
    // server loops (a dedicated server, or a hosting client's own server)
    uintptr_t free_m = 0, free_p = 0;
    g_site_at[0] = gf::net::serverReceive::tap_machineDispatch::address();
    g_site_at[1] = gf::net::serverReceive::tap_playerDispatch::address();
    g_recv_server = gf_ok && feat("repl.messages.server") && gf::net::serverReceive::tap_machineDispatch::is_resolved() &&
                    gf::net::serverReceive::tap_playerDispatch::is_resolved() && g_site_at[0] && g_site_at[1] &&
                    sym("repl/ServerMachineFree", &free_m) && sym("repl/ServerPlayerFree", &free_p);
    if (g_recv_server) {
        g_sites[0] = msg::RxSite{-0x68, -0x60, free_m, 0, msg::kPeerAtRdi};
        g_sites[1] = msg::RxSite{-0x68, -0x60, free_p, 1, msg::kPeerInEdi};
    } else {
        g_site_at[0] = g_site_at[1] = 0;
    }
    if (side() == KILN_SIDE_CLIENT) {
        g_site_at[2] = gf::net::clientReceive::tap_machineDispatch::address();
        g_site_at[3] = gf::net::clientReceive::tap_playerDispatch::address();
        g_recv_client = gf_ok && feat("repl.messages.client") && gf::net::clientReceive::tap_machineDispatch::is_resolved() &&
                        gf::net::clientReceive::tap_playerDispatch::is_resolved() && g_site_at[2] && g_site_at[3] &&
                        sym("repl/ClientMachineFree", &free_m) && sym("repl/ClientPlayerFree", &free_p);
        if (g_recv_client) {
            g_sites[2] = msg::RxSite{-0x18, -0x10, free_m, 0, msg::kPeerServer};
            g_sites[3] = msg::RxSite{-0x18, -0x10, free_p, 1, msg::kPeerServer};
        } else {
            g_site_at[2] = g_site_at[3] = 0;
        }
    }
    g_send = gf_ok && gf::net::sessionAlloc::is_resolved() && gf::net::sessionCommit::is_resolved() &&
             gf::net::sessionAbort::is_resolved() && cst("net/channel", &c_channel);
    const bool socket_tables = cst("net/gs.sockets", &c_gs_sockets) && cst("net/sockets.machines", &c_sockets_machines) &&
                               cst("net/machine.stride", &c_machine_stride);
    g_inject = g_send && socket_tables && cst("net/machine.sockets", &c_machine_sockets);
    cst("net/after_sync.gs_register", &c_rx_gs_register);  // ServerReceive retains GameServer in r13 or r15 through dispatch
    // the player table as ServerReceive's player loop reads it (checked after the socket tables, so their reason stays first)
    const bool player_table = cst("repl/players.table", &c_players_table) && cst("repl/players.stride_shift", &c_players_shift) &&
                              cst("repl/players.sockets", &c_players_sockets) && cst("repl/players.slot_mask", &c_players_mask) &&
                              msg::player_table_ok(c_players_table, c_players_shift, c_players_sockets, c_players_mask);
    g_player_peers = socket_tables && c_gs_sockets >= 0 && c_sockets_machines >= 0 && c_machine_stride > 0 && player_table &&
                     cst("net/gs.records", &c_gs_records) && c_gs_records >= 0 && cst("net/rec.stride", &c_rec_stride) &&
                     cst("net/rec.count", &c_rec_count) && c_rec_count > 0 && c_rec_count <= c_players_mask + 1 &&
                     cst("net/rec.peer", &c_rec_peer) && c_rec_stride >= 8 && c_rec_peer >= 4 && c_rec_peer <= c_rec_stride - 4;
    if (socket_tables && !player_table)
        logf(KILN_LOG_WARN, "repl: ServerReceive's player table (repl/players.*) does not check out on this build: messages of "
                            "player sockets carry no peer (peer unknown); everything else is unchanged");
    logf(KILN_LOG_INFO, "repl: message hooks: receive %s/%s, send %s, inject %s (hooks go in while a hook exists)",
         g_recv_server ? "server on" : "server off", g_recv_client ? "client on" : "client off", g_send ? "on" : "off",
         g_inject ? "on" : "off");
}

uint32_t messages_caps() {
    return (g_send ? KILN_REPL_NET_CAP_MESSAGES_SEND : 0u) | ((g_recv_server || g_recv_client) ? KILN_REPL_NET_CAP_MESSAGES_RECEIVE : 0u);
}

void messages_pre() {
    // the server world's Pre and a client world's Pre (a joined client has no server world; a hosted world has both,
    // on two threads): one at a time with registration (review should 4)
    std::lock_guard lock(g_mu);
    const uint8_t here = side_here();
    bool changed = false;
    for (auto& h : g_hooks) {
        if (!h.handle.load(std::memory_order_acquire)) continue;
        if (h.faulted.load(std::memory_order_acquire) && !h.logged.exchange(true)) {
            char where[160];
            describe(h.fault_where.load(std::memory_order_relaxed), where, sizeof where);
            logf(KILN_LOG_WARN, "repl: message hook of owner 0x%llx on channel %u faulted at %s; removed",
                 static_cast<unsigned long long>(h.owner), h.channel, where);
            h.removed.store(true, std::memory_order_release);
        }
        // only the hook's own side frees it (recheck D): the other side's chain may be running it right now
        if (h.removed.load(std::memory_order_acquire) && msg::may_free(h.side, here)) {
            h.handle.store(0, std::memory_order_release);
            h.removed.store(false, std::memory_order_relaxed);
            h.faulted.store(false, std::memory_order_relaxed);
            h.logged.store(false, std::memory_order_relaxed);
            changed = true;
        }
    }
    if (changed) apply_hooks();
}

void messages_owner_retiring(KilnOwner owner) {
    for (auto& h : g_hooks)
        if (h.handle.load(std::memory_order_acquire) && h.owner == owner) h.removed.store(true, std::memory_order_release);
}

KilnResult messages_remove(KilnHandle h) {
    for (auto& e : g_hooks)
        if (h && e.handle.load(std::memory_order_acquire) == h) {
            e.removed.store(true, std::memory_order_release);  // never called again: the chain skips it at once
            return KILN_OK;
        }
    return KILN_ERR_NOT_FOUND;
}

KilnResult KILN_CALL t_message_hook(KilnOwner owner, uint8_t channel, uint32_t directions, KilnReplMessageFn fn, void* user,
                                    KilnHandle* out) {
    if (out) *out = 0;
    if (!fn || !out || !msg::hookable(channel) || !directions || (directions & ~(KILN_REPL_SEND | KILN_REPL_RECEIVE)))
        return KILN_ERR_INVALID_ARGUMENT;
    const uint8_t sides = side_here();
    if (!sides) return KILN_ERR_WRONG_THREAD;
    if ((directions & KILN_REPL_SEND) && !g_send) return KILN_ERR_UNAVAILABLE;
    if ((directions & KILN_REPL_RECEIVE) && !receive_on(sides)) return KILN_ERR_UNAVAILABLE;
    std::lock_guard lock(g_mu);
    for (auto& e : g_hooks) {
        if (e.handle.load(std::memory_order_relaxed)) continue;
        e.owner = owner;
        e.fn = fn;
        e.user = user;
        e.channel = channel;
        e.directions = static_cast<uint8_t>(directions);
        e.side = sides;
        e.removed.store(false, std::memory_order_relaxed);
        e.faulted.store(false, std::memory_order_relaxed);
        e.logged.store(false, std::memory_order_relaxed);
        e.fault_where.store(0, std::memory_order_relaxed);
        e.bad.store(0, std::memory_order_relaxed);
        const KilnHandle h = kMessageTag | (++g_serial & ~kTagMask);
        e.handle.store(h, std::memory_order_release);
        apply_hooks();
        if ((directions & KILN_REPL_RECEIVE) && !receive_on(sides)) {
            // its receive sites could not take a 5-byte jump just now: that direction is off here (freed at the next Pre)
            e.removed.store(true, std::memory_order_release);
            apply_hooks();
            return KILN_ERR_UNAVAILABLE;
        }
        *out = h;
        return KILN_OK;
    }
    return KILN_ERR_INVALID_ARGUMENT;  // 64 hooks
}

KilnResult KILN_CALL t_message_inject(uint32_t peer, uint8_t channel, const void* data, uint32_t length) {
    if (!g_inject) return KILN_ERR_UNAVAILABLE;
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    if (!peer || !data || !length || length > msg::kMaxMessage || !msg::injectable(channel)) return KILN_ERR_INVALID_ARGUMENT;
    if (msg::inject_socket(channel) != msg::kMachineSocket) return KILN_ERR_INVALID_ARGUMENT;
    // a connected game peer only: the machine whose slot holds it now (kiln.repl's per-Pre snapshot), never a lab fake,
    // never a dedicated server's machine 0 (itself)
    bool connected = false;
    for (uint32_t m = 0; m < KILN_REPL_MACHINES && !connected; ++m) {
        uint8_t flags = 0;
        connected = peer_of(m, &flags) == peer && !(flags & KILN_REPL_PEER_FAKE) && (m != 0 || (flags & KILN_REPL_PEER_LOCAL));
    }
    if (!connected) return KILN_ERR_NOT_FOUND;
    // review should 7: only bytes the game's own decoder takes as the channel's message (a vanilla client decodes them)
    const char* schema = msg::send_schema(channel, msg::kSideServer);
    if (!schema || !schema_check(schema, static_cast<const uint8_t*>(data), length)) {
        logf(KILN_LOG_WARN, "repl: inject on channel %u refused: the bytes do not decode as %s", channel, schema ? schema : "a known message");
        return KILN_ERR_INVALID_ARGUMENT;
    }
    uintptr_t session = 0;
    const uintptr_t socket = machine_socket(g_gs.load(std::memory_order_relaxed), peer, channel, &session);
    if (!socket || !session) return KILN_ERR_NOT_FOUND;  // not a connected peer (a lab fake has no session)
    uint32_t status = 0;
    if (!seh_send(session, socket, data, length, &status)) {
        logf(KILN_LOG_WARN, "repl: inject on channel %u to peer 0x%x: the session refused it (status %u)", channel, peer, status);
        return KILN_ERR_UNAVAILABLE;
    }
    return KILN_OK;
}

}  // namespace repl
