// SPDX-License-Identifier: MIT
// Host tests of handler-exclusive accounting and the additive slowHooks field. No Windows code executes here.
#include <cmath>
#include <cstdio>
#include <fstream>
#include <new>
#include <sstream>
#include <thread>
#include <vector>

#include "services/kiln_hooks.h"
#include "../src/services/hooks_timing.h"
#include "../src/tick_stats.h"

namespace {
int checks = 0, failures = 0;
void check(bool ok, const char* what) {
    ++checks;
    if (!ok) { ++failures; std::printf("FAIL: %s\n", what); }
}
struct Clock {
    static inline thread_local uint64_t ticks = 0;
    static inline thread_local uint64_t reads = 0;
    static uint64_t now() {
        ++reads;
        return ticks;
    }
};
using namespace kiln::hooks::timing;
using Handler = Scope<Clock>;
using Original = Pause<Clock>;
using HandlerPause = Original;
// Only preparation failure and the Windows call adapter are faked. The try/catch is extracted from typed dispatch.
struct Preparation {
    void prepare(void*, uint32_t) { throw std::bad_alloc(); }
};
struct PreparationLink {
    uint32_t sret_size = 128, arg_count = 0;
    void* cont = nullptr;
};
unsigned forwarded = 0;
void kiln_hk_call_frame(void*, KilnCallFrame* frame, uint32_t) {
    ++forwarded;
    Clock::ticks += 1000;  // the original must not be charged to an enclosing handler
    frame->rax = 42;
}
void failed_preparation(KilnCallFrame* frame, PreparationLink* link) {
    Preparation st;
#include "hooks_timing_prepare.g.h"
}
void dispatch(Counter& counter, uint64_t ticks) {
    Handler handler(counter);
    Clock::ticks += ticks;
}
std::string read(const char* path) {
    std::ifstream f(path);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}
std::string body(const std::string& src, const char* name) {
    const auto a = src.find(name), b = a == std::string::npos ? a : src.find("\n}\n", a);
    return a == std::string::npos || b == std::string::npos ? "" : src.substr(a, b - a);
}
}

