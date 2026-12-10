// SPDX-License-Identifier: MIT
// gate: binder event (kiln.pacing: event:ServerWait through the Gate's event writer)
// kiln.pacing: where the game waits, and how many worker threads its task system starts. Contract:
// native/core/abi/services/kiln_pacing.h; evidence: docs/re/pacing.md; usage: docs/kiln/modding/lifecycle.md (Pacing).
// The semantics are Enshwick's (MIT, crates/internal/loader/src/pacing.rs, v1.0.0-alpha.13): the same places, the same
// registers, the same meaning of the values; the sites are found by sigdb patterns (server.d/pacing.json) instead of
// Enshwick's build tables.
//
// Five mid-hooks, none of them in the game until something asks:
//   pacing/LoopWait     after the event loop clamped the ns left into ms: r9d = ms, rbx = ns left.
//   pacing/MessageWait  the client's second wait (handles and window messages): r8d = ms, rbx = ns left.
//   pacing/ServerWait   the server loop's call that takes its wait in r9 (ns): the receiver may rewrite it.
//   pacing/DefaultWorkers, pacing/BackgroundWorkers   the task system's constructor loads each group's worker limit into
//                       rax; the hook lowers it. Only a dedicated server: a client's pools started long ago.
// A hook, once in, stays in for the life of the process (never disabled or removed: removing it could take out another
// loader's hook that went on top, e.g. Enshwick's own, and a trampoline may still be running on another thread). While
// nothing listens a hook is one relaxed load and a return. The receiver (the managed half) runs inside the game's loops
// on the thread that waits, concurrently from several threads; this file takes no lock there.
#ifndef KILN_PACING_HOST_TEST
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <new>
#include <string>

#include "../../core/src/gate_events.h"
#include "game_functions/pacing.g.h"
#include "kiln_api.h"
#ifndef KILN_PACING_HOST_TEST
#include "nlohmann/json.hpp"
#endif
#include "services/kiln_pacing.h"

// Kiln.Api's mirror (Services/PacingNative.cs, LayoutMatchesNative) has the same sizes.
static_assert(sizeof(KilnPacingLoopWait) == 24 && sizeof(KilnPacingStatus) == 48 && sizeof(KilnPacingApi) == 48);

namespace {

namespace gf = kiln::gate::functions;

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
bool g_server = false;
std::mutex g_mu;  // places, caps, arm: never taken by a hook

void logf(int32_t level, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= static_cast<int>(sizeof buf)) n = sizeof buf - 1;
    std::string line = "pacing: ";
    line.append(buf, static_cast<size_t>(n));
#ifdef KILN_PACING_HOST_TEST
    std::printf("[log %d] %s\n", level, line.c_str());
#else
    g_api->log(g_owner, level, KilnStr{line.data(), line.size()});
#endif
}

// ----------------------------------------------------------------------------------------------- the places ----

enum Place { kLoop, kMessage, kServerWait, kDefaultWorkers, kBackgroundWorkers, kPlaces };

struct Info {
    const char* id;    // gameFunctions id (server.d/pacing.json, client.d/pacing.json)
    const char* what;
    uint32_t bit;      // KILN_PACING_*
};
constexpr Info kInfo[kPlaces] = {
    {gf::pacing::loopWait::kId, "the event loop's wait on its handles", KILN_PACING_LOOP_WAIT},
    {gf::pacing::messageWait::kId, "the client loop's wait on handles and window messages", KILN_PACING_MESSAGE_WAIT},
    {gf::pacing::serverWait::kId, "the server loop's wait between two passes", KILN_PACING_SERVER_WAIT},
    {gf::pacing::defaultWorkers::kId, "the default task group's worker limit", KILN_PACING_TASK_WORKERS},
    {gf::pacing::backgroundWorkers::kId, "the background task group's worker limit", KILN_PACING_TASK_WORKERS},
};

struct Slot {
    uintptr_t at = 0;
    bool found = false;    // sigdb resolved it (and the side has it)
    bool hooked = false;   // the hook is in the game's code
    bool refused = false;  // putting the hook in failed: never retried
    KilnHandle sub = 0;    // process-lifetime kiln.gate.functions tap subscription
};
Slot g_slot[kPlaces];

