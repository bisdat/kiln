// SPDX-License-Identifier: MIT
// kiln.ui: Kiln's pointer while a Kiln screen has the mouse (input.cpp input_replay), the rules without a window. Plain
// logic, no windows.h: host test tests/pointer_space_test.cpp. Since 0.2.0-dev.32.17 (Ugano27: clicks in Kiln's menus
// did not land where the drawn cursor was).
//  - One pointer: Dear ImGui draws Kiln's cursor at io.MousePos and hit-tests a press at io.MousePos, so the pointer
//    Kiln feeds it is both. A button message carries its button only: its own position (lParam, the system cursor) never
//    moves the press away from the drawn cursor.
//  - Space: Kiln draws in the swapchain's pixels (io.DisplaySize) and the window's mouse messages (WM_MOUSEMOVE, a raw
//    absolute record after ScreenToClient, the Win32 backend's position) come in the window's client coordinates. The
//    two are the same on a normal setup; where Windows scales the window (a "System" or "System (Enhanced)" DPI override:
//    a 3840x2160 picture, a 2560x1440 client area at 150 %) a position is mapped onto the swapchain. Exactly the
//    identity when the client area equals the swapchain, or either is unknown.
//  - Raw-only presses: the game registers raw mouse input without RIDEV_NOLEGACY, so a left or right press comes as a
//    WM_INPUT record and as a button message, but a press made while the system cursor is outside the game window (a
//    second monitor; Kiln lifts the game's cursor clip while it has the mouse) reaches the window as its raw record only.
//    RawButtons pairs the two sources with mouse_press.h's Twins (the same button and transition within kTolMs of message
//    time): a message is fed at once; a record waits up to kRawWaitMs (wall time) for its message, and is fed itself only
//    when none came. Either way a physical press reaches Dear ImGui once.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <deque>
#include <vector>

#include "mouse_press.h"

namespace kui::pointer {

// The window's client area (in its mouse messages' coordinates) and Dear ImGui's display (the swapchain's pixels).
struct Space {
    int32_t client_w = 0, client_h = 0;  // 0: not known
    float display_w = 0, display_h = 0;  // 0 or less: not known

