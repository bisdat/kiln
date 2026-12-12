// SPDX-License-Identifier: MIT
// kiln.assets: the game's IoRing lookups, refused while Kiln serves its container (report KR-KZRX, 2026-11-28), and only then
// (mel-1211b, 2026-12-11).
//
// The game's async IO (GameFramework "AsyncIo", client 26430625 0x140f3f700) takes the Windows 11 I/O ring when kernelbase
// has it: it asks GetProcAddress (through the exe's KERNEL32 import, 0x140f4c780) for QueryIoRingCapabilities, then
// CreateIoRing, BuildIoRingReadFile, SubmitIoRing, PopIoRingCompletion, ... and reads every container through the ring
// ("Using IoRing for async io...", "[os] Using IO Ring API for async io queue"). Kiln answers its container only at the
// game's ReadFile and CreateIoCompletionPort imports (hooks.cpp), so on the ring the game read the empty
// kiln/data/assets/kiln-content.dat itself: ERROR_HANDLE_EOF for every blob Kiln serves, and a material texture's mip tail
// that fails is the game's fatal "error loading streamed texture mip tail: eof reached" in the main menu. Without an
// answer for QueryIoRingCapabilities the game logs "[os] Could not find IORing Api function ... - IORing not available"
// and uses its fallback queue (ReadFile + IOCP), as it does with --disable-ioring, on Windows 10 and under Wine: the
// queue Kiln serves.
//
// That fallback queue is not free on Windows 11: a player's base drew built blocks and terrain with wrong, stretched
// textures with Kiln and no mods, and with the game alone under --disable-ioring, never with the game's own I/O ring
// (mel-1211b). So the ring is hidden only when Kiln will serve files: decide_ioring below, once per start, when the game
// makes its async IO (after Kiln's boot: every mod's boot-time files are registered by then).
#ifndef KILN_ASSETS_IORING_GATE_H
#define KILN_ASSETS_IORING_GATE_H
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "nlohmann/json.hpp"

