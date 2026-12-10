// SPDX-License-Identifier: MIT
// EMF's v40 move-order cases as conformance checks of kiln-emf (kiln#215).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_move_orders.cpp).
// There they call EMF's MoveOrders model against a fake world of components (the guard order is a queued write on a
// waypoint entity). Here the production api_orders.cpp and orders_model.cpp are linked and every case goes through the
// slots fill_orders() wires (enemy_move, enemy_move_cancel, enemy_moving, and enemy_order / enemy_order_cancel where
// the case mixes them). What stands in for EMF's fake world is a set of fakes of the services api_orders.cpp uses: a
// kiln.creatures that reads the creatures and takes the game's guard events (and the home, the target hold and calm), a
// small kiln.creature_control broker (a lease is granted at the next step), kiln.spawn for the hidden waypoint, kiln.world
// for the positions and kiln.types for the enemy states by name. step() is the server step: the broker's grant, then
// orders_after_step(), where the model runs. The guard order is the StartGuardingEvent kiln.creatures is sent, so
// "the enemy is told to guard the waypoint" is a GUARD command, and a creature "takes" the order where the case sets its
// guard entity by hand, as EMF's cases do.
//
// A case tagged [differs] asserts what kiln-emf does where that is not what EMF does; the tag's text names the row in
// docs/kiln/emf-parity.md. [differs?] is a difference the parity table does not say is deliberate (the case asserts what
// kiln-emf does today). `conformance_test_move_orders --test-case="*[differs*" --list-test-cases` lists both.
//
// Re-seated (34 of EMF's 38), and no extra case.
// Left out (4):
//  - "api table (v41): version 41 or newer ...", "api table (v42): version 42 or newer ...", "api table (v43): version 43
//    appended player_permissions": only the table's size and slot offsets and the version constants of EMF's core
//    (tests/abi_test.cpp has the layout, up to v49); every case here fails if fill_orders() leaves a slot empty.
//  - "move orders (0.6.12): creatures half a metre apart, walking, or fighting are not moved aside": they say a nudge does
//    not happen in three situations; kiln-emf has no nudge at all (see the [differs?] case of the two creatures on one
//    spot), so there is nothing for the three situations to be told apart in.
//
// The model of orders is a function-local static of api_orders.cpp and the broker's lease table is a module static: the
// fixture ends every move and order with orders_world_stopping() (the world's end) and the callbacks and their state are
// globals, so nothing a case owns on its stack is kept. The services are looked up once, at the first call, so the fakes
// the table points at are globals with fixed addresses. The hit rules (damage) are out of scope here: EMF's cases do not use
// them and their two entry points are stubs. Where only the log wording differs, the case asserts Kiln's wording.
// unsupported() and refuse() are test stubs that record every call.
#include <doctest.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "emf_internal.h"
#include "../fake_game_types.h"
#include "services/kiln_creature_control.h"
#include "services/kiln_creatures.h"
#include "v26_model.h"

namespace kemf {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 77;
uint32_t g_side = KILN_SIDE_SERVER;
Services S;
thread_local Context t_ctx;
static Mod mod;
Mod* caller_mod(const void*) { return &mod; }
const char* mod_name(const Mod*) { return "mod"; }
void unsupported(const Mod*, const char*, const char*) {}
void refuse(const Mod*, const char*, const char*, bool) {}
void logf(int, const char*, ...) {}
static uint64_t clock_ms = 1000;
uint64_t now_ms() { return clock_ms; }
bool guarded(Mod*, const char*, ThunkFn fn, void* p) { fn(p); return true; }
bool seh_copy(void* dst, const void* src, size_t n) {
    if (reinterpret_cast<uintptr_t>(src) < 0x10000) return false;
    std::memcpy(dst, src, n);
    return true;
}
uint32_t reserve_order_rule(const Mod*, const EmfHitRule&) { return 0; }
void finish_order_rule(uint32_t, uint32_t) {}
}  // namespace kemf
using namespace kemf;