    bool identity() const {
        if (client_w <= 0 || client_h <= 0 || !(display_w > 0) || !(display_h > 0)) return true;
        if (!std::isfinite(display_w) || !std::isfinite(display_h)) return true;
        return static_cast<float>(client_w) == display_w && static_cast<float>(client_h) == display_h;
    }
    // A client position on the display; the identity returns it unchanged.
    float map_x(float x) const { return identity() ? x : x * display_w / static_cast<float>(client_w); }
    float map_y(float y) const { return identity() ? y : y * display_h / static_cast<float>(client_h); }
    // The same for a message's whole-pixel position (rounded to the nearest pixel: a WM_MOUSEMOVE's lParam).
    int32_t map_px(int32_t x) const {
        return identity() ? x : static_cast<int32_t>(std::lround(static_cast<double>(x) * display_w / client_w));
    }
    int32_t map_py(int32_t y) const {
        return identity() ? y : static_cast<int32_t>(std::lround(static_cast<double>(y) * display_h / client_h));
    }
};

// The client size as one 64-bit word, for the window thread to publish (WM_SIZE) and the render thread to read.
inline uint64_t pack_size(int32_t w, int32_t h) {
    return (static_cast<uint64_t>(static_cast<uint32_t>(w)) << 32) | static_cast<uint32_t>(h);
}
inline int32_t size_w(uint64_t s) { return static_cast<int32_t>(static_cast<uint32_t>(s >> 32)); }
inline int32_t size_h(uint64_t s) { return static_cast<int32_t>(static_cast<uint32_t>(s)); }
// A WM_SIZE's client size is kept unless the window was minimised (SIZE_MINIMIZED: 0x0) or a side is 0.
inline bool usable_size(uint32_t wm_size_kind, int32_t w, int32_t h) { return wm_size_kind != 1 && w > 0 && h > 0; }
// Whether client coordinates `(x, y)` lie inside a known non-zero client rectangle `[0, client_w) x [0, client_h)`.
inline bool in_client_rect(int32_t x, int32_t y, int32_t client_w, int32_t client_h) {
    return client_w > 0 && client_h > 0 && x >= 0 && y >= 0 && x < client_w && y < client_h;
}

constexpr uint64_t kRawWaitMs = 100;             // how long a raw left/right transition waits for its window message (wall time)
constexpr uint64_t kRawFallbackStallMs = 250;    // sustained unanswered raw motion before raw deltas drive the cursor
constexpr uint32_t kRawFallbackMinPackets = 2;   // avoid firing on a single early WM_INPUT packet after an idle pause
constexpr int32_t kRawFallbackMinTravel = 16;    // ignore tiny sub-pixel micro-nudges across an idle gap
constexpr int32_t kPinnedCursorRadiusPx = 2;     // native Windows raw fallback requires an actually pinned OS cursor when known

struct CursorSample {
    bool known = false;      // true when the window has a real client rect and GetCursorPos+ScreenToClient succeeded
    bool in_client = false;  // true when the sampled cursor position is inside `[0, client_w) x [0, client_h)`
    int32_t x = 0, y = 0;    // client coordinates when `known` is true
};

struct RawGateInput {
    uint64_t now_ms = 0;
    int32_t dx = 0;
    int32_t dy = 0;
    bool capturing = false;
    bool focused = true;
    bool batch_has_legacy_move = false;
    bool rid_no_legacy = false;
    bool under_wine = false;
    bool set_cursor_pos_hooked = true;
    CursorSample cursor{};
};

// Decides when relative WM_INPUT raw deltas may move Kiln's cursor while capturing.
// Prevents unaccelerated raw counts from leaking in after idle pauses (>250 ms between moves), at screen edges, or while
// the OS cursor is outside a windowed client rect, while still supporting RIDEV_NOLEGACY, Wine/XWayland pointer lock,
// or an initially suppressed cursor where WM_MOUSEMOVE genuinely never delivers movement.
class RawMotionGate {
public:
    void reset() {
        cursor_outside_ = false;
        legacy_seen_ = false;
        clear_raw_stall();
    }

    void on_legacy_move() {
        cursor_outside_ = false;
        legacy_seen_ = true;
        clear_raw_stall();
    }

    void on_leave_or_nonclient() {
        cursor_outside_ = true;
        clear_raw_stall();
    }

    void on_focus_lost() { clear_raw_stall(); }

    bool allow_relative(const RawGateInput& in) {
        if (!in.capturing || !in.focused) {
            clear_raw_stall();
            return false;
        }
        if (in.batch_has_legacy_move) {
            legacy_seen_ = true;
            clear_raw_stall();
            return false;
        }
        if (in.cursor.known && !in.cursor.in_client) {
            on_leave_or_nonclient();
            return false;
        }
        if (in.dx == 0 && in.dy == 0) return false;
        if (in.rid_no_legacy) {
            cursor_outside_ = false;
            raw_latched_ = true;
            return true;
        }
        if (cursor_outside_) {
            clear_raw_stall();
            return false;
        }
        // On native Windows once WM_MOUSEMOVE is confirmed alive in this capture and SetCursorPos is hooked,
        // WM_MOUSEMOVE is not suppressed (including at screen edges or after long pauses). Keep native pointer speed.
        if (!in.under_wine && in.set_cursor_pos_hooked && legacy_seen_) {
            clear_raw_stall();
            return false;
        }

        if (!in.under_wine && in.set_cursor_pos_hooked && in.cursor.known && pin_known_ &&
            !near_pin(in.cursor.x, in.cursor.y)) {
            // The Windows OS cursor moved freely inside the client area: legacy input/cursor tracking is alive, never
            // switch to unaccelerated raw hardware counts.
            clear_raw_stall();
            begin_stall(in.now_ms, abs_travel(in.dx, in.dy), in.cursor);
            return false;
        }

        if (raw_latched_) return true;

        const int32_t travel = abs_travel(in.dx, in.dy);
        if (!unanswered_valid_ || in.now_ms < unanswered_start_ms_) {
            begin_stall(in.now_ms, travel, in.cursor);
            return false;
        }
        return advance_stall(in.now_ms, travel);
    }

