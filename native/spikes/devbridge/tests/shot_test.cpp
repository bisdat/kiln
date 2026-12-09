// SPDX-License-Identifier: MIT
// The screenshot command's pure parts (src/shot.h): the sizes, the box filter, one shot at a time, the file names and
// which old files go.
#include <doctest.h>

#include <algorithm>
#include <string>
#include <vector>

#include "png_decode.h"
#include "shot.h"

using namespace kiln::devbridge;

namespace {
std::vector<uint8_t> px(std::initializer_list<uint8_t> v) { return std::vector<uint8_t>(v); }
}  // namespace

TEST_CASE("shot: the texture asked of kiln.render keeps the picture's aspect and its 4096 limit") {
    CHECK(texture_size_for(1920, 1080) == PictureSize{1920, 1080});
    CHECK(texture_size_for(4096, 4096) == PictureSize{4096, 4096});
    CHECK(texture_size_for(5120, 1440) == PictureSize{4096, 1152});
    CHECK(texture_size_for(3840, 8192) == PictureSize{1920, 4096});
    CHECK(texture_size_for(8192, 1) == PictureSize{4096, 1});   // never 0 a side
    CHECK(texture_size_for(1, 9000) == PictureSize{1, 4096});
    CHECK(texture_size_for(0, 1080).empty());
    CHECK(texture_size_for(1920, 0).empty());
    CHECK(texture_size_for(0, 0).empty());
}

TEST_CASE("shot: max_width limits the width, keeps the aspect and never scales up") {
    CHECK(scaled_size(1920, 1080, 0) == PictureSize{1920, 1080});
    CHECK(scaled_size(1920, 1080, 1920) == PictureSize{1920, 1080});
    CHECK(scaled_size(1920, 1080, 4000) == PictureSize{1920, 1080});
    CHECK(scaled_size(1920, 1080, 960) == PictureSize{960, 540});
    CHECK(scaled_size(1920, 1080, 1280) == PictureSize{1280, 720});
    CHECK(scaled_size(1000, 3, 16) == PictureSize{16, 1});  // the height is at least 1
    CHECK(scaled_size(1001, 1000, 500) == PictureSize{500, 500});
    CHECK(scaled_size(0, 10, 16).empty());
}

TEST_CASE("shot: the box filter averages exactly where the sizes divide") {
    // 4x2 -> 2x1: two 2x2 blocks
    const auto src = px({10, 20, 30, 255, 30, 40, 50, 255, 100, 0, 0, 255, 200, 0, 0, 255,   //
                         50, 60, 70, 255, 70, 80, 90, 255, 100, 0, 0, 255, 100, 0, 0, 255});
    const auto out = box_downscale(src.data(), 4, 2, 2, 1);
    REQUIRE(out.size() == 8);
    CHECK(out == px({40, 50, 60, 255, 125, 0, 0, 255}));  // (10+30+50+70)/4 = 40 ...; (100+200+100+100)/4 = 125
    // 1x1 of everything
    const auto one = box_downscale(src.data(), 4, 2, 1, 1);
    CHECK(one == px({(10 + 30 + 100 + 200 + 50 + 70 + 100 + 100 + 4) / 8, (20 + 40 + 60 + 80 + 4) / 8, (30 + 50 + 70 + 90 + 4) / 8, 255}));
    // rounding: 0,0,0,1 -> mean 0.25 -> 0; 0,1 -> 0.5 -> 1 (round half up)
    const auto r = px({0, 0, 0, 255, 1, 1, 1, 255});
    CHECK(box_downscale(r.data(), 2, 1, 1, 1) == px({1, 1, 1, 255}));
    // a picture of one colour stays that colour whatever the sizes
    std::vector<uint8_t> flat(size_t{37} * 23 * 4);
    for (size_t i = 0; i < flat.size(); i += 4) {
        flat[i] = 200;
        flat[i + 1] = 7;
        flat[i + 2] = 99;
        flat[i + 3] = 255;
    }
    const auto f = box_downscale(flat.data(), 37, 23, 16, 10);
    REQUIRE(f.size() == size_t{16} * 10 * 4);
    for (size_t i = 0; i < f.size(); i += 4) {
        CHECK(f[i] == 200);
        CHECK(f[i + 1] == 7);
        CHECK(f[i + 2] == 99);
        CHECK(f[i + 3] == 255);
    }
}