namespace {

constexpr uint32_t kEnemy = 70, kPlayer = 1, kBeast = 72, kOther = 73, kBoss = 74, kGate = 900, kSkeleton = 71;
constexpr uint8_t kWaypoint[16] = {0x0d, 0xf7, 0x71, 0x6d, 0x2c, 0x60, 0x55, 0x4d, 0x9d, 0xe2, 0x73, 0xe5, 0xb8, 0x41, 0x33, 0xb5};
constexpr uint32_t kBossTpl = 0xB0;

// enemy01::State and FactionType, by name, from the fake kiln.types
uint8_t ST_IDLE, ST_COMBAT, ST_ROAMING, ST_GUARD, ST_HIT, ST_CONTROLLED, ST_CIRCLING, kPlayerAlly;
fake_game_types::Catalog g_types;
KilnTypesApi g_types_api;

// ------------------------------------------------------------------------------------------- the fake world ------
struct Ent {
    KilnVec3 pos{};
    bool ai = false, dead = false, player = false, boss = false;
    uint8_t faction = 3, state = 0;
    uint32_t target = 0, guard = 0;
    KilnVec3 home{};
};
std::map<uint32_t, Ent> g_ents;
const uint32_t kPlayerStateHash = 0x51515151;

bool KILN_CALL w_exists(KilnEntity e) { return g_ents.count(e) != 0; }
KilnResult KILN_CALL w_position(KilnEntity e, KilnVec3* out) {
    const auto it = g_ents.find(e);
    if (it == g_ents.end()) return KILN_ERR_NOT_FOUND;
    *out = it->second.pos;
    return KILN_OK;
}
uint32_t KILN_CALL w_hash(KilnStr n) { return std::string(n.ptr, n.len) == "PlayerState" ? kPlayerStateHash : 0; }
const void* KILN_CALL w_component(KilnEntity e, uint32_t hash, uint32_t* size) {
    static uint8_t blob[8];
    const auto it = g_ents.find(e);
    if (it == g_ents.end() || hash != kPlayerStateHash || !it->second.player) return nullptr;
    if (size) *size = 8;
    return blob;
}
KilnWorldApi g_world{};

// kiln.spawn: the hidden waypoint
bool g_spawn_off = false;
uint32_t g_next_wp = 5000;
std::vector<KilnSpawnRequest> g_spawn_reqs;
std::vector<uint32_t> g_wps, g_destroyed;
KilnResult KILN_CALL sp_spawn(const KilnSpawnRequest* r, KilnEntity* out) {
    if (g_spawn_off) return KILN_ERR_UNAVAILABLE;
    g_spawn_reqs.push_back(*r);
    CHECK(std::memcmp(r->template_guid.b, kWaypoint, 16) == 0);
    const uint32_t e = g_next_wp++;
    Ent w;
    w.pos = r->position;
    g_ents[e] = w;
    g_wps.push_back(e);
    *out = e;
    return KILN_OK;
}
KilnResult KILN_CALL sp_destroy(KilnEntity e) {
    g_destroyed.push_back(e);
    return g_ents.erase(e) ? KILN_OK : KILN_ERR_NOT_FOUND;
}
KilnResult KILN_CALL sp_template_get(const KilnGuid*, KilnTemplateInfo*) { return KILN_ERR_NOT_FOUND; }
KilnSpawnApi g_spawn{};

// kiln.creatures
struct Cmd {
    uint32_t kind;
    KilnEntity entity, target;
};
std::vector<Cmd> g_cmds;
std::map<KilnEntity, KilnEntity> g_held;  // target_prefer's hold
std::vector<std::pair<KilnEntity, KilnVec3>> g_homes;
std::vector<uint32_t> g_sets;  // the field of every set() call
float g_guard_td = 3.0f;       // guardSetup.targetDistance
bool g_game_takes_guard = false;
KilnResult KILN_CALL cr_inspect(KilnEntity e, KilnCreatureInfo* out) {
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    const auto it = g_ents.find(e);
    if (it == g_ents.end()) return KILN_ERR_NOT_FOUND;
    const Ent& x = it->second;
    std::memset(reinterpret_cast<uint8_t*>(out) + 4, 0, sizeof *out - 4);
    out->flags = (x.ai ? uint32_t{KILN_CREATURE_I_AI} : 0u) | (x.dead ? uint32_t{KILN_CREATURE_I_DEAD} : 0u);
    out->state = x.ai ? x.state : 0;
    out->faction = x.faction;
    out->target = x.target;
    out->guard = x.guard;
    out->home = x.home;
    out->health = x.dead ? 0 : 100;
    out->health_max = x.ai ? 100 : 0;
    if (x.boss) out->template_guid.b[0] = kBossTpl;
    return KILN_OK;
}
KilnResult KILN_CALL cr_template_get(const KilnGuid* g, KilnCreatureTemplate* out) {
    if (!g || g->b[0] != kBossTpl) return KILN_ERR_NOT_FOUND;
    out->flags = KILN_CREATURE_T_BOSS;
    return KILN_OK;
}
KilnResult KILN_CALL cr_command(const KilnCreatureCommand* c) {
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    g_cmds.push_back({c->kind, c->entity, c->target});
    if (g_game_takes_guard && g_ents.count(c->entity)) {
        if (c->kind == KILN_CREATURE_CMD_GUARD) g_ents[c->entity].guard = c->target;
        if (c->kind == KILN_CREATURE_CMD_STOP_GUARD && g_ents[c->entity].guard == c->target) g_ents[c->entity].guard = 0;
    }
    return KILN_OK;
}
KilnResult KILN_CALL cr_prefer(KilnOwner, KilnEntity e, KilnEntity target, float) {
    if (target) {
        g_held[e] = target;
        g_ents[e].target = target;
    } else {
        g_held.erase(e);
    }
    return KILN_OK;
}
KilnResult KILN_CALL cr_set(KilnOwner, KilnEntity e, uint32_t field, uint32_t, const KilnCreatureValue* v) {
    g_sets.push_back(field);
    if (field == KILN_CF_HOME) {
        g_homes.push_back({e, v->vec});
        g_ents[e].home = v->vec;
    }
    return KILN_OK;
}
KilnResult KILN_CALL cr_ai_get(KilnEntity, KilnStr, KilnStr, char* buf, size_t cap, size_t* len, uint32_t*) {
    const int n = std::snprintf(buf, cap, "%g", g_guard_td);
    if (len) *len = static_cast<size_t>(n);
    return KILN_OK;
}
int g_calm_calls = 0;
KilnOwner g_calm_owner = 0;
uint32_t g_calm_scope = 0;
KilnResult KILN_CALL cr_calm_ready(KilnStr* why) {
    *why = {"fixture refusal", 15};
    return KILN_OK;
}
KilnResult KILN_CALL cr_calm(KilnOwner owner, KilnEntity e, uint32_t scope, KilnCreatureCalmResult*) {
    g_calm_owner = owner;
    ++g_calm_calls;
    g_calm_scope = scope;
    g_ents[e].target = 0;  // the native calm clears its fight and puts it in Idle
    g_ents[e].state = ST_IDLE;
    return KILN_OK;
}
KilnCreaturesApi g_creatures{};

// kiln.creature_control: a small broker; a lease is admitted Pending and granted at the next step
struct FakeLease {
    KilnControlBodyKey key{};
    uint32_t role = 0, state = KILN_CONTROL_PENDING, result = 0;
    uint64_t seq = 0;
    std::string reason;
};
std::map<KilnHandle, FakeLease> g_leases;
std::map<KilnEntity, uint64_t> g_bound;
uint64_t g_next_lease = 900, g_next_gen = 1, g_next_req = 1, g_seq = 10;
std::string g_refuse_next;
uint32_t live_leases(KilnEntity e) {
    uint32_t n = 0;
    for (auto& [h, l] : g_leases)
        if (l.key.entity == e && l.state != KILN_CONTROL_RELEASED && l.state != KILN_CONTROL_FAILED) ++n;
    return n;
}
KilnResult KILN_CALL cc_bind(KilnOwner, KilnEntity e, uint32_t, uint32_t, KilnControlBodyKey* out) {
    if (!g_ents.count(e)) return KILN_ERR_NOT_FOUND;
    if (!g_bound.count(e)) g_bound[e] = g_next_gen++;
    *out = KilnControlBodyKey{7, g_bound[e], e, 0};
    return KILN_OK;
}
KilnResult KILN_CALL cc_next(KilnOwner, uint64_t* out) {
    *out = g_next_req++;
    return KILN_OK;
}
void fill_state(KilnHandle h, const FakeLease& l, KilnControlState* out) {
    out->lease_state = l.state;
    out->result = l.result;
    out->requested_role = l.role;
    out->body = l.key;
    out->lease = h;
    out->transition_sequence = l.seq;
    std::snprintf(out->reason, sizeof out->reason, "%s", l.reason.c_str());
}
KilnResult KILN_CALL cc_acquire(KilnOwner, const KilnControlRequest* r, KilnControlState* out) {
    if (!g_refuse_next.empty()) {
        FakeLease l;
        l.state = KILN_CONTROL_FAILED;
        l.result = KILN_CONTROL_RESULT_BUSY;
        l.reason = g_refuse_next;
        g_refuse_next.clear();
        fill_state(0, l, out);
        out->lease = 0;
        return KILN_OK;
    }
    const bool base = r->role != KILN_CONTROL_ROLE_PET_COMBAT;  // the same owner's next base role replaces its old one
    if (base)
        for (auto& [h, l] : g_leases)
            if (l.key.entity == r->body.entity && l.role != KILN_CONTROL_ROLE_PET_COMBAT && l.state <= KILN_CONTROL_PREEMPTED) {
                l.state = KILN_CONTROL_RELEASED;
                l.result = KILN_CONTROL_RESULT_CANCELED;
                l.reason = "Replaced";
            }
    FakeLease l;
    l.key = r->body;
    l.role = r->role;
    const KilnHandle h = g_next_lease++;
    g_leases[h] = l;
    fill_state(h, l, out);
    return KILN_OK;
}
KilnResult KILN_CALL cc_query(KilnOwner, KilnHandle h, KilnControlState* out) {
    const auto it = g_leases.find(h);
    if (it == g_leases.end()) return KILN_ERR_NOT_FOUND;
    fill_state(h, it->second, out);
    return KILN_OK;
}
KilnResult KILN_CALL cc_can_drive(KilnOwner, KilnHandle h, KilnControlBodyKey key, uint64_t seq, uint32_t* out) {
    const auto it = g_leases.find(h);
    *out = it != g_leases.end() && it->second.state == KILN_CONTROL_ACTIVE && it->second.seq == seq &&
           it->second.key.entity == key.entity && it->second.key.body_generation == key.body_generation;
    return KILN_OK;
}
KilnResult KILN_CALL cc_release(KilnOwner, KilnHandle h) {
    const auto it = g_leases.find(h);
    if (it == g_leases.end()) return KILN_ERR_NOT_FOUND;
    if (it->second.state <= KILN_CONTROL_PREEMPTED) {
        it->second.state = KILN_CONTROL_RELEASED;
        it->second.result = KILN_CONTROL_RESULT_RELEASED;
    }
    return KILN_OK;
}
KilnResult KILN_CALL cc_release_body(KilnOwner, KilnControlBodyKey key) {
    if (!g_bound.count(key.entity)) return KILN_ERR_NOT_FOUND;
    if (live_leases(key.entity)) return KILN_ERR_INVALID_ARGUMENT;
    g_bound.erase(key.entity);
    return KILN_OK;
}
void broker_pre() {
    for (auto& [h, l] : g_leases)
        if (l.state == KILN_CONTROL_PENDING) {
            l.state = KILN_CONTROL_ACTIVE;
            l.result = KILN_CONTROL_RESULT_GRANTED;
            l.seq = ++g_seq;
        }
}
FakeLease* lease_of(KilnEntity e, uint32_t role) {
    for (auto& [h, l] : g_leases)
        if (l.key.entity == e && l.role == role && l.state <= KILN_CONTROL_PREEMPTED) return &l;
    return nullptr;
}
KilnCreatureControlApi g_control{};

// kiln.build: the building-only wall check of EMF_MOVE_CLEAR
KilnResult g_wall_rc = KILN_ERR_NOT_FOUND;
uint32_t g_wall_refusal = KILN_BUILD_BLOCK_NONE;
int g_wall_checks = 0;
KilnVec3 g_wall_from{}, g_wall_to{};
KilnResult KILN_CALL find_wall(KilnVec3 from, KilnVec3 to, uint32_t flags, KilnBuildBlockInfo* out) {
    CHECK(flags == 0);
    ++g_wall_checks;
    g_wall_from = from;
    g_wall_to = to;
    out->refusal = g_wall_refusal;
    return g_wall_rc;
}
KilnBuildApi g_build{};

// ------------------------------------------------------------------------------------------------- the core ------
bool g_tick_thread = true;
KilnApi g_kiln{};
const void* KILN_CALL api_service(KilnStr name, uint32_t) {
    const std::string n(name.ptr, name.len);
    if (n == KILN_CREATURES_SERVICE) return &g_creatures;
    if (n == KILN_CREATURE_CONTROL_SERVICE) return &g_control;
    if (n == KILN_TYPES_SERVICE) return &g_types_api;
    return nullptr;
}
EmfWorld* W() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x1000}); }

