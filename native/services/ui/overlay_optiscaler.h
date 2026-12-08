// SPDX-License-Identifier: MIT
// kiln.ui: OptiScaler next to the game, and whether Kiln's overlay draws next to it (overlay_guard.cpp; host test:
// tests/overlay_guard_test.cpp). No windows.h.
//
// OptiScaler (github.com/optiscaler/OptiScaler, GPL-3.0; read at release v0.9.5 90d9568d and master 2df7ad9f of
// 2026-11-17, which its nightly builds come from; no code of it here) is an upscaler and frame generation tool installed
// as a proxy DLL in the game folder. Its profile for enshrouded.exe (misc/GameConfigs.cpp; misc/Quirks.h in 0.9.5) loads
// vulkan-1.dll in OptiScaler's DllMain and patches its exports before the game runs. With its overlay menu on (the
// default) it also patches the game device's present and swapchain functions when the device is made
// (hooks/Vulkan_Hooks.cpp HookDevice), draws its own ImGui menu in every present and rewrites the present's wait
// semaphores (menu/menu_overlay_vk.cpp QueuePresent), subclasses the game window and hooks raw input, and opens its menu
// with Insert, Kiln's menu key too.
// Frame generation: 0.9.5 has none for Vulkan. master has it (framegen/IFGFeature_Vk.cpp, ffx/FSRFG_Vk.cpp), made when
// the device is made whenever [FrameGen] names an input (upscaler, dlssg) and an output (fsrfg, dlssg, reprojection),
// with its menu on or OFF (hkvkCreateDevice: CreateFGFeature, then HookDevice; the ini's "without this option OptiScaler
// will disable all FG features" under [Menu] no longer holds there). It adds queues of its own to the device, gives the
// game FFX's stand-in swapchain, and its thread presents the game's frames and the generated ones from its own present
// queue, through the present function Kiln handed out (vk_present.h: Kiln does not draw there). An input without an
// output, or an output without an input, makes none (dllmain.cpp "FG Input ... without an FG Output, using none").
// With `OverlayMenu=false` under [Menu] and no frame generation none of the device, present or window patches is made:
// Kiln's overlay then draws as without OptiScaler.
//
// So: OptiScaler with its menu on, or frame generation set -> Kiln's drawing steps aside on its own, as for Streamline;
// OptiScaler with `OverlayMenu=false` and no frame generation -> Kiln draws. KILN_UI_OVERLAY=0/1 wins over both. Should
// frame generation be on in a way this misses, Kiln sees its present queue at the first draw and turns its drawing off
// for the session before anything is submitted (vk.cpp draw).
//
// Found by contents, never by a name alone: dxgi.dll, winmm.dll, version.dll and dbghelp.dll are other tools' and
// loaders' names too (ReShade, ShroudForge, EML, Shroudtopia). A candidate under one of OptiScaler's names is read only
// when OptiScaler.ini is next to it or the file is named OptiScaler*; it is OptiScaler when it names its own
// "OptiScaler.ini" (ASCII or UTF-16, case ignored). A game without OptiScaler.ini reads no extra file and lists no
// folder: one look-up of the ini's name per candidate.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <vector>

