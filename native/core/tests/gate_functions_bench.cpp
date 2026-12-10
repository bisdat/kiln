// SPDX-License-Identifier: MIT
// Per-call overhead of the kiln.gate.functions multiplexer (services/game_functions_core.cpp) on hot paths, compared
// with a direct typed-handler call (what a dedicated kiln.hooks typed link costs per call before the multiplexer).
// Host benchmark, no sanitizers:
//   g++ -std=c++20 -O2 -pthread -Inative/core/abi -Inative/core/src -Inative/third_party -o bench
//       native/core/tests/gate_functions_bench.cpp native/core/src/services/game_functions_core.cpp; ./bench 1000000
// Prints ns per call for 1..16 threads, all threads on one function (a job-worker hot function) and each thread on its
// own function (no shared state wanted: any growth with the thread count is contention).
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstddef>
#include <cstdio>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "services/game_functions_core.h"
#include "services/hooks_timing.h"

#include <x86intrin.h>

namespace {

using namespace kiln::gate;
using functions_schema::FuncDesc;

constexpr uint32_t kFuncs = 16;  // 0..15: one BEFORE each; 16..31: hooked, subscriber gone (0 subscribers)
constexpr uint32_t kModes = KILN_GF_MODE_CALL | KILN_GF_MODE_OBSERVE | KILN_GF_MODE_BEFORE | KILN_GF_MODE_AFTER;

std::vector<FuncDesc> make_funcs() {
    static std::vector<std::string> ids, syms;
    ids.reserve(2 * kFuncs);
    syms.reserve(2 * kFuncs);
    std::vector<FuncDesc> out;
    for (uint32_t i = 0; i < 2 * kFuncs; ++i) {
        ids.push_back("bench.f" + std::to_string(i));
        syms.push_back("bench/F" + std::to_string(i));
        FuncDesc d{};
        d.id = ids.back().c_str();
        d.display_name = ids.back().c_str();
        d.symbol = syms.back().c_str();
        d.capability = "";
        d.stable_id = 0x00AA0000u + i + 1;
        d.side = KILN_GF_SIDE_BOTH;
        d.thread = KILN_GF_THREAD_ANY;
        d.stability = KILN_GF_STABILITY_SERVICE;
        d.modes = kModes;
        d.param_count = 2;
        d.ret_kind = KILN_SIG_U64;
        d.ret_size = 8;
        out.push_back(d);
    }
    return out;
}

struct Tramp {
    KilnTypedFn fn = nullptr;
    void* user = nullptr;
};
Tramp g_tramps[2 * kFuncs];

// Since gf-z (item 5) the service gives each subscriber its own handler-time account (hooks_chain's SubscriberTimer, a
// timing::Scope over __rdtsc). wire_timed() wires the same Scope into a core that has the env fields; false on older cores.
struct BenchTsc {
    static uint64_t now() { return __rdtsc(); }
};
Tramp g_timed_tramps[kFuncs];
kiln::hooks::timing::Counter g_accounts[kFuncs];

template <class Env>
bool wire_timed(Env& e) {
    if constexpr (requires { e.subscriber_account; e.timed_invoke_sub; }) {
        e.install_entry_hook = [](void*, uint32_t idx, uintptr_t, uint32_t, uint32_t, bool, KilnTypedFn tramp, void* user,
                                  KilnHandle* out) -> KilnResult {
            if (idx < kFuncs) g_timed_tramps[idx] = Tramp{tramp, user};
            *out = 6000 + idx;
            return KILN_OK;
        };
        e.subscriber_account = [](void*, KilnHandle link, std::string_view, std::string_view) -> void* {
            return &g_accounts[(link - 6000) % kFuncs];
        };
        e.timed_invoke_sub = [](void*, void* account, KilnGameFuncFn fn, KilnGameFuncCall* call, void* user,
                                volatile const bool*) -> bool {
            kiln::hooks::timing::Scope<BenchTsc> scope(*static_cast<kiln::hooks::timing::Counter*>(account));
            fn(call, user);
            return true;
        };
        return true;
    } else {
        return false;
    }
}

GameFunctionsEnv make_env() {
    GameFunctionsEnv e{};
    e.side = KILN_SIDE_SERVER;
    e.image_base = 0x140000000ull;
    e.image_size = 0x10000000u;
    e.resolve_symbol = [](void*, std::string_view name, uintptr_t* out) -> bool {
        *out = 0x140100000ull + std::hash<std::string_view>{}(name) % 0x100000 * 0x40;
        return true;
    };
    e.install_entry_hook = [](void*, uint32_t idx, uintptr_t, uint32_t, uint32_t, bool, KilnTypedFn tramp, void* user,
                              KilnHandle* out) -> KilnResult {
        if (idx < 2 * kFuncs) g_tramps[idx] = Tramp{tramp, user};
        *out = 5000 + idx;
        return KILN_OK;
    };
    e.call_original_frame = [](void*, KilnCallFrame* f) -> KilnResult {
        f->rax = f->gpr[0] + f->gpr[1];
        return KILN_OK;
    };
    e.call_with_frame = [](void*, uintptr_t, KilnCallFrame* f, uint32_t) -> bool {
        f->rax = f->gpr[0] + f->gpr[1];
        return true;
    };
    return e;
}

// Stand-ins for kiln-core's reg:: owner registry (one global mutex + map), as env_owner_alive and
// env_owner_is_advanced_mod (game_functions_service.cpp) reach it on every call() with a non-zero owner.
std::mutex g_reg_mu;
std::map<KilnOwner, std::string> g_reg_owners{{7, "service:kiln-items.dll"}};

void wire_owner_registry(GameFunctionsEnv& e) {
    e.owner_alive = [](void*, KilnOwner o) -> bool {
        if (o == 0) return true;
        std::lock_guard l(g_reg_mu);
        return g_reg_owners.count(o) != 0;
    };
    e.owner_is_advanced_mod = [](void*, KilnOwner o) -> bool {
        if (o == 0) return false;
        std::string name;
        {
            std::lock_guard l(g_reg_mu);  // service_owner / trusted_plugin_owner / owner_name each take a global lock
            auto it = g_reg_owners.find(o);
            name = it == g_reg_owners.end() ? std::string("(revoked)") : it->second;
        }
        return !name.starts_with("service:");
    };
}

// The same registry behind a per-thread cache, as game_functions_service.cpp keeps it: a "yes" for an owner holds while
// the registry's version is unchanged; the advanced-mod answer is fixed per owner.
std::atomic<uint64_t> g_reg_version{1};
void wire_cached_owner_registry(GameFunctionsEnv& e) {
    e.owner_alive = [](void*, KilnOwner o) -> bool {
        if (o == 0) return true;
        thread_local KilnOwner last = 0;
        thread_local uint64_t last_version = 0;
        const uint64_t v = g_reg_version.load(std::memory_order_acquire);
        if (last == o && last_version == v) return true;
        std::lock_guard l(g_reg_mu);
        if (g_reg_owners.count(o) == 0) return false;
        last = o;
        last_version = v;
        return true;
    };
    e.owner_is_advanced_mod = [](void*, KilnOwner o) -> bool {
        if (o == 0) return false;
        thread_local KilnOwner last = 0;
        thread_local bool last_adv = false;
        if (last == o) return last_adv;
        std::lock_guard l(g_reg_mu);
        auto it = g_reg_owners.find(o);
        const bool adv = it == g_reg_owners.end() || !it->second.starts_with("service:");
        last = o;
        last_adv = adv;
        return adv;
    };
}

std::atomic<uint64_t> g_sink{0};

void KILN_CALL before_noop(KilnGameFuncCall* c, void*) { c->frame->gpr[1] += 1; }

uintptr_t KILN_CALL typed_noop(KilnCallFrame* f, void*) {
    f->gpr[1] += 1;
    f->rax = f->gpr[0] + f->gpr[1];
    return KILN_TYPED_SKIP;
}

template <class Body>
double run(uint32_t threads, uint64_t iters, Body body) {
    std::atomic<uint32_t> ready{0};
    std::atomic<bool> go{false};
    std::vector<std::thread> ts;
    std::vector<double> ns(threads, 0.0);
    for (uint32_t t = 0; t < threads; ++t) {
        ts.emplace_back([&, t] {
            ready.fetch_add(1);
            while (!go.load(std::memory_order_acquire)) {
            }
            const auto t0 = std::chrono::steady_clock::now();
            uint64_t acc = 0;
            for (uint64_t i = 0; i < iters; ++i) acc += body(t, i);
            const auto t1 = std::chrono::steady_clock::now();
            g_sink.fetch_add(acc, std::memory_order_relaxed);
            ns[t] = std::chrono::duration<double, std::nano>(t1 - t0).count() / static_cast<double>(iters);
        });
    }
    while (ready.load() != threads) {
    }
    go.store(true, std::memory_order_release);
    for (auto& th : ts) th.join();
    double avg = 0;
    for (double v : ns) avg += v;
    return avg / threads;
}

}  // namespace

