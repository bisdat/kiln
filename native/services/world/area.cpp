// SPDX-License-Identifier: MIT
// gate: binder worldState (kiln.world.area: owner-scoped leases that keep a far area loaded; three hooks add a lease's point to the game's own per-step lists, nothing else is written)
// gate: raw-function resolves return-address anchor world/DespawnGatherReturn for caller classification
// kiln.world.area (native/core/abi/services/kiln_world_area.h, since 0.2.0-dev.32.14): World.KeepAreaLoaded's native
// side. The lease table and what the hooks do with a point are area_core.h (host-tested); here they meet the game:
// the sigdb features world.keep_area.{relevance,creatures,cells} (sigdb/symbols/server.d/world-area.json) and kiln.types'
// keen::WorldTransform. The sites, and what to do at each, are Town Portals 2.0.4's (GreeneyeDS / Greeneye0, MIT;
// src/portal_travel.cpp ObserversHook, GatherHook, UnloadHook); docs/re/world.md "Keeping a far area".
//
// Nothing is hooked until a lease asks for a part (keep, on the tick thread). The hooks run on the game's threads (the
// despawn check on several workers at once): they read the published points (area_core.h Published, no lock, no wait)
// and pass straight through while there are none. A fault in a hook's body turns that part off for the process; the
// game's own function still runs.
#include <windows.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>

#include "area_core.h"
#include "game_functions/world.g.h"
#include "kiln_game_enum.hpp"
#include "services/kiln_caps.h"
#include "services/kiln_hooks.h"
#include "services/kiln_world_area.h"
#include "wraps.h"  // game_in_slice