// one server step: the broker's grant, then kiln-emf's after-step
void step(uint64_t ms = 100) {
    clock_ms += ms;
    broker_pre();
    orders_after_step(W(), EMF_WORLD_SERVER);
}

struct Done {
    EmfWorld* world;
    uint32_t id, status;
};
std::vector<Done> g_done;
void move_cb(EmfWorld* w, uint32_t id, uint32_t status, void*) { g_done.push_back({w, id, status}); }

size_t count_cmds(uint32_t kind, uint32_t e, uint32_t target) {
    size_t n = 0;
    for (const Cmd& c : g_cmds) n += c.kind == kind && c.entity == e && c.target == target;
    return n;
}
bool only_guard_events() {
    for (const Cmd& c : g_cmds)
        if (c.kind != KILN_CREATURE_CMD_GUARD && c.kind != KILN_CREATURE_CMD_STOP_GUARD) return false;
    return true;
}

void put(uint32_t e, double x, double y, double z) { g_ents[e].pos = KilnVec3{x, y, z}; }
Ent& add_enemy(uint32_t e, double x, double y, double z, uint8_t faction = 3) {
    Ent c;
    c.ai = true;
    c.faction = faction;
    c.pos = KilnVec3{x, y, z};
    return g_ents[e] = c;
}

EmfPathPoint g_pts[17];
void points(std::initializer_list<EmfPathPoint> l) {
    size_t i = 0;
    for (const EmfPathPoint& p : l) g_pts[i++] = p;
}
EmfMoveOrder move_req(uint32_t enemy, uint32_t count, float arrive = 2, float seconds = 60, uint32_t flags = 0, float stuck = 0) {
    EmfMoveOrder o{};
    o.size = sizeof o;
    o.enemy = enemy;
    o.count = count;
    o.points = g_pts;
    o.arrive = arrive;
    o.seconds = seconds;
    o.flags = flags;
    o.stuck_seconds = stuck;
    std::memset(o.why, 0x5a, sizeof o.why);
    return o;
}
EmfEnemyOrder order_req(uint32_t enemy, uint32_t target) {
    EmfEnemyOrder o{};
    o.size = sizeof o;
    o.enemy = enemy;
    o.target = target;
    std::memset(o.why, 0x5a, sizeof o.why);
    return o;
}

struct Fixture {
    EmfApi t{};
    ContextScope scope{&mod, W(), true};  // as inside the mod's on_tick on the server world
    Fixture() {
        g_ents.clear(), g_spawn_reqs.clear(), g_wps.clear(), g_destroyed.clear(), g_cmds.clear(), g_held.clear(), g_homes.clear(),
            g_sets.clear(), g_leases.clear(), g_bound.clear(), g_done.clear();
        g_spawn_off = false;
        g_next_wp = 5000;
        g_guard_td = 3.0f;
        g_game_takes_guard = false;
        g_calm_calls = 0, g_calm_owner = 0, g_calm_scope = 0;
        g_refuse_next.clear();
        g_wall_rc = KILN_ERR_NOT_FOUND;
        g_wall_refusal = KILN_BUILD_BLOCK_NONE;
        g_wall_checks = 0;
        g_tick_thread = true;
        clock_ms = 1000;
        mod.id = "beastmaster";
        mod.status = EMF_MOD_LOADED;
        mod.owner = 0;

        g_types = {};
        fake_game_types::add_enemy_states(g_types);
        auto num = [](const char* type, const char* name) {
            return static_cast<uint8_t>(fake_game_types::value_of(g_types, type, name));
        };
        ST_IDLE = num("keen::enemy01::State", "Idle");
        ST_COMBAT = num("keen::enemy01::State", "Combat");
        ST_ROAMING = num("keen::enemy01::State", "Roaming");
        ST_GUARD = num("keen::enemy01::State", "Guard");
        ST_HIT = num("keen::enemy01::State", "Hit");
        ST_CONTROLLED = num("keen::enemy01::State", "ControlledByAttack");
        ST_CIRCLING = num("keen::enemy01::State", "Circling");
        kPlayerAlly = num("keen::FactionType", "PlayerAlly");
        g_types_api = fake_game_types::api(&g_types);

        g_kiln = {};
        g_kiln.world = [](uint32_t k) { return k == KILN_WORLD_SERVER ? uintptr_t{0x1000} : k == KILN_WORLD_CLIENT ? uintptr_t{0x2000} : uintptr_t{0}; };
        g_kiln.on_tick_thread = [] { return g_tick_thread; };
        g_kiln.service = &api_service;
        g_api = &g_kiln;
        g_world = {};
        g_world.header = {sizeof g_world, KILN_WORLD_VERSION};
        g_world.exists = &w_exists;
        g_world.position = &w_position;
        g_world.component = &w_component;
        g_world.component_hash = &w_hash;
        S.world = &g_world;
        g_spawn = {};
        g_spawn.spawn = &sp_spawn;
        g_spawn.destroy = &sp_destroy;
        g_spawn.template_get = &sp_template_get;
        S.spawn = &g_spawn;
        S.build = nullptr;
        g_creatures = {};
        g_creatures.header.size = sizeof g_creatures;
        g_creatures.inspect = &cr_inspect;
        g_creatures.template_get = &cr_template_get;
        g_creatures.command = &cr_command;
        g_creatures.target_prefer = &cr_prefer;
        g_creatures.set = &cr_set;
        g_creatures.ai_get = &cr_ai_get;
        g_control = {};
        g_control.header.size = sizeof g_control;
        g_control.bind_body = &cc_bind;
        g_control.next_request = &cc_next;
        g_control.acquire_control = &cc_acquire;
        g_control.query_control = &cc_query;
        g_control.can_drive = &cc_can_drive;
        g_control.release_control = &cc_release;
        g_control.release_body = &cc_release_body;
        g_build = {};
        g_build.header.size = sizeof g_build;
        g_build.find_wall = &find_wall;

        fill_orders(&t);
        REQUIRE(t.enemy_order);
        REQUIRE(t.enemy_order_cancel);
        REQUIRE(t.enemy_target);
        REQUIRE(t.enemy_move);
        REQUIRE(t.enemy_move_cancel);
        REQUIRE(t.enemy_moving);

        g_ents[kPlayer].player = true;  // the player, away from the enemy at the origin
        put(kPlayer, 50, 10, 50);
        add_enemy(kEnemy, 0, 10, 0);
        g_ents[kGate].pos = KilnVec3{30, 10, 0};
    }
    ~Fixture() {
        orders_world_stopping();
        g_done.clear();
        S.world = nullptr;
        S.spawn = nullptr;
        S.build = nullptr;
        g_api = nullptr;
    }
    void walls_on() { S.build = &g_build; }
    void calm_on() {
        g_creatures.calm = &cr_calm;
        g_creatures.calm_ready = &cr_calm_ready;
        mod.owner = 501;
    }
    uint32_t go(uint32_t enemy, uint32_t count = 1, float arrive = 2, float seconds = 60, uint32_t flags = 0, float stuck = 0) {
        EmfMoveOrder m = move_req(enemy, count, arrive, seconds, flags, stuck);
        return t.enemy_move(W(), &m, &move_cb, nullptr);
    }
    std::string why_of(EmfMoveOrder m) {
        const uint32_t id = t.enemy_move(W(), &m, &move_cb, nullptr);
        CHECK(id == 0);
        return std::string(m.why);
    }
};

}  // namespace

