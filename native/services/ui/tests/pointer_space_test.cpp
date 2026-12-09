// SPDX-License-Identifier: MIT
// Host test of pointer_space.h: Kiln's pointer while a Kiln screen has the mouse, without a window. Space maps the window's
// client coordinates onto the swapchain (exactly the identity when they are the same or either is unknown; a 150 % DPI
// override's 2560x1440 client area onto a 3840x2160 picture; unequal scales per axis); RawButtons pairs a left or right
// press's raw record with its button message (one press in either order, a late message after a lone record dropped, a
// lone record fed after kRawWaitMs or ahead of a later message, in order). input.cpp applies them in input_replay; the
// window procedure with them runs in window_input/harness.cpp (on Windows: win1).
#include "../pointer_space.h"

#include <cstdio>
#include <functional>

using namespace kui::pointer;

namespace {
int g_fails = 0, g_checks = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    ++g_checks;
    if (!ok) ++g_fails;
}

void space() {
    const Space unknown{};
    check(unknown.identity() && unknown.map_px(1417) == 1417 && unknown.map_y(548.5f) == 548.5f,
          "no client size known: positions as they are");
    const Space no_display{2560, 1440, 0, 0};
    check(no_display.identity() && no_display.map_px(1417) == 1417, "no display size known: positions as they are");
    const Space same{3840, 2160, 3840, 2160};
    check(same.identity() && same.map_px(3839) == 3839 && same.map_py(-5) == -5 && same.map_x(12.25f) == 12.25f,
          "client area = swapchain: exactly the identity (also off the window)");
    const Space dpi150{2560, 1440, 3840, 2160};
    check(!dpi150.identity() && dpi150.map_px(1417) == 2126 && dpi150.map_py(548) == 822,
          "150 %: (1417, 548) of a 2560x1440 client area is (2126, 822) of a 3840x2160 picture (nearest pixel)");
    check(dpi150.map_x(1417) == 2125.5f && dpi150.map_y(548) == 822.0f, "150 %: the unrounded place for float positions");
    check(dpi150.map_px(0) == 0 && dpi150.map_px(2560) == 3840 && dpi150.map_py(1440) == 2160, "150 %: the corners");
    check(dpi150.map_px(-10) == -15, "150 %: a place left of the window stays left of the picture");
    const Space dpi125{3072, 1728, 3840, 2160};
    check(dpi125.map_px(1000) == 1250 && dpi125.map_py(1000) == 1250, "125 %");
    const Space skew{1000, 500, 2000, 2000};
    check(skew.map_px(10) == 20 && skew.map_py(10) == 40, "unequal scales per axis");
    const Space zero_h{2560, 0, 3840, 2160};
    check(zero_h.identity(), "a client area with a zero side counts as unknown");
}

void sizes() {
    const uint64_t s = pack_size(2560, 1440);
    check(size_w(s) == 2560 && size_h(s) == 1440, "the client size packs into one word and back");
    check(size_w(0) == 0 && size_h(0) == 0, "0: no size known");
    check(usable_size(0, 2560, 1440) && usable_size(2, 3840, 2160), "WM_SIZE restored / maximised: kept");
    check(!usable_size(1, 0, 0) && !usable_size(1, 2560, 1440), "WM_SIZE minimised: ignored");
    check(!usable_size(0, 0, 1440) && !usable_size(0, 2560, 0), "a zero side: ignored");
    check(in_client_rect(0, 0, 1280, 800) && in_client_rect(1279, 799, 1280, 800),
          "in_client_rect: bounds [0, w-1] x [0, h-1] accepted");
    check(!in_client_rect(-1, 0, 1280, 800) && !in_client_rect(1280, 0, 1280, 800) &&
              !in_client_rect(0, 800, 1280, 800) && !in_client_rect(0, 0, 0, 800),
          "in_client_rect: outside edges and unknown size rejected");

    // Mode switch reproduction (2560x1440 -> 1280x800): stale client size caused ~0.5x sensitivity and cursor offset
    const Space stale_after_mode_switch{2560, 1440, 1280, 800};
    check(!stale_after_mode_switch.identity() && stale_after_mode_switch.map_px(237) == 119 &&
              stale_after_mode_switch.map_py(321) == 178,
          "mode switch with stale 2560x1440 client size shrinks (237, 321) to (119, 178)");
    const Space refreshed_mode_switch{1280, 800, 1280, 800};
    check(refreshed_mode_switch.identity() && refreshed_mode_switch.map_px(237) == 237 &&
              refreshed_mode_switch.map_py(321) == 321,
          "refreshed 1280x800 client size keeps (237, 321) 1:1 on the swapchain");
}

