// SPDX-License-Identifier: MIT
// kiln.spawn's origin() (kiln_spawn.h, origin.h; since 0.2.0-dev.32.12) on the host: the real spawn.cpp, catalog.cpp and
// tracker.cpp over a fake engine (game.h's functions below, a map of entities with their generation and SpawnTime), a
// fake KilnApi and a fake kiln.world whose entity_open / ecs_snapshot read that map.
//  - every create path records its maker: spawn_item as Kiln.Spawn's Spawn.Item calls it, spawn_item with NO_TRACK as
//    EMF's give_item calls it, spawn_by with a package sub-owner, NO_TRACK|TRANSIENT and a component as EMF's spawn_ex
//    calls it, spawn without an origin, the Gate's worldState.spawn action;
//  - the record holds only while the entity under the id is the one made: despawned, the id given to another entity
//    (another generation, or the game's SpawnTime), another world (kiln.world's session; kiln.spawn's world events) all
//    answer GONE or NONE, never SPAWNED;
//  - reads off answer UNCHECKED, never SPAWNED; the records are dropped by destroy, cleanup and the sweep.
// No game or Wine. Run by tests/origin_test.sh (win1 native suite spawn/origin) and tests/run.sh.
#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <set>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "nlohmann/json.hpp"
#include "catalog.h"
#include "game.h"
#include "kiln_api.h"
#include "midstep.h"
#include "origin.h"
#include "services/kiln_saves.h"
#include "services/kiln_spawn.h"
#include "services/kiln_world.h"
#include "tracker.h"
#include "../time/include/kiln_worldstate.h"
#include "host/guid_host.h"

// spawn.cpp's one structured-exception block, as plain code (as gate_spawn_test.cpp)
#undef __try
#define __try
#define __except(x) if (false)
#define EXCEPTION_EXECUTE_HANDLER 1
// ORIGIN_TEST_SPAWN_CPP: another spawn.cpp to run these checks against (a mutant without part of the records, to show
// that these checks fail without it)
#ifdef ORIGIN_TEST_SPAWN_CPP
#include ORIGIN_TEST_SPAWN_CPP
#else
#include "../spawn.cpp"
#endif

#include <unistd.h>

#include "host/fake_pickup_types.h"

namespace ot {
int failures = 0, passes = 0;
void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    ok ? ++passes : ++failures;
}

// ---- the fake server world: entity id -> what kiln.world would read ----
struct Ent {
    uint32_t generation = 1;
    bool has_spawn_time = false;
    int64_t spawn_time = 0;
};
std::mutex g_mu;
std::map<uint32_t, Ent> g_ents;
std::atomic<uint32_t> g_next_entity{5000};
uint32_t g_force_id = 0;           // the next create gets this id (0: the counter's next)
uint32_t g_next_generation = 1;    // the generation the next create gets
uint64_t g_world_session = 7;      // kiln.world's server-world session
std::atomic<bool> g_reads{true};   // KILN_WORLD_CAP_ECS_READ
std::atomic<KilnResult> g_open_rc{KILN_OK};  // a forced entity_open failure
constexpr int64_t kNow = 1000000000000ll;    // ECS now: a whole tick (60 000 x 16 666 667 ns would be too; any value)

void put(uint32_t id, Ent e) {
    std::lock_guard lock(g_mu);
    g_ents[id] = e;
}
void erase(uint32_t id) {
    std::lock_guard lock(g_mu);
    g_ents.erase(id);
}
bool get(uint32_t id, Ent* out) {
    std::lock_guard lock(g_mu);
    auto it = g_ents.find(id);
    if (it == g_ents.end()) return false;
    *out = it->second;
    return true;
}
}  // namespace ot

using namespace ot;