int main(int argc, char** argv) {
    Counter a, b;
    {
        Handler handler(a);
        Clock::ticks += 10;
        {
            Original continuation;
            Clock::ticks += 1000; // the game's code is not handler time
            dispatch(b, 20);     // another link in the continuation still counts its own handler
            Clock::ticks += 1000;
        }
        Clock::ticks += 30;
        dispatch(b, 40); // a nested hook called directly by a handler is also exclusive
        Clock::ticks += 50;
    }
    check(a.read().ticks == 90 && a.read().calls == 1, "handler excludes original, continuation and nested handlers");
    check(b.read().ticks == 60 && b.read().calls == 2, "nested handlers count once, independently of their caller");
    {
        Handler handler(a);
        Clock::ticks += 5;
        try {
            Original continuation;
            Clock::ticks += 500;
            throw 1;
        } catch (int) {}
        Clock::ticks += 5;
    }
    check(a.read().ticks == 100 && a.read().calls == 2, "continuation unwind resumes handler accounting");
    dispatch(b, 7);
    check(b.read().ticks == 67 && b.read().calls == 3, "handler exit restores the thread-local accounting stack");
    {
        Original outside; // automatic typed forwarding happens after its handler scope has ended
        Clock::ticks += 100;
        dispatch(b, 0);
    }
    check(b.read().ticks == 67 && b.read().calls == 4, "forwarding outside a handler is harmless, zero-time calls still count");
    {
        Handler handler(a);
        Clock::ticks += 3;
        { Original first; Original nested; Clock::ticks += 1000; }
        Clock::ticks += 4;
        { Original second; Clock::ticks += 1000; }
        Clock::ticks += 5;
    }
    check(a.read().ticks == 112 && a.read().calls == 3, "nested and repeated continuations resume only the paused handler");
    try {
        Handler fault(a);
        Clock::ticks += 8;
        throw 1;
    } catch (int) {}
    dispatch(a, 10);
    check(a.read().ticks == 130 && a.read().calls == 5, "a handler unwind accounts its work and restores TLS for the next dispatch");

    Counter enclosing;
    KilnCallFrame failed_frame{};
    PreparationLink failed_link;
    {
        Handler handler(enclosing);
        Clock::ticks += 4;
        failed_preparation(&failed_frame, &failed_link);
        Clock::ticks += 6;
    }
    check(forwarded == 1 && failed_frame.rax == 42, "typed preparation failure still forwards once and preserves the original result");
    check(enclosing.read().ticks == 10 && enclosing.read().calls == 1,
          "typed preparation failure excludes fallback original time from an enclosing handler");
    const Counts before_fallback = enclosing.read();
    failed_preparation(&failed_frame, &failed_link);  // also safe without an enclosing handler
    dispatch(enclosing, 7);
    check(forwarded == 2 && enclosing.read().ticks == before_fallback.ticks + 7 &&
          enclosing.read().calls == before_fallback.calls + 1,
          "typed preparation fallback restores TLS for subsequent calls");

    Counter concurrent;
    auto work = [&] { for (int i = 0; i < 10000; ++i) dispatch(concurrent, 3); };
    std::vector<std::thread> workers;  // more threads than Counter::kShards: shards shared and not, read() sums them all
    for (size_t i = 0; i < Counter::kShards + 4; ++i) workers.emplace_back(work);
    for (auto& w : workers) w.join();
    const uint64_t n = Counter::kShards + 4;
    check(concurrent.read().ticks == n * 30000 && concurrent.read().calls == n * 10000,
          "relaxed counters retain concurrent handler totals (sharded by thread)");

    // Adaptive 1-in-32 sampling, exact cold/slow timing, spike revert, null-counter no-op, and Pause skip.
    {
        // Null counter: zero clock reads, Pause also skipped.
        Clock::reads = 0;
        {
            Handler no_counter(nullptr);
            Clock::ticks += 50;
            Original p;
            Clock::ticks += 50;
        }
        check(Clock::reads == 0, "null counter scope and nested pause read clock 0 times");

        // Exact for first 64 calls, then adaptive 1-in-32 for fast (< 2000 ticks) micro-handlers.
        Counter fast;
        Clock::reads = 0;
        for (int i = 0; i < 64; ++i) dispatch(fast, 100);
        check(Clock::reads == 128 && fast.read().calls == 64 && fast.read().ticks == 6400 && fast.max_ticks() == 100,
              "first 64 calls are 100% exact (2 clock reads per call)");

        Clock::reads = 0;
        for (int i = 0; i < 320; ++i) {
            Handler h(fast);
            Clock::ticks += 40;
            {
                Original p;  // unsampled calls skip Pause clock reads too
                Clock::ticks += 1000;
            }
            Clock::ticks += 60;
        }
        // 320 calls = 10 sampled calls (4 clock reads each: Scope start/end + Pause start/end) + 310 unsampled (0 reads)
        check(Clock::reads == 40, "adaptive 1-in-32 sampling skips clock reads on 31 of 32 calls (including Pause)");
        check(fast.read().calls == 384 && fast.read().ticks == 38400 && fast.max_ticks() == 100,
              "adaptive 1-in-32 preserves exact calls, accurate ticks, and accurate max_ticks");

        // Spike > 200,000 ticks on next sampled call (call #384, 384 & 31 == 0): immediately reverts to 1-in-1 exact!
        Clock::reads = 0;
        dispatch(fast, 250000);
        check(Clock::reads == 2 && fast.read().calls == 385 && fast.read().ticks == 38400 + 250000 &&
                  fast.max_ticks() == 250000,
              "spike > 200,000 ticks is counted exact (not multiplied) and updates max_ticks");
        Clock::reads = 0;
        for (int i = 0; i < 10; ++i) dispatch(fast, 500);
        check(Clock::reads == 20 && fast.read().calls == 395 && fast.read().ticks == 38400 + 250000 + 5000,
              "spike immediately drops back to 1-in-1 exact timing");

        // Slow handler (>= 2000 ticks) stays 1-in-1 exact forever.
        Counter slow;
        Clock::reads = 0;
        for (int i = 0; i < 128; ++i) dispatch(slow, 3000);
        check(Clock::reads == 256 && slow.read().calls == 128 && slow.read().ticks == 128 * 3000 &&
                  slow.max_ticks() == 3000,
              "slow handler (>= 2000 ticks) stays 100% exact");

        // Varying non-constant durations in [50, 250] ticks: adaptive 1-in-32 stays unbiased within 3% of exact total.
        Counter varied;
        Clock::reads = 0;
        uint64_t exact_sum = 0;
        uint64_t rng = 0x9E3779B97F4A7C15ull;
        constexpr uint64_t kVariedCalls = 64 + 32000;
        for (uint64_t i = 0; i < kVariedCalls; ++i) {
            rng ^= rng >> 12;
            rng ^= rng << 25;
            rng ^= rng >> 27;
            const uint64_t dur = 50 + ((rng * 0x2545F4914F6CDD1Dull) % 201);
            exact_sum += dur;
            dispatch(varied, dur);
        }
        const Counts vr = varied.read();
        const double rel_err = std::fabs(static_cast<double>(vr.ticks) - static_cast<double>(exact_sum)) /
                               static_cast<double>(exact_sum);
        check(vr.calls == kVariedCalls && Clock::reads == (64 + 1000) * 2 && rel_err < 0.03,
              "varying durations under 1-in-32 sampling yield unbiased scaled totals (<3% error) and exact calls");

        // 16-thread concurrent adaptive sampling stress (single-writer slots + reader polling concurrently).
        Counter mt;
        std::atomic<bool> stop_reader{false};
        uint64_t reader_max_calls = 0;
        std::thread reader([&] {
            while (!stop_reader.load(std::memory_order_acquire)) {
                const Counts c = mt.read();
                if (c.calls > reader_max_calls) reader_max_calls = c.calls;
            }
        });
        std::vector<std::thread> mt_workers;
        for (int t = 0; t < 16; ++t) {
            mt_workers.emplace_back([&] {
                for (int i = 0; i < 4096; ++i) dispatch(mt, 12);
            });
        }
        for (auto& w : mt_workers) w.join();
        stop_reader.store(true, std::memory_order_release);
        reader.join();
        check(mt.read().calls == 16ull * 4096ull && mt.read().ticks == 16ull * 4096ull * 12ull && mt.max_ticks() == 12,
              "16-thread concurrent adaptive timing is exact and race-free");
    }

    // A sampled call of kFastTicks or more is booked once and turns exact timing back on: never carried forward x31.
    {
        Counter m;
        for (int i = 0; i < 64; ++i) dispatch(m, 100);  // warm-up: sampling engages on the 64th fast call
        Clock::reads = 0;
        dispatch(m, 150000);  // call #64 (64 & 31 == 0): sampled, measured, a moderate stall below the old spike limit
        for (int i = 0; i < 31; ++i) dispatch(m, 100);
        check(Clock::reads == 64 && m.read().calls == 96 && m.read().ticks == 64 * 100 + 150000 + 31 * 100,
              "a sampled moderate stall is counted once and the next calls are exact (no 31 x 150000 carried forward)");
    }

    // force_exact(): after a slow step every call is measured, so an otherwise unsampled stall is attributed.
    {
        Counter f;
        for (int i = 0; i < 65; ++i) dispatch(f, 100);  // 64 warm-up calls + call #64 sampled: still a fast handler
        Clock::reads = 0;
        dispatch(f, 100);  // call #65: unsampled
        check(Clock::reads == 0 && f.read().ticks == 66 * 100, "an unsampled call books the estimate, no clock read");
        force_exact(2);
        check(exact_forced(), "force_exact arms the exact window");
        Clock::reads = 0;
        dispatch(f, 5000000);  // call #66: would be unsampled; the window measures it
        check(Clock::reads == 2 && f.read().calls == 67 && f.read().ticks == 66 * 100 + 5000000 &&
                  f.max_ticks() == 5000000,
              "inside the exact window an otherwise unsampled stall is measured and attributed");
        force_exact(1);  // arming never shortens the window
        step_done();
        check(exact_forced(), "the window lasts the steps it was armed for");
        step_done();
        check(!exact_forced(), "the window closes after its steps");
        step_done();  // never wraps below zero
        check(!exact_forced(), "step_done on a closed window is a no-op");
    }

    // read() / max_ticks() walk only the slots the counter has written (touched), not the pool's high water.
    {
        Counter t;
        t.record(5, 700);
        t.record(5, 300);
        check(t.touched.load() == (uint64_t{1} << 5), "the first write to a slot marks it touched");
        t.slots[9].ticks.store(123456);  // a slot never written through record(): not part of the counter
        t.slots[9].calls.store(77);
        t.slots[9].max_ticks.store(999999);
        check(t.read().calls == 2 && t.read().ticks == 1000 && t.max_ticks() == 700,
              "read() and max_ticks() sum and scan only touched slots");
        t.add_overflow(50);
        check(t.read().calls == 3 && t.read().ticks == 1050, "the overflow slot is always included");
    }

    Counter counters[9];
    auto load = [&](size_t i) { return counters[i].read(); };
    Snapshot start, client;
    snapshot(start, 8, load);
    const auto* storage = start.data();
    snapshot(start, 8, load);
    check(start.data() == storage, "an unchanged counter list reuses the snapshot storage");
    dispatch(counters[0], 100); // outside the client step, inside the server step
    snapshot(client, 8, load);
    // Two links on target 0 share mod a; a third link belongs to mod b. Other targets rank individually.
    dispatch(counters[0], 100);
    dispatch(counters[0], 200);
    dispatch(counters[1], 300);
    dispatch(counters[2], 400);
    dispatch(counters[3], 900);
    dispatch(counters[4], 800);
    dispatch(counters[5], 700);
    dispatch(counters[6], 600);
    dispatch(counters[7], 500);
    dispatch(counters[8], 10); // a link installed after the step began
    unsigned descriptions = 0;
    auto describe = [&](size_t i) {
        ++descriptions;
        return Identity{static_cast<uint32_t>(i < 3 ? 0 : i - 2), i < 3 ? "hook\"zero" : "hook" + std::to_string(i - 2),
                        i < 2 ? "mod-a" : "mod\\b"};
    };
    check(slow_hooks(16, start, 9, load, describe, 0.01).empty(), "16 ms normal 60 fps step has no slowHooks");
    check(slow_hooks(24.9f, start, 9, load, describe, 0.01).empty(), "24.9 ms step has no slowHooks");
    check(slow_hooks(25, start, 9, load, describe, 0.01).empty(), "exactly 25 ms step has no slowHooks");
    check(descriptions == 0, "fast steps do not look up names or sort hooks");
    // Real-world case: HTR's 16-base minute peaked at 49.0 ms (and 35 ms hitches) now produce slowHooks.
    auto hooks = slow_hooks(49.0f, start, 9, load, describe, 0.01);
    check(hooks.size() == 5, "49.0 ms slow step retains top five targets");
    check(hooks[0].hook == "hook\"zero" && hooks[1].hook == "hook1" && hooks[4].hook == "hook4",
          "targets ranked by total exclusive handler time, not per-link rank");
    check(hooks[0].handler_ms == 11 && hooks[0].calls == 5, "target milliseconds and calls sum across links");
    check(hooks[0].mods.size() == 2 && hooks[0].mods[0].id == "mod-a" && hooks[0].mods[0].ms == 7 &&
          hooks[0].mods[1].id == "mod\\b" && hooks[0].mods[1].ms == 4, "mod split merges links with the same mod id");
    auto hitch35 = slow_hooks(35.0f, start, 9, load, describe, 0.01);
    check(hitch35.size() == 5 && hitch35[0].hook == "hook\"zero", "35 ms hitch is captured by lowered threshold");
    auto client_hooks = slow_hooks(35.0f, client, 9, load, describe, 0.01);
    check(client_hooks[0].handler_ms == 10 && client_hooks[0].calls == 4, "world snapshots have independent step baselines");
    dispatch(counters[8], 2000);
    auto added = slow_hooks(25.01f, start, 9, load, describe, 0.01);
    check(added[0].hook == "hook6" && std::fabs(added[0].handler_ms - 20.1) < 1e-9 && added[0].calls == 2,
          "new links start at zero, including calls made in their install step");
    // Per-minute window_hooks: accumulates totals across ALL targets (even beyond kWindowTopHooks) and keeps top 8.
    {
        Counter minute_counters[12];
        auto mload = [&](size_t i) { return minute_counters[i].read(); };
        Snapshot mstart;
        snapshot(mstart, 11, mload);
        // 10 distinct targets (counters[0] and counters[1] share target 0 across two mods), plus target 10 installed mid-minute.
        dispatch(minute_counters[0], 1200);
        dispatch(minute_counters[1], 800);
        for (size_t i = 2; i < 11; ++i) dispatch(minute_counters[i], static_cast<uint64_t>((12 - i) * 100));
        dispatch(minute_counters[11], 50);  // smallest target, installed mid-minute
        auto mdesc = [](size_t i) {
            if (i < 2) return Identity{0, "hot\"hook", i == 0 ? "mod-a" : "mod-b"};
            return Identity{static_cast<uint32_t>(i - 1), "min-hook-" + std::to_string(i - 1), "mod-c"};
        };
        const auto wh = window_hooks(mstart, 12, mload, mdesc, 0.01);
        check(!wh.empty() && wh.top.size() == kWindowTopHooks, "per-minute window_hooks retains top 8 targets");
        // Sum of all ticks: 1200+800 + (1000+900+800+700+600+500+400+300+200) + 50 = 2000 + 5400 + 50 = 7450 -> 74.50 ms, 12 calls.
        check(std::fabs(wh.total_ms - 74.5) < 1e-9 && wh.calls == 12,
              "per-minute window_hooks totalMs and calls sum ALL targets including those outside top 8");
        check(wh.top[0].hook == "hot\"hook" && std::fabs(wh.top[0].handler_ms - 20.0) < 1e-9 && wh.top[0].calls == 2 &&
                  wh.top[0].mods.size() == 2 && wh.top[0].mods[0].id == "mod-a" && wh.top[0].mods[1].id == "mod-b",
              "per-minute top[0] merges target links and mod splits");
        check(wh.top[7].hook == "min-hook-7" && std::fabs(wh.top[7].handler_ms - 4.0) < 1e-9,
              "per-minute top[7] is the 8th heaviest target");
        Snapshot after;
        snapshot(after, 12, mload);
        check(window_hooks(after, 12, mload, mdesc, 0.01).empty(), "no traffic in a minute produces empty window_hooks");
        check(window_hooks(mstart, 12, mload, mdesc, 0).empty(), "unavailable clock calibration produces empty window_hooks");
    }
    snapshot(start, 9, load);
    check(slow_hooks(49, start, 9, load, describe, 0.01).empty(), "no traffic since step start does not repeat old totals");
    auto unavailable = slow_hooks(49, client, 9, load, describe, 0);
    check(unavailable.empty(), "unavailable clock calibration never reports bogus milliseconds");
    const auto tied = slow_hooks(49, Snapshot{}, 2, [](size_t) { return Counts{10, 1}; },
        [](size_t i) { return Identity{static_cast<uint32_t>(i), "same-symbol", "kiln"}; }, 1);
    check(tied.size() == 2 && tied[0].calls == 1 && tied[1].calls == 1,
          "two distinct sites sharing a symbol remain separate targets");

    using namespace kiln::tick::stats;
    Line l;
    l.has_worst = true;
    l.worst_step = 51;
    l.has_total = true;
    l.total = {1, 2, 51};
    const auto old = format(l);
    l.slow_hooks = hooks;
    const auto json = format(l);
    const std::string first = "\"slowHooks\":[{\"hook\":\"hook\\\"zero\",\"handlerMs\":11.000,\"calls\":5,"
                              "\"mods\":[{\"id\":\"mod-a\",\"ms\":7.000},{\"id\":\"mod\\\\b\",\"ms\":4.000}]}";
    check(json.find(first) != std::string::npos, "additive JSON contains escaped target, handlerMs, calls and per-mod ms");
    auto stripped = json;
    const auto key = stripped.find(",\"slowHooks\"");
    // Find the end of the array structurally (nested mods arrays and escaped JSON strings included).
    bool quoted = false, escaped = false;
    int depth = 0;
    size_t close = key;
    for (size_t i = key + 1; i < stripped.size(); ++i) {
        const char c = stripped[i];
        if (quoted) {
            if (escaped) escaped = false;
            else if (c == '\\') escaped = true;
            else if (c == '"') quoted = false;
        } else if (c == '"') quoted = true;
        else if (c == '[') ++depth;
        else if (c == ']' && --depth == 0) { close = i + 1; break; }
    }
    check(close > key && stripped[close] == '}', "slowHooks is nested in the worst-step object");
    if (close > key) stripped.erase(key, close - key);
    check(stripped == old, "removing the new key leaves every old JSON field byte-identical");
    l.slow_hooks = slow_hooks(16, start, 9, load, describe, 0.01);
    check(format(l) == old, "fast-step JSON is byte-identical with the optional key absent");
    // Per-minute hooks JSON: additive after total_ms, before service sections; absent when empty.
    {
        Line ml;
        ml.has_worst = true;
        ml.worst_step = 49.0f;
        ml.has_total = true;
        ml.total = {8.0f, 32.0f, 49.0f};
        ml.total_mean = 11.25;
        ml.sections.push_back({"net", "{\"ok\":1}"});
        const auto without_hooks = format(ml);
        ml.window_hooks.total_ms = 142.5;
        ml.window_hooks.calls = 540;
        ml.window_hooks.top = {hooks[0]};
        const auto with_hooks = format(ml);
        const std::string want =
            ",\"hooks\":{\"totalMs\":142.500,\"calls\":540,\"top\":[{\"hook\":\"hook\\\"zero\",\"handlerMs\":11.000,"
            "\"calls\":5,\"mods\":[{\"id\":\"mod-a\",\"ms\":7.000},{\"id\":\"mod\\\\b\",\"ms\":4.000}]}]}";
        const auto pos = with_hooks.find(want);
        const auto total_pos = with_hooks.find("\"total_ms\":");
        const auto net_pos = with_hooks.find(",\"net\":");
        check(pos != std::string::npos && total_pos < pos && pos < net_pos,
              "per-minute hooks JSON sits after total_ms and before service sections");
        auto removed = with_hooks;
        if (pos != std::string::npos) removed.erase(pos, want.size());
        check(removed == without_hooks, "removing per-minute hooks leaves every other JSON field byte-identical");
        check(!section_key_ok("hooks"), "hooks is a reserved key that no service section may take");
    }
    Worst worst;
    worst.slow_hooks = hooks;
    reset(worst);
    check(worst.slow_hooks.empty(), "new window clears the previous worst step's hooks");
    worst.slow_hooks = hooks;
    Subs subs;
    beat(worst, 1, 2, 3, 0, 0, subs, false);
    check(worst.slow_hooks.empty(), "replacing the worst step clears its previous hooks");

    if (argc != 3) return 2;
    const auto chain = read(argv[1]), tick = read(argv[2]);
    for (const char* fn : {"extern \"C\" uintptr_t kiln_hk_structured_dispatch(",
                          "void typed_dispatch_lite(",
                          "extern \"C\" void kiln_hk_typed_dispatch(", "extern \"C\" void kiln_hk_mid_dispatch("}) {
        const auto f = body(chain, fn);
        check(f.find("HandlerTimer timer(link->handler_time)") != std::string::npos, "each dispatcher times its handler (skipping null multiplexed link timers)");
    }
    check(body(chain, "uintptr_t run_rest(").find("HandlerPause") != std::string::npos &&
          body(chain, "void typed_rest(").find("HandlerPause") != std::string::npos &&
          body(chain, "void typed_rest_lite(").find("HandlerPause") != std::string::npos,
          "all continuation paths pause handler time");
    check(chain.find("if (kind != Kind::Raw && !multiplexed)") != std::string::npos,
          "multiplexed links leave handler_time null to avoid outer double-timing and owner-0 inflation");
    for (const char* fn : {"uintptr_t server_step(", "uintptr_t other_step("}) {
        const auto f = body(tick, fn);
        check(f.find("chain::timing_snapshot(") != std::string::npos, "each world snapshots counters at step start");
    }
    const auto collector = body(chain, "std::vector<timing::SlowHook> slow_handlers(");
    check(collector.find("timing_snapshot(end)") < collector.find("std::lock_guard lock"),
          "counter deltas close before registry lock waits and string lookups");
    check(collector.find("symbol.empty() ? a.hook : symbol, a.mod") != std::string::npos &&
          chain.find("t->handler_accounts[owner]") != std::string::npos,
          "target/owner accounts share link time and retain installed names after revocation");
    // gameFunctions subscribers (Z item 5): their own accounts in the same table, timed by a nested handler scope.
    const auto sub_account = body(chain, "timing::Counter* subscriber_account(");
    check(sub_account.find("t->subscriber_accounts") != std::string::npos &&
              sub_account.find("s.timing_accounts[n]") != std::string::npos &&
              sub_account.find("s.timing_count.store(n + 1, std::memory_order_release)") != std::string::npos &&
              sub_account.find("next->mod = key") != std::string::npos,
          "a gameFunctions subscriber's account is published in the links' table under its owner's name");
    // Review-Z F2: subscriber accounts once shared kMaxLinks with the links' accounts, and install's link-account append
    // has no check of its own (one per fresh link): a full table of subscriber accounts let it write past the end.
    check(chain.find("HandlerAccount* timing_accounts[kMaxLinks + kMaxSubscriberAccounts]") != std::string::npos &&
              sub_account.find("s.subscriber_accounts_made >= kMaxSubscriberAccounts") <
                  sub_account.find("s.timing_accounts[n]"),
          "subscriber accounts have their own room and cap: a link's account always fits");
    check(chain.find("new (&storage_) HandlerTimer(*c)") != std::string::npos,
          "SubscriberTimer is a handler scope: nested under the link's, paused by call_original's continuation");
    const auto win_collector = body(chain, "timing::WindowHooks window_handlers(");
    check(win_collector.find("timing_snapshot(end)") < win_collector.find("std::lock_guard lock") &&
              win_collector.find("before = std::move(end)") != std::string::npos,
          "window_handlers closes its snapshot before the registry lock and advances the baseline");
    const auto acc = body(tick, "void account_worst(");
    check(acc.find("stats::beat(") < acc.find("chain::slow_handlers("),
          "account_worst checks stats::beat before resolving slow_handlers (no work on non-worst slow steps)");
    check(acc.find("timing::force_exact(") != std::string::npos && acc.find("timing::step_done()") != std::string::npos &&
              acc.find("timing::force_exact(") < acc.find("stats::beat("),
          "every slow step (worst or not) arms the exact-timing window; other steps shrink it");
    const auto wl = body(tick, "void write_line(");
    check(wl.find("l.slow_hooks = w.worst.slow_hooks") != std::string::npos &&
              wl.find("hooks::chain::window_handlers(w.window_hook_start)") != std::string::npos,
          "the minute line carries both the worst step's hooks and the per-minute hook totals");
    std::printf("%d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
