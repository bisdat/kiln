// SPDX-License-Identifier: MIT
// kiln.ui: the player's switch for the overlay's drawing in kiln.json (overlay_guard.cpp reads it at start; host test
// tests/overlay_mode_test.cpp). No windows.h.
//
//   "ui": { "overlay": "off" }   the overlay's drawing is off, as with KILN_UI_OVERLAY=0: key bindings, the Mods entry,
//                                mods' native menu rows and kiln.ui.tick keep working (docs/kiln/ui.md)
//   "ui": { "overlay": "auto" }  Kiln decides (the default): on, unless Streamline, OptiScaler or the crash guard says off
//   "ui": { "overlay": "on" }    (0.2.0-dev.31.25) the drawing on whatever Kiln would decide, as with KILN_UI_OVERLAY=1:
//                                next to NVIDIA Streamline and OptiScaler, and after a start the crash guard counted
//                                (overlay_guard.cpp: the attempt is recorded, a death in it counted, and the next start
//                                with the setting still on tries again). The player's choice, at their own risk.
//
// Steam's launch options on Windows cannot set an environment variable for the game, so KILN_UI_OVERLAY is out of a
// Windows player's reach; the launcher writes this one (Settings, Advanced, Kiln's file: "Kiln's overlay"; Settings,
// Graphics and the Play page: "Draw Kiln's overlay anyway" next to Streamline or OptiScaler). KILN_UI_OVERLAY, where it
// is set (0 or 1), wins.
#pragma once
#include <algorithm>
#include <cstdint>
#include <string>
#include <string_view>

#include "nlohmann/json.hpp"

namespace kui {

// Strip trailing commas before ] or } (keeping strings and // /* */ comments intact) so keybinds.json matches System.Text.Json.
inline std::string strip_trailing_commas(std::string_view text) {
    const auto space = [](char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    const auto comment_end = [&](size_t i) -> size_t {
        if (i + 1 >= text.size() || text[i] != '/') return i;
        if (text[i + 1] == '/') return std::min(text.find_first_of(std::string_view("\n\r\0", 3), i), text.size());
        if (text[i + 1] != '*') return i;
        const size_t end = text.find("*/", i + 2);
        return end == std::string_view::npos ? text.size() : end + 2;
    };
    const auto significant = [&](size_t i) {
        for (;;) {
            if (i < text.size() && space(text[i])) ++i;
            else if (const size_t end = comment_end(i); end != i) i = end;
            else return i;
        }
    };
    std::string out;
    out.reserve(text.size());
    char prev = 0;
    for (size_t i = 0; i < text.size();) {
        const char ch = text[i];
        if (ch == '"') {
            size_t end = i + 1;
            while (end < text.size() && text[end] != '"') end += text[end] == '\\' ? 2 : 1;
            end = std::min(end + 1, text.size());
            out.append(text.substr(i, end - i));
            prev = '"';
            i = end;
        } else if (const size_t end = comment_end(i); end != i) {
            out.append(text.substr(i, end - i));
            i = end;
        } else if (ch == ',' && prev != '[' && prev != '{' && prev != ',' && significant(i + 1) < text.size() &&
                   (text[significant(i + 1)] == ']' || text[significant(i + 1)] == '}')) {
            ++i;
        } else {
            out.push_back(ch);
            if (!space(ch)) prev = ch;
            ++i;
        }
    }
    return out;
}

// kiln.json's text -> choose_overlay_mode's `setting`: 0 for "off", 1 for "on", -1 (Kiln decides) for "auto", for
// anything else (the values are exact: "ON", true and 1 are not "on"), and for a file, section or key that is missing or
// not readable. Comments allowed, as the core reads kiln.json.
inline int overlay_setting(std::string_view kiln_json) {
    try {
        const auto doc = nlohmann::json::parse(kiln_json.begin(), kiln_json.end(), nullptr, false, true);
        if (!doc.is_object()) return -1;
        const auto ui = doc.find("ui");
        if (ui == doc.end() || !ui->is_object()) return -1;
        const auto v = ui->find("overlay");
        if (v == ui->end() || !v->is_string()) return -1;
        const auto& value = v->get_ref<const std::string&>();
        return value == "off" ? 0 : value == "on" ? 1 : -1;
    } catch (...) {
        return -1;
    }
}

// <config>/keybinds.json "bindings"."kiln.menu": true unless explicitly rebound away from "Insert".
// Matches KeyBindings.MenuKey: "", "None", "Wheel*", "Pad:*" fall back to Insert; "Key45" is VK_INSERT (0x2D).
inline bool menu_key_is_insert(std::string_view keybinds_json) {
    try {
        const std::string clean = strip_trailing_commas(keybinds_json);
        const auto doc = nlohmann::json::parse(clean.begin(), clean.end(), nullptr, false, true);
        if (!doc.is_object()) return true;
        const auto bindings = doc.find("bindings");
        if (bindings == doc.end() || !bindings->is_object()) return true;
        const auto menu = bindings->find("kiln.menu");
        if (menu == bindings->end() || !menu->is_string()) return true;
        std::string v = menu->get<std::string>();
        while (!v.empty() && (v.front() == ' ' || v.front() == '\t' || v.front() == '\r' || v.front() == '\n')) v.erase(v.begin());
        while (!v.empty() && (v.back() == ' ' || v.back() == '\t' || v.back() == '\r' || v.back() == '\n')) v.pop_back();
        for (auto& c : v) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (v.empty() || v == "none" || v == "insert" || v == "wheelup" || v == "wheeldown" ||
            v == "wheelleft" || v == "wheelright" || v.starts_with("pad:"))
            return true;
        if (v.size() > 3 && v.starts_with("key")) {
            uint64_t code = 0;
            for (size_t i = 3; i < v.size(); ++i) {
                if (v[i] < '0' || v[i] > '9') return false;
                code = code * 10u + static_cast<uint64_t>(v[i] - '0');
                if (code > 45u) return false;
            }
            return code == 45u;
        }
        return false;
    } catch (...) {
        return true;
    }
}

}  // namespace kui