namespace kspawn::game {
bool init(const KilnApi*, KilnOwner, std::string&) { return true; }
bool can_destroy() { return true; }
bool can_list_templates() { return true; }
bool can_list_entities() { return false; }
bool world_ready() { return true; }
bool world_from_core() { return true; }
int64_t ecs_now() { return kNow; }
int64_t tick_period() { return 16666667; }
uint32_t create(const Guid&, const SpawnComponent* comps, size_t n, unsigned long* fault) {
    *fault = 0;
    Ent e;
    e.generation = g_next_generation;
    for (size_t i = 0; i < n; ++i)
        if (comps[i].hash == kSpawnTime && comps[i].size == 8) {
            e.has_spawn_time = true;
            std::memcpy(&e.spawn_time, comps[i].data, 8);
        }
    const uint32_t id = g_force_id ? g_force_id : ++g_next_entity;
    g_force_id = 0;
    put(id, e);
    return id;
}
bool destroy(uint32_t id, unsigned long* fault) {
    *fault = 0;
    std::lock_guard lock(g_mu);
    return g_ents.erase(id) != 0;
}
bool transform(uint32_t id, WorldTransform* xf) {  // the engine's existence check (refresh, cleanup)
    Ent e;
    if (!get(id, &e)) return false;
    *xf = WorldTransform{};
    return true;
}
bool component(uint32_t id, uint32_t hash, void** data, uint64_t* size) {
    static thread_local int64_t st = 0;
    Ent e;
    if (hash != kSpawnTime || !get(id, &e) || !e.has_spawn_time) return false;
    st = e.spawn_time;
    *data = &st;
    *size = 8;
    return true;
}
bool entity_template(uint32_t, Guid*, uint32_t*) { return false; }
std::vector<TemplateRow> g_engine;
bool templates(std::vector<TemplateRow>& out) {
    out = g_engine;
    return true;
}
bool entities(std::vector<EntityRow>& out) {
    out.clear();
    return false;
}
bool entities_by_template(const Guid&, std::vector<uint32_t>& out) {
    out.clear();
    return false;
}
std::string entity_map_stats() { return "fake"; }
bool can_track_owner() { return false; }
void attach_owner_registry(kspawn::owner::Registry*) {}
uint64_t server_world_tag() { return 0; }
}  // namespace kspawn::game

namespace ot {
// ---- the fake kiln.world (only what origin() reads) ----
std::atomic<int> g_opens{0};
void (*g_after_snapshot)() = nullptr;  // deterministic invalidation after a successful component copy
uint32_t KILN_CALL w_caps() { return g_reads.load() ? static_cast<uint32_t>(KILN_WORLD_CAP_ECS_READ) : 0u; }
KilnResult KILN_CALL w_open(KilnOwner owner, uint64_t epoch, uint32_t kind, uint64_t expected, KilnEntity e, KilnObjectRef* out) {
    ++g_opens;
    if (!owner || !out) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_reads.load() || kind != KILN_WORLD_SERVER) return KILN_ERR_UNAVAILABLE;
    if (const KilnResult rc = g_open_rc.load(); rc != KILN_OK) return rc;
    std::lock_guard lock(g_mu);
    if (expected && expected != g_world_session) return KILN_ECS_ERR_STALE;
    auto it = g_ents.find(e);
    if (it == g_ents.end()) return KILN_ERR_NOT_FOUND;
    *out = KilnObjectRef{sizeof(KilnObjectRef), e, it->second.generation, kind, g_world_session, 0, epoch};
    return KILN_OK;
}
KilnResult KILN_CALL w_snapshot(KilnOwner, const KilnObjectRef* ref, uint32_t component, void* out, uint32_t cap, uint32_t* required) {
    if (required) *required = 0;
    if (!g_reads.load()) return KILN_ERR_UNAVAILABLE;
    std::unique_lock lock(g_mu);
    if (ref->session != g_world_session) return KILN_ECS_ERR_STALE;
    auto it = g_ents.find(ref->entity);
    if (it == g_ents.end() || it->second.generation != ref->generation) return KILN_ECS_ERR_STALE;
    if (component != kSpawnTime || !it->second.has_spawn_time) return KILN_ERR_NOT_FOUND;
    if (required) *required = 8;
    if (cap < 8) return KILN_ERR_BUFFER_TOO_SMALL;
    std::memcpy(out, &it->second.spawn_time, 8);
    lock.unlock();
    if (auto after = g_after_snapshot) {
        g_after_snapshot = nullptr;
        after();
    }
    return KILN_OK;
}
KilnWorldApi make_world() {
    KilnWorldApi w{};
    w.header = {sizeof(KilnWorldApi), KILN_WORLD_VERSION};
    w.capabilities = &w_caps;
    w.entity_open = &w_open;
    w.ecs_snapshot = &w_snapshot;
    return w;
}
const KilnWorldApi kWorld = make_world();

// ---- the fake core and Gate ----
std::string g_data_dir;
std::vector<std::string> g_log;
KilnResult KILN_CALL g_owner_info(KilnOwner o, KilnGateOwnerInfo* out) {
    std::snprintf(out->mod, sizeof out->mod, "%s", o == 77 ? "raids" : o == 91 ? "emf:spawn-test" : "");
    std::snprintf(out->label, sizeof out->label, "%s", o == 77 ? "raids" : "kiln-spawn.dll");
    return KILN_OK;
}
KilnGateInternalApi make_gate() {
    KilnGateInternalApi g{};
    g.header = {sizeof(KilnGateInternalApi), KILN_GATE_INTERNAL_VERSION};
    g.kind_desc_size = sizeof(KilnGateKindDesc);
    g.bind_write_size = sizeof(KilnGateBindWrite);
    g.owner_info = &g_owner_info;
    return g;
}
const KilnGateInternalApi kGate = make_gate();

