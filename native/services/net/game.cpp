// SPDX-License-Identifier: MIT
// gate: binder net (the game's connections: player records, the login failure, the session kick; kiln.net's peers and
// its kick and admission actions, owned by the calling service; DESIGN 8.1 G1b)
// kiln.net game access (docs/re/network.md). Each __try function keeps only plain data in its frame.
#include "game.h"

#include <windows.h>

#include <cstring>

#include "game_functions/net.g.h"

namespace knet {

namespace gf = kiln::gate::functions;

Layout L;
Ready R;

namespace {

KilnOwner g_game_owner = 0;

bool valid_ptr(uintptr_t p) { return p >= 0x10000 && p < 0x00007FFFFFFFFFFFull; }

}  // namespace

void set_owner(uint64_t owner) { g_game_owner = owner; }

bool read_mem(uintptr_t address, void* out, size_t n) {
    if (!valid_ptr(address) || address > UINTPTR_MAX - n) return false;
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(address), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool read_packet_pool(uintptr_t gs, PacketPool* out) {
    if (!valid_ptr(gs) || L.gs_session < 0 || L.session_provider < 0 || L.provider_online < 0 || L.online_pool < 0 ||
        L.pool_used < 0 || L.pool_peak < 0 || L.pool_allocs < 0 || L.pool_capacity < 0 || L.pool_stride < 0)
        return false;
    uintptr_t session = 0, provider = 0, online = 0;
    if (!read_mem(gs + static_cast<uintptr_t>(L.gs_session), &session, 8) || !valid_ptr(session) ||
        !read_mem(session + static_cast<uintptr_t>(L.session_provider), &provider, 8) || !valid_ptr(provider) ||
        !read_mem(provider + static_cast<uintptr_t>(L.provider_online), &online, 8) || !valid_ptr(online))
        return false;
    const uintptr_t pool = online + static_cast<uintptr_t>(L.online_pool);
    PacketPool p{};
    if (!read_mem(pool + static_cast<uintptr_t>(L.pool_used), &p.used, 4) ||
        !read_mem(pool + static_cast<uintptr_t>(L.pool_peak), &p.peak, 4) ||
        !read_mem(pool + static_cast<uintptr_t>(L.pool_allocs), &p.allocs, 8) ||
        !read_mem(pool + static_cast<uintptr_t>(L.pool_capacity), &p.capacity, 4) ||
        !read_mem(pool + static_cast<uintptr_t>(L.pool_stride), &p.stride, 4))
        return false;
    *out = p;
    return true;
}

int read_machine_slots(uintptr_t gs, MachineSlot* out, int capacity) {
    if (!valid_ptr(gs) || L.gs_machines < 0 || L.machine_count <= 0) return -1;
    const int n = static_cast<int>(L.machine_count) < capacity ? static_cast<int>(L.machine_count) : capacity;
    __try {
        for (int i = 0; i < n; ++i) {
            const uint8_t* s = reinterpret_cast<const uint8_t*>(gs + L.gs_machines + static_cast<uintptr_t>(i) * 8);
            out[i].peer = *reinterpret_cast<const uint32_t*>(s);
            out[i].flags = s[4];
        }
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

int read_records(uintptr_t gs, Record* out, int capacity) {
    if (!valid_ptr(gs) || L.gs_records < 0 || L.rec_stride <= 0 || L.rec_count <= 0 || L.rec_peer < 0 ||
        L.rec_state < 0 || L.rec_account < 0 || L.rec_name < 0 || L.rec_entity < 0)
        return -1;
    const int n = static_cast<int>(L.rec_count) < capacity ? static_cast<int>(L.rec_count) : capacity;
    __try {
        for (int i = 0; i < n; ++i) {
            const uint8_t* r = reinterpret_cast<const uint8_t*>(gs + L.gs_records + static_cast<uintptr_t>(i) * L.rec_stride);
            Record& o = out[i];
            o.slot = static_cast<uint32_t>(i);
            o.connection = *reinterpret_cast<const uint32_t*>(r);
            o.peer = *reinterpret_cast<const uint32_t*>(r + L.rec_peer);
            o.state = r[L.rec_state];
            o.entity = *reinterpret_cast<const uint32_t*>(r + L.rec_entity);
            o.account = *reinterpret_cast<const uint64_t*>(r + L.rec_account);
            o.name[0] = 0;
            const char* np = *reinterpret_cast<const char* const*>(r + L.rec_name);
            const uint64_t nl = *reinterpret_cast<const uint64_t*>(r + L.rec_name + 8);
            if (o.connection != 0 && np && valid_ptr(reinterpret_cast<uintptr_t>(np)) && nl > 0 && nl < 1024) {
                const size_t k = nl < sizeof(o.name) - 1 ? static_cast<size_t>(nl) : sizeof(o.name) - 1;
                std::memcpy(o.name, np, k);
                o.name[k] = 0;
            }
        }
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

uintptr_t server_socket(uintptr_t gs, uint32_t peer, uintptr_t* session) {
    if (!valid_ptr(gs) || peer == 0 || L.gs_sockets < 0 || L.sockets_machines < 0 || L.machine_stride <= 0 ||
        L.machine_sockets < 0 || L.channel < 0)
        return 0;
    __try {
        const uintptr_t set = *reinterpret_cast<const uintptr_t*>(gs + L.gs_sockets);
        if (!valid_ptr(set)) return 0;
        const uintptr_t table = *reinterpret_cast<const uintptr_t*>(set + L.sockets_machines);
        if (!valid_ptr(table)) return 0;
        const uintptr_t entry = table + static_cast<uintptr_t>(peer & 0x7F) * static_cast<uintptr_t>(L.machine_stride);
        if (*reinterpret_cast<const uint32_t*>(entry) != peer) return 0;
        const uintptr_t sockets = *reinterpret_cast<const uintptr_t*>(entry + L.machine_sockets);
        const uint64_t count = *reinterpret_cast<const uint64_t*>(entry + L.machine_sockets + 8);
        if (!valid_ptr(sockets) || count <= static_cast<uint64_t>(L.channel) || count > 64) return 0;
        const uintptr_t socket = reinterpret_cast<const uintptr_t*>(sockets)[L.channel];
        if (!valid_ptr(socket)) return 0;
        if (session) *session = *reinterpret_cast<const uintptr_t*>(set);
        return socket;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

uintptr_t client_socket(uintptr_t gc, uintptr_t* session, uintptr_t* socket_set) {
    if (!valid_ptr(gc) || L.gc_sockets < 0 || L.client_server_sockets < 0 || L.channel < 0) return 0;
    __try {
        const uintptr_t set = *reinterpret_cast<const uintptr_t*>(gc + L.gc_sockets);
        if (socket_set) *socket_set = set;
        if (!valid_ptr(set)) return 0;
        const uintptr_t sockets = *reinterpret_cast<const uintptr_t*>(set + L.client_server_sockets);
        if (!valid_ptr(sockets)) return 0;
        const uintptr_t socket = reinterpret_cast<const uintptr_t*>(sockets)[L.channel];
        if (!valid_ptr(socket)) return 0;
        if (session) *session = *reinterpret_cast<const uintptr_t*>(set);
        return socket;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

// The game's message calls for session_io.cpp, one structured-exception guard each: a fault in one call is that call's
// failure, so the pairing rules there hold (every read freed, every allocation committed or aborted).
namespace {

bool g_read(uintptr_t session, uintptr_t socket, ReadRes* out) {
    return gf::net::sessionRead::call(g_game_owner, out, reinterpret_cast<void*>(session), reinterpret_cast<void*>(socket)).ok();
}

bool g_release(uintptr_t session, uint64_t* handle) {
    return gf::net::sessionFree::call(g_game_owner, reinterpret_cast<void*>(session), handle).ok();
}

bool g_alloc(uintptr_t session, uintptr_t socket, const AllocSpec* spec, AllocRes* out) {
    return gf::net::sessionAlloc::call(g_game_owner, out, reinterpret_cast<void*>(session), reinterpret_cast<void*>(socket), spec).ok();
}

bool g_commit(uintptr_t session, uint64_t* handle) {
    return gf::net::sessionCommit::call(g_game_owner, reinterpret_cast<void*>(session), handle).ok();
}

bool g_abort(uintptr_t session, uint64_t* handle) {
    return gf::net::sessionAbort::call(g_game_owner, reinterpret_cast<void*>(session), handle).ok();
}

bool g_copy(uint8_t* to, const uint8_t* from, size_t n, size_t pad) {
    __try {
        std::memcpy(to, from, n);
        if (pad) std::memset(to + n, 0, pad);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool g_deliver(FrameSink sink, const uint8_t* data, uint64_t size, void* user) {
    __try {
        sink(data, size, user);  // the sinks catch their own C++ exceptions; this catches hardware faults
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

const SessionCalls kGame{&g_read, &g_release, &g_alloc, &g_commit, &g_abort, &g_copy, &g_deliver};

}  // namespace

int drain(uintptr_t session, uintptr_t socket, FrameSink sink, void* user) {
    if (!valid_ptr(session) || !valid_ptr(socket) || !R.session_io) return -1;
    return drain_messages(kGame, session, socket, sink, user);
}

uintptr_t take_at_read(uintptr_t session, uintptr_t socket, bool kiln_channel, FrameSink sink, void* user, int* taken) {
    if (taken) *taken = 0;
    // Kiln can't read here: the game's read goes on as before (and frees what it finds, as it always did)
    if (!kiln_channel || !valid_ptr(session) || !valid_ptr(socket) || !R.session_io) return socket;
    return take_at_game_read(kGame, session, socket, true, sink, user, taken);
}

uint32_t send(uintptr_t session, uintptr_t socket, const uint8_t* data, uint32_t len, uint64_t* capacity) {
    if (!valid_ptr(session) || !valid_ptr(socket) || !R.session_io) return 0xFF;
    return send_message(kGame, session, socket, data, len, capacity);
}

bool login_failure(uintptr_t gs, uint32_t peer, uint8_t reason) {
    if (!valid_ptr(gs) || !R.login_result || peer == 0) return false;
    return gf::net::sendLoginResult::call(g_game_owner, reinterpret_cast<void*>(gs), peer, reason).ok();
}

bool session_kick(uintptr_t gs, uint32_t machine) {
    if (!valid_ptr(gs) || !R.session_kick || L.gs_session < 0) return false;
    uintptr_t session = 0;
    if (!read_mem(gs + static_cast<uintptr_t>(L.gs_session), &session, sizeof session) || !valid_ptr(session)) return false;
    // ban 0: nothing goes on the server's ban list
    return gf::net::sessionKickMachine::call(g_game_owner, reinterpret_cast<void*>(session), machine, 0).ok();
}

bool machine_login(uintptr_t gs, uint32_t peer, uint8_t type, int32_t below_priority) {
    if (!valid_ptr(gs) || peer == 0) return false;
    // The game reads the message's first byte only (0x7af4e0: "movzx ecx, byte ptr [r8]"; r8 is then overwritten).
    uint8_t message[16] = {type};
    return gf::net::machineLogin::call_downstream(g_game_owner, below_priority, reinterpret_cast<void*>(gs), peer, message).ok();
}

namespace {
// The engine's hash map (docs/re/spawn.md): +0x08 occupancy bits, +0x10 capacity, +0x28 keys, +0x40 values. The value of
// `id`, 0 if it has none. Runs inside the caller's guard.
uintptr_t map_find(uintptr_t map, uint32_t id) {
    const uint64_t cap = *reinterpret_cast<const uint64_t*>(map + 0x10);
    if (cap == 0 || (cap & (cap - 1)) != 0) return 0;
    const uint64_t* bits = *reinterpret_cast<uint64_t* const*>(map + 0x08);
    const uint32_t* keys = *reinterpret_cast<uint32_t* const*>(map + 0x28);
    const uintptr_t* values = *reinterpret_cast<uintptr_t* const*>(map + 0x40);
    uint32_t x = ((id >> 16) ^ id) * 0x45d9f3bu;
    x = ((x >> 16) ^ x) * 0x45d9f3bu;
    // 64-bit like the game (0x650c50: "shr rax, 0x10; xor rax, rcx"): the high half shifted in is zero.
    uint64_t i = ((static_cast<uint64_t>(x) >> 16) ^ x) & (cap - 1);
    for (uint64_t probes = 0; probes < cap; ++probes) {
        if (!((bits[i >> 6] >> (i & 63)) & 1)) return 0;
        if (keys[i] == id) return values[i];
        i = (i + 1) & (cap - 1);
    }
    return 0;
}
}  // namespace

bool entity_template(uintptr_t storage, uint32_t id, uint8_t guid[16], uint32_t* parent) {
    if (!valid_ptr(storage) || L.entity_map < 0 || L.entity_map_cap != L.entity_map + 0x10 || L.entity_records != L.entity_map + 0x40 ||
        L.rec_template < 0 || L.rec_parent < 0 || L.rec_id < 0 || id == 0)
        return false;
    __try {
        const uintptr_t rec = map_find(storage + static_cast<uintptr_t>(L.entity_map), id);
        if (!rec || *reinterpret_cast<const uint32_t*>(rec + L.rec_id) != id) return false;
        const uintptr_t ti = *reinterpret_cast<const uintptr_t*>(rec + L.rec_template);
        if (!ti) return false;
        std::memcpy(guid, reinterpret_cast<const void*>(ti), 16);  // TemplateInfo starts with its GUID
        *parent = *reinterpret_cast<const uint32_t*>(rec + L.rec_parent);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uintptr_t player_entity_state(uintptr_t player, uint32_t id, uint8_t* flags) {
    if (!valid_ptr(player) || L.player_state_map < 0 || id == 0) return 0;
    __try {
        const uintptr_t state = map_find(player + static_cast<uintptr_t>(L.player_state_map), id);
        if (state) *flags = *reinterpret_cast<const uint8_t*>(state + 1);
        return state;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

}  // namespace knet
