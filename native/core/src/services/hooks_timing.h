// SPDX-License-Identifier: MIT
// Handler-exclusive hook accounting. Clock::now() is __rdtsc in production, a deterministic clock in the host test.
// Counters belong to (target, owner), shared by that owner's links, and live for the process. Dispatch only touches
// its stack, a trivial TLS pointer and two relaxed atomics: no lock, allocation, names or sorting.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace kiln::hooks::timing {

struct Counts {
    uint64_t ticks = 0, calls = 0;
};
// Sharded by thread: the job workers that run one hot handler would otherwise all add to one cache line (one BEFORE on
// a function 16 threads call: ~300 ns a call on a single line against ~45 sharded, gate_functions_bench). read() sums.
struct Counter {
    static constexpr size_t kShards = 8;
    struct alignas(64) Shard {
        std::atomic<uint64_t> ticks{0}, calls{0};
    };
    Shard shards[kShards];
    static size_t shard() {
        static std::atomic<size_t> next{0};
        static thread_local const size_t mine = next.fetch_add(1, std::memory_order_relaxed) % kShards;
        return mine;
    }
    void add(uint64_t elapsed) {
        Shard& s = shards[shard()];
        s.ticks.fetch_add(elapsed, std::memory_order_relaxed);
        s.calls.fetch_add(1, std::memory_order_relaxed);
    }
    Counts read() const {
        Counts c;
        for (const Shard& s : shards) {
            c.ticks += s.ticks.load(std::memory_order_relaxed);
            c.calls += s.calls.load(std::memory_order_relaxed);
        }
        return c;
    }
};

// A handler's scope, not its dispatcher's scope (setup, forwarding and fault logging are outside it). Nested
// handlers pause the parent using the same two timestamps, so none of their time is counted twice.
template <class Clock>
class Scope {
    static inline thread_local Scope* current_ = nullptr;
    Scope* parent_;
    Counter& counter_;
    uint64_t start_, elapsed_ = 0;
    bool running_ = true, resume_parent_;
    void pause(uint64_t now) {
        if (running_) { elapsed_ += now - start_; running_ = false; }
    }
    void resume(uint64_t now) { start_ = now; running_ = true; }
    template <class> friend class Pause;
public:
    explicit Scope(Counter& counter) : parent_(current_), counter_(counter), start_(Clock::now()),
                                      resume_parent_(parent_ && parent_->running_) {
        if (parent_) parent_->pause(start_);
        current_ = this;
    }
    ~Scope() {
        const uint64_t end = Clock::now();
        pause(end);
        counter_.add(elapsed_);
        current_ = parent_;
        if (resume_parent_) parent_->resume(end);
    }
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;
};

// call_original/continuation is not handler code. Nested handlers still account for themselves while their parent
// is paused. Two more clock reads per continuation, but still only two atomic adds per completed handler.
template <class Clock>
class Pause {
    Scope<Clock>* handler_;
public:
    Pause() : handler_(Scope<Clock>::current_) {
        if (handler_ && handler_->running_) handler_->pause(Clock::now());
        else handler_ = nullptr;
    }
    ~Pause() { if (handler_) handler_->resume(Clock::now()); }
    Pause(const Pause&) = delete;
    Pause& operator=(const Pause&) = delete;
};

using Snapshot = std::vector<Counts>;
// Only grows when a new (target, owner) account is published. Fast steps copy numeric counters only.
template <class Read>
void snapshot(Snapshot& out, size_t count, Read&& read) {
    out.resize(count);
    for (size_t i = 0; i < count; ++i) out[i] = read(i);
}

struct ModMs {
    std::string id;
    double ms = 0;
};
struct SlowHook {
    std::string hook;
    double handler_ms = 0;
    uint64_t calls = 0;
    std::vector<ModMs> mods;
};
struct WindowHooks {
    double total_ms = 0;
    uint64_t calls = 0;
    std::vector<SlowHook> top;
    bool empty() const { return top.empty(); }
};
struct Identity {
    uint32_t target = 0;  // stable target slot, not a link or a symbol that two different sites might share
    std::string hook, mod;
};
inline constexpr float kSlowStepMs = 25;
inline constexpr size_t kTopHooks = 5;
inline constexpr size_t kWindowTopHooks = 8;

// Aggregates counter deltas since `before` into per-target totals and mod splits, returning total handler time,
// total calls, and the top `limit` targets sorted by handler_ms descending. Accounts/identities must outlive
// revoked links, to retain a mod's time on its last step/window.
template <class Read, class Describe>
WindowHooks window_hooks(const Snapshot& before, size_t count, Read&& read, Describe&& describe,
                         double ms_per_tick, size_t limit = kWindowTopHooks) {
    WindowHooks out;
    if (!(ms_per_tick > 0) || limit == 0) return out;
    struct Target {
        uint32_t slot;
        SlowHook hook;
    };
    std::vector<Target> targets;
    for (size_t i = 0; i < count; ++i) {
        const Counts now = read(i), start = i < before.size() ? before[i] : Counts{};
        const Counts delta{now.ticks - start.ticks, now.calls - start.calls};
        if (!delta.ticks && !delta.calls) continue;
        const Identity id = describe(i);
        const double ms = static_cast<double>(delta.ticks) * ms_per_tick;
        out.total_ms += ms;
        out.calls += delta.calls;
        auto target = std::find_if(targets.begin(), targets.end(), [&](const Target& x) { return x.slot == id.target; });
        if (target == targets.end()) {
            targets.push_back({id.target, SlowHook{id.hook, 0, 0, {}}});
            target = targets.end() - 1;
        }
        SlowHook& hook = target->hook;
        hook.handler_ms += ms;
        hook.calls += delta.calls;
        auto mod = std::find_if(hook.mods.begin(), hook.mods.end(), [&](const ModMs& x) { return x.id == id.mod; });
        if (mod == hook.mods.end()) hook.mods.push_back({id.mod, ms});
        else mod->ms += ms;
    }
    std::stable_sort(targets.begin(), targets.end(), [](const Target& a, const Target& b) {
        return a.hook.handler_ms > b.hook.handler_ms;
    });
    out.top.reserve(std::min(targets.size(), limit));
    for (size_t i = 0; i < std::min(targets.size(), limit); ++i) out.top.push_back(std::move(targets[i].hook));
    return out;
}

// Only slow steps (> kSlowStepMs) read deltas, resolve names and sort. The reader may include accounts published
// since the start: their baseline is zero.
template <class Read, class Describe>
std::vector<SlowHook> slow_hooks(float step_ms, const Snapshot& before, size_t count, Read&& read,
                                 Describe&& describe, double ms_per_tick) {
    if (!(step_ms > kSlowStepMs)) return {};
    return window_hooks(before, count, std::forward<Read>(read), std::forward<Describe>(describe), ms_per_tick,
                        kTopHooks)
        .top;
}

}  // namespace kiln::hooks::timing