int main(int argc, char** argv) {
    const uint64_t iters = argc > 1 ? std::stoull(argv[1]) : 2000000ull;
    const auto funcs = make_funcs();
    GameFunctionsEnv env = make_env();
    wire_owner_registry(env);
    GameFunctionsCore core(env, funcs.data(), funcs.size());
    for (uint32_t i = 0; i < 2 * kFuncs; ++i) {
        KilnGameFuncSubDesc d{};
        d.size = sizeof(d);
        d.func_id = funcs[i].stable_id;
        d.phase = KILN_GF_PHASE_BEFORE;
        KilnHandle h = 0;
        if (core.subscribe(0, &d, &before_noop, nullptr, &h) != KILN_OK || !g_tramps[i].fn) {
            std::printf("subscribe failed\n");
            return 1;
        }
        if (i >= kFuncs) core.unsubscribe(h);  // the hook stays installed with 0 subscribers
    }
    GameFunctionsEnv cenv = make_env();
    wire_cached_owner_registry(cenv);
    GameFunctionsCore ccore(cenv, funcs.data(), funcs.size());
    KilnTypedFn volatile direct = &typed_noop;
    GameFunctionsEnv tenv = make_env();
    wire_owner_registry(tenv);
    const bool timed = wire_timed(tenv);
    GameFunctionsCore tcore(tenv, funcs.data(), funcs.size());
    for (uint32_t i = 0; timed && i < kFuncs; ++i) {
        KilnGameFuncSubDesc d{};
        d.size = sizeof(d);
        d.func_id = funcs[i].stable_id;
        d.phase = KILN_GF_PHASE_BEFORE;
        KilnHandle h = 0;
        if (tcore.subscribe(0, &d, &before_noop, nullptr, &h) != KILN_OK || !g_timed_tramps[i].fn) {
            std::printf("timed subscribe failed\n");
            return 1;
        }
    }

    std::printf("gate-functions-bench: %llu calls per thread, ns per call (avg over threads)\n",
                static_cast<unsigned long long>(iters));
    std::printf("%-52s %8s %8s %8s %8s %8s\n", "case", "1t", "2t", "4t", "8t", "16t");
    const uint32_t tcounts[] = {1, 2, 4, 8, 16};
    auto row = [&](const char* name, auto body) {
        std::printf("%-52s", name);
        for (uint32_t tc : tcounts) std::printf(" %8.1f", run(tc, iters, body));
        std::printf("\n");
        std::fflush(stdout);
    };
    row("direct typed handler (old dedicated link)", [&](uint32_t, uint64_t i) -> uint64_t {
        KilnCallFrame f{};
        f.gpr[0] = i;
        direct(&f, nullptr);
        return f.rax;
    });
    row("hook, 1 BEFORE, same function", [&](uint32_t, uint64_t i) -> uint64_t {
        KilnCallFrame f{};
        f.gpr[0] = i;
        g_tramps[0].fn(&f, g_tramps[0].user);
        return f.rax;
    });
    row("hook, 1 BEFORE, own function", [&](uint32_t t, uint64_t i) -> uint64_t {
        KilnCallFrame f{};
        f.gpr[0] = i;
        const Tramp& tr = g_tramps[t % kFuncs];
        tr.fn(&f, tr.user);
        return f.rax;
    });
    if (timed) {
        row("hook, 1 BEFORE, own function, timed (since gf-z)", [&](uint32_t t, uint64_t i) -> uint64_t {
            KilnCallFrame f{};
            f.gpr[0] = i;
            const Tramp& tr = g_timed_tramps[t % kFuncs];
            tr.fn(&f, tr.user);
            return f.rax;
        });
        row("hook, 1 BEFORE, same function, timed (since gf-z)", [&](uint32_t, uint64_t i) -> uint64_t {
            KilnCallFrame f{};
            f.gpr[0] = i;
            g_timed_tramps[0].fn(&f, g_timed_tramps[0].user);
            return f.rax;
        });
    } else {
        std::printf("%-52s %8s\n", "hook, 1 BEFORE, timed (since gf-z)", "n/a");
    }
    row("hook, 0 subscribers, own function", [&](uint32_t t, uint64_t i) -> uint64_t {
        KilnCallFrame f{};
        f.gpr[0] = i;
        const Tramp& tr = g_tramps[kFuncs + t % kFuncs];
        return tr.fn(&f, tr.user) + f.rax;
    });
    row("call(owner 0), same function", [&](uint32_t, uint64_t i) -> uint64_t {
        KilnCallFrame f{};
        f.gpr[0] = i;
        core.call(0, funcs[0].stable_id, &f);
        return f.rax;
    });
    row("call(owner 0), own function", [&](uint32_t t, uint64_t i) -> uint64_t {
        KilnCallFrame f{};
        f.gpr[0] = i;
        core.call(0, funcs[t % kFuncs].stable_id, &f);
        return f.rax;
    });
    row("call(service owner), registry locks per call", [&](uint32_t t, uint64_t i) -> uint64_t {
        KilnCallFrame f{};
        f.gpr[0] = i;
        core.call(7, funcs[t % kFuncs].stable_id, &f);
        return f.rax;
    });
    row("call(service owner), per-thread owner cache", [&](uint32_t t, uint64_t i) -> uint64_t {
        KilnCallFrame f{};
        f.gpr[0] = i;
        ccore.call(7, funcs[t % kFuncs].stable_id, &f);
        return f.rax;
    });
    row("info() (generated is_resolved), own function", [&](uint32_t t, uint64_t) -> uint64_t {
        KilnGameFuncInfo fi{};
        fi.size = sizeof(fi);
        core.info(funcs[t % kFuncs].stable_id, &fi);
        return fi.state;
    });
    // Since gf-z: the generated is_resolved() reads state() (one lock-free read) when the table has it.
    const KilnGateFunctionsApi* tbl = core.table();
    if (tbl && tbl->header.size >= offsetof(KilnGateFunctionsApi, state) + sizeof(void*) && tbl->state) {
        row("state() (generated is_resolved since gf-z), own function", [&](uint32_t t, uint64_t) -> uint64_t {
            return tbl->state(funcs[t % kFuncs].stable_id);
        });
    } else {
        std::printf("%-52s %8s\n", "state() (generated is_resolved since gf-z)", "n/a");
    }
    std::printf("(sink %llu)\n", static_cast<unsigned long long>(g_sink.load() & 1));
    return 0;
}