void raw_motion_gate() {
    const CursorSample unknown{};
    const CursorSample inside_pin{true, true, 640, 400};
    const CursorSample inside_moved{true, true, 650, 405};
    const CursorSample outside{true, false, 1310, 400};

    {
        // Pause bug reproduction: player pauses >250 ms reading a UI, then moves mouse and WM_INPUT arrives 1 frame
        // ahead of WM_MOUSEMOVE. Must wait for WM_MOUSEMOVE rather than injecting unaccelerated raw dx/dy counts.
        RawMotionGate g;
        g.on_legacy_move();
        check(!g.allow_relative({10000, 40, -15, true, true, false, false, false, true, inside_pin}),
              "Windows pause 10s + first WM_INPUT before WM_MOUSEMOVE: raw delta rejected");
        check(!g.allow_relative({10016, 15, -5, true, true, false, false, false, true, inside_moved}),
              "OS cursor moving freely inside client before WM_MOUSEMOVE: raw delta rejected");
        check(!g.allow_relative({10032, 10, 0, true, true, true, false, false, true, inside_moved}),
              "WM_MOUSEMOVE in batch resets stall without feeding raw deltas");
    }
    {
        // Windowed outside-client bug reproduction: OS cursor leaves client rect (border/2nd monitor), WM_MOUSEMOVE
        // stops while WM_INPUT keeps firing over seconds. Must never hijack Kiln's cursor with raw deltas.
        RawMotionGate g;
        g.on_leave_or_nonclient();
        check(!g.allow_relative({1000, 50, 0, true, true, false, false, false, true, unknown}) &&
                  !g.allow_relative({2000, 50, 0, true, true, false, false, false, true, unknown}),
              "after WM_MOUSELEAVE or WM_NCMOUSEMOVE: even 1s+ sustained raw deltas stay blocked");
        g.on_legacy_move();
        check(!g.cursor_outside(), "re-entry WM_MOUSEMOVE clears outside-client state");
    }
    {
        // Live CursorSample catches off-window desktop movement even if WM_MOUSELEAVE was not delivered yet
        RawMotionGate g;
        check(!g.allow_relative({1000, 20, 0, true, true, false, false, false, true, outside}) &&
                  !g.allow_relative({1500, 20, 0, true, true, false, false, false, true, outside}) &&
                  g.cursor_outside(),
              "live OS cursor outside client rect blocks raw deltas immediately");
    }
    {
        // Focus loss blocks and clears fallback state
        RawMotionGate g;
        check(!g.allow_relative({1000, 10, 0, true, true, false, false, false, true, inside_pin}),
              "focus test: first raw packet starts stall without moving");
        check(!g.allow_relative({1300, 10, 0, true, false, false, false, false, true, inside_pin}),
              "unfocused window blocks raw fallback");
        check(!g.allow_relative({1316, 10, 0, true, true, false, false, false, true, inside_pin}),
              "regaining focus restarts stall window instead of firing immediately");
    }
    {
        // Genuine suppressed legacy (Wine/XWayland pointer lock or externally pinned OS cursor): sustained raw motion
        // >= kRawFallbackStallMs spanning >= 2 packets latches fallback ON until a moving WM_MOUSEMOVE resumes.
        RawMotionGate g;
        check(!g.allow_relative({1000, 12, 0, true, true, false, false, true, true, inside_pin}),
              "Wine lock packet 1 starts stall window without jumping");
        check(!g.allow_relative({1120, 12, 0, true, true, false, false, true, true, inside_pin}),
              "Wine lock packet before 250 ms still waits for WM_MOUSEMOVE");
        check(g.allow_relative({1250, 12, 0, true, true, false, false, true, true, inside_pin}) && g.raw_latched(),
              "Wine lock >= 250 ms of unanswered raw motion engages fallback");
        check(g.allow_relative({1251, 5, 0, true, true, false, false, true, true, inside_pin}),
              "latched raw fallback continues moving cleanly on next packet");
        check(!g.allow_relative({1260, 5, 0, true, true, true, false, true, true, inside_pin}) && !g.raw_latched(),
              "returning WM_MOUSEMOVE disengages raw fallback immediately");
    }
    {
        // RIDEV_NOLEGACY explicitly suppresses WM_MOUSEMOVE: raw fallback works at once while focused and inside
        RawMotionGate g;
        check(g.allow_relative({1000, 8, -4, true, true, false, true, false, true, inside_pin}) && g.raw_latched(),
              "RIDEV_NOLEGACY enables raw motion immediately");
        check(!g.allow_relative({1008, 8, -4, true, true, false, true, false, true, outside}),
              "RIDEV_NOLEGACY still ignores motion when live cursor sample is outside client rect");
    }
    {
        // Native Windows unpinned OS cursor moving cleanly (> kPinnedCursorRadiusPx) resets stall and prevents raw hijack
        RawMotionGate g;
        check(!g.allow_relative({1000, 10, 0, true, true, false, false, false, true, {true, true, 100, 100}}),
              "unpinned OS cursor test: initial raw packet starts stall without moving");
        check(!g.allow_relative({1300, 10, 0, true, true, false, false, false, true, {true, true, 150, 100}}) &&
                  !g.raw_latched(),
              "unpinned native Windows OS cursor moving across client rect never latches raw deltas");
    }
    {
        // Once WM_MOUSEMOVE has delivered motion in this capture on native Windows, raw relative fallback stays locked
        // out even if raw counts continue for >250ms against a screen edge with an unmoving OS cursor
        RawMotionGate g;
        g.on_legacy_move();
        check(!g.allow_relative({1000, -40, 0, true, true, false, false, false, true, {true, true, 0, 400}}) &&
                  !g.allow_relative({1500, -40, 0, true, true, false, false, false, true, {true, true, 0, 400}}) &&
                  !g.raw_latched(),
              "native Windows after live WM_MOUSEMOVE: pushing against screen edge never triggers raw fallback");
    }
    {
        // Micro-nudges (< kRawFallbackMinTravel total counts) over >250ms do not latch raw fallback
        RawMotionGate g;
        check(!g.allow_relative({1000, 1, 0, true, true, false, false, false, true, inside_pin}),
              "micro-nudge test: initial 1-count packet does not move");
        check(!g.allow_relative({1400, 1, 0, true, true, false, false, false, true, inside_pin}) &&
                  !g.raw_latched(),
              "tiny <16-count micro-nudges over >250ms do not engage raw fallback");
    }
    {
        // Not capturing, zero deltas, clock wrap/backward timestamp, and absolute raw motion gating
        RawMotionGate g;
        check(!g.allow_relative({1000, 10, 0, false, true, false, true, false, true, inside_pin}),
              "capture off never feeds raw deltas even with RIDEV_NOLEGACY");
        check(!g.allow_relative({1000, 0, 0, true, true, false, true, false, true, inside_pin}) && !g.raw_latched(),
              "zero relative delta ignored without latching RIDEV_NOLEGACY");
        g.reset();
        check(!g.allow_absolute(1000, true, true, false, false, inside_pin) &&
                  !g.allow_absolute(900, true, true, false, false, inside_pin) &&
                  g.allow_absolute(1150, true, true, false, false, inside_pin),
              "allow_absolute restarts safely on backward clock and engages after sustained unanswered input");
        g.reset();
        check(g.allow_absolute(2000, true, true, false, true, inside_pin) &&
                  !g.allow_absolute(2008, true, true, true, true, inside_pin),
              "allow_absolute honors RIDEV_NOLEGACY and yields to batch WM_MOUSEMOVE");
    }
    {
        // A batch that saw WM_MOUSEMOVE and then WM_MOUSELEAVE keeps cursor_outside_ = true even when raw input also
        // saw batch_has_legacy_move = true.
        RawMotionGate g;
        g.on_legacy_move();
        g.on_leave_or_nonclient();
        check(!g.allow_relative({1000, 10, 0, true, true, true, false, true, true, unknown}) && g.cursor_outside(),
              "batch_has_legacy_move after leave does not clear cursor_outside_");
        check(!g.allow_relative({1300, 30, 0, true, true, false, false, true, true, unknown}) && !g.raw_latched(),
              "subsequent raw motion stays blocked while outside client after move+leave batch");
    }
    {
        // When SetCursorPos is not hooked on Windows, sustained pinned OS cursor still permits raw fallback
        RawMotionGate g;
        g.on_legacy_move();
        check(!g.allow_relative({1000, 10, 0, true, true, false, false, false, false, inside_pin}),
              "unhooked SetCursorPos: packet 1 starts stall");
        check(g.allow_relative({1260, 15, 0, true, true, false, false, false, false, inside_pin}) && g.raw_latched(),
              "unhooked SetCursorPos: sustained pinned raw motion engages fallback");
    }
}

