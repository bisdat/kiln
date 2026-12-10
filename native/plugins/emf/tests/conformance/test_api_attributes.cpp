// SPDX-License-Identifier: MIT
// EMF's attribute, level and damage cases as conformance checks of kiln-emf (kiln#215).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api_attributes.cpp).
// There they run through EMF's core state over a fake world (the AttributeRegistry singleton, Health / Stamina /
// Experience / Level components, attrFind / attrAdd, the pending-hit list). Here the production api_attributes.cpp,
// api_level.cpp and api_game.cpp (damage) are linked and the calls go through the slots fill_attributes(), fill_level()
// and fill_game() wire. What stands in for EMF's fake world: a fake kiln.combat v2 (a table of entities with
// current / minimum / maximum per attribute pair; the adder clamps like the real one and counts its calls; damage()
// records the request), a fake kiln.progression (players with level, XP, pending XP; requests are applied in the next
// step and their callbacks run then) and a fake core (the server world's address, the tick thread flag, a task queue
// that the fixture's step() runs, as the server's Pre does).
//
// A case tagged [differs] asserts what kiln-emf does where that is not what EMF does; the tag's text names the row in
// docs/kiln/emf-parity.md. [differs?] is a difference the parity table does not say is deliberate (the case asserts
// what kiln-emf does today). `conformance_test_api_attributes --test-case="*[differs*" --list-test-cases` lists both.
//
// Where only the log wording differs, the case asserts Kiln's wording. unsupported() and refuse() are test stubs that
// record every call: their keep-it-to-once rule is in util.cpp (Win32, not linked here).
//
// Re-seated (20 of EMF's 44), and 2 extra cases of this file's own (marked in their names).
// Left out (24):
//  - "api v18: the table has attribute_get, attribute_add and damage; EMF_ATTR_* are the game's ids" and
//    "api v31: size 808, the four hit functions set": only the table's layout (tests/abi_test.cpp has it); every case
//    here fails if a fill function leaves a slot empty. The header constants of v22 are checked in their own case.
//  - "damage: the impact_hit_conclusion pre-hook hands the hit to the game in the server world", "the
//    clear_hit_candidates and impact_hit_conclusion pre-hooks log their order once", "damage: on only once
//    impact_hit_conclusion's pre-hook is really installed", "damage: a queued hit records the server step it was queued
//    in" and "hook_program: a program EMF's core holds is refused with the reason": EMF's own pending-hit queue and its
//    two programs. kiln-emf has none: damage() is one call to kiln.combat (the hit pipeline is the service's).
//  - "damage: CombatFlags of 12 bytes ... are read alike", "damage: refuses a target with CombatFlags.immune",
//    "damage hits a placed object: Destructible, no CombatFlags, no Health", "damage still refuses an entity without
//    Health or Destructible" and "damage refuses CombatFlags with handleHits off, also on a placed object": the
//    component checks of the target are kiln.combat's (services/combat), not the adapter's; the adapter forwards.
//  - the v31 hit cases ("hit_rule_add refuses a bad rule ...", "hit_rule_add and on_hit_before are refused while the
//    hook is off", "on_hit gets each entity HitEvent ...", "emf.hpp hit_rule() defaults ...", "on_hit: the actor's health
//    after when the part hit has none") and the seven "env hooks: ..." cases: api_hits.cpp, api_hit_rules.cpp and
//    api_environment_hits.cpp, adapters of their own (tests/hits_test.cpp covers them).
//
// The levels' second request (the XP into the level) and the requests of attribute_add and player_level_set are applied
// by the fake in its next step; a case that needs the whole chain calls step() as often as it takes.
#include <doctest.h>

#include <cstdarg>
#include <cstring>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "emf/emf.hpp"
#include "emf_internal.h"
#include "services/kiln_combat.h"
#include "v26_model.h"