void KILN_CALL a_log(KilnOwner, int32_t, KilnStr t) { g_log.emplace_back(t.ptr, t.len); }
bool KILN_CALL a_feature(KilnStr) { return true; }
KilnResult KILN_CALL a_path(int32_t, char* buf, size_t cap, size_t* n) {
    if (n) *n = g_data_dir.size();
    if (!buf || cap <= g_data_dir.size()) return KILN_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buf, g_data_dir.c_str(), g_data_dir.size() + 1);
    return KILN_OK;
}
KilnResult KILN_CALL a_sub_tick(KilnOwner, int32_t, KilnTickFn, void*, KilnHandle* h) { return *h = 1, KILN_OK; }
KilnResult KILN_CALL a_sub_log(KilnOwner, KilnLogLineFn, void*, KilnHandle* h) { return *h = 1, KILN_OK; }
KilnResult KILN_CALL a_sub_world(KilnOwner, KilnWorldEventFn, void*, KilnHandle* h) { return *h = 1, KILN_OK; }
bool KILN_CALL a_on_tick() { return true; }
const void* KILN_CALL a_service(KilnStr n, uint32_t) {
    const std::string s(n.ptr, n.len);
    if (s == KILN_GATE_INTERNAL_SERVICE) return &kGate;
    if (s == KILN_TYPES_SERVICE) return fake_pickup_types::types();
    if (s == KILN_WORLD_SERVICE) return &kWorld;
    return nullptr;
}
KilnResult KILN_CALL a_register(KilnOwner, KilnStr, const void*) { return KILN_OK; }
uint32_t KILN_CALL a_side() { return KILN_SIDE_SERVER; }
KilnApi make_api() {
    KilnApi a{};
    a.size = sizeof a;
    a.abi_version = KILN_ABI_VERSION;
    a.log = &a_log;
    a.feature = &a_feature;
    a.path = &a_path;
    a.subscribe_tick = &a_sub_tick;
    a.subscribe_log = &a_sub_log;
    a.subscribe_world = &a_sub_world;
    a.on_tick_thread = &a_on_tick;
    a.service = &a_service;
    a.register_service = &a_register;
    a.side = &a_side;
    return a;
}
KilnApi g_fake_api = make_api();

// ---- helpers ----
const KilnSpawnApi& table() { return kTable; }
KilnStr ks(const char* s) { return KilnStr{s, std::strlen(s)}; }

struct Got {
    KilnResult rc = KILN_OK;
    KilnSpawnOrigin o{};
};
Got origin_of(KilnEntity e) {
    Got g;
    g.o.size = sizeof g.o;
    g.rc = table().header.size >= offsetof(KilnSpawnApi, origin) + sizeof(void*) && table().origin
               ? table().origin(e, &g.o)
               : KILN_ERR_UNAVAILABLE;
    return g;
}
bool spawned_by(KilnEntity e, const char* mod, KilnOwner owner, uint32_t flags, std::string* why) {
    const Got g = origin_of(e);
    char buf[256];
    std::snprintf(buf, sizeof buf, "rc %d state %u owner %llu flags %u mod '%s'", g.rc, g.o.state,
                  static_cast<unsigned long long>(g.o.owner), g.o.flags, g.o.mod);
    *why = buf;
    return g.rc == KILN_OK && g.o.state == KILN_SPAWN_ORIGIN_SPAWNED && std::string(g.o.mod) == mod && g.o.owner == owner &&
           g.o.flags == flags;
}
uint32_t state_of(KilnEntity e) { return origin_of(e).o.state; }

void world_event(uint32_t event, uint32_t session) {
    KilnWorldEvent ev{};
    ev.size = sizeof ev;
    ev.event = event;
    ev.kind = KILN_WORLD_SERVER;
    ev.session = session;
    on_world(&ev, nullptr);
}

const char* kWolf = "Animal_Wildlife_Wolf_OT";
KilnSpawnRequest wolf_request(uint32_t flags, const char* origin, const KilnSpawnComponent* comps = nullptr, uint32_t n = 0) {
    KilnSpawnRequest r{};
    r.size = sizeof r;
    r.template_name = ks(kWolf);
    r.position = KilnVec3{1, 2, 3};
    r.flags = flags;
    r.tag = ks("emf");
    r.origin = ks(origin);
    r.components = comps;
    r.component_count = n;
    return r;
}

