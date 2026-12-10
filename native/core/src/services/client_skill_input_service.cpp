// SPDX-License-Identifier: MIT
// gate: binder localPlayer (the game client's world session, local player, input writer and game input kiln.client
// reads and emits through the local player's own input path: the client-owned kind localPlayer,
// schema/registry/localPlayer.json; DESIGN 8.1 G15)
// kiln.client.skill_input v1 (abi/services/kiln_client_skill_input.h): the table, the live facts and the game. The rules
// are client_skill_input.cpp's (host-tested); this file gives them the game:
//  - the producer: kiln.client's observation of the local input writer (client_input.h; the link building input and game
//    input share, client/InputObserved), which hands each visit of the local player here (set_skill_consumer);
//  - the record's offsets: sigdb client.skill_input_sites' captures of the game's own stores (client-skill-input.json),
//    checked against the build's reflection (kiln.types) and the stamp's getter against client/WorldStepOf at the first
//    submit;
//  - a host's confirmation: the hosted server world's ServerConsumedPlayerInput.consumedUnlockSkillAction of the local
//    player, read with the game's GetComponent on the server world's own thread at its Pre while a request is open;
//  - a joined client's sign: the local player's replicated PlayerSkillsUi in the client world (the game's GetComponent,
//    inside the observation on the main thread);
//  - kiln.log: one line per request state, from the client world's Pre (the producer itself logs nothing).
// Nothing is hooked before the first submit of the process (the lazy producer, as building input's).
#include <atomic>
#include <cstring>
#include <string>

#include "../api.h"
#include "../gates.h"
#include "../guard.h"
#include "../image.h"
#include "../log.h"
#include "../registry.h"
#include "../sigdb.h"
#include "../tick.h"
#include "../worldinfo.h"
#include "client_gate_build.h"
#include "client_input.h"
#include "client_skill_input.h"
#include "game_functions/world.g.h"
#include "game_functions_host.h"
#include "kiln_game_enum.hpp"
#include "services/kiln_client_skill_input.h"
#include "services/kiln_ui.h"
#include "service.h"

