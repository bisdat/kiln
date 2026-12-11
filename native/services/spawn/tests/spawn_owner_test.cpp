// SPDX-License-Identifier: MIT
// kiln.spawn deterministic spawn-ownership tests (Ask 1: broken ImpactHierarchy actor spawns like thrown totems,
// Impact VM spawns with unbound args[0], Buff/Skill/Gem/Weapon chains, multi-hop root resolution, Pre listeners,
// co-op world_tag discrimination, entity ID recycling, world restart reset, 65536 eviction, ECS fallback, threads).
// Host only: compiles real spawn.cpp, catalog.cpp, tracker.cpp against a fake engine.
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
#include "spawn_owner.h"
#include "services/kiln_saves.h"
#include "services/kiln_spawn.h"
#include "services/kiln_world.h"
#include "tracker.h"
#include "../time/include/kiln_worldstate.h"
#include "host/guid_host.h"

#undef __try
#define __try
#define __except(x) if (false)
#define EXCEPTION_EXECUTE_HANDLER 1
#include "../spawn.cpp"

#include <unistd.h>

#include "host/fake_pickup_types.h"

namespace sot {
int failures = 0, passes = 0;
void check(bool ok, const std::string& what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what.c_str());
    ok ? ++passes : ++failures;
}

struct FakeComp {
    uint32_t hash;
    std::vector<uint8_t> bytes;
};

struct Ent {
    bool has_tmpl = false;
    kspawn::Guid tmpl{};
    uint32_t parent = 0;
    uint32_t generation = 1;
    std::vector<FakeComp> comps;
};

std::mutex g_mu;
std::map<uint32_t, Ent> g_ents;
std::vector<kspawn::TemplateRow> g_engine;
std::atomic<bool> g_on_tick_flag{true};
std::atomic<bool> g_owner_cap{true};
uint64_t g_world_session = 11;
kspawn::owner::Registry* g_reg = nullptr;

kspawn::Guid make_guid(uint32_t v, uint8_t tag = 0xAA) {
    kspawn::Guid g{};
    g.b[0] = static_cast<uint8_t>(v);
    g.b[1] = static_cast<uint8_t>(v >> 8);
    g.b[2] = static_cast<uint8_t>(v >> 16);
    g.b[3] = static_cast<uint8_t>(v >> 24);
    g.b[15] = tag;
    return g;
}

void put_ent(uint32_t id, Ent e) {
    std::lock_guard lock(g_mu);
    g_ents[id] = std::move(e);
}

void erase_ent(uint32_t id) {
    std::lock_guard lock(g_mu);
    g_ents.erase(id);
}

std::vector<uint8_t> make_despawn_link(uint32_t parent, uint32_t on_death = 1) {
    std::vector<uint8_t> b(8, 0);
    std::memcpy(b.data(), &parent, 4);
    std::memcpy(b.data() + 4, &on_death, 4);
    return b;
}

std::vector<uint8_t> make_owner_rel(uint32_t owner) {
    std::vector<uint8_t> b(4, 0);
    std::memcpy(b.data(), &owner, 4);
    return b;
}

std::vector<uint8_t> make_impact_hier(uint32_t parent, uint32_t root, uint32_t pide = 0, uint32_t perm = 0) {
    std::vector<uint8_t> b(16, 0);
    std::memcpy(b.data(), &parent, 4);
    std::memcpy(b.data() + 4, &root, 4);
    std::memcpy(b.data() + 8, &pide, 4);
    std::memcpy(b.data() + 12, &perm, 4);
    return b;
}

std::vector<uint8_t> make_item_config(uint32_t used_item, uint32_t ammo_item, uint32_t perk_id = 0) {
    std::vector<uint8_t> b(44, 0);
    std::memcpy(b.data() + 8, &used_item, 4);
    std::memcpy(b.data() + 28, &ammo_item, 4);
    std::memcpy(b.data() + 40, &perk_id, 4);
    return b;
}

std::vector<uint8_t> make_skill_id(uint32_t skill) {
    std::vector<uint8_t> b(4, 0);
    std::memcpy(b.data(), &skill, 4);
    return b;
}

std::vector<uint8_t> make_impact_comp(uint32_t program_id, uint32_t impact_id) {
    std::vector<uint8_t> b(24, 0);
    std::memcpy(b.data() + 16, &program_id, 4);
    std::memcpy(b.data() + 20, &impact_id, 4);
    return b;
}
}  // namespace sot

