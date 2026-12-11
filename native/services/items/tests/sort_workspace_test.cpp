// SPDX-License-Identifier: MIT
// Host test (no Wine, no game) of kiln.items' sort work vectors (sort_workspace.h, kiln#258, based on sdfox945's
// prototype), under ASan/UBSan:
//   - the layout from sigdb's captures (the values measured on server 27235125 and client 27234833) and each check
//     that refuses a changed one;
//   - arming a fake sort frame built as the handler builds it: an inventory whose links fit inline (a 128-slot
//     backpack) is left alone, one past it (136 and 152 slots) gets the allocator in both work vectors, and the
//     bounds (more links than the input vector holds, an input vector with an allocator, a used work vector) refuse;
//   - the game's own grow and cleanup, modelled on the resize the sort calls (server 27235125 0x1a6190: doubling
//     capacity, the tagged allocator word, alloc slot +8 with alignment 16, free of a buffer past the inline room), with
//     Kiln's bounded allocator in the table: without it the 17th page fails (the bug), with it 152 slots (19 pages and
//     152 stacks) grow and the cleanup frees every buffer; a buffer past Kiln's ceiling is refused with nothing leaked.
//   g++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined native/services/items/tests/sort_workspace_test.cpp
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "../sort_workspace.h"

namespace sw = kitems::sort_ws;
namespace ba = kiln::bounded_allocator;

static int g_pass = 0, g_fail = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (c) {                                                         \
            ++g_pass;                                                    \
        } else {                                                         \
            ++g_fail;                                                    \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
        }                                                                \
    } while (0)

// sigdb's captures on server 27235125 / client 27234833 (sort_workspace_sigdb_test.py checks them on the exes)
static std::map<std::string, int64_t> measured() {
    return {{"items/sort.pages", 0xb8},          {"items/sort_ws.links_count", 0xc0},
            {"items/sort_ws.links_cap", 0xc8},   {"items/sort_ws.links_grow", 0xd0},
            {"items/sort_ws.links_alloc", 0xd8}, {"items/sort_ws.links_inline", 0xe0},
            {"items/sort_ws.links_inline_cap", 0x10},
            {"items/sort_ws.stacks", 0x280},     {"items/sort_ws.stacks_count", 0x288},
            {"items/sort_ws.stacks_cap", 0x290}, {"items/sort_ws.stacks_grow", 0x298},
            {"items/sort_ws.stacks_alloc", 0x2a0}, {"items/sort_ws.stacks_inline", 0x2a8},
            {"items/sort_ws.stacks_inline_cap", 0x80},
            {"items/sort_ws.links_in", 0x150},   {"items/sort_ws.links_in_count", 0x158},
            {"items/sort_ws.links_in_cap", 0x160}, {"items/sort_ws.links_in_alloc", 0x170},
            {"items/sort_ws.links_in_inline", 0x178}, {"items/sort_ws.links_in_inline_cap", 0x20},
            {"items/sort_ws.vec_count", 8},      {"items/sort_ws.vec_cap", 0x10},
            {"items/sort_ws.vec_alloc", 0x20},   {"items/sort_ws.alloc_tag", 1},
            {"items/sort_ws.alloc_align", 0x10}, {"items/sort_ws.alloc_slot", 8},
            {"items/sort_ws.free_slot", 0x10}};
}

static const char* resolve(const std::map<std::string, int64_t>& m, sw::Layout* out) {
    return sw::resolve_layout(
        [&](const char* name, int64_t* v) {
            auto it = m.find(name);
            if (it == m.end()) return false;
            *v = it->second;
            return true;
        },
        out);
}

// ---- Kiln's allocator in the game's interface (as sort_workspace.cpp builds it, with the host's raw allocation) ----
using AllocFn = void* (*)(void*, size_t, size_t, uintptr_t, uint8_t);
using FreeFn = void (*)(void*, void*, uintptr_t);
static ba::AllocatorStats g_stats{};
static size_t g_min_align = 0;
static void* alloc_fn(void*, size_t bytes, size_t align, uintptr_t, uint8_t) {
    return ba::bounded_alloc(bytes, align, sw::kMaxBufferBytes, g_min_align, &g_stats,
                             [](size_t n, size_t a) { return std::aligned_alloc(a, (n + a - 1) / a * a); });
}
static void free_fn(void*, void* p, uintptr_t) { ba::bounded_free(p, &g_stats, [](void* q) { std::free(q); }); }
static void* none_fn(void*) { return nullptr; }
struct alignas(16) Obj {
    void** table;
};
static void* g_table[sw::kTableSlots];
static Obj g_obj{g_table};

