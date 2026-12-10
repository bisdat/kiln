// SPDX-License-Identifier: MIT
// gate: binder localRender (backpack_scroll.cpp's binder: the sigdb names its layouts resolve through the constant lookup
// backpack_scroll.cpp passes in; no game memory here)
// kiln.ui: native Backpack grid scrolling and >128 slot vector growth (kiln#206, contributed by sdfox945;
// docs/kiln/ui.md, docs/re/game-ui.md). Plain logic: no Windows, no game memory, so tests/backpack_scroll_test.cpp runs
// it under ASan/UBSan on Linux.
//
// Two separate limits stop an expanded backpack (>128 slots) in the Backpack tab and chest-style transfer windows:
//  1. Inline vectors of 128 items (the local inventory model's generic slot indices and item views, and the filtered
//     views vectors in BackpackTab, ChestBackpackPane, and EntityChestWindow) have no allocator. Supplying a bounded
//     tagged allocator through the game's allocator vtable lets the game's own resize and teardown paths grow and free
//     them; vanilla inventories (<=128) stay inline and never allocate.
//  2. Both BackpackTab and ChestBackpackPane draw their slot grid in one call before drawing action bars and hints.
//     Wrapping that call in the game's own scroll view bounds the grid height with BackpackNodeFixedHeight while
//     keeping action bars visible and isolating dual-pane wheel/Right-Stick targets per pane. Grids that fit stay unwrapped.
#pragma once

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string_view>
#include <type_traits>

#include "hud_screens.h"
#include "menu_scroll.h"