using Presses = std::vector<RawButtons::Press>;

void fast_clicks() {
    // Two rapid clicks can share a Windows clock tick. The two sources keep their own order, but their
    // timestamps may straddle a tick: matching the closest transition steals the second click's twin.
    for (int button : {0, 1}) {
        for (bool raw_first : {true, false}) {
            RawButtons r;
            Presses fed;
            int presses = 0;
            auto messages = [&] {
                const uint32_t start = raw_first ? 1035u : 1000u;
                for (uint32_t t : {start, start + 40}) {
                    if (r.message(button, true, t, &fed)) ++presses;
                    r.message(button, false, t + 5, &fed);
                }
            };
            auto records = [&] {
                const uint32_t start = raw_first ? 1000u : 1035u;
                for (uint32_t t : {start, start + 40}) {
                    r.raw(button, true, t, 5000, 10, 10);
                    r.raw(button, false, t + 5, 5000, 10, 10);
                }
            };
            if (raw_first) { records(); messages(); }
            else { messages(); records(); }
            r.due(5100, &fed);
            for (const auto& p : fed) if (p.down) ++presses;
            check(presses == 2 && r.waiting() == 0,
                  raw_first ? "fast double-click, raw records first: exactly two presses"
                            : "fast double-click, messages first: exactly two presses");
        }
    }
}

