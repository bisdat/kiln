// SPDX-License-Identifier: MIT
#pragma once
// The pure parts of the screenshot command (docs/kiln/devbridge.md "screenshot"): sizes, the box filter, one shot at a
// time, the file names and which old files go. No Windows API and no Kiln call here (host tests); plugin.cpp does the
// capture and the files.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>
#include <algorithm>

namespace kiln::devbridge {

constexpr uint32_t kRenderMaxSide = 4096;     // kiln.render's largest texture side
constexpr uint32_t kShotFrameMs = 5000;       // the capture must be in within this (EMF's budget)
constexpr uint32_t kShotWriteMs = 25000;      // then the picture's work and the file's write within this
constexpr uint32_t kShotBackstopMs = kShotFrameMs + kShotWriteMs;  // the service answers "timeout" at this at the latest
constexpr size_t kShotKeep = 50;              // files kept in devbridge-screens

struct PictureSize {
    uint32_t w = 0, h = 0;
    bool empty() const { return w == 0 || h == 0; }
    bool operator==(const PictureSize& o) const { return w == o.w && h == o.h; }
};

// The texture to ask kiln.render for when the game's picture is w x h: the same size, or the largest one of the same aspect
// that fits kiln.render's limit. {0, 0} for a picture without a size.
inline PictureSize texture_size_for(uint32_t w, uint32_t h) {
    if (w == 0 || h == 0) return {};
    if (w <= kRenderMaxSide && h <= kRenderMaxSide) return {w, h};
    if (w >= h) return {kRenderMaxSide, std::max<uint32_t>(1, static_cast<uint32_t>((uint64_t{h} * kRenderMaxSide + w / 2) / w))};
    return {std::max<uint32_t>(1, static_cast<uint32_t>((uint64_t{w} * kRenderMaxSide + h / 2) / h)), kRenderMaxSide};
}

// The size of the finished picture: a w x h capture limited to max_width (0 = no limit). Never larger than the capture; the
// aspect ratio is kept (the height rounds to the nearest pixel, at least 1).
inline PictureSize scaled_size(uint32_t w, uint32_t h, uint32_t max_width) {
    if (w == 0 || h == 0) return {};
    if (max_width == 0 || w <= max_width) return {w, h};
    return {max_width, std::max<uint32_t>(1, static_cast<uint32_t>((uint64_t{h} * max_width + w / 2) / w))};
}

// A box filter: every output pixel is the rounded mean of the source pixels from floor(x * sw / dw) up to ceil((x + 1) * sw / dw)
// (at least one), in each channel. Exact block means where the sizes divide. dw <= sw and dh <= sh (anything larger is
// limited to the source: it never scales up). `src` is sw x sh RGBA.
inline std::vector<uint8_t> box_downscale(const uint8_t* src, uint32_t sw, uint32_t sh, uint32_t dw, uint32_t dh) {
    if (!src || sw == 0 || sh == 0) return {};
    dw = std::min(dw, sw);
    dh = std::min(dh, sh);
    if (dw == 0 || dh == 0) return {};
    std::vector<uint8_t> out(size_t{dw} * dh * 4);
    for (uint32_t y = 0; y < dh; ++y) {
        const uint64_t y0 = uint64_t{y} * sh / dh;
        const uint64_t y1 = std::min<uint64_t>(sh, std::max<uint64_t>(y0 + 1, (uint64_t{y + 1} * sh + dh - 1) / dh));
        for (uint32_t x = 0; x < dw; ++x) {
            const uint64_t x0 = uint64_t{x} * sw / dw;
            const uint64_t x1 = std::min<uint64_t>(sw, std::max<uint64_t>(x0 + 1, (uint64_t{x + 1} * sw + dw - 1) / dw));
            uint64_t sum[4] = {0, 0, 0, 0};
            for (uint64_t sy = y0; sy < y1; ++sy)
                for (uint64_t sx = x0; sx < x1; ++sx) {
                    const uint8_t* p = src + (sy * sw + sx) * 4;
                    for (int c = 0; c < 4; ++c) sum[c] += p[c];
                }
            const uint64_t n = (y1 - y0) * (x1 - x0);
            uint8_t* o = &out[(size_t{y} * dw + x) * 4];
            for (int c = 0; c < 4; ++c) o[c] = static_cast<uint8_t>((sum[c] + n / 2) / n);
        }
    }
    return out;
}

// One screenshot at a time, whichever client asked. try_begin() is true for one caller until end().
class ShotGate {
public:
    bool try_begin() { return !busy_.exchange(true); }
    void end() { busy_ = false; }
    bool busy() const { return busy_; }

private:
    std::atomic<bool> busy_{false};
};

// ---- file names: shot-YYYYMMDD-HHMMSS-<n>.png (UTC), n = 1, 2, ... ----
struct ShotStamp {
    uint32_t date = 0;  // YYYYMMDD
    uint32_t time = 0;  // HHMMSS
    uint32_t n = 0;
    bool operator<(const ShotStamp& o) const {
        if (date != o.date) return date < o.date;
        if (time != o.time) return time < o.time;
        return n < o.n;
    }
};

inline std::string shot_file_name(const ShotStamp& s) {
    char b[64];
    std::snprintf(b, sizeof b, "shot-%08u-%06u-%u.png", s.date, s.time, s.n);
    return b;
}

// The stamp of a name this plugin wrote (exactly that form, nothing else: no path, no .tmp, no other digits); empty otherwise.
inline std::optional<ShotStamp> parse_shot_name(const std::string& name) {
    auto digits = [&](size_t at, size_t len, uint32_t* out) {
        if (name.size() < at + len) return false;
        uint64_t v = 0;
        for (size_t i = 0; i < len; ++i) {
            if (name[at + i] < '0' || name[at + i] > '9') return false;
            v = v * 10 + static_cast<uint64_t>(name[at + i] - '0');
        }
        *out = static_cast<uint32_t>(v);
        return true;
    };
    ShotStamp s;
    if (name.compare(0, 5, "shot-") != 0 || !digits(5, 8, &s.date) || name.size() < 14 || name[13] != '-' ||
        !digits(14, 6, &s.time) || name.size() < 21 || name[20] != '-')
        return std::nullopt;
    const size_t end = name.size() - 4;
    if (name.size() < 26 || name.compare(end, 4, ".png") != 0) return std::nullopt;  // at least one digit of n
    size_t n_len = end - 21;
    if (n_len == 0 || n_len > 9) return std::nullopt;
    if (!digits(21, n_len, &s.n)) return std::nullopt;
    if (s.n == 0 || (n_len > 1 && name[21] == '0')) return std::nullopt;  // as shot_file_name writes it
    return s;
}

// Of the names in a folder, the ones to delete so that at most `keep` of the files this plugin wrote stay: the oldest by
// stamp. Names not in the exact form are never returned (they are not ours).
inline std::vector<std::string> retention_victims(const std::vector<std::string>& names, size_t keep) {
    std::vector<std::pair<ShotStamp, std::string>> ours;
    for (const auto& n : names)
        if (auto s = parse_shot_name(n)) ours.emplace_back(*s, n);
    std::sort(ours.begin(), ours.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<std::string> out;
    for (size_t i = 0; ours.size() > keep && i < ours.size() - keep; ++i) out.push_back(ours[i].second);
    return out;
}

}  // namespace kiln::devbridge
