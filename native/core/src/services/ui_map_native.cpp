// SPDX-License-Identifier: MIT
// gate: binder localMap (the explored map and the map's zoom steps of this client: the client-owned kind localMap,
// schema/registry/localMap.json; DESIGN 8.1 G15)
// kiln.map v3 (abi/services/kiln_map.h; lane gel-native-map): the explored map (fog of war) read and revealed, the
// player's discovery range scaled, the map's zoom steps given by a mod. Guided by Worst Map (GreeneyeDS,
// worst-map-mod-enshrouded, MIT: IsPositionExploredByCharacter, FogRevealHook, ApplyMapZoomSteps); Kiln reads the layout
// from the game's own code per build (sigdb/symbols/client.d/map-native.json) instead of compiled-in offsets. Plain C++
// over Env (ui_values_internal.h), as ui_map.cpp; the pure parts are ui_map_native.h (tests/map_native_test.cpp).
// Evidence: docs/re/creative-mode-146.md Part 3 section 1, docs/re/map.md "The explored map".
//
//   raw link on rules/client.FogDiscover   map.fog.reveal: FogDiscover(FogOfWar*, const float2* xz, float range), the
//                                           fog_of_war system's one call a client step for the local player. The link
//                                           is the innermost (priority kDiscoverPriority): it scales the range by the
//                                           newest owner's fog_range, calls the game's discover, then paints one queued
//                                           reveal with the game's discover on the same object (range = 2 x radius).
//   reads of the client world's FogOfWar     map.fog: the header (depth, tile counts, the texel block) at each UI tick,
//                                           the tiles fog_read asks for on the main thread, all under guards.
//   writes into the map's view               map.zoom (ui_map.cpp's link inside MapCanvasDraw, the UI thread): the zoom
//                                           steps' window, its count byte and the step index (ui_map_native.h).
// What changes the player's progress: only fog_reveal (the game's own discover paints, marks and saves the tiles with
// the character) and fog_range (the game's own discover paints a wider or narrower disc round the player). Each reveal
// is logged with its owner.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_set>
#include <vector>

#include "game_functions/rules.g.h"
#include "game_functions/ui.g.h"
#include "services/kiln_map.h"
#include "ui_map_native.h"
#include "ui_values_internal.h"