namespace kemf {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 7;
uint32_t g_side = KILN_SIDE_SERVER;
Services S;
Paths P;
thread_local Context t_ctx;
std::vector<std::unique_ptr<Mod>> g_mods;
std::mutex g_mods_mutex;
static Mod mod;
static std::vector<std::string> g_lines;
static uint32_t g_session = 1;
Mod* caller_mod(const void*) { return &mod; }
Mod* mod_of_address(const void*) { return &mod; }
Mod* find_mod(std::string_view) { return nullptr; }
const char* mod_name(const Mod*) { return "mod"; }
bool valid_mod_id(std::string_view) { return true; }
void unsupported(const Mod*, const char* fn, const char* why) { g_lines.push_back(std::string(fn) + " unsupported: " + (why ? why : "")); }
static std::set<std::string> g_once_seen;
void refuse(const Mod*, const char* fn, const char* why, bool once) {  // a "once" line is logged once, as util.cpp's
    const std::string line = std::string(fn) + " refused: " + why;
    if (once && !g_once_seen.insert(line).second) return;
    g_lines.push_back(line);
}
void note_call(const char*) {}
void logf(int, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    g_lines.push_back(vformat(fmt, ap));
    va_end(ap);
}
void mod_logf(const Mod*, int, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    g_lines.push_back(vformat(fmt, ap));
    va_end(ap);
}
uint64_t now_ms() { return 1000; }
uint64_t qpc_ns() { return 0; }
uint32_t server_session() { return g_session; }
bool server_requests_allowed() { return true; }
bool windows_want_frame() { return false; }
EmfWorld* world_of_kind(uint32_t kind) { return reinterpret_cast<EmfWorld*>(g_api->world(kind)); }
bool on_thread_of(EmfWorld* w) { return g_api->on_tick_thread() && w == world_of_kind(KILN_WORLD_SERVER); }
bool guarded(Mod*, const char*, ThunkFn fn, void* ctx) { return fn(ctx), true; }
uint32_t type_size(uint32_t) { return 0; }
std::wstring to_wide(std::string_view s) { return std::wstring(s.begin(), s.end()); }
std::string path_utf8(const std::filesystem::path& p) { return p.string(); }
bool write_file_atomic(const std::filesystem::path&, std::string_view) { return false; }
void io_post(const char*, std::function<void()>) {}
void players_world_loaded() {}
uint32_t spawn_pickup_for(Mod*, uint32_t, uint32_t, KilnVec3) { return 0; }
std::string settings_summary(const Mod*) { return {}; }
bool settings_set_text(const char*, const char*, const char*, std::string*) { return false; }
void fill_spawn(EmfApi*) {}
}  // namespace kemf
using namespace kemf;