namespace kui::backpack_scroll {

// Kiln's own bounds: 512 covers any uint8-indexed generic inventory (<=256 slots) plus equipment/currency/virtual views
// across power-of-two doubling (128 -> 256 -> 512), while capping any single buffer well under 64 KiB.
inline constexpr size_t kMaxUiItems = 512;
inline constexpr size_t kMaxAllocAlign = 64;
inline constexpr size_t kAllocTableSlots = 32;

// Kiln's own layout margins (UI units / ratios): cap viewport height to leave room for header, both action bars and footer.
inline constexpr float kMaxViewportFraction = 0.8f;    // kiln-game-value: not a game value: Kiln's own viewport cap ratio
inline constexpr float kActionBarReserveRows = 2.5f;   // kiln-game-value: not a game value: Kiln's own action-bar reserve in rows
inline constexpr float kMinRowPitch = 12.0f;           // kiln-game-value: not a game value: Kiln's own minimum plausible row pitch
inline constexpr float kMaxCellPitch = 300.0f;         // kiln-game-value: not a game value: Kiln's own maximum plausible cell pitch
inline constexpr float kMinViewportRows = 2.0f;        // kiln-game-value: not a game value: Kiln's own minimum scrollable viewport height
inline constexpr float kChestOutsideRows = 2.0f;       // kiln-game-value: not a game value: DualInventory top/hint margin in rows
inline constexpr float kChestPlayerReserveRows = 4.75f;// kiln-game-value: not a game value: ChestBackpackPane title/actionbars/footer reserve
inline constexpr float kChestStorageReserveRows = 3.0f;// kiln-game-value: not a game value: ChestRightPane header/buttons/footer reserve
inline constexpr uint64_t kVanillaPlayerRows = 7;      // kiln-game-value: not a game value: 4 Large Backpack rows + 3 base rows (56 slots)
inline constexpr uint64_t kVanillaChestPlayerRows = kVanillaPlayerRows;  // kiln-game-value: not a game value: alias for chest player grid

// Kiln's own state-block key on the grid container's node: FNV-1a 64 of "kiln.ui.backpack_scroll".
inline constexpr uint64_t kStateHash = 0x30ca60efd8ea40d6ull;

// ---- per-build layout resolved from sigdb (sigdb/symbols/client.d/backpack-scroll.json) ----
struct Layout {
    // Local inventory model's two inline vectors (generic indices, item views)
    size_t model_indices = 0;
    size_t model_views = 0;
    // SmallDynamicArray / inline vector header fields (relative to vector base)
    size_t vec_count = 0;
    size_t vec_cap = 0;
    size_t vec_grow = 0;
    size_t vec_alloc = 0;
    size_t vec_inline = 0;
    size_t inline_cap = 0;
    size_t item_view_bytes = 0;
    size_t max_alloc_bytes = 0;
    // Game allocator interface (vtable slots, pointer tag bit, minimum alignment)
    size_t alloc_slot = 0;
    size_t free_slot = 0;
    uintptr_t alloc_tag = 0;
    size_t alloc_align = 0;
    // Backpack tab and ChestBackpackPane builder stack frame slots and group descriptor fields
    size_t root_node = 0;
    size_t grid_node = 0;
    size_t chest_root_node = 0;
    size_t chest_grid_frame = 0;
    size_t chest_grid_node = 0;
    size_t group_kind = 0;
    uint8_t actionbar_a = 0;
    uint8_t actionbar_b = 0;
    size_t group_slots = 0;
    size_t group_columns = 0;
    size_t group_cell_size = 0;
    uint8_t expected_columns = 0;
    // Storage pane scroll layout + group descriptor offsets (ChestRightPane)
    size_t storage_layout = 0;
    size_t storage_group = 0;
    // Scroll parameter flags derived from ScrollLayoutBegin + ScrollLayoutEnd, cross-checked against ParamsLayout
    size_t enable_content_drag = 0;
    size_t consume_input = 0;
};

// Resolves and cross-checks every backpack-scroll capture against the build's ParamsLayout.
// All or nothing: writes `*out` only when every capture resolves and every structural invariant holds.
template <class Constant>
bool resolve_layout(Constant constant, const menu_scroll::ParamsLayout& params_layout, size_t frame_node_off,
                    Layout* out) {
    if (!out || frame_node_off > 0x100) return false;
    const char* const names[] = {
        "ui/bp.model_indices", "ui/bp.model_indices_count", "ui/bp.model_indices_cap", "ui/bp.model_indices_grow",
        "ui/bp.model_indices_alloc", "ui/bp.model_indices_inline", "ui/bp.model_views", "ui/bp.model_views_count",
        "ui/bp.model_views_cap", "ui/bp.model_views_grow", "ui/bp.model_views_alloc", "ui/bp.model_views_inline",
        "ui/bp.vec_count", "ui/bp.vec_cap", "ui/bp.vec_alloc", "ui/bp.vec_inline", "ui/bp.inline_cap",
        "ui/bp.item_view_bytes", "ui/bp.alloc_slot", "ui/bp.free_slot", "ui/bp.alloc_tag", "ui/bp.alloc_align",
        "ui/bp.root_node", "ui/bp.grid_node", "ui/bp.chest_root_node", "ui/bp.chest_grid_frame", "ui/bp.group_kind",
        "ui/bp.actionbar_a", "ui/bp.actionbar_b", "ui/bp.group_slots", "ui/bp.group_columns", "ui/bp.group_cell_size",
        "ui/bp.expected_columns", "ui/bp.storage_layout", "ui/bp.storage_group",
        "ui/bp.layout_params", "ui/bp.layout_global_focus", "ui/bp.layout_consume_input", "ui/bp.layout_content_drag",
        "ui/bp.eval_global_focus", "ui/bp.eval_hot_key_mask"};
    enum {
        m_idx, m_idx_cnt, m_idx_cap, m_idx_grow, m_idx_alloc, m_idx_inl,
        m_vw, m_vw_cnt, m_vw_cap, m_vw_grow, m_vw_alloc, m_vw_inl,
        v_cnt, v_cap, v_alloc, v_inl, inl_cap, item_bytes,
        a_slot, f_slot, a_tag, a_align,
        root_nd, grid_nd, ch_root_nd, ch_grid_frm, grp_kind, ab_a, ab_b, grp_slots, grp_cols, grp_cell,
        exp_cols, st_layout, st_group,
        lay_params, lay_gf, lay_ci, lay_cd, eval_gf, eval_hk, kCount
    };
    static_assert(sizeof names / sizeof *names == kCount);

    int64_t v[kCount]{};
    for (int i = 0; i < kCount; ++i)
        if (!constant(names[i], &v[i])) return false;

    // Small-vector header layout: {data=0, count, cap, grow, alloc} followed by inline storage.
    const int64_t vec_grow = v[m_idx_grow] - v[m_idx];
    if (v[v_cnt] <= 0 || v[v_cap] <= 0 || vec_grow <= 0 || v[v_alloc] <= 0 || v[v_inl] <= 0) return false;
    if (v[v_cnt] % 8 || v[v_cap] % 8 || vec_grow % 8 || v[v_alloc] % 8 || v[v_inl] % 8) return false;
    if (v[v_cnt] >= v[v_cap] || v[v_cap] >= vec_grow || vec_grow >= v[v_alloc] || v[v_inl] < v[v_alloc] + 8) return false;
    if (v[v_inl] > 0x100) return false;

    // Both model vectors must share the exact same small-vector layout.
    if (v[m_idx] <= 0 || v[m_vw] <= 0 || v[m_idx] >= 0x10000 || v[m_vw] >= 0x10000 || v[m_idx] % 8 || v[m_vw] % 8)
        return false;
    if (v[m_idx_cnt] - v[m_idx] != v[v_cnt] || v[m_idx_cap] - v[m_idx] != v[v_cap] ||
        v[m_idx_alloc] - v[m_idx] != v[v_alloc] || v[m_idx_inl] - v[m_idx] != v[v_inl])
        return false;
    if (v[m_vw_cnt] - v[m_vw] != v[v_cnt] || v[m_vw_cap] - v[m_vw] != v[v_cap] ||
        v[m_vw_grow] - v[m_vw] != vec_grow || v[m_vw_alloc] - v[m_vw] != v[v_alloc] ||
        v[m_vw_inl] - v[m_vw] != v[v_inl])
        return false;
    if (v[m_idx] == v[m_vw]) return false;
    if (v[m_idx] < v[m_vw] ? v[m_idx] + v[v_inl] > v[m_vw] : v[m_vw] + v[v_inl] > v[m_idx]) return false;

    // Inline capacity and element stride.
    if (v[inl_cap] < 16 || v[inl_cap] >= static_cast<int64_t>(kMaxUiItems)) return false;
    if (v[item_bytes] < 8 || v[item_bytes] > 0x400 || (v[item_bytes] % 8) != 0) return false;

    // Allocator vtable interface and tag bit.
    if (v[a_slot] <= 0 || v[f_slot] <= 0 || v[a_slot] % 8 || v[f_slot] % 8 ||
        v[a_slot] >= static_cast<int64_t>(kAllocTableSlots * 8) ||
        v[f_slot] >= static_cast<int64_t>(kAllocTableSlots * 8) || v[a_slot] == v[f_slot])
        return false;
    if (v[a_tag] <= 0 || v[a_tag] >= 8 || (v[a_tag] & (v[a_tag] - 1)) != 0) return false;
    if (v[a_align] < 8 || v[a_align] > static_cast<int64_t>(kMaxAllocAlign) || (v[a_align] & (v[a_align] - 1)) != 0)
        return false;

    // Backpack builder and ChestBackpackPane frame slots and group struct fields.
    if (v[root_nd] <= 0 || v[root_nd] >= 0x10000 || v[root_nd] % 8) return false;
    if (v[grid_nd] <= 0 || v[grid_nd] >= 0x10000 || v[grid_nd] % 8 || v[root_nd] == v[grid_nd]) return false;
    if (v[ch_root_nd] <= 0 || v[ch_root_nd] >= 0x10000 || v[ch_root_nd] % 8) return false;
    if (v[ch_grid_frm] < 0 || v[ch_grid_frm] >= 0x10000 || v[ch_grid_frm] % 8) return false;
    const size_t chest_grid_nd = static_cast<size_t>(v[ch_grid_frm]) + frame_node_off;
    if (chest_grid_nd >= 0x10000) return false;
    if (v[grp_kind] < 0 || v[grp_kind] >= 0x1000 || v[grp_slots] < 0 || v[grp_slots] >= 0x1000 || v[grp_slots] % 8 ||
        v[grp_cols] < 0 || v[grp_cols] >= 0x1000 || v[grp_cell] <= 0 || v[grp_cell] >= 0x1000 || v[grp_cell] % 4)
        return false;
    if (v[ab_a] < 0 || v[ab_a] > 0xff || v[ab_b] < 0 || v[ab_b] > 0xff || v[ab_a] == v[ab_b]) return false;
    if (v[exp_cols] <= 0 || v[exp_cols] > 32) return false;
    if (v[st_layout] <= 0 || v[st_layout] >= 0x10000 || v[st_layout] % 8) return false;
    if (v[st_group] <= 0 || v[st_group] >= 0x10000 || v[st_group] % 8 || v[st_layout] == v[st_group]) return false;

    // ScrollLayoutBegin + ScrollLayoutEnd parameter offsets cross-checked against ParamsLayout.global_focus.
    if (v[lay_params] <= 0 || v[lay_params] >= 0x400) return false;
    const int64_t gf_off = v[lay_gf] - v[lay_params];
    const int64_t ci_off = v[lay_ci] - v[lay_params];
    const int64_t cd_off = v[lay_cd] - v[lay_params];
    if (gf_off < 0 || static_cast<size_t>(gf_off) != params_layout.global_focus) return false;
    if (ci_off < 0 || static_cast<size_t>(ci_off) >= params_layout.params_size) return false;
    if (cd_off < 0 || static_cast<size_t>(cd_off) >= params_layout.params_size) return false;
    if (ci_off == cd_off || ci_off == gf_off || cd_off == gf_off) return false;

    // ScrollInputEval parameter offsets must match ParamsLayout (same struct copied out by ScrollLayoutSpeed).
    if (v[eval_gf] < 0 || static_cast<size_t>(v[eval_gf]) != params_layout.global_focus) return false;
    if (v[eval_hk] < 0 || static_cast<size_t>(v[eval_hk]) != params_layout.hot_key_mask) return false;

    Layout L{};
    L.model_indices = static_cast<size_t>(v[m_idx]);
    L.model_views = static_cast<size_t>(v[m_vw]);
    L.vec_count = static_cast<size_t>(v[v_cnt]);
    L.vec_cap = static_cast<size_t>(v[v_cap]);
    L.vec_grow = static_cast<size_t>(vec_grow);
    L.vec_alloc = static_cast<size_t>(v[v_alloc]);
    L.vec_inline = static_cast<size_t>(v[v_inl]);
    L.inline_cap = static_cast<size_t>(v[inl_cap]);
    L.item_view_bytes = static_cast<size_t>(v[item_bytes]);
    L.max_alloc_bytes = kMaxUiItems * L.item_view_bytes;
    L.alloc_slot = static_cast<size_t>(v[a_slot]);
    L.free_slot = static_cast<size_t>(v[f_slot]);
    L.alloc_tag = static_cast<uintptr_t>(v[a_tag]);
    L.alloc_align = static_cast<size_t>(v[a_align]);
    L.root_node = static_cast<size_t>(v[root_nd]);
    L.grid_node = static_cast<size_t>(v[grid_nd]);
    L.chest_root_node = static_cast<size_t>(v[ch_root_nd]);
    L.chest_grid_frame = static_cast<size_t>(v[ch_grid_frm]);
    L.chest_grid_node = chest_grid_nd;
    L.group_kind = static_cast<size_t>(v[grp_kind]);
    L.actionbar_a = static_cast<uint8_t>(v[ab_a]);
    L.actionbar_b = static_cast<uint8_t>(v[ab_b]);
    L.group_slots = static_cast<size_t>(v[grp_slots]);
    L.group_columns = static_cast<size_t>(v[grp_cols]);
    L.group_cell_size = static_cast<size_t>(v[grp_cell]);
    L.expected_columns = static_cast<uint8_t>(v[exp_cols]);
    L.storage_layout = static_cast<size_t>(v[st_layout]);
    L.storage_group = static_cast<size_t>(v[st_group]);
    L.enable_content_drag = static_cast<size_t>(cd_off);
    L.consume_input = static_cast<size_t>(ci_off);
    *out = L;
    return true;
}

// ---- bounded allocator core (host-testable under ASan/UBSan) ----
inline constexpr size_t kMaxLiveBlocks = 512;
inline constexpr size_t kLiveTableSlots = 1024;  // power of 2, load factor <= 0.5

// Trivially-destructible, thread-safe live-allocation registry (protects free_fn against foreign pointers and
// double-frees even after mid-session turn-off or during process exit static teardown).
struct LiveBlocks {
    std::atomic_flag lock{};
    size_t count = 0;
    size_t reserved = 0;
    uintptr_t slots[kLiveTableSlots]{};

