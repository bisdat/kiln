// SPDX-License-Identifier: MIT
// kiln.ui: PreGame focus-loss/foreground diagnostics (up to 4 transitions, no spam after) and first non-capture pad
// hide attribution (subscriber owner id, for kiln.log reports).
// Plain C++20 logic tested on the host (tests/pregame_diag_test.cpp).
#pragma once
#include <cstdint>
#include <cstdio>
#include <string>

#include "process_windows.h"

namespace kui::pregame_diag {

inline constexpr uint32_t kMaxFocusLogs = 4;

enum class PadKeepKind : uint8_t {
    None = 0,
    OwnedRoute = 1,
    OwnedOffer = 2,
    Chat = 3,
    KeySub = 4,
};

struct PadKeeper {
    PadKeepKind kind = PadKeepKind::None;
    uint64_t owner = 0;
    uint32_t vk = 0;
};

struct FocusTracker {
    uint32_t logged = 0;
    bool have_fg = false;
    procwin::Foreground last_where = procwin::Foreground::None;
    std::string last_cls;

    // Formats target/foreground window description using procwin privacy rules (never external window titles/classes).
    static std::string describe_fg(procwin::Foreground where, const std::string& fg_cls) {
        switch (where) {
            case procwin::Foreground::Game: return "the game window";
            case procwin::Foreground::Process: return "another window of the game's process (" + procwin::clean(fg_cls) + ")";
            case procwin::Foreground::Other: return "a window of another program";
            case procwin::Foreground::None: return "none";
        }
        return "none";
    }

    // Call during PreGame on WM_ACTIVATE(WA_INACTIVE). Returns formatted log text (empty if outside PreGame or cap >= 4 reached).
    std::string on_wm_activate_inactive(bool pregame, procwin::Foreground where, const std::string& fg_cls) {
        if (!pregame || logged >= kMaxFocusLogs) return {};
        const std::string cleaned = where == procwin::Foreground::Process ? procwin::clean(fg_cls) : std::string();
        have_fg = true;
        last_where = where;
        last_cls = cleaned;
        ++logged;
        char head[128];
        std::snprintf(head, sizeof head, "PreGame focus (%u/%u): WM_ACTIVATE(WA_INACTIVE), foreground is ",
                      logged, kMaxFocusLogs);
        return std::string(head) + describe_fg(where, cleaned);
    }

    // Call during PreGame when focus/foreground state is observed. Logs only genuine transitions (or an initial
    // stolen foreground at PreGame entry), capped at kMaxFocusLogs, deduplicating WM_ACTIVATE(WA_INACTIVE) transitions.
    std::string on_foreground(bool pregame, procwin::Foreground where, const std::string& fg_cls) {
        if (!pregame || logged >= kMaxFocusLogs) return {};
        const std::string cleaned = where == procwin::Foreground::Process ? procwin::clean(fg_cls) : std::string();
        if (!have_fg) {
            have_fg = true;
            last_where = where;
            last_cls = cleaned;
            if (where == procwin::Foreground::Game || where == procwin::Foreground::None) return {};
            ++logged;
            char head[128];
            std::snprintf(head, sizeof head, "PreGame focus (%u/%u): initial foreground is ", logged, kMaxFocusLogs);
            return std::string(head) + describe_fg(where, cleaned);
        }
        if (where == last_where && (where != procwin::Foreground::Process || cleaned == last_cls)) return {};
        last_where = where;
        last_cls = cleaned;
        ++logged;
        char head[128];
        std::snprintf(head, sizeof head, "PreGame focus (%u/%u): foreground changed to ", logged, kMaxFocusLogs);
        return std::string(head) + describe_fg(where, cleaned);
    }

    bool done() const { return logged >= kMaxFocusLogs; }
};

// Formats the first non-capture pad hide log line with the resolved subscriber owner name (or fallback).
inline std::string format_pad_hide(uint32_t controller, uint32_t kept, const PadKeeper& keeper,
                                   const char* resolved_owner_id) {
    std::string who;
    if (keeper.kind == PadKeepKind::Chat) {
        who = "kiln.chat (chat pad)";
    } else if (resolved_owner_id && resolved_owner_id[0]) {
        who = procwin::clean(resolved_owner_id);
    } else if (keeper.owner != 0) {
        char buf[64];
        std::snprintf(buf, sizeof buf, "owner %llu", static_cast<unsigned long long>(keeper.owner));
        who = buf;
    } else if (keeper.kind == PadKeepKind::KeySub) {
        who = "kiln (owner 0)";
    } else if (keeper.kind == PadKeepKind::OwnedRoute || keeper.kind == PadKeepKind::OwnedOffer) {
        who = "owner 0 (orphan/kiln)";
    } else {
        who = "unknown";
    }

    const char* source = keeper.kind == PadKeepKind::OwnedRoute || keeper.kind == PadKeepKind::OwnedOffer
                             ? "owning subscriber"
                             : keeper.kind == PadKeepKind::Chat ? "chat pad"
                             : keeper.kind == PadKeepKind::KeySub ? "key subscriber"
                                                                  : "subscriber";
    char buf[256];
    std::snprintf(buf, sizeof buf,
                  "pad hide (non-capture): controller %u kept=0x%x vk=0x%x by %s (%s)",
                  controller, kept, keeper.vk, who.c_str(), source);
    return std::string(buf);
}

}  // namespace kui::pregame_diag
