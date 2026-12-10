// SPDX-License-Identifier: MIT
// EMF's v38 door cases as conformance checks of kiln-emf (kiln#215).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_doors.cpp). There they
// run through EMF's DoorService, its emf_doors program and a fake world of door components. Here the production
// api_doors.cpp is linked and the call goes through the slots fill_doors() wires; what stands in for EMF's fake world is
// a fake kiln.queries door service (the appended door_bind / door_state / door_set / door_lock), which answers as the
// header says: NOT_FOUND for what is no door, INVALID_ARGUMENT for a door a switch drives or one that is already so,
// and a write that waits for the next door pass (step()). The door rules themselves are the service's, not the adapter's.
//
// Re-seated (4 of EMF's 24), and 1 extra case of this file's own (marked in its name).
// Left out (20), all of them rules of EMF's own DoorService (its emf_doors program, its lock registry and its slot
// file); kiln-emf carries none of that code: the doors are native (kiln.queries' directional-door service, tracked
// slots, a sidecar per world GUID), and its host test is native/services/queries/tests/doors_test.cpp (real sidecar
// round trips, queued effective state, holds composed per owner, restore by place, ASan/UBSan):
//  - "doors: emf_doors writes the three door components through the game's accessors": the program's spec.
//  - "doors: open writes both states at the next step, through writeOther; close puts them back",
//    "doors: a lock keeps isDisabled set every step (the game clearing it is undone); unlock clears it",
//    "doors: a door that is gone loses its lock; a new world drops orders and locks",
//    "doors (review I1): a locked door that a toggle already under way flips is put back; EMF's own order moves it",
//    "doors (review M2): open then close in one callback: both are taken, the door ends closed",
//    "doors (review M4): a locked door that a switch drives now can still be unlocked",
//    "doors (review M6): a failed read does not count as a gone door; the lock stays": the component writes and the
//    holds the native program makes every door pass.
//  - "door locks: a lock is saved with the world as the door's place; an unlock takes it out",
//    "door locks: after a reload the door at a saved place is locked again",
//    "door locks: a saved place without its door yet is looked for again later; a world reset drops it",
//    "door locks: after a minute of looks a saved place is still looked for every 10 s (a door that streams in late is
//    locked soon)", "door locks: a save that fails is tried again at the next tick",
//    "door locks (review I1): an unlock of a door at a saved place not found yet forgets that place",
//    "door locks (review I1): a locked door gone with a player near was broken: its place is forgotten",
//    "door locks (review I1): a locked door gone with nobody near was streamed out: it is locked again when back",
//    "door locks (review I2): one look lists the doors once for all saved places",
//    "door locks (review M2): each saved place gets the nearest door, and a door only one place",
//    "door locks (review M1): a place found while other locks are saved stays in the file",
//    "door locks (review M4): a door at a saved place that a switch drives now is not locked; its place goes": EMF's
//    slot file and the places it keeps there. Kiln saves in config kiln.doors/<world GUID>.txt and restores the first
//    eligible door within 0.5 m, not the nearest, and keeps a broken door's place pending instead of forgetting it
//    (docs/kiln/emf-parity.md, the door_state / door_set / door_lock row).
//
// Where only the log wording differs, the case asserts Kiln's wording. unsupported() and refuse() are test stubs that
// record every call.
#include <doctest.h>

#include <map>
#include <string>
#include <vector>

#include "emf_internal.h"
#include "services/kiln_queries.h"

namespace kemf {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 7;
thread_local Context t_ctx;
static Mod mod;
static std::vector<std::string> g_lines;
Mod* caller_mod(const void*) { return &mod; }
void unsupported(const Mod*, const char* fn, const char* why) { g_lines.push_back(std::string(fn) + " unsupported: " + (why ? why : "")); }
void refuse(const Mod*, const char* fn, const char* why, bool) { g_lines.push_back(std::string(fn) + " refused: " + why); }
void note_call(const char*) {}
}  // namespace kemf
using namespace kemf;

