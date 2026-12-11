// SPDX-License-Identifier: MIT
// Symbol database: resolves game functions and layout constants on the running executable.
//
// Definitions (kiln/sigdb/<side>.json) give each symbol a list of strategies tried in order. A strategy is a byte
// pattern with optional typed holes that capture values while matching:
//   "48 8D BA {world.storage:d32} 44 89"   d8/d16/d32 = unsigned constant, s32 = signed constant
//   "E9 {WaitTaskGroup:rel32}"            rel32 = the absolute target of a 32-bit relative jump/call, as a symbol
// A strategy may be scoped to the first N bytes of another symbol ("scope": {"symbol": "SimStep", "size": 8192}).
// The scope symbol may be one that only rel32 holes capture: the definitions that capture it are resolved first.
// A constant must get at least `min_votes` captures and all captures must agree; a fixed `value` is checked against
// any captures. Features list the symbols and constants they need; one missing piece disables only that feature.
//
// Fragments: a mod may ship its own definitions (kiln.hooks loads <mod>/sigdb/server.json). Every name a fragment
// defines or captures carries the prefix "<id>/" (probes "@<id>/"); its strategies may be scoped to core symbols.
// A fragment resolves against the running exe with exactly the rules above, in its own namespace, at runtime.
//
// Which bytes: patterns match the exe's .text as the file on disk has it (mapped once by init_image, relocated like
// the live image), and each hit is translated to its live address (image base + RVA). Another engine's inline hook
// (a jmp over a prologue) therefore cannot hide a function from Kiln. When the file can't be used (unreadable, or its
// .text is not the loaded one) the live .text is scanned, as before. A symbol whose live bytes differ from the file's
// is reported (kiln.log, sigdb-report.json "live"): someone hooked or patched it.
#pragma once
#include "services/hooks_fingerprint.h"
#include <string>
#include <string_view>
#include <vector>

#include "common.h"
#include "config.h"  // BuildHold, BuildQualification
#include "services/hooks_fingerprint.h"
#include "sigdb_pattern.h"  // Hole, Pattern, parse_pattern, scan, hole_value

