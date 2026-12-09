// SPDX-License-Identifier: MIT
// EMF's v20 teleport cases as conformance checks of kiln-emf (kiln#215).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api_teleport.cpp).
// There they run through EMF's core state, its TeleportService and a fake game that moves an entity the step after the
// push. Here the production api_game.cpp is linked and the call goes through the slot fill_game() wires; what stands in
// for EMF's fake game is a fake kiln.world: teleport() takes the request, and the next step() answers it as the real
// service does in Pre (MOVED at the target, or FAILED with the reason for an entity without TeleportCount, and a
// reset answering what waits). The checks of the entity are the service's, not the adapter's.
//
// A case tagged [differs] asserts what kiln-emf does where that is not what EMF does; the tag's text names the row in
// docs/kiln/emf-parity.md. [differs?] is a difference the parity table does not say is deliberate (the case asserts
// what kiln-emf does today). `conformance_test_api_teleport --test-case="*[differs*" --list-test-cases` lists both.
//
// Re-seated (4 of EMF's 7), and 1 extra case of this file's own (marked in its name).
// Left out (3):
//  - "api v20: the table has teleport after v19's request_save; the flags are the core's": only the table's layout and
//    the flag values (tests/abi_test.cpp has them); every case here fails if fill_game() leaves the slot empty, and the
//    flags go through the adapter in the cases below.
//  - "sdk teleport: emf::teleport frees its functor on the last call; spawn points come from SelectedTargets slot 9":
//    emf/teleport.hpp is EMF's SDK header and kiln-emf ships no such header (emf.hpp has no teleport helper); the
//    spawn-point helpers read EMF's components through get_component.
//  - "goto: moves you to a position or beside an entity and replies with the result a few steps later": EMF's built-in
//    `goto` command; kiln-emf's built-ins are help, mods, settings, set and chat.players.
//
// Where only the log wording differs, the case asserts Kiln's wording. unsupported() and refuse() are test stubs that
// record every call: their keep-it-to-once rule is in util.cpp (Win32, not linked here).
#include <doctest.h>

#include <cstdarg>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "emf_internal.h"
#include "services/kiln_world.h"
#include "slow_parts.h"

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
static uint64_t g_now = 1000;
Mod* caller_mod(const void*) { return &mod; }
Mod* mod_of_address(const void*) { return &mod; }
Mod* find_mod(std::string_view) { return nullptr; }
const char* mod_name(const Mod*) { return "mod"; }
bool valid_mod_id(std::string_view) { return true; }
void unsupported(const Mod*, const char* fn, const char* why) { g_lines.push_back(std::string(fn) + " unsupported: " + (why ? why : "")); }
void refuse(const Mod*, const char* fn, const char* why, bool) { g_lines.push_back(std::string(fn) + " refused: " + why); }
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
uint64_t now_ms() { return g_now; }
uint64_t qpc_ns() { return 0; }
uint32_t server_session() { return 1; }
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

// ------------------------------------------------------------------------------------------------ kiln.world ---
struct Body {
    KilnVec3 pos{};
    bool has_tc = true;
};
std::map<uint32_t, Body> g_bodies;
struct Pending {
    KilnTeleportRequest r;
    uint64_t id;
};
std::vector<Pending> g_pending;
std::vector<KilnTeleportRequest> g_requests;
uint64_t g_next_id = 1;
bool g_world_off = false;

KilnResult KILN_CALL world_teleport(KilnOwner, const KilnTeleportRequest* r, uint64_t* out) {
    if (g_world_off) return KILN_ERR_UNAVAILABLE;
    g_requests.push_back(*r);
    g_pending.push_back({*r, g_next_id});
    *out = g_next_id++;
    return KILN_OK;
}
KilnWorldApi g_world{};

void answer(const Pending& p, uint32_t status, const std::string& reason) {
    KilnTeleportResult res{};
    res.size = sizeof res;
    res.entity = p.r.entity;
    res.request = p.id;
    res.status = status;
    const auto it = g_bodies.find(p.r.entity);
    if (status == KILN_TELEPORT_MOVED) {
        it->second.pos = p.r.target;
        res.position = p.r.target;
    }
    res.target = p.r.target;
    res.reason = KilnStr{reason.data(), reason.size()};
    if (p.r.callback) p.r.callback(&res, p.r.user);
}

// the server world's Pre: what waits is checked and answered
void run_requests() {
    std::vector<Pending> now;
    now.swap(g_pending);
    for (const Pending& p : now) {
        const auto it = g_bodies.find(p.r.entity);
        if (it == g_bodies.end() || !it->second.has_tc)
            answer(p, KILN_TELEPORT_FAILED,
                   "the entity has no CurrentTransform/LastTransform/TeleportCount (props, chests and altars cannot be teleported)");
        else
            answer(p, KILN_TELEPORT_MOVED, "");
    }
}

// ----------------------------------------------------------------------------------------------- the core ------
bool g_on_tick = false;

