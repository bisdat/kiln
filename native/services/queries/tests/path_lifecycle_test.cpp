// SPDX-License-Identifier: MIT
// Stage-only qualification of the real path.cpp glue, not of an engine build or EMF parity. All memory belongs to
// this fixture and all game-call leaves are fakes. Run each scenario in a fresh process: faults latch for the process.
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>

#include "../path.cpp"
#include "services/game_functions_core.h"

static int checks = 0;
#define CHECK(x) do { ++checks; if (!(x)) { \
    std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); std::exit(1); } } while (0)

namespace {
using namespace kq;
struct RayGrid { float origin[3] = {-1000, -1000, -1000}; uint32_t shift = 6, horizontal = 64, vertical = 64; } ray;
uintptr_t realms[] = {reinterpret_cast<uintptr_t>(&ray)};
struct VoxelGrid { uintptr_t realms; uint64_t count; } grid{reinterpret_cast<uintptr_t>(realms), 1};
std::array<unsigned char, 0xbc> job{};
uintptr_t context = reinterpret_cast<uintptr_t>(job.data());
uint64_t iter[] = {11, 12, reinterpret_cast<uintptr_t>(&grid)};
int command_buffer = 0;
float transform[12]{};
uint64_t stamp = 77;
Clock clock_value{1, 10, true};
KilnApi api{};
KilnWorldApi world{};
KilnCapsApi caps{};
std::unique_ptr<kiln::gate::GameFunctionsCore> g_gf;
std::vector<kiln::gate::functions::ScopedFake> g_fakes;
KilnProgramEachFn program_each = nullptr;
KilnTickFn pre = nullptr;
bool tick = true, inside = false, exists = true, stamped = true, revoked = false, feature = true, layout = true;
bool extended = false;
std::vector<uint32_t> doors;
bool readable = false, destroy_queued = true, retire_in_create = false;
// GetPathQueryResult's out record of the build (its sigdb captures): server 26430253 / client 26430625 (counter u32 +0x20,
// result +0x24) or server 27054986 (counter u16 +0x20, result +0x22); "bad" captures no record a strategy stores.
enum class Build { Old, New, Bad } build = Build::Old;
bool result_constants = true;
uint32_t program_state = KILN_PROGRAM_ACTIVE, create_id = 100, result = 1;
uint64_t result_count = 2;
std::vector<RawPoint> raw{{0, 0, 0, 0, {}}, {3, 0, 0, 0, {}}};
std::string fault;
int defaults_calls = 0, create_calls = 0, result_calls = 0, destroy_calls = 0, reports = 0, grid_reads = 0;
constexpr KilnOwner owner = 5;

bool readable_range(uintptr_t p, size_t n, const void* base, size_t size) {
    const uintptr_t b = reinterpret_cast<uintptr_t>(base);
    return p >= b && p - b <= size && n <= size - (p - b);
}
template <typename T> T get(const void* p, size_t offset) { T value; std::memcpy(&value, static_cast<const unsigned char*>(p) + offset, sizeof value); return value; }
int calls() { return defaults_calls + create_calls + result_calls + destroy_calls; }
KilnQueryPathRequest request() {
    KilnQueryPathRequest r{};
    r.size = sizeof r; r.anchor = 2000; r.to = {3, 0, 0};
    r.horizontal_space = 0.5; r.vertical_space = 2; r.max_iterations = 2000;
    return r;
}
KilnResult submit(KilnQueryPathAdmission* a, const KilnQueryPathRequest& r = request()) {
    *a = {}; a->size = sizeof *a;
    return t_path_submit(owner, &r, a);
}
uint64_t admit() {
    KilnQueryPathAdmission a{};
    CHECK(submit(&a) == KILN_OK && a.ok && a.request && a.status == KQ_PENDING);
    return a.request;
}
void step() {
    CHECK(pre && program_each);
    KilnTickInfo info{}; info.step = ++clock_value.step;
    pre(&info, nullptr);
    program_each(reinterpret_cast<KilnProgramCtx*>(&context), iter, 0, nullptr);
}
KilnQueryPathUpdate poll(uint32_t status, bool terminal) {
    KilnQueryPathUpdate u{}; u.size = sizeof u;
    KilnQueryPathPoint points[4]{}; uint32_t needed = 999;
    CHECK(t_path_poll(owner, &u, points, 4, &needed) == KILN_OK);
    CHECK(u.status == status && u.terminal == static_cast<uint32_t>(terminal));
    CHECK(terminal ? (u.ok == (status == KQ_FOUND || status == KQ_PARTIAL)) : !u.ok);
    return u;
}
void empty() {
    KilnQueryPathUpdate u{}; u.size = sizeof u; uint32_t needed = 999;
    CHECK(t_path_poll(owner, &u, nullptr, 0, &needed) == KILN_ERR_NOT_FOUND && needed == 0);
}
void setup() {
    api.size = sizeof api; api.abi_version = KILN_ABI_VERSION;
    api.on_tick_thread = [] { return tick; };
    api.post = [](KilnOwner, KilnTaskFn, void*) -> KilnResult { return revoked ? KILN_ERR_REVOKED : KILN_OK; };
    api.server_world = []() -> uintptr_t { return clock_value.world ? reinterpret_cast<uintptr_t>(&grid) : 0; };
    api.singleton = [](uintptr_t, KilnStr) -> uintptr_t { ++grid_reads; return reinterpret_cast<uintptr_t>(&grid); };
    api.feature = [](KilnStr) { return feature; };
    api.symbol = [](KilnStr name, uintptr_t* out) -> KilnResult {
        // Inert identities, not callable addresses. Only our fake leaves below receive them.
        const std::string s(name.ptr, name.len);
        *out = s == "queries/PathQueryDefaults" ? 1 : s == "queries/CreatePathQuery" ? 2 : s == "queries/GetPathQueryResult" ? 3 : 4;
        return KILN_OK;
    };
    api.constant = [](KilnStr name, int64_t* out) -> KilnResult {
        const char* names[] = {"queries/query.start", "queries/query.target", "queries/query.max_iterations", "queries/query.moves",
            "queries/job.realm", "queries/query.target_type", "queries/query.start_search_v", "queries/query.target_search_v",
            "queries/query.space_h", "queries/query.space_v"};
        const int64_t values[] = {0x10, 0x1c, 0x48, 0x54, 0xbb, 0x36, 0xf4, 0xfc, 0x100, 0x104};
        for (size_t i = 0; i < 10; ++i) if (std::string(name.ptr, name.len) == names[i]) {
            *out = values[i] + (!layout && i == 6 ? 4 : 0); return KILN_OK;
        }
        const std::string n(name.ptr, name.len);
        if (!result_constants) return KILN_ERR_NOT_FOUND;
        if (n == "queries/pathresult.count") return *out = 8, KILN_OK;
        if (n == "queries/pathresult.counter") return *out = 0x20, KILN_OK;
        if (n == "queries/pathresult.result") return *out = build == Build::Old ? 0x24 : build == Build::New ? 0x22 : 0x23, KILN_OK;
        return KILN_ERR_NOT_FOUND;
    };
    api.subscribe_tick = [](KilnOwner, int32_t phase, KilnTickFn fn, void*, KilnHandle* h) -> KilnResult {
        CHECK(phase == KILN_TICK_PRE); pre = fn; *h = 1; return KILN_OK;
    };
    world.header = {sizeof world, KILN_WORLD_VERSION};
    world.in_program = []() -> uint32_t { return inside; };
    world.exists = [](KilnEntity e) { return exists && e == 2000; };
    world.component = [](KilnEntity, uint32_t hash, uint32_t* n) -> const void* {
        if (!exists) return nullptr;
        if (hash == 11) return *n = sizeof transform, transform;
        if (hash == 12 && stamped) return *n = sizeof stamp, &stamp;
        return nullptr;
    };
    world.read_other = [](KilnProgramCtx*, uint64_t slot, KilnEntity e, uint32_t* n) -> const void* {
        return e == 2000 ? world.component(e, static_cast<uint32_t>(slot), n) : nullptr;
    };
    world.command_buffer = [](KilnProgramCtx*) -> void* { return &command_buffer; };
    world.component_hash = [](KilnStr s) -> uint32_t { return std::string(s.ptr, s.len) == "CurrentTransform" ? 11 : 12; };
    world.register_program = [](KilnOwner, const KilnProgramDesc* d, KilnHandle* h) -> KilnResult {
        CHECK(d->flags == (KILN_PROGRAM_SYSTEM | KILN_PROGRAM_HOST_ONLY | KILN_PROGRAM_BARRIER));
        CHECK(d->singletons_read.count == 3 && d->other_read.count == 2);
        CHECK(std::string(d->name.ptr, d->name.len) == "kiln_queries_path");
        program_each = d->each; *h = 1; return KILN_OK;
    };
    world.program_slot = [](KilnHandle, int32_t kind, KilnStr name) -> int32_t {
        if (kind == KILN_SLOT_SINGLETON) return 2;
        return std::string(name.ptr, name.len) == "CurrentTransform" ? 0 : 1;
    };
    world.program_info = [](KilnHandle, KilnProgramInfo* info) -> KilnResult { info->state = program_state; return KILN_OK; };
    caps.report = [](KilnOwner, KilnStr, uint32_t state, uint32_t, KilnStr) -> KilnResult {
        CHECK(state == KILN_CAP_UNAVAILABLE); ++reports; return KILN_OK;
    };
    g_api = &api; g_world = &world; g_caps = &caps; g_layout = {0, 8, 8, 0, 12, 16, 20}; g_grid_ok = true;
    namespace gf = kiln::gate::functions;
    kiln::gate::GameFunctionsEnv env{};
    env.side = KILN_SIDE_SERVER;
    env.resolve_symbol = [](void*, std::string_view name, uintptr_t* out) -> bool {
        *out = name == "queries/PathQueryDefaults" ? 1 : name == "queries/CreatePathQuery" ? 2 : name == "queries/GetPathQueryResult" ? 3 : 4;
        return true;
    };
    env.feature_on = [](void*, std::string_view) -> bool { return feature; };
    g_gf = std::make_unique<kiln::gate::GameFunctionsCore>(env);
    const auto* t = g_gf->table();
    gf::bind(t);
    g_fakes.push_back(gf::queries::pathQueryDefaults::set_fake(t, [](void* q) -> gf::CallResult<void*> {
        ++defaults_calls;
        CHECK(get<uint32_t>(q, 0) == 0);
        static_cast<unsigned char*>(q)[0x80] = 0x5a;
        return {fault == "defaults" ? KILN_GF_ERR_FAULTED : KILN_OK, q};
    }));
    g_fakes.push_back(gf::queries::createPathQuery::set_fake(t, [](void* cb, void* id_ptr, const void* q) -> gf::CallResult<void*> {
        CHECK(cb == &command_buffer);
        ++create_calls;
        CHECK(get<uint32_t>(q, 0) == 2000 && get<float>(q, 0x1c) == 3);
        CHECK(get<uint32_t>(q, 0x48) == 2000 && get<uint16_t>(q, 0x54) == (extended ? 0x7d : 1));
        CHECK(get<uint32_t>(q, 0x100) == 1 && get<uint32_t>(q, 0x104) == 4 && get<uint8_t>(q, 0x80) == 0x5a);
        if (extended) CHECK(get<uint8_t>(q, 0x56) == 2 && get<uint8_t>(q, 0x57) == 4 && (get<uint32_t>(q, 0x60) & (1u << 19)));
        if (retire_in_create) t_path_retire(owner);
        *static_cast<uint32_t*>(id_ptr) = create_id;
        return {fault == "create" ? KILN_GF_ERR_FAULTED : KILN_OK, id_ptr};
    }));
    g_fakes.push_back(gf::queries::getPathQueryResult::set_fake(t, [](void*, void* out, uint32_t id, bool accept_dirty) -> gf::CallResult<bool> {
        CHECK(id == create_id && !accept_dirty);
        ++result_calls;
        if (readable) {
            const uintptr_t points = reinterpret_cast<uintptr_t>(raw.data());
            // as the build's own function stores it: points, count, aux pair, counter (u32 or u16), result after it
            auto* o = static_cast<unsigned char*>(out);
            std::memcpy(o, &points, 8); std::memcpy(o + 8, &result_count, 8);
            const uintptr_t dp = reinterpret_cast<uintptr_t>(doors.data()); const uint64_t dn = doors.size();
            std::memcpy(o + 0x10, &dp, 8); std::memcpy(o + 0x18, &dn, 8);
            if (build == Build::New) {
                const uint16_t counter = 0x0101;  // +0x23.. stay as the caller left them (+0x24 is no result here)
                std::memcpy(o + 0x20, &counter, 2);
                o[0x22] = static_cast<uint8_t>(result);
            } else {
                const uint32_t counter = 0x0101;
                std::memcpy(o + 0x20, &counter, 4);
                o[0x24] = static_cast<uint8_t>(result);
            }
        }
        return {fault == "result" ? KILN_GF_ERR_FAULTED : KILN_OK, readable};
    }));
    g_fakes.push_back(gf::queries::destroyPathQuery::set_fake(t, [](void* cb, uint32_t anchor, uint32_t id) -> gf::CallResult<bool> {
        CHECK(cb == &command_buffer && anchor == 2000 && id == create_id);
        ++destroy_calls;
        return {fault == "destroy" ? KILN_GF_ERR_FAULTED : KILN_OK, destroy_queued};
    }));
    path_resolve(); path_ready();
}
}  // namespace

