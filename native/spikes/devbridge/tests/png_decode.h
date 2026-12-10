// SPDX-License-Identifier: MIT
#pragma once
// A small PNG reader for the tests, written apart from src/png.h (its own bitwise CRC-32, its own Adler-32, its own stored
// block parser) so the writer is checked against something that shares none of its code. It accepts only what the plugin
// writes: 8-bit RGBA, no interlace, one zlib stream of stored blocks, filter 0 in every row. Header-only; no Windows API.
#include <cstdint>
#include <string>
#include <vector>

namespace pngtest {

struct Decoded {
    bool ok = false;
    std::string why;
    uint32_t w = 0, h = 0;
    std::vector<uint8_t> rgba;
    size_t stored_blocks = 0;
    size_t chunks = 0;
};

inline uint32_t crc32_bitwise(const uint8_t* p, size_t n) {
    uint32_t c = 0xffffffffu;
    for (size_t i = 0; i < n; ++i) {
        c ^= p[i];
        for (int k = 0; k < 8; ++k) c = (c & 1) ? (c >> 1) ^ 0xedb88320u : c >> 1;
    }
    return ~c;
}

inline uint32_t rd32(const uint8_t* p) { return uint32_t{p[0]} << 24 | uint32_t{p[1]} << 16 | uint32_t{p[2]} << 8 | p[3]; }

inline Decoded decode(const uint8_t* d, size_t n) {
    Decoded r;
    auto fail = [&](const std::string& why) {
        r.ok = false;
        r.why = why;
        return r;
    };
    static const uint8_t sig[8] = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n'};
    if (n < 8) return fail("shorter than the signature");
    for (int i = 0; i < 8; ++i)
        if (d[i] != sig[i]) return fail("bad signature");
    size_t at = 8;
    std::vector<uint8_t> idat;
    bool have_ihdr = false, have_iend = false;
    std::string order;  // chunk types in file order
    while (at < n) {
        if (have_iend) return fail("bytes after IEND");
        if (n - at < 12) return fail("a chunk is cut short");
        const uint32_t len = rd32(d + at);
        if (len > 0x7fffffffu || n - at - 12 < len) return fail("a chunk's length runs past the end");
        const std::string type(reinterpret_cast<const char*>(d + at + 4), 4);
        if (rd32(d + at + 8 + len) != crc32_bitwise(d + at + 4, len + 4)) return fail("bad CRC in " + type);
        const uint8_t* body = d + at + 8;
        ++r.chunks;
        order += type + " ";
        if (type == "IHDR") {
            if (have_ihdr || r.chunks != 1) return fail("IHDR is not first, or twice");
            if (len != 13) return fail("IHDR is not 13 bytes");
            r.w = rd32(body);
            r.h = rd32(body + 4);
            if (body[8] != 8 || body[9] != 6 || body[10] != 0 || body[11] != 0 || body[12] != 0) return fail("not 8-bit RGBA, plain");
            if (r.w == 0 || r.h == 0) return fail("size 0");
            have_ihdr = true;
        } else if (type == "IDAT") {
            if (!have_ihdr) return fail("IDAT before IHDR");
            idat.insert(idat.end(), body, body + len);
        } else if (type == "IEND") {
            if (len != 0) return fail("IEND has data");
            have_iend = true;
        } else {
            return fail("a chunk this writer never makes: " + type);
        }
        at += 12 + len;
    }
    if (!have_ihdr || !have_iend) return fail("IHDR or IEND missing");
    if (order.find("IDAT") == std::string::npos) return fail("no IDAT");
    // zlib: CMF/FLG, stored blocks, Adler-32
    if (idat.size() < 2 + 5 + 4) return fail("the zlib stream is too short");
    if ((idat[0] & 0x0f) != 8 || ((uint32_t{idat[0]} << 8 | idat[1]) % 31) != 0 || (idat[1] & 0x20)) return fail("bad zlib header");
    size_t z = 2;
    std::vector<uint8_t> raw;
    bool final_block = false;
    while (!final_block) {
        if (idat.size() - z < 5) return fail("a stored block is cut short");
        const uint8_t head = idat[z];
        if ((head & 6) != 0) return fail("a block is not stored");
        final_block = (head & 1) != 0;
        const uint32_t len = idat[z + 1] | uint32_t{idat[z + 2]} << 8;
        const uint32_t nlen = idat[z + 3] | uint32_t{idat[z + 4]} << 8;
        if ((len ^ 0xffffu) != nlen) return fail("a block's NLEN is not the complement of LEN");
        z += 5;
        if (idat.size() - z < len + 4u * final_block) return fail("a block's data runs past the stream");
        raw.insert(raw.end(), idat.begin() + static_cast<std::ptrdiff_t>(z), idat.begin() + static_cast<std::ptrdiff_t>(z + len));
        z += len;
        ++r.stored_blocks;
        if (!final_block && len != 65535) return fail("a block that is not the last is not full");
    }
    if (idat.size() - z != 4) return fail("bytes after the Adler-32");
    uint32_t a = 1, b = 0;
    for (uint8_t x : raw) {
        a = (a + x) % 65521;
        b = (b + a) % 65521;
    }
    if (rd32(&idat[z]) != (b << 16 | a)) return fail("bad Adler-32");
    const size_t row = size_t{r.w} * 4;
    if (raw.size() != size_t{r.h} * (row + 1)) return fail("the data is not height rows of width pixels");
    r.rgba.resize(size_t{r.h} * row);
    for (uint32_t y = 0; y < r.h; ++y) {
        if (raw[size_t{y} * (row + 1)] != 0) return fail("a row has a filter");
        for (size_t i = 0; i < row; ++i) r.rgba[size_t{y} * row + i] = raw[size_t{y} * (row + 1) + 1 + i];
    }
    r.ok = true;
    return r;
}

inline Decoded decode(const std::vector<uint8_t>& v) { return decode(v.data(), v.size()); }
inline Decoded decode(const std::string& s) { return decode(reinterpret_cast<const uint8_t*>(s.data()), s.size()); }

// The picture the fakes and tests paint: every pixel tells where it is, alpha 255.
inline std::vector<uint8_t> pattern(uint32_t w, uint32_t h) {
    std::vector<uint8_t> p(size_t{w} * h * 4);
    for (uint32_t y = 0; y < h; ++y)
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t* o = &p[(size_t{y} * w + x) * 4];
            o[0] = static_cast<uint8_t>(x * 7 + y * 3);
            o[1] = static_cast<uint8_t>(y * 5 + 11);
            o[2] = static_cast<uint8_t>((x ^ y) * 13 + 1);
            o[3] = 255;
        }
    return p;
}

}  // namespace pngtest
