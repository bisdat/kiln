// SPDX-License-Identifier: MIT
// Pure logic of kiln.ui.playerbars v1 (host-testable, no Windows or game headers): which bar a style is, tick spacing
// overrides per mod owner, tick fraction math, the per-frame staging and the committed snapshots, and the HUD cue queue.
// No allocation on the frame path: the staging and the snapshots are fixed arrays; overrides allocate only when a mod
// sets one (a few entries per bar).
#pragma once
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <utility>
#include <vector>

#include "../../abi/services/kiln_ui_playerbars.h"

namespace kiln::ui::playerbars {

constexpr uint32_t kBars = KILN_UI_PLAYERBAR_COUNT;
constexpr float kMaxSpacing = 1.0e9f;

// Everything from sigdb (ui-player-bars.json); -1 = not resolved.
struct Layout {
    int64_t bundle = -1;  // UiApp's +bundle: the UI bundle the bar styles live in
    int64_t style[kBars] = {-1, -1, -1, -1};  // health, mana, stamina, focus: style offset in the bundle
    int64_t bar_tick = -1;    // the bar's tick fraction (float)
    int64_t bar_values = -1;  // the bar's current/max pair (u32, u32)
    int64_t sys_frame_arg = -1;
    int64_t sys_viewport = -1;
    int64_t sys_ppu = -1;
};

inline bool layout_fits(const Layout& l) {
    auto in = [](int64_t v, int64_t lo, int64_t hi) { return v >= lo && v <= hi; };
    if (!in(l.bundle, 0, 0x1000) || !in(l.bar_tick, 0, 0x400) || !in(l.bar_values, 0, 0x400)) return false;
    if (l.bar_tick >= l.bar_values && l.bar_tick < l.bar_values + 8) return false;  // they must not overlap
    if (!in(l.sys_frame_arg, 1, 4096) || !in(l.sys_viewport, 0, 4096) || !in(l.sys_ppu, 0, 4096)) return false;
    for (uint32_t i = 0; i < kBars; ++i) {
        if (!in(l.style[i], 1, 0x1000000)) return false;
        for (uint32_t j = 0; j < i; ++j)
            if (l.style[i] == l.style[j]) return false;  // four distinct styles, or the bars cannot be told apart
    }
    return true;
}

// The bar a style pointer is (style - bundle), or -1 for any other resource bar the game draws with the same widget.
inline int bar_of_style(const Layout& l, uintptr_t bundle, uintptr_t style) {
    if (!bundle || style < bundle) return -1;
    const uint64_t off = style - bundle;
    for (uint32_t i = 0; i < kBars; ++i)
        if (l.style[i] >= 0 && off == static_cast<uint64_t>(l.style[i])) return static_cast<int>(i);
    return -1;
}

inline bool valid_spacing(float s) { return std::isfinite(s) && s >= 0.0f && s <= kMaxSpacing; }

// The smallest fraction a mod's spacing is drawn with: at most KILN_UI_PLAYERBARS_MAX_TICKS ticks per bar. The widget
// walks the bar in float steps of (width x fraction) until it passes the end (docs/re/game-ui.md, "Ticks"); a step
// below the float spacing of x never advances, so a tiny fraction would loop forever on the UI thread.
constexpr float kMinFraction = 1.0f / static_cast<float>(KILN_UI_PLAYERBARS_MAX_TICKS);

// The widget's tick fraction for `spacing` value units on a bar whose width spans `max` (0 = no ticks, also when the
// spacing is so fine that the bar would get more than KILN_UI_PLAYERBARS_MAX_TICKS ticks).
inline float fraction_for(float spacing, int32_t max) {
    if (!(spacing > 0.0f) || max <= 0 || !std::isfinite(spacing)) return 0.0f;
    const float f = spacing / static_cast<float>(max);
    return std::isfinite(f) && f >= kMinFraction ? f : 0.0f;
}

// The spacing in value units a game fraction draws (0 = no ticks; a garbage fraction reads as none).
inline float spacing_for(float fraction, int32_t max) {
    if (!std::isfinite(fraction) || fraction <= 0.0f || max <= 0) return 0.0f;
    const float s = fraction * static_cast<float>(max);
    return std::isfinite(s) ? s : 0.0f;
}

struct FrameMetrics {
    bool valid = false;
    float vx = 0.0f, vy = 0.0f, ppu = 0.0f;
};
constexpr float kMinPpu = 0.05f;
constexpr float kMaxPpu = 50.0f;

inline bool metrics_ok(float vx, float vy, float vw, float vh, float ppu) {
    return std::isfinite(vx) && std::isfinite(vy) && std::isfinite(vw) && std::isfinite(vh) && vw >= 1.0f &&
           vh >= 1.0f && std::isfinite(ppu) && ppu >= kMinPpu && ppu <= kMaxPpu;
}

// Fills screen_* from canvas_* (and the SCREEN flag) when the frame's metrics are valid; else zeroes them.
inline void to_screen(const FrameMetrics& m, KilnUiPlayerBarSnapshot* s) {
    s->flags &= ~KILN_UI_PLAYERBAR_SNAP_SCREEN;
    s->screen_x = s->screen_y = s->screen_w = s->screen_h = 0.0f;
    if (!m.valid) return;
    s->screen_x = m.vx + s->canvas_x * m.ppu;
    s->screen_y = m.vy + s->canvas_y * m.ppu;
    s->screen_w = s->canvas_w * m.ppu;
    s->screen_h = s->canvas_h * m.ppu;
    s->flags |= KILN_UI_PLAYERBAR_SNAP_SCREEN;
}

inline bool rect_ok(const float r[4]) {
    return std::isfinite(r[0]) && std::isfinite(r[1]) && std::isfinite(r[2]) && std::isfinite(r[3]) && r[2] >= 0.0f &&
           r[3] >= 0.0f;
}

// Tick spacing per bar, per owner; the most recent owner's applies.
class TickOverrides {
public:
    bool set(KilnOwner owner, uint32_t bar, float spacing) {
        if (bar >= kBars || !valid_spacing(spacing)) return false;
        std::lock_guard lk(mu_);
        auto& v = bars_[bar];
        v.erase(std::remove_if(v.begin(), v.end(), [&](const Entry& e) { return e.owner == owner; }), v.end());
        v.push_back({owner, spacing});
        publish_locked(bar);
        return true;
    }
    bool clear(KilnOwner owner, uint32_t bar) {
        if (bar >= kBars) return false;
        std::lock_guard lk(mu_);
        auto& v = bars_[bar];
        v.erase(std::remove_if(v.begin(), v.end(), [&](const Entry& e) { return e.owner == owner; }), v.end());
        publish_locked(bar);
        return true;
    }
    void retire_owner(KilnOwner owner) {
        std::lock_guard lk(mu_);
        for (uint32_t b = 0; b < kBars; ++b) {
            auto& v = bars_[b];
            v.erase(std::remove_if(v.begin(), v.end(), [&](const Entry& e) { return e.owner == owner; }), v.end());
            publish_locked(b);
        }
    }
    // Lock-free read for the frame path: true and *spacing when a mod's spacing applies.
    bool get(uint32_t bar, float* spacing) const {
        if (bar >= kBars) return false;
        const uint64_t packed = active_[bar].load(std::memory_order_acquire);
        if ((packed >> 32) == 0) return false;
        const uint32_t bits = static_cast<uint32_t>(packed);
        float f = 0.0f;
        std::memcpy(&f, &bits, sizeof f);
        if (spacing) *spacing = f;
        return true;
    }
    uint32_t count() const {
        uint32_t n = 0;
        for (uint32_t b = 0; b < kBars; ++b) n += get(b, nullptr) ? 1u : 0u;
        return n;
    }
    void reset() {
        std::lock_guard lk(mu_);
        for (uint32_t b = 0; b < kBars; ++b) {
            bars_[b].clear();
            active_[b].store(0, std::memory_order_release);
        }
    }

private:
    struct Entry {
        KilnOwner owner;
        float spacing;
    };
    void publish_locked(uint32_t bar) {
        const auto& v = bars_[bar];
        if (v.empty()) {
            active_[bar].store(0, std::memory_order_release);
            return;
        }
        uint32_t bits = 0;
        std::memcpy(&bits, &v.back().spacing, sizeof bits);
        active_[bar].store((uint64_t{1} << 32) | bits, std::memory_order_release);
    }
    mutable std::mutex mu_;
    std::array<std::vector<Entry>, kBars> bars_{};
    std::array<std::atomic<uint64_t>, kBars> active_{};
};

// One UI frame's rows (UI thread only) and the committed snapshots (any thread).
struct Staged {
    std::array<KilnUiPlayerBarSnapshot, kBars> rows{};
    uint32_t drawn = 0;  // bit per bar
    void clear() { drawn = 0; }
    void put(const KilnUiPlayerBarSnapshot& row) {
        if (row.bar >= kBars) return;
        rows[row.bar] = row;  // the last draw of the frame wins (the HUD draws each bar once)
        drawn |= 1u << row.bar;
    }
};

class Live {
public:
    Live() { reset(); }
    // Ends a UI frame: drawn bars take the staged row; the others keep their last rectangle and lose VISIBLE.
    void commit(const Staged& st) {
        std::lock_guard lk(mu_);
        ++frame_;
        for (uint32_t b = 0; b < kBars; ++b) {
            if (st.drawn & (1u << b)) {
                rows_[b] = st.rows[b];
                rows_[b].size = sizeof(KilnUiPlayerBarSnapshot);
                rows_[b].bar = b;
                rows_[b].frame = frame_;
                rows_[b].flags |= KILN_UI_PLAYERBAR_SNAP_VISIBLE | KILN_UI_PLAYERBAR_SNAP_SEEN;
            } else {
                rows_[b].flags &= ~KILN_UI_PLAYERBAR_SNAP_VISIBLE;
            }
        }
    }
    void copy(KilnUiPlayerBarSnapshot* out, uint32_t capacity, uint32_t* out_count, uint64_t* out_frame) const {
        std::lock_guard lk(mu_);
        const uint32_t n = (std::min)(capacity, kBars);
        for (uint32_t i = 0; i < n; ++i) out[i] = rows_[i];
        if (out_count) *out_count = n;
        if (out_frame) *out_frame = frame_;
    }
    uint64_t frame() const {
        std::lock_guard lk(mu_);
        return frame_;
    }
    // A client world started or stopped: the bars are another world's (SEEN goes; the frame count stays).
    void clear_world() {
        std::lock_guard lk(mu_);
        for (uint32_t b = 0; b < kBars; ++b) blank(b);
    }
    void reset() {
        std::lock_guard lk(mu_);
        frame_ = 0;
        for (uint32_t b = 0; b < kBars; ++b) blank(b);
    }

private:
    void blank(uint32_t b) {
        rows_[b] = KilnUiPlayerBarSnapshot{};
        rows_[b].size = sizeof(KilnUiPlayerBarSnapshot);
        rows_[b].bar = b;
    }
    mutable std::mutex mu_;
    uint64_t frame_ = 0;
    std::array<KilnUiPlayerBarSnapshot, kBars> rows_{};
};

// The HUD focus-full cue: queued from any thread, posted once on the UI thread while the HUD draws, dropped after
// KILN_UI_PLAYERBARS_CUE_FRAMES frames without a HUD draw.
class CueQueue {
public:
    void request() { frames_left_.store(KILN_UI_PLAYERBARS_CUE_FRAMES, std::memory_order_release); }
    // While the HUD draws a bar: true once per request (the caller posts the cue).
    bool take() { return frames_left_.exchange(0, std::memory_order_acq_rel) != 0; }
    // Each completed UI frame: count the request down (dropped at 0).
    void frame_end() {
        uint32_t v = frames_left_.load(std::memory_order_acquire);
        while (v != 0 && !frames_left_.compare_exchange_weak(v, v - 1, std::memory_order_acq_rel)) {
        }
    }
    bool pending() const { return frames_left_.load(std::memory_order_acquire) != 0; }
    void reset() { frames_left_.store(0, std::memory_order_release); }

private:
    std::atomic<uint32_t> frames_left_{0};
};

}  // namespace kiln::ui::playerbars