    static size_t hash_key(uintptr_t key) {
        // kiln-game-value: not a game value: 64-bit Fibonacci hashing multiplier
        return static_cast<size_t>((key * 0x9e3779b97f4a7c15ull) >> 54) & (kLiveTableSlots - 1);
    }

    void acquire() {
        while (lock.test_and_set(std::memory_order_acquire)) {
        }
    }
    void release() { lock.clear(std::memory_order_release); }

    bool try_reserve() {
        acquire();
        const bool ok = (count + reserved) < kMaxLiveBlocks;
        if (ok) ++reserved;
        release();
        return ok;
    }

    void cancel_reserve() {
        acquire();
        if (reserved > 0) --reserved;
        release();
    }

    bool commit_insert(void* p) {
        const uintptr_t key = reinterpret_cast<uintptr_t>(p);
        acquire();
        if (reserved > 0) --reserved;
        if (!key || count >= kMaxLiveBlocks) {
            release();
            return false;
        }
        size_t idx = hash_key(key);
        for (;;) {
            const uintptr_t cur = slots[idx];
            if (cur == key) {
                release();
                return false;
            }
            if (cur == 0) {
                slots[idx] = key;
                ++count;
                release();
                return true;
            }
            idx = (idx + 1) & (kLiveTableSlots - 1);
        }
    }