// ---- a fake sort frame: rbp in the middle of a buffer, the three vectors as the handler builds them ----
struct Frame {
    // rbp+0x2a8 .. +0xea8: the stacks' inline room (128 x 24 bytes), right below the transaction at +0xeb0
    std::vector<uint8_t> bytes = std::vector<uint8_t>(0x1400, 0xcc);
    uint8_t* rbp = bytes.data() + 0x400;
    void build(const sw::Layout& l, uint64_t links_in) {
        auto vec = [&](const sw::Vec& v) {
            sw::write_u64(rbp + v.data, reinterpret_cast<uintptr_t>(rbp + v.inl));
            sw::write_u64(rbp + v.count, 0);
            sw::write_u64(rbp + v.cap, v.inline_cap);
            if (v.grow) sw::write_u64(rbp + v.grow, 0x1401a15a0ull);  // the handler's grow function (any non-zero word)
            sw::write_u64(rbp + v.alloc, 0);
        };
        vec(l.links);
        vec(l.stacks);
        vec(l.links_in);
        sw::write_u64(rbp + l.links_in.count, links_in);
    }
    uint64_t at(int64_t off) const { return sw::read_u64(rbp + off); }
};

// ---- the game's resize of a work vector (server 27235125 0x1a6190 / 0x1a68d0), fallible grow (r8b = 1) ----
static bool game_resize(uint8_t* vec, const sw::Layout& l, uint64_t inline_cap, size_t elem, uint64_t want, int64_t inl_off) {
    const uint64_t cap = sw::read_u64(vec + 0x10);
    const uint64_t count = sw::read_u64(vec + 8);
    uint8_t* const old = reinterpret_cast<uint8_t*>(sw::read_u64(vec));
    if (want == cap) return true;
    const uintptr_t word = sw::read_u64(vec + 0x20);
    // the room without allocating: the inline room for an empty or tagged vector, else what it has (0x1a61bd)
    const uint64_t room = (cap == 0 || (word & l.alloc_tag)) ? inline_cap : cap;
    const uint64_t keep = count < want ? count : want;
    uint8_t* data = nullptr;
    if (cap <= inline_cap && want <= room) {
        data = want ? vec + inl_off : nullptr;
        std::memmove(data ? data : vec, old, data ? keep * elem : 0);
        sw::write_u64(vec, reinterpret_cast<uintptr_t>(data));
        sw::write_u64(vec + 8, keep);
        sw::write_u64(vec + 0x10, want);
        return true;
    }
    if (want == 0) {
        data = nullptr;
    } else if (want <= inline_cap) {
        data = vec + inl_off;
    } else {
        const uintptr_t obj = word & ~static_cast<uintptr_t>(1);
        if (!obj || !(word & l.alloc_tag)) return false;  // no allocator: the fallible grow fails (the sort's OOM branch)
        void** table = reinterpret_cast<Obj*>(obj)->table;
        data = static_cast<uint8_t*>(reinterpret_cast<AllocFn>(table[l.alloc_slot / 8])(
            reinterpret_cast<void*>(obj), want * elem, l.alloc_align, 4, 0));
        if (!data) return false;
    }
    if (keep && data != old) std::memmove(data, old, keep * elem);
    if (old && cap > inline_cap) {
        const uintptr_t obj = word & ~static_cast<uintptr_t>(1);
        void** table = reinterpret_cast<Obj*>(obj)->table;
        reinterpret_cast<FreeFn>(table[l.free_slot / 8])(reinterpret_cast<void*>(obj), old, 0);
    }
    sw::write_u64(vec, reinterpret_cast<uintptr_t>(data));
    sw::write_u64(vec + 8, keep);
    sw::write_u64(vec + 0x10, want);
    return true;
}

// The handler's push: grow to the next power of two from the capacity, then store.
static bool game_push(uint8_t* vec, const sw::Layout& l, uint64_t inline_cap, size_t elem, int64_t inl_off, uint64_t value) {
    const uint64_t count = sw::read_u64(vec + 8), cap = sw::read_u64(vec + 0x10);
    if (count + 1 > cap) {
        uint64_t n = cap ? cap : 1;
        while (n < count + 1) n += n;
        if (!game_resize(vec, l, inline_cap, elem, n, inl_off)) return false;
    }
    uint8_t* data = reinterpret_cast<uint8_t*>(sw::read_u64(vec));
    std::memset(data + count * elem, 0, elem);
    std::memcpy(data + count * elem, &value, sizeof value);
    sw::write_u64(vec + 8, count + 1);
    return true;
}

