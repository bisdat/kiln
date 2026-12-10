// SPDX-License-Identifier: MIT
// gate: binder frame (kiln.queries: per-frame reads of live state, the Gate's frame views; reads only)
// kiln.queries, paths (services/kiln_queries.h, "paths"): the game's own path search for callers that are not creatures.
// The game's path queries are created, read and destroyed through a world program's command buffer and context
// (docs/re/queries.md), so the work is done by one program of Kiln's own, kiln_queries_path, once per server step:
//   - a request's anchor is checked (still the entity it was: CurrentTransform there, SpawnTime unchanged);
//   - a new request gets its game query; id 0 means the command buffer was full: next step;
//   - a searching request is asked for its result (never a dirty one); a readable result is copied and checked before
//     the game's query is destroyed, and the destroy is retried until it is queued, whoever still waits for the result;
//   - a request that ended otherwise (cancelled, timed out, anchor gone) has its game query destroyed.
// Everything a caller sees goes through PathQueue (path_core.h): no game pointer leaves the program, and no lock is held
// while the game is called. A fault in one of the game's functions ends the path half for the process.
#include <windows.h>

#include <atomic>
#include <cstring>
#include <vector>
#include <set>

#include "game_functions/queries.g.h"
#include "internal.h"
#include "path_core.h"
#include "seh.h"