namespace {

constexpr uint32_t kOtherId = 0x123u;  // an id the game's attribute resource does not know
constexpr uint32_t kHealthKind = 1, kStaminaKind = 2, kManaKind = 3;

// ------------------------------------------------------------------------------------------------ kiln.combat ---
struct Pair {
    int32_t cur = 0, max = 0;
    bool has_max = true;
};
std::map<uint32_t, std::map<uint32_t, Pair>> g_ents;  // entity -> kind -> pair
std::vector<KilnDamageRequest> g_damage;
std::vector<uint32_t> g_hittable;
bool g_combat_off = false;
int g_add_calls = 0;

uint32_t kind_of(uint32_t id, bool* is_current) {
    *is_current = true;
    switch (id) {
        case EMF_ATTR_HEALTH: return kHealthKind;
        case EMF_ATTR_STAMINA: return kStaminaKind;
        case EMF_ATTR_MANA: return kManaKind;
        case EMF_ATTR_MAX_HEALTH: return *is_current = false, kHealthKind;
        case EMF_ATTR_MAX_STAMINA: return *is_current = false, kStaminaKind;
        case EMF_ATTR_MAX_MANA: return *is_current = false, kManaKind;
        default: return 0;
    }
}
void fill_value(const Pair& p, uint32_t id, bool is_current, KilnAttributeValue* out) {
    *out = {};
    out->size = sizeof *out;
    out->id = id;
    out->value = is_current ? p.cur : p.max;
    out->current = p.cur;
    out->max = p.max;
    out->has_max = p.has_max;
    out->is_current = is_current;
}
KilnResult KILN_CALL combat_get(KilnEntity entity, uint32_t id, KilnAttributeValue* out) {
    if (g_combat_off) return KILN_ERR_UNAVAILABLE;
    bool is_current = true;
    const uint32_t kind = kind_of(id, &is_current);
    if (!kind) return KILN_ERR_INVALID_ARGUMENT;
    const auto e = g_ents.find(entity);
    if (e == g_ents.end() || !e->second.count(kind)) return KILN_ERR_NOT_FOUND;
    fill_value(e->second[kind], id, is_current, out);
    return KILN_OK;
}
KilnResult KILN_CALL combat_add(KilnEntity entity, uint32_t id, int32_t delta, KilnAttributeValue* out) {
    if (g_combat_off) return KILN_ERR_UNAVAILABLE;
    bool is_current = true;
    const uint32_t kind = kind_of(id, &is_current);
    if (!kind || !is_current) return KILN_ERR_INVALID_ARGUMENT;
    const auto e = g_ents.find(entity);
    if (e == g_ents.end() || !e->second.count(kind)) return KILN_ERR_NOT_FOUND;
    Pair& p = e->second[kind];
    ++g_add_calls;
    int64_t v = static_cast<int64_t>(p.cur) + delta;
    if (v < 0) v = 0;
    if (p.has_max && v > p.max) v = p.max;
    p.cur = static_cast<int32_t>(v);
    fill_value(p, id, true, out);
    return KILN_OK;
}
KilnResult KILN_CALL combat_damage(KilnOwner, const KilnDamageRequest* r, uint64_t*) {
    if (g_combat_off) return KILN_ERR_UNAVAILABLE;
    for (uint32_t t : g_hittable)
        if (t == r->target) return g_damage.push_back(*r), KILN_OK;
    return KILN_ERR_NOT_FOUND;
}
KilnCombatApi g_combat{};

// -------------------------------------------------------------------------------------------- kiln.progression ---
struct Request {
    KilnProgressionRequest r;
};
std::map<uint32_t, KilnProgression> g_players;
std::vector<Request> g_queue;
int g_prog_submits = 0;
bool g_curve_known = true, g_cap_zero = false;

KilnResult KILN_CALL prog_get(KilnEntity entity, KilnProgression* out) {
    const auto it = g_players.find(entity);
    if (it == g_players.end()) return KILN_ERR_NOT_FOUND;
    *out = it->second;
    out->flags = KILN_PROG_HAS_LEVEL;
    return KILN_OK;
}
KilnResult KILN_CALL prog_submit(KilnOwner, const KilnProgressionRequest* r, uint64_t*) {
    if (!g_players.count(r->entity)) return KILN_ERR_NOT_FOUND;
    ++g_prog_submits;
    g_queue.push_back({*r});
    return KILN_OK;
}
KilnResult KILN_CALL prog_xp_for_level(uint32_t level, uint32_t* need, uint32_t* cap) {
    if (!g_curve_known) return KILN_ERR_UNAVAILABLE;
    *need = 1000u * level;
    *cap = g_cap_zero ? 0 : 25;
    return KILN_OK;
}
KilnProgressionApi g_prog{};

// What the server's Pre does with the requests that wait: applies them, runs their callbacks. A callback may submit
// another request: that one waits for the next step.
void run_requests() {
    std::vector<Request> now;
    now.swap(g_queue);
    for (const Request& q : now) {
        KilnProgression& p = g_players[q.r.entity];
        KilnProgressionResult res{};
        res.size = sizeof res;
        res.op = q.r.op;
        res.entity = q.r.entity;
        res.status = KILN_OK;
        res.before = p;
        if (q.r.op == KILN_PROG_OP_ADD_EXPERIENCE) {
            p.experience_pending += q.r.value;
        } else if (q.r.op == KILN_PROG_OP_SET_LEVEL) {
            p.level = q.r.value;
            p.experience = 0;
            p.experience_pending = 0;
            p.experience_needed = 1000u * q.r.value;
        } else if (q.r.op == KILN_PROG_OP_SET_EXPERIENCE) {
            p.experience = q.r.value;
        }
        res.after = p;
        if (q.r.callback) q.r.callback(&res, q.r.user);
    }
}

// ----------------------------------------------------------------------------------------------- the core ------
std::vector<std::function<void()>> g_posted;
bool g_on_tick = false;
uintptr_t g_server = 0x1000;
int g_world_reads = 0, g_swap_at = -1;  // from the g_swap_at'th server world read on, the world is 0x3000
constexpr uintptr_t kClient = 0x2000;

void set_player(uint32_t entity, int32_t pending, int32_t xp, int32_t required, int32_t level) {
    KilnProgression p{};
    p.size = sizeof p;
    p.entity = entity;
    p.level = static_cast<uint32_t>(level);
    p.experience = static_cast<uint32_t>(xp);
    p.experience_needed = static_cast<uint32_t>(required);
    p.experience_pending = static_cast<uint32_t>(pending);
    g_players[entity] = p;
}
void put_pair(uint32_t entity, uint32_t kind, int32_t cur, int32_t max, bool has_max = true) {
    g_ents[entity][kind] = {cur, max, has_max};
}
int32_t health_of(uint32_t entity) { return g_ents[entity][kHealthKind].cur; }

bool logged(const std::string& needle) {
    for (const auto& l : g_lines)
        if (l.find(needle) != std::string::npos) return true;
    return false;
}

struct Fixture {
    KilnApi api{};
    EmfApi table{};
    Fixture() {
        g_lines.clear(), g_ents.clear(), g_damage.clear(), g_hittable.clear(), g_players.clear(), g_queue.clear();
        g_posted.clear();
        g_combat_off = false;
        g_add_calls = g_prog_submits = 0;
        g_curve_known = true, g_cap_zero = false;
        g_on_tick = false;
        g_server = 0x1000;
        g_world_reads = 0, g_swap_at = -1;
        g_once_seen.clear();
        ++g_session;  // a new world: the cached curve of the earlier case is not this one's
        api.world = [](uint32_t kind) {
            if (kind == KILN_WORLD_SERVER) return g_swap_at >= 0 && g_world_reads++ >= g_swap_at ? uintptr_t{0x3000} : g_server;
            return kind == KILN_WORLD_CLIENT ? kClient : uintptr_t{0};
        };
        api.on_tick_thread = [] { return g_on_tick; };
        api.post = [](KilnOwner, KilnTaskFn fn, void* user) -> KilnResult {
            g_posted.push_back([fn, user] { fn(user); });
            return KILN_OK;
        };
        g_api = &api;
        g_side = KILN_SIDE_SERVER;
        g_combat = {};
        g_combat.header = {sizeof g_combat, KILN_COMBAT_VERSION};
        g_combat.attribute_get = &combat_get;
        g_combat.attribute_add = &combat_add;
        g_combat.damage = &combat_damage;
        g_prog = {};
        g_prog.header = {sizeof g_prog, KILN_PROGRESSION_VERSION};
        g_prog.get = &prog_get;
        g_prog.submit = &prog_submit;
        g_prog.xp_for_level = &prog_xp_for_level;
        S.combat = &g_combat;
        S.progression = &g_prog;
        table.size = sizeof table;
        table.version = EMF_API_VERSION;
        fill_attributes(&table);
        fill_level(&table);
        fill_game(&table);
        REQUIRE(table.attribute_get);
        REQUIRE(table.attribute_add);
        REQUIRE(table.damage);
        REQUIRE(table.player_xp_required);
        REQUIRE(table.player_level_cap);
        REQUIRE(table.player_level_set);
    }
    ~Fixture() {
        // the case is over: what waits is run, so nothing a production static holds is left half way
        for (int i = 0; i < 6 && (!g_posted.empty() || !g_queue.empty()); ++i) step();
        S.combat = nullptr, S.progression = nullptr;
        g_api = nullptr;
    }
    EmfWorld* w() { return reinterpret_cast<EmfWorld*>(g_server); }
    EmfWorld* cw() { return reinterpret_cast<EmfWorld*>(kClient); }
    // the server world's next step: Pre runs the posted tasks and the requests, Post lets the levels read the curve
    void step() {
        const bool was = g_on_tick;
        g_on_tick = true;
        std::vector<std::function<void()>> tasks;
        tasks.swap(g_posted);
        for (auto& t : tasks) t();
        run_requests();
        level_after_step(w(), EMF_WORLD_SERVER);
        g_on_tick = was;
    }
    template <class F>
    void in_callback(F f) {
        g_on_tick = true;
        f(w());
        g_on_tick = false;
    }
};

uint32_t level_of(uint32_t entity) { return g_players[entity].level; }

}  // namespace

