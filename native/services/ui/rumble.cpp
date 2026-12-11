// SPDX-License-Identifier: MIT
// gate: exempt process plumbing (XInputSetState of the XInput library the game loaded: an OS controller call, no game memory or game function)
// kiln.ui.input's controller rumble (kiln_ui_input.h rumble_play .. game_rumble; since 0.2.0-dev.32.37, mod API 0.2.56;
// kiln#251). Enshrouded on PC never sets the controllers' motors (its vibration is sound-driven and its PC build has
// that output off, docs/re/pad-rumble.md), so Kiln does: rumble_mix.h keeps the effects and what each controller's
// motors run at; this file calls XInputSetState when that changes (a play, a stop, an end, a fade's step).
//
// Which XInputSetState: the export of the XInput library the game's polls go through (input.cpp xinput_poll; before the
// first poll, or with the overlay's drawing off and so no XInput hook, the first of xinput1_4, xinput1_3 and xinput9_1_0
// loaded, the game's own order), looked up at each call and called at its entry. A hook there (Steam Input's, which maps
// its virtual pads, or another loader's) gets Kiln's call as it gets the game's polls. Kiln never hooks XInputSetState.
//
// Time: a thread-pool timer wakes at the next change (rumble_mix.h next_change: an end, or every kFadeStepMs while a
// fade runs). Every call runs under g_mu, XInputSetState included, so two changes never reach a pad out of order.
#include <windows.h>

#include <cmath>
#include <mutex>

#include "rumble_mix.h"
#include "ui.h"

