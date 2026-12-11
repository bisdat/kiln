// SPDX-License-Identifier: MIT
// Host test of backpack_scroll.h (kiln#206): sigdb layout validation, bounded vector allocator
// (normal <=128, expanded >128, doubling to 512, cap refusals, resize/teardown freeing with zero leaks),
// vector growth eligibility, HUD screen reflection, scroll viewport calculation, action-bar preservation,
// vanilla no-op behavior, and scroll parameter patching.
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <map>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

#include "../backpack_scroll.h"
#include "../chat_setting.h"

using namespace kui::backpack_scroll;
namespace ms = kui::menu_scroll;

namespace {
int checks = 0, failures = 0;
#define CHECK(cond)                                                              \
    do {                                                                         \
        ++checks;                                                                \
        if (!(cond)) {                                                           \
            ++failures;                                                          \
            std::printf("FAIL line %d: %s\n", __LINE__, #cond);                  \
        }                                                                        \
    } while (0)

struct Captures {
    std::map<std::string, int64_t> values;
    auto fn() const {
        return [this](const char* name, int64_t* out) {
            const auto it = values.find(name);
            if (it == values.end()) return false;
            *out = it->second;
            return true;
        };
    }
};

ms::ParamsLayout valid_params_layout() {
    ms::ParamsLayout p{};
    p.params_size = 0x104;
    p.global_focus = 0x32;
    p.hot_key_mask = 0x40;
    p.hot_keys = 0x18;
    p.scroll_bar = 0x44;
    p.bar_size = 0xc0;
    p.bar_cfg_a = 0x44;
    p.bar_cfg_b = 0x24;
    p.bar_cfg_c = 0x4;
    p.bar_flag_a = 0x7c;
    p.bar_flag_b = 0x90;
    p.bar_size24[0] = 0x88;
    p.bar_size24[1] = 0x80;
    p.bar_size24[2] = 0x84;
    p.bar_size20 = 0x8c;
    p.cfg_a = 0;
    p.cfg_b = 0x20;
    p.cfg_c = 0x40;
    return p;
}

constexpr size_t kFrameNodeOff = 8;

Captures valid_captures() {
    return Captures{{
        {"ui/bp.model_indices", 0x08},
        {"ui/bp.model_indices_count", 0x10},
        {"ui/bp.model_indices_cap", 0x18},
        {"ui/bp.model_indices_grow", 0x20},
        {"ui/bp.model_indices_alloc", 0x28},
        {"ui/bp.model_indices_inline", 0x30},
        {"ui/bp.model_views", 0x2d8},
        {"ui/bp.model_views_count", 0x2e0},
        {"ui/bp.model_views_cap", 0x2e8},
        {"ui/bp.model_views_grow", 0x2f0},
        {"ui/bp.model_views_alloc", 0x2f8},
        {"ui/bp.model_views_inline", 0x300},
        {"ui/bp.vec_count", 0x08},
        {"ui/bp.vec_cap", 0x10},
        {"ui/bp.vec_alloc", 0x20},
        {"ui/bp.vec_inline", 0x28},
        {"ui/bp.inline_cap", 0x80},
        {"ui/bp.item_view_bytes", 0x48},
        {"ui/bp.alloc_slot", 0x08},
        {"ui/bp.free_slot", 0x10},
        {"ui/bp.alloc_tag", 0x01},
        {"ui/bp.alloc_align", 0x10},
        {"ui/bp.root_node", 0x48},
        {"ui/bp.grid_node", 0x238},
        {"ui/bp.chest_root_node", 0x08},
        {"ui/bp.chest_grid_frame", 0x68},
        {"ui/bp.group_kind", 0x08},
        {"ui/bp.actionbar_a", 0x05},
        {"ui/bp.actionbar_b", 0x06},
        {"ui/bp.group_slots", 0x18},
        {"ui/bp.group_columns", 0x42},
        {"ui/bp.group_cell_size", 0x4c},
        {"ui/bp.expected_columns", 0x08},
        {"ui/bp.storage_layout", 0x820},
        {"ui/bp.storage_group", 0x1d0},
        {"ui/bp.layout_params", 0x58},
        {"ui/bp.layout_global_focus", 0x8a},
        {"ui/bp.layout_consume_input", 0x8c},
        {"ui/bp.layout_content_drag", 0x88},
        {"ui/bp.eval_global_focus", 0x32},
        {"ui/bp.eval_hot_key_mask", 0x40},
    }};
}

// Simulated game small-vector mirroring 0x1402b5ff0 / 0x1402b6910 / 0x140b58787 teardown.
struct FakeAllocatorVtable {
    void* slots[32]{};
};
struct FakeAllocatorObj {
    void** vtable;
    AllocatorStats* stats;
    size_t max_bytes;
    size_t min_align;
};

void* fake_raw_alloc(size_t bytes, size_t align) {
    // aligned_alloc requires size to be a multiple of alignment on POSIX.
    const size_t rounded = ((bytes + align - 1) / align) * align;
    return std::aligned_alloc(align, rounded);
}
void fake_raw_free(void* p) { std::free(p); }

void* fake_alloc_fn(void* self, size_t bytes, size_t alignment, uintptr_t, uint8_t) {
    auto* a = static_cast<FakeAllocatorObj*>(self);
    return bounded_alloc(bytes, alignment, a->max_bytes, a->min_align, a->stats, &fake_raw_alloc);
}
void fake_free_fn(void* self, void* data, uintptr_t) {
    auto* a = static_cast<FakeAllocatorObj*>(self);
    bounded_free(data, a->stats, &fake_raw_free);
}

struct FakeVector {
    // Header at offset 0..0x28 + inline storage at +0x28 for up to 128 elements of elem_bytes.
    std::vector<uint8_t> buf;
    size_t elem_bytes = 0;
    Layout layout{};

    FakeVector(const Layout& l, size_t eb) : buf(l.vec_inline + l.inline_cap * eb, 0), elem_bytes(eb), layout(l) {
        init_fresh();
    }

    uint8_t* base() { return buf.data(); }

    void write_u64(size_t off, uint64_t v) { std::memcpy(buf.data() + off, &v, sizeof v); }
    uint64_t read_u64(size_t off) const {
        uint64_t v = 0;
        std::memcpy(&v, buf.data() + off, sizeof v);
        return v;
    }

    void init_fresh() {
        write_u64(0, reinterpret_cast<uintptr_t>(buf.data() + layout.vec_inline));
        write_u64(layout.vec_count, 0);
        write_u64(layout.vec_cap, layout.inline_cap);
        write_u64(layout.vec_grow, 0x1402b1b50ull);  // non-null grow fn stand-in
        write_u64(layout.vec_alloc, 0);
    }

    // Mirrors 0x1402b5ff0: doubles capacity when needed, calls tagged allocator vtable, frees old heap buffer.
    bool resize(uint64_t new_cap) {
        const uint64_t old_cap = read_u64(layout.vec_cap);
        if (new_cap == old_cap) return true;
        const uint64_t count = read_u64(layout.vec_count);
        const uint64_t keep = count < new_cap ? count : new_cap;
        void* old_data = reinterpret_cast<void*>(read_u64(0));
        const uintptr_t raw_alloc = static_cast<uintptr_t>(read_u64(layout.vec_alloc));
        const uint64_t inline_limit = (old_cap == 0 || (raw_alloc & layout.alloc_tag)) ? layout.inline_cap : old_cap;

        if (old_cap <= layout.inline_cap && new_cap <= inline_limit) {
            void* next_data = new_cap ? static_cast<void*>(buf.data() + layout.vec_inline) : nullptr;
            write_u64(0, reinterpret_cast<uintptr_t>(next_data));
            write_u64(layout.vec_count, keep);
            write_u64(layout.vec_cap, new_cap);
            return true;
        }

        void* next_data = nullptr;
        if (new_cap == 0) {
            next_data = nullptr;
        } else if (new_cap <= inline_limit) {
            next_data = buf.data() + layout.vec_inline;
        } else {
            const uintptr_t alloc_ptr = raw_alloc & ~static_cast<uintptr_t>(layout.alloc_tag);
            if (!alloc_ptr || !(raw_alloc & layout.alloc_tag)) return false;
            auto* obj = reinterpret_cast<FakeAllocatorObj*>(alloc_ptr);
            auto alloc_call = reinterpret_cast<void* (*)(void*, size_t, size_t, uintptr_t, uint8_t)>(
                obj->vtable[layout.alloc_slot / sizeof(void*)]);
            next_data = alloc_call(obj, static_cast<size_t>(new_cap) * elem_bytes, layout.alloc_align, 0, 0);
            if (!next_data) return false;
        }

        if (keep > 0 && old_data && next_data && old_data != next_data)
            std::memcpy(next_data, old_data, static_cast<size_t>(keep) * elem_bytes);

        if (old_data && old_cap > layout.inline_cap) {
            const uintptr_t alloc_ptr = raw_alloc & ~static_cast<uintptr_t>(layout.alloc_tag);
            auto* obj = reinterpret_cast<FakeAllocatorObj*>(alloc_ptr);
            auto free_call =
                reinterpret_cast<void (*)(void*, void*, uintptr_t)>(obj->vtable[layout.free_slot / sizeof(void*)]);
            free_call(obj, old_data, 0);
        }

        write_u64(0, reinterpret_cast<uintptr_t>(next_data));
        write_u64(layout.vec_count, keep);
        write_u64(layout.vec_cap, new_cap);
        return true;
    }

    bool push_byte(uint8_t marker) {
        const uint64_t count = read_u64(layout.vec_count);
        const uint64_t cap = read_u64(layout.vec_cap);
        if (count + 1 > cap) {
            uint64_t next = cap ? cap : 1;
            while (next < count + 1) next *= 2;
            if (!resize(next)) return false;
        }
        auto* p = reinterpret_cast<uint8_t*>(read_u64(0)) + count * elem_bytes;
        std::memset(p, marker, elem_bytes);
        write_u64(layout.vec_count, count + 1);
        return true;
    }
};

void test_layout_resolution() {
    const ms::ParamsLayout pl = valid_params_layout();
    const Captures base = valid_captures();
    Layout l{};
    CHECK(resolve_layout(base.fn(), pl, kFrameNodeOff, &l));
    CHECK(l.model_indices == 0x08);
    CHECK(l.model_views == 0x2d8);
    CHECK(l.vec_count == 0x08 && l.vec_cap == 0x10 && l.vec_grow == 0x18 && l.vec_alloc == 0x20 && l.vec_inline == 0x28);
    CHECK(l.inline_cap == 128);
    CHECK(l.item_view_bytes == 0x48);
    CHECK(l.alloc_slot == 0x08 && l.free_slot == 0x10 && l.alloc_tag == 1 && l.alloc_align == 16);
    CHECK(l.root_node == 0x48 && l.grid_node == 0x238);
    CHECK(l.chest_root_node == 0x08 && l.chest_grid_frame == 0x68 && l.chest_grid_node == 0x70);
    CHECK(l.group_kind == 0x08 && l.actionbar_a == 5 && l.actionbar_b == 6);
    CHECK(l.group_slots == 0x18 && l.group_columns == 0x42 && l.group_cell_size == 0x4c && l.expected_columns == 8);
    CHECK(l.storage_layout == 0x820 && l.storage_group == 0x1d0);
    CHECK(l.enable_content_drag == 0x30 && l.consume_input == 0x34);
    CHECK(l.max_alloc_bytes == kMaxUiItems * 0x48);

    // Every single capture missing must refuse resolution.
    for (const auto& [name, _] : base.values) {
        Captures c = base;
        c.values.erase(name);
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }

    // Mismatched model vector stride (e.g. model_views_alloc shifted).
    {
        Captures c = base;
        c.values["ui/bp.model_views_alloc"] += 8;
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    // Mismatched layout_global_focus vs InfoScroller global_focus.
    {
        Captures c = base;
        c.values["ui/bp.layout_global_focus"] += 1;
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    // Mismatched ScrollInputEval offsets vs ParamsLayout.
    {
        Captures c = base;
        c.values["ui/bp.eval_global_focus"] += 1;
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    {
        Captures c = base;
        c.values["ui/bp.eval_hot_key_mask"] += 1;
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    // enable_content_drag out of params_size bounds.
    {
        Captures c = base;
        c.values["ui/bp.layout_content_drag"] = c.values["ui/bp.layout_params"] + static_cast<int64_t>(pl.params_size);
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    // Invalid allocator slots (equal, unaligned, out of table).
    {
        Captures c = base;
        c.values["ui/bp.free_slot"] = c.values["ui/bp.alloc_slot"];
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    {
        Captures c = base;
        c.values["ui/bp.alloc_tag"] = 3;  // not power of 2
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    {
        Captures c = base;
        c.values["ui/bp.inline_cap"] = static_cast<int64_t>(kMaxUiItems);  // already >= max
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    {
        Captures c = base;
        c.values["ui/bp.expected_columns"] = 0;
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    // Invalid chest_root_node / chest_grid_frame / frame_node_off.
    for (int64_t bad_root : {int64_t{0}, int64_t{4}, int64_t{0x10000}}) {
        Captures c = base;
        c.values["ui/bp.chest_root_node"] = bad_root;
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    for (int64_t bad_frame : {int64_t{-8}, int64_t{4}, int64_t{0x10000}}) {
        Captures c = base;
        c.values["ui/bp.chest_grid_frame"] = bad_frame;
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    {
        Layout bad{};
        CHECK(!resolve_layout(base.fn(), pl, 0x108, &bad));
    }
    for (int64_t bad_cell : {int64_t{0}, int64_t{2}, int64_t{0x1000}}) {
        Captures c = base;
        c.values["ui/bp.group_cell_size"] = bad_cell;
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    for (int64_t bad_sl : {int64_t{0}, int64_t{4}, int64_t{0x10000}}) {
        Captures c = base;
        c.values["ui/bp.storage_layout"] = bad_sl;
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    {
        Captures c = base;
        c.values["ui/bp.storage_group"] = c.values["ui/bp.storage_layout"];
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    CHECK(!resolve_layout(base.fn(), pl, kFrameNodeOff, nullptr));
    for (int64_t bad_tag : {int64_t{0}, int64_t{8}}) {
        Captures c = base;
        c.values["ui/bp.alloc_tag"] = bad_tag;
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    for (int64_t bad_align : {int64_t{4}, int64_t{24}, int64_t{128}}) {
        Captures c = base;
        c.values["ui/bp.alloc_align"] = bad_align;
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    {
        Captures c = base;
        c.values["ui/bp.alloc_slot"] = static_cast<int64_t>(kAllocTableSlots * 8);
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    {
        Captures c = base;
        c.values["ui/bp.actionbar_b"] = c.values["ui/bp.actionbar_a"];
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    {
        Captures c = base;
        c.values["ui/bp.layout_consume_input"] = c.values["ui/bp.layout_content_drag"];
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
    {
        // Overlapping model vector headers must be rejected.
        Captures c = base;
        const int64_t shift = 0x10;
        for (const char* k : {"ui/bp.model_views", "ui/bp.model_views_count", "ui/bp.model_views_cap",
                              "ui/bp.model_views_grow", "ui/bp.model_views_alloc", "ui/bp.model_views_inline"})
            c.values[k] = base.values.at(k) - (base.values.at("ui/bp.model_views") - base.values.at("ui/bp.model_indices") - shift);
        Layout bad{};
        CHECK(!resolve_layout(c.fn(), pl, kFrameNodeOff, &bad));
    }
}

void test_bounded_allocator_and_vectors() {
    Layout l{};
    CHECK(resolve_layout(valid_captures().fn(), valid_params_layout(), kFrameNodeOff, &l));

    AllocatorStats stats{};
    FakeAllocatorVtable vt{};
    vt.slots[l.alloc_slot / sizeof(void*)] = reinterpret_cast<void*>(&fake_alloc_fn);
    vt.slots[l.free_slot / sizeof(void*)] = reinterpret_cast<void*>(&fake_free_fn);
    FakeAllocatorObj alloc{vt.slots, &stats, l.max_alloc_bytes, l.alloc_align};
    const uintptr_t tagged = reinterpret_cast<uintptr_t>(&alloc) | l.alloc_tag;

    // 1. Refusal edge cases on bounded_alloc.
    CHECK(bounded_alloc(0, 16, l.max_alloc_bytes, l.alloc_align, &stats, &fake_raw_alloc) == nullptr);
    CHECK(bounded_alloc(l.max_alloc_bytes + 1, 16, l.max_alloc_bytes, l.alloc_align, &stats, &fake_raw_alloc) == nullptr);
    CHECK(bounded_alloc(64, 128, l.max_alloc_bytes, l.alloc_align, &stats, &fake_raw_alloc) == nullptr);
    CHECK(bounded_alloc(64, 24, l.max_alloc_bytes, l.alloc_align, &stats, &fake_raw_alloc) == nullptr);
    CHECK(bounded_alloc(64, size_t{1} << 63, l.max_alloc_bytes, l.alloc_align, &stats, &fake_raw_alloc) == nullptr);
    CHECK(bounded_alloc(std::numeric_limits<size_t>::max(), 16, l.max_alloc_bytes, l.alloc_align, &stats, &fake_raw_alloc) ==
          nullptr);
    CHECK(bounded_alloc(64, std::numeric_limits<size_t>::max(), l.max_alloc_bytes, l.alloc_align, &stats, &fake_raw_alloc) ==
          nullptr);
    // Invalid min_align must still fail even if alignment > min_align.
    CHECK(bounded_alloc(64, 32, l.max_alloc_bytes, 24, &stats, &fake_raw_alloc) == nullptr);
    CHECK(bounded_alloc(64, 32, l.max_alloc_bytes, 0, &stats, &fake_raw_alloc) == nullptr);
    CHECK(stats.refused_allocs.load() == 9);
    CHECK(stats.live_blocks.load() == 0);
    // Free of nullptr is a safe no-op.
    bounded_free(nullptr, &stats, &fake_raw_free);
    CHECK(stats.total_frees.load() == 0 && stats.live_blocks.load() == 0);

    // 1b. Foreign-pointer free and double-free protection (must never invoke raw_free or underflow live_blocks).
    {
        int raw_free_calls = 0;
        auto counted_free = [&](void* p) {
            ++raw_free_calls;
            fake_raw_free(p);
        };
        alignas(16) uint8_t foreign_buf[64]{};
        bounded_free(foreign_buf, &stats, counted_free);
        CHECK(raw_free_calls == 0);
        CHECK(stats.live_blocks.load() == 0);
        CHECK(stats.total_frees.load() == 0);
        CHECK(stats.refused_frees.load() == 1);

        void* p = bounded_alloc(128, 32, l.max_alloc_bytes, l.alloc_align, &stats, &fake_raw_alloc);
        CHECK(p != nullptr && (reinterpret_cast<uintptr_t>(p) % 32) == 0);
        CHECK(stats.live_blocks.load() == 1);
        bounded_free(p, &stats, counted_free);
        CHECK(raw_free_calls == 1 && stats.live_blocks.load() == 0 && stats.total_frees.load() == 1);
        // Second free of the same pointer must be refused safely.
        bounded_free(p, &stats, counted_free);
        CHECK(raw_free_calls == 1 && stats.live_blocks.load() == 0 && stats.total_frees.load() == 1);
        CHECK(stats.refused_frees.load() == 2);

        // Live-block table cap (kMaxLiveBlocks) refuses excess allocs without calling or leaking raw_alloc.
        std::vector<void*> held;
        for (size_t i = 0; i < kMaxLiveBlocks; ++i) {
            void* blk = bounded_alloc(64, 16, l.max_alloc_bytes, l.alloc_align, &stats, &fake_raw_alloc);
            CHECK(blk != nullptr);
            held.push_back(blk);
        }
        int excess_raw_calls = 0;
        CHECK(bounded_alloc(64, 16, l.max_alloc_bytes, l.alloc_align, &stats,
                            [&](size_t n, size_t a) {
                                ++excess_raw_calls;
                                return fake_raw_alloc(n, a);
                            }) == nullptr);
        CHECK(excess_raw_calls == 0);
        CHECK(stats.live_blocks.load() == kMaxLiveBlocks);
        for (void* blk : held) bounded_free(blk, &stats, counted_free);
        CHECK(stats.live_blocks.load() == 0);

        // Multithreaded concurrent alloc/free stress test.
        std::vector<std::thread> workers;
        for (int t = 0; t < 4; ++t) {
            workers.emplace_back([&] {
                for (int i = 0; i < 64; ++i) {
                    void* blk = bounded_alloc(128, 16, l.max_alloc_bytes, l.alloc_align, &stats, &fake_raw_alloc);
                    if (blk) {
                        std::memset(blk, 0xaa, 128);
                        bounded_free(blk, &stats, &fake_raw_free);
                    }
                }
            });
        }
        for (auto& w : workers) w.join();
        CHECK(stats.live_blocks.load() == 0);

        // Reset alloc/free counters for downstream checks.
        stats.reset();
    }

    // 2. Normal vanilla inventory (<= 128 items: 72 generic indices, 96 views): ZERO heap allocations!
    {
        FakeVector indices(l, 4);
        FakeVector views(l, l.item_view_bytes);
        FakeVector filtered(l, l.item_view_bytes);
        CHECK(arm_vector(indices.base(), l, tagged));
        CHECK(arm_vector(views.base(), l, tagged));
        for (int i = 0; i < 72; ++i) CHECK(indices.push_byte(0x11));
        for (int i = 0; i < 96; ++i) CHECK(views.push_byte(0x22));
        CHECK(!wants_collection_growth(indices.read_u64(l.vec_count), l));
        for (int i = 0; i < 56; ++i) CHECK(filtered.push_byte(0x33));
        CHECK(stats.total_allocs.load() == 0);
        CHECK(stats.live_blocks.load() == 0);
        CHECK(filtered.resize(0));
        CHECK(views.resize(0));
        CHECK(indices.resize(0));
        CHECK(stats.total_frees.load() == 0 && stats.live_blocks.load() == 0);
    }

    // 3. Expanded +128 backpack (168 generic indices, 192 views, 152 filtered grid slots): grows 128 -> 256, frees cleanly.
    {
        FakeVector indices(l, 4);
        FakeVector views(l, l.item_view_bytes);
        FakeVector filtered(l, l.item_view_bytes);
        CHECK(arm_vector(indices.base(), l, tagged));
        CHECK(arm_vector(views.base(), l, tagged));
        for (int i = 0; i < 168; ++i) CHECK(indices.push_byte(static_cast<uint8_t>(i & 0xff)));
        for (int i = 0; i < 192; ++i) CHECK(views.push_byte(static_cast<uint8_t>((i + 1) & 0xff)));
        CHECK(indices.read_u64(l.vec_cap) == 256);
        CHECK(views.read_u64(l.vec_cap) == 256);
        CHECK(wants_collection_growth(indices.read_u64(l.vec_count), l));
        CHECK(arm_vector(filtered.base(), l, tagged));
        for (int i = 0; i < 152; ++i) CHECK(filtered.push_byte(static_cast<uint8_t>((i + 3) & 0xff)));
        CHECK(filtered.read_u64(l.vec_cap) == 256);
        CHECK(stats.live_blocks.load() == 3);
        // Verify data integrity after growth (first and last element intact).
        const auto* vdata = reinterpret_cast<const uint8_t*>(views.read_u64(0));
        CHECK(vdata[0] == 1 && vdata[191 * l.item_view_bytes] == 192);
        // Teardown mirrors 0x140b59086 and 0x1402bd7d0.
        CHECK(filtered.resize(0));
        CHECK(views.resize(0));
        CHECK(indices.resize(0));
        CHECK(stats.live_blocks.load() == 0);
        CHECK(stats.total_allocs.load() == 3 && stats.total_frees.load() == 3);
    }

    // 4. Very large expansion (>256 views, e.g. 300 views -> doubles 128 -> 256 -> 512, freeing 256 mid-growth).
    {
        FakeVector views(l, l.item_view_bytes);
        CHECK(arm_vector(views.base(), l, tagged));
        for (int i = 0; i < 300; ++i) CHECK(views.push_byte(0x5a));
        CHECK(views.read_u64(l.vec_cap) == 512);
        CHECK(stats.live_blocks.load() == 1);
        // Pushing up to 512 succeeds; 513th fails gracefully without crashing or leaking!
        for (int i = 300; i < 512; ++i) CHECK(views.push_byte(0x5a));
        CHECK(!views.push_byte(0x5a));  // 512 -> 1024 refused (> kMaxUiItems)
        CHECK(views.read_u64(l.vec_count) == 512);
        CHECK(views.resize(0));
        CHECK(stats.live_blocks.load() == 0);
    }

    // 5. arm_vector refuses non-fresh vectors.
    {
        FakeVector v(l, l.item_view_bytes);
        v.write_u64(l.vec_count, 1);
        CHECK(!arm_vector(v.base(), l, tagged));
        v.init_fresh();
        v.write_u64(l.vec_cap, 64);
        CHECK(!arm_vector(v.base(), l, tagged));
        v.init_fresh();
        v.write_u64(l.vec_grow, 0);
        CHECK(!arm_vector(v.base(), l, tagged));
        v.init_fresh();
        v.write_u64(l.vec_alloc, tagged);
        CHECK(!arm_vector(v.base(), l, tagged));
        v.init_fresh();
        v.write_u64(0, 0xdeadbeefull);
        CHECK(!arm_vector(v.base(), l, tagged));
        CHECK(!arm_vector(nullptr, l, tagged));
    }

    // 6. wants_collection_growth bounds.
    CHECK(!wants_collection_growth(0, l));
    CHECK(!wants_collection_growth(128, l));
    CHECK(wants_collection_growth(129, l));
    CHECK(wants_collection_growth(kMaxUiItems, l));
    CHECK(!wants_collection_growth(kMaxUiItems + 1, l));
}

void test_screens_viewport_and_params() {
    // 1. HUD screen reflection lookup (no hardcoded enum numbers).
    const BackpackScreens screens = resolve_screens([](std::string_view type, std::string_view name) -> int64_t {
        if (type != "keen::HudScreenType") return -1;
        if (name == "Backpack") return 9;
        if (name == "InGameMenu") return 4;
        if (name == "NpcCrafting") return 27;
        if (name == "StationBasedCrafting") return 25;
        if (name == "StorageChest") return 22;
        if (name == "CommerceProductChest") return 41;
        if (name == "FactoryCrafting") return 28;
        return -1;
    });
    CHECK(screens_ready(screens));
    for (uint8_t s : {uint8_t{9}, uint8_t{4}, uint8_t{27}, uint8_t{25}}) {
        CHECK(is_tab_screen(screens, s));
        CHECK(!is_chest_screen(screens, s));
        CHECK(is_backpack_screen(screens, s));
    }
    for (uint8_t s : {uint8_t{22}, uint8_t{41}, uint8_t{28}}) {
        CHECK(is_chest_screen(screens, s));
        CHECK(!is_tab_screen(screens, s));
        CHECK(is_backpack_screen(screens, s));
        CHECK(should_isolate_wheel(screens, s, true));
        CHECK(!should_isolate_wheel(screens, s, false));
    }
    CHECK(!should_isolate_wheel(screens, 9, true));
    CHECK(!should_isolate_wheel(screens, 1, true));
    for (uint8_t s : {uint8_t{1}, uint8_t{21}, uint8_t{23}, uint8_t{24}, uint8_t{0}}) {
        CHECK(!is_tab_screen(screens, s));
        CHECK(!is_chest_screen(screens, s));
        CHECK(!is_backpack_screen(screens, s));
    }

    // Missing / out-of-byte-range enum fails closed.
    const BackpackScreens missing = resolve_screens([](std::string_view, std::string_view) -> int64_t { return -1; });
    CHECK(!screens_ready(missing));
    CHECK(!is_backpack_screen(missing, 9));
    CHECK(!is_backpack_screen(missing, 22));
    const BackpackScreens out_of_byte = resolve_screens([](std::string_view, std::string_view) -> int64_t { return 256; });
    CHECK(!screens_ready(out_of_byte));

    Layout l{};
    CHECK(resolve_layout(valid_captures().fn(), valid_params_layout(), kFrameNodeOff, &l));

    // 2. Vanilla backpacks (24 base, 56 Large) fit cleanly -> NO wrapping!
    const float root_1440[4] = {100.0f, 50.0f, 1200.0f, 1936.0f};
    const float grid_vanilla[4] = {120.0f, 220.0f, 770.0f, 630.0f};
    {
        const Viewport v24 = compute_viewport(l, 0, 24, 8, root_1440, grid_vanilla);
        CHECK(!v24.wrap);
        const Viewport v56 = compute_viewport(l, 0, 56, 8, root_1440, grid_vanilla);
        CHECK(!v56.wrap);
        // Live 16:9 / 1080p UI-unit regression (HTR Large Backpack: 7 rows x 8 cols = 56 slots, ~885-unit root body,
        // 731-unit grid width): NEVER clips row 7 or spawns a scrollbar, whereas modded 64+ slots wrap above action bars.
        const float root_tab_1080[4] = {185.0f, 85.0f, 1550.0f, 885.0f};
        const float grid_tab_1080_56[4] = {185.0f, 85.0f, 731.0f, 640.0f};
        CHECK(!compute_viewport(l, 0, 48, 8, root_tab_1080, grid_tab_1080_56).wrap);
        CHECK(!compute_viewport(l, 0, 56, 8, root_tab_1080, grid_tab_1080_56).wrap);
        // Even with split-tab top offset or higher UI scale (slightly taller row pitch), vanilla <=56 stays unwrapped.
        const float grid_tab_scaled[4] = {185.0f, 125.0f, 760.0f, 665.0f};
        CHECK(!compute_viewport(l, 0, 56, 8, root_tab_1080, grid_tab_scaled).wrap);
        // Modded 64+ and 152-slot backpacks exceed available action-bar headroom on 1080p tab and wrap cleanly.
        const Viewport v64 = compute_viewport(l, 0, 64, 8, root_tab_1080, grid_tab_1080_56);
        CHECK(v64.wrap && v64.rows == 8.0f && v64.height >= 7.0f * v64.row_pitch);
        const Viewport v152_tab = compute_viewport(l, 0, 152, 8, root_tab_1080, grid_tab_1080_56);
        CHECK(v152_tab.wrap && v152_tab.rows == 19.0f &&
              v152_tab.height <= root_tab_1080[3] - v152_tab.row_pitch * kActionBarReserveRows + 0.01f);
    }
    // 128 slots overflowing a shorter viewport still wraps (no vector growth needed, scroll still applies),
    // and max bound 512 slots wraps cleanly.
    {
        const float root_720[4] = {0.0f, 0.0f, 1280.0f, 1000.0f};
        const float grid_128[4] = {50.0f, 100.0f, 640.0f, 1280.0f};
        const Viewport v128 = compute_viewport(l, 0, 128, 8, root_720, grid_128);
        CHECK(v128.wrap && v128.rows == 16.0f);
        const Viewport v512 = compute_viewport(l, 0, kMaxUiItems, 8, root_1440, grid_vanilla);
        CHECK(v512.wrap && v512.rows == 64.0f);
    }
    // Negative top offset (grid above root_rect) clamps cleanly; insufficient remaining height fails closed.
    {
        const float grid_above[4] = {120.0f, 10.0f, 770.0f, 1710.0f};
        const Viewport v_above = compute_viewport(l, 0, 152, 8, root_1440, grid_above);
        CHECK(v_above.wrap && std::fabs(v_above.height - root_1440[3] * kMaxViewportFraction) < 0.01f);
        const float grid_low[4] = {120.0f, 1800.0f, 770.0f, 1710.0f};  // leaves < 2 rows above action bars
        CHECK(!compute_viewport(l, 0, 152, 8, root_1440, grid_low).wrap);
    }

    // 3. Expanded +128 backpack (152 slots = 19 rows) exceeds available height -> wraps and preserves action bars!
    const float grid_152_frame1[4] = {120.0f, 220.0f, 770.0f, 1710.0f};
    const Viewport v152 = compute_viewport(l, 0, 152, 8, root_1440, grid_152_frame1);
    CHECK(v152.wrap);
    CHECK(v152.rows == 19.0f);
    CHECK(std::fabs(v152.row_pitch - 96.25f) < 0.01f);
    // Viewport height respects both kMaxViewportFraction * root_h and root_h - top - 2.5 * row_pitch.
    CHECK(v152.height <= root_1440[3] * kMaxViewportFraction + 0.01f);
    CHECK(v152.height <= root_1440[3] - (grid_152_frame1[1] - root_1440[1]) - v152.row_pitch * 2.5f + 0.01f);
    CHECK(v152.height >= v152.row_pitch * 2.0f);

    // 4. Frame 2 after wrapping: grid_rect height shrunk to v152.height, width stays 770 -> IDENTICAL viewport (no oscillation!).
    const float grid_152_frame2[4] = {120.0f, 220.0f, 770.0f, v152.height};
    const Viewport v152_next = compute_viewport(l, 0, 152, 8, root_1440, grid_152_frame2);
    CHECK(v152_next.wrap);
    CHECK(std::fabs(v152_next.height - v152.height) < 0.001f);

    // 5. Scaling invariance across UI scales (0.5x, 0.75x, 1.5x).
    for (float scale : {0.5f, 0.75f, 1.5f}) {
        const float r[4] = {root_1440[0] * scale, root_1440[1] * scale, root_1440[2] * scale, root_1440[3] * scale};
        const float g[4] = {grid_152_frame1[0] * scale, grid_152_frame1[1] * scale, grid_152_frame1[2] * scale,
                            grid_152_frame1[3] * scale};
        const Viewport vs = compute_viewport(l, 0, 152, 8, r, g);
        CHECK(vs.wrap);
        CHECK(std::fabs(vs.height - v152.height * scale) < 0.05f);
    }

    // 5b. StorageChest / DualInventory ChestBackpackPane viewport geometry (left pane ~760px wide, 95px slots,
    // header above grid, 1 action bar + hints below): vanilla <=56 stays unwrapped, +128 (152 slots) wraps
    // cleanly without Frame-1/Frame-2 oscillation and preserves action bar + hint space.
    {
        const float chest_root_1080[4] = {50.0f, 30.0f, 760.0f, 1005.0f};
        const float chest_grid_56[4] = {50.0f, 105.0f, 760.0f, 665.0f};
        CHECK(!compute_viewport(l, 1, 24, 8, chest_root_1080, chest_grid_56).wrap);
        CHECK(!compute_viewport(l, 1, 56, 8, chest_root_1080, chest_grid_56).wrap);

        const float chest_grid_152_f1[4] = {50.0f, 105.0f, 760.0f, 1805.0f};
        const Viewport ch1 = compute_viewport(l, 1, 152, 8, chest_root_1080, chest_grid_152_f1);
        CHECK(ch1.wrap);
        CHECK(ch1.rows == 19.0f);
        CHECK(ch1.height <= chest_root_1080[3] - 75.0f - ch1.row_pitch * 2.5f + 0.01f);
        const float chest_grid_152_f2[4] = {50.0f, 105.0f, 760.0f, ch1.height};
        const Viewport ch2 = compute_viewport(l, 1, 152, 8, chest_root_1080, chest_grid_152_f2);
        CHECK(ch2.wrap && std::fabs(ch2.height - ch1.height) < 0.001f);

        for (float scale : {0.5f, 0.75f, 1.5f}) {
            const float rs[4] = {chest_root_1080[0] * scale, chest_root_1080[1] * scale, chest_root_1080[2] * scale,
                                 chest_root_1080[3] * scale};
            const float gs[4] = {chest_grid_152_f1[0] * scale, chest_grid_152_f1[1] * scale, chest_grid_152_f1[2] * scale,
                                 chest_grid_152_f1[3] * scale};
            const Viewport cs = compute_viewport(l, 1, 152, 8, rs, gs);
            CHECK(cs.wrap && std::fabs(cs.height - ch1.height * scale) < 0.05f);
        }
    }

    // 5c. Frame-1 canvas-based chest viewport sizing (StorageChest/FactoryCrafting/CommerceProductChest player & storage panes):
    // 1080 canvas @ 64px cell -> 10 rows (640) for player, 11 rows (704) for storage; vanilla <=56 player & <=88 storage stay untouched.
    {
        const Viewport p152 = compute_chest_viewport(l, 1, 152, 8, 64.0f, 1080.0f, true);
        CHECK(p152.wrap && p152.rows == 19.0f && p152.height == 640.0f);
        CHECK(compute_chest_viewport(l, 1, 152, 8, 64.0f, 720.0f, true).height == 256.0f);
        CHECK(!compute_chest_viewport(l, 1, 56, 8, 64.0f, 1080.0f, true).wrap);
        CHECK(!compute_chest_viewport(l, 1, 56, 8, 64.0f, 804.0f, true).wrap);  // ultrawide keeps vanilla <=56 untouched
        CHECK(!compute_chest_viewport(l, l.actionbar_a, 152, 8, 64.0f, 1080.0f, true).wrap);
        CHECK(!compute_chest_viewport(l, 1, 152, 0, 64.0f, 1080.0f, true).wrap);
        CHECK(!compute_chest_viewport(l, 1, 152, 8, std::numeric_limits<float>::quiet_NaN(), 1080.0f, true).wrap);
        CHECK(!compute_chest_viewport(l, 1, 152, 8, 64.0f, 0.0f, true).wrap);
        CHECK(!compute_chest_viewport(l, 1, kMaxUiItems + 1, 8, 64.0f, 1080.0f, true).wrap);
        const Viewport s128 = compute_chest_viewport(l, 1, 128, 8, 64.0f, 1080.0f, false);
        CHECK(s128.wrap && s128.rows == 16.0f && s128.height == 704.0f);
        CHECK(compute_chest_viewport(l, 1, 128, 8, 64.0f, 720.0f, false).height == 384.0f);
        CHECK(!compute_chest_viewport(l, 1, 72, 8, 64.0f, 1080.0f, false).wrap);
    }

    // 6. Action-bar groups (kind 5 and 6) are NEVER wrapped, even with large slot counts.
    CHECK(!compute_viewport(l, 5, 152, 8, root_1440, grid_152_frame1).wrap);
    CHECK(!compute_viewport(l, 6, 152, 8, root_1440, grid_152_frame1).wrap);

    // 7. Invalid / malformed inputs fail closed (no wrap).
    CHECK(!compute_viewport(l, 0, 0, 8, root_1440, grid_152_frame1).wrap);
    CHECK(!compute_viewport(l, 0, kMaxUiItems + 1, 8, root_1440, grid_152_frame1).wrap);
    CHECK(!compute_viewport(l, 0, 152, 4, root_1440, grid_152_frame1).wrap);
    const float bad_rect[4] = {0.0f, 0.0f, 0.0f, 0.0f};
    CHECK(!compute_viewport(l, 0, 152, 8, root_1440, bad_rect).wrap);
    CHECK(!compute_viewport(l, 0, 152, 8, bad_rect, grid_152_frame1).wrap);
    const float nan_rect[4] = {0.0f, std::numeric_limits<float>::quiet_NaN(), 770.0f, 1710.0f};
    CHECK(!compute_viewport(l, 0, 152, 8, root_1440, nan_rect).wrap);
    const float tiny_grid[4] = {0.0f, 0.0f, 40.0f, 800.0f};  // row = 5 < 12
    CHECK(!compute_viewport(l, 0, 152, 8, root_1440, tiny_grid).wrap);

    // 8. configure_params clears enableContentDrag and consumeInput while keeping globalFocus and hotkeys.
    const ms::ParamsLayout pl = valid_params_layout();
    uint8_t params[0x200]{}, bar[0x100]{}, cfg[0x80]{};
    std::memset(cfg, 0xab, sizeof cfg);
    params[l.enable_content_drag] = 1;
    params[l.consume_input] = 1;
    params[pl.hot_key_mask] = 0x01;
    configure_params(params, bar, cfg, pl, l);
    CHECK(params[l.enable_content_drag] == 0);
    CHECK(params[l.consume_input] == 0);
    CHECK(params[pl.global_focus] == 1);
    CHECK(params[pl.hot_key_mask] == (0x01 | pl.hot_keys));
    CHECK(params[pl.scroll_bar + pl.bar_flag_a] == 1);
    CHECK(params[pl.scroll_bar + pl.bar_flag_b] == 1);
    CHECK(std::memcmp(params + pl.scroll_bar + pl.bar_cfg_a, cfg + pl.cfg_a, 32) == 0);
    CHECK(std::memcmp(params + pl.scroll_bar + pl.bar_cfg_b, cfg + pl.cfg_b, 32) == 0);
    CHECK(std::memcmp(params + pl.scroll_bar + pl.bar_cfg_c, cfg + pl.cfg_c, 8) == 0);
    float s24 = 0.0f, s20 = 0.0f;
    std::memcpy(&s24, params + pl.scroll_bar + pl.bar_size24[0], 4);
    std::memcpy(&s20, params + pl.scroll_bar + pl.bar_size20, 4);
    CHECK(s24 == 24.0f && s20 == 20.0f);

    // 9. prepare_isolated_scroll_params: isolates dual-pane mouse wheel without mutating caller params or
    // suppressing gamepad, keyboard-only scrollers, already-local layouts, or single-pane screens.
    {
        uint8_t src[0x200]{}, dst[0x200]{};
        for (size_t i = 0; i < pl.params_size; ++i) src[i] = static_cast<uint8_t>((i * 7 + 3) & 0xff);
        src[pl.global_focus] = 1;
        src[pl.hot_key_mask] = static_cast<uint8_t>(0x01u | pl.hot_keys);  // 0x19: wheel + gamepad/right-stick

        uint8_t snapshot[0x200]{};
        std::memcpy(snapshot, src, sizeof snapshot);

        CHECK(prepare_isolated_scroll_params(src, dst, sizeof dst, pl, true, false));
        CHECK(std::memcmp(src, snapshot, sizeof src) == 0);  // caller buffer untouched
        CHECK(dst[pl.global_focus] == 0);
        CHECK(dst[pl.hot_key_mask] == 0x01u);  // wheel bit kept, pl.hot_keys (0x18) cleared
        for (size_t i = 0; i < pl.params_size; ++i) {
            if (i == pl.global_focus || i == pl.hot_key_mask) continue;
            CHECK(dst[i] == src[i]);
        }

        // Extra non-gamepad bits (e.g. nav bits 0x26) stay preserved when wheel bit 0 is set.
        src[pl.hot_key_mask] = 0x3fu;
        CHECK(prepare_isolated_scroll_params(src, dst, sizeof dst, pl, true, false));
        CHECK(dst[pl.global_focus] == 0);
        CHECK(dst[pl.hot_key_mask] == static_cast<uint8_t>(0x3fu & ~pl.hot_keys));

        // Gamepad active: passes through unmodified (controller stick/D-pad NOT suppressed).
        src[pl.hot_key_mask] = static_cast<uint8_t>(0x01u | pl.hot_keys);
        CHECK(!prepare_isolated_scroll_params(src, dst, sizeof dst, pl, true, true));

        // Non-transfer / single-pane screen (isolate == false): passes through unmodified.
        CHECK(!prepare_isolated_scroll_params(src, dst, sizeof dst, pl, false, false));

        // Already local (global_focus == 0): no copy needed.
        src[pl.global_focus] = 0;
        CHECK(!prepare_isolated_scroll_params(src, dst, sizeof dst, pl, true, false));
        src[pl.global_focus] = 1;

        // Keyboard/gamepad-only scrollers without mouse-wheel bit 0: pass through unmodified!
        for (uint8_t mask : {uint8_t{0x00}, uint8_t{0x02}, uint8_t{0x04}, uint8_t{0x18}, uint8_t{0x26}}) {
            src[pl.hot_key_mask] = mask;
            CHECK(!prepare_isolated_scroll_params(src, dst, sizeof dst, pl, true, false));
        }

        // Bounds and null pointer checks fail closed.
        src[pl.hot_key_mask] = 0x19u;
        CHECK(!prepare_isolated_scroll_params(nullptr, dst, sizeof dst, pl, true, false));
        CHECK(!prepare_isolated_scroll_params(src, nullptr, sizeof dst, pl, true, false));
        CHECK(!prepare_isolated_scroll_params(src, dst, pl.params_size - 1, pl, true, false));
        ms::ParamsLayout bad_pl = pl;
        bad_pl.params_size = 0;
        CHECK(!prepare_isolated_scroll_params(src, dst, sizeof dst, bad_pl, true, false));
        bad_pl = pl;
        bad_pl.hot_key_mask = bad_pl.params_size;
        CHECK(!prepare_isolated_scroll_params(src, dst, sizeof dst, bad_pl, true, false));
    }

    // 10. kiln.json + env switch precedence.
    CHECK(kui::setting_with_env(-1, kui::chat_setting("{}", "backpackScroll", true)) == true);
    CHECK(kui::setting_with_env(-1, kui::chat_setting(R"({"ui":{"backpackScroll":false}})", "backpackScroll", true)) == false);
    CHECK(kui::setting_with_env(1, kui::chat_setting(R"({"ui":{"backpackScroll":false}})", "backpackScroll", true)) == true);
    CHECK(kui::setting_with_env(0, kui::chat_setting(R"({"ui":{"backpackScroll":true}})", "backpackScroll", true)) == false);
}

// kiln#258 (based on sdfox945's prototype): the chest backpack pane's viewport (ItemSlot placeholders outside it) and
// the right stick's pane.
void test_chest_viewport_and_stick() {
    // 1. the viewport layout from sigdb's captures (client 27234833 / 27093864)
    Captures vc{{{"ui/bp.viewport_descriptor", 0xb0}, {"ui/bp.viewport_draw_init", 0xc8}, {"ui/bp.viewport_item_draw", 0x18},
                 {"ui/bp.viewport_focus_link", 0xc94}, {"ui/bp.viewport_focus_slot", 0xc98}, {"ui/bp.viewport_item_slot", 4}}};
    ViewportLayout vl{};
    CHECK(resolve_viewport_layout(vc.fn(), &vl));
    CHECK(vl.descriptor == -0x50 && vl.draw == 0x18 && vl.focus_link == 0xc94 && vl.focus_slot == 0xc98 && vl.view_slot == 4);
    for (auto [name, value] : std::initializer_list<std::pair<const char*, int64_t>>{
             {"ui/bp.viewport_draw_init", 0xc0},     // the per-cell reset is not this descriptor's draw byte
             {"ui/bp.viewport_descriptor", 0x50},    // above rbp: not the stack-local descriptor
             {"ui/bp.viewport_descriptor", 0xb4},    // misaligned
             {"ui/bp.viewport_item_draw", 0},        {"ui/bp.viewport_item_draw", 0x80},
             {"ui/bp.viewport_focus_slot", 0xc9c},   // not one {link, slot} pair
             {"ui/bp.viewport_focus_link", 0},       {"ui/bp.viewport_item_slot", 2}, {"ui/bp.viewport_item_slot", 0x40}}) {
        Captures bad = vc;
        bad.values[name] = value;
        if (std::string(name) == "ui/bp.viewport_descriptor") bad.values["ui/bp.viewport_draw_init"] = (value + 0x18) & 0xff;
        ViewportLayout out{};
        out.draw = 99;
        CHECK(!resolve_viewport_layout(bad.fn(), &out));
        CHECK(out.draw == 99);  // nothing written
    }
    {
        Captures missing = vc;
        missing.values.erase("ui/bp.viewport_item_slot");
        CHECK(!resolve_viewport_layout(missing.fn(), &vl));
    }

    // 2. which cells take the placeholder: a 152-slot backpack (19 rows of 8) in a 640-high pane (10 rows of 64)
    Layout l{};
    CHECK(resolve_layout(valid_captures().fn(), valid_params_layout(), kFrameNodeOff, &l));
    const Viewport vp = compute_chest_viewport(l, 1, 152, 8, 64.0f, 1080.0f, true);
    CHECK(vp.wrap && vp.height == 640.0f && vp.row_pitch == 64.0f);
    // vanilla and up to the inline vectors: every cell draws as it did
    CHECK(chest_viewport(l, 128, 8, compute_chest_viewport(l, 1, 128, 8, 64.0f, 1080.0f, true), 0.0f).columns == 0);
    CHECK(chest_viewport(l, 56, 8, compute_chest_viewport(l, 1, 56, 8, 64.0f, 1080.0f, true), 0.0f).columns == 0);
    CHECK(chest_viewport(l, 152, 8, Viewport{}, 0.0f).columns == 0);                                    // not wrapped
    CHECK(chest_viewport(l, 152, 8, vp, std::numeric_limits<float>::quiet_NaN()).columns == 0);         // no offset
    CHECK(chest_viewport(l, 152, 0, vp, 0.0f).columns == 0);
    CHECK(chest_viewport(l, kMaxUiItems + 1, 8, vp, 0.0f).columns == 0);
    auto full_cells = [](const ChestViewport& v, int64_t selected) {
        std::vector<uint64_t> full;
        for (uint64_t c = 0; c < v.slots; ++c)
            if (!cell_placeholder(v, c, static_cast<int64_t>(c) == selected)) full.push_back(c);
        return full;
    };
    {
        const ChestViewport top = chest_viewport(l, 152, 8, vp, 0.0f);  // at the top: rows 0..9 shown, row 10 the margin
        CHECK(top.columns == 8 && top.top == 0.0f && top.height == 640.0f && top.pitch == 64.0f);
        const auto full = full_cells(top, -1);
        CHECK(full.size() == 88 && full.front() == 0 && full.back() == 87);
        CHECK(cell_placeholder(top, 88, false) && cell_placeholder(top, 151, false));
        CHECK(!cell_placeholder(top, 151, true));  // the selected cell stays a full slot wherever it is
        CHECK(!cell_placeholder(top, 152, false));  // past the grid: not Kiln's to touch
    }
    {
        const ChestViewport bottom = chest_viewport(l, 152, 8, vp, -(19.0f * 64.0f - 640.0f));  // scrolled to the end
        CHECK(bottom.top == 576.0f);
        const auto full = full_cells(bottom, -1);  // rows 9..18 shown, row 8 the margin: cells 64..151 (152 = slot 152)
        CHECK(full.size() == 88 && full.front() == 64 && full.back() == 151);
        CHECK(cell_placeholder(bottom, 63, false) && cell_placeholder(bottom, 0, false));
        CHECK(!cell_placeholder(bottom, 0, true));
    }
    {
        const ChestViewport mid = chest_viewport(l, 152, 8, vp, -100.0f);  // between rows: rows 1..11 partly shown
        const auto full = full_cells(mid, 3);  // margins rows 0 and 12; cell 3 selected (in a margin row anyway)
        CHECK(full.front() == 0 && full.back() == 103 && full.size() == 104);
        CHECK(cell_placeholder(mid, 104, false) && !cell_placeholder(mid, 104, true));
        const ChestViewport positive = chest_viewport(l, 152, 8, vp, 30.0f);  // an offset above the top reads as 0
        CHECK(positive.top == 0.0f);
    }
    {
        // the cells next to the last frame's selected cell stay full slots (a controller's next step lands on one)
        ChestViewport top = chest_viewport(l, 152, 8, vp, 0.0f);
        top.selected = 150;  // row 18, column 6: rows 17..18, columns 5..7
        auto full = full_cells(top, -1);
        CHECK(full.size() == 88 + 6);
        for (uint64_t c : {141ull, 142ull, 143ull, 149ull, 150ull, 151ull}) CHECK(!cell_placeholder(top, c, false));
        CHECK(cell_placeholder(top, 140, false) && cell_placeholder(top, 148, false) && cell_placeholder(top, 133, false));
        top.selected = 144;  // row 18, column 0: no column -1
        full = full_cells(top, -1);
        CHECK(full.size() == 88 + 4 && !cell_placeholder(top, 136, false) && !cell_placeholder(top, 145, false));
        top.selected = 152;  // past the grid: ignored
        CHECK(full_cells(top, -1).size() == 88);
        top.selected = 40;   // inside the viewport: nothing more
        CHECK(full_cells(top, -1).size() == 88);
    }
    // the one-row margins keep every row the pane may show on the next frame in a full slot when it scrolls up to a row
    for (float off = 0.0f; off >= -576.0f; off -= 16.0f) {
        const ChestViewport v = chest_viewport(l, 152, 8, vp, off);
        const ChestViewport next = chest_viewport(l, 152, 8, vp, std::max(-576.0f, off - 64.0f));
        for (uint64_t c = 0; c < 152; ++c) {
            const float row_top = static_cast<float>(c / 8) * 64.0f;
            if (row_intersects(row_top, 64.0f, next.top, next.height)) CHECK(!cell_placeholder(v, c, false));
        }
    }

    // 3. the right stick: only the pane with the selector keeps the stick keys
    CHECK(!stick_blocked(StickPane::backpack, true) && stick_blocked(StickPane::backpack, false));
    CHECK(stick_blocked(StickPane::storage, true) && !stick_blocked(StickPane::storage, false));
    CHECK(!stick_blocked(StickPane::other, true) && !stick_blocked(StickPane::other, false));
    const ms::ParamsLayout pl = valid_params_layout();
    uint8_t src[0x200]{}, dst[0x200]{}, snapshot[0x200]{};
    for (size_t i = 0; i < pl.params_size; ++i) src[i] = static_cast<uint8_t>((i * 5 + 1) & 0xff);
    src[pl.hot_key_mask] = static_cast<uint8_t>(0x01u | 0x06u | pl.hot_keys);
    std::memcpy(snapshot, src, sizeof src);
    CHECK(prepare_stick_params(src, dst, sizeof dst, pl));
    CHECK(std::memcmp(src, snapshot, sizeof src) == 0);
    CHECK(dst[pl.hot_key_mask] == 0x07u);  // the wheel and the other keys stay, the stick keys go
    for (size_t i = 0; i < pl.params_size; ++i)
        if (i != pl.hot_key_mask) CHECK(dst[i] == src[i]);
    src[pl.hot_key_mask] = 0x07u;  // no stick keys: nothing to take away
    CHECK(!prepare_stick_params(src, dst, sizeof dst, pl));
    src[pl.hot_key_mask] = pl.hot_keys;
    CHECK(!prepare_stick_params(nullptr, dst, sizeof dst, pl));
    CHECK(!prepare_stick_params(src, nullptr, sizeof dst, pl));
    CHECK(!prepare_stick_params(src, dst, pl.params_size - 1, pl));
    ms::ParamsLayout bad = pl;
    bad.hot_key_mask = bad.params_size;
    CHECK(!prepare_stick_params(src, dst, sizeof dst, bad));
}

}  // namespace

int main() {
    test_layout_resolution();
    test_bounded_allocator_and_vectors();
    test_screens_viewport_and_params();
    test_chest_viewport_and_stick();
    std::printf("backpack_scroll_test: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
