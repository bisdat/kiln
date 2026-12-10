// SPDX-License-Identifier: MIT
// EMF's v23 change_component cases as conformance checks of kiln-emf (kiln#215).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api_components.cpp).
// There they run through EMF's core state and its ComponentService over a fake queue push. Here the production
// api_components.cpp and v26_model.cpp (the request checks and the four-moment queue) are linked and the call goes
// through the slot fill_components() wires. What stands in for EMF's fake queue push is a fake kiln.world: its
// register_program() keeps the "emf_components" program the plugin registers, step() runs that program (the push, as
// the server world's step does) and then components_after_step() (the check and the answer), and queue_add() /
// queue_remove() are the pushes the case counts (and put the component on the entity, as the game does).
//
// A case tagged [differs] asserts what kiln-emf does where that is not what EMF does; the tag's text names the row in
// docs/kiln/emf-parity.md. [differs?] is a difference the parity table does not say is deliberate (the case asserts
// what kiln-emf does today). `conformance_test_api_components --test-case="*[differs*" --list-test-cases` lists both.
//
// Re-seated (4 of EMF's 5).
// Left out (1):
//  - "api v23: the table has change_component after player_level_set": only the table's layout (tests/abi_test.cpp has
//    it); every case here fails if fill_components() leaves the slot empty.
//
// The queue of changes and the switch that turns changing components off are module statics of api_components.cpp with no
// reset: a world's end (components_world_stopping) empties the queue between cases, and the case that turns the
// feature off runs in a forked child, so the others still see it on. Where only the log wording differs, the case
// asserts Kiln's wording (EMF's text is in the comment). unsupported() and refuse() are test stubs that record every call.
#include <doctest.h>

#include <sys/wait.h>
#include <unistd.h>

#include <cstdarg>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "emf_internal.h"
#include "services/kiln_world.h"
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
static bool g_fault = false;  // a callback that "faults" sets it; guarded() then answers false, as a caught fault does
Mod* caller_mod(const void*) { return &mod; }
Mod* mod_of_address(const void*) { return &mod; }
Mod* find_mod(std::string_view) { return nullptr; }
const char* mod_name(const Mod*) { return "mod"; }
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
uint64_t now_ms() { return 1000; }
uint32_t server_session() { return 1; }
bool guarded(Mod*, const char* what, ThunkFn fn, void* ctx) {
    g_fault = false;
    fn(ctx);
    const bool ok = !g_fault;
    g_fault = false;
    if (!ok) g_lines.push_back(std::string(what) + " faulted");
    return ok;
}
bool seh_read_u32(uintptr_t a, uint32_t* out) {
    std::memcpy(out, reinterpret_cast<const void*>(a), sizeof *out);
    return true;
}
bool events_add_internal(const char*, uint32_t, EmfWorldEventCallback, void*) { return true; }
uint32_t spawn_for(Mod*, EmfWorld*, const uint8_t[16], double, double, double, const char*) { return 0; }
}  // namespace kemf
using namespace kemf;