using namespace sot;

namespace kspawn::game {
bool init(const KilnApi*, KilnOwner, std::string&) { return true; }
bool can_destroy() { return true; }
bool can_list_templates() { return true; }
bool can_list_entities() { return false; }
bool world_ready() { return true; }
bool world_from_core() { return true; }
int64_t ecs_now() { return 1000000000000ll; }
int64_t tick_period() { return 16666667; }
bool can_track_owner() { return g_owner_cap.load(); }
void attach_owner_registry(kspawn::owner::Registry* reg) { g_reg = reg; }
uint64_t server_world_tag() { return 0; }
uint32_t create(const Guid&, const SpawnComponent*, size_t, unsigned long* fault) {
    *fault = 0;
    return 999999;
}
bool destroy(uint32_t, unsigned long* fault) {
    *fault = 0;
    return true;
}
bool transform(uint32_t id, WorldTransform* xf) {
    std::lock_guard lock(g_mu);
    if (g_ents.find(id) == g_ents.end()) return false;
    *xf = WorldTransform{};
    return true;
}
bool component(uint32_t id, uint32_t hash, void** data, uint64_t* size) {
    static thread_local std::vector<uint8_t> scratch;
    std::lock_guard lock(g_mu);
    auto it = g_ents.find(id);
    if (it == g_ents.end()) return false;
    for (const FakeComp& c : it->second.comps) {
        if (c.hash == hash) {
            scratch = c.bytes;
            *data = scratch.data();
            *size = scratch.size();
            return true;
        }
    }
    return false;
}
bool entity_template(uint32_t id, Guid* tmpl, uint32_t* parent) {
    std::lock_guard lock(g_mu);
    auto it = g_ents.find(id);
    if (it == g_ents.end() || !it->second.has_tmpl) return false;
    *tmpl = it->second.tmpl;
    *parent = it->second.parent;
    return true;
}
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
}  // namespace kspawn::game

