// SPDX-License-Identifier: MIT
// The CmdExecute gate for Kiln's own render commands (upscale.cpp's type 0xF0, faces_depth.cpp's type 0xF1).
//
// The game's command executor runs for every command of a frame (150k to 300k calls a second). Kiln's link there has
// to read each command's type to find its own. The gate lets the link return at once while no Kiln command can be
// waiting.
//
// It is a window of recorded upscaler passes, not a count of commands:
//  - PassRecord moves the clock (once a frame).
//  - A Kiln command written in that pass marks the clock, before the write.
//  - The gate stays open for kWindow recorded passes after the last mark. That is far more than the frames the game
//    holds between recording a pass and executing it, so a written command always finds the gate open.
//
// Nothing counts down and nothing is reset: not a world stop, a failed write, a device loss, or a command the game never
// executes. Only the clock closes the gate, so it never closes early. Left open too long, it costs only the type read it
// saves. While PassRecord does not run at all (no upscaler pass is recorded), the clock stands still and the gate stays
// as it was.
#pragma once
#include <atomic>
#include <cstdint>

namespace kui {

class CmdWindow {
public:
    static constexpr uint64_t kWindow = 64;  // recorded passes a command may wait for the executor (>> frames in flight)

    // PassRecord ran (the render thread, once a frame): the window's clock.
    void recorded() noexcept { rec_.fetch_add(1, std::memory_order_acq_rel); }

    // A Kiln command is about to be written in the current pass. Mark before the write: the executor sees the command
    // through the game's own hand-off, after the mark. The mark only moves forward (two recording threads at once
    // cannot pull it back).
    void emitting() noexcept {
        const uint64_t now = rec_.load(std::memory_order_acquire);
        uint64_t cur = last_.load(std::memory_order_relaxed);
        while (cur < now && !last_.compare_exchange_weak(cur, now, std::memory_order_acq_rel, std::memory_order_relaxed)) {
        }
    }

    // The executor's gate: true while a Kiln command marked within the last kWindow recorded passes may be waiting.
    bool open() const noexcept {
        const uint64_t e = last_.load(std::memory_order_acquire);
        if (e == 0) return false;  // no command was ever written
        const uint64_t rec = rec_.load(std::memory_order_acquire);
        return rec < e || rec - e <= kWindow;
    }

private:
    std::atomic<uint64_t> rec_{1};   // starts at 1, so a mark is never 0
    std::atomic<uint64_t> last_{0};  // rec_ at the last command; 0: none yet
};

}  // namespace kui