// What the hooks read. Written under g_mu (or at boot), read anywhere.
std::atomic<uint32_t> g_armed{0};  // KILN_PACING_LOOP_WAIT | MESSAGE_WAIT | SERVER_WAIT: places that deliver
struct Receiver {
    KilnPacingLoopWaitFn loop;
    KilnPacingServerWaitFn server;
    void* user;
};
// Publish a whole immutable binding at once: separate atomics can pair an old callback with a new user's pointer.
// Like the hooks, bindings stay for the process: a waiting thread may already have loaded an older one.
std::atomic<const Receiver*> g_receiver{nullptr};
std::atomic<uint32_t> g_cap_default{0}, g_cap_background{0};  // 0: left to the game
std::atomic<bool> g_tasks_started{false};
std::atomic<uint64_t> g_loop_calls{0}, g_server_calls{0};

// ----------------------------------------------------------------------------------------------- the hooks ----
// Observers of registers, mid-function: the game's own instructions run after them, with whatever registers say then.

void deliver_loop(uint32_t ms, int64_t left_ns, uint32_t kind, uint32_t bit) {
    if (!(g_armed.load(std::memory_order_relaxed) & bit)) return;
    const Receiver* receiver = g_receiver.load(std::memory_order_acquire);
    if (!receiver || !receiver->loop) return;
    const KilnPacingLoopWait wait{sizeof(KilnPacingLoopWait), kind, ms, 0, left_ns};
    g_loop_calls.fetch_add(1, std::memory_order_relaxed);
    receiver->loop(&wait, receiver->user);
}

void on_loop_wait(const gf::pacing::loopWait::tap_loopWait::Event& ev) {
    deliver_loop(static_cast<uint32_t>(ev.timeoutMs), static_cast<int64_t>(ev.frameBudget), KILN_PACING_KIND_HANDLES, KILN_PACING_LOOP_WAIT);
}

void on_message_wait(const gf::pacing::messageWait::tap_messageWait::Event& ev) {
    deliver_loop(static_cast<uint32_t>(ev.timeoutMs), static_cast<int64_t>(ev.frameBudget), KILN_PACING_KIND_MESSAGES, KILN_PACING_MESSAGE_WAIT);
}

// What the loop may be told to wait, when a receiver changed it: a negative value (the game's ns are signed) is garbage and
// leaves the game's pick; otherwise never shorter than KILN_PACING_MIN_WAIT_NS (0 would make the loop spin, one sim step after
// another at 100 % CPU) and never longer than KILN_PACING_MAX_WAIT_NS (the loop still wakes for its own timers, but a wild
// value is never what anyone meant).
uint64_t clamp_wait(uint64_t wait, uint64_t before) {
    if (static_cast<int64_t>(wait) < 0) return before;
    return std::clamp<uint64_t>(wait, KILN_PACING_MIN_WAIT_NS, KILN_PACING_MAX_WAIT_NS);
}

// The Gate's event writer of the server loop's wait (lane G10, D4): a receiver that changes a pass's wait writes that
// pass's waitNs; counted per (field, owner) through kiln.gate event_write (the receiver is Kiln's managed half, one per
// process: kiln.pacing's own owner), applied as before.
kiln::gate::events::Kind g_gate_wait("event:ServerWait", {{"waitNs", KILN_REGISTRY_TYPE_INT}});
std::atomic<bool> g_gate_ready{false};

void on_server_wait(gf::pacing::serverWait::tap_serverWait::ModifyEvent& ev) {
    if (!(g_armed.load(std::memory_order_relaxed) & KILN_PACING_SERVER_WAIT)) return;
    const Receiver* receiver = g_receiver.load(std::memory_order_acquire);
    if (!receiver || !receiver->server) return;
    const uint64_t before = ev.waitNs;
    uint64_t wait = before;
    g_server_calls.fetch_add(1, std::memory_order_relaxed);
    receiver->server(&wait, receiver->user);
    if (wait != before) {
        ev.waitNs = clamp_wait(wait, before);
        if (g_gate_ready.load(std::memory_order_relaxed)) {
            KilnContentValue v{};
            v.type = KILN_CV_INT, v.i = static_cast<int64_t>(ev.waitNs), v.f = static_cast<double>(v.i);
            kiln::gate::events::Dispatch scope(g_gate_wait, &ev, sizeof ev);
            g_gate_wait.write(g_owner, 0, v, &ev);
        }
    }
}

