// SPDX-License-Identifier: MIT
// EMF's v32 buff cases as conformance checks of kiln-emf (kiln#215).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api_buffs.cpp).
// There they run through EMF's core state over a fake world (its BuffRegistry singleton, BuffContainer components,
// BuffService and a stepped server world). Here the production api_buffs.cpp and buffs_model.cpp are linked, the calls
// go through the slots fill_buffs() wires, and what stands in for EMF's fake world is: the BuffRegistry singleton and
// kiln.types (the record's fields by name, tests/fake_game_types.h), kiln.playerstate (an entity's buffs), kiln.players
// (who is in the game), and kiln.abilities / kiln.spawn / kiln.world for the requests that give and remove a buff.
// A request is "queued" when the server's next Pre starts it: the impact entity it spawns is what the case counts.
//
// A case tagged [differs] asserts what kiln-emf does where that is not what EMF does; the tag's text names the row in
// docs/kiln/emf-parity.md. [differs?] is a difference the parity table does not say is deliberate (the case asserts
// what kiln-emf does today). `conformance_test_api_buffs --test-case="*[differs*" --list-test-cases` lists both.
//
// Re-seated (9 of EMF's 11): buff_types / buff_type, buffs_of, buff_apply / buff_remove, on_buff (4 cases), the item
// check of buff_apply, the refusal that is logged once.
// Left out (2):
//  - "api v32: version 32, size 864, the seven buff functions set": only the table's layout (tests/abi_test.cpp has
//    it); every case here fails if fill_buffs() leaves a slot empty.
//  - "buff lines: a type and an active buff as the console shows them": EMF's console formatting (buff_type_line,
//    buff_line); kiln-emf has no such console lines.
// The on_buff watchers of api_buffs.cpp have no reset and count every registration for good, so: a callback takes the
// case it belongs to as its user value and does nothing for another case (a stale watcher faults and is switched off
// by the case that ends), and the "16 at most" check runs in a forked child that starts from what the earlier cases
// registered. The queue of requests is emptied between cases by a world stop.
#include <doctest.h>

#include <sys/wait.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "../fake_game_types.h"
#include "buffs_model.h"
#include "emf_internal.h"
#include "services/kiln_abilities.h"
#include "services/kiln_playerstate.h"