namespace {

constexpr uint32_t kDoor = 500, kSwitched = 501, kChest = 502;

// ------------------------------------------------------------------------------------------ kiln.queries doors ---
struct FakeDoor {
    uint32_t state = KILN_DOOR_CLOSED;
    bool logic = false;
    bool open_waits = false, lock_waits = false;
    uint32_t side = 0, lock_to = 0;
};
std::map<uint32_t, FakeDoor> g_doors;
KilnQueriesApi g_service{};
KilnApi g_kiln{};
bool g_thread = true, g_has_service = true, g_unavailable = false;
int g_calls = 0, g_binds = 0, g_state_calls = 0;
std::vector<std::string> g_keys;
KilnOwner g_bound_by = 0;
KilnResult g_set_rc = KILN_OK;

KilnResult KILN_CALL door_bind(KilnOwner owner, KilnStr key) {
    ++g_binds;
    g_bound_by = owner;
    g_keys.assign(1, std::string(key.ptr, key.len));
    return KILN_OK;
}
KilnResult KILN_CALL door_state(KilnEntity e, KilnQueryDoor* out) {
    ++g_state_calls;
    if (g_unavailable) return KILN_ERR_UNAVAILABLE;
    const auto it = g_doors.find(e);
    if (it == g_doors.end()) return KILN_ERR_NOT_FOUND;
    out->state = it->second.state | (it->second.logic ? uint32_t{KILN_DOOR_LOGIC} : 0u);
    return KILN_OK;
}
KilnResult KILN_CALL door_set(KilnOwner, KilnEntity e, uint32_t open, uint32_t side) {
    ++g_calls;
    if (g_set_rc != KILN_OK) return g_set_rc;
    const auto it = g_doors.find(e);
    if (it == g_doors.end()) return KILN_ERR_NOT_FOUND;
    FakeDoor& d = it->second;
    const bool is_open = (d.state & KILN_DOOR_OPEN) != 0 || d.open_waits;
    if (d.logic || is_open == (open != 0)) return KILN_ERR_INVALID_ARGUMENT;
    d.open_waits = true;
    d.side = side;
    return KILN_OK;
}
KilnResult KILN_CALL door_lock(KilnOwner, KilnEntity e, uint32_t locked) {
    ++g_calls;
    const auto it = g_doors.find(e);
    if (it == g_doors.end()) return KILN_ERR_NOT_FOUND;
    if (it->second.logic) return KILN_ERR_INVALID_ARGUMENT;
    it->second.lock_waits = true;
    it->second.lock_to = locked;
    return KILN_OK;
}

// the next door pass: what waits is written
void step() {
    for (auto& [e, d] : g_doors) {
        if (d.open_waits) {
            d.state = (d.state & ~(KILN_DOOR_OPEN | KILN_DOOR_CLOSED)) | ((d.state & KILN_DOOR_OPEN) ? KILN_DOOR_CLOSED : KILN_DOOR_OPEN);
            d.open_waits = false;
        }
        if (d.lock_waits) {
            d.state = d.lock_to ? (d.state | KILN_DOOR_LOCKED) : (d.state & ~KILN_DOOR_LOCKED);
            d.lock_waits = false;
        }
    }
}

bool refused(const std::string& fn) {
    size_t n = 0;
    for (const auto& l : g_lines) n += l.rfind(fn + " refused", 0) == 0;
    return n != 0;
}
bool logged(const std::string& needle) {
    for (const auto& l : g_lines)
        if (l.find(needle) != std::string::npos) return true;
    return false;
}

struct Fixture {
    EmfApi t{};
    Fixture() {
        g_lines.clear(), g_doors.clear(), g_keys.clear();
        g_thread = true, g_has_service = true, g_unavailable = false;
        g_calls = g_binds = g_state_calls = 0;
        g_bound_by = 0;
        g_set_rc = KILN_OK;
        g_service = {};
        g_service.header = {sizeof g_service, 1};
        g_service.door_bind = &door_bind;
        g_service.door_state = &door_state;
        g_service.door_set = &door_set;
        g_service.door_lock = &door_lock;
        g_kiln = {};
        g_kiln.world = [](uint32_t k) { return k == KILN_WORLD_SERVER ? uintptr_t{0x1000} : uintptr_t{0}; };
        g_kiln.on_world_thread = [](uint32_t k) { return g_thread && k == KILN_WORLD_SERVER; };
        g_kiln.service = [](KilnStr n, uint32_t) -> const void* {
            return g_has_service && std::string(n.ptr, n.len) == KILN_QUERIES_SERVICE ? &g_service : nullptr;
        };
        g_api = &g_kiln;
        fill_doors(&t);
        REQUIRE(t.door_state);
        REQUIRE(t.door_set);
        REQUIRE(t.door_lock);
        g_doors[kDoor] = FakeDoor{};
        FakeDoor sw;
        sw.logic = true;
        g_doors[kSwitched] = sw;
    }
    ~Fixture() { g_api = nullptr; }
    EmfWorld* w() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x1000}); }
};

}  // namespace

TEST_CASE("doors: the state is closed, open or not a door; a switch-driven door says so") {
    Fixture f;
    ContextScope scope(&mod, f.w(), true);
    CHECK(f.t.door_state(f.w(), kDoor) == EMF_DOOR_CLOSED);
    g_doors[kDoor].state = KILN_DOOR_OPEN;
    CHECK(f.t.door_state(f.w(), kDoor) == EMF_DOOR_OPEN);
    CHECK(f.t.door_state(f.w(), kChest) == EMF_DOOR_NONE);
    CHECK(f.t.door_state(f.w(), 999) == EMF_DOOR_NONE);
    CHECK(f.t.door_state(f.w(), kSwitched) == (EMF_DOOR_CLOSED | EMF_DOOR_LOGIC));
}