namespace {

// ------------------------------------------------------------------------------------------------ kiln.world ---
std::map<uint32_t, std::set<uint32_t>> g_entities;  // entity -> the hashes of the components it has
struct Push {
    uint32_t entity, hash;
    bool add;
    std::vector<uint8_t> data;
};
std::vector<Push> g_pushes;
KilnProgramEachFn g_each = nullptr;
bool g_register_ok = true;
KilnWorldApi g_world{};

KilnResult KILN_CALL register_program(KilnOwner, const KilnProgramDesc* d, KilnHandle* out) {
    if (!g_register_ok) return KILN_ERR_UNAVAILABLE;
    g_each = d->each;
    *out = 1;
    return KILN_OK;
}
uint32_t KILN_CALL component_hash(KilnStr name) { return std::string(name.ptr, name.len) == "PlayerState" ? 0xAAAA0001u : 0; }
const void* KILN_CALL component(KilnEntity entity, uint32_t hash, uint32_t* size) {
    static const uint8_t bytes[64] = {};
    const auto it = g_entities.find(entity);
    if (it == g_entities.end() || !it->second.count(hash)) return nullptr;
    *size = sizeof bytes;
    return bytes;
}
bool KILN_CALL exists(KilnEntity entity) { return g_entities.count(entity) != 0; }
KilnResult KILN_CALL queue_add(KilnProgramCtx*, KilnEntity entity, uint32_t hash, const void* data, uint32_t size) {
    const auto* p = static_cast<const uint8_t*>(data);
    g_pushes.push_back({entity, hash, true, data ? std::vector<uint8_t>(p, p + size) : std::vector<uint8_t>()});
    g_entities[entity].insert(hash);
    return KILN_OK;
}
KilnResult KILN_CALL queue_remove(KilnProgramCtx*, KilnEntity entity, uint32_t hash) {
    g_pushes.push_back({entity, hash, false, {}});
    g_entities[entity].erase(hash);
    return KILN_OK;
}

// ----------------------------------------------------------------------------------------------- the case -----
std::vector<uint32_t> g_answers;  // the status of each answer a counting callback got
int g_fault_calls = 0;
int g_gen = 0;

void faulting_cb(EmfWorld*, uint32_t, uint32_t, uint32_t, const char*, void* user) {
    if (static_cast<int>(reinterpret_cast<intptr_t>(user)) != g_gen) return;
    ++g_fault_calls;
    g_fault = true;  // the stand-in for a crash inside the callback
}
void counting_cb(EmfWorld*, uint32_t, uint32_t, uint32_t status, const char*, void* user) {
    if (static_cast<int>(reinterpret_cast<intptr_t>(user)) != g_gen) return;
    g_answers.push_back(status);
}

bool logged(const std::string& needle) {
    for (const auto& l : g_lines)
        if (l.find(needle) != std::string::npos) return true;
    return false;
}
EmfComponentChange scale_change(uint32_t entity, const float* value) {
    EmfComponentChange c{};
    c.size = sizeof c;
    c.op = EMF_COMPONENT_ADD;
    c.entity = entity;
    c.hash = v26::kScaleComponent;
    c.data = value;
    c.data_size = value ? 4u : 0u;
    return c;
}

struct Fixture {
    KilnApi api{};
    EmfApi table{};
    Fixture() {
        g_lines.clear(), g_entities.clear(), g_pushes.clear(), g_answers.clear();
        g_fault = false;
        g_fault_calls = 0;
        ++g_gen;
        g_register_ok = true;
        api.world = [](uint32_t kind) { return kind == KILN_WORLD_SERVER ? uintptr_t{0x1000} : kind == KILN_WORLD_CLIENT ? uintptr_t{0x2000} : uintptr_t{0}; };
        api.on_tick_thread = [] { return true; };
        g_api = &api;
        g_side = KILN_SIDE_SERVER;
        g_world = {};
        g_world.header = {sizeof g_world, KILN_WORLD_VERSION};
        g_world.register_program = &register_program;
        g_world.component_hash = &component_hash;
        g_world.component = &component;
        g_world.exists = &exists;
        g_world.queue_add = &queue_add;
        g_world.queue_remove = &queue_remove;
        S.world = &g_world;
        components_world_started();
        components_on_ready();
        table.size = sizeof table;
        table.version = EMF_API_VERSION;
        fill_components(&table);
        REQUIRE(table.change_component);
        REQUIRE(g_each);
    }
    ~Fixture() {
        components_world_stopping();  // what waits is answered and the queue is empty for the next case
        S.world = nullptr;
        g_api = nullptr;
        g_each = nullptr;
    }
    EmfWorld* w() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x1000}); }
    EmfWorld* cw() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x2000}); }
    void* me() const { return reinterpret_cast<void*>(static_cast<intptr_t>(g_gen)); }
    // one server step: the program pushes what was checked, the answers follow
    void step() {
        g_each(nullptr, nullptr, 0, nullptr);
        components_after_step(w(), EMF_WORLD_SERVER);
    }
};

}  // namespace

