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
// (mel-1211b). So on a Windows 11 client the ring is hidden only when Kiln will serve files: decide_ioring below, once per
// start, when the game makes its async IO (after Kiln's boot: every mod's boot-time files are registered by then; a mod's
// later files are learned at its first start, which serves them as Kiln always did, and remembered in
// kiln/state/ioring-mods.json). A server, Windows 10, Wine/Proton and --disable-ioring have no ring to keep: there Kiln's
// container always joins the game's queue, as before.
#ifndef KILN_ASSETS_IORING_GATE_H
#define KILN_ASSETS_IORING_GATE_H
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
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

// A mod of this start's load order: its manifest id, and "id@version" (version empty when it has none), which a later start
// compares to see a mod that is new or changed since.
struct IoRingMod {
    std::string id, key;
};

// The other loaders Kiln hosts (the Gate's known_loader, gate_core.cpp): their mods register under "<loader>:<id>". The EMF
// mods are in kiln.profile (they match "emf:<id>"); the others are not, so a remembered one counts while it is remembered.
inline bool ioring_hosted_unlisted(const std::string& id) {
    const size_t c = id.find(':');
    if (c == std::string::npos) return false;
    const std::string p = id.substr(0, c);
    for (const char* n : {"shroudforge", "eml", "set", "shroudtopia", "greeneye", "enshwick", "flame", "dllmod", "ember", "sfi"})
        if (p == n) return true;
    return false;
}

struct IoRingInputs {
    IoRingMode mode = IoRingMode::Auto;
    // The game client (a server draws nothing: it keeps Kiln's container in its queue, as before 0.2.0-dev.32.37).
    bool client = true;
    // The game can take the I/O ring here: Windows exports QueryIoRingCapabilities and it answers, and the game was not
    // started with --disable-ioring. Without it (Windows 10, Wine/Proton) the game reads through the queue Kiln serves anyway,
    // so Kiln's container always joins it.
    bool ring = true;
    // Who has files for Kiln to serve right now (registered, or queued until the game's resource service is up): mod ids,
    // or a service's name for Kiln's own work for mods (kiln.vfx's cook, kiln.surfaces' tables).
    std::vector<std::string> serving;
    // Mods that had files for Kiln to serve at an earlier start (kiln/state/ioring-mods.json): a managed mod registers its
    // icons and blobs when it loads, after the game made its async IO, so this start cannot see them yet.
    std::vector<std::string> remembered;
    // This start's mods (their manifest ids; an EMF mod also as "emf:<id>"). A remembered mod counts only when it is one of
    // them (or is hosted by another loader: ioring_hosted_unlisted).
    std::vector<std::string> active;
    // This start's mods with no current record of this version (ioring_fresh): what they register when
    // they load is not known yet, so their first start serves files as Kiln always did, and remembers what they register.
    std::vector<std::string> fresh;
};

enum class IoRingWhy : uint8_t { Off, On, Server, NoRing, Serving, Nothing };

struct IoRingDecision {
    bool hide = false;                 // refuse the game's I/O ring lookups, and put Kiln's container in its queue
    IoRingWhy why = IoRingWhy::Nothing;
    std::vector<std::string> needers;  // who has (or had) files for Kiln to serve, sorted, once each
    std::vector<std::string> fresh;    // the new or changed mods, sorted, once each
};

inline void ioring_sort_unique(std::vector<std::string>* v) {
    v->erase(std::remove(v->begin(), v->end(), std::string()), v->end());
    std::sort(v->begin(), v->end());
    v->erase(std::unique(v->begin(), v->end()), v->end());
}

