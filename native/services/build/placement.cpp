// SPDX-License-Identifier: MIT
// gate: binder worldState (kiln.build's read-only placement-zone checks; no edit passes here)
// The game's own placement-zone checks for a box (zone_query, since 0.2.0-dev.32.17), called the way its build cursor
// calls them in server_cursor_no_prediction's placement checks (rules/AltarCursorMain): the no-build query over the
// BuildZoneSystem's dynamic and no-build zone lists with the cursor's zone kinds, and the playable-area test on both
// corners of the placement box. Functions, answer bits and kinds are the build's (sigdb feature build.placement), so
// nothing here knows the game's numbers. Evidence: docs/re/build.md section 7, "Placement checks".
#include "game_functions/build.g.h"
#include "internal.h"

namespace kb {
namespace {
bool finite3(KilnVec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool ordered(KilnVec3 lo, KilnVec3 hi) { return lo.x <= hi.x && lo.y <= hi.y && lo.z <= hi.z; }
}  // namespace

KilnResult zone_query(KilnBuildZoneQuery* q) {
    if (!tick_thread()) return KILN_ERR_WRONG_THREAD;
    if (!q || q->size < sizeof(KilnBuildZoneQuery)) return KILN_ERR_INVALID_ARGUMENT;
    q->result = 0;
    // correctness only: the game takes these as f32 and 32.32 fixed point; NaN/inf or an inverted box has no meaning
    if (!finite3(q->no_build_min) || !finite3(q->no_build_max) || !finite3(q->bounds_min) || !finite3(q->bounds_max) ||
        !ordered(q->no_build_min, q->no_build_max) || !ordered(q->bounds_min, q->bounds_max))
        return KILN_ERR_INVALID_ARGUMENT;
    if (!F.placement) return KILN_ERR_UNAVAILABLE;
    const uintptr_t w = server_world();
    if (!w) return KILN_ERR_UNAVAILABLE;
    const uintptr_t bzs = g_api->singleton(w, kstr("BuildZoneSystem"));
    if (!bzs) return KILN_ERR_UNAVAILABLE;
    // the cursor's box: {min xyz, pad, max xyz, pad}, f32 metres, read with aligned SSE loads
    alignas(16) const float box[8] = {
        static_cast<float>(q->no_build_min.x), static_cast<float>(q->no_build_min.y), static_cast<float>(q->no_build_min.z),
        0.0f,
        static_cast<float>(q->no_build_max.x), static_cast<float>(q->no_build_max.y), static_cast<float>(q->no_build_max.z),
        0.0f};
    namespace gf = kiln::gate::functions;
    uint8_t hit = 0;
    const auto nb_res = gf::build::noBuildZoneQuery::call(
        g_owner, &hit, reinterpret_cast<void*>(bzs), box, static_cast<uint8_t>(L.no_build_kinds), 0u);
    if (!nb_res.ok()) {
        set_detail("the game's no-build query faulted");
        return KILN_ERR_INTERNAL;
    }
    const int64_t lo[3] = {m_to_fixed(q->bounds_min.x), m_to_fixed(q->bounds_min.y), m_to_fixed(q->bounds_min.z)};
    const int64_t hi[3] = {m_to_fixed(q->bounds_max.x), m_to_fixed(q->bounds_max.y), m_to_fixed(q->bounds_max.z)};
    // like the cursor: the second corner is asked only when the first is inside
    const auto r_lo = gf::build::playableAreaContains::call(g_owner, reinterpret_cast<void*>(bzs), lo);
    if (!r_lo.ok()) {
        set_detail("the game's playable-area test faulted");
        return KILN_ERR_INTERNAL;
    }
    const bool in_lo = r_lo.value;
    bool in_hi = false;
    if (in_lo) {
        const auto r_hi = gf::build::playableAreaContains::call(g_owner, reinterpret_cast<void*>(bzs), hi);
        if (!r_hi.ok()) {
            set_detail("the game's playable-area test faulted");
            return KILN_ERR_INTERNAL;
        }
        in_hi = r_hi.value;
    }
    uint32_t r = 0;
    if (hit & static_cast<uint8_t>(L.nobuild_lenient)) r |= KILN_BUILD_ZONE_LENIENT;
    if (hit & static_cast<uint8_t>(L.nobuild_strict)) r |= KILN_BUILD_ZONE_STRICT;
    if (!in_lo || !in_hi) r |= KILN_BUILD_ZONE_OUTSIDE;
    q->result = r;
    return KILN_OK;
}

}  // namespace kb