struct Seen {
    std::vector<EmfTeleportResult> results;
    std::vector<std::string> reasons;
};
void on_result(EmfWorld*, const EmfTeleportResult* r, void* user) {
    auto* s = static_cast<Seen*>(user);
    s->results.push_back(*r);
    s->reasons.push_back(r->reason ? r->reason : "(null)");
}
EmfTeleport request(uint32_t entity, double x, double y, double z, Seen* seen, uint32_t flags = 0) {
    EmfTeleport t{};
    t.size = sizeof t;
    t.entity = entity;
    t.x = x;
    t.y = y;
    t.z = z;
    t.flags = flags;
    t.cb = seen ? on_result : nullptr;
    t.user = seen;
    return t;
}
bool logged(const std::string& needle) {
    for (const auto& l : g_lines)
        if (l.find(needle) != std::string::npos) return true;
    return false;
}

struct Fixture {
    KilnApi api{};
    EmfApi table{};
    Fixture() {
        g_lines.clear(), g_bodies.clear(), g_pending.clear(), g_requests.clear();
        g_world_off = false;
        g_on_tick = false;
        g_now = 1000;
        api.world = [](uint32_t kind) { return kind == KILN_WORLD_SERVER ? uintptr_t{0x1000} : kind == KILN_WORLD_CLIENT ? uintptr_t{0x2000} : uintptr_t{0}; };
        api.on_tick_thread = [] { return g_on_tick; };
        g_api = &api;
        g_side = KILN_SIDE_SERVER;
        g_world = {};
        g_world.header = {sizeof g_world, KILN_WORLD_VERSION};
        g_world.teleport = &world_teleport;
        S.world = &g_world;
        table.size = sizeof table;
        table.version = EMF_API_VERSION;
        fill_game(&table);
        REQUIRE(table.teleport);
        g_bodies[1] = {{4000, 700, 1200}, true};
    }
    ~Fixture() {
        g_pending.clear();
        S.world = nullptr;
        g_api = nullptr;
    }
    EmfWorld* w() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x1000}); }
    EmfWorld* cw() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x2000}); }
    // the server world's next step: the service answers in Pre, the adapter's timers run
    void step() {
        const bool was = g_on_tick;
        g_on_tick = true;
        run_requests();
        SlowParts parts;
        game_server_pre(&parts);
        g_on_tick = was;
    }
    template <class F>
    void in_callback(F f) {
        g_on_tick = true;
        f(w());
        g_on_tick = false;
    }
};

}  // namespace

TEST_CASE("api teleport: off on this build (no service) or a too small request: false, logged once") {
    Fixture f;
    EmfTeleport t = request(1, 4000, 700, 1200, nullptr);
    g_world_off = true;  // EMF: "the QueuePush signature is not usable on this game build"
    CHECK_FALSE(f.table.teleport(f.w(), &t));
    CHECK_FALSE(f.table.teleport(f.w(), &t));
    size_t n = 0;
    for (const auto& l : g_lines) n += l.find("teleport is off on this game build") != std::string::npos;
    CHECK(n == 2);  // EMF logs it once; kiln-emf refuses each call in words
    g_world_off = false;
    S.world = nullptr;  // no kiln.world
    CHECK_FALSE(f.table.teleport(f.w(), &t));
    CHECK(logged("teleport unsupported"));
    S.world = &g_world;
    t.size = 8;
    CHECK_FALSE(f.table.teleport(f.w(), &t));
    CHECK_FALSE(f.table.teleport(f.w(), nullptr));
    CHECK(g_requests.empty());
}

TEST_CASE("api teleport: from another thread, refused and moved results reach the C callback with the final position") {
    Fixture f;
    Seen seen;
    EmfTeleport t = request(1, 4010, 702, 1200, &seen);
    REQUIRE(f.table.teleport(f.w(), &t));
    CHECK(seen.results.empty());
    f.step();
    REQUIRE(seen.results.size() == 1);
    const EmfTeleportResult& r = seen.results[0];
    CHECK(r.size == sizeof(EmfTeleportResult));
    CHECK(r.entity == 1u);
    CHECK(r.status == EMF_TELEPORT_MOVED);
    CHECK(r.x == doctest::Approx(4010));
    CHECK(r.y == doctest::Approx(702));
    CHECK(r.flags == EMF_TELEPORT_LAST);
    CHECK(seen.reasons[0].empty());
    // a client world: false at once
    CHECK_FALSE(f.table.teleport(f.cw(), &t));
    CHECK(g_requests.size() == 1);
    // an entity without TeleportCount, asked from another thread: FAILED in the callback
    g_bodies[9] = {{4000, 700, 1200}, false};
    EmfTeleport bad = request(9, 4010, 700, 1200, &seen);
    REQUIRE(f.table.teleport(f.w(), &bad));
    f.step();
    REQUIRE(seen.results.size() == 2);
    CHECK(seen.results[1].status == EMF_TELEPORT_FAILED);
    CHECK(seen.results[1].flags == EMF_TELEPORT_LAST);
    CHECK(seen.reasons[1].find("TeleportCount") != std::string::npos);
}