namespace kui::overlay_guard {

// The names OptiScaler's DLL works under (dllmain.cpp CheckWorkingMode), and its own.
inline constexpr std::array<const wchar_t*, 9> optiscaler_names = {
    L"dxgi.dll", L"winmm.dll", L"version.dll", L"dbghelp.dll", L"d3d12.dll", L"wininet.dll", L"winhttp.dll",
    L"OptiScaler.dll", L"OptiScaler.asi"
};
inline constexpr std::string_view optiscaler_ini_name = "OptiScaler.ini";
// A file larger than this is not read (OptiScaler's DLL is tens of MB).
inline constexpr uint64_t optiscaler_max_bytes = 512ull * 1024 * 1024;

// True when the stream names "optiscaler.ini" (ASCII or UTF-16LE, case ignored): OptiScaler's DLL reads its settings by
// that name (Config.h). Read in chunks, the whole file.
inline bool optiscaler_contents(std::istream& in, uint64_t size) {
    if (!in || size > optiscaler_max_bytes) return false;
    constexpr std::string_view word = "optiscaler.ini";
    std::string wide;
    for (char c : word) { wide += c; wide += '\0'; }
    const size_t keep = wide.size();  // the longer marker: a match across two chunks is still seen
    std::string window;
    std::array<char, 1 << 16> buffer{};
    in.seekg(0);
    while (in) {
        in.read(buffer.data(), std::streamsize(buffer.size()));
        const auto n = size_t(in.gcount());
        if (!n) break;
        for (size_t i = 0; i < n; ++i) {
            char c = buffer[i];
            if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
            window += c;
        }
        if (window.find(word) != std::string::npos || window.find(wide) != std::string::npos) return true;
        if (window.size() > keep) window.erase(0, window.size() - keep);
    }
    return false;
}

// What OptiScaler.ini says about the parts of OptiScaler that touch the game's presents.
struct OptiScalerIni {
    bool read = false;          // the file was there and read
    int overlay_menu = -1;      // [Menu] OverlayMenu: -1 auto (OptiScaler's default: on), 0 false, 1 true
    std::string fg_input, fg_output;  // [FrameGen] FGInput / FGOutput, lower case; "" or "auto" = OptiScaler's nofg
    std::string shortcut_key;         // [Menu] ShortcutKey, lower case; "" or "auto" = OptiScaler's default VK_INSERT (0x2D)
    // Frame generation is set up: an input and an output other than nofg (Vulkan_Hooks.cpp CreateFGFeature needs both;
    // OptiScaler drops an input without an output). [FrameGen] Enabled only turns frame generation on and off while it
    // runs: the stand-in swapchain and the own present queue are there with Enabled=false too.
    bool frame_gen() const {
        auto none = [](const std::string& v) { return v.empty() || v == "auto" || v == "nofg"; };
        return !none(fg_input) && !none(fg_output);
    }
    bool shortcut_is_insert() const {
        if (shortcut_key.empty() || shortcut_key == "auto" || shortcut_key == "insert" ||
            shortcut_key == "vk_insert" || shortcut_key == "2d") {
            return true;
        }
        if (shortcut_key.size() > 2 && shortcut_key[0] == '0' && shortcut_key[1] == 'x') {
            uint64_t val = 0;
            for (size_t i = 2; i < shortcut_key.size(); ++i) {
                const char c = shortcut_key[i];
                uint64_t d = 0;
                if (c >= '0' && c <= '9') d = static_cast<uint64_t>(c - '0');
                else if (c >= 'a' && c <= 'f') d = static_cast<uint64_t>(10 + (c - 'a'));
                else return false;
                if (val > 0x2du) return false;
                val = (val << 4) | d;
            }
            return val == 0x2du;
        }
        if (!shortcut_key.empty()) {
            uint64_t val = 0;
            for (const char c : shortcut_key) {
                if (c < '0' || c > '9') return false;
                val = val * 10u + static_cast<uint64_t>(c - '0');
                if (val > 45u) return false;
            }
            return val == 45u;
        }
        return false;
    }
};

// OptiScaler.ini's text (SimpleIni's rules as OptiScaler reads it: sections and keys case ignored, ';' and '#' start a
// comment line or inline comment, the last of two equal keys wins).
inline OptiScalerIni parse_optiscaler_ini(std::string_view text) {
    OptiScalerIni out;
    out.read = true;
    auto lower = [](std::string s) {
        for (auto& c : s) if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        return s;
    };
    auto trim = [](std::string_view s) {
        while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r' || s.front() == '\xEF' ||
                              s.front() == '\xBB' || s.front() == '\xBF'))
            s.remove_prefix(1);
        while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r')) s.remove_suffix(1);
        return s;
    };
    std::string section;
    while (!text.empty()) {
        const size_t end = text.find('\n');
        const std::string_view line = trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view{} : text.substr(end + 1);
        if (line.empty() || line.front() == ';' || line.front() == '#') continue;
        if (line.front() == '[') {
            const size_t close = line.find(']');
            section = lower(std::string(trim(line.substr(1, close == std::string_view::npos ? line.npos : close - 1))));
            continue;
        }
        const size_t eq = line.find('=');
        if (eq == std::string_view::npos) continue;
        const std::string key = lower(std::string(trim(line.substr(0, eq))));
        std::string_view raw_val = line.substr(eq + 1);
        if (const size_t cpos = raw_val.find_first_of(";#"); cpos != std::string_view::npos)
            raw_val = raw_val.substr(0, cpos);
        const std::string value = lower(std::string(trim(raw_val)));
        if (section == "menu" && key == "overlaymenu")
            out.overlay_menu = (value == "false" || value == "0" || value == "no") ? 0
                             : (value == "true" || value == "1" || value == "yes") ? 1 : -1;
        else if (section == "menu" && key == "shortcutkey") out.shortcut_key = value;
        else if (section == "framegen" && key == "fginput") out.fg_input = value;
        else if (section == "framegen" && key == "fgoutput") out.fg_output = value;
    }
    return out;
}