void KILN_CALL gate_ready(void*) {
    const auto* gi = static_cast<const KilnGateInternalApi*>(
        g_api->service(KilnStr{KILN_GATE_INTERNAL_SERVICE, sizeof KILN_GATE_INTERNAL_SERVICE - 1}, KILN_GATE_INTERNAL_VERSION));
    const auto* gate = static_cast<const KilnGateApi*>(g_api->service(KilnStr{KILN_GATE_SERVICE, sizeof KILN_GATE_SERVICE - 1}, KILN_GATE_VERSION));
    if (gi && gate && g_gate_wait.attach(gi, gate, g_owner)) g_gate_ready.store(true, std::memory_order_relaxed);
}

// rax is the group's own limit, a byte the game loaded from its settings; the cap only lowers it.
uint64_t capped(uint64_t limit, uint32_t cap) { return cap != 0 && limit > cap ? cap : limit; }

void on_default_workers(gf::pacing::defaultWorkers::tap_defaultWorkers::ModifyEvent& ev) {
    g_tasks_started.store(true, std::memory_order_relaxed);
    ev.workerLimit = capped(ev.workerLimit, g_cap_default.load(std::memory_order_relaxed));
}

void on_background_workers(gf::pacing::backgroundWorkers::tap_backgroundWorkers::ModifyEvent& ev) {
    g_tasks_started.store(true, std::memory_order_relaxed);
    ev.workerLimit = capped(ev.workerLimit, g_cap_background.load(std::memory_order_relaxed));
}

// -------------------------------------------------------------------------------------------- installing ----

gf::Subscription subscribe_tap(Place p) {
    switch (p) {
        case kLoop: return gf::pacing::loopWait::tap_loopWait::observe(g_owner, &on_loop_wait, 0, 0, kInfo[p].id);
        case kMessage: return gf::pacing::messageWait::tap_messageWait::observe(g_owner, &on_message_wait, 0, 0, kInfo[p].id);
        case kServerWait: return gf::pacing::serverWait::tap_serverWait::modify(g_owner, &on_server_wait, 0, 0, kInfo[p].id);
        case kDefaultWorkers: return gf::pacing::defaultWorkers::tap_defaultWorkers::modify(g_owner, &on_default_workers, 0, 0, kInfo[p].id);
        case kBackgroundWorkers: return gf::pacing::backgroundWorkers::tap_backgroundWorkers::modify(g_owner, &on_background_workers, 0, 0, kInfo[p].id);
        default: return {};
    }
}

#ifndef KILN_PACING_HOST_TEST
// Where a jump at the start of the site leads, as "jmp to module+0xoffset": another loader's hook that is already there
// (Enshwick's is a 5-byte jmp to a relay in its own image). Empty when the site holds the game's own instruction.
std::string foreign_jump(uintptr_t at) {
    const uint8_t* p = reinterpret_cast<const uint8_t*>(at);
    uintptr_t target = 0;
    if (p[0] == 0xE9) {
        int32_t rel = 0;
        std::memcpy(&rel, p + 1, sizeof rel);
        target = at + 5 + static_cast<intptr_t>(rel);
    } else if (p[0] == 0xFF && p[1] == 0x25) {
        int32_t rel = 0;
        std::memcpy(&rel, p + 2, sizeof rel);
        std::memcpy(&target, reinterpret_cast<const void*>(at + 6 + static_cast<intptr_t>(rel)), sizeof target);
    } else {
        return {};
    }
    HMODULE mod = nullptr;
    char name[MAX_PATH] = "?";
    uintptr_t base = 0;
    if (GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           reinterpret_cast<LPCWSTR>(target), &mod) && mod) {
        base = reinterpret_cast<uintptr_t>(mod);
        wchar_t wide[MAX_PATH];
        if (const DWORD n = GetModuleFileNameW(mod, wide, MAX_PATH); n > 0 && n < MAX_PATH) {
            const wchar_t* leaf = wide;
            for (const wchar_t* c = wide; *c; ++c)
                if (*c == L'\\' || *c == L'/') leaf = c + 1;
            WideCharToMultiByte(CP_UTF8, 0, leaf, -1, name, sizeof name, nullptr, nullptr);
        }
    }
    char text[MAX_PATH + 48];
    if (base == 0) std::snprintf(text, sizeof text, "jmp to 0x%llx, outside any module", static_cast<unsigned long long>(target));
    else std::snprintf(text, sizeof text, "jmp to %s+0x%llx", name, static_cast<unsigned long long>(target - base));
    return text;
}
#endif