void click_interleavings() {
    for (int button : {0, 1}) {
        for (int skew : {-35, 0, 35}) for (bool expire_first : {false, true}) {
            int runs = 0, failures = 0;
            std::vector<bool> order;
            std::function<void(int, int)> visit = [&](int nr, int nm) {
                if (nr != 4 || nm != 4) {
                    if (nr < 4) { order.push_back(true); visit(nr + 1, nm); order.pop_back(); }
                    if (nm < 4) { order.push_back(false); visit(nr, nm + 1); order.pop_back(); }
                    return;
                }
                RawButtons r;
                std::vector<bool> fed;
                int ri = 0, mi = 0;
                constexpr uint32_t times[] = {1000, 1005, 1040, 1045};
                auto append = [&](const Presses& presses) { for (const auto& p : presses) fed.push_back(p.down); };
                for (bool raw : order) {
                    if (raw) {
                        r.raw(button, ri % 2 == 0, times[ri], expire_first && ri >= 2 ? 5101 : 5000, 10, 10);
                        if (++ri == 2 && expire_first) {
                            Presses expired;
                            r.due(5100, &expired);
                            append(expired);
                        }
                    } else {
                        Presses before;
                        const bool down = mi % 2 == 0;
                        const bool feed = r.message(button, down, times[mi] + skew, &before);
                        append(before);
                        if (feed) fed.push_back(down);
                        ++mi;
                    }
                }
                Presses due;
                r.due(5300, &due);
                append(due);
                ++runs;
                if (fed != std::vector<bool>{true, false, true, false} || r.waiting()) ++failures;
            };
            visit(0, 0);
            check(runs == 70 && failures == 0, expire_first
                  ? "all 70 double-click interleavings with a raw timeout keep two complete clicks"
                  : "all 70 ordered raw/message double-click interleavings keep two complete clicks");
        }
    }
}