TEST_CASE("move orders: a waypoint is spawned at the first point and the enemy is told to guard it [differs] (enemy_move (40): the guard order goes out with the lease Active, the next step)") {
    Fixture f;
    points({{20, 10, 0, 0}});
    const uint32_t id = f.go(kEnemy);
    REQUIRE(id != 0u);
    REQUIRE(g_spawn_reqs.size() == 1u);
    CHECK(g_spawn_reqs[0].position.x == doctest::Approx(20));
    CHECK((g_spawn_reqs[0].flags & KILN_SPAWN_NO_TRACK) != 0u);
    CHECK(g_cmds.empty());  // EMF queues the guard order at once; kiln-emf sends it once the lease is Active
    CHECK(lease_of(kEnemy, KILN_CONTROL_ROLE_ENGINE_GUARD) != nullptr);
    step();
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5000) == 1u);
    CHECK(g_done.empty());
}

TEST_CASE("move orders: within arrive distance of the last point it is done: arrived; the waypoint goes [differs] (enemy_move (40): the guard given back goes out as an event, a step later; EMF also writes guardEntityId at once)") {
    // EMF also writes the creature's state Idle when the move ends; the guard given back is the game's StopGuardingEvent here
    Fixture f;
    points({{20, 10, 0, 0}});
    const uint32_t id = f.go(kEnemy);
    g_ents[kEnemy].guard = 5000;  // the game took the guard order
    g_ents[kEnemy].state = ST_GUARD;
    put(kEnemy, 10, 10, 0);
    step();
    CHECK(g_done.empty());
    put(kEnemy, 18.5, 10, 0);
    step();
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].id == id);
    CHECK(g_done[0].status == EMF_MOVE_ARRIVED);
    CHECK(g_destroyed == std::vector<uint32_t>{5000});
    CHECK(f.t.enemy_moving(W(), kEnemy) == 0u);
    CHECK(count_cmds(KILN_CREATURE_CMD_STOP_GUARD, kEnemy, 5000) == 1u);
    REQUIRE(g_homes.size() == 1u);  // it lives there now
    CHECK(g_homes[0].second.x == doctest::Approx(20));
}

TEST_CASE("move orders: a new move on a moving creature ends the old one (cancelled) and takes over [differs] (enemy_move (40): the guard order goes out with the lease Active, the next step)") {
    Fixture f;
    points({{40, 10, 0, 0}});
    const uint32_t a = f.go(kEnemy);
    points({{0, 10, 40, 0}});
    const uint32_t b = f.go(kEnemy);
    REQUIRE(b != 0u);
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].id == a);
    CHECK(g_done[0].status == EMF_MOVE_CANCELLED);
    CHECK(f.t.enemy_moving(W(), kEnemy) == b);
    step();
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5001) == 1u);  // the second waypoint
}

TEST_CASE("move orders: several points: a new waypoint at each next point, and the guard order on it") {
    Fixture f;
    points({{10, 10, 0, 0}, {10, 10, 10, 0}, {0, 10, 10, 0}});
    f.go(kEnemy, 3);
    put(kEnemy, 10, 10, 1);
    step();
    REQUIRE(g_spawn_reqs.size() == 2u);
    CHECK(g_spawn_reqs[1].position.z == doctest::Approx(10));
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5001) == 1u);
    CHECK(g_destroyed == std::vector<uint32_t>{5000});
    put(kEnemy, 10, 10, 10);
    step();
    put(kEnemy, 1, 10, 10);
    step();
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].status == EMF_MOVE_ARRIVED);
    CHECK(g_spawn_reqs.size() == 3u);
}

TEST_CASE("move orders: the guard order is sent again every 3 s (the game ends a guard on Stuck) [differs] (enemy_move (40): the guard order goes out with the lease Active, the next step)") {
    // EMF counts the 3 s from the call; kiln-emf from the first guard order, which goes out at the first step
    Fixture f;
    points({{40, 10, 0, 0}});
    REQUIRE(f.go(kEnemy) != 0u);
    put(kEnemy, 5, 10, 0);
    step(1000);
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5000) == 1u);
    put(kEnemy, 10, 10, 0);
    step(2500);
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5000) == 1u);
    step(500);
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5000) == 2u);
}

TEST_CASE("move orders: no progress for 15 s is stuck; past its time is timeout; the enemy dead or gone is gone") {
    for (int c = 0; c < 3; ++c) {
        CAPTURE(c);
        Fixture f;
        points({{40, 10, 0, 0}});
        REQUIRE(f.go(kEnemy, 1, 2, c == 1 ? 10.0f : 60.0f) != 0u);
        if (c == 0) {
            for (int i = 0; i < 16; ++i) step(1000);  // it stays where it is
            REQUIRE(g_done.size() == 1u);
            CHECK(g_done[0].status == EMF_MOVE_STUCK);
        }
        if (c == 1) {
            for (int i = 0; i < 11; ++i) {  // it walks, slowly, but the 10 s run out
                put(kEnemy, 1.0 * (i + 1), 10, 0);
                step(1000);
            }
            REQUIRE(g_done.size() == 1u);
            CHECK(g_done[0].status == EMF_MOVE_TIMEOUT);
        }
        if (c == 2) {
            g_ents[kEnemy].dead = true;
            step();
            REQUIRE(g_done.size() == 1u);
            CHECK(g_done[0].status == EMF_MOVE_GONE);
        }
        CHECK(g_done.size() == 1u);
        CHECK(g_destroyed.size() == 1u);
    }
}

TEST_CASE("move orders: cancel calls back cancelled; a world reset ends all with cancelled (no world)") {
    Fixture f;
    points({{40, 10, 0, 0}});
    const uint32_t id = f.go(kEnemy);
    CHECK(f.t.enemy_move_cancel(id));
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].status == EMF_MOVE_CANCELLED);
    CHECK_FALSE(f.t.enemy_move_cancel(id));
    REQUIRE(f.go(kEnemy) != 0u);
    orders_world_stopping();
    REQUIRE(g_done.size() == 2u);
    CHECK(g_done[1].status == EMF_MOVE_CANCELLED);
    CHECK(g_done[1].world == nullptr);  // the world is gone: the callback gets none
    CHECK(f.t.enemy_moving(W(), kEnemy) == 0u);
}