// Created enabled, on the live bytes of the moment: if another loader's jump is already at the site, kiln.gate.functions'
// trampoline moves it and both run (docs/kiln/engines/enshwick.md, "Hooks next to Kiln").
bool put_in(Place p, Slot& s) {
#ifndef KILN_PACING_HOST_TEST
    const std::string other = foreign_jump(s.at);
    if (!other.empty()) logf(KILN_LOG_INFO, "%s is already hooked by someone else (%s); this hook chains with it", kInfo[p].id, other.c_str());
#endif
    auto sub = subscribe_tap(p);
    if (!sub) {
        logf(KILN_LOG_WARN, "%s: subscribe failed (%d)", kInfo[p].id, sub.status());
        return false;
    }
    s.sub = sub.detach();
    return true;
}

// Under g_mu. True when the place's hook is in the game's code.
bool install(Place p) {
    Slot& s = g_slot[p];
    if (s.hooked) return true;
    if (!s.found || s.refused) return false;
    if (!put_in(p, s)) {
        s.refused = true;
        logf(KILN_LOG_WARN, "the hook on %s (%s) was refused; that place stays unpaced", kInfo[p].id, kInfo[p].what);
        return false;
    }
    s.hooked = true;
    logf(KILN_LOG_INFO, "hook on %s (%s) at 0x%llx", kInfo[p].id, kInfo[p].what, static_cast<unsigned long long>(s.at));
    return true;
}

uint32_t found_mask() {
    uint32_t m = 0;
    for (int p = 0; p < kPlaces; ++p)
        if (g_slot[p].found && !g_slot[p].refused) m |= kInfo[p].bit;
    // the worker caps need both groups' limits
    if (!(g_slot[kDefaultWorkers].found && !g_slot[kDefaultWorkers].refused &&
          g_slot[kBackgroundWorkers].found && !g_slot[kBackgroundWorkers].refused && g_server))
        m &= ~static_cast<uint32_t>(KILN_PACING_TASK_WORKERS);
    return m;
}

// ---------------------------------------------------------------------------------------------- the table ----

bool tasks_started() {
    if (g_tasks_started.load(std::memory_order_relaxed)) return true;
#ifndef KILN_PACING_HOST_TEST
    // The pools start before the first server step; a step seen means they have.
    KilnTickInfo t{};
    t.size = sizeof t;
    if (g_api->tick_info && g_api->tick_info(&t) == KILN_OK && t.step >= 1) return true;
#endif
    return false;
}

uint32_t KILN_CALL t_sites() {
    std::lock_guard lk(g_mu);
    return found_mask();
}

KilnResult KILN_CALL t_set_receiver(KilnPacingLoopWaitFn loop, KilnPacingServerWaitFn server, void* user) {
    const Receiver* receiver = nullptr;
    if (loop || server) {
        receiver = new (std::nothrow) Receiver{loop, server, user};
        if (!receiver) return KILN_ERR_INTERNAL;
    }
    g_receiver.store(receiver, std::memory_order_release);
    return KILN_OK;
}

uint32_t KILN_CALL t_arm(uint32_t sites) {
    std::lock_guard lk(g_mu);
    uint32_t now = 0;
    for (const Place p : {kLoop, kMessage, kServerWait})
        if ((sites & kInfo[p].bit) != 0 && install(p)) now |= kInfo[p].bit;
    g_armed.store(now, std::memory_order_release);
    return now;
}

void lower(std::atomic<uint32_t>& cap, uint32_t to) {
    const uint32_t now = cap.load();
    if (now == 0 || to < now) cap.store(to);
}