namespace kui {
namespace {

constexpr uint32_t kFadeStepMs = 25;  // a fade's motors step 40 times a second
constexpr uint32_t kNeverCalled = 0xFFFFFFFFu;

const wchar_t* const kDlls[3] = {L"xinput1_4.dll", L"xinput1_3.dll", L"xinput9_1_0.dll"};

struct Vibration {  // XINPUT_VIBRATION
    WORD left, right;
};
using SetStateFn = DWORD(WINAPI*)(DWORD, Vibration*);

std::mutex g_mu;
rumble::Mix g_mix;    // under g_mu
rumble::Sent g_sent;  // under g_mu
uint32_t g_last_result[rumble::kControllers] = {kNeverCalled, kNeverCalled, kNeverCalled, kNeverCalled};  // under g_mu
uint64_t g_sets[rumble::kControllers] = {};  // under g_mu
PTP_TIMER g_timer = nullptr;                 // under g_mu
bool g_exited = false;                       // under g_mu: rumble_exit ran; nothing starts again
bool g_failed_said = false;                  // under g_mu

std::atomic<uint32_t> g_game_on{0};
std::atomic<float> g_game_strength{1.f};

// The XInputSetState to call now (see the top); nullptr when no XInput library is loaded.
SetStateFn set_state_fn() {
    const int polled = input_xinput_poll_dll();
    auto from = [](const wchar_t* dll) -> SetStateFn {
        HMODULE m = GetModuleHandleW(dll);
        return m ? reinterpret_cast<SetStateFn>(reinterpret_cast<void*>(GetProcAddress(m, "XInputSetState"))) : nullptr;
    };
    if (polled >= 0 && polled < 3)
        if (SetStateFn f = from(kDlls[polled])) return f;
    for (const wchar_t* dll : kDlls)
        if (SetStateFn f = from(dll)) return f;
    return nullptr;
}

void send_locked(uint32_t c, rumble::Motors m) {
    SetStateFn f = set_state_fn();
    if (!f) {
        g_sent.sent(c, m, false);
        return;
    }
    Vibration v{rumble::speed(m.low), rumble::speed(m.high)};
    DWORD r = ERROR_GEN_FAILURE;
    __try {
        r = f(c, &v);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        r = ERROR_GEN_FAILURE;
    }
    ++g_sets[c];
    g_last_result[c] = r;
    g_sent.sent(c, m, r == ERROR_SUCCESS);
    if (r != ERROR_SUCCESS && r != ERROR_DEVICE_NOT_CONNECTED && !g_failed_said) {
        g_failed_said = true;
        logf(KILN_LOG_WARN, "ui: rumble: XInputSetState(%u) answered %lu (said once)", c, static_cast<unsigned long>(r));
    }
}

void CALLBACK on_timer(PTP_CALLBACK_INSTANCE, void*, PTP_TIMER);

// Ends what ended, sends what changed, and sets the timer for the next change. Under g_mu.
void tick_locked() {
    const uint64_t now = GetTickCount64();
    g_mix.expire(now);
    for (uint32_t c = 0; c < rumble::kControllers; ++c) {
        const rumble::Motors m = g_mix.motors(c, now);
        if (g_sent.differs(c, m)) send_locked(c, m);
    }
    const uint64_t next = g_exited ? 0 : g_mix.next_change(now, kFadeStepMs);
    if (!g_timer) {
        if (!next) return;
        g_timer = CreateThreadpoolTimer(&on_timer, nullptr, nullptr);
        if (!g_timer) {
            logf(KILN_LOG_WARN, "ui: rumble: no thread-pool timer (%lu): effects end at the next rumble call",
                 static_cast<unsigned long>(GetLastError()));
            return;
        }
    }
    if (!next) {
        SetThreadpoolTimer(g_timer, nullptr, 0, 0);  // nothing ends by itself: no wake
        return;
    }
    // relative due time in 100 ns units (negative)
    const uint64_t wait_ms = next > now ? next - now : 1;
    ULARGE_INTEGER due;
    due.QuadPart = static_cast<ULONGLONG>(-static_cast<LONGLONG>(wait_ms * 10000));
    FILETIME ft;
    ft.dwLowDateTime = due.LowPart;
    ft.dwHighDateTime = due.HighPart;
    SetThreadpoolTimer(g_timer, &ft, 0, 1);
}

void CALLBACK on_timer(PTP_CALLBACK_INSTANCE, void*, PTP_TIMER) {
    std::lock_guard lk(g_mu);
    tick_locked();
}

}  // namespace

KilnResult rumble_play(KilnOwner owner, const KilnUiRumble* r, KilnHandle* out) {
    if (out) *out = 0;
    if (!r || !out || r->size < sizeof(KilnUiRumble)) return KILN_ERR_INVALID_ARGUMENT;
    if (r->controller > 3 && r->controller != KILN_UI_PAD_ACTIVE) return KILN_ERR_INVALID_ARGUMENT;
    if (!std::isfinite(r->low) || !std::isfinite(r->high)) return KILN_ERR_INVALID_ARGUMENT;
    if (r->flags & ~static_cast<uint32_t>(KILN_UI_RUMBLE_FADE)) return KILN_ERR_INVALID_ARGUMENT;
    if ((r->flags & KILN_UI_RUMBLE_FADE) && r->duration_ms == 0) return KILN_ERR_INVALID_ARGUMENT;
    if (owner_gone(owner)) return KILN_ERR_REVOKED;
    if (!set_state_fn()) return KILN_ERR_UNAVAILABLE;
    const uint32_t c = r->controller == KILN_UI_PAD_ACTIVE ? input_rumble_active_pad() : r->controller;
    std::lock_guard lk(g_mu);
    if (g_exited) return KILN_ERR_UNAVAILABLE;
    *out = g_mix.play(owner, c, r->low, r->high, GetTickCount64(), r->duration_ms, r->flags);
    tick_locked();
    return KILN_OK;
}

KilnResult rumble_stop(KilnHandle h) {
    if (!h) return KILN_ERR_NOT_FOUND;
    std::lock_guard lk(g_mu);
    const uint64_t now = GetTickCount64();
    const bool live = g_mix.playing(h, now);
    g_mix.stop(h);
    tick_locked();
    return live ? KILN_OK : KILN_ERR_NOT_FOUND;
}

uint32_t rumble_stop_owner(KilnOwner owner) {
    if (!owner) return 0;
    std::lock_guard lk(g_mu);
    g_mix.expire(GetTickCount64());
    const size_t n = g_mix.stop_owner(owner);
    if (n) tick_locked();
    return static_cast<uint32_t>(n);
}

void rumble_owner_retired(KilnOwner owner) { rumble_stop_owner(owner); }

KilnResult rumble_state(uint32_t controller, KilnUiRumbleState* out) {
    if (!out || out->size < sizeof(KilnUiRumbleState) || controller > 3) return KILN_ERR_INVALID_ARGUMENT;
    const bool xinput = set_state_fn() != nullptr;
    std::lock_guard lk(g_mu);
    const rumble::Motors m = g_sent.last(controller);
    out->controller = controller;
    out->low = m.low;
    out->high = m.high;
    out->effects = g_mix.count(controller, GetTickCount64());
    out->last_result = g_last_result[controller];
    out->sets = g_sets[controller];
    return xinput ? KILN_OK : KILN_ERR_UNAVAILABLE;
}

KilnResult rumble_set_game(uint32_t on, float strength) {
    if (!std::isfinite(strength)) return KILN_ERR_INVALID_ARGUMENT;
    g_game_strength.store(strength < 0.f ? 0.f : strength > 2.f ? 2.f : strength, std::memory_order_relaxed);
    g_game_on.store(on ? 1u : 0u, std::memory_order_release);
    return KILN_OK;
}

uint32_t rumble_game(float* strength) {
    if (strength) *strength = g_game_strength.load(std::memory_order_relaxed);
    return g_game_on.load(std::memory_order_acquire);
}

void rumble_exit() {
    std::lock_guard lk(g_mu);
    g_exited = true;
    g_mix.stop_owner(0);
    if (g_timer) SetThreadpoolTimer(g_timer, nullptr, 0, 0);  // not waited for or closed: the process is ending
    if (g_sent.any_running()) tick_locked();                   // every running motor to 0
}

}  // namespace kui