namespace kq {
namespace {

namespace gf = kiln::gate::functions;

#define KQP_STR(s) KilnStr{s, sizeof(s) - 1}

constexpr char kPathFeature[] = "queries.path";
constexpr size_t kQuerySize = 0x110, kResultSize = 0x28;
PathQueue g_queue;
std::atomic<bool> g_path_on{false};
int64_t c_start = 0, c_target = 0, c_iterations = 0, c_moves = 0, c_job_realm = 0;
// The fields Kiln sets beside those (sigdb captures too; docs/re/queries.md): the target type, the vertical start and
// target search distances and the free space, in half metres.
int64_t c_target_type = 0, c_start_search_v = 0, c_target_search_v = 0, c_space_h = 0, c_space_v = 0;
// GetPathQueryResult's out record (path_core.h PathResultLayout): count, counter and result offsets captured from the
// function's own stores, per build (server 27054986 moved the result byte from +0x24 to +0x22 behind a u16 counter).
int64_t c_out_count = 0, c_out_counter = 0, c_out_result = 0;
PathResultLayout g_out;
KilnHandle g_program = 0;
int32_t s_transform = -1, s_stamp = -1, s_grid = -1;
uint32_t h_transform = 0, h_stamp = 0;
double g_qpc_ns = 0;
std::atomic<uint32_t> g_session{0};  // the server session the program may work for; 0 between worlds
std::atomic<uint32_t> g_program_thread{0};  // the thread the program last ran on (0: it has not run)
bool g_thread_said = false;                 // tick thread
const char* g_path_start_failure = nullptr;

uint64_t now_ns() {
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return static_cast<uint64_t>(static_cast<double>(t.QuadPart) * g_qpc_ns);
}

// The path half is over for this process: what waits ends refused, and the game is not called again.
void report_path_off(uint32_t cap_reason, KilnStr why) {
    if (g_caps && g_caps->report)
        for (const KilnStr name : {KQP_STR("queries.path"), KQP_STR("queries.reachability")})
            g_caps->report(g_owner, name, KILN_CAP_UNAVAILABLE, cap_reason, why);
}

void path_off(uint32_t cap_reason, const char* reason, const char* why) {
    if (!g_path_on.exchange(false)) return;
    g_queue.fail_all(reason);
    logf(KILN_LOG_ERROR, "queries: %s: %s is off for this process", why, kPathFeature);
    report_path_off(cap_reason, KilnStr{why, std::strlen(why)});
}

template <class T>
void put(unsigned char* q, int64_t at, T v) { std::memcpy(q + at, &v, sizeof v); }

// ---- the program -------------------------------------------------------------------------------------------------------

// The anchor is still the entity the request was admitted for.
bool same_anchor(KilnProgramCtx* ctx, uint64_t* iter, const PathParams& p) {
    uint32_t n = 0;
    if (!g_world->read_other(ctx, iter[s_transform], p.anchor, &n)) return false;
    if (p.identity_optional) return true; // no stamp was available at admission
    const void* stamp = g_world->read_other(ctx, iter[s_stamp], p.anchor, &n);
    uint64_t bits = 0;
    if (!stamp || n != sizeof bits) return false;
    std::memcpy(&bits, stamp, sizeof bits);
    return bits == p.stamp;
}

void KILN_CALL each(KilnProgramCtx* ctx, uint64_t* iter, KilnEntity, void*) {
    g_program_thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    const uint32_t session = g_session.load(std::memory_order_acquire);
    if (!session || !g_path_on.load(std::memory_order_acquire)) return;
    if (!g_grid_ok.load(std::memory_order_acquire)) {
        path_off(KILN_CAP_REASON_FAULTED, "ProgramUnavailable", "the shared voxel grid layout was disabled");
        return;
    }
    const std::vector<uint64_t> tokens = g_queue.tokens(session);
    if (tokens.empty()) return;
    void* const cb = g_world->command_buffer(ctx);
    if (!cb) return;
    uint32_t creates = 0;
    for (const uint64_t token : tokens) {
        const PathQueue::Work w = g_queue.next(token, session, &creates);
        if (w.op == PathQueue::Op::None && !w.check_identity) continue;
        if (w.check_identity && !same_anchor(ctx, iter, w.params)) {
            g_queue.owner_gone(token);  // its game query, if any, is destroyed by the next update
            if (w.op == PathQueue::Op::Create) g_queue.created(token, 0);
            continue;
        }
        switch (w.op) {
            case PathQueue::Op::None: break;
            case PathQueue::Op::Create: {
                // the realm of this job, and the endpoints against the grid as it is now
                uintptr_t job = 0;
                uint8_t realm = 0xff;
                if (!seh_copy(reinterpret_cast<uintptr_t>(ctx), &job, sizeof job) || !seh_copy(job + static_cast<uintptr_t>(c_job_realm), &realm, 1)) {
                    path_off(KILN_CAP_REASON_FAULTED, "GameCallFault", "the program's job could not be read");
                    return;
                }
                if (realm != 0) {
                    g_queue.refused(token, KQ_REFUSED, "RealmUnsupported");
                    break;
                }
                RealmBox box;
                const GridRead grid = read_realm_box(static_cast<uintptr_t>(iter[s_grid]), 0, g_layout, &seh_copy, &box);
                if (grid == GridRead::BadMetadata || grid == GridRead::Fault) {
                    g_grid_ok.store(false, std::memory_order_release);
                    path_off(KILN_CAP_REASON_FAULTED, "ProgramUnavailable", "the voxel grid is not what this game build's layout says");
                    return;
                }
                if (grid != GridRead::Ok) break;  // not ready this step: the deadline bounds the wait
                if (!box_contains(box, w.params.from) || !box_contains(box, w.params.to)) {
                    g_queue.refused(token, KQ_OUT_OF_GRID, "OutOfGrid");
                    break;
                }
                alignas(16) unsigned char q[kQuerySize] = {};
                if (!gf::queries::pathQueryDefaults::call(g_owner, q).ok()) {  // once, on zeroed bytes; then only the tested fields
                    path_off(KILN_CAP_REASON_FAULTED, "GameCallFault", "the game's path query defaults faulted");
                    return;
                }
                put<uint32_t>(q, 0, w.params.anchor);
                std::memcpy(q + c_start, w.params.from, 12);
                std::memcpy(q + c_target, w.params.to, 12);
                q[c_target_type] = w.params.fallback ? 2 : 0;  // UseClosestTargetNodeAsFallback
                put<uint32_t>(q, c_iterations, w.params.max_iterations);
                put<uint16_t>(q, c_moves, static_cast<uint16_t>(w.params.plan.moves));
                if (w.params.extended) {
                    // The recognized query schema (path_layout_supported) and defaults pattern qualify these blocks.
                    q[c_moves + 2] = w.params.plan.jump_up; q[c_moves + 3] = w.params.plan.jump_down;
                    q[0xca] = 1;
                    const auto& profile = w.params.profile;
                    if (profile.present) {
                        put<uint32_t>(q, 0x5c, profile.required); put<uint32_t>(q, 0x60, profile.forbidden);
                        put<uint32_t>(q, 0x64, profile.required); put<uint32_t>(q, 0x68, profile.forbidden);
                        std::memcpy(q + 0x6c, profile.costs, sizeof profile.costs);
                        if (profile.finder) std::memcpy(q + 0xbc, profile.heights, sizeof profile.heights);
                        put<uint32_t>(q, 0xf0, profile.start[0]); put<uint32_t>(q, c_start_search_v, profile.start[1]);
                        put<uint32_t>(q, 0x108, w.params.hspace); put<uint32_t>(q, 0x10c, w.params.vspace);
                    }
                    if (w.params.flags & KILN_PATH_EXCLUDE_CLOSED_DOORS) {
                        uint32_t forbidden = 0; std::memcpy(&forbidden, q + 0x60, 4);
                        put<uint32_t>(q, 0x60, forbidden | (1u << 19));
                    }
                }
                put<uint32_t>(q, c_start_search_v, w.params.profile.present ? w.params.profile.start[1] : 4);
                put<uint32_t>(q, c_target_search_v, 4);
                put<uint32_t>(q, c_space_h, w.params.hspace);
                put<uint32_t>(q, c_space_v, w.params.vspace);
                uint32_t id = 0;
                if (!gf::queries::createPathQuery::call(g_owner, cb, &id, q).ok()) {
                    path_off(KILN_CAP_REASON_FAULTED, "GameCallFault", "the game's path query create faulted");
                    return;
                }
                g_queue.created(token, id);
                if (!id && (w.params.flags & KILN_PATH_CREATE_ONCE)) g_queue.refused(token,KQ_REFUSED,"CommandBufferFull");
                break;
            }
            case PathQueue::Op::Poll: {
                alignas(16) unsigned char out[kResultSize] = {};
                const auto res = gf::queries::getPathQueryResult::call(g_owner, ctx, out, w.game_id, false);
                if (!res.ok()) {
                    path_off(KILN_CAP_REASON_FAULTED, "GameCallFault", "the game's path query result faulted");
                    return;
                }
                if (!res.value) break;  // no final result yet: never "no path"
                uintptr_t points = 0;
                uint64_t count = 0;
                std::memcpy(&points, out, sizeof points);
                std::memcpy(&count, out + g_out.count, sizeof count);
                const uint8_t result = out[g_out.result];
                // copied and checked now, before the destroy: the array is the game's and goes with its query
                std::vector<RawPoint> copy;
                bool copied = false;
                if (result == 1 && count >= 1 && count <= UINT32_MAX && points) {
                    copy.resize(static_cast<size_t>(count));
                    copied = seh_copy(points, copy.data(), copy.size() * sizeof(RawPoint));
                }
                auto outcome = classify(result, count, copied, copy, w.params.target, w.params.extended);
                if (w.params.extended && copied) {
                    uintptr_t doors = 0; uint64_t n = 0;
                    std::memcpy(&doors, out + 0x10, 8); std::memcpy(&n, out + 0x18, 8);
                    if (doors && n == count) {
                        outcome.doors.resize(copy.size());
                        if (!seh_copy(doors, outcome.doors.data(), outcome.doors.size() * 4)) outcome.doors.clear();
                        for (size_t i=0; i<outcome.doors.size(); ++i) if (copy[i].move != 5) outcome.doors[i] = 0;
                    }
                }
                g_queue.answered(token, result, std::move(outcome));
                [[fallthrough]];
            }
            case PathQueue::Op::Destroy: {
                const auto res = gf::queries::destroyPathQuery::call(g_owner, cb, w.params.anchor, w.game_id);
                if (!res.ok()) {
                    path_off(KILN_CAP_REASON_FAULTED, "GameCallFault", "the game's path query destroy faulted");
                    return;
                }
                if (res.value) g_queue.destroyed(token);  // else the command buffer was full: again next update
                break;
            }
        }
        // End the Create reservation even when a preflight deferred/refused the call. A nonzero id was recorded above.
        if (w.op == PathQueue::Op::Create) g_queue.created(token, 0);
    }
}

// ---- the tick: deadlines, owners that went, the program's health -----------------------------------------------------

void KILN_CALL noop(void*) {}

void KILN_CALL on_pre(const KilnTickInfo* tick, void*) {
    const Clock c = now();
    const bool ready = world_ready(c);
    g_session.store(ready ? c.session : 0, std::memory_order_release);
    if (ready) g_queue.deadlines(c.session, tick ? tick->step : c.step, now_ns());
    if (!g_thread_said)
        if (const uint32_t t = g_program_thread.load(std::memory_order_relaxed)) {
            g_thread_said = true;
            logf(KILN_LOG_INFO, "queries: kiln_queries_path runs on thread %u (the tick thread is %u)", t, static_cast<uint32_t>(GetCurrentThreadId()));
        }
    // an owner that was revoked without path_retire: found by a post that the core refuses
    for (const KilnOwner owner : g_queue.owners())
        if (g_api->post(owner, &noop, nullptr) == KILN_ERR_REVOKED) g_queue.retire(owner);
    if (g_path_on.load(std::memory_order_acquire) && g_program && tick && tick->step % 64 == 0) {
        KilnProgramInfo info{};
        info.size = sizeof info;
        if (g_world->program_info(g_program, &info) == KILN_OK && (info.state == KILN_PROGRAM_REFUSED || info.state == KILN_PROGRAM_FAULTED))
            path_off(KILN_CAP_REASON_FAULTED, "ProgramUnavailable", info.state == KILN_PROGRAM_FAULTED ? "the program kiln_queries_path faulted" : "the world refused the program kiln_queries_path");
    }
}

bool constant(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }

}  // namespace

void path_resolve() {
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    g_qpc_ns = 1e9 / static_cast<double>(f.QuadPart);
    const char* why = nullptr;
    if (!g_api->feature || !g_api->feature(KQP_STR(kPathFeature))) why = "the feature is unavailable on this game build";
    else if (!g_grid_ok.load()) why = "the voxel grid it checks endpoints against did not resolve";
    else if (!gf::queries::pathQueryDefaults::is_resolved() || !gf::queries::createPathQuery::is_resolved() ||
             !gf::queries::getPathQueryResult::is_resolved() || !gf::queries::destroyPathQuery::is_resolved())
        why = "a path query function is missing";
    else if (!constant("queries/query.start", &c_start) || !constant("queries/query.target", &c_target) || !constant("queries/query.max_iterations", &c_iterations) ||
             !constant("queries/query.moves", &c_moves) || !constant("queries/job.realm", &c_job_realm) ||
             !constant("queries/query.target_type", &c_target_type) || !constant("queries/query.start_search_v", &c_start_search_v) ||
             !constant("queries/query.target_search_v", &c_target_search_v) || !constant("queries/query.space_h", &c_space_h) ||
             !constant("queries/query.space_v", &c_space_v))
        why = "a path query layout constant is missing";
    else if (!constant("queries/pathresult.count", &c_out_count) || !constant("queries/pathresult.counter", &c_out_counter) ||
             !constant("queries/pathresult.result", &c_out_result))
        why = "a path result layout constant is missing";
    else {
        if (!path_layout_supported({c_start, c_target, c_iterations, c_moves, c_job_realm, c_target_type, c_start_search_v, c_target_search_v, c_space_h, c_space_v}))
            why = "the captured path query layout is not a layout";
        else if (!path_result_layout(c_out_count, c_out_counter, c_out_result, kResultSize, &g_out))
            why = "the captured path result layout is not a layout";
    }
    if (why) {
        g_path_start_failure = why;
        logf(KILN_LOG_WARN, "queries: %s: paths are unavailable", why);
        return;
    }
    logf(KILN_LOG_INFO, "queries: path result record: count +0x%zx, counter u%zu +0x%zx, result +0x%zx", g_out.count, g_out.counter_size * 8, g_out.counter,
         g_out.result);
    g_path_on.store(true, std::memory_order_release);
}

void path_ready() {
    if (!g_path_on.load()) {
        if (g_path_start_failure && g_api->feature(KQP_STR(kPathFeature)))
            report_path_off(KILN_CAP_REASON_FAULTED, kstr_of(g_path_start_failure));
        return;
    }
    auto off = [](const char* why) {
        g_path_on.store(false);
        logf(KILN_LOG_WARN, "queries: %s: paths are unavailable", why);
        report_path_off(KILN_CAP_REASON_SERVICE_MISSING, KilnStr{why, std::strlen(why)});
    };
    if (!g_world || !g_world->register_program || !g_world->read_other || !g_world->program_slot || !g_world->command_buffer)
        return off("kiln.world's programs are not here");
    static const KilnStr singletons[] = {KQP_STR("ecs::PathGridSystem"), KQP_STR("ecs::VoxelGrid"), KQP_STR("ecs::ColliderSystem")};
    static const KilnStr others[] = {KQP_STR("CurrentTransform"), KQP_STR("SpawnTime")};
    KilnProgramDesc d{};
    d.size = sizeof d;
    d.flags = KILN_PROGRAM_SYSTEM | KILN_PROGRAM_HOST_ONLY | KILN_PROGRAM_BARRIER;
    d.name = KQP_STR("kiln_queries_path");
    d.each = &each;
    d.singletons_read = KilnNames{singletons, 3, 0};
    d.other_read = KilnNames{others, 2, 0};
    if (g_world->register_program(g_owner, &d, &g_program) != KILN_OK) return off("kiln.world refused the program kiln_queries_path");
    s_transform = g_world->program_slot(g_program, KILN_SLOT_OTHER_READ, others[0]);
    s_stamp = g_world->program_slot(g_program, KILN_SLOT_OTHER_READ, others[1]);
    s_grid = g_world->program_slot(g_program, KILN_SLOT_SINGLETON, singletons[1]);
    if (s_transform < 0 || s_stamp < 0 || s_grid < 0) return off("the program kiln_queries_path has no slot for what it reads");
    h_transform = g_world->component_hash(others[0]);
    h_stamp = g_world->component_hash(others[1]);
    KilnHandle h = 0;
    if (g_api->subscribe_tick(g_owner, KILN_TICK_PRE, &on_pre, nullptr, &h) != KILN_OK) return off("no Pre tick");
    logf(KILN_LOG_INFO, "queries: paths on: program kiln_queries_path accepted (slots: transform %d, stamp %d, grid %d); no native request quotas",
         s_transform, s_stamp, s_grid);
}

void path_world_closed(uint32_t session) {
    g_session.store(0, std::memory_order_release);
    g_queue.world_closed(session);
}

// ---- the table ---------------------------------------------------------------------------------------------------------

static KilnResult submit_params(KilnOwner owner, const KilnQueryPathRequest* request, KilnQueryPathAdmission* out, PathParams p) {
    if (!owner || !request) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    // It reads realm 0's voxel grid box and the anchor's components below: not while the world is mid-step inside a
    // program's update, a wrap stage or a system hook callback (internal.h), where kiln.world would also answer a
    // present anchor as none.
    if (in_program()) return out->reason = KQP_STR(kInsideProgram), KILN_ERR_WRONG_THREAD;
    if (!g_path_on.load(std::memory_order_acquire)) return KILN_ERR_UNAVAILABLE;
    if (!g_grid_ok.load(std::memory_order_acquire)) {
        path_off(KILN_CAP_REASON_FAULTED, "ProgramUnavailable", "the shared voxel grid layout was disabled");
        return KILN_ERR_UNAVAILABLE;
    }
    const Clock c = now();
    if (!world_ready(c)) return KILN_ERR_UNAVAILABLE;
    if (g_queue.retired(owner) || g_api->post(owner, &noop, nullptr) == KILN_ERR_REVOKED) return KILN_ERR_REVOKED;
    auto refuse = [&](uint32_t status, const char* reason) {
        out->status = status;
        out->reason = kstr_of(reason);
        return KILN_OK;
    };
    // the domain: both endpoints inside realm 0's voxel grid, as it is now
    RealmBox box;
    const uintptr_t grid = g_api->singleton(g_api->server_world(), KQP_STR("ecs::VoxelGrid"));
    switch (read_realm_box(grid, 0, g_layout, &seh_copy, &box)) {
        case GridRead::Ok: break;
        case GridRead::NoGrid:
        case GridRead::BadRealm: return KILN_ERR_UNAVAILABLE;
        default:
            g_grid_ok.store(false, std::memory_order_release);
            path_off(KILN_CAP_REASON_FAULTED, "ProgramUnavailable", "the voxel grid is not what this game build's layout says");
            return KILN_ERR_UNAVAILABLE;
    }
    if (!box_contains(box, p.from) || !box_contains(box, p.to)) return refuse(KQ_OUT_OF_GRID, "OutOfGrid");
    // the anchor's identity: there, with a transform, and stamped
    uint32_t n = 0;
    if (!g_world->exists(p.anchor) || !g_world->component(p.anchor, h_transform, &n)) return refuse(KQ_OWNER_GONE, "OwnerGone");
    const void* stamp = g_world->component(p.anchor, h_stamp, &n);
    if (!stamp || n != sizeof p.stamp) {
        if (!p.identity_optional) return refuse(KQ_IDENTITY_UNAVAILABLE, "OwnerIdentityUnavailable");
    } else { std::memcpy(&p.stamp, stamp, sizeof p.stamp); p.identity_optional = false; }
    uint64_t token = 0;
    switch (g_queue.submit(owner, p, c.session, c.step, now_ns(), &token)) {
        case KQ_PENDING: break;
        case KQ_OWNER_RETIRED: return KILN_ERR_REVOKED;
        default: return refuse(KQ_QUEUE_FULL, "QueueFull");
    }
    out->ok = 1;
    out->request = token;
    out->status = KQ_PENDING;
    return KILN_OK;
}

KilnResult KILN_CALL t_path_submit(KilnOwner owner, const KilnQueryPathRequest* request, KilnQueryPathAdmission* out) {
    if (!out || out->size < sizeof(KilnQueryPathAdmission)) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t size = out->size;
    std::memset(out, 0, sizeof(KilnQueryPathAdmission));
    out->size = size;
    out->reason = KilnStr{"", 0};
    PathParams p;
    if (!request || request->size < sizeof *request || !path_params(*request, &p)) return KILN_ERR_INVALID_ARGUMENT;
    return submit_params(owner, request, out, p);
}
KilnResult KILN_CALL t_path_submit_ex(KilnOwner owner, const KilnQueryPathRequestEx* request, KilnQueryPathAdmissionEx* output) {
    if (!output || output->size < sizeof *output) return KILN_ERR_INVALID_ARGUMENT;
    const auto size=output->size; *output={}; output->size=size;
    auto* out=&output->admission; out->size=sizeof *out;
    if (!owner || !request || request->size < sizeof *request || request->path.size < sizeof request->path ||
        (request->flags & ~(KILN_PATH_EXCLUDE_CLOSED_DOORS | KILN_PATH_ANCHOR_EXISTENCE | KILN_PATH_CREATE_ONCE)) || request->moves > UINT16_MAX)
        return KILN_ERR_INVALID_ARGUMENT;
    if (!g_api->on_tick_thread() || in_program()) return KILN_ERR_WRONG_THREAD;
    PathParams p;
    if (!path_params(request->path, &p)) return KILN_ERR_INVALID_ARGUMENT;
    p.extended = true; p.flags = request->flags; p.identity_optional = (p.flags & KILN_PATH_ANCHOR_EXISTENCE) != 0;
    p.timeout_ns = static_cast<uint64_t>(request->timeout_ms) * 1000000; p.timeout_steps = 0;
    kiln::movement::Fields f(g_api, g_world, [](const void* p, void* out, size_t n) { return seh_copy(reinterpret_cast<uintptr_t>(p), out, n); });
    if (!path_profile(f, *request, p.profile, p.plan)) {
        const uint32_t size = out->size; *out = {}; out->size = size;
        // Intern refusals for process lifetime: callers may retain the borrowed KilnStr.
        static std::mutex mu; static std::set<std::string> reasons;
        std::lock_guard lock(mu); const auto& why=*reasons.insert(f.why.empty() ? "Path profile unavailable" : f.why).first;
        out->status = KQ_REFUSED; out->reason = {why.data(), why.size()};
        return KILN_ERR_UNAVAILABLE;
    }
    output->plan = p.plan;
    p.hspace = static_cast<uint32_t>(p.plan.horizontal_space * 2); p.vspace = static_cast<uint32_t>(p.plan.vertical_space * 2);
    return submit_params(owner, &request->path, out, p);
}
KilnResult KILN_CALL t_path_poll_ex(KilnOwner owner, KilnQueryPathUpdate* update, KilnQueryPathPlan* plan,
                                  KilnQueryPathStep* points, uint32_t capacity, uint32_t* needed) {
    if (!owner || !update || update->size < sizeof *update || !plan || plan->size < sizeof *plan || !needed)
        return KILN_ERR_INVALID_ARGUMENT;
    return g_queue.poll_ex(owner, update, plan, points, capacity, needed);
}

KilnResult KILN_CALL t_path_cancel(KilnOwner owner, uint64_t request) {
    if (!owner || !request) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    return g_queue.cancel(owner, request);
}

KilnResult KILN_CALL t_path_poll(KilnOwner owner, KilnQueryPathUpdate* update, KilnQueryPathPoint* points, uint32_t capacity, uint32_t* needed) {
    if (!owner || !update || update->size < sizeof(KilnQueryPathUpdate) || !needed) return KILN_ERR_INVALID_ARGUMENT;
    return g_queue.poll(owner, update, points, capacity, needed);
}

KilnResult KILN_CALL t_path_retire(KilnOwner owner) {
    if (!owner) return KILN_ERR_INVALID_ARGUMENT;
    g_queue.retire(owner);
    return KILN_OK;
}

}  // namespace kq
