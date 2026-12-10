// SPDX-License-Identifier: MIT
// Pure entity-map bitset scanners for kiln.spawn (host-tested in tests/entity_scan_test.cpp, called inside SEH
// wrappers in game.cpp). No destructors or heap allocations here so clang-cl / MSVC __try blocks can call them.
#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace kspawn::scan {

struct EntityRaw {
    uint32_t id;
    uint32_t has;
    uint32_t parent;
    uint8_t guid[16];
};

inline size_t scan_all(const uint64_t* bits, const uint32_t* keys, const uintptr_t* recs, uint64_t cap,
                       int32_t rec_id_off, int32_t rec_parent_off, int32_t rec_template_off, EntityRaw* out,
                       size_t cap_out, size_t* total, size_t* bad) {
    *total = 0;
    *bad = 0;
    if (cap == 0 || (cap & (cap - 1)) != 0 || cap > (1ull << 26) || !bits || !keys || !recs) {
        *bad = 1;
        return 0;
    }
    const uint64_t words = (cap + 63) >> 6;
    size_t n = 0;
    for (uint64_t w = 0; w < words; ++w) {
        uint64_t word = bits[w];
        while (word) {
            const unsigned b = static_cast<unsigned>(std::countr_zero(word));
            word &= word - 1;
            const uint64_t i = (w << 6) | b;
            if (i >= cap) break;
            const uintptr_t rec = recs[i];
            if (!rec) continue;
            ++*total;
            const uint32_t id = keys[i];
            if (*reinterpret_cast<const uint32_t*>(rec + static_cast<uintptr_t>(rec_id_off)) != id) {
                ++*bad;
                continue;
            }
            if (n >= cap_out) continue;
            out[n].id = id;
            out[n].parent = *reinterpret_cast<const uint32_t*>(rec + static_cast<uintptr_t>(rec_parent_off));
            const uintptr_t ti = *reinterpret_cast<const uintptr_t*>(rec + static_cast<uintptr_t>(rec_template_off));
            out[n].has = ti != 0;
            if (ti) std::memcpy(out[n].guid, reinterpret_cast<const void*>(ti), 16);
            else std::memset(out[n].guid, 0, 16);
            ++n;
        }
    }
    return n;
}

// Filters by a 16-byte template GUID in place so Find(guid, ...) writes only matching ids instead of copying every
// occupied entity in the world.
inline size_t scan_by_template(const uint64_t* bits, const uint32_t* keys, const uintptr_t* recs, uint64_t cap,
                               int32_t rec_id_off, int32_t rec_template_off, const uint8_t want[16], uint32_t* out,
                               size_t cap_out, size_t* matched, size_t* bad) {
    *matched = 0;
    *bad = 0;
    if (cap == 0 || (cap & (cap - 1)) != 0 || cap > (1ull << 26) || !bits || !keys || !recs || !want) {
        *bad = 1;
        return 0;
    }
    uint64_t want0 = 0, want1 = 0;
    std::memcpy(&want0, want, 8);
    std::memcpy(&want1, want + 8, 8);
    const uint64_t words = (cap + 63) >> 6;
    size_t n = 0;
    for (uint64_t w = 0; w < words; ++w) {
        uint64_t word = bits[w];
        while (word) {
            const unsigned b = static_cast<unsigned>(std::countr_zero(word));
            word &= word - 1;
            const uint64_t i = (w << 6) | b;
            if (i >= cap) break;
            const uintptr_t rec = recs[i];
            if (!rec) continue;
            const uint32_t id = keys[i];
            if (*reinterpret_cast<const uint32_t*>(rec + static_cast<uintptr_t>(rec_id_off)) != id) {
                ++*bad;
                continue;
            }
            const uintptr_t ti = *reinterpret_cast<const uintptr_t*>(rec + static_cast<uintptr_t>(rec_template_off));
            if (!ti) continue;
            uint64_t g0 = 0, g1 = 0;
            std::memcpy(&g0, reinterpret_cast<const void*>(ti), 8);
            std::memcpy(&g1, reinterpret_cast<const void*>(ti + 8), 8);
            if (g0 != want0 || g1 != want1) continue;
            ++*matched;
            if (n < cap_out) out[n] = id;
            if (n < cap_out) ++n;
        }
    }
    return n;
}

}  // namespace kspawn::scan
