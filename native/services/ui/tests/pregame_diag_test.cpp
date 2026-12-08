// SPDX-License-Identifier: MIT
// Host test of pregame_diag.h: PreGame WM_ACTIVATE(WA_INACTIVE) / foreground-window-class transition tracking (up to 4
// logs, no spam after 4) and first non-capture pad hide attribution formatting.
#include "../pregame_diag.h"

#include <cstdio>
#include <string>

using namespace kui::pregame_diag;
using kui::procwin::Foreground;

namespace {
int g_fails = 0, g_checks = 0;

void check(bool ok, const char* what, const std::string& got = {}) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok && !got.empty()) std::printf("  got: %s\n", got.c_str());
    ++g_checks;
    if (!ok) ++g_fails;
}

bool has(const std::string& s, const char* part) { return s.find(part) != std::string::npos; }

void wm_activate_inactive_and_cap_at_4() {
    FocusTracker t;
    // Ignored outside PreGame, and must not consume the 4-entry PreGame log budget.
    check(t.on_wm_activate_inactive(false, Foreground::Process, "AdvancedTerrainEditWnd").empty(),
          "non-PreGame WM_ACTIVATE(WA_INACTIVE) is ignored");
    check(!t.done() && t.logged == 0, "non-PreGame does not consume cap");

    const auto l1 = t.on_wm_activate_inactive(true, Foreground::Process, "AdvancedTerrainEditWnd");
    check(has(l1, "PreGame focus (1/4)") && has(l1, "WM_ACTIVATE(WA_INACTIVE)") &&
              has(l1, "another window of the game's process (AdvancedTerrainEditWnd)"),
          "1st PreGame WM_ACTIVATE(WA_INACTIVE) names same-process class", l1);

    // Control characters in class name are sanitized; external class/title is never leaked.
    const auto l2 = t.on_wm_activate_inactive(true, Foreground::Process, "Mod\nTool\tWnd");
    check(has(l2, "PreGame focus (2/4)") && has(l2, "(Mod?Tool?Wnd)") && !has(l2, "\n"),
          "control characters in foreground class are sanitized", l2);

    const auto l3 = t.on_wm_activate_inactive(true, Foreground::Other, "PrivateBrowserTitle");
    check(has(l3, "PreGame focus (3/4)") && has(l3, "a window of another program") && !has(l3, "PrivateBrowserTitle"),
          "external foreground window hides external class/title", l3);

    const auto l4 = t.on_wm_activate_inactive(true, Foreground::None, "");
    check(has(l4, "PreGame focus (4/4)") && has(l4, "none"), "4th transition still logs", l4);
    check(t.done(), "tracker marks done after 4th log");

    const auto l5 = t.on_wm_activate_inactive(true, Foreground::Process, "FifthWnd");
    check(l5.empty() && t.logged == 4, "5th+ PreGame WM_ACTIVATE(WA_INACTIVE) does not spam", l5);
}

void foreground_transitions_dedup_and_initial_steal() {
    FocusTracker t;
    // Game window initially in foreground logs nothing.
    check(t.on_foreground(true, Foreground::Game, "Enshrouded").empty(),
          "initial game-window foreground logs nothing");

    // WM_ACTIVATE(WA_INACTIVE) logs once; immediate foreground poll on the same window does not double-count.
    const auto a1 = t.on_wm_activate_inactive(true, Foreground::Process, "AdvancedTerrainEditWnd");
    check(has(a1, "(1/4)"), "WM_ACTIVATE(WA_INACTIVE) takes slot 1", a1);
    check(t.on_foreground(true, Foreground::Process, "AdvancedTerrainEditWnd").empty(),
          "immediate foreground check on same class does not duplicate slot 1");

    // Returning to the game window and moving to another class logs transitions 2..4, then stops.
    const auto c2 = t.on_foreground(true, Foreground::Game, "");
    check(has(c2, "(2/4)") && has(c2, "foreground changed to the game window"),
          "transition back to game window logs", c2);

    const auto c3 = t.on_foreground(true, Foreground::Process, "TerrainPaletteWnd");
    check(has(c3, "(3/4)") && has(c3, "(TerrainPaletteWnd)"),
          "transition to another same-process class logs", c3);

    const auto c4 = t.on_foreground(true, Foreground::Other, "");
    check(has(c4, "(4/4)") && has(c4, "a window of another program"),
          "4th foreground transition logs", c4);

    check(t.on_foreground(true, Foreground::Game, "").empty(),
          "5th foreground transition does not spam");

    // Fresh tracker where another in-process window already holds foreground at PreGame entry.
    FocusTracker stolen;
    const auto s1 = stolen.on_foreground(true, Foreground::Process, "EarlyPopupWnd");
    check(has(s1, "(1/4)") && has(s1, "initial foreground is another window of the game's process (EarlyPopupWnd)"),
          "initial stolen foreground is logged on first PreGame observation", s1);
}

void pad_hide_owner_formatting() {
    const auto key_mod = format_pad_hide(0, 0x1000u, PadKeeper{PadKeepKind::KeySub, 42, 0x20Cu}, "mod:badpad");
    check(has(key_mod, "controller 0") && has(key_mod, "kept=0x1000") && has(key_mod, "vk=0x20c") &&
              has(key_mod, "mod:badpad") && has(key_mod, "key subscriber"),
          "key subscriber pad hide includes resolved mod id", key_mod);

    const auto owned_mod = format_pad_hide(1, 0x2000u, PadKeeper{PadKeepKind::OwnedOffer, 99, 0x20Du}, "native-plugin");
    check(has(owned_mod, "controller 1") && has(owned_mod, "native-plugin") && has(owned_mod, "owning subscriber"),
          "owning subscriber offer includes resolved owner id", owned_mod);

    const auto fallback = format_pad_hide(2, 0x0010u, PadKeeper{PadKeepKind::OwnedRoute, 77, 0x204u}, nullptr);
    check(has(fallback, "owner 77") && has(fallback, "owning subscriber"),
          "unresolved owner falls back to numeric owner id", fallback);

    const auto chat = format_pad_hide(0, 0x4000u, PadKeeper{PadKeepKind::Chat, 0, 0x20Eu}, nullptr);
    check(has(chat, "kiln.chat (chat pad)"), "chat pad hide identifies kiln.chat", chat);

    const auto kiln = format_pad_hide(0, 0x1000u, PadKeeper{PadKeepKind::KeySub, 0, 0x20Cu}, nullptr);
    check(has(kiln, "kiln (owner 0)"), "owner 0 key subscriber identifies kiln", kiln);
}
}  // namespace

int main() {
    wm_activate_inactive_and_cap_at_4();
    foreground_transitions_dedup_and_initial_steal();
    pad_hide_owner_formatting();
    std::printf("pregame_diag_test: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails == 0 ? 0 : 1;
}