    bool erase(void* p) {
        const uintptr_t key = reinterpret_cast<uintptr_t>(p);
        if (!key) return false;
        acquire();
        if (count == 0) {
            release();
            return false;
        }
        size_t idx = hash_key(key);
        for (;;) {
            const uintptr_t cur = slots[idx];
            if (cur == 0) {
                release();
                return false;
            }
            if (cur == key) {
                // Backward-shift deletion preserves probe chains without tombstones.
                size_t hole = idx;
                size_t scan = hole;
                for (;;) {
                    scan = (scan + 1) & (kLiveTableSlots - 1);
                    const uintptr_t k = slots[scan];
                    if (k == 0) {
                        slots[hole] = 0;
                        break;
                    }
                    const size_t home = hash_key(k);
                    const size_t dist_hole = (hole - home) & (kLiveTableSlots - 1);
                    const size_t dist_scan = (scan - home) & (kLiveTableSlots - 1);
                    if (dist_hole < dist_scan) {
                        slots[hole] = k;
                        hole = scan;
                    }
                }
                --count;
                release();
                return true;
            }
            idx = (idx + 1) & (kLiveTableSlots - 1);
        }
    }

    void reset() {
        acquire();
        count = 0;
        reserved = 0;
        std::memset(slots, 0, sizeof slots);
        release();
    }
};
static_assert(std::is_trivially_destructible_v<LiveBlocks>);

struct AllocatorStats {
    std::atomic<uint64_t> live_blocks{0};
    std::atomic<uint64_t> total_allocs{0};
    std::atomic<uint64_t> total_frees{0};
    std::atomic<uint64_t> refused_allocs{0};
    std::atomic<uint64_t> refused_frees{0};
    LiveBlocks live{};