KilnResult KILN_CALL t_cap_task_workers(uint32_t default_workers, uint32_t background_workers) {
    if (default_workers == 0 && background_workers == 0) return KILN_ERR_INVALID_ARGUMENT;
    // the game's limits are bytes
    default_workers = std::min<uint32_t>(default_workers, 255);
    background_workers = std::min<uint32_t>(background_workers, 255);
    std::lock_guard lk(g_mu);
    if ((found_mask() & KILN_PACING_TASK_WORKERS) == 0 || tasks_started()) return KILN_ERR_UNAVAILABLE;
    // Install every requested place before publishing either cap. A refused second hook must not make a partial
    // application look successful. Any successfully installed hook stays inert with its previous cap.
    if ((default_workers != 0 && !install(kDefaultWorkers)) ||
        (background_workers != 0 && !install(kBackgroundWorkers))) return KILN_ERR_UNAVAILABLE;
    if (default_workers != 0) lower(g_cap_default, default_workers);
    if (background_workers != 0) lower(g_cap_background, background_workers);
    return KILN_OK;
}

KilnResult KILN_CALL t_status(KilnPacingStatus* out) {
    if (!out || out->size < sizeof(KilnPacingStatus)) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t size = out->size;
    std::memset(out, 0, sizeof *out);
    out->size = size;
    std::lock_guard lk(g_mu);
    out->found = found_mask();
    out->armed = g_armed.load();
    for (int p = 0; p < kPlaces; ++p) {
        if (g_slot[p].hooked) out->hooked |= kInfo[p].bit;
        if (g_slot[p].refused) out->refused |= kInfo[p].bit;
    }
    out->default_cap = g_cap_default.load();
    out->background_cap = g_cap_background.load();
    out->task_system_started = tasks_started() ? 1 : 0;
    out->loop_calls = g_loop_calls.load();
    out->server_calls = g_server_calls.load();
    return KILN_OK;
}

const KilnPacingApi kTable = {{sizeof(KilnPacingApi), KILN_PACING_VERSION}, &t_sites, &t_set_receiver, &t_arm,
                              &t_cap_task_workers, &t_status};

#ifndef KILN_PACING_HOST_TEST

// Process exit: the managed receiver may be gone by the time a game thread waits once more. The hooks stay in the code
// (they cannot be taken out safely) but deliver nothing.
void KILN_CALL on_unload(void*) {
    g_armed.store(0, std::memory_order_release);
    g_receiver.store(nullptr, std::memory_order_release);
}

bool feat(const char* name) { return g_api->feature(KilnStr{name, std::strlen(name)}); }

// <config>/kiln-pacing.json, the operator's caps: {"taskWorkers": 4} or {"taskWorkers": {"default": 4, "background": 2}}.
// A Kiln mod loads after the game's task system has started, so this is where a cap for the pools is set on a Kiln server.
void read_config() {
    char b[1024];
    size_t n = 0;
    if (g_api->path(KILN_PATH_CONFIG, b, sizeof b, &n) != KILN_OK || n == 0 || n >= sizeof b) return;
    try {
        const std::string dir(b, n);
        const std::filesystem::path file = std::filesystem::path(std::u8string(dir.begin(), dir.end())) / "kiln-pacing.json";
        std::ifstream in(file, std::ios::binary);
        if (!in) return;
        const nlohmann::json doc = nlohmann::json::parse(in, nullptr, true, true);
        if (!doc.is_object() || !doc.contains("taskWorkers")) return;
        const auto& tw = doc["taskWorkers"];
        uint32_t d = 0, bg = 0;
        auto number = [](const nlohmann::json& v) -> uint32_t {
            return v.is_number_integer() && v.get<int64_t>() > 0 ? static_cast<uint32_t>(std::min<int64_t>(v.get<int64_t>(), 255)) : 0;
        };
        if (tw.is_object()) {
            d = tw.contains("default") ? number(tw["default"]) : 0;
            bg = tw.contains("background") ? number(tw["background"]) : 0;
        } else {
            d = bg = number(tw);
        }
        if (d == 0 && bg == 0) {
            logf(KILN_LOG_WARN, "kiln-pacing.json: taskWorkers wants a whole number of 1 or more (or {\"default\": n, \"background\": n}); ignored");
            return;
        }
        const KilnResult rc = t_cap_task_workers(d, bg);
        logf(rc == KILN_OK ? KILN_LOG_INFO : KILN_LOG_WARN, "kiln-pacing.json: task workers capped at default %u, background %u: %s", d, bg,
             rc == KILN_OK ? "the game's task system starts with at most that many" : "not applied (no such place on this build, or the pools have started)");
    } catch (const std::exception& e) {
        logf(KILN_LOG_WARN, "kiln-pacing.json is not usable (%s); ignored", e.what());
    }
}