void raw_buttons() {
    {
        RawButtons r;
        Presses before;
        check(r.message(0, true, 1000, &before) && before.empty(), "a message alone is fed at once");
        r.raw(0, true, 1000, 5000, 10, 10);
        Presses due;
        r.due(5000 + kRawWaitMs, &due);
        check(r.waiting() == 0 && due.empty(), "its raw record after it: a twin, never fed");
    }
    {
        RawButtons r;
        r.raw(0, true, 1000, 5000, 10, 10);
        Presses due;
        r.due(5000, &due);
        check(due.empty() && r.waiting() == 1, "a raw record waits for its message");
        Presses before;
        check(r.message(0, true, 1001, &before) && before.empty() && r.waiting() == 0,
              "its message: fed, the record dropped (one press)");
        r.due(5000 + kRawWaitMs, &due);
        check(due.empty(), "nothing left to feed");
    }
    {
        RawButtons r;
        r.raw(0, true, 1000, 5000, 30, 40);
        r.raw(0, false, 1008, 5008, 30, 40);
        Presses due;
        r.due(5000 + kRawWaitMs - 1, &due);
        check(due.empty(), "a lone record waits kRawWaitMs");
        r.due(5008 + kRawWaitMs, &due);
        check(due.size() == 2 && due[0].down && !due[1].down && due[0].button == 0 && due[0].x == 30 && due[0].y == 40 &&
                  due[0].time == 1000,
              "a click whose messages never came: its press and release, in order, at Kiln's pointer then");
        Presses before;
        check(!r.message(0, true, 1002, &before) && !r.message(0, false, 1009, &before) && before.empty(),
              "their messages arriving late anyway: dropped (no second press)");
        check(r.message(0, true, 2000, &before), "a later press's message: fed");
    }
    {
        RawButtons r;
        Presses due, before;
        r.raw(0, true, 1000, 5000, 10, 10);
        r.raw(0, false, 1005, 5000, 10, 10);
        r.due(5100, &due);
        r.raw(0, true, 1040, 5101, 10, 10);
        r.raw(0, false, 1045, 5101, 10, 10);
        int presses = 0;
        for (uint32_t t : {1035u, 1075u}) {
            if (r.message(0, true, t, &before)) ++presses;
            r.message(0, false, t + 5, &before);
        }
        r.due(5300, &due);
        for (const auto& p : due) if (p.down) ++presses;
        for (const auto& p : before) if (p.down) ++presses;
        check(presses == 2 && r.waiting() == 0,
              "a timed-out first click and pending second click: late messages never steal the newer raw twin");
    }
    {
        RawButtons r;
        Presses before, due;
        r.raw(0, true, 1000, 5000, 10, 10);
        r.raw(0, false, 1008, 5008, 10, 10);
        const bool release = r.message(0, false, 1008, &before);
        r.due(5200, &due);
        check(release && before.size() == 1 && before[0].down && due.empty(),
              "a release message without its press message: the waiting raw press goes first, never stuck down later");
        before.clear();
        check(!r.message(0, true, 1000, &before) && before.empty(), "the missing press message arriving late: no duplicate");
    }
    {
        RawButtons r;
        r.raw(1, true, 1000, 5000, 1, 2);  // a lone right press
        Presses before;
        check(r.message(0, true, 1600, &before) && before.size() == 1 && before[0].button == 1 && before[0].down &&
                  r.waiting() == 0,
              "a later message of another press: a lone record before it goes first (in order)");
    }
    {
        RawButtons r;
        Presses before;
        check(r.message(0, true, 1000, &before), "a message");
        r.raw(0, true, 1030, 5000, 0, 0);
        check(r.waiting() == 0, "its record 30 ms later: its twin (Windows' ticks)");
        r.raw(0, true, 1100, 5000, 0, 0);
        check(r.waiting() == 1, "a record 100 ms after a message: another press, waiting");
    }
    {
        RawButtons r;
        r.raw(0, true, 1000, 5000, 0, 0);
        Presses before;
        check(r.message(1, true, 1000, &before) && r.waiting() == 1 && before.empty(),
              "the right button's message is no twin of the left's record");
        check(r.message(0, false, 1000, &before) && r.waiting() == 0 && before.size() == 1 && before[0].down,
              "a message-only release: no twin, but its waiting raw press goes before it");
    }
    {
        RawButtons r;
        const uint32_t t = 0xFFFFFFF0u;
        r.raw(0, true, t, 5000, 0, 0);
        Presses before;
        check(r.message(0, true, t + 0x20u, &before) && r.waiting() == 0, "message times that wrap still pair");
    }
    {
        RawButtons r;
        r.raw(0, true, 1000, 5000, 0, 0);
        r.clear();
        Presses due;
        r.due(9000, &due);
        check(due.empty() && r.waiting() == 0, "clear (a capture's end) forgets what waits");
    }
}
}  // namespace

int main() {
    space();
    sizes();
    raw_motion_gate();
    raw_buttons();
    fast_clicks();
    click_interleavings();
    std::printf("pointer_space_test: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
