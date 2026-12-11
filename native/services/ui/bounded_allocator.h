// SPDX-License-Identifier: MIT
// The bounded allocator core behind Kiln's tagged allocators in the game's small-vector allocator interface (kiln.ui's
// backpack vectors, kiln#206; kiln.items' sort work vectors, kiln#258). Plain logic: no Windows, no game memory, so the
// host tests (ui/tests/backpack_scroll_test.cpp, items/tests/sort_workspace_test.cpp) run it under ASan/UBSan on Linux.
// The caller supplies the raw allocation (_aligned_malloc in the game) and every bound: a buffer's bytes, the alignment
// it may ask, and how many buffers may live at once.
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <type_traits>

namespace kiln::bounded_allocator {

inline constexpr size_t kMaxAllocAlign = 64;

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

}  // namespace kiln::bounded_allocator