TEST_CASE("change_component: a ScaleComponent add reaches the service; bad requests are refused with a log line") {
    Fixture f;
    g_entities[2000] = {};
    const float big[2] = {1.25f, 0.0f};  // room for the 8 bytes the wrong size below claims
    EmfComponentChange c = scale_change(2000, big);
    CHECK(f.table.change_component(f.w(), &c));
    CHECK_FALSE(f.table.change_component(f.w(), nullptr));
    EmfComponentChange tiny = c;
    tiny.size = 8;
    CHECK_FALSE(f.table.change_component(f.w(), &tiny));
    EmfComponentChange bad_op = scale_change(2001, big);
    bad_op.op = 7;
    CHECK_FALSE(f.table.change_component(f.w(), &bad_op));
    EmfComponentChange on_client = scale_change(2002, big);
    CHECK_FALSE(f.table.change_component(f.cw(), &on_client));
    EmfComponentChange wrong = scale_change(2003, big);
    wrong.data_size = 8;
    CHECK_FALSE(f.table.change_component(f.w(), &wrong));
    f.step();
    f.step();
    REQUIRE(g_pushes.size() == 1u);  // only the first request reached the service
    CHECK(g_pushes[0].entity == 2000u);
    CHECK(g_pushes[0].hash == v26::kScaleComponent);
    CHECK(g_pushes[0].add);
    float pushed = 0;
    REQUIRE(g_pushes[0].data.size() == sizeof pushed);
    std::memcpy(&pushed, g_pushes[0].data.data(), sizeof pushed);
    CHECK(pushed == 1.25f);
    CHECK(logged("refused"));
    EmfComponentChange zeros = scale_change(2004, nullptr);  // NULL data: zeros, a ScaleComponent of 0: refused
    CHECK_FALSE(f.table.change_component(f.w(), &zeros));
    zeros.hash = v26::kInteractionPause;  // zeros of another component are fine
    CHECK(f.table.change_component(f.w(), &zeros));
}

TEST_CASE("change_component: data given with a size of 0 is refused (not read as zeros)") {
    Fixture f;
    g_entities[2000] = {};
    const float big = 1.25f;
    EmfComponentChange c = scale_change(2000, &big);
    c.data_size = 0;
    CHECK_FALSE(f.table.change_component(f.w(), &c));
    f.step();
    f.step();
    CHECK(g_pushes.empty());
    CHECK(logged("refused"));
}

TEST_CASE("change_component: a callback that faults is caught and logged; later answers still come") {
    Fixture f;
    const float big = 1.25f;
    EmfComponentChange c = scale_change(2000, &big);  // no such entity in the fake: FAILED after the next step
    c.cb = faulting_cb;
    c.user = f.me();
    REQUIRE(f.table.change_component(f.w(), &c));
    EmfComponentChange d = scale_change(2001, &big);
    d.cb = counting_cb;
    d.user = f.me();
    REQUIRE(f.table.change_component(f.w(), &d));
    components_after_step(f.w(), EMF_WORLD_SERVER);
    CHECK(g_fault_calls == 1);
    CHECK(logged("faulted"));
    REQUIRE(g_answers.size() == 1);  // the answer after the faulting one was delivered too
    CHECK(g_answers[0] == EMF_COMPONENT_FAILED);
}

TEST_CASE("change_component: off on this game build says why once") {
    // components_on_ready() switches the feature off for good (a static of api_components.cpp), so the case runs in a
    // child process and the other cases keep it on. EMF: "the QueuePush signature is not usable on this game build";
    // kiln-emf: kiln.world did not take the emf_components program. A failed check exits with its number.
    const pid_t pid = fork();
    REQUIRE(pid >= 0);
    if (pid == 0) {
        int failed = 0;
        {
            Fixture f;
            g_register_ok = false;
            components_on_ready();
            const float big = 1.25f;
            EmfComponentChange c = scale_change(2000, &big);
            if (f.table.change_component(f.w(), &c)) failed = 1;
            else if (!logged("changing components is off: kiln.world refused the emf_components program")) failed = 2;
        }
        _exit(failed);
    }
    int status = 0;
    REQUIRE(waitpid(pid, &status, 0) == pid);
    CHECK(WIFEXITED(status));
    CHECK(WEXITSTATUS(status) == 0);
}