struct OptiScaler {
    std::filesystem::path file;  // OptiScaler's DLL; empty: none found
    OptiScalerIni ini;           // OptiScaler.ini next to it
    bool ini_only = false;       // OptiScaler.ini in the game folder, but no OptiScaler DLL next to it (an uninstall's leftover)
    bool found() const { return !file.empty(); }
    // Kiln's overlay draws next to it: OptiScaler's own menu is off and no frame generation is set, so no present or
    // swapchain of the game is patched.
    bool coexists() const { return found() && ini.overlay_menu == 0 && !ini.frame_gen(); }
};

inline bool optiscaler_named(const std::filesystem::path& file) {
    auto name = file.filename().u8string();
    for (auto& c : name) if (c >= u8'A' && c <= u8'Z') c = char8_t(c - u8'A' + u8'a');
    return name.starts_with(u8"optiscaler");
}

// The ini next to `file`: one look-up by name, never a listing of the folder. Windows matches the name in any case, and
// so does Wine (its own case-insensitive look-up), so every spelling is found in the game; this runs at the game's entry
// point for each candidate, Windows' own copies in System32 included, where a listing would cost thousands of entries.
inline std::filesystem::path optiscaler_ini_next_to(const std::filesystem::path& file) {
    std::error_code ec;
    const auto ini = file.parent_path() / std::filesystem::path(std::u8string(optiscaler_ini_name.begin(), optiscaler_ini_name.end()));
    return std::filesystem::is_regular_file(ini, ec) ? ini : std::filesystem::path{};
}

inline OptiScalerIni read_optiscaler_ini(const std::filesystem::path& ini) {
    if (ini.empty()) return {};
    std::error_code ec;
    const auto size = std::filesystem::file_size(ini, ec);
    if (ec || size > 4 * 1024 * 1024) return {};
    std::ifstream in(ini, std::ios::binary);
    std::string text(size_t(size), '\0');
    if (!in.read(text.data(), std::streamsize(text.size()))) return {};
    return parse_optiscaler_ini(text);
}

// OptiScaler under one of its names directly in `game`, or a loaded copy (`loaded`: full paths of modules with those
// names, from anywhere; Windows' own copies have no OptiScaler.ini next to them and are never read).
inline OptiScaler detect_optiscaler(const std::filesystem::path& game, const std::vector<std::filesystem::path>& loaded = {}) {
    OptiScaler out;
    std::vector<std::filesystem::path> candidates;
    if (!game.empty())
        for (const wchar_t* name : optiscaler_names) candidates.push_back(game / name);
    candidates.insert(candidates.end(), loaded.begin(), loaded.end());
    std::vector<std::filesystem::path> seen;
    for (const auto& file : candidates) {
        std::error_code ec;
        if (file.empty() || !std::filesystem::is_regular_file(file, ec)) continue;
        bool again = false;
        for (const auto& s : seen) if (std::filesystem::equivalent(s, file, ec)) again = true;
        if (again) continue;
        seen.push_back(file);
        const auto ini = optiscaler_ini_next_to(file);
        if (ini.empty() && !optiscaler_named(file)) continue;
        const auto size = std::filesystem::file_size(file, ec);
        if (ec) continue;
        std::ifstream in(file, std::ios::binary);
        if (!optiscaler_contents(in, size)) continue;
        out.file = file;
        out.ini = read_optiscaler_ini(ini);
        return out;
    }
    out.ini_only = !game.empty() && !optiscaler_ini_next_to(game / L"x").empty();
    return out;
}

inline bool is_dbghelp_name(std::string_view name) {
    const size_t slash = name.find_last_of("/\\");
    if (slash != std::string_view::npos) name.remove_prefix(slash + 1);
    if (name.size() != 11) return false;
    constexpr std::string_view kTarget = "dbghelp.dll";
    for (size_t i = 0; i < 11; ++i) {
        char c = name[i];
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
        if (c != kTarget[i]) return false;
    }
    return true;
}

}  // namespace kui::overlay_guard