// ---- the pure check and the records ----
namespace so = kspawn::origin;
void test_check_and_registry() {
    using so::Now, so::Record, so::Registry, so::Verdict, so::kMaxRecords, so::marker;
    Record r;
    r.entity = 5001, r.session = 1, r.spawn_time = marker(kNow, 3), r.own_marker = true, r.has_ref = true, r.generation = 4;
    Now n;
    n.status = Now::Alive, n.generation = 4, n.has_spawn_time = true, n.spawn_time = r.spawn_time;
    check(so::check(r, n) == Verdict::Spawned, "check: same generation and Kiln's SpawnTime marker: spawned");
    Now other_gen = n;
    other_gen.generation = 5;
    check(so::check(r, other_gen) == Verdict::Gone, "check: another generation under the id: gone");
    Now game_time = n;
    game_time.spawn_time = kNow;  // a whole tick: what the game writes
    check(so::check(r, game_time) == Verdict::Gone, "check: the game's SpawnTime under the id: gone");
    Now none = n;
    none.has_spawn_time = false;
    check(so::check(r, none) == Verdict::Gone, "check: no SpawnTime (a save-loaded entity): gone");
    for (auto s : {Now::Absent, Now::Stale}) {
        Now x = n;
        x.status = s;
        check(so::check(r, x) == Verdict::Gone, std::string("check: ") + (s == Now::Absent ? "absent" : "stale") + ": gone");
    }
    for (auto s : {Now::Unreadable, Now::Unavailable}) {
        Now x = n;
        x.status = s;
        check(so::check(r, x) == Verdict::Unchecked, std::string("check: ") + (s == Now::Unreadable ? "unreadable" : "reads off") + ": unchecked, never spawned");
    }
    Record no_ref = r;
    no_ref.has_ref = false;
    check(so::check(no_ref, other_gen) == Verdict::Spawned, "check: no generation recorded: Kiln's marker alone proves it");
    Record own = r;
    own.own_marker = false;
    check(so::check(own, n) == Verdict::Spawned, "check: the caller's own SpawnTime with the generation: spawned");
    own.has_ref = false;
    check(so::check(own, n) == Verdict::Unchecked, "check: the caller's own SpawnTime without a generation: unchecked");
    check(marker(kNow, 0) == kNow + 1 && marker(kNow, 996) == kNow + 997 && marker(kNow, 997) == kNow + 1,
          "marker: ECS now + 1..997 ns, never the whole tick itself");

    Registry reg;
    Record a = r;
    a.made_at = 1;
    const uint64_t s1 = reg.add(a);
    Record got;
    check(reg.find(5001, 1, &got) && got.seq == s1, "registry: found in its session");
    check(!reg.find(5001, 2, &got) && !reg.find(5001, 0, &got), "registry: never for another session (or none)");
    Record b = a;
    b.generation = 9;
    const uint64_t s2 = reg.add(b);
    check(reg.size() == 1 && reg.find(5001, 1, &got) && got.generation == 9, "registry: a new record of the same id replaces it");
    check(!reg.drop_if(5001, s1) && reg.size() == 1, "registry: drop_if of the replaced record leaves the new one");
    check(reg.drop_if(5001, s2) && reg.size() == 0, "registry: drop_if of the record itself drops it");
    for (uint32_t i = 0; i < kMaxRecords + 3; ++i) {
        Record x = a;
        x.entity = 10000 + i;
        x.made_at = i;
        reg.add(x);
    }
    check(reg.size() == kMaxRecords && reg.evicted() == 3 && !reg.find(10000, 1, &got) && !reg.find(10002, 1, &got) &&
              reg.find(10003, 1, &got),
          "registry: past " + std::to_string(kMaxRecords) + " the oldest go first (" + std::to_string(reg.evicted()) + " evicted)");
    const auto first = reg.next_for_sweep(512, 1e18);
    const auto second = reg.next_for_sweep(512, 1e18);
    check(first.size() == 512 && second.size() == 512 && first.front().entity == 10003 && second.front().entity == 10003 + 512,
          "registry: the sweep goes round, oldest first, on from where it stopped");
    const auto young = reg.next_for_sweep(512, 3.5);
    check(young.empty(), "registry: the sweep examines at most its budget, including young records");
    reg.clear();
    check(reg.size() == 0 && !reg.find(10003, 1, &got), "registry: clear");
    for (uint32_t i = 0; i < 4; ++i) {
        Record x = a;
        x.entity = 20000 + i;
        x.made_at = i < 2 ? 100 : 1;
        reg.add(x);
    }
    const auto skipped = reg.next_for_sweep(2, 50);
    const auto aged = reg.next_for_sweep(2, 50);
    check(skipped.empty() && aged.size() == 2 && aged.front().entity == 20002,
          "registry: young records consume the budget; the next sweep resumes after them");
}

// ---- every create path ----
std::string why;
// the condition first, then the message with what spawned_by() saw (a function's arguments are unsequenced)
#define CHECKW(cond, msg)                         \
    do {                                          \
        const bool ok_ = (cond);                  \
        check(ok_, std::string(msg) + why);       \
    } while (0)
