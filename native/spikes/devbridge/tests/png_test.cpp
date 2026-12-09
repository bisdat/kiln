// SPDX-License-Identifier: MIT
// The PNG writer (src/png.h), checked by an independent reader (png_decode.h): signature, chunks and their CRCs, the stored
// deflate blocks' lengths and the Adler-32, and the pixels back, for sizes that cross every block boundary.
#include <doctest.h>

#include "png.h"
#include "png_decode.h"

using namespace kiln::devbridge;

namespace {

void round_trip(uint32_t w, uint32_t h, size_t expect_blocks = 0) {
    INFO(w, "x", h);
    const auto px = pngtest::pattern(w, h);
    const auto png = png_rgba(w, h, px.data(), px.size());
    REQUIRE_FALSE(png.empty());
    const auto d = pngtest::decode(png);
    REQUIRE_MESSAGE(d.ok, d.why);
    CHECK(d.w == w);
    CHECK(d.h == h);
    CHECK(d.chunks == 3);  // IHDR, IDAT, IEND
    CHECK(d.rgba == px);
    if (expect_blocks) CHECK(d.stored_blocks == expect_blocks);
}

}  // namespace

TEST_CASE("png: the CRC table is the standard one") {
    // the check value of CRC-32 ("123456789") and the empty string
    const uint8_t s[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK(png_detail::crc32(s, sizeof s) == 0xcbf43926u);
    CHECK(png_detail::crc32(s, 0) == 0u);
    static_assert(png_detail::kCrcTable[1] == 0x77073096u);
    CHECK(pngtest::crc32_bitwise(s, sizeof s) == 0xcbf43926u);
}

TEST_CASE("png: a 1x1 picture, a width that is not a multiple of anything, and a tall thin one") {
    round_trip(1, 1, 1);
    round_trip(7, 5, 1);
    round_trip(13, 3);
    round_trip(1, 300);
    round_trip(251, 2);
}

TEST_CASE("png: rows cross the 65535-byte stored block limit") {
    // raw size = height * (4 * width + 1)
    round_trip(100, 200, 2);   // 80,200 bytes: one full block and a short one
    round_trip(1092, 15, 1);   // 65,535 bytes: exactly one full block, and it is the last
    round_trip(1093, 15, 2);   // 65,595 bytes: a full block and 60 bytes
    round_trip(255, 520, 9);   // 530,920 bytes: eight full blocks and a short one
    round_trip(4, 2000, 0);
}

TEST_CASE("png: the largest picture the plugin makes, in the corners of the pixel bounds") {
    round_trip(4096, 2, 0);
    round_trip(2, 4096, 0);
}

TEST_CASE("png: a wrong size, a missing buffer or a short or long buffer gives nothing") {
    const auto px = pngtest::pattern(4, 4);
    CHECK(png_rgba(4, 4, px.data(), px.size()).size() > 8);
    CHECK(png_rgba(0, 4, px.data(), px.size()).empty());
    CHECK(png_rgba(4, 0, px.data(), px.size()).empty());
    CHECK(png_rgba(4, 4, nullptr, px.size()).empty());
    CHECK(png_rgba(4, 4, px.data(), px.size() - 1).empty());
    CHECK(png_rgba(4, 4, px.data(), px.size() + 4).empty());
    CHECK(png_rgba(4, 3, px.data(), px.size()).empty());
    CHECK(png_rgba(kPngMaxSide + 1, 1, px.data(), (size_t{kPngMaxSide} + 1) * 4).empty());  // bounds first: no read of px
    CHECK(png_rgba(1, kPngMaxSide + 1, px.data(), (size_t{kPngMaxSide} + 1) * 4).empty());
}

TEST_CASE("png: the reader notices damage (so a pass means something)") {
    const auto px = pngtest::pattern(9, 9);
    const auto good = png_rgba(9, 9, px.data(), px.size());
    REQUIRE(pngtest::decode(good).ok);
    for (size_t at : {size_t{3}, size_t{20}, size_t{40}, good.size() - 20, good.size() - 6, good.size() - 1}) {
        auto bad = good;
        bad[at] ^= 0x10;
        CHECK_FALSE(pngtest::decode(bad).ok);
    }
    auto cut = good;
    cut.pop_back();
    CHECK_FALSE(pngtest::decode(cut).ok);
    auto more = good;
    more.push_back(0);
    CHECK_FALSE(pngtest::decode(more).ok);
}