TEST_CASE("shot: the box filter on a gradient keeps each output pixel inside its source block") {
    const uint32_t sw = 101, sh = 67;  // sizes that divide by nothing
    const auto src = pngtest::pattern(sw, sh);
    const PictureSize d = scaled_size(sw, sh, 33);
    REQUIRE(d.w == 33);
    const auto out = box_downscale(src.data(), sw, sh, d.w, d.h);
    REQUIRE(out.size() == size_t{d.w} * d.h * 4);
    for (uint32_t y = 0; y < d.h; ++y)
        for (uint32_t x = 0; x < d.w; ++x) {
            const uint64_t x0 = uint64_t{x} * sw / d.w, x1 = std::max<uint64_t>(x0 + 1, (uint64_t{x + 1} * sw + d.w - 1) / d.w);
            const uint64_t y0 = uint64_t{y} * sh / d.h, y1 = std::max<uint64_t>(y0 + 1, (uint64_t{y + 1} * sh + d.h - 1) / d.h);
            for (int c = 0; c < 3; ++c) {
                uint8_t lo = 255, hi = 0;
                for (uint64_t sy = y0; sy < y1; ++sy)
                    for (uint64_t sx = x0; sx < x1; ++sx) {
                        lo = std::min(lo, src[(sy * sw + sx) * 4 + static_cast<size_t>(c)]);
                        hi = std::max(hi, src[(sy * sw + sx) * 4 + static_cast<size_t>(c)]);
                    }
                const uint8_t v = out[(size_t{y} * d.w + x) * 4 + static_cast<size_t>(c)];
                CHECK(v >= lo);
                CHECK(v <= hi);
            }
            CHECK(out[(size_t{y} * d.w + x) * 4 + 3] == 255);
        }
}

TEST_CASE("shot: the box filter never makes a picture larger and refuses nothing it cannot read") {
    const auto src = pngtest::pattern(4, 3);
    CHECK(box_downscale(src.data(), 4, 3, 4, 3) == src);       // the same size: the same pixels
    CHECK(box_downscale(src.data(), 4, 3, 9, 9) == src);       // larger asked: the source size
    CHECK(box_downscale(src.data(), 4, 3, 4, 1).size() == 16);
    CHECK(box_downscale(nullptr, 4, 3, 2, 2).empty());
    CHECK(box_downscale(src.data(), 0, 3, 2, 2).empty());
    CHECK(box_downscale(src.data(), 4, 3, 0, 2).empty());
}

TEST_CASE("shot: the gate lets one caller in at a time") {
    ShotGate g;
    CHECK_FALSE(g.busy());
    CHECK(g.try_begin());
    CHECK(g.busy());
    CHECK_FALSE(g.try_begin());
    CHECK_FALSE(g.try_begin());
    g.end();
    CHECK_FALSE(g.busy());
    CHECK(g.try_begin());
}

TEST_CASE("shot: file names carry the UTC time and a number, and read back") {
    CHECK(shot_file_name({20261209, 101530, 1}) == "shot-20261209-101530-1.png");
    CHECK(shot_file_name({20260102, 30405, 12}) == "shot-20260102-030405-12.png");
    for (const ShotStamp s : {ShotStamp{20261209, 101530, 1}, ShotStamp{20260102, 30405, 12}, ShotStamp{19991231, 235959, 999999999}}) {
        const auto back = parse_shot_name(shot_file_name(s));
        REQUIRE(back);
        CHECK(back->date == s.date);
        CHECK(back->time == s.time);
        CHECK(back->n == s.n);
    }
    for (const char* bad : {"", "shot-.png", "shot-20261209-101530-.png", "shot-20261209-101530-0.png", "shot-20261209-101530-01.png",
                            "shot-20261209-101530-1.png.tmp", "shot-20261209-101530-1.PNG", "shot-2026129-101530-1.png",
                            "shot-20261209-10153-1.png", "shot-20261209-101530-1x.png", "xshot-20261209-101530-1.png",
                            "shot-20261209-101530-1000000000.png", "..\\shot-20261209-101530-1.png", "shot-20261209-101530--1.png",
                            "other.png", "shot-20261209-101530-1.png ", "shot-20261209_101530-1.png"})
        CHECK_MESSAGE(!parse_shot_name(bad), bad);
}

TEST_CASE("shot: retention keeps the newest 50 by stamp, in time order and not by name") {
    std::vector<std::string> names;
    for (uint32_t n = 1; n <= 55; ++n) names.push_back(shot_file_name({20260101, 120000, n}));
    names.push_back("notes.txt");
    names.push_back("shot-x.png");
    names.push_back(shot_file_name({20260101, 120000, 3}) + ".tmp");
    const auto v = retention_victims(names, kShotKeep);
    REQUIRE(v.size() == 5);
    for (uint32_t n = 1; n <= 5; ++n) CHECK(v[n - 1] == shot_file_name({20260101, 120000, n}));  // n = 10 is newer than n = 9

    // across days and seconds, and a number that sorts after another only as a number
    std::vector<std::string> mix = {shot_file_name({20261209, 101530, 10}), shot_file_name({20261209, 101530, 9}),
                                    shot_file_name({20261208, 235959, 99}), shot_file_name({20261209, 101531, 1}),
                                    shot_file_name({20251231, 0, 1})};
    const auto m = retention_victims(mix, 2);
    REQUIRE(m.size() == 3);
    CHECK(m[0] == shot_file_name({20251231, 0, 1}));
    CHECK(m[1] == shot_file_name({20261208, 235959, 99}));
    CHECK(m[2] == shot_file_name({20261209, 101530, 9}));

    CHECK(retention_victims(names, 100).empty());
    CHECK(retention_victims({}, 50).empty());
    CHECK(retention_victims({"a.png", "b.png"}, 0).empty());  // not ours: never listed
    CHECK(retention_victims(mix, 0).size() == 5);
}