TEST_CASE("api teleport: inside a server world callback the entity is checked at once; NOTIFY_READY marks the READY as last [differs?]") {
    // EMF checks the entity in a world callback and refuses at once (false); kiln-emf hands the request to kiln.world,
    // which checks in its next Pre: the call is true and the refusal comes as a FAILED result
    Fixture f;
    Seen seen;
    g_bodies[9] = {{4000, 700, 1200}, false};
    bool refused = false, queued = false;
    f.in_callback([&](EmfWorld* w) {
        EmfTeleport bad = request(9, 4010, 700, 1200, &seen);
        refused = !f.table.teleport(w, &bad);
        EmfTeleport ok = request(1030, 4006, 700, 1200, &seen, EMF_TELEPORT_NOTIFY_READY);
        queued = f.table.teleport(w, &ok);  // 1030 does not exist yet
    });
    CHECK_FALSE(refused);
    CHECK(queued);
    f.step();
    REQUIRE(seen.results.size() == 2);
    for (const auto& r : seen.results) {
        CHECK(r.status == EMF_TELEPORT_FAILED);
        CHECK(r.flags == EMF_TELEPORT_LAST);
    }
    seen.results.clear();
    g_bodies[1030] = {{4005, 700, 1200}, true};
    f.in_callback([&](EmfWorld* w) {
        EmfTeleport ok = request(1030, 4006, 700, 1200, &seen, EMF_TELEPORT_NOTIFY_READY);
        queued = f.table.teleport(w, &ok);
    });
    REQUIRE(queued);
    CHECK(seen.results.empty());
    f.step();  // moved: MOVED, then READY at once (not a player)
    REQUIRE(seen.results.size() == 2);
    CHECK(seen.results[0].status == EMF_TELEPORT_MOVED);
    CHECK((seen.results[0].flags & EMF_TELEPORT_LAST) == 0u);  // a READY follows
    CHECK(seen.results[1].status == EMF_TELEPORT_READY);
    CHECK((seen.results[1].flags & EMF_TELEPORT_LAST) != 0u);
}

TEST_CASE("api teleport: an answer after the session ended (a new world, the menu) has SESSION_ENDED and LAST [differs?]") {
    // EMF answers a request that waits when its world goes (SESSION_ENDED | LAST, "new world"). kiln-emf has no
    // session ending of its own: kiln.world answers what waits (here a FAILED "a new world was set up") and the
    // adapter passes it on without the SESSION_ENDED flag
    Fixture f;
    Seen seen;
    EmfTeleport t = request(1, 4010, 702, 1200, &seen, EMF_TELEPORT_NOTIFY_READY);
    REQUIRE(f.table.teleport(f.w(), &t));
    const Pending waiting = g_pending.back();
    g_pending.clear();
    answer(waiting, KILN_TELEPORT_FAILED, "a new world was set up");
    REQUIRE(seen.results.size() == 1);
    CHECK(seen.results[0].status == EMF_TELEPORT_FAILED);
    CHECK((seen.results[0].flags & EMF_TELEPORT_SESSION_ENDED) == 0u);
    CHECK((seen.results[0].flags & EMF_TELEPORT_LAST) != 0u);  // even with NOTIFY_READY: nothing follows
    CHECK(seen.reasons[0].find("new world") != std::string::npos);
}

TEST_CASE("api teleport: READY follows a player's MOVED a second later, the flags reach kiln.world (extra case) [differs?]") {
    // not an EMF case: EMF sends READY when the player's game has loaded the destination (measured 0.3-3 s); kiln-emf
    // cannot tell that yet and sends it 1 s after the move for a player (entity 1..1023)
    Fixture f;
    Seen seen;
    EmfTeleport t = request(1, 4010, 702, 1200, &seen, EMF_TELEPORT_NOTIFY_READY | EMF_TELEPORT_FIND_GROUND | EMF_TELEPORT_FACE_YAW);
    t.yaw_deg = 90;
    REQUIRE(f.table.teleport(f.w(), &t));
    REQUIRE(g_requests.size() == 1);
    CHECK((g_requests[0].flags & KILN_TELEPORT_FIND_GROUND) != 0u);
    CHECK((g_requests[0].flags & KILN_TELEPORT_FACE_YAW) != 0u);
    CHECK(g_requests[0].yaw_deg == doctest::Approx(90));
    CHECK(g_requests[0].target.x == doctest::Approx(4010));
    f.step();
    REQUIRE(seen.results.size() == 1);
    CHECK(seen.results[0].status == EMF_TELEPORT_MOVED);
    CHECK((seen.results[0].flags & EMF_TELEPORT_LAST) == 0u);
    g_now += 999;
    f.step();
    CHECK(seen.results.size() == 1);
    g_now += 2;
    f.step();
    REQUIRE(seen.results.size() == 2);
    CHECK(seen.results[1].status == EMF_TELEPORT_READY);
    CHECK((seen.results[1].flags & EMF_TELEPORT_LAST) != 0u);
    f.step();
    CHECK(seen.results.size() == 2);  // once
}