TEST_CASE("attribute_get: current and max health of a creature and of the player, from the registry") {
    Fixture f;
    put_pair(500, kHealthKind, 700, 1498);
    put_pair(1, kHealthKind, 180, 250);
    f.in_callback([&](EmfWorld* w) {
        int32_t v = 0;
        CHECK(f.table.attribute_get(w, 500, EMF_ATTR_HEALTH, &v));
        CHECK(v == 700);
        CHECK(f.table.attribute_get(w, 500, EMF_ATTR_MAX_HEALTH, &v));
        CHECK(v == 1498);
        CHECK(f.table.attribute_get(w, 1, EMF_ATTR_HEALTH, &v));
        CHECK(v == 180);
        v = -1;
        CHECK_FALSE(f.table.attribute_get(w, 777, EMF_ATTR_HEALTH, &v));   // no Health
        CHECK_FALSE(f.table.attribute_get(w, 500, EMF_ATTR_STAMINA, &v));  // no Stamina component
        CHECK_FALSE(f.table.attribute_get(w, 500, kOtherId, &v));          // an id the registry does not know
        CHECK(v == -1);
        CHECK_FALSE(f.table.attribute_get(w, 500, EMF_ATTR_HEALTH, nullptr));
    });
    CHECK(logged("0x00000123"));  // EMF: false without a word; Kiln names the id it refused
}

TEST_CASE("attribute_get: Stamina is found by its root id among the attribute components") {
    // EMF finds the component by the attribute's root id; kiln.combat resolves the id to the entity's Stamina pair
    Fixture f;
    put_pair(500, kHealthKind, 700, 1498);
    put_pair(500, kStaminaKind, 60, 100);
    f.in_callback([&](EmfWorld* w) {
        int32_t v = 0;
        CHECK(f.table.attribute_get(w, 500, EMF_ATTR_STAMINA, &v));
        CHECK(v == 60);
        CHECK(f.table.attribute_get(w, 500, EMF_ATTR_MAX_STAMINA, &v));
        CHECK(v == 100);
    });
}

TEST_CASE("attribute_get: server world only; off without the signature (logged once); no registry: false") {
    Fixture f;
    put_pair(500, kHealthKind, 700, 1498);
    int32_t v = 0;
    f.in_callback([&](EmfWorld*) {
        CHECK_FALSE(f.table.attribute_get(f.cw(), 500, EMF_ATTR_HEALTH, &v));
        CHECK_FALSE(logged("server world only"));  // a read on another world is just false, like get_component's NULL
        CHECK_FALSE(f.table.attribute_add(f.cw(), 500, EMF_ATTR_HEALTH, 1));
        CHECK(logged("server world only"));  // a change says why
        g_combat_off = true;                 // a server world without the attribute registry
        CHECK_FALSE(f.table.attribute_get(f.w(), 500, EMF_ATTR_HEALTH, &v));
        CHECK(logged("attributes are off on this game build"));
        g_combat_off = false;
        S.combat = nullptr;  // no kiln.combat: EMF's "AttrFind not found"
        g_lines.clear();
        CHECK_FALSE(f.table.attribute_get(f.w(), 500, EMF_ATTR_HEALTH, &v));
        CHECK_FALSE(f.table.attribute_get(f.w(), 500, EMF_ATTR_HEALTH, &v));
        size_t n = 0;
        for (const auto& l : g_lines) n += l.find("attribute_get unsupported") != std::string::npos;
        CHECK(n == 2);  // each call reports it; unsupported() keeps the line to once
        S.combat = &g_combat;
        g_combat.header.size = offsetof(KilnCombatApi, attribute_ids);  // an older core: no attribute functions
        g_lines.clear();
        CHECK_FALSE(f.table.attribute_get(f.w(), 500, EMF_ATTR_HEALTH, &v));
        CHECK(logged("an older Kiln core"));
    });
}