namespace kw {
namespace {

namespace gf = kiln::gate::functions;

using kw_area::Point;
constexpr uint32_t kCells = KILN_WORLD_AREA_CELLS, kCreatures = KILN_WORLD_AREA_CREATURES, kRelevant = KILN_WORLD_AREA_RELEVANT;
constexpr const char* kRow = "world.keep_area";

kw_area::Table g_table;
kw_area::Published g_pub;
std::mutex g_pub_mu;              // one publisher at a time (the tick, an owner retiring, a world stopping)
uint64_t g_pub_rev = ~0ull;       // the table revision last published (under g_pub_mu)
uint32_t g_pub_off = 0;           // the parts off when it was published (under g_pub_mu)
std::atomic<uintptr_t> g_lease_world{0};  // the server world the live leases were taken in

kw_area::Layout g_lay;
uint32_t g_have = 0;              // parts this build has (sigdb features and layouts; creatures also kiln.types)
std::string g_why[3];             // why a part is not here on this build (cells, creatures, relevance): boot and on_ready
std::atomic<uint32_t> g_off{0};   // parts off for the process (a fault, a hook that did not go in)
std::atomic<const char*> g_off_why[3] = {};  // why (a constant text: hooks write it on the game's threads)
std::atomic<uint32_t> g_hooked{0};
std::atomic<bool> g_row_dirty{false};
uintptr_t g_at_gather_ret = 0;

std::atomic<uint64_t> g_slots_known{0}, g_slots_present{0};  // what the observer hook saw of the leases' player slots
// What the observer hook saw of one world's player slots is not the next world's: a lease taken there before the next
// Pre would otherwise count a player who was here as seen, and end PlayerLeft before its own player joined.
void forget_slots() {
    g_slots_known.store(0, std::memory_order_release);
    g_slots_present.store(0, std::memory_order_release);
}
std::atomic<uint64_t> c_hot{0}, c_hot_skipped{0}, c_creatures{0}, c_creatures_skipped{0}, c_cells{0}, c_faults{0};

int part_index(uint32_t part) { return part == kCells ? 0 : part == kCreatures ? 1 : 2; }
const char* part_name(uint32_t part) { return part == kCells ? "cells" : part == kCreatures ? "creatures" : "relevance"; }

bool feature(const char* n) { return g_api->feature(KilnStr{n, std::strlen(n)}); }
uintptr_t sym(const char* n) {
    uintptr_t a = 0;
    return g_api->symbol(KilnStr{n, std::strlen(n)}, &a) == KILN_OK ? a : 0;
}
int64_t cst(const char* n) {
    int64_t v = -1;
    return g_api->constant(KilnStr{n, std::strlen(n)}, &v) == KILN_OK ? v : -1;
}
// A captured d8 that the game uses as a signed displacement from an entry's end (`[r9 - 0x40]`).
int64_t from_end(int64_t stride, int64_t d8) {
    return stride < 0 || d8 < 0 || d8 > 0xff ? -1 : stride + static_cast<int8_t>(static_cast<uint8_t>(d8));
}

uint64_t now_ms() { return GetTickCount64(); }

// A live server world, as the core knows it (the session); kiln.world's own pointer without the session member.
bool world_live() {
    if (g_api->size >= offsetof(KilnApi, session) + sizeof(void*) && g_api->session) {
        KilnSessionInfo s{};
        s.size = sizeof s;
        if (g_api->session(&s) == KILN_OK) return s.worlds[KILN_WORLD_SERVER] != 0;
    }
    return g_world.load(std::memory_order_acquire) != 0;
}
bool is_server_storage(const void* storage) {
    const uintptr_t w = g_world.load(std::memory_order_acquire);
    return w && L.world_storage >= 0 && reinterpret_cast<uintptr_t>(storage) == storage_of(w);
}

// The table's live points, with the parts that are off taken out, for the hooks.
void publish() {
    std::lock_guard lock(g_pub_mu);
    Point pts[kw_area::kMaxLeases];
    uint64_t rev = 0;
    const uint32_t n = g_table.points(pts, &rev);
    const uint32_t off = g_off.load(std::memory_order_acquire);
    if (rev == g_pub_rev && off == g_pub_off) return;
    for (uint32_t i = 0; i < n; ++i) pts[i].parts &= ~off;
    g_pub.publish(pts, n);
    g_pub_rev = rev;
    g_pub_off = off;
}

// `why` is a constant text.
void part_off(uint32_t part, const char* why, unsigned long code) {
    g_off_why[part_index(part)].store(why, std::memory_order_release);
    if (g_off.fetch_or(part, std::memory_order_acq_rel) & part) return;
    g_table.drop_part(part);
    g_row_dirty.store(true, std::memory_order_release);
    if (code)
        KW_E("world.keep_area.%s: %s (exception 0x%08lx); that part is off until the server restarts", part_name(part), why, code);
    else
        KW_E("world.keep_area.%s: %s; that part is off until the server restarts", part_name(part), why);
}
void fault(uint32_t part, unsigned long code) {
    c_faults.fetch_add(1, std::memory_order_relaxed);
    part_off(part, "its hook faulted", code);
}

// ---- the hooks ------------------------------------------------------------------------------------------------------

struct RelevanceCtx {
    uint8_t* storage;
    const Point* p;
    uint32_t n;
    uint32_t set, skipped;
};
// Each RELEVANT point's player gets its hot point, unless the game set it this step or already sends that player less.
void relevance_body(void* c) {
    auto& x = *static_cast<RelevanceCtx*>(c);
    const uint8_t* states = nullptr;
    uint64_t count = 0;
    if (uint8_t* block = *reinterpret_cast<uint8_t**>(x.storage + g_lay.send_states)) {
        states = *reinterpret_cast<uint8_t**>(block + g_lay.states_data);
        count = *reinterpret_cast<uint64_t*>(block + g_lay.states_count);
    }
    const bool readable = states && count <= kw_area::kMaxSendStates;
    for (uint32_t i = 0; i < x.n; ++i) {
        const Point& p = x.p[i];
        if (!(p.parts & kRelevant) || p.slot >= static_cast<uint64_t>(g_lay.hot_count) || p.slot >= 64) continue;
        if (readable) {
            const uint64_t bit = uint64_t{1} << p.slot;
            if (kw_area::player_present(states, count, p.slot, g_lay)) g_slots_present.fetch_or(bit, std::memory_order_relaxed);
            else g_slots_present.fetch_and(~bit, std::memory_order_relaxed);
            g_slots_known.fetch_or(bit, std::memory_order_release);
        }
        if (kw_area::send_shrunk(kw_area::send_factor(states, count, p.slot, g_lay)) || !kw_area::set_hot_point(x.storage, g_lay, p))
            ++x.skipped;
        else
            ++x.set;
    }
}
void on_observers(gf::world::observerList::BeforeEvent& ev) {
    auto* storage = static_cast<uint8_t*>(ev.storage);
    if (storage && !g_pub.empty() && !(g_off.load(std::memory_order_relaxed) & kRelevant) && is_server_storage(storage)) {
        Point pts[kw_area::kMaxLeases];
        uint32_t n = 0;
        if (g_pub.read(pts, &n) && n) {
            RelevanceCtx c{storage, pts, n, 0, 0};
            unsigned long code = 0;
            if (!seh_call(&relevance_body, &c, &code)) {
                fault(kRelevant, code);
            } else {
                if (c.set) c_hot.fetch_add(c.set, std::memory_order_relaxed);
                if (c.skipped) c_hot_skipped.fetch_add(c.skipped, std::memory_order_relaxed);
            }
        }
    }
}

struct CreatureCtx {
    uint8_t* list;
    const Point* p;
    uint32_t n;
    uint32_t added, skipped;
};
// Each CREATURES point joins the positions the despawn check compares creatures with, as a player standing there.
void creature_body(void* c) {
    auto& x = *static_cast<CreatureCtx*>(c);
    // kiln-game-value: sigdb @world/DespawnGather.list: the list is {data, count, capacity}; count and capacity are captured, data is the field before them (creatures_layout_ok holds them at the second and third fields)
    uint8_t* data = *reinterpret_cast<uint8_t**>(x.list);
    auto* count = reinterpret_cast<uint64_t*>(x.list + g_lay.list_count);
    const uint64_t capacity = *reinterpret_cast<uint64_t*>(x.list + g_lay.list_capacity);
    for (uint32_t i = 0; i < x.n; ++i) {
        if (!(x.p[i].parts & kCreatures)) continue;
        if (kw_area::append_creature_point(data, count, capacity, g_lay, x.p[i]))
            ++x.added;
        else
            ++x.skipped;
    }
}
void on_gather(gf::world::despawnGather::AfterEvent& ev) {
    if (!ev.list || ev.caller() != g_at_gather_ret || g_pub.empty() || (g_off.load(std::memory_order_relaxed) & kCreatures))
        return;
    Point pts[kw_area::kMaxLeases];
    uint32_t n = 0;
    if (!g_pub.read(pts, &n) || !n) return;
    CreatureCtx c{static_cast<uint8_t*>(ev.list), pts, n, 0, 0};
    unsigned long code = 0;
    if (!seh_call(&creature_body, &c, &code)) {
        fault(kCreatures, code);
    } else {
        if (c.added) c_creatures.fetch_add(c.added, std::memory_order_relaxed);
        if (c.skipped) c_creatures_skipped.fetch_add(c.skipped, std::memory_order_relaxed);
    }
}

struct CellCtx {
    uint8_t* storage;
    uint8_t* cell;
    const Point* p;
    uint32_t n;
    bool keep;
};
void cell_body(void* c) {
    auto& x = *static_cast<CellCtx*>(c);
    const uint8_t* grid = *reinterpret_cast<uint8_t**>(x.storage + g_lay.cell_grid);
    if (!grid) return;
    uint32_t columns = 0, index = 0;
    std::memcpy(&columns, grid + g_lay.grid_columns, sizeof columns);
    std::memcpy(&index, x.cell + g_lay.cell_index, sizeof index);
    const double size = static_cast<double>(g_lay.cell_size);
    double x0 = 0, z0 = 0;
    x.keep = kw_area::cell_corner(index, columns, size, &x0, &z0) && kw_area::keeps_cell(x.p, x.n, x0, z0, size);
}
// The game asks to unload a far cell every step; a cell a lease holds is refused ("did nothing") and asked for again.
void on_unload(gf::world::sceneCellUnload::BeforeEvent& ev) {
    auto* storage = static_cast<uint8_t*>(ev.storage);
    auto* cell = static_cast<uint8_t*>(ev.cell);
    if (storage && cell && !g_pub.empty() && !(g_off.load(std::memory_order_relaxed) & kCells) && is_server_storage(storage)) {
        Point pts[kw_area::kMaxLeases];
        uint32_t n = 0;
        if (g_pub.read(pts, &n) && n) {
            CellCtx c{storage, cell, pts, n, false};
            unsigned long code = 0;
            if (!seh_call(&cell_body, &c, &code)) {
                fault(kCells, code);
            } else if (c.keep) {
                c_cells.fetch_add(1, std::memory_order_relaxed);
                ev.cancel(0);
            }
        }
    }
}

// The parts `want` asks for that are here and not hooked yet go in now (tick thread). A hook that does not go in turns
// its part off.
void hook_parts(uint32_t want) {
    want &= g_have & ~g_off.load() & ~g_hooked.load();
    auto install = [](uint32_t part, const char* label, gf::Subscription sub) {
        if (sub) {
            sub.detach();
            g_hooked.fetch_or(part);
            KW_I("world.keep_area.%s: %s hooked (the first lease asked for it)", part_name(part), label);
        } else {
            KW_E("world.keep_area.%s: %s: subscribe failed (%d)", part_name(part), label, static_cast<int>(sub.status()));
            part_off(part, "its hook did not go in (see kiln.log)", 0);
        }
    };
    if (want & kCells)
        install(kCells, "world/SceneCellUnload",
                gf::world::sceneCellUnload::before(g_owner, &on_unload, 0, 0, "world/SceneCellUnload"));
    if (want & kCreatures)
        install(kCreatures, "world/DespawnGather",
                gf::world::despawnGather::after(g_owner, &on_gather, 0, 0, "world/DespawnGather"));
    if (want & kRelevant)
        install(kRelevant, "world/ObserverList",
                gf::world::observerList::before(g_owner, &on_observers, 0, 0, "world/ObserverList"));
    g_row_dirty.store(true, std::memory_order_release);
}

// ---- the row ---------------------------------------------------------------------------------------------------------

void report_row() {
    if (!g_api->service) return;
    const auto* caps = static_cast<const KilnCapsApi*>(
        g_api->service(KilnStr{KILN_CAPS_SERVICE, sizeof(KILN_CAPS_SERVICE) - 1}, KILN_CAPS_VERSION));
    if (!caps || caps->header.size < offsetof(KilnCapsApi, report) + sizeof(void*) || !caps->report) return;
    const uint32_t on = g_have & ~g_off.load();
    std::string text, off;
    for (uint32_t part : {kCells, kCreatures, kRelevant}) {
        if (on & part) {
            text += text.empty() ? "" : ", ";
            text += part_name(part);
        } else {
            const char* fault = g_off_why[part_index(part)].load(std::memory_order_acquire);
            off += off.empty() ? "" : "; ";
            off += std::string(part_name(part)) + ": " + (g_have & part && fault ? std::string(fault) : g_why[part_index(part)]);
        }
    }
    uint32_t state = KILN_CAP_AVAILABLE, reason = KILN_CAP_REASON_NONE;
    if (on) {
        text = "a far area kept loaded on the server (" + text + ")" + (off.empty() ? "" : "; off: " + off);
    } else {
        state = KILN_CAP_UNAVAILABLE;
        reason = g_off.load() & g_have ? KILN_CAP_REASON_FAULTED : KILN_CAP_REASON_SYMBOL_MISSING;
        text = "no part of a kept area works here: " + off;
    }
    caps->report(g_owner, KilnStr{kRow, std::strlen(kRow)}, state, reason, KilnStr{text.data(), text.size()});
}

// ---- the table --------------------------------------------------------------------------------------------------------

bool tick_thread() { return g_api->on_tick_thread() && !game_in_slice(); }

uint32_t KILN_CALL a_parts() { return g_have & ~g_off.load(std::memory_order_acquire); }

KilnResult KILN_CALL a_keep(KilnOwner owner, const KilnWorldAreaRequest* r, KilnWorldAreaReply* out) {
    if (!out || out->size < sizeof(KilnWorldAreaReply) || !kw_area::valid_request(r)) return KILN_ERR_INVALID_ARGUMENT;
    if (!tick_thread()) return KILN_ERR_WRONG_THREAD;
    const uint32_t size = out->size;
    std::memset(out, 0, sizeof *out);
    out->size = size;
    const bool world = world_live();
    if (world) {
        // a lease of an earlier world does not carry over
        const uintptr_t w = g_world.load(std::memory_order_acquire), held = g_lease_world.load();
        if (held && held != w) {
            g_table.end_all(KILN_WORLD_AREA_END_WORLD_STOPPED);
            forget_slots();
        }
        g_lease_world.store(w);
        hook_parts(kCells | kCreatures | (r->player_slot != kw_area::kNoPlayer ? kRelevant : 0u));
    }
    const uint32_t available = g_have & g_hooked.load() & ~g_off.load();
    const uint32_t hot_count = g_lay.hot_count > 0 ? static_cast<uint32_t>(g_lay.hot_count) : 0;
    uint64_t id = 0;
    uint32_t parts = 0;
    const uint32_t refusal = g_table.keep(owner, *r, now_ms(), available, hot_count, world, &id, &parts);
    if (refusal == KILN_WORLD_AREA_REFUSED_NONE) {
        out->ok = 1;
        out->lease = id;
        out->parts = parts;
        out->reason = KilnStr{"", 0};
        publish();
    } else {
        out->refusal = refusal;
        const char* why = kw_area::refusal_name(refusal);
        out->reason = KilnStr{why, std::strlen(why)};
    }
    if (g_row_dirty.exchange(false)) report_row();
    return KILN_OK;
}

KilnResult KILN_CALL a_renew(KilnOwner owner, uint64_t lease, uint32_t seconds) {
    if (seconds > KILN_WORLD_AREA_MAX_SECONDS) return KILN_ERR_INVALID_ARGUMENT;
    if (!tick_thread()) return KILN_ERR_WRONG_THREAD;
    return g_table.renew(owner, lease, seconds, now_ms()) ? KILN_OK : KILN_ERR_NOT_FOUND;
}

KilnResult KILN_CALL a_release(KilnOwner owner, uint64_t lease) {
    if (!tick_thread()) return KILN_ERR_WRONG_THREAD;
    if (!g_table.release(owner, lease)) return KILN_ERR_NOT_FOUND;
    publish();
    return KILN_OK;
}

KilnResult KILN_CALL a_info(uint64_t lease, KilnWorldAreaInfo* out) {
    if (!out || out->size < sizeof(KilnWorldAreaInfo)) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t size = out->size;
    std::memset(out, 0, sizeof *out);
    out->size = size;
    return g_table.info(lease, now_ms(), out) ? KILN_OK : KILN_ERR_NOT_FOUND;
}

KilnResult KILN_CALL a_status(KilnWorldAreaStatus* out) {
    if (!out || out->size < sizeof(KilnWorldAreaStatus)) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t size = out->size;
    std::memset(out, 0, sizeof *out);
    out->size = size;
    out->parts = a_parts();
    out->leases = g_table.live_count();
    out->hooked = g_hooked.load();
    out->hot_points = c_hot.load();
    out->hot_skipped = c_hot_skipped.load();
    out->creature_points = c_creatures.load();
    out->creature_skipped = c_creatures_skipped.load();
    out->cells_kept = c_cells.load();
    out->faults = c_faults.load();
    return KILN_OK;
}

const KilnWorldAreaApi kAreaTable = {
    {sizeof(KilnWorldAreaApi), KILN_WORLD_AREA_VERSION}, &a_parts, &a_keep, &a_renew, &a_release, &a_info, &a_status,
};

void KILN_CALL owner_retiring(KilnOwner owner, void*) {
    if (const uint32_t n = g_table.end_owner(owner)) {
        KW_I("world.keep_area: owner %llu retired (its mod unloaded); its %u lease(s) ended", static_cast<unsigned long long>(owner), n);
        publish();
    }
}

}  // namespace

void area_resolve() {
    // relevance: the observer list and its hot points and send states
    const bool rel = feature("world.keep_area.relevance");
    g_lay.hot_x = cst("world/storage.hot_x");
    g_lay.hot_z = cst("world/storage.hot_z");
    g_lay.hot_set = cst("world/storage.hot_set");
    g_lay.hot_count = cst("world/hot.count");
    g_lay.hot_stride = cst("world/hot.stride");
    g_lay.send_states = cst("world/storage.send_states");
    g_lay.states_count = cst("world/send_states.count");
    g_lay.states_data = cst("world/send_states.data");
    g_lay.state_player = cst("world/send_state.player");
    g_lay.state_stride = cst("world/send_state.stride");
    g_lay.state_factor = cst("world/send_state.factor");
    if (!rel || !gf::world::observerList::is_resolved()) g_why[2] = "world.keep_area.relevance did not resolve on this game build";
    else if (!kw_area::relevance_layout_ok(g_lay)) g_why[2] = "the hot point or send state layout this build captured is not one Kiln can use";
    else g_have |= kRelevant;
    // creatures: the despawn check's player list (the transform's fields come from kiln.types at on_ready)
    const bool cre = feature("world.keep_area.creatures");
    g_at_gather_ret = sym("world/DespawnGatherReturn");
    g_lay.list_count = cst("world/gather_list.count");
    g_lay.list_capacity = cst("world/gather_list.capacity");
    g_lay.entry_stride = cst("world/gather_entry.stride");
    g_lay.entry_id = from_end(g_lay.entry_stride, cst("world/gather_entry.id_from_end"));
    g_lay.entry_transform = from_end(g_lay.entry_stride, cst("world/gather_entry.transform_from_end"));
    if (!cre || !gf::world::despawnGather::is_resolved() || !g_at_gather_ret)
        g_why[1] = "world.keep_area.creatures did not resolve on this game build";
    // cells: the unload request and the grid
    const bool cel = feature("world.keep_area.cells");
    g_lay.cell_grid = cst("world/storage.cell_grid");
    g_lay.grid_columns = cst("world/cell_grid.columns");
    g_lay.cell_index = cst("world/cell.index");
    g_lay.cell_size = cst("world/scene_cell.size");
    if (!cel || !gf::world::sceneCellUnload::is_resolved()) g_why[0] = "world.keep_area.cells did not resolve on this game build";
    else if (!kw_area::cells_layout_ok(g_lay)) g_why[0] = "the scene cell layout this build captured is not one Kiln can use";
    else g_have |= kCells;
    if (L.world_storage < 0) {
        g_have = 0;
        for (std::string& w : g_why)
            if (w.empty()) w = "kiln.world has no world storage offset on this build";
    }
    // a lease ends with its owner (its mod unloads)
    if (g_api->service) {
        const auto* hooks = static_cast<const KilnHooksApi*>(
            g_api->service(KilnStr{KILN_HOOKS_SERVICE, sizeof(KILN_HOOKS_SERVICE) - 1}, KILN_HOOKS_VERSION));
        KilnHandle h = 0;
        if (!hooks || hooks->header.size < offsetof(KilnHooksApi, unsubscribe_owner_retiring) + sizeof(void*) ||
            !hooks->subscribe_owner_retiring || hooks->subscribe_owner_retiring(g_owner, &owner_retiring, nullptr, &h) != KILN_OK)
            KW_W("world.keep_area: no owner-retiring observer here; a lease ends on release, expiry or world stop only");
    }
}

void area_ready() {
    // creatures: keen::WorldTransform's position, the orientation's w and the scale, by name on the running build
    if (g_why[1].empty()) {
        const KilnTypesApi* t = kiln::game_enum::types(g_api);
        uint64_t pos = 0, rot = 0, w = 0, scale = 0;
        uint32_t pos_size = 0, rot_size = 0, w_size = 0, scale_size = 0;
        // kiln-game-value: kiln.types keen::WorldTransform.position, keen::WorldTransform.scale, keen::Quaternion.w: the reflected sizes must hold what Kiln writes (three i64, three floats, a float)
        const bool fields = t && kiln::game_enum::field(t, "keen::WorldTransform", "position", &pos, &pos_size) && pos_size == 3 * sizeof(int64_t) &&
                            kiln::game_enum::field(t, "keen::WorldTransform", "orientation", &rot, &rot_size) &&
                            kiln::game_enum::field(t, "keen::Quaternion", "w", &w, &w_size) && w_size == sizeof(float) && w + w_size <= rot_size &&
                            kiln::game_enum::field(t, "keen::WorldTransform", "scale", &scale, &scale_size) && scale_size == 3 * sizeof(float);
        if (!t) {
            g_why[1] = "kiln.types (the game's reflection) is not loaded: keen::WorldTransform's fields are unknown";
        } else if (!fields) {
            g_why[1] = "keen::WorldTransform's position, orientation (w) and scale are not what kiln.types reflects on this build";
        } else {
            g_lay.tf_position = static_cast<int64_t>(pos);
            g_lay.tf_w = static_cast<int64_t>(rot + w);
            g_lay.tf_scale = static_cast<int64_t>(scale);
            if (kw_area::creatures_layout_ok(g_lay)) g_have |= kCreatures;
            else g_why[1] = "the despawn list this build captured is not one Kiln can use (a {data, count, capacity} list whose entries hold a keen::WorldTransform)";
        }
    }
    if (L.world_storage < 0) g_have = 0;
    report_row();
    KW_I("world.keep_area: cells %s, creatures %s, relevance %s (nothing hooked until a lease asks)",
         g_have & kCells ? "on" : g_why[0].c_str(), g_have & kCreatures ? "on" : g_why[1].c_str(),
         g_have & kRelevant ? "on" : g_why[2].c_str());
}

void area_pre() {
    const uintptr_t held = g_lease_world.load(std::memory_order_relaxed);
    if (held && held != g_world.load(std::memory_order_acquire)) {
        // a new world without a stop event in between
        if (const uint32_t n = g_table.end_all(KILN_WORLD_AREA_END_WORLD_STOPPED))
            KW_I("world.keep_area: a new server world; the %u lease(s) of the last one ended", n);
        g_lease_world.store(0);
        forget_slots();
    }
    g_table.expire(now_ms());
    const uint64_t known = g_slots_known.exchange(0, std::memory_order_acquire);
    if (known && g_table.players(known, g_slots_present.load(std::memory_order_relaxed)))
        KW_I("world.keep_area: a lease's player left; its lease ended");
    publish();
    if (g_row_dirty.exchange(false)) report_row();
}

void area_world_event(const KilnWorldEvent* event) {
    if (!event || event->kind != KILN_WORLD_SERVER || event->event != KILN_WORLD_STOPPING) return;
    if (const uint32_t n = g_table.end_all(KILN_WORLD_AREA_END_WORLD_STOPPED))
        KW_I("world.keep_area: the server world stops; its %u lease(s) ended", n);
    g_lease_world.store(0);
    publish();
    forget_slots();
}

KilnResult area_register(const KilnApi* api, KilnOwner owner) {
    return api->register_service(owner, KilnStr{KILN_WORLD_AREA_SERVICE, sizeof(KILN_WORLD_AREA_SERVICE) - 1}, &kAreaTable);
}

}  // namespace kw