TEST_CASE("move orders: peaceful clears its fights against players each step; a monster fight stays [differs] (enemy_move (40): EMF_MOVE_PEACEFUL uses synchronous native calm attributed to the requesting EMF mod while the move owns Active control)") {
    // which fights count as a player's is the native calm's rule (scope PLAYERS); EMF's aggro entries are not modelled
    Fixture f;
    f.calm_on();
    g_ents[kEnemy].target = kPlayer;
    g_ents[kEnemy].state = ST_COMBAT;
    points({{40, 10, 0, 0}});
    REQUIRE(f.go(kEnemy, 1, 2, 60, EMF_MOVE_PEACEFUL) != 0u);
    CHECK(g_calm_calls == 0);  // not before the lease is Active
    put(kEnemy, 5, 10, 0);
    step();
    CHECK(g_calm_calls == 1);
    CHECK(g_calm_owner == 501u);
    CHECK(g_calm_scope == KILN_CREATURE_CALM_PLAYERS);
    CHECK(g_ents[kEnemy].target == 0u);
    g_ents[kEnemy].target = kPlayer;  // the game started it again
    step();
    CHECK(g_calm_calls == 2);
    CHECK(g_ents[kEnemy].target == 0u);
    CHECK(g_done.empty());
}

TEST_CASE("move orders: a tamed beast needs EMF_MOVE_ALLIES, and guards its owner again after (arrived or not)") {
    Fixture f;
    Ent& b = add_enemy(kBeast, 0, 10, 0, kPlayerAlly);
    b.guard = kPlayer;
    points({{10, 10, 0, 0}});
    EmfMoveOrder m = move_req(kBeast, 1);
    CHECK(f.t.enemy_move(W(), &m, &move_cb, nullptr) == 0u);
    CHECK(std::string(m.why).find("EMF_MOVE_ALLIES") != std::string::npos);
    const uint32_t id = f.go(kBeast, 1, 2, 60, EMF_MOVE_ALLIES);
    REQUIRE(id != 0u);
    put(kBeast, 9.5, 10, 0);
    step();
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].status == EMF_MOVE_ARRIVED);
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kBeast, kPlayer) == 1u);  // back to its owner
}

TEST_CASE("move orders: refused: no enemy AI, a player, a boss, no points, too many, bad numbers, no waypoint") {
    Fixture f;
    Ent& boss = add_enemy(kBoss, 3, 10, 3);
    boss.boss = true;
    points({{1, 1, 1, 0}});
    EmfMoveOrder m = move_req(999, 1);
    CHECK(f.t.enemy_move(W(), &m, &move_cb, nullptr) == 0u);
    CHECK(std::string(m.why).find("enemy AI") != std::string::npos);
    CHECK(f.why_of(move_req(kPlayer, 1)) == "that is a player");
    CHECK(f.why_of(move_req(kBoss, 1)).find("boss") != std::string::npos);
    CHECK(f.why_of(move_req(kEnemy, 0)) == "1 to 16 points");
    for (auto& p : g_pts) p = EmfPathPoint{1, 1, 1, 0};
    CHECK(f.why_of(move_req(kEnemy, 17)) == "1 to 16 points");
    points({{static_cast<float>(NAN), 1, 1, 0}});
    CHECK(f.why_of(move_req(kEnemy, 1)) == "a point is not a number");
    points({{1, 1, 1, 0}});
    CHECK(f.why_of(move_req(kEnemy, 1, 0.1f)) == "arrive must be 0.5 to 50 metres");
    CHECK(f.why_of(move_req(kEnemy, 1, 2, 99999)) == "seconds must be 0 (no limit) to 3600");
    CHECK(f.why_of(move_req(kEnemy, 1, 2, 60, 0x80)) == "unknown flags (a newer mod?)");
    g_spawn_off = true;
    CHECK(f.why_of(move_req(kEnemy, 1)).find("waypoint") != std::string::npos);
    CHECK(lease_of(kEnemy, KILN_CONTROL_ROLE_ENGINE_GUARD) == nullptr);  // the refused move's lease went at once
    CHECK(g_done.empty());
}

TEST_CASE("api table (v40): the three move functions (at the end until v43 appended player_permissions)") {
    // only the calls: the table's size and slot offsets are EMF's core (tests/abi_test.cpp has the layout)
    Fixture f;
    CHECK(EMF_API_VERSION >= 40);
    CHECK(f.t.enemy_move != nullptr);
    CHECK(f.t.enemy_move_cancel != nullptr);
    CHECK(f.t.enemy_moving != nullptr);
    EmfMoveOrder tiny{};
    tiny.size = 8;  // an older or broken caller
    CHECK(f.t.enemy_move(nullptr, &tiny, nullptr, nullptr) == 0u);
    CHECK_FALSE(f.t.enemy_move_cancel(12345));
    CHECK(f.t.enemy_moving(nullptr, kEnemy) == 0u);
}

TEST_CASE("move orders: a new enemy order on a moving creature ends its move; a move ends its enemy order") {
    Fixture f;
    points({{40, 10, 0, 0}});
    const uint32_t move = f.go(kEnemy);
    REQUIRE(move != 0u);
    EmfEnemyOrder o = order_req(kEnemy, kGate);
    const uint32_t order = f.t.enemy_order(W(), &o);  // what the call does first: the move goes
    REQUIRE(order != 0u);
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].id == move);
    CHECK(g_done[0].status == EMF_MOVE_CANCELLED);
    CHECK(f.t.enemy_moving(W(), kEnemy) == 0u);
    const uint32_t again = f.go(kEnemy);
    REQUIRE(again != 0u);
    CHECK_FALSE(f.t.enemy_order_cancel(order));  // the move ended the order
    CHECK(f.t.enemy_moving(W(), kEnemy) == again);
}

TEST_CASE("move orders: a cancel from outside the server world ends the move at the next step") {
    Fixture f;
    points({{40, 10, 0, 0}});
    const uint32_t id = f.go(kEnemy);
    g_tick_thread = false;
    CHECK(f.t.enemy_move_cancel(id));
    CHECK(g_done.empty());
    CHECK(g_destroyed.empty());  // nothing touches the world off its thread
    g_tick_thread = true;
    step();
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].status == EMF_MOVE_CANCELLED);
    CHECK(g_destroyed == std::vector<uint32_t>{5000});
    CHECK(f.t.enemy_moving(W(), kEnemy) == 0u);
}

// Live 2026-11-12: a Vukah guarding a waypoint 27 m away walked there and stopped 2.4 m short (its guard distance,
// currentGuardTargetDistance, was 3.0), then went Idle: with arrive 2 the move ended stuck.
TEST_CASE("move orders: a point counts as reached within the creature's guard distance + 1 m (it stops that far short) [differs] (enemy_move (40): the guard distance is the template's guardSetup.targetDistance x 1.2, not the creature's drawn value)") {
    // EMF reads the creature's own distance (3.0): radius 4 m. Kiln's is the template's value times 1.2, plus 1 m: the
    // template value 2.5 gives the same 4 m; the usual 3.0 gives 4.6 m
    Fixture f;
    g_guard_td = 2.5f;
    points({{20, 10, 0, 0}});
    REQUIRE(f.go(kEnemy) != 0u);
    g_ents[kEnemy].guard = 5000;  // it guards the waypoint (the game took the order)
    put(kEnemy, 15.5, 10, 0);     // 4.5 m: not yet
    step();
    CHECK(g_done.empty());
    put(kEnemy, 16.6, 10.3, 0.8);  // 3.5 m
    step();
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].status == EMF_MOVE_ARRIVED);
    g_guard_td = 3.0f;
    add_enemy(kOther, 15.5, 10, 0);
    points({{20, 10, 0, 0}});
    REQUIRE(f.go(kOther) != 0u);
    g_ents[kOther].guard = g_wps.back();
    step();
    REQUIRE(g_done.size() == 2u);  // 4.5 m is within 3.0 x 1.2 + 1
    CHECK(g_done[1].status == EMF_MOVE_ARRIVED);
}