TEST_CASE("attribute_add: inside a world callback it runs at once, clamped to 0..max for health") {
    Fixture f;
    put_pair(500, kHealthKind, 700, 1498);
    bool heal = false, hurt = false, overheal = false;
    f.in_callback([&](EmfWorld* w) {
        heal = f.table.attribute_add(w, 500, EMF_ATTR_HEALTH, 100);
        CHECK(health_of(500) == 800);
        overheal = f.table.attribute_add(w, 500, EMF_ATTR_HEALTH, 100000);
        CHECK(health_of(500) == 1498);
        hurt = f.table.attribute_add(w, 500, EMF_ATTR_HEALTH, -100000);
        CHECK(health_of(500) == 0);
    });
    CHECK(heal);
    CHECK(overheal);
    CHECK(hurt);
    CHECK(g_add_calls == 3);
}

TEST_CASE("api v22: EMF_ATTR_XP_PENDING, _XP, _XP_REQUIRED and _LEVEL are the game's ids (Experience, Level)") {
    CHECK(EMF_API_VERSION >= 22);
    CHECK(EMF_ATTR_XP_PENDING == 0x1D7DD102u);
    CHECK(EMF_ATTR_XP == 0x8DCDDAF4u);
    CHECK(EMF_ATTR_XP_REQUIRED == 0x04723F62u);
    CHECK(EMF_ATTR_LEVEL == 0x724BF568u);
    CHECK(v26::is_progression_attribute(EMF_ATTR_XP_PENDING));
    CHECK(v26::is_progression_attribute(EMF_ATTR_LEVEL));
    CHECK_FALSE(v26::is_progression_attribute(EMF_ATTR_HEALTH));
}

TEST_CASE("attribute_get: a player's XP, pending XP, XP for the next level and level, from Experience and Level") {
    Fixture f;
    set_player(1, 40, 1200, 3000, 7);
    int32_t pending = 0, xp = 0, required = 0, level = 0;
    f.in_callback([&](EmfWorld* w) {
        CHECK(f.table.attribute_get(w, 1, EMF_ATTR_XP_PENDING, &pending));
        CHECK(f.table.attribute_get(w, 1, EMF_ATTR_XP, &xp));
        CHECK(f.table.attribute_get(w, 1, EMF_ATTR_XP_REQUIRED, &required));
        CHECK(f.table.attribute_get(w, 1, EMF_ATTR_LEVEL, &level));
    });
    CHECK(pending == 40);
    CHECK(xp == 1200);
    CHECK(required == 3000);
    CHECK(level == 7);
}

TEST_CASE("attribute_add: XP is given as pending XP (no maximum; the game levels up); XP, required and level are read-only [differs] (attribute_get, attribute_add (18): XP queued for the next server step)") {
    Fixture f;
    set_player(1, 0, 1200, 3000, 7);
    bool give = false, take = false, xp = false, required = false, level = false;
    f.in_callback([&](EmfWorld* w) {
        give = f.table.attribute_add(w, 1, EMF_ATTR_XP_PENDING, 2500);
        take = f.table.attribute_add(w, 1, EMF_ATTR_XP_PENDING, -100);  // XP is only ever given
        xp = f.table.attribute_add(w, 1, EMF_ATTR_XP, 10);
        required = f.table.attribute_add(w, 1, EMF_ATTR_XP_REQUIRED, -10);
        level = f.table.attribute_add(w, 1, EMF_ATTR_LEVEL, 1);
    });
    CHECK(give);
    CHECK_FALSE(take);
    CHECK_FALSE(xp);
    CHECK_FALSE(required);
    CHECK_FALSE(level);
    CHECK(g_players[1].experience_pending == 0u);  // queued (row "EMF_ATTR_XP_PENDING (22)"): kiln.progression applies it in the step
    f.step();
    CHECK(g_players[1].experience_pending == 2500u);  // the game's player_level moves it into XP and levels up on its next steps
    CHECK(g_players[1].experience == 1200u);
    CHECK(g_players[1].experience_needed == 3000u);
    CHECK(g_prog_submits == 1);
}

