// SPDX-License-Identifier: MIT
// gate: binder inventoryState (the game's sort: Kiln's bounded allocator in its two work vectors' allocator words)
// kiln.items: the game's sort of an inventory past 128 slots (kiln#258, based on sdfox945's prototype; the logic and
// the why are in sort_workspace.h, the game side in docs/re/items.md "Expanded backpack sort workspaces").
//
// One observer on the sort's items/SortTxReady tap (the same tap the keep rules use, xfer.cpp), on the game's worker
// threads. It writes the two allocator words of the sort's own frame, nothing else; the game's resize allocates through
// Kiln's table and every way out of the sort frees there. The allocator lives for the whole process (trivially
// destructible), so a buffer the game still holds after a turn-off or during exit is still freed through it.
// Feature items.sort_workspace_growth (a build record hold turns it off there); KILN_SORT_GROWTH=0 turns it off.
#include <windows.h>
#include <malloc.h>

#include <atomic>
#include <cstring>
#include <type_traits>

#include "game_functions/gameplay.g.h"
#include "sort_workspace.h"
#include "xfer.h"

namespace kitems {
namespace {

namespace gf = kiln::gate::functions;
namespace ba = kiln::bounded_allocator;

// Kiln's allocator in the game's interface: an object whose first word is its function table; the game calls the
// alloc slot as (this, bytes, alignment, flags, ...) and the free slot as (this, pointer, ...), at the build's slots.
struct Runtime {
    void* table[sort_ws::kTableSlots]{};
    struct alignas(16) Obj {
        void** table;
    } obj{table};
    std::atomic<size_t> min_align{0};
    ba::AllocatorStats stats{};
};
Runtime g_rt;
static_assert(std::is_trivially_destructible_v<Runtime>);

sort_ws::Layout g_l{};
uintptr_t g_tagged = 0;
std::atomic<bool> g_said_armed{false}, g_said_refused{false};

void* __fastcall alloc_fn(void*, size_t bytes, size_t alignment, uintptr_t, uint8_t) {
    return ba::bounded_alloc(bytes, alignment, sort_ws::kMaxBufferBytes, g_rt.min_align.load(std::memory_order_acquire),
                             &g_rt.stats, [](size_t n, size_t a) { return _aligned_malloc(n, a); });
}
void __fastcall free_fn(void*, void* data, uintptr_t) {
    ba::bounded_free(data, &g_rt.stats, [](void* p) { _aligned_free(p); });
}
void* __fastcall none_fn(void*) { return nullptr; }

constexpr uintptr_t kMinUserAddr = 0x10000;  // kiln-game-value: not a game value: Win64 null-guard page floor

__declspec(noinline) bool seh_arm(uintptr_t rbp, sort_ws::Arm* out) {
    if (rbp < kMinUserAddr) return false;
    __try {
        *out = sort_ws::arm(reinterpret_cast<uint8_t*>(rbp), g_l, g_tagged);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) uint64_t seh_links(uintptr_t rbp) {
    __try {
        return sort_ws::read_u64(reinterpret_cast<const uint8_t*>(rbp) + g_l.links_in.count);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

void on_sort_ready(const gf::gameplay::inventorySort::tap_sortTxReady::Event& ev) {
    const uintptr_t rbp = reinterpret_cast<uintptr_t>(ev.frameBase);
    sort_ws::Arm r = sort_ws::Arm::not_fresh;
    if (!seh_arm(rbp, &r)) r = sort_ws::Arm::not_fresh;
    if (r == sort_ws::Arm::inline_fits) return;
    const unsigned long long links = seh_links(rbp);
    if (r == sort_ws::Arm::armed) {
        if (!g_said_armed.exchange(true))
            items_log(KILN_LOG_INFO, "sort: an inventory of %llu links (more than the %llu pages that fit inline) sorts with "
                      "Kiln's bounded work vectors (said once)", links, static_cast<unsigned long long>(g_l.links.inline_cap));
        return;
    }
    if (!g_said_refused.exchange(true))
        items_log(KILN_LOG_WARN, "sort: an inventory of %llu links was left to the game's own sort (%s; said once): past "
                  "%llu pages it does not sort", links, r == sort_ws::Arm::input_unknown ? "its input links are not as measured"
                                                                                     : "its work vectors are not as measured",
                  static_cast<unsigned long long>(g_l.links.inline_cap));
}

int env_switch(const char* name) {
    char b[8];
    const DWORD n = GetEnvironmentVariableA(name, b, sizeof b);
    if (n != 1) return -1;
    return b[0] == '0' ? 0 : b[0] == '1' ? 1 : -1;
}

}  // namespace

void sort_workspace_init() {
    const KilnApi* api = items_api();
    const int forced = env_switch("KILN_SORT_GROWTH");
    if (forced == 0) {
        items_log(KILN_LOG_INFO, "sort: large inventories keep the game's own sort (KILN_SORT_GROWTH=0)");
        return;
    }
    static const char kFeature[] = "items.sort_workspace_growth";
    if (!api->feature(KilnStr{kFeature, sizeof kFeature - 1})) {
        items_log(KILN_LOG_INFO, "sort: an inventory with more pages than the sort holds inline does not sort on this game "
                  "build (feature %s is off)", kFeature);
        return;
    }
    if (!gf::gameplay::inventorySort::tap_sortTxReady::is_resolved()) {
        items_log(KILN_LOG_INFO, "sort: an inventory with more pages than the sort holds inline does not sort on this game "
                  "build (items/SortTxReady is off)");
        return;
    }
    const auto constant = [api](const char* name, int64_t* out) {
        return api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK;
    };
    if (const char* why = sort_ws::resolve_layout(constant, &g_l)) {
        items_log(KILN_LOG_WARN, "sort: large inventories keep the game's own sort: %s", why);
        return;
    }
    g_rt.min_align.store(g_l.alloc_align, std::memory_order_release);
    for (void*& slot : g_rt.table) slot = reinterpret_cast<void*>(&none_fn);
    g_rt.table[g_l.alloc_slot / sizeof(void*)] = reinterpret_cast<void*>(&alloc_fn);
    g_rt.table[g_l.free_slot / sizeof(void*)] = reinterpret_cast<void*>(&free_fn);
    g_tagged = reinterpret_cast<uintptr_t>(&g_rt.obj) | g_l.alloc_tag;
    auto sub = gf::gameplay::inventorySort::tap_sortTxReady::observe(items_owner(), &on_sort_ready, 0, 0,
                                                                     "items/SortWorkspaceGrowth");
    if (!sub) {
        items_log(KILN_LOG_WARN, "sort: hooking the game's sort for large inventories failed (status %d)",
                  static_cast<int>(sub.status()));
        return;
    }
    sub.detach();  // never removed: a sort in flight may hold a buffer of Kiln's allocator until it ends
    items_log(KILN_LOG_INFO, "sort: inventories past %llu pages (%llu stacks) sort with Kiln's bounded work vectors (the "
              "game's input holds %llu links in all; %zu bytes a buffer; KILN_SORT_GROWTH=0 turns it off)",
              static_cast<unsigned long long>(g_l.links.inline_cap), static_cast<unsigned long long>(g_l.stacks.inline_cap),
              static_cast<unsigned long long>(g_l.links_in.inline_cap), sort_ws::kMaxBufferBytes);
}

}  // namespace kitems