void test_paths() {
    KilnEntity e = 0;
    // Kiln.Spawn's Spawn.Item: spawn_item, tracked, origin = the calling mod's id
    check(table().spawn_item(722268629, 5, KilnVec3{1, 2, 3}, 0, 0, ks(""), ks("auto.loot.test"), &e) == KILN_OK && e,
          "Spawn.Item's call (spawn_item, tracked) spawns");
    CHECKW(spawned_by(e, "auto.loot.test", 0, 0, &why), "Spawn.Item: SPAWNED, the mod it named, no owner: ");
    Ent ent;
    get(e, &ent);
    const Got g = origin_of(e);
    check(g.o.stamp == kiln::entitystamp::spawn(true, ent.spawn_time, 0) && kiln::entitystamp::place_of(g.o.stamp) == 3 &&
              ent.spawn_time > kNow && ent.spawn_time <= kNow + 997,
          "its stamp is Kiln.Spawn's EntityRef serial of the entity (place 3, its SpawnTime: Kiln's marker)");

    // EMF give_item (api_game.cpp): spawn_item(item, count, p, 0, NO_TRACK, "emf", "emf:<package>")
    KilnEntity g1 = 0, g2 = 0;
    check(table().spawn_item(722268629, 3, KilnVec3{1, 2, 3}, 0, KILN_SPAWN_NO_TRACK, ks("emf"), ks("emf:spawn-test"), &g1) == KILN_OK &&
              table().spawn_item(722268629, 3, KilnVec3{1, 2, 3}, 0, KILN_SPAWN_NO_TRACK, ks("emf"), ks("emf:spawn-test"), &g2) == KILN_OK,
          "EMF give_item's call (spawn_item, NO_TRACK) spawns");
    CHECKW(spawned_by(g1, "emf:spawn-test", 0, KILN_SPAWN_NO_TRACK, &why), "EMF give_item (NO_TRACK): SPAWNED, emf:<package>: ");
    Ent e1, e2;
    get(g1, &e1), get(g2, &e2);
    check(e1.has_spawn_time && e2.has_spawn_time && e1.spawn_time == kNow && e2.spawn_time == kNow,
          "NO_TRACK preserves the shipped ECS-now SpawnTime for game lifetime and decay consumers");

    // EMF spawn_ex (api_spawn.cpp do_spawn + spawn_as): spawn_by(package sub-owner, NO_TRACK|TRANSIENT, components,
    // tag "emf", origin "emf:<package>")
    uint32_t bytes = 42;
    const KilnSpawnComponent comp{0x12345678u, 0, &bytes, sizeof bytes};
    KilnSpawnRequest ex = wolf_request(KILN_SPAWN_NO_TRACK | KILN_SPAWN_TRANSIENT, "emf:spawn-test", &comp, 1);
    check(table().spawn_by(91, &ex, &e) == KILN_OK && e, "EMF spawn_ex's call (spawn_by, NO_TRACK|TRANSIENT, a component) spawns");
    CHECKW(spawned_by(e, "emf:spawn-test", 91, KILN_SPAWN_NO_TRACK | KILN_SPAWN_TRANSIENT, &why),
          "EMF spawn_ex: SPAWNED, its sub-owner and emf:<package>: ");
    // EMF buffs / orders / Kiln's survivors: spawn (no owner) with an origin text
    KilnSpawnRequest plain = wolf_request(0, "kiln.survivors");
    CHECKW(table().spawn(&plain, &e) == KILN_OK && spawned_by(e, "kiln.survivors", 0, 0, &why), "spawn with an origin: ");
    KilnSpawnRequest anon = wolf_request(0, "");
    CHECKW(table().spawn(&anon, &e) == KILN_OK && spawned_by(e, "", 0, 0, &why),
          "spawn naming no origin: SPAWNED by Kiln, mod \"\" (the caller said none): ");
    // spawn_by naming no origin: the owner's mod
    CHECKW(table().spawn_by(77, &anon, &e) == KILN_OK && spawned_by(e, "raids", 77, 0, &why), "spawn_by without an origin: its owner's mod: ");
    // the Gate's worldState.spawn action (owner 77, mod "raids")
    static std::string json;
    json = std::string(R"({"template":")") + kWolf + R"(","position":[10,20,30],"tag":"g9"})";
    KilnGateBindWrite w{};
    w.size = sizeof w;
    w.bind = KILN_GATE_BIND_ACTION;
    w.owner = 77;
    w.ticket = 31;
    w.step = 1;
    w.json = KilnStr{json.data(), json.size()};
    KilnGateResult r{};
    r.size = sizeof r;
    r.outcome = KILN_GATE_APPLIED;
    char receipt[256] = "";
    part_action(nullptr, 1, &w, receipt, sizeof receipt, &r);
    const char* at = std::strstr(receipt, "\"entity\":\"e:");
    const KilnEntity gate_e = at ? static_cast<KilnEntity>(std::strtoul(at + 12, nullptr, 10)) : 0;
    CHECKW(r.outcome == KILN_GATE_APPLIED && gate_e && spawned_by(gate_e, "raids", 77, 0, &why), "the Gate's spawn action: its owner and mod: ");
    // a caller's own SpawnTime (SpawnOptions.Components, NO_TRACK only): its value is what the check compares
    int64_t own = kNow;  // the caller chose a whole tick, a value the game writes too
    const KilnSpawnComponent own_time{kSpawnTime, 0, &own, sizeof own};
    KilnSpawnRequest with_time = wolf_request(KILN_SPAWN_NO_TRACK, "own.time", &own_time, 1);
    CHECKW(table().spawn(&with_time, &e) == KILN_OK && get(e, &ent) && ent.spawn_time == kNow &&
              spawned_by(e, "own.time", 0, KILN_SPAWN_NO_TRACK, &why),
          "a caller's own SpawnTime: SPAWNED while the generation proves it: ");
    check(origin_of(999999).rc == KILN_ERR_NOT_FOUND && state_of(999999) == KILN_SPAWN_ORIGIN_NONE, "an id kiln.spawn never made: NONE");
    check(origin_of(3).o.state == KILN_SPAWN_ORIGIN_NONE, "a player id: NONE");
    KilnSpawnOrigin small{};
    small.size = sizeof small - 1;
    check(table().origin(e, nullptr) == KILN_ERR_INVALID_ARGUMENT && table().origin(e, &small) == KILN_ERR_INVALID_ARGUMENT,
          "origin: out NULL or too small: INVALID_ARGUMENT");
    check(table().capabilities() & KILN_SPAWN_CAP_ORIGIN, "capabilities: KILN_SPAWN_CAP_ORIGIN with kiln.world's reads on");
}

// ---- the record holds only while the entity is the one made ----
void test_identity() {
    KilnEntity e = 0;
    // despawned by the game (a LifeTime, a pickup that went): GONE, then NONE (dropped)
    check(table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, KILN_SPAWN_NO_TRACK, ks("emf"), ks("emf:spawn-test"), &e) == KILN_OK, "spawned");
    erase(e);
    const Got gone = origin_of(e);
    check(gone.rc == KILN_ERR_NOT_FOUND && gone.o.state == KILN_SPAWN_ORIGIN_GONE && gone.o.mod[0] == 0 && gone.o.owner == 0,
          "despawned: GONE, nothing else filled in");
    check(state_of(e) == KILN_SPAWN_ORIGIN_NONE, "then NONE: the record was dropped");

    // the id given to another entity: another generation (the game's create; same SpawnTime even)
    check(table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, KILN_SPAWN_NO_TRACK, ks("emf"), ks("emf:spawn-test"), &e) == KILN_OK, "spawned");
    Ent was;
    get(e, &was);
    put(e, Ent{was.generation + 1, true, was.spawn_time});
    check(state_of(e) == KILN_SPAWN_ORIGIN_GONE, "the id reused with another generation: GONE");

    // the id given to the game's own entity (same generation, the game's whole-tick SpawnTime)
    check(table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, 0, ks(""), ks("auto.loot.test"), &e) == KILN_OK, "spawned");
    get(e, &was);
    put(e, Ent{was.generation, true, kNow});
    check(state_of(e) == KILN_SPAWN_ORIGIN_GONE, "the id reused by a game entity (its SpawnTime): GONE");
    check(table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, 0, ks(""), ks("auto.loot.test"), &e) == KILN_OK, "spawned");
    get(e, &was);
    put(e, Ent{was.generation, false, 0});
    check(state_of(e) == KILN_SPAWN_ORIGIN_GONE, "the id reused by an entity without a SpawnTime (save-loaded): GONE");

    // Kiln spawns again under the id: the new record answers
    check(table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, 0, ks(""), ks("first.mod"), &e) == KILN_OK, "spawned");
    erase(e);
    g_force_id = e;
    g_next_generation = 2;
    KilnEntity again = 0;
    check(table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, KILN_SPAWN_NO_TRACK, ks("emf"), ks("emf:other"), &again) == KILN_OK &&
              again == e,
          "a second Kiln spawn under the same id");
    g_next_generation = 1;
    CHECKW(spawned_by(e, "emf:other", 0, KILN_SPAWN_NO_TRACK, &why), "it answers the second spawn's maker, never the first's: ");

    // another world: kiln.world's session changed (an older core without kiln.spawn's world events)
    check(table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, 0, ks(""), ks("auto.loot.test"), &e) == KILN_OK, "spawned");
    {
        std::lock_guard lock(g_mu);
        ++g_world_session;
    }
    check(state_of(e) == KILN_SPAWN_ORIGIN_GONE, "kiln.world's server world changed under the record: GONE");

    // a world restart: the records are dropped at STOPPING / STARTED, even if an entity under the id looked the same
    check(table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, 0, ks(""), ks("auto.loot.test"), &e) == KILN_OK, "spawned");
    world_event(KILN_WORLD_STOPPING, 1);
    world_event(KILN_WORLD_STARTED, 2);
    g_world_running = true;
    check(state_of(e) == KILN_SPAWN_ORIGIN_NONE && g_origins.size() == 0, "after a world restart: NONE, every record dropped");
    CHECKW(table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, 0, ks(""), ks("next.world"), &e) == KILN_OK &&
              spawned_by(e, "next.world", 0, 0, &why),
          "spawns in the next world are recorded in it: ");

    // Kiln's destroy and cleanup drop the record
    check(table().destroy(e) == KILN_OK && state_of(e) == KILN_SPAWN_ORIGIN_NONE, "destroy: the record is dropped");
    check(table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, 0, ks("ot-clean"), ks("clean.mod"), &e) == KILN_OK, "spawned");
    KilnSpawnCleanup c{};
    c.size = sizeof c;
    check(table().cleanup(ks("ot-clean"), ks("clean.mod"), &c) == KILN_OK && state_of(e) == KILN_SPAWN_ORIGIN_NONE,
          "cleanup: the record is dropped");
}