TEST_CASE("doors: refused at once: not a door, driven by a switch, already so, a bad side") {
    // EMF's service answers each refusal with a `why` ("not a door", "switch", "already"); the API call has none: it
    // answers false, and kiln-emf logs the native door's refusal in one line
    Fixture f;
    ContextScope scope(&mod, f.w(), true);
    CHECK_FALSE(f.t.door_set(f.w(), kChest, 1, 0));
    CHECK_FALSE(f.t.door_set(f.w(), kSwitched, 1, 0));
    CHECK_FALSE(f.t.door_set(f.w(), kDoor, 0, 0));  // closed already
    CHECK(refused("door_set"));
    CHECK(logged("native door refused"));
    const int calls = g_calls;
    CHECK_FALSE(f.t.door_set(f.w(), kDoor, 1, 3));  // a bad side never reaches the service
    CHECK(g_calls == calls);
    CHECK_FALSE(f.t.door_lock(f.w(), kSwitched, 1));
    CHECK(refused("door_lock"));
    CHECK(logged("native door lock refused"));
    CHECK(f.t.door_set(f.w(), kDoor, 1, 1));  // swung to the front: taken
    CHECK_FALSE(f.t.door_set(f.w(), kDoor, 1, 1));  // and now it is so
}

TEST_CASE("api doors (v38): door_state reads; door_set and door_lock queue for the next step; refusals say no") {
    Fixture f;
    ContextScope scope(&mod, f.w(), true);
    CHECK(EMF_API_VERSION >= 38);
    CHECK(f.t.door_state(f.w(), kDoor) == EMF_DOOR_CLOSED);
    CHECK(g_binds >= 1);
    CHECK(g_bound_by == g_owner);
    REQUIRE(g_keys.size() == 1u);
    CHECK(g_keys[0] == "emf");  // one stable namespace for EMF's locks
    CHECK(f.t.door_state(f.w(), kChest) == EMF_DOOR_NONE);
    CHECK(f.t.door_set(f.w(), kDoor, 1, 0));
    CHECK_FALSE(f.t.door_set(f.w(), kChest, 1, 0));
    CHECK_FALSE(f.t.door_set(f.w(), kDoor, 1, 7));  // a bad side
    CHECK(f.t.door_lock(f.w(), kDoor, 1));
    CHECK(f.t.door_state(f.w(), kDoor) == EMF_DOOR_CLOSED);  // nothing until the next step
    step();
    CHECK(f.t.door_state(f.w(), kDoor) == (EMF_DOOR_OPEN | EMF_DOOR_LOCKED));
    g_has_service = false;  // the feature off on this build
    g_lines.clear();
    CHECK(f.t.door_state(f.w(), kDoor) == EMF_DOOR_NONE);
    CHECK_FALSE(f.t.door_set(f.w(), kDoor, 0, 0));
    CHECK(logged("door_set unsupported: native directional door service is unavailable"));  // EMF: not logged
}

TEST_CASE("api table (v38): the three door functions") {
    // only the slots: the table's size and version constants are EMF's core (tests/abi_test.cpp has the layout)
    Fixture f;
    CHECK(EMF_API_VERSION >= 38);
    CHECK(f.t.door_state != nullptr);
    CHECK(f.t.door_set != nullptr);
    CHECK(f.t.door_lock != nullptr);
}

TEST_CASE("doors: a call needs a callback on the server world, and the service's members, extra case") {
    // not an EMF case: the contract of the door_state / door_set / door_lock row (every call requires a callback on the
    // supplied server world); kiln's own tests/doors_test.cpp has the same checks over fill_v40
    Fixture f;
    ContextScope scope(&mod, f.w(), true);
    const int before = g_state_calls + g_calls;
    CHECK(f.t.door_state(nullptr, kDoor) == EMF_DOOR_NONE);
    CHECK_FALSE(f.t.door_set(nullptr, kDoor, 1, 0));
    CHECK_FALSE(f.t.door_lock(f.w(), 0, 1));
    CHECK_FALSE(f.t.door_lock(f.w(), kDoor, 2));
    g_thread = false;
    CHECK_FALSE(f.t.door_lock(f.w(), kDoor, 0));
    CHECK(f.t.door_state(f.w(), kDoor) == EMF_DOOR_NONE);
    g_thread = true;
    {
        ContextScope worker(&mod, f.w(), false);
        CHECK(f.t.door_state(f.w(), kDoor) == EMF_DOOR_NONE);
    }
    CHECK(g_state_calls + g_calls == before);
    g_service.header.size = offsetof(KilnQueriesApi, door_bind);  // a service that stops short of the door members
    CHECK_FALSE(f.t.door_set(f.w(), kDoor, 1, 0));
    g_service.header.size = sizeof g_service;
    g_unavailable = true;
    g_lines.clear();
    CHECK(f.t.door_state(f.w(), kDoor) == EMF_DOOR_NONE);
    CHECK(logged("door_state unsupported: qualified native door state is unavailable"));
}