namespace sot {
std::atomic<uint32_t> g_in_program{0};
uint32_t KILN_CALL w_in_program() { return g_in_program.load(); }
uint32_t KILN_CALL w_caps() { return static_cast<uint32_t>(KILN_WORLD_CAP_ECS_READ); }
KilnResult KILN_CALL w_open(KilnOwner, uint64_t epoch, uint32_t kind, uint64_t expected, KilnEntity e, KilnObjectRef* out) {
    if (!out || kind != KILN_WORLD_SERVER) return KILN_ERR_UNAVAILABLE;
    if (expected && expected != g_world_session) return KILN_ECS_ERR_STALE;
    std::lock_guard lock(g_mu);
    auto it = g_ents.find(e);
    if (it == g_ents.end()) return KILN_ERR_NOT_FOUND;
    *out = KilnObjectRef{sizeof(KilnObjectRef), e, it->second.generation, kind, g_world_session, 0, epoch};
    return KILN_OK;
}
KilnResult KILN_CALL w_snap(KilnOwner, const KilnObjectRef*, uint32_t, void*, uint32_t, uint32_t* req) {
    if (req) *req = 0;
    return KILN_ERR_NOT_FOUND;
}
KilnWorldApi make_world() {
    KilnWorldApi w{};
    w.header = {sizeof(KilnWorldApi), KILN_WORLD_VERSION};
    w.capabilities = &w_caps;
    w.entity_open = &w_open;
    w.ecs_snapshot = &w_snap;
    w.in_program = &w_in_program;
    return w;
}
const KilnWorldApi kWorld = make_world();

std::string g_data_dir;
std::vector<std::string> g_log;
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
bool KILN_CALL a_on_tick() { return g_on_tick_flag.load(); }
const void* KILN_CALL a_service(KilnStr n, uint32_t) {
    const std::string s(n.ptr, n.len);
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

void emit_create(uint32_t id, const kspawn::Guid& tmpl, const std::vector<kspawn::owner::RawComp>& raw,
                 const kspawn::owner::Hint& hint, uint64_t world_tag = 0x1111, uint64_t step = 10) {
    Ent e;
    e.has_tmpl = true;
    e.tmpl = tmpl;
    for (const auto& r : raw) {
        const auto* p = static_cast<const uint8_t*>(r.data);
        e.comps.push_back({r.hash, std::vector<uint8_t>(p, p + r.size)});
    }
    put_ent(id, std::move(e));

    kspawn::owner::CaptureIn cap;
    cap.world_tag = world_tag;
    cap.spawned = id;
    cap.session = g_origin_session.load();
    std::memcpy(cap.tmpl.b, tmpl.b, 16);
    cap.step = step;
    cap.now_s = now_s();
    cap.comps = kspawn::owner::parse_comps(raw.data(), raw.size());
    cap.hint = hint;
    g_reg->on_create(cap);
}

struct EventLog {
    std::vector<KilnSpawnOwnerEvent> events;
};

void KILN_CALL on_owner_ev(const KilnSpawnOwnerEvent* ev, void* user) {
    if (ev && user) static_cast<EventLog*>(user)->events.push_back(*ev);
}
}  // namespace sot

int main() {
    namespace fs = std::filesystem;
    const fs::path tmp = fs::temp_directory_path() / ("kiln-spawn-owner-test-" + std::to_string(getpid()));
    fs::create_directories(tmp);
    g_data_dir = tmp.string();

    const kspawn::Guid fire_proj_g = make_guid(0x101);
    const kspawn::Guid fire_totem_g = make_guid(0x102);
    const kspawn::Guid ice_proj_g = make_guid(0x201);
    const kspawn::Guid ice_totem_g = make_guid(0x202);
    const kspawn::Guid shot_g = make_guid(0x301);
    const kspawn::Guid skull_g = make_guid(0x401);
    const kspawn::Guid buff_g = make_guid(0x501);
    const kspawn::Guid enemy_g = make_guid(0x601);
    const kspawn::Guid client_bogus_g = make_guid(0x999);

    auto reg_tmpl = [](const kspawn::Guid& g, const char* nm) {
        kspawn::TemplateRow r{};
        r.guid = g;
        r.name = nm;
        r.family = 0;
        g_engine.push_back(r);
    };
    reg_tmpl(fire_proj_g, "Projectile_Thrown_Totem_Fire");
    reg_tmpl(fire_totem_g, "Player_Ally_Totem_Projectile_Fire");
    reg_tmpl(ice_proj_g, "Projectile_Thrown_Totem_Ice");
    reg_tmpl(ice_totem_g, "Player_Ally_Totem_Projectile_Ice");
    reg_tmpl(shot_g, "Impact_Totem_Shot_Shared");
    reg_tmpl(skull_g, "Player_Ally_Gem_Skull");
    reg_tmpl(buff_g, "Buff_Totem_Burn");

    KilnPluginInfo pinfo{};
    pinfo.size = sizeof pinfo;
    check(kiln_plugin_main(&g_fake_api, 42, &pinfo) == KILN_OK, "kiln_plugin_main initializes");
    check(g_reg != nullptr, "owner registry attached to game");
    check((kTable.capabilities() & KILN_SPAWN_CAP_OWNER) != 0, "capabilities sets KILN_SPAWN_CAP_OWNER");

    KilnWorldEvent start{};
    start.size = sizeof start;
    start.event = KILN_WORLD_STARTED;
    start.kind = KILN_WORLD_SERVER;
    start.session = 1;
    start.world = 0x1000;
    on_world(&start, nullptr);
    KilnTickInfo tick{};
    tick.size = sizeof tick;
    tick.step = 1;
    tick.world_kind = KILN_WORLD_SERVER;
    on_pre(&tick, nullptr);  // loads engine templates and starts world session

    EventLog evlog;
    check(kTable.set_owner_listener(77, &on_owner_ev, &evlog) == KILN_OK, "set_owner_listener registers cleanly");

    // 1. Two players standing on identical coords throw Fire Totem (10001) and Ice Totem (10002),
    //    both with breakImpactHierarchy=true (no DespawnLink / OwnerRelationship) and shared shot ProgramId 996880756.
    constexpr uint32_t kProgTotemShot = 996880756u;  // 0x3b6b3174
    {
        kspawn::owner::Hint throw1{};
        throw1.active = true;
        throw1.source_kind = KILN_SPAWN_OWNER_SOURCE_ACTOR;
        throw1.spawner = 1;  // Player 1
        throw1.item_id = 10001;
        throw1.flags = KILN_SPAWN_OWNER_FLAG_BROKEN_HIERARCHY;
        emit_create(2001, fire_proj_g, {}, throw1, 0xAAAA, 11);

        // Projectile 2001 lands and spawns Fire Totem 2002 with broken hierarchy (no ECS owner components!).
        kspawn::owner::Hint land1{};
        land1.active = true;
        land1.source_kind = KILN_SPAWN_OWNER_SOURCE_IMPACT;
        land1.spawner = 2001;
        land1.impact_id = 51;
        land1.program_id = 0x1eddccf9u;
        land1.flags = KILN_SPAWN_OWNER_FLAG_BROKEN_HIERARCHY;
        emit_create(2002, fire_totem_g, {}, land1, 0xAAAA, 12);

        // Fire Totem 2002 shoots (SpawnFromImpact args[0]=_, root=2002, shared programId=996880756).
        kspawn::owner::Hint shoot1{};
        shoot1.active = true;
        shoot1.source_kind = KILN_SPAWN_OWNER_SOURCE_IMPACT;
        shoot1.spawner = 2002;
        shoot1.impact_id = 77;
        shoot1.program_id = kProgTotemShot;
        shoot1.flags = KILN_SPAWN_OWNER_FLAG_UNBOUND_OUT;
        auto ih = make_impact_hier(2002, 2002);
        auto imp = make_impact_comp(kProgTotemShot, 78);
        std::vector<kspawn::owner::RawComp> r = {{kspawn::owner::kCompImpactHierarchy, 0, ih.data(), ih.size()},
                                                 {kspawn::owner::kCompImpact, 0, imp.data(), imp.size()}};
        emit_create(2003, shot_g, r, shoot1, 0xAAAA, 13);

        // Simultaneously Player 2 throws Ice Totem -> 2011 -> 2012 -> 2013 (identical shot programId=996880756).
        kspawn::owner::Hint throw2{};
        throw2.active = true;
        throw2.source_kind = KILN_SPAWN_OWNER_SOURCE_ACTOR;
        throw2.spawner = 2;  // Player 2
        throw2.item_id = 10002;
        throw2.flags = KILN_SPAWN_OWNER_FLAG_BROKEN_HIERARCHY;
        emit_create(2011, ice_proj_g, {}, throw2, 0xAAAA, 11);

        kspawn::owner::Hint land2{};
        land2.active = true;
        land2.source_kind = KILN_SPAWN_OWNER_SOURCE_IMPACT;
        land2.spawner = 2011;
        land2.impact_id = 52;
        land2.flags = KILN_SPAWN_OWNER_FLAG_BROKEN_HIERARCHY;
        emit_create(2012, ice_totem_g, {}, land2, 0xAAAA, 12);

        kspawn::owner::Hint shoot2{};
        shoot2.active = true;
        shoot2.source_kind = KILN_SPAWN_OWNER_SOURCE_IMPACT;
        shoot2.spawner = 2012;
        shoot2.impact_id = 88;
        shoot2.program_id = kProgTotemShot;
        shoot2.flags = KILN_SPAWN_OWNER_FLAG_UNBOUND_OUT;
        auto ih2 = make_impact_hier(2012, 2012);
        auto imp2 = make_impact_comp(kProgTotemShot, 89);
        std::vector<kspawn::owner::RawComp> r2 = {{kspawn::owner::kCompImpactHierarchy, 0, ih2.data(), ih2.size()},
                                                  {kspawn::owner::kCompImpact, 0, imp2.data(), imp2.size()}};
        emit_create(2013, shot_g, r2, shoot2, 0xAAAA, 13);
    }

    // Immediate query BEFORE on_pre (same tick availability!)
    KilnEntity op = 0, sp = 0;
    check(kTable.owner_player_of(2002, &op) == KILN_OK && op == 1, "Fire Totem resolves to Player 1 immediately");
    check(kTable.spawner_of(2002, &sp) == KILN_OK && sp == 2001, "Fire Totem immediate spawner is Projectile 2001");
    check(kTable.owner_player_of(2003, &op) == KILN_OK && op == 1, "Fire Totem shot resolves 3-hop chain to Player 1");
    check(kTable.owner_player_of(2012, &op) == KILN_OK && op == 2, "Ice Totem resolves to Player 2");
    check(kTable.owner_player_of(2013, &op) == KILN_OK && op == 2, "Ice Totem shot resolves 3-hop chain to Player 2");

    KilnSpawnOwnerInfo info{};
    info.size = sizeof info;
    check(kTable.owner_info(2003, &info) == KILN_OK && info.item_id == 10001 && info.program_id == kProgTotemShot &&
              info.hop_count == 3,
          "Fire Totem shot inherits Fire Totem itemId 10001 + keeps shared programId + hop_count 3");
    check(std::string(info.template_name) == "Impact_Totem_Shot_Shared", "owner_info resolves template name");
    check(kTable.owner_info(2013, &info) == KILN_OK && info.item_id == 10002 && info.owner_player == 2,
          "Ice Totem shot inherits Ice Totem itemId 10002 and Player 2");

    // Events MUST NOT have fired mid-step before Pre.
    check(evlog.events.empty(), "EntitySpawnedByOwnerEvent does not fire before Pre");

    // 2. Client-world bogus entity sharing an id with a different template is rejected once verified_tag locks to server.
    {
        // Simulate client tag 0xBBBB producing another entity 2099 before on_pre verifies 0xAAAA.
        kspawn::owner::CaptureIn bad2{};
        bad2.world_tag = 0xBBBB;
        bad2.spawned = 2099;
        bad2.session = g_origin_session.load();
        std::memcpy(bad2.tmpl.b, client_bogus_g.b, 16);
        bad2.hint.active = true;
        bad2.hint.source_kind = KILN_SPAWN_OWNER_SOURCE_ACTOR;
        bad2.hint.spawner = 9;
        g_reg->on_create(bad2);
    }

    on_pre(&tick, nullptr);
    check(evlog.events.size() == 6, "on_pre emits exactly the 6 server spawn events");
    bool saw_fire_totem = false;
    for (const KilnSpawnOwnerEvent& e : evlog.events) {
        if (e.spawned == 2002) {
            saw_fire_totem = (e.owner_player == 1 && e.spawner == 2001 && e.item_id == 10001 &&
                              std::string(e.template_name) == "Player_Ally_Totem_Projectile_Fire" &&
                              (e.flags & KILN_SPAWN_OWNER_FLAG_BROKEN_HIERARCHY) != 0);
        }
    }
    check(saw_fire_totem, "Pre event carries Player_Ally_Totem_Projectile_Fire template name, itemId, and flags");
    check(kTable.owner_player_of(2099, &op) == KILN_ERR_NOT_FOUND, "rejected client world_tag 2099 is filtered out");

    // Verify client world_tag 0xBBBB is also rejected at on_create after server tag locked (does not clobber 2001).
    {
        kspawn::owner::CaptureIn bad{};
        bad.world_tag = 0xBBBB;
        bad.spawned = 2001;
        bad.session = g_origin_session.load();
        std::memcpy(bad.tmpl.b, client_bogus_g.b, 16);
        bad.hint.active = true;
        bad.hint.source_kind = KILN_SPAWN_OWNER_SOURCE_ACTOR;
        bad.hint.spawner = 9;
        g_reg->on_create(bad);
        check(kTable.owner_player_of(2001, &op) == KILN_OK && op == 1,
              "post-lock client-world entity id collision does not clobber server entity 2001");
    }

    // 3. DoT / Buff / Skill / Ammo / Impact-id index + non-player spawner.
    {
        auto dl = make_despawn_link(2002);
        emit_create(2004, buff_g, {{kspawn::owner::kCompDespawnLink, 0, dl.data(), dl.size()}}, {}, 0xAAAA, 14);
        check(kTable.owner_info(2004, &info) == KILN_OK && info.owner_player == 1 && info.item_id == 10001,
              "Buff/DoT spawned by Totem inherits Player 1 and Fire Totem itemId");

        // Spell charge with ammo_item overriding staff used_item + SkillIdComponent.
        auto ic = make_item_config(20000, 20001);
        auto sk = make_skill_id(555);
        auto imp = make_impact_comp(0xABCD1234u, 900);
        auto ore = make_owner_rel(3);
        emit_create(2050, skull_g,
                    {{kspawn::owner::kCompImpactItemConfig, 0, ic.data(), ic.size()},
                     {kspawn::owner::kCompSkillId, 0, sk.data(), sk.size()},
                     {kspawn::owner::kCompImpact, 0, imp.data(), imp.size()},
                     {kspawn::owner::kCompOwnerRelationship, 0, ore.data(), ore.size()}},
                    {}, 0xAAAA, 15);
        check(kTable.owner_info(2050, &info) == KILN_OK && info.owner_player == 3 && info.item_id == 20001 &&
                  info.skill_id == 555 && (info.flags & KILN_SPAWN_OWNER_FLAG_AMMO_ITEM) != 0,
              "Spell/Skill spawn captures ammo item, skill id, and OwnerRelationship");

        // SpawnFromImpact where parent=0 and only hint.impact_id=900 is set resolves to 2050 -> Player 3!
        kspawn::owner::Hint by_imp{};
        by_imp.active = true;
        by_imp.source_kind = KILN_SPAWN_OWNER_SOURCE_IMPACT;
        by_imp.impact_id = 900;
        emit_create(2051, shot_g, {}, by_imp, 0xAAAA, 16);
        check(kTable.owner_info(2051, &info) == KILN_OK && info.spawner == 2050 && info.owner_player == 3 &&
                  info.item_id == 20001,
              "SpawnFromImpact with parent=0 recovers spawner via impact_id index");

        // owner_items (since 0.2.0-dev.32.37): both items of the ImpactItemConfig, kept as a pair and inherited down the
        // chain (the staff and the spell of a cast, its explosion too); any thread, the hook records only
        static_assert(offsetof(KilnSpawnApi, owner_items) == offsetof(KilnSpawnApi, set_owner_listener) + sizeof(void*),
                      "owner_items is appended after set_owner_listener");
        uint32_t used = 7, ammo = 7;
        check(kTable.owner_items(2050, &used, &ammo) == KILN_OK && used == 20000 && ammo == 20001,
              "owner_items: the staff (used item) and the spell (ammunition) of the cast's entity");
        used = ammo = 7;
        check(kTable.owner_items(2051, &used, &ammo) == KILN_OK && used == 20000 && ammo == 20001,
              "owner_items: a SpawnFromImpact child inherits the pair from its recorded parent");
        g_on_tick_flag.store(false);
        used = 0;
        check(kTable.owner_items(2050, &used, nullptr) == KILN_OK && used == 20000, "owner_items off the tick thread, one pointer");
        g_on_tick_flag.store(true);

        // Non-player spawner (enemy 9001 spawns add 9002)
        evlog.events.clear();
        kspawn::owner::Hint enemy_h{};
        enemy_h.active = true;
        enemy_h.source_kind = KILN_SPAWN_OWNER_SOURCE_ACTOR;
        enemy_h.spawner = 9001;
        emit_create(9002, enemy_g, {}, enemy_h, 0xAAAA, 17);
        on_pre(&tick, nullptr);
        check(kTable.spawner_of(9002, &sp) == KILN_OK && sp == 9001, "non-player spawner recorded");
        check(kTable.owner_items(9002, &used, &ammo) == KILN_ERR_NOT_FOUND, "owner_items: a creature's spawn has no items");
        check(kTable.owner_player_of(9002, &op) == KILN_ERR_NOT_FOUND && op == 0, "non-player spawn has owner_player 0");
        check(evlog.events.size() == 4 && evlog.events.back().spawned == 9002 && evlog.events.back().owner_player == 0,
              "EntitySpawnedByOwnerEvent fires for non-player spawner with OwnerPlayer=0");
        // an actor spawn (an arrow): the hint's pair wins over nothing on the components
        kspawn::owner::Hint shot_h{};
        shot_h.active = true;
        shot_h.source_kind = KILN_SPAWN_OWNER_SOURCE_ACTOR;
        shot_h.spawner = 3;
        shot_h.item_id = 30001;
        shot_h.used_item = 30000, shot_h.ammo_item = 30001;
        shot_h.flags = KILN_SPAWN_OWNER_FLAG_AMMO_ITEM;
        emit_create(2052, shot_g, {}, shot_h, 0xAAAA, 16);
        check(kTable.owner_items(2052, &used, &ammo) == KILN_OK && used == 30000 && ammo == 30001,
              "owner_items: the bow and the arrow of an actor spawn");
        // a melee swing's impact: the used item only
        auto swing_ic = make_item_config(40000, 0);
        emit_create(2053, shot_g, {{kspawn::owner::kCompImpactItemConfig, 0, swing_ic.data(), swing_ic.size()},
                                   {kspawn::owner::kCompOwnerRelationship, 0, ore.data(), ore.size()}}, {}, 0xAAAA, 16);
        check(kTable.owner_items(2053, &used, &ammo) == KILN_OK && used == 40000 && ammo == 0,
              "owner_items: a swing's weapon, no ammunition");
        used = ammo = 7;
        check(kTable.owner_items(424242, &used, &ammo) == KILN_ERR_NOT_FOUND && used == 0 && ammo == 0,
              "owner_items: no record is NOT_FOUND with both 0");
        check(kTable.owner_items(0, &used, &ammo) == KILN_ERR_INVALID_ARGUMENT, "owner_items: entity 0 refused");
    }

    // 4. Live ECS fallback (no hook entry, pre-existing chain 3001 -> 3002 -> Player 4) on tick vs off tick thread.
    {
        Ent p;
        p.has_tmpl = true;
        p.tmpl = skull_g;
        p.comps.push_back({kspawn::owner::kCompOwnerRelationship, make_owner_rel(4)});
        put_ent(3002, p);

        Ent c;
        c.has_tmpl = true;
        c.tmpl = shot_g;
        c.comps.push_back({kspawn::owner::kCompDespawnLink, make_despawn_link(3002)});
        put_ent(3001, c);

        check(kTable.owner_player_of(3001, &op) == KILN_OK && op == 4, "tick-thread ECS fallback resolves unhooked chain");
        g_on_tick_flag.store(false);
        check(kTable.owner_player_of(2003, &op) == KILN_OK && op == 1, "off-tick recorded query succeeds");
        check(kTable.owner_player_of(3001, &op) == KILN_ERR_NOT_FOUND, "off-tick skips unsafe live ECS traversal");
        g_on_tick_flag.store(true);
    }

    // 5. EntityId reuse for unowned entity erases stale record.
    {
        kspawn::owner::CaptureIn bare{};
        bare.world_tag = 0xAAAA;
        bare.spawned = 2002;
        bare.session = g_origin_session.load();
        std::memcpy(bare.tmpl.b, enemy_g.b, 16);
        g_reg->on_create(bare);
        check(kTable.owner_player_of(2002, &op) == KILN_ERR_NOT_FOUND, "ID reused for unowned entity clears stale owner");
    }

    // 5b. Mid-step ECS guard: on tick thread inside world_mid_step, live ECS fallback must be skipped while
    // hook-recorded ownership still answers.
    {
        std::lock_guard lock(g_mu);
        Ent ecsOnly{};
        ecsOnly.has_tmpl = true;
        ecsOnly.tmpl = make_guid(0x3002);
        ecsOnly.comps.push_back({kspawn::owner::kCompOwnerRelationship, make_owner_rel(4)});
        g_ents[3002] = ecsOnly;
    }
    g_on_tick_flag.store(true);
    g_in_program.store(1);
    check(kTable.owner_player_of(3002, &op) == KILN_ERR_NOT_FOUND, "mid-step skips unsafe live ECS traversal");
    check(kTable.owner_player_of(2003, &op) == KILN_OK && op == 1, "mid-step still answers recorded ownership");
    g_in_program.store(0);
    check(kTable.owner_player_of(3002, &op) == KILN_OK && op == 4, "Pre/Post outside mid-step resolves ECS fallback");

    // 5c. Overwriting or reusing an entity whose self_impact_id != hint.impact_id must clear self_impact_id from by_impact_.
    {
        kspawn::owner::CaptureIn parentEnt{};
        parentEnt.world_tag = 0xAAAA;
        parentEnt.spawned = 2050;
        parentEnt.session = g_origin_session.load();
        parentEnt.hint.active = true;
        parentEnt.hint.source_kind = KILN_SPAWN_OWNER_SOURCE_IMPACT;
        parentEnt.hint.spawner = 1;
        parentEnt.hint.impact_id = 700;
        parentEnt.comps.self_impact_id = 701;
        g_reg->on_create(parentEnt);
        check(kTable.owner_player_of(2050, &op) == KILN_OK && op == 1, "entity with self_impact_id != hint.impact_id resolves to Player 1");

        // EntityId 2050 gets reused by a Player 2 spawn without self_impact_id 701.
        kspawn::owner::CaptureIn reused{};
        reused.world_tag = 0xAAAA;
        reused.spawned = 2050;
        reused.session = g_origin_session.load();
        reused.hint.active = true;
        reused.hint.source_kind = KILN_SPAWN_OWNER_SOURCE_ACTOR;
        reused.hint.spawner = 2;
        g_reg->on_create(reused);

        // New entity spawned with hint.impact_id = 701 and spawner = 0 must NOT resolve to recycled 2050 (Player 2).
        kspawn::owner::CaptureIn strayChild{};
        strayChild.world_tag = 0xAAAA;
        strayChild.spawned = 2051;
        strayChild.session = g_origin_session.load();
        strayChild.hint.active = true;
        strayChild.hint.source_kind = KILN_SPAWN_OWNER_SOURCE_IMPACT;
        strayChild.hint.impact_id = 701;
        g_reg->on_create(strayChild);
        uint32_t straySp = 999;
        check(kTable.spawner_of(2051, &straySp) == KILN_ERR_NOT_FOUND,
              "overwritten self_impact_id is evicted from by_impact_ index");
        check(kTable.owner_player_of(2051, &op) == KILN_ERR_NOT_FOUND,
              "recycled entity never inherits stale self_impact_id ownership");
    }

    // 6. Unset listener & world restart clear.
    check(kTable.set_owner_listener(77, nullptr, nullptr) == KILN_OK, "unset listener returns KILN_OK");
    KilnWorldEvent stop{};
    stop.size = sizeof stop;
    stop.event = KILN_WORLD_STOPPING;
    stop.kind = KILN_WORLD_SERVER;
    stop.session = 1;
    stop.world = 0x1000;
    on_world(&stop, nullptr);
    check(kTable.owner_player_of(2003, &op) == KILN_ERR_NOT_FOUND && g_reg->size() == 0,
          "world stop clears all ownership records");

    // 6b. set_server_world_tag purges foreign-world records captured before the server tag was known.
    {
        KilnWorldEvent startPre{};
        startPre.size = sizeof startPre;
        startPre.event = KILN_WORLD_STARTED;
        startPre.kind = KILN_WORLD_SERVER;
        startPre.session = 99;
        startPre.world = 0x1000;
        on_world(&startPre, nullptr);

        kspawn::owner::CaptureIn earlyForeign{};
        earlyForeign.world_tag = 0xBBBB;
        earlyForeign.spawned = 2098;
        earlyForeign.session = g_origin_session.load();
        earlyForeign.hint.active = true;
        earlyForeign.hint.source_kind = KILN_SPAWN_OWNER_SOURCE_ACTOR;
        earlyForeign.hint.spawner = 1;
        g_reg->on_create(earlyForeign);
        g_reg->set_server_world_tag(0xAAAA);
        check(kTable.owner_player_of(2098, &op) == KILN_ERR_NOT_FOUND && g_reg->size() == 0,
              "set_server_world_tag purges pre-lock foreign world_tag entries");
        on_world(&stop, nullptr);
    }

    // 7. Bounded eviction (65536 slots) + concurrent multi-thread stress.
    KilnWorldEvent start2{};
    start2.size = sizeof start2;
    start2.event = KILN_WORLD_STARTED;
    start2.kind = KILN_WORLD_SERVER;
    start2.session = 2;
    start2.world = 0x2000;
    on_world(&start2, nullptr);
    std::vector<std::thread> workers;
    const uint32_t sess = g_origin_session.load();
    for (int t = 0; t < 4; ++t) {
        workers.emplace_back([&, t]() {
            for (int i = 0; i < 16600; ++i) {
                kspawn::owner::CaptureIn cap{};
                cap.world_tag = 0xAAAA;
                cap.spawned = 100000u + static_cast<uint32_t>(t * 20000 + i);
                cap.session = sess;
                cap.step = 100;
                cap.now_s = 100.0;
                cap.hint.active = true;
                cap.hint.source_kind = KILN_SPAWN_OWNER_SOURCE_ACTOR;
                cap.hint.spawner = static_cast<uint32_t>((i % 4) + 1);
                cap.hint.item_id = 500 + static_cast<uint32_t>(t);
                g_reg->on_create(cap);
            }
        });
    }
    for (auto& w : workers) w.join();
    check(g_reg->size() <= kspawn::owner::kMaxRecords, "concurrent 66400 inserts stay bounded at <= 65536");

    fs::remove_all(tmp);
    std::printf("spawn_owner_test: %d passed, %d failed\n", passes, failures);
    return failures ? 1 : 0;
}