// A world reset, destroy or replacement after the component read invalidates the copied record too.
void test_inflight_invalidation() {
    for (int mode = 0; mode < 3; ++mode) {
        KilnEntity e = 0;
        check(table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, 0, ks(""), ks("old.mod"), &e) == KILN_OK,
              "spawned for an in-flight origin check");
        static KilnEntity victim;
        victim = e;
        if (mode == 0) g_after_snapshot = [] {
            world_event(KILN_WORLD_STOPPING, 2);
            world_event(KILN_WORLD_STARTED, 20);
            g_world_running = true;
        };
        if (mode == 1) g_after_snapshot = [] { table().destroy(victim); };
        if (mode == 2) g_after_snapshot = [] {
            so::Record replacement;
            g_origins.find(victim, g_origin_session.load(), &replacement);
            so::set_mod(&replacement, "new.mod", 7);
            g_origins.add(replacement);
        };
        const Got got = origin_of(e);
        check(got.rc != KILN_OK && got.o.state != KILN_SPAWN_ORIGIN_SPAWNED && got.o.mod[0] == 0,
              mode == 0 ? "world restart during origin read never returns the old maker"
              : mode == 1 ? "destroy during origin read never returns SPAWNED"
                          : "record replacement during origin read never returns the old maker");
    }
}