// Sorts an inventory of `slots` slots (8 a page) in the fake frame; true when every page and stack fit.
static bool sort_once(Frame& f, const sw::Layout& l, uint64_t slots, uint64_t extra_links, bool* armed_out) {
    const uint64_t pages = (slots + 7) / 8;
    f.build(l, pages + extra_links);
    const sw::Arm r = sw::arm(f.rbp, l, reinterpret_cast<uintptr_t>(&g_obj) | l.alloc_tag);
    if (armed_out) *armed_out = r == sw::Arm::armed;
    uint8_t* links = f.rbp + l.links.data;
    uint8_t* stacks = f.rbp + l.stacks.data;
    const int64_t links_inl = l.links.inl - l.links.data, stacks_inl = l.stacks.inl - l.stacks.data;
    bool ok = true;
    for (uint64_t p = 0; ok && p < pages; ++p) ok = game_push(links, l, l.links.inline_cap, 8, links_inl, p + 1);
    for (uint64_t s = 0; ok && s < slots; ++s) ok = game_push(stacks, l, l.stacks.inline_cap, 24, stacks_inl, s + 1);
    // every way out: both resized to 0, then the allocator and grow words cleared (@items/SortTxReady.cleanup)
    game_resize(links, l, l.links.inline_cap, 8, 0, links_inl);
    sw::write_u64(f.rbp + l.links.alloc, 0);
    game_resize(stacks, l, l.stacks.inline_cap, 24, 0, stacks_inl);
    sw::write_u64(f.rbp + l.stacks.alloc, 0);
    return ok;
}

