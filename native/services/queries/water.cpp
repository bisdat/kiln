// SPDX-License-Identifier: MIT
// gate: binder worldState (kiln.queries water: the game's in-water test (a read, since 0.2.0-dev.32.14) and its Add, Remove and ClearBox (the water writes, since 0.2.0-dev.32.17), all called between the server's updates on their own thread)
// gate: raw-function reads non-function .rdata constant queries/WaterCellSize via api->symbol
// kiln.queries water (services/kiln_queries.h "water", since 0.2.0-dev.32.14): whether a point is under the server's
// water and how far the water reaches above it. The sites are Town Portals 2.0.4's (GreeneyeDS / Greeneye0, MIT;
// src/portal_water.cpp; sigdb/symbols/server.d/queries-water.json): the GameServer's update, which reads the
// WaterSimulationServer resource first (the server's pointer to it is queries/water.server_sim), and the game's
// in-water test on that resource. Town Portals asks the test right after the update, on the update's thread; so does
// this: the update is hooked only to learn the server and its thread (an observer: arguments, result and flow are the
// game's), and a question is answered on the tick thread only when that is the update's thread, between two updates.
// Otherwise the answer is "OtherThread": nothing here reads water while the game may be changing it.
// Water writes (kiln_queries.h "water writes", since 0.2.0-dev.32.17; sigdb/symbols/server.d/water-write.json): the
// game's own Add, Remove and ClearBox on the same resource, under the same gate (the update's thread, between two
// updates; else KILN_ERR_WRONG_THREAD), for Kiln.Build's water edits. Kiln puts no cap on a radius, an amount or a box
// and counts no reads or writes a step (since 0.2.0-dev.32.17: a large request is the game's work). What stays is
// safety: the thread gate, a box clamped to the simulation's area first (ClearBox clamps each side once only), every
// game call under SEH, the game's answers mapped to a status, and a fault or an answer Kiln does not know turning the
// writes off for the process (docs/re/world.md "Water writes"; docs/kiln/services/queries.md "Water writes").
#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>

#include "game_functions/queries.g.h"
#include "internal.h"
#include "seh.h"
#include "water_core.h"