TEST_CASE("api v22: player_xp_required and player_level_cap read the game's balancing table") {
    {
        Fixture f;
        f.in_callback([&](EmfWorld* w) {
            CHECK(f.table.player_xp_required(w, 5) == 5000u);
            CHECK(f.table.player_level_cap(w) == 25u);
            CHECK(f.table.player_xp_required(w, 0) == 0u);   // no level 0
            CHECK(f.table.player_xp_required(w, 26) == 0u);  // past the cap
        });
        // the curve is cached: any thread answers now
        CHECK(f.table.player_xp_required(f.w(), 5) == 5000u);
        CHECK(f.table.player_level_cap(f.w()) == 25u);
        CHECK(f.table.player_level_cap(f.cw()) == 0u);  // not the server world
    }
    Fixture none;  // the signatures not found on this build
    g_curve_known = false;
    none.in_callback([&](EmfWorld* w) {
        CHECK(none.table.player_xp_required(w, 5) == 0u);
        CHECK(none.table.player_level_cap(w) == 0u);
    });
    S.progression = nullptr;
    CHECK(none.table.player_level_cap(none.w()) == 0u);
}

TEST_CASE("player_level_set: the level, XP, pending XP and requirement go together; 1..cap only [differs] (player_level_set (22): level queued for the next server step, nonzero XP a second request later)") {
    Fixture f;
    set_player(1, 300, 1200, 3000, 7);  // level 7, 1200 of 3000 XP, 300 XP given and not counted yet
    bool lower = false, clamp = false, zero = false, over = false;
    f.in_callback([&](EmfWorld* w) {
        lower = f.table.player_level_set(w, 1, 4, 150);
        CHECK(level_of(1) == 7);  // EMF writes at once; Kiln queues the request
        zero = f.table.player_level_set(w, 1, 0, 0);
        over = f.table.player_level_set(w, 1, 26, 0);
    });
    CHECK(lower);
    CHECK_FALSE(zero);
    CHECK_FALSE(over);
    f.step();
    CHECK(level_of(1) == 4);
    CHECK(g_players[1].experience == 0u);   // the XP is a second request, one step later
    CHECK(g_players[1].experience_pending == 0u);  // the pending XP is gone: it would level the player up again
    CHECK(g_players[1].experience_needed == 4000u);  // what player_level keeps for level 4: xpRequired(4), never 0
    f.step();
    CHECK(g_players[1].experience == 150u);  // XP into level 4
    f.in_callback([&](EmfWorld* w) { clamp = f.table.player_level_set(w, 1, 4, 99999); });
    CHECK(clamp);
    f.step();
    f.step();
    CHECK(g_players[1].experience == 3999u);  // always below the requirement, or the next step levels up
    CHECK(level_of(1) == 4);
}

TEST_CASE("player_level_set: refused without the game's xpRequired, on a client world, for an entity without levels") {
    {
        Fixture none;
        g_curve_known = false;
        set_player(1, 0, 10, 3000, 7);
        bool no_fn = true;
        none.in_callback([&](EmfWorld* w) { no_fn = none.table.player_level_set(w, 1, 4, 0); });
        CHECK_FALSE(no_fn);
        CHECK(logged("xpRequired"));
        none.step();
        CHECK(level_of(1) == 7);
    }
    Fixture f;
    set_player(1, 0, 10, 3000, 7);
    f.step();
    bool no_entity = true, client = true;
    f.in_callback([&](EmfWorld* w) { no_entity = f.table.player_level_set(w, 999, 4, 0); });
    CHECK_FALSE(no_entity);
    CHECK(logged("not a player in game"));
    f.in_callback([&](EmfWorld*) { client = f.table.player_level_set(f.cw(), 1, 4, 0); });
    CHECK_FALSE(client);
    CHECK(logged("server world only"));
}

TEST_CASE("player_level_set: with the level cap unknown (MaxPlayerLevel not found) nothing is set and no XP is read") {
    Fixture f;
    g_cap_zero = true;  // xpRequired found, the cap not: "1..cap" cannot be checked
    set_player(1, 0, 10, 3000, 7);
    bool high = true, normal = true;
    uint32_t required = 1;
    f.in_callback([&](EmfWorld* w) {
        required = f.table.player_xp_required(w, 5);
        high = f.table.player_level_set(w, 1, 500, 0);
        normal = f.table.player_level_set(w, 1, 4, 0);
    });
    CHECK(required == 0u);
    CHECK_FALSE(high);
    CHECK_FALSE(normal);
    f.step();
    CHECK(level_of(1) == 7);
    CHECK(logged("xpRequired"));  // EMF's line says "level cap"; kiln-emf's says the curve is not found
    CHECK(g_prog_submits == 0);
}

TEST_CASE("player_level_set: outside a world callback a level outside 1..cap is refused at once, not queued") {
    {
        Fixture f;
        set_player(1, 0, 10, 3000, 7);
        f.step();  // the curve is read in a step; any thread answers from it
        CHECK_FALSE(f.table.player_level_set(f.w(), 1, 0, 0));
        CHECK_FALSE(f.table.player_level_set(f.w(), 1, 26, 0));
        CHECK_FALSE(f.table.player_level_set(f.w(), 1, 3000000000u, 0));
        CHECK(f.table.player_level_set(f.w(), 1, 4, 0));  // queued
        CHECK(level_of(1) == 7);
        f.step();
        CHECK(level_of(1) == 4);
    }
    Fixture none;
    g_curve_known = false;
    set_player(1, 0, 10, 3000, 7);
    none.step();
    CHECK_FALSE(none.table.player_level_set(none.w(), 1, 4, 0));  // without xpRequired: refused at once
}