    bool allow_absolute(uint64_t now_ms, bool capturing, bool focused, bool batch_has_legacy_move,
                        bool rid_no_legacy, const CursorSample& cursor) {
        if (!capturing || !focused) {
            clear_raw_stall();
            return false;
        }
        if (batch_has_legacy_move) {
            legacy_seen_ = true;
            clear_raw_stall();
            return false;
        }
        if (cursor.known && !cursor.in_client) {
            on_leave_or_nonclient();
            return false;
        }
        if (rid_no_legacy) {
            cursor_outside_ = false;
            raw_latched_ = true;
            return true;
        }
        if (cursor_outside_) {
            clear_raw_stall();
            return false;
        }
        if (raw_latched_) return true;
        if (!unanswered_valid_ || now_ms < unanswered_start_ms_) {
            begin_stall(now_ms, kRawFallbackMinTravel, cursor);
            return false;
        }
        return advance_stall(now_ms, kRawFallbackMinTravel);
    }

    bool cursor_outside() const { return cursor_outside_; }
    bool raw_latched() const { return raw_latched_; }
    bool legacy_seen() const { return legacy_seen_; }

private:
    static int32_t abs_travel(int32_t dx, int32_t dy) {
        const int64_t ax = dx < 0 ? -static_cast<int64_t>(dx) : static_cast<int64_t>(dx);
        const int64_t ay = dy < 0 ? -static_cast<int64_t>(dy) : static_cast<int64_t>(dy);
        return static_cast<int32_t>(std::min<int64_t>(ax + ay, 1000000));
    }

    void begin_stall(uint64_t now_ms, int32_t travel, const CursorSample& cursor) {
        unanswered_valid_ = true;
        unanswered_start_ms_ = now_ms;
        unanswered_packets_ = 1;
        unanswered_travel_ = travel;
        if (cursor.known) {
            pin_known_ = true;
            pin_x_ = cursor.x;
            pin_y_ = cursor.y;
        }
    }

    bool advance_stall(uint64_t now_ms, int32_t travel) {
        ++unanswered_packets_;
        if (unanswered_travel_ < kRawFallbackMinTravel)
            unanswered_travel_ += travel;
        if (now_ms - unanswered_start_ms_ < kRawFallbackStallMs ||
            unanswered_packets_ < kRawFallbackMinPackets ||
            unanswered_travel_ < kRawFallbackMinTravel)
            return false;
        raw_latched_ = true;
        return true;
    }

    void clear_raw_stall() {
        unanswered_valid_ = false;
        unanswered_start_ms_ = 0;
        unanswered_packets_ = 0;
        unanswered_travel_ = 0;
        raw_latched_ = false;
        pin_known_ = false;
        pin_x_ = 0;
        pin_y_ = 0;
    }

    bool near_pin(int32_t x, int32_t y) const {
        const int32_t dx = x - pin_x_, dy = y - pin_y_;
        return dx >= -kPinnedCursorRadiusPx && dx <= kPinnedCursorRadiusPx &&
               dy >= -kPinnedCursorRadiusPx && dy <= kPinnedCursorRadiusPx;
    }