namespace kq {
namespace {

namespace gf = kiln::gate::functions;

#define KQW_STR(s) KilnStr{s, sizeof(s) - 1}
constexpr char kWaterFeature[] = "queries.water";
constexpr char kWriteFeature[] = "queries.water_write";

// the update site both features rest on (queries/WaterServerUpdate, queries/water.server_sim)
int64_t g_sim_offset = -1;
std::atomic<void*> g_server{nullptr};  // the GameServer whose update ran last; cleared when the server world stops
std::atomic<unsigned long> g_update_thread{0};
thread_local bool t_in_update = false;
std::atomic<bool> g_told_thread{false};

// the reader
const char* g_off_why = nullptr;     // why it is off from the start (boot, on_ready)
std::atomic<bool> g_on{false};       // latched off: never back on in this process

// the writes
uintptr_t g_cell_at = 0;
int64_t g_origin = -1, g_origin_z = -1, g_size = -1, g_size_z = -1, g_add_added = -1;
float g_cell = 0;
const char* g_write_off_why = nullptr;
std::atomic<bool> g_write_on{false};  // latched off: never back on in this process

void report(const char* feature, uint32_t state, uint32_t reason, const char* why) {
    if (!g_caps || !g_caps->report) return;
    g_caps->report(g_owner, KilnStr{feature, std::strlen(feature)}, state, reason, KilnStr{why, std::strlen(why)});
}

void water_off(const char* why) {
    if (!g_on.exchange(false)) return;
    logf(KILN_LOG_ERROR, "queries: %s: %s is off for this process", why, kWaterFeature);
    report(kWaterFeature, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, why);
}

void write_off(const char* why) {
    if (!g_write_on.exchange(false)) return;
    logf(KILN_LOG_ERROR, "queries: %s: %s is off for this process", why, kWriteFeature);
    report(kWriteFeature, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, why);
}

// The GameServer's update: noted before and cleared after the game's own.
void on_update_before(gf::queries::waterServerUpdate::BeforeEvent& ev) {
    g_update_thread.store(GetCurrentThreadId(), std::memory_order_relaxed);
    g_server.store(ev.server, std::memory_order_release);
    t_in_update = true;
}

void on_update_after(gf::queries::waterServerUpdate::AfterEvent&) { t_in_update = false; }

KilnResult refuse(KilnQueryWaterResult* out, KilnStr reason) {
    out->ok = 0;
    out->reason = reason;
    return KILN_OK;
}

// ---- the gate, the reader's and the writes' ------------------------------------------------------------------------

enum class Gate { Open, NotTick, InsideProgram, NotReady, OtherThread, Faulted };

// The tick thread, and not mid-step: inside a world program or the update itself the world is changing. Safety: the game
// reads and writes its water only on its update's thread, so a call anywhere else could race it.
Gate gate_thread() {
    if (!g_api->on_tick_thread()) return Gate::NotTick;
    if (in_program() || t_in_update) return Gate::InsideProgram;
    return Gate::Open;
}

// A server world whose update ran, on this very thread (so between two of its updates), and its water resource.
Gate gate_world(const Clock& c, void** resource) {
    void* server = g_server.load(std::memory_order_acquire);
    if (!world_ready(c) || !server) return Gate::NotReady;
    const unsigned long here = GetCurrentThreadId(), there = g_update_thread.load(std::memory_order_relaxed);
    if (here != there) {
        if (!g_told_thread.exchange(true))
            logf(KILN_LOG_WARN, "queries: the game updates its water on thread %lu, the tick thread is %lu: water reads and writes answer OtherThread", there, here);
        return Gate::OtherThread;
    }
    if (!seh_copy(reinterpret_cast<uintptr_t>(server) + static_cast<uintptr_t>(g_sim_offset), resource, sizeof *resource)) return Gate::Faulted;
    return *resource ? Gate::Open : Gate::NotReady;
}

// The update site: the update's hook and the server's pointer to the simulation. False: *why says what is missing.
bool resolve_update_site(const char** why) {
    if (!gf::queries::waterServerUpdate::is_resolved()) {
        *why = "the server update's symbol is missing";
    } else if (g_api->constant(KQW_STR("queries/water.server_sim"), &g_sim_offset) != KILN_OK || g_sim_offset <= 0 ||
               g_sim_offset > 0xffff) {  // kiln-game-value: not a game value: a bound on sigdb's queries/water.server_sim (a disp32 the update reads), Town Portals 2.0.4's sanity range
        *why = "constant queries/water.server_sim is missing or not an offset into the server";
    } else {
        return true;
    }
    return false;
}

// An offset sigdb captured from an instruction that reads the simulation (a disp8/disp32): positive and small.
bool sim_offset(const char* name, int64_t* out) {
    return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK && *out > 0 &&
           *out <= 0xfffff;  // kiln-game-value: not a game value: a sanity bound on sigdb captures of disp32 offsets into the water simulation
}

// ---- the writes ----------------------------------------------------------------------------------------------------

KilnResult write_status(KilnQueryWaterWriteResult* out, uint32_t status) {
    out->status = status;
    out->ok = status == KILN_QUERY_WATER_WRITE_DONE;
    const char* why = water_write_reason(status);
    out->reason = KilnStr{why, std::strlen(why)};
    return KILN_OK;
}

// A game call faulted or answered what Kiln does not know: the water may have changed in part. This call says FAULT,
// every later one is KILN_ERR_UNAVAILABLE. Safety: every game call here goes through seh.cpp's guards (a fault is caught,
// never a crash of Kiln's own code), and this is where each guarded fault ends.
KilnResult write_fault(KilnQueryWaterWriteResult* out, KilnOwner owner, const char* what, unsigned long code) {
    char why[128];
    std::snprintf(why, sizeof why, "%s (0x%08lx)", what, code);
    logf(KILN_LOG_ERROR, "queries: a water write for owner %llu: %s", static_cast<unsigned long long>(owner), why);
    write_off(why);
    out->units = 0;
    return write_status(out, KILN_QUERY_WATER_WRITE_FAULT);
}

bool begin_write(KilnQueryWaterWriteResult* out) {
    if (!out || out->size < sizeof(KilnQueryWaterWriteResult)) return false;
    const uint32_t size = out->size;
    std::memset(out, 0, sizeof(KilnQueryWaterWriteResult));
    out->size = size;
    out->reason = KilnStr{"", 0};
    return true;
}

// The gate for a write. KILN_OK with *handle set: go on. KILN_OK with *handle NULL: out holds a refusal (NOT_READY).
// Anything else is the call's result. No calls are counted: every write the gate lets through goes to the game.
KilnResult open_write(KilnOwner owner, KilnQueryWaterWriteResult* out, void** handle) {
    *handle = nullptr;
    switch (gate_thread()) {
        case Gate::NotTick: return KILN_ERR_WRONG_THREAD;
        case Gate::InsideProgram: return out->reason = KQW_STR(kInsideProgram), KILN_ERR_WRONG_THREAD;
        default: break;
    }
    if (!g_write_on.load(std::memory_order_acquire)) return KILN_ERR_UNAVAILABLE;
    const Clock c = now();
    void* resource = nullptr;
    switch (gate_world(c, &resource)) {
        case Gate::NotReady: return write_status(out, KILN_QUERY_WATER_WRITE_NOT_READY);
        case Gate::OtherThread: return out->reason = KQW_STR("OtherThread"), KILN_ERR_WRONG_THREAD;
        case Gate::Faulted: return write_fault(out, owner, "reading the server's water simulation faulted", 0);
        default: break;
    }
    *handle = resource;
    return KILN_OK;
}

// The simulation's area as InArea, its test and ClearBox read it. False: a read faulted.
bool read_area(void* handle, WaterArea* area) {
    uintptr_t sim = 0;
    int32_t origin[2] = {};  // each pair read as the game's own movsd reads it: x, then y
    uint32_t size[2] = {};
    if (!seh_copy(reinterpret_cast<uintptr_t>(handle), &sim, sizeof sim) || !sim) return false;
    if (!seh_copy(sim + static_cast<uintptr_t>(g_origin), origin, sizeof origin) ||
        !seh_copy(sim + static_cast<uintptr_t>(g_origin_z), &area->origin[2], sizeof area->origin[2]) ||
        !seh_copy(sim + static_cast<uintptr_t>(g_size), size, sizeof size) ||
        !seh_copy(sim + static_cast<uintptr_t>(g_size_z), &area->size[2], sizeof area->size[2]))
        return false;
    area->origin[0] = origin[0], area->origin[1] = origin[1];
    area->size[0] = size[0], area->size[1] = size[1];
    area->cell = g_cell;
    return true;
}

// InArea for an Add or a Remove: 1 inside, 0 outside, -1 faulted (*code).
int in_area(void* handle, const int64_t* position, unsigned long* code) {
    const auto res = gf::queries::waterInArea::call(g_owner, handle, position);
    if (!res.ok()) {
        *code = res.status == KILN_GF_ERR_FAULTED ? 0xC0000005ul : static_cast<unsigned long>(res.status);
        return -1;
    }
    return res.value != 0 ? 1 : 0;
}

}  // namespace

void water_resolve() {
    g_off_why = nullptr;
    g_on.store(false, std::memory_order_release);
    const char* site = nullptr;
    if (!g_api->feature || !g_api->feature(KQW_STR(kWaterFeature))) {
        g_off_why = "the feature did not resolve on this game build";
    } else if (!resolve_update_site(&site)) {
        g_off_why = "a symbol or constant of queries.water is missing";
    } else if (!gf::queries::waterInside::is_resolved()) {
        g_off_why = "a symbol of queries.water is missing";
    }
    if (g_off_why) logf(KILN_LOG_WARN, "queries: %s: water is unavailable", g_off_why);

    g_write_off_why = nullptr;
    g_write_on.store(false, std::memory_order_release);
    g_cell_at = 0;
    int64_t* const offsets[] = {&g_origin, &g_origin_z, &g_size, &g_size_z, &g_add_added};
    const char* const offset_names[] = {"queries/water.origin", "queries/water.origin_z", "queries/water.size", "queries/water.size_z", "queries/water.add_added"};
    if (!g_api->feature || !g_api->feature(KQW_STR(kWriteFeature))) {
        g_write_off_why = "the feature did not resolve on this game build";
    } else if (!resolve_update_site(&site)) {
        g_write_off_why = site;
    } else {
        if (!gf::queries::waterAdd::is_resolved() || !gf::queries::waterRemove::is_resolved() ||
            !gf::queries::waterClearBox::is_resolved() || !gf::queries::waterInArea::is_resolved() ||
            g_api->symbol(KQW_STR("queries/WaterCellSize"), &g_cell_at) != KILN_OK || !g_cell_at)
            g_write_off_why = "a symbol of queries.water_write is missing";
        for (size_t i = 0; i < sizeof offsets / sizeof *offsets && !g_write_off_why; ++i)
            if (!sim_offset(offset_names[i], offsets[i])) g_write_off_why = "a constant of queries.water_write is missing or not an offset";
        // Add's Result: the error byte first and the units added at add_added, inside the scratch Kiln hands it
        if (!g_write_off_why && static_cast<uint64_t>(g_add_added) + sizeof(int32_t) > kWaterAddResultBytes)
            g_write_off_why = "constant queries/water.add_added is not inside Add's result";
    }
    if (g_write_off_why) logf(KILN_LOG_WARN, "queries: %s: water writes are unavailable", g_write_off_why);
}

// on_ready: the update's hook (an observer) goes in when either feature resolved; until it has run in a world, a
// question is "WorldNotReady" and a write NOT_READY.
void water_ready() {
    if (g_off_why && g_write_off_why) return;
    gf::Subscription after_sub =
        gf::queries::waterServerUpdate::after(g_owner, &on_update_after, 0, 0, "queries/WaterServerUpdate.after");
    gf::Subscription before_sub =
        after_sub ? gf::queries::waterServerUpdate::before(g_owner, &on_update_before, 0, 0, "queries/WaterServerUpdate")
                  : gf::Subscription{};
    if (!after_sub || !before_sub) {
        const KilnResult rc = !after_sub ? after_sub.status() : before_sub.status();
        after_sub.reset();
        const char* why = "the server update's hook did not go in";
        logf(KILN_LOG_ERROR, "queries: queries/WaterServerUpdate: refused (%d); water is unavailable", static_cast<int>(rc));
        if (!g_off_why) report(kWaterFeature, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, why), g_off_why = why;
        if (!g_write_off_why) report(kWriteFeature, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, why), g_write_off_why = why;
        return;
    }
    (void)after_sub.detach();
    (void)before_sub.detach();
    if (!g_off_why) {
        g_on.store(true, std::memory_order_release);
        logf(KILN_LOG_INFO, "queries: water on (the server's simulation at +0x%llx; read between its updates, on their thread)",
             static_cast<unsigned long long>(g_sim_offset));
    }
    if (g_write_off_why) return;
    // the cell's size in metres: the float the game's own area test and ClearBox load (queries/WaterCellSize)
    WaterArea probe{{0, 0, 0}, {1, 1, 1}, 0};
    if (!seh_copy(g_cell_at, &probe.cell, sizeof probe.cell) || !water_area_ok(probe)) {
        g_write_off_why = "the water's cell size (queries/WaterCellSize) is not readable or not a size";
        logf(KILN_LOG_ERROR, "queries: %s: water writes are unavailable", g_write_off_why);
        report(kWriteFeature, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, g_write_off_why);
        return;
    }
    g_cell = probe.cell;
    g_write_on.store(true, std::memory_order_release);
    logf(KILN_LOG_INFO, "queries: water writes on (Add, Remove, ClearBox between the server's updates; cell %.3f m)",
         static_cast<double>(g_cell));
}

void water_world_closed() { g_server.store(nullptr, std::memory_order_release); }

KilnResult KILN_CALL t_water(KilnOwner owner, const KilnQueryWaterRequest* req, KilnQueryWaterResult* out) {
    if (!out || out->size < sizeof(KilnQueryWaterResult)) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t size = out->size;
    std::memset(out, 0, sizeof(KilnQueryWaterResult));
    out->size = size;
    out->reason = KilnStr{"", 0};
    if (!valid_water_request(req) || !water_coord(req->at.y + req->max_rise)) return KILN_ERR_INVALID_ARGUMENT;
    switch (gate_thread()) {
        case Gate::NotTick: return KILN_ERR_WRONG_THREAD;
        case Gate::InsideProgram: return out->reason = KQW_STR(kInsideProgram), KILN_ERR_WRONG_THREAD;
        default: break;
    }
    if (!g_on.load(std::memory_order_acquire)) return KILN_ERR_UNAVAILABLE;
    const Clock c = now();
    void* resource = nullptr;
    switch (gate_world(c, &resource)) {
        case Gate::NotReady: return refuse(out, KQW_STR("WorldNotReady"));
        case Gate::OtherThread: return refuse(out, KQW_STR("OtherThread"));
        case Gate::Faulted: water_off("reading the server's water simulation faulted"); return KILN_ERR_UNAVAILABLE;
        default: break;
    }
    if (!frame_charge(owner, 1)) return refuse(out, KQW_STR("FrameBudget"));
    const int64_t x = water_fixed(req->at.x), z = water_fixed(req->at.z);
    unsigned long code = 0;
    const WaterLevel level = water_level(req->max_rise, [&](double rise) -> int {
        const int64_t position[3] = {x, water_fixed(req->at.y + rise), z};
        const auto res = gf::queries::waterInside::call(g_owner, resource, position);
        if (!res.ok()) {
            code = res.status == KILN_GF_ERR_FAULTED ? 0xC0000005ul : static_cast<unsigned long>(res.status);
            return -1;
        }
        return res.value != 0 ? 1 : 0;
    });
    if (level.fault) {
        char why[96];
        std::snprintf(why, sizeof why, "the game's in-water test faulted (0x%08lx)", code);
        water_off(why);
        return KILN_ERR_UNAVAILABLE;
    }
    out->ok = 1;
    out->wet = level.wet;
    out->surface = level.surface;
    out->depth = level.depth;
    out->probes = level.probes;
    return KILN_OK;
}

KilnResult KILN_CALL t_water_add(KilnOwner owner, const KilnQueryWaterWriteRequest* req, KilnQueryWaterWriteResult* out) {
    if (!begin_write(out) || !valid_water_write(req, true)) return KILN_ERR_INVALID_ARGUMENT;
    void* handle = nullptr;
    if (const KilnResult rc = open_write(owner, out, &handle); rc != KILN_OK || !handle) return rc;
    alignas(16) const int64_t position[3] = {water_fixed(req->at.x), water_fixed(req->at.y), water_fixed(req->at.z)};
    unsigned long code = 0;
    const int inside = in_area(handle, position, &code);
    if (inside < 0) return write_fault(out, owner, "the game's water area test faulted", code);
    if (!inside) return write_status(out, KILN_QUERY_WATER_WRITE_OUTSIDE);
    alignas(16) unsigned char result[kWaterAddResultBytes] = {};
    if (const auto res = gf::queries::waterAdd::call(g_owner, result, handle, position, req->units, static_cast<float>(req->radius),
                                                     (req->flags & KILN_QUERY_WATER_F_SPHERE) ? uint8_t{1} : uint8_t{0});
        !res.ok())
        return write_fault(out, owner, "the game's water Add faulted",
                           res.status == KILN_GF_ERR_FAULTED ? 0xC0000005ul : static_cast<unsigned long>(res.status));
    int32_t added = 0;
    std::memcpy(&added, result + g_add_added, sizeof added);
    const uint32_t status = water_add_status(result[0]);
    if (status == KILN_QUERY_WATER_WRITE_FAULT || added < 0)
        return write_fault(out, owner, "the game's water Add answered what Kiln does not know (error, added)", static_cast<unsigned long>(result[0]));
    out->units = static_cast<uint32_t>(added);
    return write_status(out, status);
}

KilnResult KILN_CALL t_water_remove(KilnOwner owner, const KilnQueryWaterWriteRequest* req, KilnQueryWaterWriteResult* out) {
    if (!begin_write(out) || !valid_water_write(req, false)) return KILN_ERR_INVALID_ARGUMENT;
    void* handle = nullptr;
    if (const KilnResult rc = open_write(owner, out, &handle); rc != KILN_OK || !handle) return rc;
    alignas(16) const int64_t position[3] = {water_fixed(req->at.x), water_fixed(req->at.y), water_fixed(req->at.z)};
    unsigned long code = 0;
    const int inside = in_area(handle, position, &code);
    if (inside < 0) return write_fault(out, owner, "the game's water area test faulted", code);
    if (!inside) return write_status(out, KILN_QUERY_WATER_WRITE_OUTSIDE);
    const auto res = gf::queries::waterRemove::call(g_owner, handle, position, req->units, static_cast<float>(req->radius));
    if (!res.ok())
        return write_fault(out, owner, "the game's water Remove faulted",
                           res.status == KILN_GF_ERR_FAULTED ? 0xC0000005ul : static_cast<unsigned long>(res.status));
    out->units = res.value;
    return write_status(out, KILN_QUERY_WATER_WRITE_DONE);
}

KilnResult KILN_CALL t_water_clear_box(KilnOwner owner, const KilnQueryWaterBoxRequest* req, KilnQueryWaterWriteResult* out) {
    if (!begin_write(out) || !valid_water_box(req)) return KILN_ERR_INVALID_ARGUMENT;
    void* handle = nullptr;
    if (const KilnResult rc = open_write(owner, out, &handle); rc != KILN_OK || !handle) return rc;
    WaterArea area{};
    if (!read_area(handle, &area)) return write_fault(out, owner, "reading the water simulation's area faulted", 0);
    if (!water_area_ok(area)) return write_status(out, KILN_QUERY_WATER_WRITE_NOT_READY);  // no area yet
    WaterClamp clamp{};
    if (!water_clamp_box(area, req->min, req->max, &clamp)) return write_status(out, KILN_QUERY_WATER_WRITE_OUTSIDE);
    if (const auto res = gf::queries::waterClearBox::call(g_owner, handle, clamp.box); !res.ok())
        return write_fault(out, owner, "the game's water ClearBox faulted",
                           res.status == KILN_GF_ERR_FAULTED ? 0xC0000005ul : static_cast<unsigned long>(res.status));
    out->min = clamp.min;
    out->max = clamp.max;
    return write_status(out, KILN_QUERY_WATER_WRITE_DONE);
}

}  // namespace kq