TEST_CASE("player_level_set: setting the level a player already has writes and logs nothing [differs?]") {
    // EMF compares first and writes nothing; kiln-emf sends SET_LEVEL, and SET_EXPERIENCE after its result, whatever
    // the player has (the player ends as before; the game resets the XP in between)
    Fixture f;
    set_player(1, 0, 150, 4000, 4);  // level 4, 150 of 4000 XP: what player_level_set(4, 150) makes
    f.in_callback([&](EmfWorld* w) { CHECK(f.table.player_level_set(w, 1, 4, 150)); });
    f.step();
    f.step();
    CHECK(g_prog_submits == 2);
    CHECK(level_of(1) == 4);
    CHECK(g_players[1].experience == 150u);
    CHECK_FALSE(logged("player_level_set"));
}

TEST_CASE("attribute_add: outside a world callback it waits for the server world's next step") {
    Fixture f;
    put_pair(500, kHealthKind, 700, 1498);
    CHECK(f.table.attribute_add(f.w(), 500, EMF_ATTR_HEALTH, -200));  // queued
    CHECK(health_of(500) == 700);
    f.step();
    CHECK(health_of(500) == 500);
    // a later refusal (here: the entity has no Health) is logged
    CHECK(f.table.attribute_add(f.w(), 999, EMF_ATTR_HEALTH, -1));
    f.step();
    CHECK(logged("attribute_add"));
    CHECK(logged("999"));
}

TEST_CASE("attribute_add: refused on a client world, without the signatures, for another component's id") {
    Fixture f;
    put_pair(500, kHealthKind, 700, 1498);
    CHECK_FALSE(f.table.attribute_add(f.cw(), 500, EMF_ATTR_HEALTH, 5));
    bool other = true;
    f.in_callback([&](EmfWorld* w) { other = f.table.attribute_add(w, 500, EMF_ATTR_STAMINA, 5); });
    CHECK_FALSE(other);
    CHECK(g_add_calls == 0);
    S.combat = nullptr;
    CHECK_FALSE(f.table.attribute_add(f.w(), 500, EMF_ATTR_HEALTH, 5));
}

TEST_CASE("damage: queues a pending hit with credit for the attacker; the target needs CombatFlags.handleHits [differs?]") {
    // EMF refuses the prop without handleHits at the call (logged "handleHits"). kiln.combat takes any entity with
    // Health into its hit list and drops a hit on a prop later (KILN_HIT_DROPPED), so the call is true for both
    Fixture f;
    g_hittable = {6808, 42};
    bool ok = false, prop = false, zero = true;
    f.in_callback([&](EmfWorld* w) {
        ok = f.table.damage(w, 1, 6808, 250);
        prop = f.table.damage(w, 1, 42, 250);
        zero = f.table.damage(w, 1, 6808, 0);
    });
    CHECK(ok);
    CHECK(prop);
    CHECK_FALSE(zero);
    CHECK(logged("amount > 0"));
    REQUIRE(g_damage.size() == 2);
    CHECK(g_damage[0].target == 6808u);
    CHECK(g_damage[0].attacker == 1u);  // the credit
    CHECK(g_damage[0].amount == 250);
    CHECK(g_damage[0].reaction == 2);  // EMF: always a light hit reaction
}

TEST_CASE("damage: from outside a world callback it is checked and queued at the server world's next step") {
    Fixture f;
    g_hittable = {6808};
    CHECK(f.table.damage(f.w(), 0, 6808, 10));  // accepted, not checked yet
    CHECK(g_damage.empty());
    f.step();
    CHECK(g_damage.size() == 1);
    CHECK(f.table.damage(f.w(), 0, 31337, 10));  // no such target: refused at the step, logged
    f.step();
    CHECK(g_damage.size() == 1);
    CHECK(logged("no such target"));  // EMF's line names the entity (31337); kiln-emf's does not
}

TEST_CASE("damage: off without allocPendingHit or the pre-hook (false, logged); client world refused") {
    Fixture f;
    g_hittable = {6808};
    bool ok = true;
    S.combat = nullptr;  // no kiln.combat
    f.in_callback([&](EmfWorld* w) { ok = f.table.damage(w, 1, 6808, 10); });
    CHECK_FALSE(ok);
    CHECK(logged("damage unsupported"));
    S.combat = &g_combat;
    g_combat_off = true;  // hits are off on this game build
    f.in_callback([&](EmfWorld* w) { ok = f.table.damage(w, 1, 6808, 10); });
    CHECK_FALSE(ok);
    CHECK(logged("hits are off on this game build"));
    g_combat_off = false;
    f.in_callback([&](EmfWorld*) { CHECK_FALSE(f.table.damage(f.cw(), 1, 6808, 10)); });
}