namespace kiln {
namespace {

namespace si = skill_input;
namespace gf = gate::functions;

constexpr const char* kCap = "client.skill_input";
constexpr const char* kFeature = "client.skill_input_sites";

si::Sites g_sites{};
si::Layout g_layout{};  // the bound layout (the installer fills it; read by the producer's game reads and the server Pre)
std::atomic<bool> g_live{false};

bool get_component(uintptr_t world, uint32_t hash, uint32_t entity, uintptr_t* out) {
    const KilnGateFunctionsApi* gf_api = gate::game_functions::table();
    if (!gf_api || !world || !entity) return false;
    struct Slice {
        const void* ptr;
        uint64_t size;
    } s = {nullptr, 0};
    if (!gf::world::getComponent::call(gf_api, 0, &s, reinterpret_cast<void*>(world), hash, entity)) return false;
    *out = reinterpret_cast<uintptr_t>(s.ptr);
    return true;
}

bool is_remote() {
    KilnSessionInfo s{};
    s.size = sizeof s;
    return tick::session(&s) == KILN_OK && s.state == KILN_SESSION_REMOTE;
}

uint32_t live_client_session() {
    KilnSessionInfo s{};
    s.size = sizeof s;
    if (tick::session(&s) != KILN_OK) return 0;
    const bool in_game = s.state == KILN_SESSION_HOST || s.state == KILN_SESSION_REMOTE;
    return in_game && s.worlds[KILN_WORLD_CLIENT] ? s.sessions[KILN_WORLD_CLIENT] : 0;
}

// ---- the game, guarded ----
bool read(void*, void* dst, uintptr_t src, size_t n) { return src && guard::copy(dst, src, n); }
bool write(void*, uintptr_t dst, const void* src, size_t n) {
    return dst && guard::copy(reinterpret_cast<void*>(dst), reinterpret_cast<uintptr_t>(src), n);
}
// The local player's PlayerSkillsUi in the client world (main thread, inside the client frame).
bool skills(void*, uintptr_t world, KilnEntity entity, void* dst, size_t n) {
    uintptr_t c = 0;
    if (!world || !entity || !g_layout.skills_hash || n != g_layout.skills_size ||
        !get_component(world, g_layout.skills_hash, entity, &c) || !c)
        return false;
    return guard::copy(dst, c, n);
}
const KilnUiApi* g_ui = nullptr;  // immutable after the installer publishes g_live
bool ready(void*, uintptr_t world, KilnEntity entity) {
    KilnUiScreen screen{};
    screen.size = sizeof screen;
    if (!g_ui || !live_client_session() || world != worldinfo::world(KILN_WORLD_CLIENT) ||
        g_ui->screen(&screen) != KILN_OK || !screen.available || screen.ui_state != KILN_UI_STATE_PLAY ||
        screen.hud_screen != g_layout.hud_in_game)
        return false;
    uintptr_t actor = 0, teleport = 0;
    uint64_t state = 0;
    if (!get_component(world, g_layout.actor_hash, entity, &actor) || !actor ||
        !guard::copy(&state, actor + g_layout.actor_state, sizeof state) || (state & g_layout.blocked_states) ||
        !(state & g_layout.ready_state) ||
        !get_component(world, g_layout.teleport_hash, entity, &teleport) || teleport)
        return false;
    return true;
}
const si::Game kGame{&read, &write, &skills, nullptr, &ready};

// kiln.client's observation, for the local player only (client_input.cpp's visit).
void on_visit(uintptr_t record, uintptr_t, uintptr_t world, KilnEntity entity, uint32_t session, uint32_t step) {
    KilnSessionInfo s{};
    s.size = sizeof s;
    if (tick::session(&s) != KILN_OK || s.sessions[KILN_WORLD_CLIENT] != session ||
        s.worlds[KILN_WORLD_CLIENT] != world || (s.state != KILN_SESSION_HOST && s.state != KILN_SESSION_REMOTE))
        return;
    si::observe({record, world, entity, session, step, s.state == KILN_SESSION_HOST}, kGame);
}

// ---- a host's confirmation: the hosted server world's consumed version, on its own thread ----
bool g_consumed_logged = false;
void KILN_CALL on_server_pre(const KilnTickInfo*, void*) {
    if (!g_live.load(std::memory_order_acquire) || !g_layout.consumed_hash) return;
    KilnSessionInfo session{};
    session.size = sizeof session;
    if (tick::session(&session) != KILN_OK || session.state != KILN_SESSION_HOST ||
        !session.sessions[KILN_WORLD_CLIENT]) return;
    KilnEntity entity = 0;
    if (!si::wanted(&entity)) return;
    const uintptr_t world = worldinfo::world(KILN_WORLD_SERVER);
    uintptr_t c = 0;
    uint32_t version = 0;
    if (!world || !get_component(world, g_layout.consumed_hash, entity, &c) || !c ||
        !guard::copy(&version, c + g_layout.consumed_at, sizeof version)) {
        si::consumed_gone();
        if (!g_consumed_logged) {
            g_consumed_logged = true;
            KLOG_W("client.skill_input: the hosted world's ServerConsumedPlayerInput of entity %u could not be read: "
                   "queued requests never replace a nonzero action without its consumed version", entity);
        }
        return;
    }
    si::publish_consumed(entity, version, session.sessions[KILN_WORLD_CLIENT]);
}

// ---- kiln.log: each request's states, from the client world's Pre ----
const char* state_name(uint32_t s) {
    static const char* const n[] = {"unknown", "queued", "sent", "consumed", "applied", "delivered", "superseded", "timeout",
                                    "cancelled"};
    return s < sizeof n / sizeof *n ? n[s] : "?";
}
const char* op_name(uint32_t op) {
    return op == KILN_SKILL_INPUT_UNLOCK ? "unlock" : op == KILN_SKILL_INPUT_UNLEARN ? "unlearn" : "reset";
}
uint32_t g_logged_id = 0, g_logged_state = 0;
void KILN_CALL on_client_pre(const KilnTickInfo*, void*) {
    si::remote_session(is_remote());
    if (!g_live.load(std::memory_order_acquire)) return;
    KilnSkillInputStatus s{};
    const uint32_t id = si::peek(&s);
    if (!id || (id == g_logged_id && s.state == g_logged_state)) return;
    g_logged_id = id;
    g_logged_state = s.state;
    switch (s.state) {
        case KILN_SKILL_INPUT_QUEUED:
            KLOG_I("client.skill_input: request %u queued: %s node 0x%x (waiting for safe gameplay and an empty or "
                   "host-acknowledged action)", id, op_name(s.op), s.node);
            break;
        case KILN_SKILL_INPUT_SENT:
            KLOG_I("client.skill_input: request %u sent: %s node 0x%x in player %u's input, version %u", id, op_name(s.op),
                   s.node, s.player, s.version);
            break;
        default:
            KLOG_I("client.skill_input: request %u %s: %s node 0x%x, version %u, after %u input observation step(s), %llu ms%s", id,
                   state_name(s.state), op_name(s.op), s.node, s.version, s.steps, static_cast<unsigned long long>(s.age_ms),
                   s.state == KILN_SKILL_INPUT_CONSUMED  ? " (the hosted world consumed it)"
                   : s.state == KILN_SKILL_INPUT_APPLIED ? " (the replicated skill data changed)"
                   : (s.flags & KILN_SKILL_INPUT_UNCONFIRMED) ? " (unconfirmed: delivery/execution are unknown; read the tree)"
                   : s.state == KILN_SKILL_INPUT_DELIVERED ? " (unconfirmed: read the tree)"
                   : s.state == KILN_SKILL_INPUT_SUPERSEDED ? " (the player's own skill action replaced it)"
                                                            : "");
            break;
    }
}

void KILN_CALL on_world(const KilnWorldEvent* ev, void*) {
    if (ev->event != KILN_WORLD_STOPPING) return;
    if (ev->kind == KILN_WORLD_CLIENT) {
        si::session_ended(ev->session);
        si::remote_session(false);
    }
    if (ev->kind == KILN_WORLD_SERVER) si::consumed_gone();
}

void KILN_CALL on_owner_retiring(KilnOwner owner, void*) { si::owner_gone(owner); }

// The lazy installer: the first submit's thread, under client_skill_input's install mutex. The layout from the build's
// reflection first (kiln.types loads after kiln.client: read here, at the first request), then the observation link
// (shared with building input and game input; it may be in already).
si::Install install_producer(si::Layout* layout, const char** why) {
    const auto* ui = static_cast<const KilnUiApi*>(
        api()->service(KilnStr{KILN_UI_SERVICE, sizeof(KILN_UI_SERVICE) - 1}, 1));
    if (!ui || ui->header.size < offsetof(KilnUiApi, screen) + sizeof(ui->screen) || !ui->screen ||
        !sigdb::feature("ui.screens")) {
        *why = "kiln.ui screen state (ui.screens) is required to keep skill writes out of menus and loading screens";
        return si::Install::Failed;
    }
    static si::Layout named{};  // under the install mutex; filled once
    static bool have = false;
    if (!have) {
        std::string consumed_why, skills_why;
        if (const char* bad = si::resolve(game_enum::types(api()), g_sites, &named, &consumed_why, &skills_why)) {
            KLOG_W("client.skill_input: stays off: %s", bad);
            *why = bad;
            return si::Install::Failed;
        }
        have = true;
        KLOG_I("client.skill_input: ClientPlayerInput %u B, unlockSkillAction skillId +0x%x, unlearnSkill +0x%x, "
               "resetAllSkills +0x%x, version +0x%x (this build's reflection; the game's own stores agree); a host's "
               "confirmation: %s; a joined client's sign: %s",
               named.record, named.skill, named.unlearn, named.reset, named.version,
               named.consumed_hash ? "ServerConsumedPlayerInput.consumedUnlockSkillAction" : consumed_why.c_str(),
               named.skills_hash ? "the replicated PlayerSkillsUi" : skills_why.c_str());
    }
    switch (client_input::ensure_link(why)) {
        case client_input::Link::Again:
            return si::Install::Again;
        case client_input::Link::Failed:
            return si::Install::Failed;
        case client_input::Link::Bound:
            break;
    }
    *layout = named;
    g_layout = named;
    g_ui = ui;
    client_input::set_skill_consumer(&on_visit);
    g_live.store(true, std::memory_order_release);
    KLOG_I("client.skill_input: bound at its first request (the local input observation)");
    return si::Install::Bound;
}

// Once, from init() on the game client: readies the lazy producer (nothing is hooked here), or leaves it unbound with
// the reason kiln.caps shows and one kiln.log line.
void ready_producer() {
    const char* why = nullptr;
    uintptr_t gc = 0, stamp = 0, step_of = 0;
    int64_t skill = -1, unlearn = -1, reset = -1, version = -1;
    if (!hooks_enabled()) {
        why = "hooks are off (safe idle)";
    } else if (!client_input::observation_ready(&why)) {
        // why: the observation point's own reason (no local player, no client.input_observation on this build)
    } else if (!sigdb::feature(kFeature) || !sigdb::symbol("client/SkillActionStamp", &stamp) ||
               !sigdb::symbol("client/WorldStepOf", &step_of) || !sigdb::symbol("GetComponent", &gc) || !gc ||
               !sigdb::constant("client/cpi.unlock_skill", &skill) || !sigdb::constant("client/cpi.unlock_unlearn", &unlearn) ||
               !sigdb::constant("client/cpi.unlock_reset", &reset) || !sigdb::constant("client/cpi.unlock_version", &version)) {
        si::unbound_reason(nullptr);  // the default reason: no proven path on this build
        KLOG_W("client.skill_input: unavailable: sigdb %s (the game's skill action stores in the local player's input) is "
               "not resolved on this game build",
               kFeature);
        return;
    } else if (gates::is_held(kCap)) {
        why = "held by the client gate until its guided client checks pass (kiln.json \"preview\" lifts it)";
    } else if (skill < 0 || skill > 0xffff || unlearn < 0 || unlearn > 0xffff || reset < 0 || reset > 0xffff || version < 0 ||
               version > 0xffff) {
        why = "a client.skill_input_sites offset is outside any ClientPlayerInput";
    }
    if (why) {
        si::unbound_reason(why);
        KLOG_W("client.skill_input: not available: %s", why);
        return;
    }
    g_sites = {static_cast<uint32_t>(skill), static_cast<uint32_t>(unlearn), static_cast<uint32_t>(reset),
               static_cast<uint32_t>(version), stamp, step_of};
    si::set_installer(&install_producer);
    KLOG_I("client.skill_input: ready on this build (the game's skill action stores +0x%x..+0x%x, stamped by the client "
           "world step); hooked at the first request",
           g_sites.skill, g_sites.version);
}

si::Env env_for(KilnOwner owner) {
    const bool remote = is_remote();
    si::remote_session(remote);
    return {image().side == KILN_SIDE_CLIENT, hooks_enabled(), reg::owner_alive(owner), live_client_session(), &reg::owner_alive, remote};
}

KilnResult KILN_CALL c_submit(KilnOwner owner, uint64_t expected_session, const KilnSkillInputRequest* request,
                              uint32_t* request_id) {
    const KilnResult rc = si::submit(env_for(owner), owner, expected_session, request, request_id);
    // the Gate (G15): input Kiln sends through the local player's own path, recorded under its caller (client_gate_kinds.cpp)
    if (owner) clientgate::client_gate_noted(owner, 1, "kiln.client.skill_input submit", rc, rc == KILN_OK && request_id ? *request_id : 0);
    return rc;
}
KilnResult KILN_CALL c_status(KilnOwner owner, uint32_t request_id, KilnSkillInputStatus* out) {
    return si::status(env_for(owner), owner, request_id, out);
}
KilnResult KILN_CALL c_cancel(KilnOwner owner, uint32_t request_id, uint32_t* cancelled) {
    return si::cancel(env_for(owner), owner, request_id, cancelled);
}

const KilnClientSkillInputApi kTable = {
    {sizeof(KilnClientSkillInputApi), KILN_CLIENT_SKILL_INPUT_VERSION},
    &c_submit,
    &c_status,
    &c_cancel,
};

bool init() {
    if (!tick::installed()) return false;
    if (image().side != KILN_SIDE_CLIENT) return true;  // the table answers: every member is unavailable on a server
    KilnHandle h = 0;
    tick::subscribe_world(0, &on_world, nullptr, &h);
    tick::subscribe_world_tick(0, KILN_WORLD_CLIENT, KILN_TICK_PRE, &on_client_pre, nullptr, &h);
    tick::subscribe_world_tick(0, KILN_WORLD_SERVER, KILN_TICK_PRE, &on_server_pre, nullptr, &h);
    reg::add_owner_retiring(0, &on_owner_retiring, nullptr, &h);
    ready_producer();
    return true;
}

}  // namespace
}  // namespace kiln

KILN_SERVICE(client_skill_input, KILN_CLIENT_SKILL_INPUT_SERVICE, KILN_CLIENT_SKILL_INPUT_VERSION, &kiln::kTable,
             &kiln::init);