namespace kiln::sigdb {

// overlay: the active build pack's definitions overlay (packs.h; empty for none), applied after <side>.d/*.json; one
// that does not load refuses the definitions (false). With <side>.parts.json beside the side file the .d files it
// lists load, and an unlisted one only when it is newer than the list (otherwise it is an older install's: ignored,
// named in kiln.log); a .d file that defines a name another file has is left out whole, the side file's, a listed
// file's or else the newer file's kept (sigdb.cpp load_definitions; write_report's "definitions" says which).
bool load_and_resolve(const std::filesystem::path& definitions, const std::filesystem::path& overlay = {});
// Whether `file` loads as a definitions overlay over `definitions` (and its .d files) as load_and_resolve would apply it
// (nothing resolves): false with the reason. An overlay is refused when a key is given twice in one object, a feature's
// qualification lists an exe twice, or it changes or drops the values a loaded definition measured on the running exe.
bool check_overlay(const std::filesystem::path& definitions, const std::filesystem::path& file, std::string* why);
bool symbol(std::string_view name, uintptr_t* out);  // absolute address (core definitions only)
bool constant(std::string_view name, int64_t* out);
bool feature(std::string_view name);
uint64_t feature_version();  // monotonic version bumped on resolve, set_holds, set_qualifications, hold_at, fragments
std::vector<std::string> features();       // all defined features
std::vector<std::string> failed_features();
// Why a core feature is off (kiln.caps' feature rows): the first symbol of its list that did not resolve, in the list's
// order, else its first constant that did not, with sigdb's own error text ("not defined" for a name no definition
// has). False when the feature resolved or is not defined. Read-only; call after load_and_resolve.
bool feature_problem(std::string_view feature, std::string* name, std::string* text, bool* is_constant);
// The build record's holds (config.h build_holds; docs/kiln/sigport.md "Holds", since 0.2.0-dev.32.6), after
// load_and_resolve, before any service or row reads a feature. A held feature answers false in feature() and
// any_feature() whatever its names resolved to (as if one were missing), is listed once by failed_features() and keeps
// the record's reason (held()). feature_problem() still says only what did not resolve, and write_report's "features"
// stay what resolved; its "held" section lists the holds. A hold never turns a feature on. Of `holds`, a feature hold
// whose name is no feature of the core definitions (their features and "sig/<symbol>") is one kiln.log warning and
// ignored; a capability hold that names a feature is held as one (the safe side). Returns the feature holds it applied,
// each name once. Replaces earlier holds (none: set_holds({})), not the session's (hold_at). Not for fragments: a mod's
// own features are not held by the record.
std::vector<BuildHold> set_holds(const std::vector<BuildHold>& holds);
// The reason of a hold: the build record's (set_holds), else the session's (hold_at).
bool held(std::string_view feature, std::string* reason);
// kiln.hooks' entry detours (since 0.2.0-dev.32.15; docs/kiln/services/hooks.md "Entry detours land where a function
// starts"): true when a function starts at live address `a` by the exe's exception table (services/hooks_fingerprint.h
// entry_of: the begin of a function's first part, or where a leaf function without unwind data sits). Otherwise false,
// with `why` in words, also when it cannot be decided: `a` not in the exe's code, or an exe without an exception table
// (the safe side). The byte before `a` is the exe file's when its code is in use. Any thread, after load_and_resolve.
bool function_start(uintptr_t live_addr, std::string* why);
// Session holds (since 0.2.0-dev.32.15): kiln.hooks refused an entry detour at live address `a` (function_start said no
// on a sigdb symbol). Only the refused link's own definitions are held: with `kiln` (Kiln's own link: the core's or a
// Kiln service's) the core definitions, else the fragments `owner` loaded (load_fragment's owner: a mod's link), so a
// mod's link never holds Kiln's features and Kiln's link never holds a mod's. Of those, every feature that names a
// symbol resolved to `a`, and "sig/<symbol>" of each described one, is held until the process ends, with `reason`: it
// answers false in feature() and any_feature(), held() gives the reason, failed_features() lists it once,
// fragment_features() marks it, write_report's "held" names it. set_holds leaves these alone; a fragment loaded again is
// a new resolve without them (and is its new owner's). kiln.log names each feature newly held once ("hold: feature
// <name> is off for this session: <reason>"). Returns what it newly held, for kiln.caps' rows. Any thread.
struct SessionHolds {
    std::vector<std::string> features;   // core features newly held
    std::vector<std::string> fragments;  // ids of the fragments with a feature newly held
};
SessionHolds hold_at(uintptr_t live_addr, const std::string& reason, bool kiln, KilnOwner owner);
// The measured-build qualification of a core feature (since 0.2.0-dev.32.6): the game builds its code was measured on,
// as data in its definition, each with the values its constants were measured at there:
//   "qualification": {"side": ..., "level": "static", "builds": [{"exe_sha256": <hex>, "steam_build": N,
//                     "constants": {"<name>": value, ...}}, ...]}      (or one "exe_sha256", no values)
// True when the running exe is one of those builds and each of that build's constants resolved to exactly its value;
// else false with the reason (`why`: names the builds, or the constant). A feature without one is not qualified; a
// malformed one qualifies no build (never a load error). Signatures alone never qualify a build: a new build is one
// more entry, measured. Says nothing about resolving or holds: callers ask feature() too. After load_and_resolve.
// feature("qualified/<feature>") answers both at once (on, not held, qualified): the name a service outside the core
// asks through KilnApi.feature (an older core knows no such feature and answers false, the safe side). It is no
// feature of its own: not listed by features() or failed_features(), never held by that name.
bool qualified(std::string_view feature, std::string* why);
// The build record's "qualified" (config.h build_qualifications; docs/kiln/sigport.md "Qualified on this build", since
// 0.2.0-dev.32.15), after load_and_resolve, before any service reads a feature: what Kiln qualified on the running exe,
// by name. Replaces earlier ones (none: set_qualifications({})). With them:
//   - qualified(name) is also true for a name the record lists: a feature (as if its definition listed this build; where
//     the definition does list this exe, the values it measured on it still have to hold) or a name that is no feature
//     (a service's own qualification);
//   - feature("qualified/<name>"): a feature still needs to be on and not held; a name that is no feature needs only
//     the record (it is no feature of its own: not listed by features() or failed_features());
//   - feature("qualified/<name>/<value>"): the same, and <value> is one of the entry's "with" values, exactly (a peer
//     build and a digest: "<client exe>/<catalog>"); a definition's qualification has no values. A name never has '/'.
// write_report lists them under "qualified". The record never turns a feature on. Not for fragments.
void set_qualifications(const std::vector<BuildQualification>& qualifications);
void write_report(const std::filesystem::path& file);
double resolve_ms();

// ---- fragments (thread-safe; resolution scans the image, so call it outside hot paths) ----
struct FragmentSummary {
    size_t symbols = 0, symbols_ok = 0;      // excluding @probes
    size_t constants = 0, constants_ok = 0;
    size_t features = 0, features_ok = 0;
    double ms = 0;
    std::vector<std::string> problems;       // "name: reason" for every unresolved symbol/constant
};
// Loads `file` as fragment `id` (replacing an earlier one with that id), resolves it, writes `report` (JSON, same
// shape as sigdb-report.json) when not empty. False with `error` when the file cannot be used at all (parse error,
// a name without the "<id>/" prefix, ...); true otherwise, even when some symbols stay unresolved. `owner` loaded it
// (kiln.hooks load_symbols): the owner whose refused entry detours hold its features (hold_at).
bool load_fragment(std::string_view id, const std::filesystem::path& file, const std::filesystem::path& report,
                   FragmentSummary* summary, std::string* error, KilnOwner owner);
bool unload_fragment(std::string_view id);
// The features of fragment `id` as capability rows (kiln.caps, caps::fragment_rows): "sig/<symbol>" for every symbol
// the fragment describes, then its own features. `ok` as feature() answers; when off, `problem` is the first piece that
// failed as feature_problem() words it ("symbol <name>: <reason>", "constant <name>: <reason>"), or for a feature
// held for the session (hold_at) the hold's reason, which `held` carries too. Empty when no fragment `id` is loaded.
struct FeatureRow {
    std::string name;
    bool ok = false;
    std::string problem;
    std::string held;  // since 0.2.0-dev.32.15: not empty = held for the session (hold_at), with this reason
};
std::vector<FeatureRow> fragment_features(std::string_view id);
// Core first, then the fragment named by the part before the first '/'.
bool any_symbol(std::string_view name, uintptr_t* out);
bool any_constant(std::string_view name, int64_t* out);
bool any_feature(std::string_view name);

// The code sigdb scans (see above), for kiln.hooks' scan API: matches of `p` in .text as live addresses, at most
// `limit`, and a hole's value at a live match address, read from the same bytes the match was found in.
std::vector<uintptr_t> scan_code(const Pattern& p, size_t limit);
bool hole_value_at(const Pattern& p, uintptr_t live_match, std::string_view name, int64_t* out);
bool code_from_disk();  // true when the file's .text is in use, false on the live fallback

// kiln.hooks v2 (hooks map, foreign-hook detection).
// n bytes of the exe file's code (relocated like the live image) at a live address; false on the live fallback or when
// the range is outside .text.
bool file_bytes(uintptr_t live_addr, uint8_t* out, size_t n);
// The same patch location/redirect attribution used by the hook map, for a known differing byte in a read range.
std::string code_difference_note(uintptr_t address, const uint8_t* file, const uint8_t* live, size_t size, size_t off);
// The sigdb symbol (core first, then fragments) resolved to exactly this address, or "".
std::string symbol_name_at(uintptr_t live_addr);
// A hook-map extension (hooks::add_map_extension): state/hooks.json "codePatches", every place the live code differs
// from the exe file's at the time the map is written, with who changed it ("call redirected to x.dll+0x10",
// "jmp to ad_core.dll+0x49b0", "bytes changed in place") and, for a redirected call, the function it called. Closed mods
// that check the game's code against the file before they patch it (XHL-Core plugins, inbox 39) refuse a call another
// module rewrote; this names that module in every support report. `json` is the map's nlohmann::ordered_json.
void code_patch_map(void* json, const char* phase);
// A symbol whose live bytes differed from the file's when it was resolved (someone hooked or patched it before Kiln
// looked): `at` is where the attribution started (0 = unreadable), `bytes` the 16 live bytes there then, `by` the
// sigdb log's description ("jmp to enshwick.dll+0x11ea80", "bytes changed in place", ...).
struct LiveDiff {
    std::string symbol;
    uintptr_t address = 0;
    uintptr_t at = 0;
    uint8_t bytes[16] = {};
    bool bytes_ok = false;
    std::string by;
};
std::vector<LiveDiff> live_differs();

// ---- kiln.hooks typed links (dev.28) ----
// A symbol may carry a descriptor of its function ("sig" in its entry, or under the file's "sigs" section when the
// entry is in another file or the name is only captured). At resolve each one is compared with the function's code
// (services/hooks_fingerprint.h). Every described core symbol is a feature "sig/<symbol>", on when the symbol
// resolved and the descriptor fits; a fragment's descriptors are read with sig() by their prefixed names.
enum class SigStatus : uint8_t {
    Match,       // resolved, and the code fits the descriptor
    Mismatch,    // the code reads other positions than the descriptor declares (a game update changed the function)
    Unknown,     // the code could not be followed far enough (or the exe file's code is not in use)
    Unresolved,  // the symbol did not resolve on this build
    Bad,         // the descriptor itself is malformed
};
struct SigInfo {
    hooks::fp::Sig descriptor;  // parsed descriptor of this resolver load
    std::string symbol;
    SigStatus status = SigStatus::Unresolved;
    std::string text;         // the comparison in words, or why there is none
    std::string json;         // the descriptor block
    std::string fingerprint;  // the code's fingerprint as JSON ("" when none was computed)
    uintptr_t address = 0;    // live address (0 = unresolved)
};
bool sig(std::string_view symbol, SigInfo* out);   // core first, then the fragment named by the prefix
// Status only: no descriptor, JSON or fingerprint copies. Text is empty on Match.
bool sig_status(std::string_view symbol, uintptr_t* address, SigStatus* status, std::string* text);
uint64_t sig_revision(); // process-local revision of the immutable executable / loaded descriptor set
bool sig_at(uintptr_t live_addr, SigInfo* out);    // the described symbol resolved to exactly this address
std::vector<std::string> sig_symbols();            // core symbols with a descriptor
std::string structs_json();                        // the core's "structs" sections, merged
// The fingerprint of the code at a live address, from the exe file's bytes. False when the address is not code.
bool fingerprint(uintptr_t live_addr, hooks::fp::Fingerprint* out);

// ---- mid-link site contracts (since 0.2.0-dev.32.15; docs/kiln/services/hooks.md "Mid-link site contracts") ----
// A symbol a mid link uses may carry a contract: the registers, flags and stack slots the link reads and writes there,
// each with the instruction texts measured around the site ("site" in its entry, or under a file's "sites" section;
// services/hooks_fingerprint.h). At resolve each one is checked against the code around the site; a contract that does
// not hold (Mismatch), cannot be decided (Unknown: the code there cannot be followed) or is malformed (Bad) holds,
// for the session, the features of the same definitions that name a symbol at that address (a core contract the
// core's features, applied by load_and_resolve; a fragment's contract that fragment's, applied by load_fragment), and
// kiln.hooks refuses the mid links there of the same owner (site_check): Kiln's measurement never takes a mod's links
// or features away, nor a mod's Kiln's. The symbol itself still resolves. A slot whose constant did not resolve is left
// out of the check (noted in the text): it holds nothing by itself.
struct SiteInfo {
    std::string symbol;
    SigStatus status = SigStatus::Unresolved;
    std::string text;         // the comparison in words, or why there is none
    std::string fingerprint;  // the code's texts as JSON ("" when none was computed)
    uintptr_t address = 0;    // live address (0 = unresolved)
};
bool site(std::string_view symbol, SiteInfo* out);  // core first, then the fragment named by the prefix
std::vector<std::string> site_symbols();            // core symbols with a site contract
// kiln.hooks' mid links in the exe: false (with `why`) when a site contract at live address `a` of the link owner's own
// definitions does not hold: with `kiln` (Kiln's own link) the core's, else those of the fragments `owner` loaded
// (load_fragment's owner). True when they hold or none is there. Any thread, after load_and_resolve.
bool site_check(uintptr_t live_addr, std::string* why, bool kiln, KilnOwner owner);

}  // namespace kiln::sigdb