// The only engine boundary used by path.cpp is replaced here. No fn identity is cast or called.
namespace kq {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 1;
const KilnWorldApi* g_world = nullptr;
const KilnCapsApi* g_caps = nullptr;
GridLayout g_layout{};
std::atomic<bool> g_grid_ok{false};
void logf(int32_t, const char*, ...) {}
Clock now() { return clock_value; }
bool world_ready(const Clock& c) { return c.world && c.session != 0; }
bool seh_copy(uintptr_t p, void* out, size_t n) {
    if (fault == "copy" && p == reinterpret_cast<uintptr_t>(raw.data())) return false;
    if (!(readable_range(p, n, &context, sizeof context) || readable_range(p, n, job.data(), job.size()) ||
          readable_range(p, n, &grid, sizeof grid) || readable_range(p, n, realms, sizeof realms) ||
          readable_range(p, n, &ray, sizeof ray) || readable_range(p, n, raw.data(), raw.size() * sizeof(RawPoint)) || readable_range(p,n,doors.data(),doors.size()*4))) return false;
    std::memcpy(out, reinterpret_cast<const void*>(p), n); return true;
}
}  // namespace kq

int main(int argc, char** argv) {
    using namespace kq;
    CHECK(argc == 2); std::string scenario = argv[1];
    if (scenario.size() > 4 && scenario.compare(scenario.size() - 4, 4, "-new") == 0) {
        build = Build::New;  // the same scenario on server 27054986's out record
        scenario.resize(scenario.size() - 4);
    }
    if (scenario == "layout") layout = false;
    if (scenario == "feature") feature = false;
    if (scenario == "result-layout") build = Build::Bad;
    if (scenario == "result-missing") result_constants = false;
    setup();
    if (scenario == "lost-stamp") {
        KilnQueryPathRequestEx r{}; r.size=sizeof r; r.path=request(); r.flags=KILN_PATH_ANCHOR_EXISTENCE;
        KilnQueryPathAdmissionEx a{}; a.size=sizeof a;
        CHECK(t_path_submit_ex(owner,&r,&a)==KILN_OK && a.admission.ok);
        poll(KQ_PENDING,false); stamped=false; step();
        CHECK(create_calls==0); poll(KQ_OWNER_GONE,true); empty();
        std::printf("queries lost stamp: PASS (%d checks)\n", checks); g_fakes.clear(); kiln::gate::functions::bind(nullptr); g_gf.reset(); return 0;
    }
    if (scenario == "extended") {
        extended=true; stamped=false;
        KilnQueryPathRequestEx r{}; r.size=sizeof r; r.path=request();
        r.flags=KILN_PATH_ANCHOR_EXISTENCE | KILN_PATH_EXCLUDE_CLOSED_DOORS; r.moves=0x7d; r.jump_up=2; r.jump_down=4;
        KilnQueryPathAdmissionEx a{}; a.size=sizeof a;
        r.path.size=0;
        CHECK(t_path_submit_ex(owner,&r,&a) == KILN_ERR_INVALID_ARGUMENT && !a.admission.ok && !g_queue.open());
        r.path.size=sizeof r.path;
        CHECK(t_path_submit_ex(owner,&r,&a) == KILN_OK && a.admission.ok && a.plan.moves == 0x7d && a.plan.display_name[0]);
        KilnQueryPathUpdate u{}; u.size=sizeof u; KilnQueryPathPlan plan{}; plan.size=sizeof plan; uint32_t needed=0;
        CHECK(t_path_poll_ex(owner,&u,&plan,nullptr,0,&needed) == KILN_OK && !u.terminal);
        step(); CHECK(t_path_poll_ex(owner,&u,&plan,nullptr,0,&needed) == KILN_OK && !u.terminal);
        raw={{0,0,0,0,{}},{1,0,0,2,{}},{1.5f,0,0,3,{}},{2,0,0,4,{}},{2.5f,0,0,5,{}},{3,0,0,6,{}}};
        doors={999,999,999,999,888,999}; result_count=raw.size(); readable=true; step();
        CHECK(t_path_poll_ex(owner,&u,&plan,nullptr,0,&needed) == KILN_ERR_BUFFER_TOO_SMALL && needed == 6);
        KilnQueryPathStep points[6]{};
        points[0].door=123; u.request=456; plan.moves=789;
        CHECK(t_path_poll_ex(owner,&u,&plan,points,5,&needed) == KILN_ERR_BUFFER_TOO_SMALL && needed == 6);
        CHECK(points[0].door==123 && u.request==456 && plan.moves==789 && g_queue.open()==1);
        CHECK(t_path_poll_ex(owner,&u,&plan,points,6,&needed) == KILN_OK && u.status == KQ_FOUND && u.reaches_target);
        CHECK(plan.jump_up == 2 && plan.jump_down == 4 && plan.horizontal_space == .5 && plan.vertical_space == 2);
        for (int i=0; i<6; ++i) CHECK(points[i].display_name[0] && points[i].move == raw[i].move && points[i].door == (i == 4 ? 888u : 0u));
        CHECK(!g_queue.open());
        std::printf("queries extended path: PASS (%d checks)\n", checks); g_fakes.clear(); kiln::gate::functions::bind(nullptr); g_gf.reset(); return 0;
    }
    if (scenario == "layout" || scenario == "feature" || scenario == "result-layout" || scenario == "result-missing") {
        CHECK(!program_each && !g_path_on); KilnQueryPathAdmission a{};
        CHECK(submit(&a) == KILN_ERR_UNAVAILABLE && !a.ok && !a.request && !calls());
    } else if (scenario == "gates") {
        KilnQueryPathAdmission a{};
        tick = false; CHECK(submit(&a) == KILN_ERR_WRONG_THREAD && !a.ok && !a.request);
        tick = true; inside = true; CHECK(submit(&a) == KILN_ERR_WRONG_THREAD && !a.ok && !a.request);
        CHECK(std::string(a.reason.ptr, a.reason.len) == "InsideProgram"); inside = false;
        clock_value.world = false; CHECK(submit(&a) == KILN_ERR_UNAVAILABLE && !a.ok); clock_value.world = true;
        revoked = true; CHECK(submit(&a) == KILN_ERR_REVOKED && !a.ok); revoked = false;
        CHECK(grid_reads == 0 && !calls() && !g_queue.open());
        exists = false; CHECK(submit(&a) == KILN_OK && !a.ok && a.status == KQ_OWNER_GONE); exists = true;
        stamped = false; CHECK(submit(&a) == KILN_OK && !a.ok && a.status == KQ_IDENTITY_UNAVAILABLE); stamped = true;
        auto r = request(); r.to.x = std::numeric_limits<double>::quiet_NaN();
        CHECK(submit(&a, r) == KILN_ERR_INVALID_ARGUMENT && !a.ok);
        r = request(); r.from.x = r.to.x = 4000;
        CHECK(submit(&a, r) == KILN_OK && !a.ok && a.status == KQ_OUT_OF_GRID && !calls() && !g_queue.open());
    } else {
        const uint64_t token = admit(); CHECK(!calls());
        poll(KQ_PENDING, false);
        if (scenario == "cancel-before") {
            CHECK(t_path_cancel(owner + 1, token) == KILN_ERR_NOT_FOUND);
            CHECK(t_path_cancel(owner, token) == KILN_OK); step();
            poll(KQ_CANCELLED, true); CHECK(!calls() && !g_queue.open()); empty();
        } else if (scenario == "realm" || scenario == "grid" || scenario == "program") {
            if (scenario == "realm") job[0xbb] = 1;
            if (scenario == "grid") ray.origin[0] = 100;
            if (scenario == "program") { program_state = KILN_PROGRAM_FAULTED; clock_value.step = 63; }
            step(); poll(scenario == "grid" ? KQ_OUT_OF_GRID : KQ_REFUSED, true);
            CHECK(!calls());
        } else {
            if (scenario == "retire") retire_in_create = true;
            if (scenario == "fault-defaults") fault = "defaults";
            if (scenario == "fault-create") fault = "create";
            step();
            if (scenario == "fault-defaults" || scenario == "fault-create") {
                poll(KQ_REFUSED, true); CHECK(!g_path_on && reports == 2);
                const int before = calls(); step(); CHECK(calls() == before);
            } else if (scenario == "retire") {
                CHECK(t_path_cancel(owner, token) == KILN_ERR_REVOKED);
                step(); CHECK(destroy_calls == 1 && !result_calls && !g_queue.open());
            } else {
                poll(KQ_PENDING, false);
                CHECK(defaults_calls == 1 && create_calls == 1);
                if (scenario == "cancel" || scenario == "identity" || scenario == "world") {
                    if (scenario == "cancel") CHECK(t_path_cancel(owner, token) == KILN_OK);
                    if (scenario == "identity") ++stamp;
                    if (scenario == "world") { path_world_closed(1); clock_value.session = 2; }
                    step();
                    poll(scenario == "cancel" ? KQ_CANCELLED : scenario == "identity" ? KQ_OWNER_GONE : KQ_WORLD_CLOSED, true);
                    step(); CHECK(!result_calls && destroy_calls == (scenario == "world" ? 0 : 1) && !g_queue.open());
                } else {
                    step(); CHECK(result_calls == 1 && !destroy_calls); empty();  // false Get is pending, never success
                    readable = true;
                    uint32_t expected = KQ_FOUND;
                    if (scenario == "partial") { raw.back().x = 0; expected = KQ_PARTIAL; }
                    else if (scenario == "unsupported") { raw.back().move = 5; expected = KQ_UNSUPPORTED; }
                    else if (scenario == "empty") { result_count = 0; expected = KQ_MALFORMED; }
                    else if (scenario == "truncated") { result_count = KILN_QUERY_PATH_MAX_POINTS + 1; expected = KQ_TRUNCATED; }
                    else if (scenario == "copy") { fault = "copy"; expected = KQ_MALFORMED; }
                    else if (scenario == "nonfinite") { raw.back().x = std::numeric_limits<float>::infinity(); expected = KQ_MALFORMED; }
                    else if (scenario == "no-path") { result = 2; expected = KQ_NO_PATH; }
                    else if (scenario == "fault-result" || scenario == "fault-destroy") { fault = scenario.substr(6); expected = scenario == "fault-result" ? KQ_REFUSED : KQ_FOUND; }
                    else CHECK(scenario == "found" || scenario == "world-result");
                    destroy_queued = false; step();
                    if (scenario == "world-result") { path_world_closed(1); clock_value.session = 2; expected = KQ_WORLD_CLOSED; }
                    if (expected == KQ_FOUND && scenario == "found") {
                        KilnQueryPathUpdate u{}; u.size = sizeof u; uint32_t needed = 0;
                        CHECK(t_path_poll(owner, &u, nullptr, 0, &needed) == KILN_ERR_BUFFER_TOO_SMALL && needed == 2);
                        raw.back().x = 999;  // engine memory changed after the answer: caller must receive the copy
                        KilnQueryPathPoint points[2]{};
                        CHECK(t_path_poll(owner, &u, points, 2, &needed) == KILN_OK);
                        CHECK(u.status == KQ_FOUND && u.ok && u.reaches_target && u.length == 3 && points[1].position.x == 3);
                    } else {
                        const auto u = poll(expected, true);
                        CHECK(u.reaches_target == (expected == KQ_FOUND));
                        if (scenario == "truncated") CHECK(std::string(u.reason.ptr,u.reason.len)=="PointLimitExceeded");
                    }
                    if (scenario == "fault-result" || scenario == "fault-destroy") {
                        CHECK(!g_path_on && reports == 2);
                        const int before = calls(); step(); CHECK(calls() == before);
                    } else {
                        CHECK(g_queue.open() == (scenario == "world-result" ? 0 : 1));
                        destroy_queued = true; step(); CHECK(!g_queue.open());
                    }
                    empty();
                }
            }
        }
    }
    g_fakes.clear();
    kiln::gate::functions::bind(nullptr);
    g_gf.reset();
    std::printf("queries path lifecycle %s: PASS (%d checks)\n", argv[1], checks);
}
