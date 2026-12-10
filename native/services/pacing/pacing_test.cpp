// SPDX-License-Identifier: MIT
// Host test of kiln.pacing's logic: arming, the hooks' register contracts, the caps' merge and the refusal paths,
// with a stand-in for the game's registers and for the hook installer. No game, no Wine.
#define KILN_PACING_HOST_TEST
#include "pacing.cpp"
#include "services/game_functions_core.h"
#include <map>
#include <memory>
#include <thread>

namespace {
int failures = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += !ok;
}

bool g_test_refuse = false;
int g_test_refuse_place = -1;
int g_test_installs = 0;
std::unique_ptr<kiln::gate::GameFunctionsCore> g_test_core;
std::map<std::string, uintptr_t> g_test_syms;

bool test_resolve_cb(void*, std::string_view name, uintptr_t* out) {
    const auto it = g_test_syms.find(std::string(name));
    if (it == g_test_syms.end() || !it->second) return false;
    *out = it->second;
    return true;
}

bool test_feature_cb(void*, std::string_view) { return true; }

KilnResult test_install_tap_cb(void*, uint32_t, uint32_t, uintptr_t target, bool, KilnMidFn, void*, KilnHandle* out) {
    int place = -1;
    for (int p = 0; p < kPlaces; ++p)
        if (g_slot[p].at == target) place = p;
    if (g_test_refuse || (g_test_refuse_place >= 0 && place == g_test_refuse_place)) return KILN_ERR_UNAVAILABLE;
    ++g_test_installs;
    static std::atomic<uint64_t> next_h{1};
    if (out) *out = next_h.fetch_add(1, std::memory_order_relaxed);
    return KILN_OK;
}

void rebuild_gf() {
    kiln::gate::GameFunctionsEnv env{};
    env.side = KILN_SIDE_CLIENT;  // allows all 5 pacing taps including client-only messageWait
    env.resolve_symbol = &test_resolve_cb;
    env.feature_on = &test_feature_cb;
    env.install_tap_hook = &test_install_tap_cb;
    g_test_core = std::make_unique<kiln::gate::GameFunctionsCore>(env);
    gf::bind(g_test_core->table());
}

void fire_loop_wait(KilnRegisters& r) { gf::pacing::loopWait::tap_loopWait::trigger_for_test(r); }
void fire_message_wait(KilnRegisters& r) { gf::pacing::messageWait::tap_messageWait::trigger_for_test(r); }
void fire_server_wait(KilnRegisters& r) { gf::pacing::serverWait::tap_serverWait::trigger_for_test(r); }
void fire_default_workers(KilnRegisters& r) { gf::pacing::defaultWorkers::tap_defaultWorkers::trigger_for_test(r); }
void fire_background_workers(KilnRegisters& r) { gf::pacing::backgroundWorkers::tap_backgroundWorkers::trigger_for_test(r); }

struct Seen {
    int loop_calls = 0, server_calls = 0;
    KilnPacingLoopWait last{};
    uint64_t server_in = 0, server_out = 0;
    bool server_write = false;
} seen;

int receiver_a, receiver_b;
std::atomic<int> wrong_receiver{0};
void KILN_CALL loop_a(const KilnPacingLoopWait*, void* user) { if (user != &receiver_a) ++wrong_receiver; }
void KILN_CALL loop_b(const KilnPacingLoopWait*, void* user) { if (user != &receiver_b) ++wrong_receiver; }
void KILN_CALL server_a(uint64_t*, void* user) { if (user != &receiver_a) ++wrong_receiver; }
void KILN_CALL server_b(uint64_t*, void* user) { if (user != &receiver_b) ++wrong_receiver; }

void KILN_CALL on_loop(const KilnPacingLoopWait* w, void* user) {
    ++static_cast<Seen*>(user)->loop_calls;
    static_cast<Seen*>(user)->last = *w;
}
void KILN_CALL on_server(uint64_t* wait, void* user) {
    auto* s = static_cast<Seen*>(user);
    ++s->server_calls;
    s->server_in = *wait;
    if (s->server_write) *wait = s->server_out;
}

