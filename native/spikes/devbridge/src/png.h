// SPDX-License-Identifier: MIT
#pragma once
// A PNG of 8-bit RGBA pixels, uncompressed (zlib with stored deflate blocks: nothing to get wrong, no library). Adapted
// from ksf::png_rgba in native/services/surfaces/cook/icon.cpp, with a constexpr CRC table (no lazy, racy initialization:
// it runs on the plugin's own thread), a bounds check on the size and the pixel count, and no file access (the caller
// writes the bytes). No Windows API here (host tests).
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace kiln::devbridge {

constexpr uint32_t kPngMaxSide = 16384;  // a side this large or smaller; the shot command stays under 4096

namespace png_detail {

constexpr std::array<uint32_t, 256> make_crc_table() {
    std::array<uint32_t, 256> t{};
    for (uint32_t i = 0; i < 256; ++i) {
        uint32_t k = i;
        for (int j = 0; j < 8; ++j) k = (k & 1) ? 0xedb88320u ^ (k >> 1) : k >> 1;
        t[i] = k;
    }
    return t;
}
inline constexpr std::array<uint32_t, 256> kCrcTable = make_crc_table();

inline uint32_t crc32(const uint8_t* p, size_t n) {
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; ++i) c = kCrcTable[(c ^ p[i]) & 0xff] ^ (c >> 8);
    return ~c;
}

inline void be32(std::vector<uint8_t>* b, uint32_t v) {
    for (int i = 3; i >= 0; --i) b->push_back(static_cast<uint8_t>(v >> (i * 8)));
}

inline void chunk(std::vector<uint8_t>* out, const char (&type)[5], const std::vector<uint8_t>& data) {
    be32(out, static_cast<uint32_t>(data.size()));
    const size_t at = out->size();
    out->insert(out->end(), type, type + 4);
    out->insert(out->end(), data.begin(), data.end());
    be32(out, crc32(out->data() + at, data.size() + 4));
}

}  // namespace png_detail

// Adler-32 over `n` bytes, with the modulus taken once per 5552 bytes (the most that cannot overflow 32 bits).
inline void adler_update(uint32_t* a, uint32_t* b, const uint8_t* p, size_t n) {
    while (n) {
        const size_t k = n < 5552 ? n : 5552;
        for (size_t i = 0; i < k; ++i) {
            *a += p[i];
            *b += *a;
        }
        *a %= 65521;
        *b %= 65521;
        p += k;
        n -= k;
    }
}

// `px` holds width x height RGBA pixels, rows top down, `px_bytes` long (must be exactly width * height * 4). The PNG's bytes;
// empty when a side is 0 or over kPngMaxSide, or px is null or has another size. One IDAT chunk, written straight into the
// result (no second copy of the pixels).
inline std::vector<uint8_t> png_rgba(uint32_t width, uint32_t height, const uint8_t* px, size_t px_bytes) {
    using namespace png_detail;
    if (!px || width == 0 || height == 0 || width > kPngMaxSide || height > kPngMaxSide) return {};
    if (px_bytes != size_t{width} * height * 4) return {};
    const size_t row = size_t{width} * 4;
    const size_t raw_size = size_t{height} * (row + 1);  // every row behind a filter byte 0 (none)
    const size_t blocks = (raw_size + 65534) / 65535;
    const size_t z_size = 2 + blocks * 5 + raw_size + 4;  // zlib header, stored blocks, Adler-32
    std::vector<uint8_t> out = {0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a};  // the signature
    out.reserve(8 + 25 + 12 + z_size + 12);
    std::vector<uint8_t> ihdr;
    be32(&ihdr, width);
    be32(&ihdr, height);
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});  // 8 bits, RGBA, deflate, adaptive filtering, no interlace
    chunk(&out, "IHDR", ihdr);

    be32(&out, static_cast<uint32_t>(z_size));
    const size_t crc_from = out.size();
    out.insert(out.end(), {'I', 'D', 'A', 'T', 0x78, 0x01});  // zlib header: deflate, 32 KiB window, fastest
    uint32_t a = 1, b = 0;  // Adler-32 of the raw bytes
    size_t y = 0, col = 0;  // the raw stream's position: row y, byte col of the row's row + 1 bytes
    for (size_t left = raw_size; left;) {
        const size_t n = left < 65535 ? left : 65535;
        const bool last = n == left;
        out.push_back(last ? 1 : 0);  // BFINAL, BTYPE 00 (stored)
        out.push_back(static_cast<uint8_t>(n));
        out.push_back(static_cast<uint8_t>(n >> 8));
        out.push_back(static_cast<uint8_t>(~n));
        out.push_back(static_cast<uint8_t>(~n >> 8));
        for (size_t todo = n; todo;) {
            if (col == 0) {
                const uint8_t filter = 0;
                out.push_back(filter);
                adler_update(&a, &b, &filter, 1);
                col = 1;
                --todo;
                continue;
            }
            const size_t m = todo < row - (col - 1) ? todo : row - (col - 1);
            const uint8_t* from = px + y * row + (col - 1);
            out.insert(out.end(), from, from + m);
            adler_update(&a, &b, from, m);
            col += m;
            todo -= m;
            if (col == row + 1) {
                col = 0;
                ++y;
            }
        }
        left -= n;
    }
    be32(&out, b << 16 | a);
    be32(&out, crc32(out.data() + crc_from, out.size() - crc_from));
    chunk(&out, "IEND", {});
    return out;
}

}  // namespace kiln::devbridge
