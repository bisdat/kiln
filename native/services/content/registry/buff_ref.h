// SPDX-License-Identifier: MIT
// kiln.content registry: the 16 bytes of a reference to a buff Kiln knows only by its 32-bit id (debuff-perkhits, 32.37).
// The game keeps no GUID of a buff: a BuffType record holds its buffTypeId, the FNV-1a of the GUID its designers gave it, and every
// reader of a BuffTypeReference (applyBuff, getBuffType) hashes the reference's 16 bytes and looks the id up. So any 16 bytes with
// that FNV-1a name the buff exactly. These are the same bytes Kiln.Abilities' managed Buffs.GuidWithId makes for an id (a fixed
// prefix of 12 bytes with a salt, the last four found by meeting in the middle: each FNV-1a step can be undone), so a server, its
// clients and Kiln's managed code write one reference for one buff.
#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>

namespace kc::registry::buffref {

inline uint32_t fnv(const uint8_t* p, size_t n) {
    uint32_t h = 0x811c9dc5u;
    for (size_t i = 0; i < n; ++i) h = (h ^ p[i]) * 0x01000193u;
    return h;
}

// 16 bytes whose FNV-1a is `id` (false only if no salt finds them: not seen for any id).
inline bool bytes_with_fnv_uncached(uint32_t id, uint8_t out[16]) {
    constexpr uint32_t kPrime = 0x01000193u, kInverse = 0x359c449bu;  // kPrime * kInverse == 1 (mod 2^32)
    std::unordered_map<uint32_t, uint16_t> forward;
    forward.reserve(65536 * 2);
    for (unsigned salt = 0; salt < 255; ++salt) {
        uint8_t b[16] = {};
        for (int i = 0; i < 12; ++i) b[i] = static_cast<uint8_t>(0x4b + i * 7 + salt);
        uint32_t a = 0x811c9dc5u;
        for (int i = 0; i < 12; ++i) a = (a ^ b[i]) * kPrime;
        forward.clear();
        for (uint32_t x = 0; x < 65536; ++x) forward[(((a ^ (x & 0xff)) * kPrime) ^ (x >> 8)) * kPrime] = static_cast<uint16_t>(x);
        for (uint32_t y = 0; y < 65536; ++y) {
            const uint32_t back = (((id * kInverse) ^ (y >> 8)) * kInverse) ^ (y & 0xff);
            const auto f = forward.find(back);
            if (f == forward.end()) continue;
            b[12] = static_cast<uint8_t>(f->second), b[13] = static_cast<uint8_t>(f->second >> 8);
            b[14] = static_cast<uint8_t>(y), b[15] = static_cast<uint8_t>(y >> 8);
            if (fnv(b, 16) != id) continue;
            std::memcpy(out, b, 16);
            return true;
        }
    }
    return false;
}

// The same, made once per id for the process.
inline bool bytes_with_fnv(uint32_t id, uint8_t out[16]) {
    struct Cache {
        std::mutex mu;
        std::unordered_map<uint32_t, std::array<uint8_t, 16>> bytes;
    };
    static Cache* cache = new Cache;  // never destroyed: a reference may be made during process exit
    {
        std::lock_guard lock(cache->mu);
        if (const auto it = cache->bytes.find(id); it != cache->bytes.end()) return std::memcpy(out, it->second.data(), 16), true;
    }
    uint8_t b[16];
    if (!bytes_with_fnv_uncached(id, b)) return false;
    std::array<uint8_t, 16> a;
    std::memcpy(a.data(), b, 16);
    std::lock_guard lock(cache->mu);
    cache->bytes.emplace(id, a);
    std::memcpy(out, b, 16);
    return true;
}

}  // namespace kc::registry::buffref