int main() {
    // ---- layout ----
    sw::Layout l{};
    CHECK(resolve(measured(), &l) == nullptr);
    CHECK(l.links.data == -0x48 && l.links.alloc == -0x28 && l.links.inl == -0x20 && l.links.inline_cap == 16);
    CHECK(l.stacks.data == 0x280 && l.stacks.alloc == 0x2a0 && l.stacks.inline_cap == 128);
    CHECK(l.links_in.count == 0x158 && l.links_in.inline_cap == 32);
    CHECK(l.alloc_slot == 8 && l.free_slot == 0x10 && l.alloc_tag == 1 && l.alloc_align == 16);
    {
        struct Bad {
            const char* name;
            int64_t value;
        } bad[] = {{"items/sort_ws.links_alloc", 0xd0},     {"items/sort_ws.stacks_cap", 0x298},
                   {"items/sort_ws.links_in_alloc", 0x168}, {"items/sort_ws.vec_alloc", 0x18},
                   {"items/sort_ws.alloc_tag", 3},          {"items/sort_ws.alloc_align", 0x80},
                   {"items/sort_ws.free_slot", 8},          {"items/sort_ws.alloc_slot", 0x100},
                   {"items/sort_ws.links_in_inline_cap", 0x10}, {"items/sort_ws.stacks_inline", 0x2a0},
                   {"items/sort_ws.stacks_inline_cap", 0},  {"items/sort_ws.links_grow", 0xc0}};
        for (const Bad& b : bad) {
            auto m = measured();
            m[b.name] = b.value;
            sw::Layout x{};
            x.links.inline_cap = 99;
            CHECK(resolve(m, &x) != nullptr);
            CHECK(x.links.inline_cap == 99);  // nothing written
        }
        auto m = measured();
        m.erase("items/sort_ws.free_slot");
        sw::Layout x{};
        CHECK(resolve(m, &x) != nullptr);
    }

    g_min_align = l.alloc_align;
    for (void*& s : g_table) s = reinterpret_cast<void*>(&none_fn);
    g_table[l.alloc_slot / 8] = reinterpret_cast<void*>(&alloc_fn);
    g_table[l.free_slot / 8] = reinterpret_cast<void*>(&free_fn);
    const uintptr_t tagged = reinterpret_cast<uintptr_t>(&g_obj) | l.alloc_tag;

    // ---- arming ----
    {
        Frame f;
        f.build(l, 16);  // 128 slots: 16 pages, every one inline
        CHECK(sw::arm(f.rbp, l, tagged) == sw::Arm::inline_fits);
        CHECK(f.at(l.links.alloc) == 0 && f.at(l.stacks.alloc) == 0);
        for (uint64_t n : {17ull, 19ull, 22ull, 24ull, 32ull}) {  // 136, 152 slots (+ the other links the trace saw), the input's room
            f.build(l, n);
            CHECK(sw::arm(f.rbp, l, tagged) == sw::Arm::armed);
            CHECK(f.at(l.links.alloc) == tagged && f.at(l.stacks.alloc) == tagged);
            CHECK(f.at(l.links.cap) == 16 && f.at(l.stacks.cap) == 128 && f.at(l.links.count) == 0);
        }
        f.build(l, 33);  // more links than the input vector holds: not the vector Kiln measured
        CHECK(sw::arm(f.rbp, l, tagged) == sw::Arm::input_unknown);
        CHECK(f.at(l.links.alloc) == 0 && f.at(l.stacks.alloc) == 0);
        f.build(l, 24);
        sw::write_u64(f.rbp + l.links_in.alloc, tagged);  // an input vector with an allocator
        CHECK(sw::arm(f.rbp, l, tagged) == sw::Arm::input_unknown);
        f.build(l, 24);
        sw::write_u64(f.rbp + l.links_in.cap, 64);
        CHECK(sw::arm(f.rbp, l, tagged) == sw::Arm::input_unknown);
        f.build(l, 24);
        sw::write_u64(f.rbp + l.links.count, 1);  // a used work vector
        CHECK(sw::arm(f.rbp, l, tagged) == sw::Arm::not_fresh);
        CHECK(f.at(l.links.alloc) == 0 && f.at(l.stacks.alloc) == 0);
        f.build(l, 24);
        sw::write_u64(f.rbp + l.stacks.alloc, 0x1234);  // someone else's allocator already there
        CHECK(sw::arm(f.rbp, l, tagged) == sw::Arm::not_fresh);
        CHECK(f.at(l.links.alloc) == 0 && f.at(l.stacks.alloc) == 0x1234);
        f.build(l, 24);
        sw::write_u64(f.rbp + l.stacks.data, 0);  // a work vector whose data is not its inline room
        CHECK(sw::arm(f.rbp, l, tagged) == sw::Arm::not_fresh);
        f.build(l, 24);
        sw::write_u64(f.rbp + l.links.grow, 0);  // no grow function
        CHECK(sw::arm(f.rbp, l, tagged) == sw::Arm::not_fresh);
        f.build(l, 24);
        CHECK(sw::arm(f.rbp, l, 0) == sw::Arm::not_fresh);  // no allocator to give
    }

    // ---- the game's grow and cleanup ----
    {
        Frame f;
        // the bug: without Kiln's allocator the 17th page fails the grow
        f.build(l, 24);
        uint8_t* links = f.rbp + l.links.data;
        const int64_t links_inl = l.links.inl - l.links.data;
        bool ok = true;
        for (uint64_t p = 0; ok && p < 17; ++p) ok = game_push(links, l, 16, 8, links_inl, p + 1);
        CHECK(!ok && f.at(l.links.count) == 16);

        bool armed = false;
        CHECK(sort_once(f, l, 56, 5, &armed));  // a vanilla backpack (7 pages + 5 other links): left alone
        CHECK(!armed && g_stats.total_allocs.load() == 0);
        // 128 slots: 16 pages and the 5 other links the server trace saw (21 links) arm, but every page and stack fits
        // inline, so nothing is allocated
        CHECK(sort_once(f, l, 128, 5, &armed));
        CHECK(armed && g_stats.total_allocs.load() == 0);

        CHECK(sort_once(f, l, 136, 5, &armed));  // 136 slots: 17 pages, the links grow to 32 and the stacks to 256
        CHECK(armed && g_stats.total_allocs.load() == 2 && g_stats.live_blocks.load() == 0);

        CHECK(sort_once(f, l, 152, 5, &armed));  // 152 slots: 19 pages, 152 stacks; every buffer freed by the cleanup
        CHECK(armed && g_stats.total_allocs.load() == 4 && g_stats.total_frees.load() == 4);
        CHECK(g_stats.live_blocks.load() == 0 && g_stats.refused_allocs.load() == 0 && g_stats.refused_frees.load() == 0);

        CHECK(sort_once(f, l, 256, 0, &armed));  // the input's room: 32 pages, 256 stacks (6 KiB) still fit the ceiling
        CHECK(armed && g_stats.live_blocks.load() == 0 && g_stats.refused_allocs.load() == 0);
    }

    // ---- the bound: a buffer past Kiln's ceiling is refused, the grow fails cleanly, nothing leaks ----
    {
        Frame f;
        f.build(l, 24);
        CHECK(sw::arm(f.rbp, l, tagged) == sw::Arm::armed);
        uint8_t* stacks = f.rbp + l.stacks.data;
        const int64_t stacks_inl = l.stacks.inl - l.stacks.data;
        const uint64_t limit = sw::kMaxBufferBytes / 24;  // the most stacks one buffer may hold
        bool ok = true;
        uint64_t pushed = 0;
        for (; ok && pushed < 4 * limit; ++pushed) ok = game_push(stacks, l, 128, 24, stacks_inl, pushed + 1);
        CHECK(!ok);
        CHECK(sw::read_u64(stacks + 0x10) * 24 <= sw::kMaxBufferBytes);  // the vector never held more than the ceiling
        CHECK(g_stats.refused_allocs.load() == 1);
        game_resize(stacks, l, 128, 24, 0, stacks_inl);
        CHECK(g_stats.live_blocks.load() == 0);
        // the ceiling and the alignment checks of the allocator itself
        CHECK(alloc_fn(&g_obj, sw::kMaxBufferBytes + 1, 16, 4, 0) == nullptr);
        CHECK(alloc_fn(&g_obj, 64, 3, 4, 0) == nullptr);
        CHECK(alloc_fn(&g_obj, 0, 16, 4, 0) == nullptr);
        void* p = alloc_fn(&g_obj, sw::kMaxBufferBytes, 16, 4, 0);
        CHECK(p != nullptr && reinterpret_cast<uintptr_t>(p) % 16 == 0);
        free_fn(&g_obj, p, 0);
        free_fn(&g_obj, p, 0);  // a double free is refused, not passed on
        int foreign = 0;
        free_fn(&g_obj, &foreign, 0);  // so is a pointer the allocator never gave
        CHECK(g_stats.refused_frees.load() == 2 && g_stats.live_blocks.load() == 0);
        // the live-buffer bound
        std::vector<void*> held;
        for (size_t i = 0; i < ba::kMaxLiveBlocks + 4; ++i)
            if (void* q = alloc_fn(&g_obj, 32, 16, 4, 0)) held.push_back(q);
        CHECK(held.size() == ba::kMaxLiveBlocks);
        for (void* q : held) free_fn(&g_obj, q, 0);
        CHECK(g_stats.live_blocks.load() == 0);
    }

    // ---- an interrupted sort: the links grew, then the stacks' grow is refused (Kiln's live-buffer bound) ----
    // The sort takes its own OOM branch and leaves through the same cleanup, so the buffer it already had goes back.
    {
        const uint64_t frees_before = g_stats.total_frees.load();
        std::vector<void*> held;
        for (size_t i = 0; i + 1 < ba::kMaxLiveBlocks; ++i)
            if (void* q = alloc_fn(&g_obj, 32, 16, 4, 0)) held.push_back(q);
        CHECK(held.size() == ba::kMaxLiveBlocks - 1);
        Frame f;
        bool armed = false;
        CHECK(!sort_once(f, l, 152, 5, &armed));  // the 17th page fits the last buffer, the 129th stack does not
        CHECK(armed && g_stats.live_blocks.load() == held.size());
        CHECK(g_stats.total_frees.load() == frees_before + 1);  // the links' buffer, freed by the cleanup
        for (void* q : held) free_fn(&g_obj, q, 0);
        CHECK(g_stats.live_blocks.load() == 0);
        // and the next sort of the same inventory works again
        CHECK(sort_once(f, l, 152, 5, &armed) && armed && g_stats.live_blocks.load() == 0);
    }

    // ---- sorts on several worker threads at once (the handler runs on the game's job threads) ----
    // Each thread its own frame, all through the one allocator: no buffer lost, none refused (run under TSan too).
    {
        constexpr int kThreads = 4, kSorts = 200;
        const uint64_t allocs_before = g_stats.total_allocs.load(), refused_before = g_stats.refused_allocs.load();
        int failed[kThreads] = {};
        std::vector<std::thread> threads;
        for (int t = 0; t < kThreads; ++t)
            threads.emplace_back([&, t] {
                Frame f;
                for (int i = 0; i < kSorts; ++i) {
                    bool armed = false;
                    const uint64_t slots = (i % 3 == 0) ? 128 : (i % 3 == 1) ? 152 : 256;
                    if (!sort_once(f, l, slots, 0, &armed) || armed != (slots > 128)) ++failed[t];
                }
            });
        for (auto& th : threads) th.join();
        for (int t = 0; t < kThreads; ++t) CHECK(failed[t] == 0);
        CHECK(g_stats.live_blocks.load() == 0 && g_stats.refused_allocs.load() == refused_before);
        CHECK(g_stats.total_allocs.load() > allocs_before && g_stats.refused_frees.load() == 2);
    }

    std::printf("sort_workspace_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