namespace kemf {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 1;
uint32_t g_side = KILN_SIDE_SERVER;
Services S;
thread_local Context t_ctx;
static Mod mod;
Mod* caller_mod(const void*) { return &mod; }
Mod* mod_of_address(const void*) { return nullptr; }
void logf(int, const char*, ...) {}
struct Refusal {
    std::string fn, why;
    bool once;
};
static std::vector<Refusal> g_refusals;
void unsupported(const Mod*, const char*, const char*) {}
void refuse(const Mod*, const char* fn, const char* why, bool once) { g_refusals.push_back({fn, why ? why : "", once}); }
void note_call(const char*) {}
void account(Mod*, uint64_t) {}
uint64_t qpc_ns() { return 0; }
static uint64_t g_now = 10000;
uint64_t now_ms() { return g_now; }
static bool g_fault = false;  // a callback that "faults" sets it; guarded() then answers false, as a caught fault does
bool guarded(Mod*, const char*, ThunkFn fn, void* p) {
    g_fault = false;
    fn(p);
    const bool ok = !g_fault;
    g_fault = false;
    return ok;
}
bool seh_copy(void* d, const void* s, size_t n) {
    if (!s || !d) return false;
    std::memcpy(d, s, n);
    return true;
}
uint32_t type_size(uint32_t) { return 0; }
void view_client_step(EmfWorld*) {}
static uintptr_t g_worlds[3] = {0x1000, 0, 0x2000};  // server, prediction, client (KILN_WORLD_*)
uint8_t world_kind_of(EmfWorld* w) {
    for (uint8_t k = 0; k < 3; ++k)
        if (w && g_worlds[k] && g_worlds[k] == reinterpret_cast<uintptr_t>(w)) return k;
    return 0xFF;
}
bool on_thread_of(EmfWorld* w) { return world_kind_of(w) == 0; }  // the server's tick thread is the only one here
const void* component_of(EmfWorld*, uint32_t, uint32_t, uint64_t* size) {
    if (size) *size = 0;
    return nullptr;
}
const EmfApi* api_table() {
    static EmfApi table = [] {
        EmfApi t{};
        t.ecs_time_ns = [](EmfWorld*) -> int64_t { return 50'000'000'000LL; };
        return t;
    }();
    return &table;
}
}  // namespace kemf
using namespace kemf;

namespace {

constexpr uint32_t kWet = 0xAC13C6C3u;
constexpr uint32_t kElixir = 0xFF24634Fu;
constexpr size_t kRoom = 0xC8;  // room for a record of the game's 184 bytes

// ------------------------------------------------------------------------------ the BuffRegistry and kiln.types ---
alignas(8) uint8_t g_registry[64];
alignas(8) uint8_t g_collection[0x20 + 2 * kRoom];
fake_game_types::Catalog g_catalog;
KilnTypesApi g_types_api{};

void record(uint8_t* r, uint32_t id, uint8_t slot, int64_t ns, bool saved) {
    auto at = [](const char* name) { return fake_game_types::field_of(g_catalog, "keen::BuffType", name); };
    std::memset(r, 0, g_catalog.types.at("keen::BuffType").size);
    std::memcpy(r + at("buffTypeId"), &id, 4);
    r[at("slot")] = slot;
    std::memcpy(r + at("defaultLifeTime"), &ns, 8);
    r[at("isSaved")] = saved;
}
void make_registry() {
    const size_t size = g_catalog.types.at("keen::BuffType").size;
    const uintptr_t c = reinterpret_cast<uintptr_t>(g_collection);
    std::memcpy(g_registry + 0x20, &c, 8);
    const int32_t rel = 0x20 - 0x18;  // the records follow the header, relative to the BlobArray field
    const uint32_t count = 2;
    std::memcpy(g_collection + 0x18, &rel, 4);
    std::memcpy(g_collection + 0x1C, &count, 4);
    record(g_collection + 0x20, kWet, EMF_BUFF_DEBUFF, 900'000'000'000LL, true);
    record(g_collection + 0x20 + size, kElixir, EMF_BUFF_BUFF, 1'800'000'000'000LL, false);
}

// ------------------------------------------------------------------------------------------- kiln.playerstate ---
std::map<uint32_t, std::vector<KilnPlayerBuff>> g_buffs_on;  // entity -> its BuffContainer as kiln.playerstate reads it
KilnPlayerBuff pb(uint32_t id, uint32_t entity, uint32_t slot, uint32_t index, int64_t life, int64_t end, uint32_t cleansed = 0) {
    KilnPlayerBuff b{};
    b.id = id;
    b.entity = entity;
    b.slot = slot;
    b.index = index;
    b.life_ns = life;
    b.end_ns = end;
    b.cleansed = cleansed;
    b.level = 3;
    return b;
}
KilnResult KILN_CALL ps_buffs(KilnEntity e, KilnPlayerBuff* out, uint32_t cap, uint32_t* count) {
    *count = 0;
    const auto it = g_buffs_on.find(e);
    if (it == g_buffs_on.end()) return KILN_ERR_NOT_FOUND;  // no BuffContainer
    const auto n = static_cast<uint32_t>(it->second.size());
    for (uint32_t i = 0; i < n && i < cap; ++i) out[i] = it->second[i];
    *count = n;
    return n > cap ? KILN_ERR_BUFFER_TOO_SMALL : KILN_OK;
}

// ----------------------------------------------------------------------------- kiln.abilities / spawn / world ---
bool g_abilities_ready = true, g_item_aware = true;
uint32_t g_item_refused = 0x1234;  // the item the native does not know
KilnResult KILN_CALL ab_status(KilnAbilitiesStatus* s) {
    s->natives = s->programs = s->instances = g_abilities_ready;
    return KILN_OK;
}
KilnResult KILN_CALL ab_program_info(uint32_t id, KilnImpactProgramInfo* out) {
    out->id = id;
    out->kiln = 1;
    return KILN_OK;
}
KilnResult KILN_CALL ab_program_register(KilnOwner, const void*, size_t, uint32_t* id, char*, size_t) {
    *id = 1;
    return KILN_OK;
}
KilnResult KILN_CALL ab_overrides(KilnEntity, const KilnConfigOverride*, uint32_t, uint32_t) { return KILN_OK; }
KilnResult KILN_CALL ab_instance_read(uint32_t, uint32_t, void*, uint32_t, uint32_t*) { return KILN_ERR_NOT_FOUND; }
KilnResult KILN_CALL ab_buff_item(KilnOwner, KilnEntity, KilnGuid, uint32_t item, int64_t, KilnEntity, KilnEntity* out) {
    *out = 0;
    return item == g_item_refused ? KILN_ERR_NOT_FOUND : KILN_ERR_UNAVAILABLE;
}
std::vector<KilnEntity> g_spawned;
KilnEntity g_next_entity = 500;
KilnResult KILN_CALL sp_spawn(const KilnSpawnRequest*, KilnEntity* out) {
    g_spawned.push_back(*out = g_next_entity++);
    return KILN_OK;
}
KilnResult KILN_CALL sp_destroy(KilnEntity) { return KILN_OK; }
KilnResult KILN_CALL sp_entity_info(KilnEntity e, KilnEntitySnapshot* out) {
    if (e != 1) return KILN_ERR_NOT_FOUND;
    out->position = KilnVec3{10, 20, 30};
    return KILN_OK;
}
uint32_t KILN_CALL sp_caps() { return KILN_SPAWN_CAP_COMPONENTS; }
const void* KILN_CALL wd_component(KilnEntity, uint32_t, uint32_t*) { return nullptr; }

// -------------------------------------------------------------------------------------------- kiln.players -----
std::vector<KilnEntity> g_in_game = {1};
int g_list_reads = 0;
KilnResult KILN_CALL pl_list(uint32_t, KilnPlayer* out, uint32_t cap, uint32_t* n) {
    ++g_list_reads;
    *n = static_cast<uint32_t>(g_in_game.size());
    for (uint32_t i = 0; i < *n && i < cap; ++i) {
        out[i] = KilnPlayer{};
        out[i].size = sizeof(KilnPlayer);
        out[i].entity = g_in_game[i];
        out[i].state = KILN_PLAYER_IN_GAME;
    }
    return *n > cap ? KILN_ERR_BUFFER_TOO_SMALL : KILN_OK;
}

KilnPlayerStateApi g_playerstate{};
KilnAbilitiesApi g_abilities{};
KilnSpawnApi g_spawn_api{};
KilnWorldApi g_world_api{};
KilnPlayersApi g_players_api{};
KilnApi g_kapi{};

void wire() {
    fake_game_types::add_buff_types(g_catalog);
    g_types_api = fake_game_types::api(&g_catalog);
    g_playerstate.header = {sizeof g_playerstate, KILN_PLAYERSTATE_VERSION};
    g_playerstate.buffs = &ps_buffs;
    g_abilities.header = {sizeof g_abilities, KILN_ABILITIES_VERSION};
    g_abilities.status = &ab_status;
    g_abilities.program_info = &ab_program_info;
    g_abilities.program_register = &ab_program_register;
    g_abilities.entity_overrides = &ab_overrides;
    g_abilities.instance_read = &ab_instance_read;
    g_spawn_api.header.size = sizeof g_spawn_api;
    g_spawn_api.spawn = &sp_spawn;
    g_spawn_api.destroy = &sp_destroy;
    g_spawn_api.entity_info = &sp_entity_info;
    g_spawn_api.capabilities = &sp_caps;
    g_world_api.header.size = sizeof g_world_api;
    g_world_api.component = &wd_component;
    g_players_api.header.size = sizeof g_players_api;
    g_players_api.list = &pl_list;
    g_kapi.service = [](KilnStr n, uint32_t) -> const void* {
        const std::string s(n.ptr, n.len);
        if (s == KILN_TYPES_SERVICE) return &g_types_api;
        if (s == KILN_PLAYERSTATE_SERVICE) return &g_playerstate;
        if (s == KILN_ABILITIES_SERVICE) return &g_abilities;
        return nullptr;
    };
    g_kapi.world = [](uint32_t k) -> uintptr_t { return k < 3 ? g_worlds[k] : 0; };
    g_kapi.on_tick_thread = [] { return true; };
    g_kapi.constant = [](KilnStr n, int64_t* v) -> KilnResult {
        if (std::string(n.ptr, n.len) != "gamedata/buffreg.collection") return KILN_ERR_NOT_FOUND;
        *v = 0x20;
        return KILN_OK;
    };
    g_kapi.singleton = [](uintptr_t w, KilnStr n) -> uintptr_t {
        return w == g_worlds[0] && std::string(n.ptr, n.len) == "BuffRegistry" ? reinterpret_cast<uintptr_t>(g_registry) : 0;
    };
}

// -------------------------------------------------------------------------------------------------- callbacks ---
uint32_t g_gen = 1;  // the case that runs; the callbacks of an earlier case do nothing and are switched off
uint32_t g_watchers = 0;  // on_buff registrations of this process, which api_buffs.cpp never takes back
struct Seen {
    uint32_t kind, target, type;
    uint8_t cleansed;
};
std::vector<Seen> g_seen;
int g_fault_calls = 0;
struct Done {
    uint32_t kind;
    std::string why;
};
std::vector<Done> g_done;

bool mine(void* user) {
    if (reinterpret_cast<uintptr_t>(user) == g_gen) return true;
    g_fault = true;  // a callback of a case that is over: switched off
    return false;
}
void on_buff_cb(EmfWorld*, const EmfBuffEvent* e, void* user) {
    if (mine(user)) g_seen.push_back({e->kind, e->target, e->type, e->cleansed});
}
void faulting_cb(EmfWorld*, const EmfBuffEvent*, void* user) {
    if (!mine(user)) return;
    ++g_fault_calls;
    g_fault = true;
}
void done_cb(EmfWorld*, const EmfBuffEvent* e, void* user) {
    if (reinterpret_cast<uintptr_t>(user) == g_gen) g_done.push_back({e->kind, e->why ? e->why : ""});
}

// ------------------------------------------------------------------------------------------------- the fixture --
struct Fixture {
    EmfApi table{};
    Fixture() {
        static const bool wired = (wire(), true);
        (void)wired;
        g_buffs_on.clear(), g_spawned.clear(), g_refusals.clear(), g_seen.clear(), g_done.clear();
        g_in_game = {1};
        g_list_reads = 0, g_fault_calls = 0;
        g_now = 10000;
        g_abilities_ready = g_item_aware = true;
        g_abilities.buff_apply_item = &ab_buff_item;
        g_worlds[0] = 0x1000, g_worlds[2] = 0x2000;
        g_side = KILN_SIDE_SERVER;
        g_api = &g_kapi;
        S.spawn = &g_spawn_api;
        S.world = &g_world_api;
        S.players = &g_players_api;
        std::memset(g_registry, 0, sizeof g_registry);
        std::memset(g_collection, 0, sizeof g_collection);
        make_registry();
        fill_buffs(&table);
        REQUIRE(table.buff_types);
        REQUIRE(table.buff_type);
        REQUIRE(table.buff_text);
        REQUIRE(table.buffs_of);
        REQUIRE(table.buff_apply);
        REQUIRE(table.buff_remove);
        REQUIRE(table.on_buff);
    }
    ~Fixture() {
        // the case is over: its callbacks see an event they are not for and are switched off, the requests that wait
        // are refused and delivered, and the next world's first sight is a first sight again
        ++g_gen;
        g_in_game = {1};
        g_buffs_on[1] = {};
        buffs_world_stopping();
        step();
        g_buffs_on[1] = {pb(kElixir, 1, EMF_BUFF_BUFF, 0, 1, 2)};
        g_now += 1000;
        step();
        buffs_world_stopping();
        step();
        g_api = nullptr;
        S.spawn = nullptr, S.world = nullptr, S.players = nullptr;
    }
    EmfWorld* w() { return reinterpret_cast<EmfWorld*>(g_worlds[0]); }
    EmfWorld* cw() { return reinterpret_cast<EmfWorld*>(g_worlds[2]); }
    void step() { buffs_after_step(w(), EMF_WORLD_SERVER); }
    bool watch(EmfBuffCallback cb) {
        const bool ok = table.on_buff(cb, reinterpret_cast<void*>(static_cast<uintptr_t>(g_gen)));
        if (ok) ++g_watchers;
        return ok;
    }
    static void* mine_user() { return reinterpret_cast<void*>(static_cast<uintptr_t>(g_gen)); }
    static bool refused(const std::string& part) {
        for (const auto& r : g_refusals)
            if (r.why.find(part) != std::string::npos) return true;
        return false;
    }
};

}  // namespace

TEST_CASE("api v32: buff_types and buff_type from the world's BuffRegistry; nothing without one") {
    Fixture f;
    const EmfApi* api = &f.table;
    CHECK(api->buff_types(f.w(), nullptr, 0) == 2);
    EmfBuffType t[4] = {};
    REQUIRE(api->buff_types(f.w(), t, 4) == 2);
    CHECK(t[0].id == kWet);
    CHECK(t[0].flags == EMF_BUFF_SAVED);
    CHECK(t[1].slot == EMF_BUFF_BUFF);
    EmfBuffType one{};
    CHECK(api->buff_type(f.w(), kElixir, &one));
    CHECK(one.default_ns == 1'800'000'000'000LL);
    CHECK_FALSE(api->buff_type(f.w(), 0x1234, &one));
    CHECK(api->buff_types(f.cw(), t, 4) == 0);  // this client world has no registry
    CHECK(api->buff_types(nullptr, t, 4) == 0);
    char buf[32];
    CHECK_FALSE(api->buff_text(kWet, 0, buf, sizeof buf));  // no game text here (as on the dedicated server)
}

TEST_CASE("api v32: buffs_of reads the container and the buff entities' network data") {
    Fixture f;
    // kiln.playerstate gives the container's buffs in slot order with each buff entity's network data
    g_buffs_on[1] = {pb(kElixir, 901, EMF_BUFF_BUFF, 0, 1'800'000'000'000LL, 0), pb(kWet, 900, EMF_BUFF_DEBUFF, 0, 900'000'000'000LL, 0)};
    EmfBuff b[4] = {};
    REQUIRE(f.table.buffs_of(f.w(), 1, b, 4) == 2);
    CHECK(b[0].type == kElixir);
    CHECK(b[0].slot == EMF_BUFF_BUFF);
    CHECK(b[1].type == kWet);
    CHECK(b[1].entity == 900);
    CHECK(b[1].remaining_ns == -1);  // no end yet
    CHECK(f.table.buffs_of(f.w(), 77, b, 4) == 0);  // no container
}

TEST_CASE("api v32: buff_apply and buff_remove: the server world only, a known type, then queued") {
    Fixture f;
    const EmfApi* api = &f.table;
    CHECK_FALSE(api->buff_apply(f.cw(), 1, kWet, 0, 0, 0, nullptr, nullptr));
    CHECK_FALSE(api->buff_apply(f.w(), 1, 0x1234, 0, 0, 0, nullptr, nullptr));
    buffs_server_pre();
    CHECK(g_spawned.empty());  // nothing waits
    CHECK(api->buff_apply(f.w(), 1, kWet, 5'000'000'000LL, 0, 0, nullptr, nullptr));
    CHECK(api->buff_remove(f.w(), 1, kWet, nullptr, nullptr));
    CHECK(g_spawned.empty());  // queued: the server's next Pre starts them
    buffs_server_pre();
    CHECK(g_spawned.size() == 2);
    CHECK(Fixture::refused("unknown buff type"));
    g_abilities_ready = false;  // the game build has no way to give a buff
    CHECK_FALSE(api->buff_apply(f.w(), 1, kWet, 0, 0, 0, nullptr, nullptr));
}

TEST_CASE("api v32: on_buff: the first comparison says nothing, then applied, removed") {
    Fixture f;
    g_buffs_on[1] = {pb(kWet, 900, EMF_BUFF_DEBUFF, 0, 1, 0)};
    REQUIRE(f.watch(on_buff_cb));
    CHECK_FALSE(f.table.on_buff(nullptr, nullptr));
    f.step();
    CHECK(g_seen.empty());
    g_buffs_on[1] = {pb(kElixir, 901, EMF_BUFF_BUFF, 0, 1, 0), pb(kWet, 900, EMF_BUFF_DEBUFF, 0, 1, 0)};
    g_now += 16;
    f.step();
    REQUIRE(g_seen.size() == 1);
    CHECK(g_seen[0].kind == EMF_BUFF_APPLIED);
    CHECK(g_seen[0].target == 1);
    CHECK(g_seen[0].type == kElixir);
    g_buffs_on[1] = {pb(kElixir, 901, EMF_BUFF_BUFF, 0, 1, 0)};
    g_now += 300;
    f.step();
    REQUIRE(g_seen.size() == 2);
    CHECK(g_seen[1].kind == EMF_BUFF_REMOVED);
    CHECK(g_seen[1].type == kWet);
    buffs_world_stopping();  // a new world: a first sight again
    g_buffs_on[1] = {pb(kElixir, 901, EMF_BUFF_BUFF, 0, 1, 0), pb(kWet, 902, EMF_BUFF_DEBUFF, 2, 1, 0)};
    g_now += 300;
    f.step();
    CHECK(g_seen.size() == 2);
}

TEST_CASE("api v32: a faulting on_buff callback is switched off; 16 at most") {
    Fixture f;
    REQUIRE(f.watch(faulting_cb));
    REQUIRE(f.watch(on_buff_cb));
    g_buffs_on[1] = {};  // the player has a container from the first comparison on
    f.step();
    g_buffs_on[1] = {pb(kElixir, 901, EMF_BUFF_BUFF, 0, 1, 0)};
    g_now += 300;
    f.step();
    g_buffs_on[1] = {pb(kElixir, 901, EMF_BUFF_BUFF, 0, 1, 0), pb(kWet, 903, EMF_BUFF_DEBUFF, 1, 1, 0)};
    g_now += 300;
    f.step();
    CHECK(g_seen.size() == 2);  // the good one got both; the faulting one was switched off after its first
    CHECK(g_fault_calls == 1);
    // the 16: the watchers of api_buffs.cpp are never taken back, so the cases before this one have used some. A child
    // process registers up to the 16th, expects the 17th (and a null callback) to be refused, and reports with its
    // exit code.
    const pid_t child = fork();
    REQUIRE(child >= 0);
    if (child == 0) {
        int bad = 0;
        for (uint32_t n = g_watchers; n < 16; ++n)
            if (!f.watch(on_buff_cb)) bad |= 1;
        if (f.watch(on_buff_cb)) bad |= 2;
        if (f.table.on_buff(nullptr, nullptr)) bad |= 4;
        _exit(bad);
    }
    int status = 0;
    REQUIRE(waitpid(child, &status, 0) == child);
    CHECK(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 0);
}

TEST_CASE("api v32: on_buff compares every step: a cleanse seen for one step is removed with cleansed 1; the player list is read 4 times a second [differs?]") {
    Fixture f;
    g_buffs_on[1] = {pb(kElixir, 901, EMF_BUFF_BUFF, 0, 1, 0)};
    REQUIRE(f.watch(on_buff_cb));
    f.step();  // first sight
    g_buffs_on[1] = {pb(kElixir, 901, EMF_BUFF_BUFF, 0, 1, 0, 1)};  // cleansed by a mod in this step
    g_now += 16;
    f.step();
    g_buffs_on[1] = {};  // the game clears the slot the next step
    g_now += 16;
    f.step();
    REQUIRE(g_seen.size() == 1);
    CHECK(g_seen[0].kind == EMF_BUFF_REMOVED);
    CHECK(g_seen[0].cleansed == 1);
    CHECK(g_list_reads == 1);  // the player list once in these 32 ms
    g_now += 300;
    f.step();
    // EMF reads the list 4 times a second (2 reads here); kiln-emf once a second (api_buffs.cpp watch_step)
    CHECK(g_list_reads == 1);
    g_now += 1000;
    f.step();
    CHECK(g_list_reads == 2);
}

TEST_CASE("api v32: buff_apply refuses an item id the world does not know (review I2) [differs?]") {
    Fixture f;
    const EmfApi* api = &f.table;
    // EMF refuses at the call (false, "unknown item" logged). kiln-emf hands the item to kiln.abilities' item-aware
    // request: the call is queued (true) and the game's native refuses it at the next Pre, through the done callback
    CHECK(api->buff_apply(f.w(), 1, kWet, 0, 0, 0x1234, &done_cb, Fixture::mine_user()));
    buffs_server_pre();
    f.step();
    REQUIRE(g_done.size() == 1);
    CHECK(g_done[0].kind == EMF_BUFF_REFUSED);
    CHECK(g_done[0].why.find("item-aware") != std::string::npos);
    CHECK(g_spawned.empty());
    CHECK(api->buff_apply(f.w(), 1, kWet, 0, 0, 0, nullptr, nullptr));  // no item: fine
    // a Kiln whose kiln.abilities has no item-aware request refuses at the call
    g_abilities.buff_apply_item = nullptr;
    CHECK_FALSE(api->buff_apply(f.w(), 1, kWet, 0, 0, 0x1234, nullptr, nullptr));
    CHECK(Fixture::refused("item-aware"));
}

TEST_CASE("api v32: the same refusal within 10 s is logged once (review M3: a mod calling every tick)") {
    Fixture f;
    for (int i = 0; i < 5; ++i) CHECK_FALSE(f.table.buff_apply(f.cw(), 1, kWet, 0, 0, 0, nullptr, nullptr));
    // EMF's own dedup is in its log; kiln-emf asks refuse() for once-per-mod-and-key every time (the dedup is util.cpp's,
    // which is Win32 and not linked here), so what is checked is that each of the 5 asks for it and says the same
    REQUIRE(g_refusals.size() == 5);
    for (const auto& r : g_refusals) {
        CHECK(r.once);
        CHECK(r.fn == "buff_apply");
        CHECK(r.why == g_refusals[0].why);
        CHECK(r.why.find("server world only") != std::string::npos);
    }
}

TEST_CASE("api v32: when no on_buff callback is left, the comparison starts over (polish: no burst for a later one)") {
    Fixture f;
    REQUIRE(f.watch(faulting_cb));
    g_buffs_on[1] = {};
    f.step();  // first sight
    g_buffs_on[1] = {pb(kElixir, 901, EMF_BUFF_BUFF, 0, 1, 0)};
    g_now += 16;
    f.step();  // the faulting one is switched off
    g_buffs_on[1] = {pb(kElixir, 901, EMF_BUFF_BUFF, 0, 1, 0), pb(kWet, 902, EMF_BUFF_DEBUFF, 1, 1, 0)};
    g_now += 16;
    f.step();  // nobody listens: nothing compared
    REQUIRE(f.watch(on_buff_cb));
    g_now += 16;
    f.step();  // a first sight again: 902 is not news to the new callback
    CHECK(g_seen.empty());
    g_buffs_on[1] = {pb(kElixir, 901, EMF_BUFF_BUFF, 0, 1, 0), pb(kWet, 902, EMF_BUFF_DEBUFF, 1, 1, 0), pb(kElixir, 903, EMF_BUFF_BUFF, 2, 1, 0)};
    g_now += 16;
    f.step();
    REQUIRE(g_seen.size() == 1);
    CHECK(g_seen[0].kind == EMF_BUFF_APPLIED);
}