inline IoRingDecision decide_ioring(const IoRingInputs& in) {
    IoRingDecision d;
    d.needers = in.serving;
    for (const std::string& r : in.remembered)
        if (std::find(in.active.begin(), in.active.end(), r) != in.active.end() || ioring_hosted_unlisted(r)) d.needers.push_back(r);
    ioring_sort_unique(&d.needers);
    d.fresh = in.fresh;
    ioring_sort_unique(&d.fresh);
    // A shared setting cannot turn on a ring the game does not have. Its queue still needs Kiln's container.
    if (!in.client) d.hide = true, d.why = IoRingWhy::Server;
    else if (!in.ring) d.hide = true, d.why = IoRingWhy::NoRing;
    else if (in.mode == IoRingMode::Off) d.hide = true, d.why = IoRingWhy::Off;
    else if (in.mode == IoRingMode::On) d.why = IoRingWhy::On;
    else if (!d.needers.empty() || !d.fresh.empty()) d.hide = true, d.why = IoRingWhy::Serving;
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

// kiln/state/ioring-mods.json: {"format": 1, "mods": ["id", ...], "seen": ["id@version", ...]}. "mods": the mods that had
// files for Kiln to serve; "seen": the last version learned per mod. Anything else (a missing, unreadable or other-format
// file, an odd entry) reads as nothing, which is safe: every mod is then new, and the start serves files as Kiln always did.
constexpr size_t kIoRingRememberMax = 512;
constexpr size_t kIoRingSeenMax = 2048;
struct IoRingState {
    std::vector<std::string> mods, seen;
};
inline IoRingState parse_ioring_state(const std::string& text) {
    IoRingState st;
    const nlohmann::json doc = nlohmann::json::parse(text, nullptr, false, true);
    if (doc.is_discarded() || !doc.is_object()) return st;
    const auto f = doc.find("format");
    if (f == doc.end() || !f->is_number_integer() || f->get<int64_t>() != 1) return st;
    const auto list = [&](const char* name, size_t max, std::vector<std::string>* out) {
        const auto m = doc.find(name);
        if (m == doc.end() || !m->is_array()) return;
        for (const auto& e : *m)
            if (e.is_string() && !e.get_ref<const std::string&>().empty() && out->size() < max) out->push_back(e.get<std::string>());
        ioring_sort_unique(out);
    };
    list("mods", kIoRingRememberMax, &st.mods);
    list("seen", kIoRingSeenMax, &st.seen);
    return st;
}
// File registrations are remembered by id. When an id is learned again or falls out of the cache, its old versions
// can no longer say that they need no files. An older profile may still have one of those versions.
inline void ioring_forget_versions(std::vector<std::string>& seen, const std::vector<std::string>& ids, size_t first = 0) {
    if (first >= ids.size()) return;
    std::erase_if(seen, [&](const std::string& key) {
        const auto id = std::string_view(key).substr(0, key.rfind('@'));
        return std::find(ids.begin() + first, ids.end(), id) != ids.end();
    });
}
inline std::string ioring_state_json(IoRingState st) {
    ioring_sort_unique(&st.mods);
    ioring_sort_unique(&st.seen);
    if (st.mods.size() > kIoRingRememberMax) {
        ioring_forget_versions(st.seen, st.mods, kIoRingRememberMax);
        st.mods.resize(kIoRingRememberMax);
    }
    if (st.seen.size() > kIoRingSeenMax) st.seen.resize(kIoRingSeenMax);
    nlohmann::json doc = {{"format", 1}, {"mods", st.mods}, {"seen", st.seen}};
    return doc.dump(2) + "\n";
}

// This start's mods whose "id@version" needs learning (their ids, sorted, once each).
inline std::vector<std::string> ioring_fresh(const std::vector<IoRingMod>& active, const std::vector<std::string>& seen) {
    std::vector<std::string> out;
    for (const IoRingMod& m : active)
        if (!m.id.empty() && std::find(seen.begin(), seen.end(), m.key) == seen.end()) out.push_back(m.id);
    ioring_sort_unique(&out);
    return out;
}

// The state this start's decision leaves: a new or changed mod is learned again from scratch (its old "mods" entry goes;
// what it registers this start, `noted`, puts it back), and this load order joins "seen" (which starts over at the cap).
inline IoRingState ioring_state_after(IoRingState st, const std::vector<std::string>& fresh, const std::vector<std::string>& noted,
                                      const std::vector<IoRingMod>& active) {
    st.mods.erase(std::remove_if(st.mods.begin(), st.mods.end(),
                                 [&](const std::string& m) { return std::find(fresh.begin(), fresh.end(), m) != fresh.end(); }),
                  st.mods.end());
    st.mods.insert(st.mods.end(), noted.begin(), noted.end());
    ioring_sort_unique(&st.mods);
    std::vector<std::string> keys;
    for (const IoRingMod& m : active)
        if (!m.id.empty()) keys.push_back(m.key);
    ioring_sort_unique(&keys);
    ioring_forget_versions(st.seen, fresh);
    st.seen.insert(st.seen.end(), keys.begin(), keys.end());
    ioring_sort_unique(&st.seen);
    if (st.seen.size() > kIoRingSeenMax) st.seen = std::move(keys);
    return st;
}

}  // namespace ka
#endif
