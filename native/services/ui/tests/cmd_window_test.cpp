// SPDX-License-Identifier: MIT
// The CmdExecute gate for Kiln's render commands (cmd_window.h), on its own:
//  - The window opens at a mark and stays open kWindow recorded passes. It closes by itself, and nothing else closes it.
//  - A world stop between a record and its execute changes nothing (there is no reset).
//  - A command that never executes keeps nothing open.
//  - A recorder and an executor on two threads never see a handed-off command with the gate closed.
// Host only. cmd_window_test.sh also builds it under TSan.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <thread>

#include "../cmd_window.h"

namespace {

int g_fail = 0, g_checks = 0;
void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_fail;
        std::printf("FAIL %s\n", what);
    }
}

constexpr uint64_t kWindow = kui::CmdWindow::kWindow;

void opens_and_closes() {
    kui::CmdWindow w;
    check(!w.open(), "a new window is closed (no command written yet)");
    for (int i = 0; i < 100; ++i) w.recorded();
    check(!w.open(), "recorded passes alone do not open it");
    w.recorded();
    w.emitting();
    check(w.open(), "a mark opens it (before the command is written)");
    for (uint64_t i = 0; i < kWindow; ++i) w.recorded();
    check(w.open(), "still open kWindow recorded passes after the mark");
    w.recorded();
    check(!w.open(), "closed one recorded pass later");
    w.recorded();
    w.emitting();
    check(w.open(), "the next mark opens it again at once");
}

// S1 (1B review): a world stop (or a device going) used to reset a pending-command count between a frame's record and its
// execute, so the executor's gate hid a command already written: the upscale or the depth copy was lost for that frame,
// and with two frames in flight a command recorded after the reset was lost as well. The window has no reset.
void world_stop_between_record_and_execute() {
    kui::CmdWindow w;
    w.recorded();
    w.emitting();  // frame N: a command
    w.recorded();
    w.emitting();  // frame N+1: a command
    // the client world stops here: there is nothing to reset
    w.recorded();  // frame N+2 records without a command
    check(w.open(), "frames N and N+1 execute behind an open gate after a world stop");
    w.recorded();
    w.emitting();  // a command recorded after the stop
    check(w.open(), "a command recorded after the stop finds the gate open");
}

void never_executed_keeps_nothing_open() {
    kui::CmdWindow w;
    w.recorded();
    w.emitting();  // written, then the game drops the frame (never executed)
    for (uint64_t i = 0; i <= kWindow; ++i) w.recorded();
    check(!w.open(), "a command the game never executes does not hold the gate open");
    w.recorded();
    w.emitting();
    check(w.open(), "and the next command is not missed");
}

void lag_inside_the_window() {
    kui::CmdWindow w;
    w.recorded();
    w.emitting();
    bool all = true;
    for (uint64_t lag = 1; lag <= kWindow; ++lag) {
        w.recorded();
        all = all && w.open();
    }
    check(all, "an executor up to kWindow recorded passes behind sees the gate open");
}

// Two threads, as the game's. The recorder records a pass (marking it when the pass writes a command) and hands the
// frame over, at most kInFlight frames ahead of the executor (the game's frames in flight). The executor takes each
// frame and must find the gate open for every frame that carries a command. Long spells without commands (longer than
// the window) close the gate between them, many times.
void recorder_and_executor() {
    constexpr uint64_t kInFlight = 3;
    constexpr uint64_t kFrames = 60000;
    auto has_cmd = [](uint64_t f) { return (f / 500) % 3 != 2; };  // 500 passes on, 500 on, 500 without a command
    kui::CmdWindow w;
    std::atomic<uint64_t> recorded{0}, taken{0};
    std::atomic<uint32_t> closed{0}, commands{0}, gate_closings{0};
    std::thread exec([&] {
        uint64_t mine = 0;
        while (mine < kFrames) {
            if (mine < recorded.load(std::memory_order_acquire)) {
                if (has_cmd(mine)) {
                    commands.fetch_add(1, std::memory_order_relaxed);
                    if (!w.open()) closed.fetch_add(1, std::memory_order_relaxed);
                }
                taken.store(++mine, std::memory_order_release);
                continue;
            }
            std::this_thread::yield();
        }
    });
    bool was_open = false;
    for (uint64_t f = 0; f < kFrames; ++f) {
        while (f - taken.load(std::memory_order_acquire) >= kInFlight) std::this_thread::yield();
        w.recorded();
        if (has_cmd(f)) w.emitting();
        const bool open_now = w.open();
        if (was_open && !open_now) gate_closings.fetch_add(1, std::memory_order_relaxed);
        was_open = open_now;
        recorded.store(f + 1, std::memory_order_release);
    }
    exec.join();
    check(taken.load() == kFrames, "the executor took every frame");
    check(commands.load() > 0 && closed.load() == 0, "no command found the gate closed (two threads, frames in flight)");
    check(gate_closings.load() > 10, "the gate closed in the spells without commands");
}

// Two recording threads at once (not the game's case, but nothing stops it): the mark only moves forward.
void two_recorders() {
    kui::CmdWindow w;
    std::thread a([&] {
        for (int i = 0; i < 20000; ++i) {
            w.recorded();
            w.emitting();
        }
    });
    std::thread b([&] {
        for (int i = 0; i < 20000; ++i) {
            w.recorded();
            w.emitting();
        }
    });
    a.join();
    b.join();
    check(w.open(), "open after both recorders' last marks");
    for (uint64_t i = 0; i < kWindow; ++i) w.recorded();
    check(w.open(), "the last mark is the latest pass (no mark went back)");
    w.recorded();
    check(!w.open(), "and the window closes on time after it");
}

}  // namespace

int main() {
    opens_and_closes();
    world_stop_between_record_and_execute();
    never_executed_keeps_nothing_open();
    lag_inside_the_window();
    recorder_and_executor();
    two_recorders();
    std::printf("cmd_window: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