// Live 2026-11-12: a roaming Vukah given the guard order walked on to its roam spot (7 s the wrong way) and took the
// guard only once it was Idle; in Idle it took it at once.
TEST_CASE("move orders: a calm creature (roaming, at home, patrolling) is put in Idle with the guard order; a fight stays [differs] (enemy_move (40): a roaming or sleeping creature is not put in Idle first)") {
    // kiln-emf writes no state (kiln.creatures has no set for it here): the creature is sent the guard event, again after
    // 3 s, and its state is left to the game
    Fixture f;
    g_ents[kEnemy].state = ST_ROAMING;
    points({{40, 10, 0, 0}});
    REQUIRE(f.go(kEnemy) != 0u);
    step();
    CHECK(g_ents[kEnemy].state == ST_ROAMING);
    g_ents[kEnemy].state = 99;  // at home (WaitAtHome in EMF's list; not a number kiln.types needs)
    step(3500);
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5000) == 2u);  // the guard order again
    CHECK(g_ents[kEnemy].state == 99);
    g_ents[kEnemy].state = ST_COMBAT;
    step(3500);
    CHECK(g_ents[kEnemy].state == ST_COMBAT);
    CHECK(g_sets.empty());
    CHECK(only_guard_events());
}

// Live 2026-11-12: a Vukah fighting the player was moved peacefully: its fight was cleared but it stayed in Combat with
// nothing picked and stood there.
TEST_CASE("move orders: peaceful: a creature left in Combat with nothing to fight goes to Idle (then takes the guard) [differs] (enemy_move (40): EMF_MOVE_PEACEFUL uses synchronous native calm attributed to the requesting EMF mod while the move owns Active control)") {
    // the native calm clears the fight and puts the creature in Idle (the fake does both); it starts with the lease Active
    Fixture f;
    f.calm_on();
    g_ents[kEnemy].state = ST_COMBAT;
    g_ents[kEnemy].target = kPlayer;
    points({{40, 10, 0, 0}});
    REQUIRE(f.go(kEnemy, 1, 2, 60, EMF_MOVE_PEACEFUL) != 0u);
    step();
    CHECK(g_ents[kEnemy].state == ST_IDLE);
    g_ents[kEnemy].state = ST_COMBAT;  // the game started the fight again
    g_ents[kEnemy].target = kPlayer;
    step();
    CHECK(g_ents[kEnemy].state == ST_IDLE);
    CHECK(g_ents[kEnemy].target == 0u);
}

// ---- review (2026-11-12) ----

TEST_CASE("move orders (review I1): a move that ends before its guard order went out takes the order back") {
    // kiln-emf sends no guard order before the lease is Active, so there is none to take back
    Fixture f;
    points({{40, 10, 0, 0}});
    const uint32_t id = f.go(kEnemy);
    CHECK(f.t.enemy_move_cancel(id));
    step();
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5000) == 0u);  // no guard on the destroyed waypoint
    // already there when asked: it arrives at the first step, before any guard order
    points({{0.5, 10, 0, 0}});
    REQUIRE(f.go(kEnemy) != 0u);
    step();
    REQUIRE(g_done.size() == 2u);
    CHECK(g_done[1].status == EMF_MOVE_ARRIVED);
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5001) == 0u);
}

TEST_CASE("move orders (review I2): a move started from the last one's callback keeps the beast's owner") {
    Fixture f;
    g_game_takes_guard = true;  // the game follows the guard events, so the beast's guard is what it was told
    Ent& b = add_enemy(kBeast, 0, 10, 0, kPlayerAlly);
    b.guard = kPlayer;
    static uint32_t second_status;
    static EmfApi* api;
    second_status = 99;
    api = &f.t;
    struct Chain {
        static void second(EmfWorld*, uint32_t, uint32_t status, void*) { second_status = status; }
        static void first(EmfWorld* w, uint32_t, uint32_t status, void*) {
            if (status != EMF_MOVE_ARRIVED) return;
            EmfMoveOrder n = move_req(kBeast, 1, 2, 60, EMF_MOVE_ALLIES);
            api->enemy_move(w, &n, &second, nullptr);
        }
    };
    points({{10, 10, 0, 0}});
    EmfMoveOrder m = move_req(kBeast, 1, 2, 60, EMF_MOVE_ALLIES);
    REQUIRE(f.t.enemy_move(W(), &m, &Chain::first, nullptr) != 0u);
    step();  // it takes the guard order
    put(kBeast, 9.5, 10, 0);
    points({{20, 10, 0, 0}});  // the callback's move goes to this
    step();  // arrived; the callback starts the second move
    REQUIRE(f.t.enemy_moving(W(), kBeast) != 0u);
    step();
    put(kBeast, 19.5, 10, 0);
    step();
    CHECK(second_status == EMF_MOVE_ARRIVED);
    CHECK(g_ents[kBeast].guard == kPlayer);  // back to its owner, not a dead waypoint
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kBeast, kPlayer) == 2u);
    CHECK(g_homes.empty());  // a beast with an owner does not move home
}

TEST_CASE("move orders (review I2): a guard on an entity that is gone is not given back") {
    Fixture f;
    g_ents[kEnemy].guard = 4321;  // stale: nothing there
    points({{10, 10, 0, 0}});
    REQUIRE(f.go(kEnemy) != 0u);
    g_ents[kEnemy].guard = 5000;
    put(kEnemy, 9.5, 10, 0);
    step();
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].status == EMF_MOVE_ARRIVED);
    for (const Cmd& c : g_cmds) CHECK(c.target != 4321u);
    CHECK(count_cmds(KILN_CREATURE_CMD_STOP_GUARD, kEnemy, 5000) == 1u);
    REQUIRE(g_homes.size() == 1u);
    CHECK(g_homes[0].second.x == doctest::Approx(10));
}

TEST_CASE("move orders (review I3): the guard distance counts only once it guards the waypoint, and only up to 8 m [differs?]") {
    // EMF takes a guard distance above 8 m as not believed (the point's radius stays arrive); kiln-emf clamps it to 8 m
    // (orders_model.h: kGuardMax says "not believed"). The distance is the template's targetDistance x 1.2 (see the
    // guard-distance case above)
    Fixture f;
    Ent& b = add_enemy(kBeast, 0, 10, 0, kPlayerAlly);
    b.guard = kPlayer;
    g_guard_td = 5.0f;  // x 1.2 = 6: its distance to its owner is not read before it guards the waypoint
    points({{6, 10, 0, 0}});
    REQUIRE(f.go(kBeast, 1, 2, 60, EMF_MOVE_ALLIES) != 0u);
    step();
    CHECK(g_done.empty());  // 6 m away, it guards its owner: not there yet
    g_ents[kBeast].guard = 5000;
    step();
    CHECK(g_done.size() == 1u);  // 6 + 1 m reaches the point 6 m away
    g_done.clear();
    g_guard_td = 15.0f;  // EMF: not believed, the radius stays 2 m
    Ent& c = add_enemy(kOther, 0, 10, 0, kPlayerAlly);
    c.guard = kPlayer;
    points({{6, 10, 0, 0}});
    REQUIRE(f.go(kOther, 1, 2, 60, EMF_MOVE_ALLIES) != 0u);
    g_ents[kOther].guard = g_wps.back();
    step();
    REQUIRE(g_done.size() == 1u);  // kiln-emf: 15 x 1.2 is clamped to 8 m, so the point 6 m away is reached
    CHECK(g_done[0].status == EMF_MOVE_ARRIVED);
}