namespace ka {

// Whether a GetProcAddress name is one of the I/O ring API's (ioringapi.h: QueryIoRingCapabilities, CreateIoRing,
// IsIoRingOpSupported, GetIoRingInfo, SubmitIoRing, CloseIoRing, PopIoRingCompletion, SetIoRingCompletionEvent,
// BuildIoRing*). An ordinal (a "name" up to 0xFFFF, IS_INTRESOURCE) and a null name are never refused.
inline bool ioring_api_name(const char* name) noexcept {
    if (reinterpret_cast<uintptr_t>(name) <= 0xFFFF) return false;
    return std::strstr(name, "IoRing") != nullptr;
}

// kiln.json "assets": {"ioRing": ...}, or KILN_IORING (which wins where it is set). The value says what the game's I/O ring
// is: "auto" (the default) on unless Kiln serves files this start; "off" always hidden (Kiln's behaviour before 0.2.0-dev.32.37);
// "on" never hidden, so files Kiln serves for mods may not load. "0"/"1", "false"/"true" are "off"/"on".
enum class IoRingMode : uint8_t { Auto, Off, On };

inline const char* ioring_mode_name(IoRingMode m) noexcept {
    return m == IoRingMode::Off ? "off" : m == IoRingMode::On ? "on" : "auto";
}

inline bool parse_ioring_mode(std::string_view v, IoRingMode* out) {
    std::string s(v);
    for (char& c : s) c = static_cast<char>(c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c);
    if (s == "auto") return *out = IoRingMode::Auto, true;
    if (s == "off" || s == "0" || s == "false") return *out = IoRingMode::Off, true;
    if (s == "on" || s == "1" || s == "true") return *out = IoRingMode::On, true;
    return false;
}

struct IoRingSetting {
    IoRingMode mode = IoRingMode::Auto;
    std::string source = "default";  // "KILN_IORING", "kiln.json" or "default"
    std::string ignored;             // a value that was not one of the above (said in kiln.log; the next source decides)
};

// env: KILN_IORING's value, null when unset. kiln_json: kiln.json's text, empty when there is none. The env var wins; a value
// neither takes is ignored (named in `ignored`) and the next source decides.
inline IoRingSetting ioring_setting(const char* env, const std::string& kiln_json) {
    IoRingSetting s;
    if (env && *env) {
        if (parse_ioring_mode(env, &s.mode)) {
            s.source = "KILN_IORING";
            return s;
        }
        s.ignored = std::string("KILN_IORING=") + env;
    }
    if (kiln_json.empty()) return s;
    const nlohmann::json doc = nlohmann::json::parse(kiln_json, nullptr, false, true);
    if (doc.is_discarded() || !doc.is_object()) return s;
    const auto a = doc.find("assets");
    if (a == doc.end() || !a->is_object()) return s;
    const auto r = a->find("ioRing");
    if (r == a->end()) return s;
    IoRingMode m;
    if (r->is_string() && parse_ioring_mode(r->get<std::string>(), &m)) {
        s.mode = m;
        s.source = "kiln.json";
    } else if (r->is_boolean()) {
        s.mode = r->get<bool>() ? IoRingMode::On : IoRingMode::Off;
        s.source = "kiln.json";
    } else if (s.ignored.empty()) {
        s.ignored = "kiln.json assets.ioRing " + r->dump();
    }
    return s;
}

struct IoRingInputs {
    IoRingMode mode = IoRingMode::Auto;
    // Who has files for Kiln to serve right now (registered, or queued until the game's resource service is up): mod ids,
    // or a service's name for Kiln's own work for mods (kiln.vfx's cook, kiln.surfaces' tables).
    std::vector<std::string> serving;
    // Mods that had files for Kiln to serve at an earlier start (kiln/state/ioring-mods.json): a managed mod registers its
    // icons and blobs when it loads, after the game made its async IO, so this start cannot see them yet.
    std::vector<std::string> remembered;
    // This start's mods (their manifest ids). A remembered mod counts only when it is one of them.
    std::vector<std::string> active;
};

struct IoRingDecision {
    bool hide = false;                 // refuse the game's I/O ring lookups, and put Kiln's container in its queue
    std::vector<std::string> needers;  // who has (or had) files for Kiln to serve, sorted, once each
};

inline IoRingDecision decide_ioring(const IoRingInputs& in) {
    IoRingDecision d;
    for (const std::string& s : in.serving)
        if (!s.empty()) d.needers.push_back(s);
    for (const std::string& r : in.remembered)
        if (!r.empty() && std::find(in.active.begin(), in.active.end(), r) != in.active.end()) d.needers.push_back(r);
    std::sort(d.needers.begin(), d.needers.end());
    d.needers.erase(std::unique(d.needers.begin(), d.needers.end()), d.needers.end());
    switch (in.mode) {
        case IoRingMode::Off: d.hide = true; break;
        case IoRingMode::On: d.hide = false; break;
        case IoRingMode::Auto: d.hide = !d.needers.empty(); break;
    }
    return d;
}

// "a, b and c" (at most `max` names, then "and N more"), for kiln.log.
inline std::string ioring_names(const std::vector<std::string>& names, size_t max = 6) {
    std::string out;
    const size_t shown = std::min(names.size(), max);
    for (size_t i = 0; i < shown; ++i) {
        if (i) out += (i + 1 == shown && names.size() <= max) ? " and " : ", ";
        out += names[i];
    }
    if (names.size() > max) out += " and " + std::to_string(names.size() - max) + " more";
    return out;
}

// kiln/state/ioring-mods.json: {"format": 1, "mods": ["id", ...]}. Anything else reads as no mods.
constexpr size_t kIoRingRememberMax = 512;
inline std::vector<std::string> parse_ioring_state(const std::string& text) {
    std::vector<std::string> mods;
    const nlohmann::json doc = nlohmann::json::parse(text, nullptr, false, true);
    if (doc.is_discarded() || !doc.is_object() || doc.value("format", 0) != 1) return mods;
    const auto m = doc.find("mods");
    if (m == doc.end() || !m->is_array()) return mods;
    for (const auto& e : *m)
        if (e.is_string() && !e.get<std::string>().empty() && mods.size() < kIoRingRememberMax) mods.push_back(e.get<std::string>());
    std::sort(mods.begin(), mods.end());
    mods.erase(std::unique(mods.begin(), mods.end()), mods.end());
    return mods;
}
inline std::string ioring_state_json(std::vector<std::string> mods) {
    std::sort(mods.begin(), mods.end());
    mods.erase(std::unique(mods.begin(), mods.end()), mods.end());
    if (mods.size() > kIoRingRememberMax) mods.resize(kIoRingRememberMax);
    nlohmann::json doc = {{"format", 1}, {"mods", mods}};
    return doc.dump(2) + "\n";
}

}  // namespace ka
#endif