namespace kiln::uivalues {
namespace {
using namespace mapnative;

constexpr const char* kFogRow = "map.fog";
constexpr const char* kRevealRow = "map.fog.reveal";
constexpr const char* kZoomStepsRow = "map.zoom";
constexpr const char* kMarkerRefreshRow = "map.markers.refresh";
// kiln-game-value: not a game value: Kiln's link order (the innermost link, next to the game's code)
constexpr int32_t kDiscoverPriority = -1000;

using DiscoverFn = void (*)(void* fow, const float* xz, float range);

struct FogPlan {
    bool read = false, reveal = false, zoom = false, marker_refresh = false;
    std::string why_read, why_reveal, why_zoom, why_refresh;
    uintptr_t marker_rebuild = 0;
    int64_t cache_dirty = 0, cache_dirty_value = 0;
    uintptr_t discover = 0;
    int64_t tiles = 0, depth = 0, texels = 0, edge_shift = 0, tile_shift = 0;
    float texel = 0;  // metres a texel (1 / the game's texels per metre)
};
FogPlan g_plan;                       // nmu
std::atomic<bool> g_read_on{false};   // map.fog now (a faulted read turns it off for the session)
std::atomic<bool> g_reveal_on{false}; // map.fog.reveal now (the link went in)
DiscoverFn g_discover_next = nullptr;

std::mutex& nmu() {
    static std::mutex* m = new std::mutex;  // never destroyed (as ui_map.cpp's)
    return *m;
}

struct Reveal {
    uint64_t id = 0;
    KilnOwner owner = 0;
    KilnMapDoneFn done = nullptr;
    void* user = nullptr;
    uint64_t session = 0, made_ms = 0;
    double x = 0, z = 0, radius = 0;
};
struct RevealEnd {
    KilnMapResult r;
    KilnMapDoneFn done;
    void* user;
    KilnOwner owner;
};
// Retirement and publication share nmu: an in-flight setter's earlier owner_alive result may already be stale.
std::unordered_set<KilnOwner> g_retired_owners; // nmu; owner IDs are not reused
std::vector<Reveal> g_reveals;      // nmu: in order, one painted a step
std::vector<RevealEnd> g_rev_ended;     // nmu: delivered at the next UI tick
uint64_t g_rev_next = 1;
std::atomic<uint64_t> g_discover_ms{0};   // when the game's discover last ran (the link)
std::vector<RangeEntry> g_ranges;         // nmu
std::atomic<float> g_range{1.0f};         // range_in_force(g_ranges), read by the link

struct ZoomOwner {
    KilnOwner owner = 0;
    std::vector<float> scales;  // rising (the API's order)
};
std::vector<ZoomOwner> g_zoom_owners;  // nmu: the newest last
uint64_t g_zoom_gen = 0;               // nmu: moves when the list in force changes
// The UI thread's window (map_native_draw only)
ZoomWindow g_window;
uint64_t g_window_gen = 0;
bool g_window_desc = true;           // the view's order of the list (the game's own order, read at each take-over)
std::vector<float> g_game_steps;     // the game's own steps the view held when the window took it

KilnMapFogExtent g_extent_latest{};
KilnMapFog g_fog_latest{};  // nmu: the last UI tick's

// Shared map/markers invalidation (Worst Map RefreshMapMarkers / RebuildPinListsHook). The live map-state argument
// reaches this hook only on the game's UI thread. No game pointer is remembered: every map drawn in a pending frame
// gets the build's dirty byte before the original's own cache test, even if its list count has not changed.
using MarkerRebuildFn = void (*)(void*);
MarkerRebuildFn g_marker_rebuild_next = nullptr;
std::atomic<bool> g_marker_refresh_on{false};
std::atomic<uint64_t> g_marker_revision{0};
uint64_t g_marker_applied = 0; // UI thread only
struct MarkerFrame { uint64_t revision = 0; bool active = false, pending = false, seen = false; };
thread_local MarkerFrame t_marker_frame;
thread_local bool t_in_reveal = false;

struct MapNativeGfSubs {
    gf::Subscription marker_rebuild;
    gf::Subscription fog_before;
    gf::Subscription fog_after;
};
MapNativeGfSubs& map_native_gf_subs() {
    static auto* s = new MapNativeGfSubs();
    return *s;
}

void marker_rebuild_before_impl(void* state) {
    if (t_marker_frame.active && t_marker_frame.pending && g_marker_refresh_on.load()) {
        int64_t offset = 0;
        uint8_t value = 0;
        {
            std::lock_guard lk(nmu());
            offset = g_plan.cache_dirty;
            value = static_cast<uint8_t>(g_plan.cache_dirty_value);
        }
        if (state && env().write && env().write(reinterpret_cast<uintptr_t>(state) + static_cast<uintptr_t>(offset),
                                               &value, sizeof value)) {
            t_marker_frame.seen = true;
        } else {
            g_marker_refresh_on = false;
            const char* why = "map.markers.refresh: writing the live map's dirty byte faulted";
            { std::lock_guard lk(nmu()); g_plan.why_refresh = why; }
            if (env().row_off) env().row_off(kMarkerRefreshRow, why);
            logf(KILN_LOG_ERROR, "kiln.map: %s; marker rule changes are refused", why);
        }
    }
}

void hk_marker_rebuild(void* state) {
    marker_rebuild_before_impl(state);
    g_marker_rebuild_next(state);
}

void reveal_end_locked(const Reveal& q, uint32_t status, uint32_t why, const char* text) {
    RevealEnd e{};
    e.r.size = sizeof e.r;
    e.r.op = KILN_MAP_OP_REVEAL;
    e.r.id = q.id;
    e.r.status = status;
    e.r.why = why;
    KilnUiScreen s{};
    s.size = sizeof s;
    if (env().screen && env().screen(&s)) e.r.frame = s.frame;
    std::snprintf(e.r.reason, sizeof e.r.reason, "%s", text);
    e.done = q.done;
    e.user = q.user;
    e.owner = q.owner;
    g_rev_ended.push_back(e);
}

uint64_t client_session_now() {
    ClientNow now;
    return env().client && env().client(&now) ? now.session : 0;
}

bool on_ui_thread() {
    KilnUiScreen s{};
    s.size = sizeof s;
    return env().thread_id && env().screen && env().screen(&s) && s.ui_thread && env().thread_id() == s.ui_thread;
}

std::string owner_text(KilnOwner owner) { return env().owner_name ? env().owner_name(owner) : std::string("a mod"); }

// The client world's explored map now (main thread): its object and grid. False: no client world or no object; *bad:
// an object whose header is not a measured shape (map.fog goes off).
bool fog_now(uintptr_t* fow, FogGrid* g, uintptr_t* block, bool* bad, float* world_width = nullptr) {
    *bad = false;
    const uintptr_t w = env().client_world ? env().client_world() : 0;
    const uintptr_t f = w && env().singleton ? env().singleton(w, "FogOfWar") : 0;
    if (!f) return false;
    FogPlan p;
    {
        std::lock_guard lk(nmu());
        p = g_plan;
    }
    uint32_t tiles[2] = {};
    float depth = 0;
    uintptr_t b = 0;
    if (!env().read || !env().read(tiles, f + static_cast<uintptr_t>(p.tiles), sizeof tiles) ||
        !game_read(f + static_cast<uintptr_t>(p.depth), &depth) || !game_read(f + static_cast<uintptr_t>(p.texels), &b)) {
        *bad = true;
        return false;
    }
    FogGrid grid{p.texel, depth, tiles[0], tiles[1], static_cast<uint32_t>(p.edge_shift), static_cast<uint32_t>(p.tile_shift)};
    if (!b) return false;  // a world whose fog has no tiles yet (being set up)
    if (!grid.valid()) {
        *bad = true;
        return false;
    }
    if (world_width) {
        *world_width = 0;
        // The qualified FogOfWar header starts with float2 size: docs/re/creative-mode-146.md Part 3.1.
        // The captured depth must be its second float (4), not a guessed field of a new build's object.
        float size[2]{};
        if (p.depth == sizeof(float) && env().read(size, f, sizeof size) && std::isfinite(size[0]) && size[0] > 0 &&
            size[0] <= double(grid.width()) * grid.texel && size[1] == depth) *world_width = size[0];
    }
    *fow = f;
    *g = grid;
    *block = b;
    return true;
}

void read_off(const char* why) {
    if (!g_read_on.exchange(false)) return;
    {
        std::lock_guard lk(nmu());
        g_plan.why_read = why;
    }
    logf(KILN_LOG_ERROR, "kiln.map: %s: the explored map's read is off for this session (map.fog)", why);
}

// ---- the discover link (the game's thread of the fog_of_war system) ----

void fog_before_impl(float* range) {
    if (t_in_reveal) return;
    const float scale = g_reveal_on.load() ? g_range.load(std::memory_order_relaxed) : 1.0f;
    if (scale != 1.0f && std::isfinite(*range) && *range > 0) *range = *range * scale;
}

void fog_after_impl(void* fow) {
    if (t_in_reveal) return;
    if (env().tick_ms) g_discover_ms.store(env().tick_ms(), std::memory_order_relaxed);
    if (!g_reveal_on.load()) return;
    // A new world's first simulation step can precede its first UI tick: never use that tick's old session here.
    const uint64_t session = client_session_now();
    if (!session) return;
    Reveal q;
    uintptr_t discover_addr = 0;
    {
        std::lock_guard lk(nmu());
        // the first reveal of this session; a stale one waits for the tick to end it
        auto it = std::find_if(g_reveals.begin(), g_reveals.end(),
                               [&](const Reveal& v) { return !v.session || v.session == session; });
        if (it == g_reveals.end()) return;
        q = *it;
        g_reveals.erase(it);
        discover_addr = g_plan.discover;
    }
    const float point[2] = {static_cast<float>(q.x), static_cast<float>(q.z)};
    struct RevealGuard {
        bool prev = t_in_reveal;
        RevealGuard() { t_in_reveal = true; }
        ~RevealGuard() { t_in_reveal = prev; }
    } reveal_guard;
    const uintptr_t fn_addr = g_discover_next ? reinterpret_cast<uintptr_t>(g_discover_next) : discover_addr;
    const bool ok = env().call_fog && env().call_fog(fn_addr, reinterpret_cast<uintptr_t>(fow), point,
                                                     static_cast<float>(q.radius * 2.0));
    char text[KILN_MAP_REASON];
    std::lock_guard lk(nmu());
    if (ok) {
        std::snprintf(text, sizeof text, "revealed %.0f m round (%.0f, %.0f) on the explored map", q.radius, q.x, q.z);
        reveal_end_locked(q, KILN_MAP_DONE, KILN_MAP_WHY_NONE, text);
    } else {
        g_reveal_on = false;
        g_ranges.clear();
        g_range = 1.0f;
        g_plan.why_reveal = "map.fog.reveal: the game's discover faulted on a reveal";
        reveal_end_locked(q, KILN_MAP_REFUSED, KILN_MAP_WHY_UNAVAILABLE,
                   "the game's discover faulted: reveals are off for this session, nothing more is painted");
    }
}

void hk_discover(void* fow, const float* xz, float range) {
    float r = range;
    fog_before_impl(&r);
    g_discover_next(fow, xz, r);
    fog_after_impl(fow);
}

// ---- the zoom steps (ui_map.cpp's MapCanvasDraw link, the UI thread) ----

bool read_steps(uintptr_t view, const MapZoomFields& f, float* steps, uint8_t* count, uintptr_t* index_at,
                uint64_t* index) {
    return game_read(view + static_cast<uintptr_t>(f.step_count), count) && *count >= 1 && *count <= f.room &&
           env().read(steps, view + static_cast<uintptr_t>(f.steps), sizeof(float) * *count) &&
           game_read(view + static_cast<uintptr_t>(f.index), index_at) && *index_at && game_read(*index_at, index);
}

bool write_steps(uintptr_t view, const MapZoomFields& f, const float* steps, uint8_t count, uintptr_t index_at,
                 uint64_t index) {
    return env().write && env().write(view + static_cast<uintptr_t>(f.steps), steps, sizeof(float) * count) &&
           env().write(view + static_cast<uintptr_t>(f.step_count), &count, 1) &&
           env().write(index_at, &index, sizeof index);
}

}  // namespace

// ---- ui_map.cpp's entry points ----

void map_native_plan() {
    auto feature = [](const char* row, std::string* why) {
        if (!env().row_available || !env().row_available(row)) {
            *why = std::string(row) + " did not resolve on this build";
            return false;
        }
        std::string q;
        if (!env().qualified || !env().qualified(row, &q)) {
            *why = q.empty() ? std::string(row) + " is not qualified for this build" : q;
            return false;
        }
        return true;
    };
    FogPlan p;
    if (feature(kFogRow, &p.why_read)) {
        uintptr_t scale_at = 0;
        float scale = 0;
        struct Need {
            const char* name;
            int64_t* out;
        };
        const Need need[] = {{"map/fog.tiles", &p.tiles},         {"map/fog.depth", &p.depth},
                             {"map/fog.texels", &p.texels},       {"map/fog.edge_shift", &p.edge_shift},
                             {"map/fog.tile_shift", &p.tile_shift}};
        bool ok = true;
        for (const Need& n : need) ok = ok && sig_constant(n.name, n.out) && *n.out >= 0 && *n.out <= 0x1000;
        if (!ok)
            p.why_read = "map.fog: the explored map's fields did not resolve or look wrong on this build";
        else if (!sig_symbol("map/FogTexelScale", &scale_at) || !game_read(scale_at, &scale) || !std::isfinite(scale) ||
                 scale <= 0)
            p.why_read = "map.fog: the game's texels per metre could not be read";
        else if (!env().client_world || !env().singleton)
            p.why_read = "map.fog: this kiln-core cannot find the client world's data";
        else {
            p.texel = 1.0f / scale;
            FogGrid probe{p.texel, 1.0f, 1, 1, static_cast<uint32_t>(p.edge_shift), static_cast<uint32_t>(p.tile_shift)};
            if (!probe.valid())
                p.why_read = "map.fog: the explored map's tiles are not the measured shape";
            else
                p.read = true;
        }
    }
    if (feature(kRevealRow, &p.why_reveal)) {
        if (!sig_symbol("rules/client.FogDiscover", &p.discover))
            p.why_reveal = "map.fog.reveal: the game's discover did not resolve";
        else if (!env().call_fog || (!gf_api() && !env().hook_raw))
            p.why_reveal = "map.fog.reveal: this kiln-core cannot link or call the game's discover";
        else
            p.reveal = true;
    }
    if (feature(kZoomStepsRow, &p.why_zoom)) p.zoom = true;
    if (feature(kMarkerRefreshRow, &p.why_refresh)) {
        if (!sig_symbol("ui/MapRebuildMarkers", &p.marker_rebuild) ||
            !sig_constant("map/cache.dirty", &p.cache_dirty) || p.cache_dirty < 0 || p.cache_dirty > 0x100000 ||
            !sig_constant("map/cache.dirty_value", &p.cache_dirty_value) || p.cache_dirty_value <= 0 || p.cache_dirty_value > 255)
            p.why_refresh = "map.markers.refresh: the live map's dirty field/value did not resolve on this build";
        else if (!env().write || (!gf_api() && !env().hook_raw))
            p.why_refresh = "map.markers.refresh: this core cannot guard the dirty-byte write or link the rebuild";
        else
            p.marker_refresh = true;
    }
    if (!p.marker_refresh && env().row_available && env().row_available(kMarkerRefreshRow)) {
        if (env().row_off) env().row_off(kMarkerRefreshRow, p.why_refresh.c_str());
        logf(KILN_LOG_WARN, "kiln.map: %s; marker rule changes are refused", p.why_refresh.c_str());
    }
    std::lock_guard lk(nmu());
    g_plan = p;
    g_read_on = p.read;
}

void map_native_hook() {
    FogPlan p;
    {
        std::lock_guard lk(nmu());
        p = g_plan;
    }
    const KilnGateFunctionsApi* api = gf_api();
    if (p.marker_refresh) {
        bool refresh_ok = false;
        if (gf_use_or_prod(api, api && gf::ui::mapRebuildMarkers::is_resolved(api))) {
            auto sub = gf::ui::mapRebuildMarkers::before(
                api, 0, [](const gf::ui::mapRebuildMarkers::BeforeEvent& ev) { marker_rebuild_before_impl(ev.state); },
                0, 0, "map.markers.refresh/MapRebuildMarkers");
            if (sub) {
                map_native_gf_subs().marker_rebuild = std::move(sub);
                refresh_ok = true;
            }
        } else {
            const KilnResult refresh_rc =
                env().hook_raw ? env().hook_raw(p.marker_rebuild, "map.markers.refresh/MapRebuildMarkers", 0,
                                                reinterpret_cast<void*>(&hk_marker_rebuild),
                                                reinterpret_cast<void**>(&g_marker_rebuild_next))
                               : KILN_ERR_UNAVAILABLE;
            refresh_ok = refresh_rc == KILN_OK && g_marker_rebuild_next != nullptr;
        }
        if (refresh_ok) {
            g_marker_refresh_on = true;
        } else {
            const char* why = "map.markers.refresh: linking the map's marker-layer rebuild failed";
            { std::lock_guard lk(nmu()); g_plan.why_refresh = why; }
            if (env().row_off) env().row_off(kMarkerRefreshRow, why);
            logf(KILN_LOG_ERROR, "kiln.map: %s; marker rule changes are refused", why);
        }
    }
    if (!p.reveal) return;
    KilnResult rc = KILN_OK;
    bool reveal_ok = false;
    if (gf_use_or_prod(api, api && gf::rules::fogDiscover::is_resolved(api))) {
        // Subscribe after first, then before, for FogDiscover.
        auto after = gf::rules::fogDiscover::after(
            api, 0, [](const gf::rules::fogDiscover::AfterEvent& ev) { fog_after_impl(ev.fow); },
            kDiscoverPriority, 0, "map.fog/FogDiscover");
        gf::Subscription before;
        if (after) {
            before = gf::rules::fogDiscover::before(
                api, 0, [](gf::rules::fogDiscover::BeforeEvent& ev) { fog_before_impl(&ev.range); },
                kDiscoverPriority, 0, "map.fog/FogDiscover");
        }
        if (after && before) {
            auto& subs = map_native_gf_subs();
            subs.fog_after = std::move(after);
            subs.fog_before = std::move(before);
            reveal_ok = true;
        } else {
            rc = !after ? after.status() : before.status();
            before.reset();
            after.reset();
        }
    } else {
        rc = env().hook_raw ? env().hook_raw(p.discover, "map.fog/FogDiscover", kDiscoverPriority,
                                             reinterpret_cast<void*>(&hk_discover),
                                             reinterpret_cast<void**>(&g_discover_next))
                            : KILN_ERR_UNAVAILABLE;
        reveal_ok = rc == KILN_OK && g_discover_next != nullptr;
    }
    if (reveal_ok) {
        g_reveal_on = true;
        logf(KILN_LOG_INFO, "kiln.map: the explored map can be revealed and its discovery range scaled (map.fog.reveal)");
        return;
    }
    std::lock_guard lk(nmu());
    g_plan.why_reveal = "map.fog.reveal: linking the game's discover failed";
    logf(KILN_LOG_ERROR, "kiln.map: linking the game's discover failed (%d): no reveals, no discovery range", rc);
}

void map_native_frame_begin() {
    t_marker_frame = MarkerFrame{};
    t_marker_frame.active = true;
    t_marker_frame.revision = g_marker_revision.load();
    t_marker_frame.pending = t_marker_frame.revision != g_marker_applied;
}

void map_native_frame_end() {
    if (t_marker_frame.pending && t_marker_frame.seen && g_marker_refresh_on.load())
        g_marker_applied = t_marker_frame.revision;
    t_marker_frame = MarkerFrame{};
}

KilnResult KILN_CALL map_invalidate_markers(uint32_t request) {
    if (request > 1) return KILN_ERR_INVALID_ARGUMENT;
    try {
        if (!env().client_side || !env().client_side() || !map_native_ensure() || !map_installed() ||
            !g_marker_refresh_on.load()) return KILN_ERR_UNAVAILABLE;
        if (request) ++g_marker_revision;
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

// kiln.ui's post-frame UI tick (the main thread): the explored map's header for fog(), the reveals that ended or waited
// too long, their done calls.
void map_native_tick(bool installed) {
    const uint64_t session = client_session_now();
    KilnMapFog f{};
    f.size = sizeof f;
    f.session = session;
    bool present = false;
    float world_width = 0;
    if (g_read_on.load()) {
        uintptr_t fow = 0, block = 0;
        FogGrid g;
        bool bad = false;
        present = fog_now(&fow, &g, &block, &bad, &world_width);
        if (bad) read_off("the explored map's header could not be read or is not a measured shape");
        if (present) {
            f.flags |= KILN_MAP_FOG_PRESENT;
            f.texel_metres = g.texel;
            f.world_depth = g.depth;
            f.width = g.width();
            f.height = g.height();
            f.tile_texels = g.edge();
        }
    }
    const uint64_t now = env().tick_ms ? env().tick_ms() : 0;
    std::vector<RevealEnd> ended;
    {
        std::lock_guard lk(nmu());
        const uint64_t last = g_discover_ms.load();
        for (Reveal& q : g_reveals) {
            const char* why = nullptr;
            uint32_t code = 0;
            if (!installed || !g_reveal_on.load())
                code = KILN_MAP_WHY_UNAVAILABLE, why = "kiln.map could not link the game's discover (kiln.log says why): nothing was revealed";
            else if (!session)
                code = KILN_MAP_WHY_NO_FOG, why = "no client world: nothing was revealed";
            else if (q.session && q.session != session)
                code = KILN_MAP_WHY_STALE_SESSION, why = "the client session changed: nothing was revealed";
            else if (now > q.made_ms + KILN_MAP_REVEAL_WAIT_MS && now > last + KILN_MAP_REVEAL_WAIT_MS)
                code = KILN_MAP_WHY_NOT_SEEN, why = "the game did not discover in 10 s (no local player, or it is not "
                                                    "playing): nothing was revealed";
            if (why) {
                reveal_end_locked(q, KILN_MAP_REFUSED, code, why);
                q.id = 0;
            }
        }
        g_reveals.erase(std::remove_if(g_reveals.begin(), g_reveals.end(), [](const Reveal& q) { return !q.id; }),
                        g_reveals.end());
        ended.swap(g_rev_ended);
        f.flags |= (g_plan.read && g_read_on.load() ? KILN_MAP_FOG_READ : 0u) | (g_reveal_on.load() ? KILN_MAP_FOG_REVEAL : 0u) |
                   (g_plan.zoom ? KILN_MAP_FOG_ZOOM_STEPS : 0u);
        f.range_scale = g_range.load();
        g_fog_latest = f;
        g_extent_latest = {};
        if (present && world_width > 0 && (f.flags & KILN_MAP_FOG_READ))
            g_extent_latest = {sizeof(KilnMapFogExtent), 0, session, world_width, f.world_depth};
    }
    for (RevealEnd& e : ended) {
        if (env().owner_alive && !env().owner_alive(e.owner)) continue;
        if (e.r.status == KILN_MAP_DONE)
            logf(KILN_LOG_INFO, "kiln.map: %s %s (reveal %llu)", owner_text(e.owner).c_str(), e.r.reason,
                 static_cast<unsigned long long>(e.r.id));
        if (!env().call_map_done || !env().call_map_done(e.done, &e.r, e.user))
            logf(KILN_LOG_ERROR, "kiln.map: a reveal's done callback faulted (reveal %llu)",
                 static_cast<unsigned long long>(e.r.id));
    }
}

// Inside MapCanvasDraw, after the game drew the map (the UI thread; map.zoom planned and its fields read).
void map_native_draw(uintptr_t view, const MapZoomFields& f) {
    std::vector<float> list;
    uint64_t gen = 0;
    {
        std::lock_guard lk(nmu());
        if (!g_plan.zoom) return;
        if (!g_zoom_owners.empty()) list = g_zoom_owners.back().scales;
        gen = g_zoom_gen;
    }
    if (list.empty() && !g_window.active) return;
    float steps[16] = {};
    uint8_t count = 0;
    uintptr_t index_at = 0;
    uint64_t index = 0;
    if (f.room < 2 || f.room > 16 || !read_steps(view, f, steps, &count, &index_at, &index)) return;
    uint64_t shown = std::min<uint64_t>(index, count - 1u);
    bool ours = g_window.active && zoom_window_shown(g_window, f.room, steps, count);
    if (list.empty() || gen != g_window_gen) {
        // the list went or changed: the game's own steps back where the view still holds the old window
        if (ours && !g_game_steps.empty() && g_game_steps.size() <= f.room) {
            const float now = steps[shown];
            uint64_t near = 0;
            for (uint64_t i = 1; i < g_game_steps.size(); ++i)
                if (std::fabs(std::log(g_game_steps[i] / now)) < std::fabs(std::log(g_game_steps[near] / now))) near = i;
            if (!write_steps(view, f, g_game_steps.data(), static_cast<uint8_t>(g_game_steps.size()), index_at, near)) {
                logf(KILN_LOG_ERROR, "kiln.map: writing the game's zoom steps back faulted");
                return;
            }
            count = static_cast<uint8_t>(g_game_steps.size());
            std::copy(g_game_steps.begin(), g_game_steps.end(), steps);
            index = shown = near;
            ours = false;
        }
        g_window = ZoomWindow{};
        g_window_gen = gen;
        if (list.empty()) return;
        g_window.list = list;
    }
    if (!ours) {
        // the view holds the game's own steps (a map that opened, or the first frame of a list): its order and steps
        g_window_desc = count >= 2 ? steps[0] > steps[count - 1] : true;
        g_game_steps.assign(steps, steps + count);
        g_window.list = list;
        if (g_window_desc) std::reverse(g_window.list.begin(), g_window.list.end());
        g_window.active = false;
    }
    const ZoomWrite w = zoom_window_frame(&g_window, f.room, steps, count, index, steps[shown]);
    if (!w.write) return;
    if (!write_steps(view, f, zoom_window_scales(g_window), static_cast<uint8_t>(w.count), index_at, w.index)) {
        logf(KILN_LOG_ERROR, "kiln.map: writing the map's zoom steps faulted: zoom_steps is off for this session");
        std::lock_guard lk(nmu());
        g_plan.zoom = false;
        g_plan.why_zoom = "map.zoom: writing the map's zoom steps faulted";
    }
}

void map_native_owner_retired(KilnOwner owner) {
    std::lock_guard lk(nmu());
    g_retired_owners.insert(owner);
    g_reveals.erase(std::remove_if(g_reveals.begin(), g_reveals.end(), [&](const Reveal& q) { return q.owner == owner; }),
                    g_reveals.end());
    g_rev_ended.erase(std::remove_if(g_rev_ended.begin(), g_rev_ended.end(), [&](const RevealEnd& e) { return e.owner == owner; }),
                  g_rev_ended.end());
    range_set(&g_ranges, owner, 1.0f);
    g_range = range_in_force(g_ranges);
    const size_t before = g_zoom_owners.size();
    const bool newest = before && g_zoom_owners.back().owner == owner;
    g_zoom_owners.erase(std::remove_if(g_zoom_owners.begin(), g_zoom_owners.end(),
                                       [&](const ZoomOwner& z) { return z.owner == owner; }),
                        g_zoom_owners.end());
    if (newest) ++g_zoom_gen;
}

void map_native_reset_for_tests() {
    auto& subs = map_native_gf_subs();
    subs.fog_before.reset();
    subs.fog_after.reset();
    subs.marker_rebuild.reset();
    t_in_reveal = false;
    std::lock_guard lk(nmu());
    g_plan = FogPlan{};
    g_read_on = false;
    g_reveal_on = false;
    g_discover_next = nullptr;
    g_retired_owners.clear();
    g_reveals.clear();
    g_rev_ended.clear();
    g_rev_next = 1;
    g_discover_ms = 0;
    g_ranges.clear();
    g_range = 1.0f;
    g_zoom_owners.clear();
    g_zoom_gen = 0;
    g_window = ZoomWindow{};
    g_window_gen = 0;
    g_game_steps.clear();
    g_fog_latest = KilnMapFog{};
    g_extent_latest = {};
    g_marker_rebuild_next = nullptr;
    g_marker_refresh_on = false;
    g_marker_revision = 0;
    g_marker_applied = 0;
    t_marker_frame = MarkerFrame{};
}

// ---- the table's v3 functions (ui_map.cpp's g_map_api) ----

KilnResult KILN_CALL map_fog(KilnMapFog* out) {
    if (!out || out->size < sizeof(KilnMapFog)) return KILN_ERR_INVALID_ARGUMENT;
    try {
        KilnMapFog f{};
        f.size = sizeof f;
        f.range_scale = 1.0f;
        if (!env().client_side || !env().client_side()) {
            std::snprintf(f.reason, sizeof f.reason, "the explored map is a game client's");
            std::memcpy(out, &f, sizeof f);
            return KILN_ERR_UNAVAILABLE;
        }
        if (!map_native_ensure()) {
            std::snprintf(f.reason, sizeof f.reason, "kiln.map's view (map.view) is off on this build");
            std::memcpy(out, &f, sizeof f);
            return KILN_ERR_UNAVAILABLE;
        }
        std::string why;
        {
            std::lock_guard lk(nmu());
            if (g_fog_latest.size) f = g_fog_latest;
            if (!g_fog_latest.size) {  // no tick yet: what is planned
                f.flags = (g_plan.read ? KILN_MAP_FOG_READ : 0u) | (g_plan.reveal ? KILN_MAP_FOG_REVEAL : 0u) |
                          (g_plan.zoom ? KILN_MAP_FOG_ZOOM_STEPS : 0u);
                f.range_scale = g_range.load();
            }
            f.reveals_pending = static_cast<uint32_t>(g_reveals.size());
            auto add = [&](const std::string& w) { why += (why.empty() ? "" : "; ") + w; };
            if (!(f.flags & KILN_MAP_FOG_READ)) add(g_plan.why_read.empty() ? "map.fog is off" : g_plan.why_read);
            if (!(f.flags & KILN_MAP_FOG_REVEAL))
                add(g_plan.why_reveal.empty() ? "map.fog.reveal is off" : g_plan.why_reveal);
            if (!(f.flags & KILN_MAP_FOG_ZOOM_STEPS)) add(g_plan.why_zoom.empty() ? "map.zoom is off" : g_plan.why_zoom);
        }
        f.zoom_steps_room = map_zoom_room();
        f.size = sizeof f;
        std::snprintf(f.reason, sizeof f.reason, "%s", why.c_str());
        std::memcpy(out, &f, sizeof f);  // a larger caller struct keeps its tail
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL map_fog_extent(KilnMapFogExtent* out) {
    if (!out || out->size < sizeof *out) return KILN_ERR_INVALID_ARGUMENT;
    KilnMapFog f{}; f.size = sizeof f;
    const auto rc = map_fog(&f);
    if (rc != KILN_OK) return rc;
    if (!(f.flags & KILN_MAP_FOG_READ) || !g_read_on.load()) return KILN_ERR_UNAVAILABLE;
    const uint64_t session = client_session_now();
    std::lock_guard lk(nmu());
    if (!session || g_extent_latest.size == 0 || g_extent_latest.session != session) return KILN_ERR_NOT_FOUND;
    std::memcpy(out, &g_extent_latest, sizeof *out);
    return KILN_OK;
}

KilnResult KILN_CALL map_fog_read(uint32_t column, uint32_t row, uint32_t width, uint32_t height, uint8_t* out,
                                  uint32_t stride) {
    if (!out || !width || !height || width > 4096 || height > 4096 || stride < width) return KILN_ERR_INVALID_ARGUMENT;
    try {
        if (!env().client_side || !env().client_side() || !map_native_ensure() || !g_read_on.load()) return KILN_ERR_UNAVAILABLE;
        if (!on_ui_thread()) return KILN_ERR_WRONG_THREAD;
        uintptr_t fow = 0, block = 0;
        FogGrid g;
        bool bad = false;
        if (!fog_now(&fow, &g, &block, &bad)) {
            if (!bad) return KILN_ERR_NOT_FOUND;
            read_off("the explored map's header could not be read or is not a measured shape");
            return KILN_ERR_INTERNAL;
        }
        const uint64_t tile_bytes = uint64_t{1} << g.tile_shift;
        auto fetch = [&](uint64_t tile, uint8_t* bytes) {
            return env().read(bytes, block + static_cast<uintptr_t>(tile * tile_bytes), static_cast<size_t>(tile_bytes));
        };
        if (!fog_copy(g, fetch, column, row, width, height, out, stride)) {
            read_off("reading the explored map's tiles faulted");
            return KILN_ERR_INTERNAL;
        }
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL map_fog_reveal(KilnOwner owner, const KilnMapReveal* req, KilnMapDoneFn done, void* user,
                                    uint64_t* id) {
    if (id) *id = 0;
    if (!owner || !req || !done || !id || req->size < sizeof(KilnMapReveal)) return KILN_ERR_INVALID_ARGUMENT;
    if (!std::isfinite(req->x) || !std::isfinite(req->z) || !std::isfinite(req->radius) || req->radius <= 0 ||
        req->radius > KILN_MAP_REVEAL_RADIUS_MAX)
        return KILN_ERR_INVALID_ARGUMENT;
    try {
        if (!env().client_side || !env().client_side()) return KILN_ERR_UNAVAILABLE;
        if (env().owner_alive && !env().owner_alive(owner)) return KILN_ERR_REVOKED;
        if (!map_native_ensure()) return KILN_ERR_UNAVAILABLE;
        {
            std::lock_guard lk(nmu());
            if (!g_plan.reveal) return KILN_ERR_UNAVAILABLE;
        }
        if (map_installed() && !g_reveal_on.load()) return KILN_ERR_UNAVAILABLE;
        if (!on_ui_thread()) return KILN_ERR_WRONG_THREAD;
        std::lock_guard lk(nmu());
        if (g_retired_owners.count(owner)) return KILN_ERR_REVOKED;
        if (g_reveals.size() >= KILN_MAP_REVEALS) return KILN_ERR_BUFFER_TOO_SMALL;
        Reveal q;
        q.id = g_rev_next++;
        q.owner = owner;
        q.done = done;
        q.user = user;
        q.session = req->session;
        q.made_ms = env().tick_ms ? env().tick_ms() : 0;
        q.x = req->x, q.z = req->z, q.radius = req->radius;
        g_reveals.push_back(q);
        *id = q.id;
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL map_fog_range(KilnOwner owner, float scale) {
    if (!owner || !std::isfinite(scale) || scale < KILN_MAP_FOG_RANGE_MIN || scale > KILN_MAP_FOG_RANGE_MAX)
        return KILN_ERR_INVALID_ARGUMENT;
    try {
        if (!env().client_side || !env().client_side()) return KILN_ERR_UNAVAILABLE;
        if (env().owner_alive && !env().owner_alive(owner)) return KILN_ERR_REVOKED;
        if (!map_native_ensure()) return KILN_ERR_UNAVAILABLE;
        std::lock_guard lk(nmu());
        if (g_retired_owners.count(owner)) return KILN_ERR_REVOKED;
        if (!g_plan.reveal || (map_installed() && !g_reveal_on.load())) return KILN_ERR_UNAVAILABLE;
        range_set(&g_ranges, owner, scale);
        g_range = range_in_force(g_ranges);
        logf(KILN_LOG_INFO, "kiln.map: %s set the discovery range's scale to %.3g (in force: %.3g)", owner_text(owner).c_str(),
             scale, g_range.load());
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL map_zoom_steps(KilnOwner owner, const float* scales, uint32_t count) {
    if (!owner || count == 1 || count > KILN_MAP_ZOOM_STEPS_MAX || (count && !scales)) return KILN_ERR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < count; ++i)
        if (!std::isfinite(scales[i]) || scales[i] <= 0 || (i && !(scales[i] > scales[i - 1])))
            return KILN_ERR_INVALID_ARGUMENT;
    try {
        if (!env().client_side || !env().client_side()) return KILN_ERR_UNAVAILABLE;
        if (env().owner_alive && !env().owner_alive(owner)) return KILN_ERR_REVOKED;
        if (!map_native_ensure()) return KILN_ERR_UNAVAILABLE;
        std::lock_guard lk(nmu());
        if (g_retired_owners.count(owner)) return KILN_ERR_REVOKED;
        if (!g_plan.zoom) return KILN_ERR_UNAVAILABLE;
        const bool was_newest = !g_zoom_owners.empty() && g_zoom_owners.back().owner == owner;
        g_zoom_owners.erase(std::remove_if(g_zoom_owners.begin(), g_zoom_owners.end(),
                                           [&](const ZoomOwner& z) { return z.owner == owner; }),
                            g_zoom_owners.end());
        if (count) g_zoom_owners.push_back(ZoomOwner{owner, std::vector<float>(scales, scales + count)});
        if (count || was_newest) ++g_zoom_gen;
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

}  // namespace kiln::uivalues