TEST_CASE("move orders (review I4): in a fight (an attack, a hit, circling) no guard order is sent and the stuck clock waits") {
    Fixture f;
    add_enemy(kSkeleton, 60, 10, 60, 10);
    points({{40, 10, 0, 0}});
    REQUIRE(f.go(kEnemy) != 0u);
    step();  // the guard order, as soon as the lease is Active
    g_ents[kEnemy].target = kSkeleton;
    const size_t sent = g_cmds.size();
    const uint8_t fight[] = {ST_COMBAT, ST_HIT, ST_CONTROLLED, ST_CIRCLING};
    for (int i = 0; i < 20; ++i) {  // 20 s of fighting where it stands
        g_ents[kEnemy].state = fight[i % 4];
        step(1000);
    }
    CHECK(g_cmds.size() == sent);
    CHECK(g_done.empty());
    g_ents[kEnemy].state = ST_IDLE;  // the fight is over: the guard order again 3 s after it
    g_ents[kEnemy].target = 0;
    step(1000);
    CHECK(g_cmds.size() == sent);
    step(2500);
    CHECK(g_cmds.size() == sent + 1);
}

TEST_CASE("move orders (review I5): a waypoint that vanished is placed again (not destroyed twice, the clock not reset)") {
    Fixture f;
    points({{40, 10, 0, 0}});
    REQUIRE(f.go(kEnemy, 1, 2, 0) != 0u);
    put(kEnemy, 5, 10, 0);  // progress
    step(1000);
    g_ents.erase(5000);  // something removed the waypoint
    step(3000);
    REQUIRE(g_spawn_reqs.size() == 2u);
    CHECK(g_destroyed.empty());
    g_ents[5000] = Ent{};  // the game gave id 5000 to another entity: not ours
    put(5000, 900, 10, 900);
    for (int i = 0; i < 4; ++i) {  // it vanishes again and again
        g_ents.erase(g_next_wp - 1);
        step(3000);
    }
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].status == EMF_MOVE_STUCK);  // placed again at most 3 times
    CHECK(std::find(g_destroyed.begin(), g_destroyed.end(), 5000u) == g_destroyed.end());
}

TEST_CASE("move orders (review I5): a vanishing waypoint does not hold off stuck") {
    Fixture f;
    points({{40, 10, 0, 0}});
    REQUIRE(f.go(kEnemy, 1, 2, 0) != 0u);
    step(4000);
    g_ents.erase(5000);
    step(4000);  // placed again; no progress since the start
    step(8000);
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].status == EMF_MOVE_STUCK);
}

TEST_CASE("move orders (review M2): a refused move (no waypoint) sends no guard order") {
    Fixture f;
    g_ents[kEnemy].guard = kPlayer;
    g_spawn_off = true;
    points({{40, 10, 0, 0}});
    CHECK(f.go(kEnemy) == 0u);
    step();
    CHECK(g_cmds.empty());
}

TEST_CASE("api (review I6): a refused enemy order leaves the creature's move; an accepted one ends it, and back") {
    Fixture f;
    points({{40, 10, 0, 0}});
    REQUIRE(f.go(kEnemy) != 0u);
    EmfEnemyOrder o = order_req(kEnemy, 4444);  // no such target: refused
    CHECK(f.t.enemy_order(W(), &o) == 0u);
    CHECK(f.t.enemy_moving(W(), kEnemy) != 0u);  // the move goes on
    o = order_req(kEnemy, kGate);
    const uint32_t order = f.t.enemy_order(W(), &o);
    CHECK(order != 0u);
    CHECK(f.t.enemy_moving(W(), kEnemy) == 0u);  // the order ended it
    points({{40, 10, 0, 0}});
    EmfMoveOrder m = move_req(kEnemy, 1, 0.1f, 0);  // refused
    CHECK(f.t.enemy_move(W(), &m, nullptr, nullptr) == 0u);
    step();
    CHECK(g_held[kEnemy] == kGate);  // the order goes on
    m = move_req(kEnemy, 1, 0, 0);
    CHECK(f.t.enemy_move(W(), &m, nullptr, nullptr) != 0u);
    CHECK_FALSE(f.t.enemy_order_cancel(order));  // the move ended it
}

// Live 2026-11-14 (a modder's raids: every freshly spawned raider stood still, stuck after 15 s): a fresh Vukah sent
// 30 m took the guard target (guardEntityId = the waypoint) but stayed Roaming, or Idle when held there, and never
// walked; with its state set to Guard it walked and arrived in 5 s.
TEST_CASE("move orders: a calm creature that took the waypoint as its guard target is put in Guard (a fresh spawn) [differs?]") {
    // EMF writes the Guard state itself (at most every 3 s, not in a fight, not for another guard target). kiln-emf
    // writes no state: for a creature that is not in Guard it sends the guard event again every 3 s, whoever it guards
    Fixture f;
    points({{30, 10, 0, 0}});
    REQUIRE(f.go(kEnemy) != 0u);
    g_ents[kEnemy].state = ST_ROAMING;  // the guard order landed, the state did not follow
    g_ents[kEnemy].guard = 5000;
    step();
    CHECK(g_ents[kEnemy].state == ST_ROAMING);
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5000) == 1u);
    g_ents[kEnemy].state = ST_IDLE;
    step(3000);  // again, at most every 3 s
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5000) == 2u);
    g_ents[kEnemy].guard = 4444;  // another guard target: kiln-emf sends the order all the same
    step(3000);
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5000) == 3u);
    g_ents[kEnemy].guard = 5000;  // ours, but in a fight: the fight goes on and nothing is sent
    g_ents[kEnemy].state = ST_COMBAT;
    g_ents[kEnemy].target = kPlayer;
    step(3000);
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5000) == 3u);
    CHECK(g_ents[kEnemy].state == ST_COMBAT);
    CHECK(g_sets.empty());
}

// 0.6.10, a modder's raids: a raider at a wall should try another way in sooner than after 15 s, and a raider that stole a
// trophy should only run (not stop to fight an animal or a player's beast).
TEST_CASE("move orders (0.6.10): a stuck time of its own (2-120 s, 0 = 15)") {
    Fixture f;
    points({{40, 10, 0, 0}});
    const uint32_t id = f.go(kEnemy, 1, 2, 60, 0, 5);
    REQUIRE(id != 0u);
    for (int i = 0; i < 4; ++i) step(1000);
    CHECK(g_done.empty());
    step(1000);
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].id == id);
    CHECK(g_done[0].status == EMF_MOVE_STUCK);
    EmfMoveOrder m = move_req(kEnemy, 1, 2, 60, 0, 1);
    CHECK(f.t.enemy_move(W(), &m, &move_cb, nullptr) == 0u);
    CHECK(std::string(m.why).find("stuck") != std::string::npos);
    CHECK(f.go(kEnemy, 1, 2, 60, 0, 121) == 0u);
}

TEST_CASE("move orders (0.6.10): EMF_MOVE_PEACEFUL_ALL clears every fight (monsters, animals, beasts), not only players' [differs] (enemy_move (40): EMF_MOVE_PEACEFUL_ALL uses synchronous native calm, ALL also clears nonplayers)") {
    Fixture f;
    f.calm_on();
    add_enemy(kSkeleton, 70, 10, 70, 6);  // a wild animal
    g_ents[kEnemy].state = ST_COMBAT;
    g_ents[kEnemy].target = kSkeleton;
    points({{40, 10, 0, 0}});
    REQUIRE(f.go(kEnemy, 1, 2, 60, EMF_MOVE_PEACEFUL_ALL) != 0u);
    put(kEnemy, 5, 10, 0);
    step();
    CHECK(g_calm_calls == 1);
    CHECK(g_calm_scope == KILN_CREATURE_CALM_ALL);
    CHECK(g_ents[kEnemy].target == 0u);
    CHECK(g_ents[kEnemy].state != ST_COMBAT);
}