TEST_CASE("attribute_add: a stamina heal stops at max stamina; without a readable max it is refused (logged)") {
    Fixture f;
    put_pair(500, kHealthKind, 700, 1498);
    put_pair(500, kStaminaKind, 60, 100);
    bool up = false, down = false, blind = true;
    f.in_callback([&](EmfWorld* w) {
        up = f.table.attribute_add(w, 500, EMF_ATTR_STAMINA, 500);
        down = f.table.attribute_add(w, 500, EMF_ATTR_STAMINA, -30);
        g_ents[500][kStaminaKind].has_max = false;
        blind = f.table.attribute_add(w, 500, EMF_ATTR_STAMINA, 5);
    });
    CHECK(up);
    CHECK(down);
    CHECK(g_ents[500][kStaminaKind].cur == 70);
    CHECK_FALSE(blind);
    CHECK(logged("maximum"));
}

TEST_CASE("defer_to_server: a call made outside callbacks runs only on the world and session it was meant for") {
    // EMF drops a call that was queued for a world that is gone ("gone") or for a session a reload replaced
    // ("session"); kiln-emf drops it too and logs one line (its own words) for either
    Fixture f;
    put_pair(500, kHealthKind, 700, 1498);
    CHECK(f.table.attribute_add(f.w(), 500, EMF_ATTR_HEALTH, -100));  // queued for f's world
    g_server = 0x3000;  // another server world steps first (the session's world object changed)
    f.step();
    CHECK(health_of(500) == 700);
    CHECK(logged("attribute_add refused: not applied: the world it was meant for is gone"));
    g_lines.clear();
    g_once_seen.clear();
    CHECK(f.table.attribute_add(reinterpret_cast<EmfWorld*>(g_server), 500, EMF_ATTR_HEALTH, -100));
    ++g_session;  // a reload that reused the world's address
    f.step();
    CHECK(health_of(500) == 700);
    CHECK(logged("not applied: the world it was meant for is gone"));
}

TEST_CASE("defer_to_server: a dropped attribute_add and damage are each logged once, not once per call") {
    Fixture f;
    g_hittable = {6808};
    put_pair(500, kHealthKind, 700, 1498);
    for (int i = 0; i < 3; ++i) {
        CHECK(f.table.attribute_add(f.w(), 500, EMF_ATTR_HEALTH, -1));
        CHECK(f.table.damage(f.w(), 0, 6808, 10));
    }
    ++g_session;
    f.step();
    CHECK(health_of(500) == 700);
    CHECK(g_damage.empty());
    int adds = 0, hits = 0;
    for (const auto& l : g_lines) {
        if (l == "attribute_add refused: not applied: the world it was meant for is gone") ++adds;
        if (l == "damage refused: not applied: the world it was meant for is gone") ++hits;
    }
    CHECK(adds == 1);
    CHECK(hits == 1);
}

TEST_CASE("defer_to_server: a call is queued for the world and session read at its entry, not for ones that come after") {
    // the world read again after the entry checks (the same pointer reused by the next world, or another one) must not
    // become the call's world: from the second world read on the fake host reports another world
    Fixture f;
    g_hittable = {6808};
    put_pair(500, kHealthKind, 700, 1498);
    g_swap_at = 1;
    CHECK(f.table.attribute_add(f.w(), 500, EMF_ATTR_HEALTH, -100));
    g_world_reads = 0;  // the swap counts the reads of each call
    CHECK(f.table.damage(f.w(), 0, 6808, 10));
    f.step();
    CHECK(health_of(500) == 700);
    CHECK(g_damage.empty());
    CHECK(logged("attribute_add refused: not applied"));
    CHECK(logged("damage refused: not applied"));
}

TEST_CASE("attribute_get: off the server world's thread it is refused (logged once) [differs?] (extra case)") {
    // not an EMF case: EMF's attribute_get reads the registry wherever it is called from; kiln.combat's read is
    // tick-thread only, so kiln-emf refuses the call off it
    Fixture f;
    put_pair(500, kHealthKind, 700, 1498);
    int32_t v = -1;
    CHECK_FALSE(f.table.attribute_get(f.w(), 500, EMF_ATTR_HEALTH, &v));
    CHECK(v == -1);
    CHECK(logged("not on the server world's thread"));
}

TEST_CASE("player_xp_required: before a server step has read the curve, off the tick thread it is 0 [differs?] (extra case)") {
    // not an EMF case: EMF reads the game's balancing table wherever it is called from; kiln-emf answers from the
    // curve it read in a server step (row "player_xp_required (22)": cached per session, any thread)
    Fixture f;
    CHECK(f.table.player_xp_required(f.w(), 5) == 0u);
    CHECK(f.table.player_level_cap(f.w()) == 0u);
    f.step();
    CHECK(f.table.player_xp_required(f.w(), 5) == 5000u);
    CHECK(f.table.player_level_cap(f.w()) == 25u);
}