// ---- reads off or failing: UNCHECKED, never SPAWNED ----
void test_unchecked() {
    KilnEntity e = 0, own_e = 0;
    g_reads = false;
    check(!(table().capabilities() & KILN_SPAWN_CAP_ORIGIN), "capabilities: no KILN_SPAWN_CAP_ORIGIN with kiln.world's reads off");
    check(table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, KILN_SPAWN_NO_TRACK, ks("emf"), ks("emf:spawn-test"), &e) == KILN_OK,
          "spawned with the reads off");
    int64_t own = kNow;
    const KilnSpawnComponent own_time{kSpawnTime, 0, &own, sizeof own};
    KilnSpawnRequest with_time = wolf_request(KILN_SPAWN_NO_TRACK, "own.time", &own_time, 1);
    check(table().spawn(&with_time, &own_e) == KILN_OK, "spawned with its own SpawnTime, the reads off");
    const Got off = origin_of(e);
    check(off.rc == KILN_ERR_UNAVAILABLE && off.o.state == KILN_SPAWN_ORIGIN_UNCHECKED && off.o.mod[0] == 0,
          "reads off: UNCHECKED (UNAVAILABLE), nothing claimed");
    g_reads = true;
    check(state_of(e) == KILN_SPAWN_ORIGIN_UNCHECKED,
          "NO_TRACK made without a generation stays UNCHECKED when reads return");
    check(state_of(own_e) == KILN_SPAWN_ORIGIN_UNCHECKED, "a caller's own SpawnTime made without a generation: UNCHECKED, never SPAWNED");
    Ent was;
    get(e, &was);
    put(e, Ent{was.generation + 1, true, kNow});
    check(state_of(e) == KILN_SPAWN_ORIGIN_UNCHECKED,
          "NO_TRACK id reuse with the same ECS time and no recorded generation never claims SPAWNED");
    check(table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, 0, ks(""), ks("auto.loot.test"), &e) == KILN_OK, "spawned");
    g_open_rc = KILN_ECS_ERR_UNREADABLE;
    check(state_of(e) == KILN_SPAWN_ORIGIN_UNCHECKED, "a read that fails: UNCHECKED");
    g_open_rc = KILN_OK;
    check(state_of(e) == KILN_SPAWN_ORIGIN_SPAWNED, "and the record is kept for the next ask");
}