TEST_CASE("api (0.6.10): an EmfMoveOrder of 0.6.9's size is still taken; the new stuck_seconds is read when present") {
    Fixture f;
    points({{40, 10, 0, 0}});
    EmfMoveOrder m = move_req(kEnemy, 1, 0, 0, 0, 1);
    m.size = v26::kMoveOrderV40Size;  // a mod built with 0.6.8's header; stuck_seconds is past its size: not read
    CHECK(f.t.enemy_move(W(), &m, nullptr, nullptr) != 0u);
    m.size = sizeof m;
    m.stuck_seconds = 1;  // read now: out of range
    CHECK(f.t.enemy_move(W(), &m, nullptr, nullptr) == 0u);
    CHECK(std::string(m.why).find("stuck") != std::string::npos);
    m.stuck_seconds = 5;
    CHECK(f.t.enemy_move(W(), &m, nullptr, nullptr) != 0u);
}

// Review (0.6.10): the Guard nudge only for a creature with nothing picked (one going for a target may fight on the
// way), and at most every 3 s (it must not fight another state writer every step).
TEST_CASE("move orders (review I1): no Guard nudge while it has a pick; at most every 3 s [differs?]") {
    // kiln-emf has no nudge of the state; its guard event goes out again every 3 s while the creature is not in Guard,
    // also when it has a pick, unless it is in a fight state with that pick (the stuck-clock case above)
    Fixture f;
    points({{30, 10, 0, 0}});
    REQUIRE(f.go(kEnemy) != 0u);
    step();
    g_ents[kEnemy].guard = 5000;
    g_ents[kEnemy].state = ST_ROAMING;  // it spotted a player: going for it
    g_ents[kEnemy].target = kPlayer;
    const size_t sent = count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5000);
    step(1000);
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5000) == sent);  // not within 3 s
    step(2500);
    CHECK(count_cmds(KILN_CREATURE_CMD_GUARD, kEnemy, 5000) == sent + 1);  // EMF: none while it has a pick
    CHECK(g_ents[kEnemy].state == ST_ROAMING);
    CHECK(g_sets.empty());
}

// A modder's raids (0.6.11) and a live check (2026-11-15): two creatures standing on one spot, each with a move, never
// walk (Idle <-> Guard every half second, 0 m); moved 1 m apart, both walked at once. After 2 s without a metre of
// progress, EMF moves the creature of the later move 1 m aside (the game's teleport, Deps::nudge).
TEST_CASE("move orders (0.6.12): two creatures on one spot: the later move's creature is moved 1 m aside after 2 s [differs?]") {
    // kiln-emf has no such step: both creatures stay where they are (no position write, no teleport) and each move runs
    // on to its own stuck time
    Fixture f;
    add_enemy(kOther, 0, 10, 0);  // the same spot as kEnemy
    points({{0, 10, 80, 0}});
    const uint32_t a = f.go(kEnemy);
    const uint32_t b = f.go(kOther);
    REQUIRE(a != 0u);
    REQUIRE(b != 0u);
    step();
    step(1500);
    step(600);
    step(1000);
    step(2500);
    step(3500);
    CHECK(g_ents[kOther].pos.x == 0);
    CHECK(g_ents[kOther].pos.z == 0);
    CHECK(g_sets.empty());
    CHECK(only_guard_events());
    CHECK(g_done.empty());
    CHECK(f.t.enemy_moving(W(), kEnemy) == a);
    CHECK(f.t.enemy_moving(W(), kOther) == b);
}

TEST_CASE("move orders (v49): EMF_MOVE_CLEAR counts a point as reached only with no building block between it and the creature (GitHub #44)") {
    Fixture f;
    f.walls_on();
    g_wall_rc = KILN_OK;  // a building lies between the two points
    points({{1.5, 10, 0, 0}});  // 1.5 m: within 2
    REQUIRE(f.go(kEnemy, 1, 2, 60, EMF_MOVE_CLEAR) != 0u);
    step(500);
    CHECK(g_done.empty());  // a wall between: not there yet, it walks on
    REQUIRE(g_wall_checks >= 1);
    CHECK(g_wall_from.x == 0);
    CHECK(g_wall_from.y == 11);  // 1 m above its feet
    CHECK(g_wall_to.x == doctest::Approx(1.5));
    CHECK(g_wall_to.y == 11);  // 1 m above the point
    g_wall_rc = KILN_ERR_NOT_FOUND;
    step(500);
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].status == EMF_MOVE_ARRIVED);

    g_done.clear();  // without the flag the wall is not asked about: by distance alone, as before
    g_wall_rc = KILN_OK;
    g_wall_checks = 0;
    REQUIRE(f.go(kEnemy) != 0u);
    step(500);
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].status == EMF_MOVE_ARRIVED);
    CHECK(g_wall_checks == 0);

    S.build = nullptr;  // no wall check here: the flag is refused, not ignored
    CHECK(f.why_of(move_req(kEnemy, 1, 2, 60, EMF_MOVE_CLEAR)) == "EMF_MOVE_CLEAR: EMF cannot look for walls on this game build");
}

TEST_CASE("move orders (v49, review): EMF_MOVE_CLEAR looks for walls only when the creature is near its point") {
    Fixture f;
    f.walls_on();
    points({{40, 10, 0, 0}});
    REQUIRE(f.go(kEnemy, 1, 2, 60, EMF_MOVE_CLEAR) != 0u);
    for (int i = 0; i < 3; ++i) step(500);
    CHECK(g_wall_checks == 0);  // 40 m away: no line asked
    CHECK(g_done.empty());
}

TEST_CASE("move orders (v49, review): a wall check that could not look is not a clear line; CLEAR is refused while walls cannot be read [differs] (EMF_MOVE_CLEAR: a wall, an unloaded line or a service failure keeps the move running; only a missing wall-query member refuses)") {
    // EMF refuses CLEAR while its block reads are off ("EMF cannot look for walls now: <why>"); kiln-emf takes the move
    // and keeps it running until the line is read clear, stuck or timeout, and refuses only without kiln.build's find_wall
    Fixture f;
    f.walls_on();
    g_wall_rc = KILN_ERR_UNAVAILABLE;  // the check could not look
    points({{1.5, 10, 0, 0}});
    REQUIRE(f.go(kEnemy, 1, 2, 60, EMF_MOVE_CLEAR) != 0u);
    step(500);
    CHECK(g_done.empty());  // not known: not arrived (it ends stuck if that lasts)
    g_wall_rc = KILN_ERR_NOT_FOUND;
    g_wall_refusal = KILN_BUILD_BLOCK_NOT_LOADED;  // an unloaded line is not clear either
    step(500);
    CHECK(g_done.empty());
    g_wall_refusal = KILN_BUILD_BLOCK_NONE;
    step(500);
    REQUIRE(g_done.size() == 1u);
    CHECK(g_done[0].status == EMF_MOVE_ARRIVED);

    g_wall_rc = KILN_ERR_UNAVAILABLE;
    REQUIRE(f.go(kEnemy, 1, 2, 60, EMF_MOVE_CLEAR) != 0u);  // EMF: refused while the reads are off
    CHECK(f.go(kEnemy, 1, 2, 60, 0) != 0u);  // without the flag: fine
}