void reset(bool server) {
    for (auto& s : g_slot) s = Slot{};
    g_test_syms.clear();
    rebuild_gf();
    g_server = server;
    g_armed = 0;
    g_cap_default = g_cap_background = 0;
    g_tasks_started = false;
    g_loop_calls = g_server_calls = 0;
    g_test_refuse = false;
    g_test_refuse_place = -1;
    g_test_installs = 0;
    seen = Seen{};
    t_set_receiver(&on_loop, &on_server, &seen);
}

void find_all() {
    static const char* const kSyms[kPlaces] = {
        "pacing/LoopWait", "pacing/MessageWait", "pacing/ServerWait", "pacing/DefaultWorkers", "pacing/BackgroundWorkers",
    };
    uintptr_t at = 0x1000;
    for (int p = 0; p < kPlaces; ++p) {
        at += 0x100;
        g_test_syms[kSyms[p]] = at;
        g_slot[p].found = true;
        g_slot[p].at = at;
    }
    rebuild_gf();
}
}  // namespace

int main() {
    // Kiln.Api's mirror (Services/PacingNative.cs) checks the same sizes.
    static_assert(sizeof(KilnPacingLoopWait) == 24 && sizeof(KilnPacingStatus) == 48 && sizeof(KilnPacingApi) == 48);

    // Nothing found: nothing arms, nothing is promised.
    reset(true);
    check(t_sites() == 0, "a build with no place reports no site");
    check(t_arm(KILN_PACING_LOOP_WAIT | KILN_PACING_SERVER_WAIT) == 0 && g_test_installs == 0, "arming a place the build lacks installs nothing");
    check(t_cap_task_workers(4, 4) == KILN_ERR_UNAVAILABLE, "caps without the places are unavailable");

    // Found: no hook is in until it is asked for.
    reset(true);
    find_all();
    check(t_sites() == (KILN_PACING_LOOP_WAIT | KILN_PACING_MESSAGE_WAIT | KILN_PACING_SERVER_WAIT | KILN_PACING_TASK_WORKERS), "all places found on a server");
    check(g_test_installs == 0, "no hook goes in before something asks");
    {
        KilnRegisters empty{};
        fire_loop_wait(empty);
    }
    check(seen.loop_calls == 0, "a hook that is not armed does not call the receiver");

    // Loop wait: ms from r9d, the time left from rbx; the client's message wait reads r8d.
    check(t_arm(KILN_PACING_LOOP_WAIT) == KILN_PACING_LOOP_WAIT && g_test_installs == 1, "arming the loop wait installs one hook");
    KilnRegisters c{};
    c.r9 = 0xFFFFFFFF00000028ull;  // the upper half of r9 is not the wait
    c.r8 = 7;
    c.rbx = 39'900'000;
    fire_loop_wait(c);
    check(seen.loop_calls == 1 && seen.last.ms == 40 && seen.last.left_ns == 39'900'000 && seen.last.kind == KILN_PACING_KIND_HANDLES && seen.last.size == sizeof(KilnPacingLoopWait),
          "the loop wait hands over r9d and rbx");
    c.rbx = static_cast<uint64_t>(-5);
    fire_loop_wait(c);
    check(seen.last.left_ns == -5, "a deadline that has passed is a negative time left");
    fire_message_wait(c);
    check(seen.loop_calls == 2, "the message wait is not armed yet: its hook does not call");
    check(t_arm(KILN_PACING_LOOP_WAIT | KILN_PACING_MESSAGE_WAIT) == (KILN_PACING_LOOP_WAIT | KILN_PACING_MESSAGE_WAIT) && g_test_installs == 2, "arming the message wait adds a hook, the first stays");
    fire_message_wait(c);
    check(seen.loop_calls == 3 && seen.last.ms == 7 && seen.last.kind == KILN_PACING_KIND_MESSAGES, "the message wait reads r8d");
    check(t_arm(KILN_PACING_LOOP_WAIT | KILN_PACING_MESSAGE_WAIT) != 0 && g_test_installs == 2, "arming again installs nothing new");
    check(t_arm(0) == 0, "disarming returns no site");
    fire_loop_wait(c);
    check(seen.loop_calls == 3, "disarmed: the hook (still in) calls nothing");
    check(g_slot[kLoop].hooked, "the hook stays in once armed");

    // Server wait: the receiver may rewrite r9; what it writes is clamped.
    check(t_arm(KILN_PACING_SERVER_WAIT) == KILN_PACING_SERVER_WAIT, "arming the server wait");
    KilnRegisters s{};
    s.r9 = 1'000'000;
    fire_server_wait(s);
    check(seen.server_calls == 1 && seen.server_in == 1'000'000 && s.r9 == 1'000'000, "a receiver that leaves the wait leaves r9 alone");
    seen.server_write = true;
    seen.server_out = 2'000'000;
    fire_server_wait(s);
    check(s.r9 == 2'000'000, "a receiver that doubles the wait doubles r9");
    seen.server_out = 5'000'000'000ull;
    fire_server_wait(s);
    check(s.r9 == KILN_PACING_MAX_WAIT_NS, "a wild wait is clamped to the maximum");
    s.r9 = 1'000'000;
    seen.server_out = ~0ull;  // -1 as the game's signed ns
    fire_server_wait(s);
    check(s.r9 == 1'000'000, "a negative wait is garbage: the game's pick stays");
    seen.server_out = 0;
    fire_server_wait(s);
    check(s.r9 == KILN_PACING_MIN_WAIT_NS, "zero is raised to the floor (no busy spin)");
    t_arm(0);
    s.r9 = 40'000'000;
    seen.server_out = 5;
    fire_server_wait(s);
    check(s.r9 == 40'000'000 && seen.server_calls == 5, "disarmed: r9 untouched");

    // A refused hook drops the place: found shrinks, nothing is delivered.
    reset(true);
    find_all();
    g_test_refuse = true;
    check(t_arm(KILN_PACING_LOOP_WAIT | KILN_PACING_SERVER_WAIT) == 0, "a refused hook arms nothing");
    check((t_sites() & (KILN_PACING_LOOP_WAIT | KILN_PACING_SERVER_WAIT)) == 0 && (t_sites() & KILN_PACING_MESSAGE_WAIT) != 0, "the refused places leave the found set, the others stay");
    KilnPacingStatus st{};
    st.size = sizeof st;
    check(t_status(&st) == KILN_OK && (st.refused & KILN_PACING_LOOP_WAIT) && (st.refused & KILN_PACING_SERVER_WAIT) && st.hooked == 0, "status names what was refused");
    g_test_refuse = false;
    check(t_arm(KILN_PACING_LOOP_WAIT) == 0, "a refused place is not retried");

    // A multi-group request must not report success or publish a partial cap after a refused hook.
    reset(true);
    find_all();
    g_slot[kBackgroundWorkers].refused = true;
    check((t_sites() & KILN_PACING_TASK_WORKERS) == 0, "a refused worker hook drops the combined worker capability");
    check(t_cap_task_workers(4, 3) == KILN_ERR_UNAVAILABLE && g_cap_default == 0 && g_cap_background == 0,
          "a refused worker hook refuses the whole request without changing either cap");

    reset(true);
    find_all();
    g_test_refuse_place = kBackgroundWorkers;
    check(t_cap_task_workers(4, 3) == KILN_ERR_UNAVAILABLE && g_cap_default == 0 && g_cap_background == 0,
          "failure installing the second worker hook cannot apply the first cap alone");
    check((t_sites() & KILN_PACING_TASK_WORKERS) == 0, "a failed worker install drops the combined capability");

    // Task workers: the lowest cap wins, a cap only lowers the game's own limit, both groups are separate.
    reset(true);
    find_all();
    check(t_cap_task_workers(0, 0) == KILN_ERR_INVALID_ARGUMENT, "two zero caps are no request");
    check(t_cap_task_workers(4, 0) == KILN_OK && g_cap_default == 4 && g_cap_background == 0 && g_test_installs == 1, "a default cap installs the default hook only");
    check(t_cap_task_workers(6, 2) == KILN_OK && g_cap_default == 4 && g_cap_background == 2 && g_test_installs == 2, "the lowest cap wins per group");
    check(t_cap_task_workers(3, 9) == KILN_OK && g_cap_default == 3 && g_cap_background == 2, "a lower cap replaces a higher one, never the reverse");
    check(t_cap_task_workers(1000, 1000) == KILN_OK && g_cap_default == 3 && g_cap_background == 2, "a huge cap is no change");
    KilnRegisters w{};
    w.rax = 10;
    fire_default_workers(w);
    check(w.rax == 3, "the hook lowers the default group's limit (10 -> 3)");
    w.rax = 2;
    fire_default_workers(w);
    check(w.rax == 2, "a limit already below the cap stays");
    w.rax = 8;
    fire_background_workers(w);
    check(w.rax == 2, "the background group has its own cap (8 -> 2)");
    check(g_tasks_started, "the pools' start is seen when the hook runs");
    check(t_cap_task_workers(1, 1) == KILN_ERR_UNAVAILABLE, "after the pools started a cap is refused");
    check(t_status(&st) == KILN_OK && st.task_system_started == 1 && st.default_cap == 3 && st.background_cap == 2, "status shows the caps and the start");

    // A cap that lowers nothing in a group the hook never saw is a no-op for that group.
    reset(true);
    find_all();
    t_cap_task_workers(0, 5);
    w.rax = 12;
    fire_default_workers(w);
    check(w.rax == 12, "a group with no cap is left to the game");

    // A client has no worker caps, whatever sigdb resolved.
    reset(false);
    find_all();
    check((t_sites() & KILN_PACING_TASK_WORKERS) == 0 && (t_sites() & KILN_PACING_MESSAGE_WAIT) != 0, "a client has the message wait and no worker caps");
    check(t_cap_task_workers(4, 4) == KILN_ERR_UNAVAILABLE, "worker caps are refused on a client");

    // Only the worker places found on a server means the caps need both groups.
    reset(true);
    g_slot[kDefaultWorkers].found = true;
    g_slot[kDefaultWorkers].at = 0x2000;
    check((t_sites() & KILN_PACING_TASK_WORKERS) == 0, "one worker place alone is no cap");

    // A receiver may be replaced while loops are running: its callback and user must come from the same binding.
    reset(true);
    find_all();
    t_set_receiver(&loop_a, &server_a, &receiver_a);
    t_arm(KILN_PACING_LOOP_WAIT | KILN_PACING_SERVER_WAIT);
    std::atomic<bool> run{true};
    std::atomic<int> deliveries{0};
    std::thread reader([&] {
        KilnRegisters regs{};
        regs.r9 = 1'000'000;
        while (run.load()) {
            fire_loop_wait(regs);
            fire_server_wait(regs);
            ++deliveries;
        }
    });
    while (deliveries.load() == 0) std::this_thread::yield();
    for (int i = 0; i < 100'000; ++i) {
        if (i & 1) t_set_receiver(&loop_a, &server_a, &receiver_a);
        else t_set_receiver(&loop_b, &server_b, &receiver_b);
    }
    run = false;
    reader.join();
    check(deliveries > 0 && wrong_receiver == 0, "concurrent receiver replacement never mixes callback and user");
    const auto loops = g_loop_calls.load(), servers = g_server_calls.load();
    t_set_receiver(nullptr, nullptr, nullptr);
    fire_loop_wait(c);
    fire_server_wait(s);
    check(g_loop_calls == loops && g_server_calls == servers, "clearing the receiver stops new deliveries with hooks left in place");

    std::printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}