#endif  // !KILN_PACING_HOST_TEST

}  // namespace

#ifndef KILN_PACING_HOST_TEST
extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_plugin_main(const KilnApi* api, KilnOwner owner, KilnPluginInfo* info) {
    if (api->abi_version != KILN_ABI_VERSION || api->size < offsetof(KilnApi, side) + sizeof(void*)) return KILN_ERR_UNAVAILABLE;
    g_api = api;
    g_owner = owner;
    gf::bind_from(api);
    g_server = api->side() == KILN_SIDE_SERVER;
    info->id = KilnStr{KILN_PACING_SERVICE, sizeof(KILN_PACING_SERVICE) - 1};
    info->version = KilnStr{"1", 1};
    info->on_unload = &on_unload;
    if (info->size >= offsetof(KilnPluginInfo, on_ready) + sizeof(info->on_ready)) info->on_ready = &gate_ready;

    const uintptr_t addrs[kPlaces] = {
        gf::pacing::loopWait::tap_loopWait::address(),
        gf::pacing::messageWait::tap_messageWait::address(),
        gf::pacing::serverWait::tap_serverWait::address(),
        gf::pacing::defaultWorkers::tap_defaultWorkers::address(),
        gf::pacing::backgroundWorkers::tap_backgroundWorkers::address(),
    };
    for (int p = 0; p < kPlaces; ++p) {
        if (addrs[p] != 0) {
            g_slot[p].at = addrs[p];
            g_slot[p].found = true;
        }
    }
    // The game's task system exists only on a server in a way a mod could reach (a client's pools started before its window).
    if (!g_server) g_slot[kDefaultWorkers].found = g_slot[kBackgroundWorkers].found = false;
    const uint32_t found = found_mask();
    if (found == 0) {
        logf(KILN_LOG_WARN, "none of the game's waits or task limits were found on this build (features %s %s %s %s): kiln.pacing is off",
             feat("pacing.loop_wait") ? "loop_wait" : "-", feat("pacing.message_wait") ? "message_wait" : "-",
             feat("pacing.server_wait") ? "server_wait" : "-", feat("pacing.task_workers") ? "task_workers" : "-");
        return KILN_ERR_UNAVAILABLE;
    }
    logf(KILN_LOG_INFO, "found: loop wait %s, message wait %s, server wait %s, task workers %s; hooks go in when a mod or kiln-pacing.json asks",
         found & KILN_PACING_LOOP_WAIT ? "yes" : "no", found & KILN_PACING_MESSAGE_WAIT ? "yes" : "no",
         found & KILN_PACING_SERVER_WAIT ? "yes" : "no", found & KILN_PACING_TASK_WORKERS ? "yes" : "no");
    read_config();
    // Lab only: put the wait hooks in at boot instead of when a mod asks, to see what another loader that starts after Kiln
    // (kiln-enshwick "start": "ready") makes of sites Kiln already hooked. The hooks stay inert until a receiver is armed.
    char lab[16];
    if (const DWORD n = GetEnvironmentVariableA("KILN_PACING_LAB", lab, sizeof lab); n > 0 && n < sizeof lab && std::strcmp(lab, "boot") == 0) {
        const uint32_t armed = t_arm(KILN_PACING_LOOP_WAIT | KILN_PACING_MESSAGE_WAIT | KILN_PACING_SERVER_WAIT);
        g_armed.store(0);
        logf(KILN_LOG_INFO, "KILN_PACING_LAB=boot: wait hooks put in at boot (places 0x%x), inert until a mod listens", armed);
    }
    return api->register_service(owner, KilnStr{KILN_PACING_SERVICE, sizeof(KILN_PACING_SERVICE) - 1}, &kTable);
}
#endif  // !KILN_PACING_HOST_TEST