    bool cursor_outside_ = false;
    bool legacy_seen_ = false;
    bool unanswered_valid_ = false;
    uint64_t unanswered_start_ms_ = 0;
    uint32_t unanswered_packets_ = 0;
    int32_t unanswered_travel_ = 0;
    bool raw_latched_ = false;
    bool pin_known_ = false;
    int32_t pin_x_ = 0, pin_y_ = 0;
};

// Left (0) and right (1) transitions from raw records and window messages, paired (see the top of this file).
class RawButtons {
public:
    struct Press {
        int button = 0;     // 0 left, 1 right (Dear ImGui's numbers)
        bool down = false;
        float x = -1, y = -1;  // Kiln's pointer when the record came (-1: none)
        uint32_t time = 0;     // the record's message time
    };
    // A window message's transition at message time `time`: true = feed it. Waiting records earlier in source
    // order than its twin (or its release), and records older than kTolMs, go to `before` first, in order.
    bool message(int button, bool down, uint32_t time, std::vector<Press>* before) {
        const uint32_t kind = kind_of(button, down);
        // Fed raw transitions precede every still-pending record. A late message for the first click must
        // consume that lead before looking at a nearby second click waiting in pending_.
        if (twins_.follow(mouse::Source::Message, kind, 0, time, true).matched) return false;
        auto twin = pending_.end();
        for (auto it = pending_.begin(); it != pending_.end(); ++it) {
            if (it->kind == kind && apart(it->time, time) <= mouse::kTolMs) {
                twin = it;  // the oldest eligible transition: do not steal the next fast click's twin
                break;
            }
        }
        if (twin != pending_.end()) {
            // A message's matching release must never overtake its waiting raw-only press. Preserve raw
            // source order even within kTolMs; any late message for a transition fed here follows its twin.
            const size_t earlier = static_cast<size_t>(twin - pending_.begin());
            for (size_t i = 0; i < earlier; ++i) take_front(before);
            pending_.pop_front();  // its record: this message stands for both
            return true;
        }
        if (!down) {
            // The release may have no raw twin at all. A waiting press of this button still precedes it.
            auto press = std::find_if(pending_.begin(), pending_.end(), [button](const Pending& p) {
                return p.button == button && p.down;
            });
            if (press != pending_.end()) {
                const size_t count = static_cast<size_t>(press - pending_.begin()) + 1;
                for (size_t i = 0; i < count; ++i) take_front(before);
            }
        }
        flush_older(time, before);
        if (twins_.follow(mouse::Source::Message, kind, 0, time, true).matched) return false;  // its record was fed already
        twins_.lead(mouse::Source::Message, kind, 0, time, false);
        return true;
    }
    // A raw record's transition at message time `time`, seen at wall time `wall` with Kiln's pointer at (x, y).
    void raw(int button, bool down, uint32_t time, uint64_t wall, float x, float y) {
        const uint32_t kind = kind_of(button, down);
        if (twins_.follow(mouse::Source::Raw, kind, 0, time, true).matched) return;  // its message was fed already
        pending_.push_back({kind, button, down, time, wall, x, y});
    }
    // The records that waited kRawWaitMs for a message: made alone, fed now (in order).
    void due(uint64_t wall, std::vector<Press>* out) {
        while (!pending_.empty() && wall - pending_.front().wall >= kRawWaitMs) take_front(out);
    }
    size_t waiting() const { return pending_.size(); }
    void clear() {
        pending_.clear();
        twins_.clear();
    }

private:
    struct Pending {
        uint32_t kind;
        int button;
        bool down;
        uint32_t time;
        uint64_t wall;
        float x, y;
    };
    static uint32_t kind_of(int button, bool down) { return mouse::button_kind(button == 0 ? 0x01u : 0x02u, down); }
    static uint32_t apart(uint32_t a, uint32_t b) {
        const int32_t d = static_cast<int32_t>(a - b);
        return d < 0 ? static_cast<uint32_t>(-static_cast<int64_t>(d)) : static_cast<uint32_t>(d);
    }
    void take_front(std::vector<Press>* out) {
        const Pending p = pending_.front();
        pending_.pop_front();
        twins_.lead(mouse::Source::Raw, p.kind, 0, p.time, false);  // a message that still comes follows it
        if (out) out->push_back({p.button, p.down, p.x, p.y, p.time});
    }
    // Records more than kTolMs of message time before `time`: no message at or after `time` is their twin.
    void flush_older(uint32_t time, std::vector<Press>* out) {
        while (!pending_.empty() && static_cast<int32_t>(time - pending_.front().time) > static_cast<int32_t>(mouse::kTolMs))
            take_front(out);
    }
    std::deque<Pending> pending_;
    mouse::Twins twins_;
};

}  // namespace kui::pointer