// ---- the sweep drops records of entities gone ----
void test_sweep() {
    world_event(KILN_WORLD_STARTED, 3);
    g_world_running = true;
    const uint32_t session = g_origin_session.load();
    KilnEntity live = 0;
    check(table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, 0, ks(""), ks("auto.loot.test"), &live) == KILN_OK, "spawned");
    kspawn::origin::Record old;
    old.session = session, old.own_marker = true, old.spawn_time = kspawn::origin::marker(kNow, 1), old.made_at = now_s() - 60;
    for (uint32_t id = 90001; id <= 90003; ++id) {  // three records of entities long gone
        old.entity = id;
        g_origins.add(old);
    }
    old.entity = 90004, old.made_at = now_s();  // and one made just now, of an entity not there either
    g_origins.add(old);
    const size_t before = g_origins.size();
    g_last_origin_sweep = 0;
    KilnTickInfo t{};
    t.size = sizeof t;
    t.step = 1;
    g_last_refresh = now_s();
    on_pre(&t, nullptr);
    check(before == 5 && g_origins.size() == 2 && state_of(live) == KILN_SPAWN_ORIGIN_SPAWNED,
          "the Pre's sweep drops the old records of entities gone, keeps the young one and the live entity's (" +
              std::to_string(before) + " -> " + std::to_string(g_origins.size()) + ")");
}

// ---- any thread: origin() while the tick thread spawns and destroys ----
void test_any_thread() {
    const uint32_t first = g_next_entity.load() + 1;
    std::atomic<bool> stop{false};
    std::atomic<int> asked{0}, wrong{0};
    std::thread reader([&] {
        while (!stop.load()) {
            for (uint32_t id = first; id <= g_next_entity.load(); ++id) {
                KilnSpawnOrigin o{};
                o.size = sizeof o;
                const KilnResult rc = table().origin(id, &o);
                ++asked;
                if (rc == KILN_OK && (std::strcmp(o.mod, "thread.mod") != 0 || o.flags != KILN_SPAWN_NO_TRACK)) ++wrong;
            }
        }
    });
    int made = 0;
    for (int i = 0; i < 2000; ++i) {
        KilnEntity e = 0;
        if (table().spawn_item(722268629, 1, KilnVec3{1, 2, 3}, 0, KILN_SPAWN_NO_TRACK, ks("t"), ks("thread.mod"), &e) == KILN_OK) ++made;
        if (i % 3 == 0) table().destroy(e);
        if (i % 5 == 0) erase(e);
    }
    stop = true;
    reader.join();
    check(made == 2000 && asked > 0 && wrong == 0,
          "origin() on another thread while 2000 spawns run: " + std::to_string(asked.load()) + " asks, none torn");
}

}  // namespace ot

int main() {
    std::setvbuf(stdout, nullptr, _IONBF, 0);
    g_data_dir = (std::filesystem::temp_directory_path() / ("kiln-spawn-origin-" + std::to_string(::getpid()))).string();
    std::filesystem::create_directories(g_data_dir);
    KilnPluginInfo info{};
    info.size = sizeof info;
    const KilnResult rc = kiln_plugin_main(&g_fake_api, 42, &info);
    if (info.on_ready) info.on_ready(info.user);
    if (rc != KILN_OK || !g_ok) return std::printf("origin_test: kiln.spawn did not start (%d)\n", rc), 1;
    g_started = true;
    g_world_running = true;
    kspawn::TemplateRow wolf, generic;
    wolf.guid = kspawn::Guid{};
    wolf.guid.b[0] = 0x77, wolf.guid.b[15] = 0x01;
    wolf.name = kWolf;
    wolf.flags_known = true, wolf.transform = true;
    kspawn::Guid::parse("a56d2777-daf1-4164-90d4-b7b12749c723", &generic.guid);
    generic.name = "Base_LootPickup_Generic_Gravity";
    generic.flags_known = true, generic.transform = true;
    kspawn::game::g_engine = {wolf, generic};
    catalog::merge_engine(kspawn::game::g_engine);
    fake_pickup_types::g_build = &fake_pickup_types::kNew;
    resolve_pickup();
    world_event(KILN_WORLD_STARTED, 1);
    g_world_running = true;
    check(table().header.size == sizeof(KilnSpawnApi) && table().header.size >= offsetof(KilnSpawnApi, origin) + sizeof(void*),
          "kiln.spawn's table carries origin (" + std::to_string(table().header.size) + " bytes)");
    test_check_and_registry();
    test_paths();
    test_identity();
    test_inflight_invalidation();
    test_unchecked();
    test_sweep();
    test_any_thread();
    tracker::flush(2000);
    std::error_code ec;
    std::filesystem::remove_all(g_data_dir, ec);
    std::printf("origin_test: %d passed, %d failed\n", passes, failures);
    return failures ? 1 : 0;
}