    void reset() {
        live.reset();
        live_blocks.store(0, std::memory_order_relaxed);
        total_allocs.store(0, std::memory_order_relaxed);
        total_frees.store(0, std::memory_order_relaxed);
        refused_allocs.store(0, std::memory_order_relaxed);
        refused_frees.store(0, std::memory_order_relaxed);
    }
};
static_assert(std::is_trivially_destructible_v<AllocatorStats>);

inline bool validate_alloc(size_t bytes, size_t alignment, size_t max_bytes, size_t min_align, size_t* out_align) {
    if (bytes == 0 || bytes > max_bytes) return false;
    if (min_align == 0 || (min_align & (min_align - 1)) != 0 || min_align > kMaxAllocAlign) return false;
    if (alignment > kMaxAllocAlign) return false;
    if (alignment != 0 && (alignment & (alignment - 1)) != 0) return false;
    const size_t eff = alignment > min_align ? alignment : min_align;
    if (eff == 0 || (eff & (eff - 1)) != 0 || eff > kMaxAllocAlign) return false;
    if (out_align) *out_align = eff;
    return true;
}

template <class RawAlloc>
void* bounded_alloc(size_t bytes, size_t alignment, size_t max_bytes, size_t min_align, AllocatorStats* stats,
                    RawAlloc raw_alloc) {
    size_t eff_align = 0;
    if (!validate_alloc(bytes, alignment, max_bytes, min_align, &eff_align)) {
        if (stats) stats->refused_allocs.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }
    if (stats && !stats->live.try_reserve()) {
        stats->refused_allocs.fetch_add(1, std::memory_order_relaxed);
        return nullptr;
    }
    void* p = raw_alloc(bytes, eff_align);
    if (!p) {
        if (stats) {
            stats->live.cancel_reserve();
            stats->refused_allocs.fetch_add(1, std::memory_order_relaxed);
        }
        return nullptr;
    }
    if (stats) {
        if (!stats->live.commit_insert(p)) {
            stats->refused_allocs.fetch_add(1, std::memory_order_relaxed);
            return nullptr;
        }
        stats->total_allocs.fetch_add(1, std::memory_order_relaxed);
        stats->live_blocks.fetch_add(1, std::memory_order_relaxed);
    }
    return p;
}

template <class RawFree>
void bounded_free(void* data, AllocatorStats* stats, RawFree raw_free) {
    if (!data) return;
    if (stats) {
        if (!stats->live.erase(data)) {
            stats->refused_frees.fetch_add(1, std::memory_order_relaxed);
            return;
        }
        stats->total_frees.fetch_add(1, std::memory_order_relaxed);
        stats->live_blocks.fetch_sub(1, std::memory_order_relaxed);
    }
    raw_free(data);
}

// ---- vector growth eligibility (plain byte reads/writes at resolved offsets) ----
inline uint64_t read_u64(const uint8_t* p) {
    uint64_t v = 0;
    std::memcpy(&v, p, sizeof v);
    return v;
}

inline void write_u64(uint8_t* p, uint64_t v) { std::memcpy(p, &v, sizeof v); }

// True when `vec` is an unmodified fresh inline vector at its build-captured inline capacity with no allocator yet;
// writes `tagged_allocator` into its allocator slot so the game's own resize and teardown paths can grow and free it.
inline bool arm_vector(uint8_t* vec, const Layout& l, uintptr_t tagged_allocator) {
    if (!vec || !tagged_allocator) return false;
    const uintptr_t expected_data = reinterpret_cast<uintptr_t>(vec) + l.vec_inline;
    const uintptr_t data = static_cast<uintptr_t>(read_u64(vec));
    const uint64_t count = read_u64(vec + l.vec_count);
    const uint64_t cap = read_u64(vec + l.vec_cap);
    const uintptr_t grow = static_cast<uintptr_t>(read_u64(vec + l.vec_grow));
    const uintptr_t alloc = static_cast<uintptr_t>(read_u64(vec + l.vec_alloc));
    if (data != expected_data || count != 0 || cap != l.inline_cap || grow == 0 || alloc != 0) return false;
    write_u64(vec + l.vec_alloc, static_cast<uint64_t>(tagged_allocator));
    return true;
}

// Only arm the Backpack tab's filtered-views vector when the model actually holds more generic indices than fit inline.
// Vanilla inventories (<=128) stay completely untouched.
constexpr bool wants_collection_growth(uint64_t indices_count, const Layout& l) {
    return indices_count > l.inline_cap && indices_count <= kMaxUiItems;
}

// ---- reflected HUD screen check (keen::HudScreenType via kiln.types, no hardcoded enum numbers) ----
inline constexpr std::string_view kTabScreenNames[] = {"Backpack", "InGameMenu", "NpcCrafting", "StationBasedCrafting"};
inline constexpr std::string_view kChestScreenNames[] = {"StorageChest", "CommerceProductChest", "FactoryCrafting"};
inline constexpr int kTabScreenCount = sizeof kTabScreenNames / sizeof *kTabScreenNames;
inline constexpr int kChestScreenCount = sizeof kChestScreenNames / sizeof *kChestScreenNames;

struct BackpackScreens {
    int64_t tab[kTabScreenCount] = {-1, -1, -1, -1};
    int64_t chest[kChestScreenCount] = {-1, -1, -1};
};

template <class Value>
BackpackScreens resolve_screens(Value value) {
    BackpackScreens s;
    for (int i = 0; i < kTabScreenCount; ++i) {
        const int64_t v = value(hud_screens::kType, kTabScreenNames[i]);
        s.tab[i] = v >= 0 && v <= 0xff ? v : -1;
    }
    for (int i = 0; i < kChestScreenCount; ++i) {
        const int64_t v = value(hud_screens::kType, kChestScreenNames[i]);
        s.chest[i] = v >= 0 && v <= 0xff ? v : -1;
    }
    return s;
}

inline bool screens_ready(const BackpackScreens& s) {
    for (int64_t v : s.tab)
        if (v >= 0) return true;
    for (int64_t v : s.chest)
        if (v >= 0) return true;
    return false;
}

inline bool is_tab_screen(const BackpackScreens& s, uint8_t hud) {
    for (int64_t v : s.tab)
        if (v >= 0 && v == hud) return true;
    return false;
}

inline bool is_chest_screen(const BackpackScreens& s, uint8_t hud) {
    for (int64_t v : s.chest)
        if (v >= 0 && v == hud) return true;
    return false;
}

inline bool is_backpack_screen(const BackpackScreens& s, uint8_t hud) {
    return is_tab_screen(s, hud) || is_chest_screen(s, hud);
}

// On dual-pane transfer screens with an active wrapped Backpack or capped Storage scroll view, mouse-wheel evaluation
// (both the primary ScrollLayoutSpeed -> ScrollInputEval path and the fallback ScrollLayoutEnd path) must target each
// pane's own outer ScrollLayout node instead of the full-window layer root so each pane scrolls independently under its
// hovered region.
inline bool should_isolate_wheel(const BackpackScreens& s, uint8_t hud, bool chest_wrapped) {
    return chest_wrapped && is_chest_screen(s, hud);
}

// ---- scroll viewport calculation & action-bar preservation ----
struct Viewport {
    bool wrap = false;
    float height = 0.0f;
    float row_pitch = 0.0f;
    float rows = 0.0f;
};

// Decides whether the Backpack slot grid needs a bounded scroll viewport and computes its fixed height.
// Uses the grid's laid-out width (not height) for row pitch, so frame 2 after wrapping produces the exact same height
// with no oscillation. Action-bar groups and grids that fit within the available height stay unwrapped.
inline Viewport compute_viewport(const Layout& l, uint8_t group_kind, uint64_t slots, uint8_t columns,
                                 const float root_rect[4], const float grid_rect[4]) {
    Viewport v{};
    if (group_kind == l.actionbar_a || group_kind == l.actionbar_b) return v;
    if (slots == 0 || slots > kMaxUiItems || columns == 0 || columns != l.expected_columns) return v;
    if (slots <= static_cast<uint64_t>(l.expected_columns) * kVanillaPlayerRows) return v;
    if (!menu_scroll::sane_rect(root_rect) || !menu_scroll::sane_rect(grid_rect)) return v;

    const float row = grid_rect[2] / static_cast<float>(columns);
    const float top = std::max(0.0f, grid_rect[1] - root_rect[1]);
    const float rows = static_cast<float>((slots + columns - 1) / columns);
    const float height = std::min(root_rect[3] * kMaxViewportFraction, root_rect[3] - top - row * kActionBarReserveRows);
    if (!std::isfinite(row) || !std::isfinite(height) || row < kMinRowPitch || height < row * kMinViewportRows ||
        rows * row <= height)
        return v;

    v.wrap = true;
    v.height = height;
    v.row_pitch = row;
    v.rows = rows;
    return v;
}

// Frame-1 whole-row viewport sizing for DualInventory (StorageChest / CommerceProductChest / FactoryCrafting) using the
// UI canvas height and the group's laid-out cell pitch. Prevents Frame-1 unwrapped bloat of the flex parent container
// and keeps normal vanilla storage chests and <=56-slot backpacks untouched.
inline Viewport compute_chest_viewport(const Layout& l, uint8_t group_kind, uint64_t slots, uint8_t columns,
                                       float cell_size, float canvas_height, bool player_pane) {
    Viewport v{};
    if (group_kind == l.actionbar_a || group_kind == l.actionbar_b) return v;
    if (slots == 0 || slots > kMaxUiItems || columns == 0 || columns != l.expected_columns) return v;
    if (player_pane && slots <= static_cast<uint64_t>(l.expected_columns) * kVanillaChestPlayerRows) return v;
    if (!std::isfinite(cell_size) || cell_size < kMinRowPitch || cell_size > kMaxCellPitch) return v;
    if (!std::isfinite(canvas_height) || canvas_height <= 0.0f) return v;

    const float rows = static_cast<float>((slots + columns - 1) / columns);
    const float reserved = kChestOutsideRows + (player_pane ? kChestPlayerReserveRows : kChestStorageReserveRows);
    const float visible_rows = std::max(1.0f, std::floor(canvas_height / cell_size - reserved));
    if (rows <= visible_rows) return v;

    v.wrap = true;
    v.height = cell_size * visible_rows;
    v.row_pitch = cell_size;
    v.rows = rows;
    return v;
}

// Styles the scroll view's parameter block from the UI config (native scrollbar, global focus, scroll hotkeys) and
// turns off content-drag and input-consumption so native item drag-and-drop stays with the game.
inline void configure_params(uint8_t* params, uint8_t* bar, const uint8_t* cfg,
                             const menu_scroll::ParamsLayout& params_layout, const Layout& l) {
    menu_scroll::style_params(params, bar, cfg, params_layout);
    params[l.enable_content_drag] = 0;
    params[l.consume_input] = 0;
}

// Prepares an isolated stack copy of ScrollInputEval's parameter block for dual-pane mouse-wheel routing without
// mutating the caller's params. Clearing useGlobalFocus switches ScrollInputEval from the shared fullscreen layer root
// (flags 0x10) to outer_node with native rect + clip + z-order occlusion hover hit-testing (flags 0x1c); clearing the
// gamepad/right-stick hotkey bits while !gamepad_active keeps distinct outer_node IDs out of the game's fixed 4-slot
// gamepad multi-scroller array while leaving mouse-wheel evaluation and gamepad/keyboard paths intact.
inline bool prepare_isolated_scroll_params(const uint8_t* in_params, uint8_t* out_params, size_t out_cap,
                                           const menu_scroll::ParamsLayout& pl, bool isolate, bool gamepad_active) {
    if (!isolate || gamepad_active || !in_params || !out_params) return false;
    if (pl.params_size == 0 || pl.params_size > out_cap) return false;
    if (pl.global_focus >= pl.params_size || pl.hot_key_mask >= pl.params_size) return false;
    if (in_params[pl.global_focus] == 0) return false;
    // Bit 0 gates ScrollInputEval's mouse-wheel block (verified by @ui/ScrollInputEval.params).
    if ((in_params[pl.hot_key_mask] & 1u) == 0) return false;
    std::memcpy(out_params, in_params, pl.params_size);
    out_params[pl.global_focus] = 0;
    out_params[pl.hot_key_mask] = static_cast<uint8_t>(in_params[pl.hot_key_mask] & ~pl.hot_keys);
    return true;
}

}  // namespace kui::backpack_scroll
