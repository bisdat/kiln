// SPDX-License-Identifier: MIT
// KR-KZRX (2026-11-28): Windows 11 players crashed in the main menu ("error loading streamed texture mip tail: eof reached")
// as soon as a mod had blobs Kiln serves, because the game read Kiln's container through the I/O ring. This compiles the
// production hk_GetProcAddress from hooks.cpp (ioring_gate.inc, cut out by run.sh) over a fake import and checks that the
// game's I/O ring lookups are not found, once logged, and that every other lookup reaches the import unchanged.
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "ioring_gate.h"

using DWORD = uint32_t;
using HMODULE = void*;
using LPCSTR = const char*;
using FARPROC = intptr_t (*)();
#define WINAPI
constexpr DWORD ERROR_PROC_NOT_FOUND = 127;

namespace {
DWORD last_error = 0;
std::vector<std::string> logged;
std::vector<std::string> forwarded;  // names the fake import was asked for
intptr_t found() { return 1; }
}  // namespace

void SetLastError(DWORD e) { last_error = e; }

namespace ka {
void log_line(const char* fmt, ...) {
    char b[512];
    va_list a;
    va_start(a, fmt);
    std::vsnprintf(b, sizeof b, fmt, a);
    va_end(a);
    logged.emplace_back(b);
}
}  // namespace ka
#define LOGI(...) ::ka::log_line(__VA_ARGS__)

namespace ka {
FARPROC WINAPI fake_import(HMODULE, LPCSTR name) {
    forwarded.emplace_back(reinterpret_cast<uintptr_t>(name) <= 0xFFFF ? "#ordinal" : name);
    return &found;
}
using GetProcAddressFn = FARPROC(WINAPI*)(HMODULE, LPCSTR);
GetProcAddressFn g_GetProcAddress = &fake_import;
std::atomic<uint32_t> g_ioring_refused{0};
bool g_hidden = true;  // the start's decision (assets.cpp's ioring_hidden)
bool ioring_hidden() { return g_hidden; }
#include "ioring_gate.inc"
}  // namespace ka

static int failures = 0;
static void check(bool ok, const std::string& what) {
    std::cout << (ok ? "PASS " : "FAIL ") << what << "\n";
    if (!ok) ++failures;
}

int main() {
    // Every I/O ring name the game's async IO asks for (client 26430625's strings at 0x141db4368 on), and the rest of
    // ioringapi.h.
    const char* ring[] = {"QueryIoRingCapabilities", "CreateIoRing", "IsIoRingOpSupported", "GetIoRingInfo", "SubmitIoRing",
                          "CloseIoRing", "PopIoRingCompletion", "SetIoRingCompletionEvent", "BuildIoRingReadFile",
                          "BuildIoRingRegisterFileHandles", "BuildIoRingRegisterBuffers", "BuildIoRingCancelRequest",
                          "BuildIoRingWriteFile", "BuildIoRingFlushFile"};
    bool all = true;
    for (const char* n : ring) all = all && ka::ioring_api_name(n);
    check(all, "ioring.names: every I/O ring API name is refused");
    const char* other[] = {"GetProcAddress", "CreateIoCompletionPort", "ReadFile", "ReadFileEx", "GetQueuedCompletionStatus",
                           "CreateFileW", "vkGetInstanceProcAddr", "QueryIo", "ioring", "SteamAPI_Init", ""};
    bool none = true;
    for (const char* n : other) none = none && !ka::ioring_api_name(n);
    check(none && !ka::ioring_api_name(nullptr) && !ka::ioring_api_name(reinterpret_cast<const char*>(uintptr_t{7})) &&
              !ka::ioring_api_name(reinterpret_cast<const char*>(uintptr_t{0xFFFF})),
          "ioring.names: other names, null and ordinals pass");

    HMODULE kernelbase = reinterpret_cast<HMODULE>(uintptr_t{0x7ffd00000000});
    // The game's first lookup: not found, the error a missing export gives, nothing asked of the import, one kiln.log line.
    FARPROC q = ka::hk_GetProcAddress(kernelbase, "QueryIoRingCapabilities");
    check(q == nullptr && last_error == ERROR_PROC_NOT_FOUND && forwarded.empty(),
          "ioring.hook: QueryIoRingCapabilities is not found and never reaches the import");
    check(logged.size() == 1 && logged[0].find("QueryIoRingCapabilities") != std::string::npos &&
              logged[0].find("--disable-ioring") != std::string::npos,
          "ioring.hook: the first refusal is said once in kiln.log");
    last_error = 0;
    check(ka::hk_GetProcAddress(kernelbase, "CreateIoRing") == nullptr && last_error == ERROR_PROC_NOT_FOUND && logged.size() == 1 &&
              ka::g_ioring_refused.load() == 2,
          "ioring.hook: later ring lookups are refused without another line");
    // Everything else is the import's answer, as it was.
    check(ka::hk_GetProcAddress(kernelbase, "CreateFileW") == &found && forwarded.size() == 1 && forwarded[0] == "CreateFileW",
          "ioring.hook: another name reaches the import");
    check(ka::hk_GetProcAddress(kernelbase, reinterpret_cast<LPCSTR>(uintptr_t{42})) == &found && forwarded.size() == 2 &&
              forwarded[1] == "#ordinal",
          "ioring.hook: an ordinal reaches the import");

    // mel-1211b: a start with nothing for Kiln to serve leaves the game's I/O ring alone: every ring name reaches the import.
    ka::g_hidden = false;
    forwarded.clear();
    const size_t lines = logged.size();
    const uint32_t refused = ka::g_ioring_refused.load();
    check(ka::hk_GetProcAddress(kernelbase, "QueryIoRingCapabilities") == &found &&
              ka::hk_GetProcAddress(kernelbase, "CreateIoRing") == &found && forwarded.size() == 2 &&
              forwarded[0] == "QueryIoRingCapabilities" && logged.size() == lines && ka::g_ioring_refused.load() == refused,
          "ioring.keep: with nothing to serve the ring lookups reach the import, unrefused and unlogged");
    ka::g_hidden = true;

    // ---- the setting: KILN_IORING wins over kiln.json "assets": {"ioRing": ...}; auto by default ----
    using ka::IoRingMode;
    check(ka::ioring_setting(nullptr, "").mode == IoRingMode::Auto && ka::ioring_setting(nullptr, "").source == "default",
          "ioring.setting: auto by default");
    check(ka::ioring_setting(nullptr, R"({"assets": {"ioRing": "off"}})").mode == IoRingMode::Off &&
              ka::ioring_setting(nullptr, R"({"assets": {"ioRing": "On"}})").mode == IoRingMode::On &&
              ka::ioring_setting(nullptr, R"({"assets": {"ioRing": "auto"}})").source == "kiln.json",
          "ioring.setting: kiln.json assets.ioRing off/on/auto (any case)");
    check(ka::ioring_setting(nullptr, "{\n  // comment\n  \"assets\": {\"ioRing\": false}\n}").mode == IoRingMode::Off &&
              ka::ioring_setting(nullptr, R"({"assets": {"ioRing": true}})").mode == IoRingMode::On,
          "ioring.setting: a comment and booleans are read");
    check(ka::ioring_setting("0", R"({"assets": {"ioRing": "on"}})").mode == IoRingMode::Off &&
              ka::ioring_setting("on", R"({"assets": {"ioRing": "off"}})").mode == IoRingMode::On &&
              ka::ioring_setting("on", "").source == "KILN_IORING",
          "ioring.setting: KILN_IORING wins over kiln.json");
    {
        const auto bad = ka::ioring_setting("maybe", R"({"assets": {"ioRing": "off"}})");
        const auto bad2 = ka::ioring_setting(nullptr, R"({"assets": {"ioRing": 3}})");
        check(bad.mode == IoRingMode::Off && bad.source == "kiln.json" && bad.ignored == "KILN_IORING=maybe" &&
                  bad2.mode == IoRingMode::Auto && bad2.ignored.find("ioRing 3") != std::string::npos &&
                  ka::ioring_setting(nullptr, "not json").mode == IoRingMode::Auto &&
                  ka::ioring_setting(nullptr, R"({"assets": 1})").mode == IoRingMode::Auto,
              "ioring.setting: an unknown value is ignored (and named); unreadable kiln.json is the default");
    }

    // ---- the decision ----
    {
        ka::IoRingInputs in;
        check(!ka::decide_ioring(in).hide && ka::decide_ioring(in).needers.empty(), "ioring.decide: no mods: the ring stays");
        in.active = {"more-flame-altars"};
        in.remembered = {"icons-mod"};
        check(!ka::decide_ioring(in).hide, "ioring.decide: a remembered mod that is not loaded does not count");
        in.active.push_back("icons-mod");
        auto d = ka::decide_ioring(in);
        check(d.hide && d.needers == std::vector<std::string>{"icons-mod"},
              "ioring.decide: a loaded mod that had files to serve at an earlier start hides the ring");
        in.remembered.clear();
        in.serving = {"kiln.vfx", "", "glow-mod", "glow-mod"};
        d = ka::decide_ioring(in);
        check(d.hide && d.needers == (std::vector<std::string>{"glow-mod", "kiln.vfx"}),
              "ioring.decide: files registered now hide the ring (names sorted, once each, empty ones left out)");
        in.mode = IoRingMode::On;
        d = ka::decide_ioring(in);
        check(!d.hide && d.needers.size() == 2, "ioring.decide: \"on\" keeps the ring, and still names who needs Kiln");
        in.mode = IoRingMode::Off;
        in.serving.clear();
        check(ka::decide_ioring(in).hide, "ioring.decide: \"off\" hides the ring with nothing to serve (the old behaviour)");
    }

    // ---- kiln/state/ioring-mods.json ----
    {
        const std::string text = ka::ioring_state_json({"b", "a", "b", ""});
        const auto back = ka::parse_ioring_state(text);
        check(back == (std::vector<std::string>{"a", "b"}), "ioring.state: written and read back, sorted, once each");
        check(ka::parse_ioring_state("").empty() && ka::parse_ioring_state("[]").empty() &&
                  ka::parse_ioring_state(R"({"format": 2, "mods": ["a"]})").empty() &&
                  ka::parse_ioring_state(R"({"format": 1, "mods": [1, "x", null]})") == std::vector<std::string>{"x"},
              "ioring.state: an unreadable, other-format or odd file reads as no mods");
        std::vector<std::string> many;
        for (int i = 0; i < 600; ++i) many.push_back("m" + std::to_string(1000 + i));
        check(ka::parse_ioring_state(ka::ioring_state_json(many)).size() == ka::kIoRingRememberMax, "ioring.state: at most 512 mods");
    }
    check(ka::ioring_names({"a"}) == "a" && ka::ioring_names({"a", "b", "c"}) == "a, b and c" &&
              ka::ioring_names({"a", "b", "c"}, 2) == "a, b and 1 more",
          "ioring.names: a list for kiln.log");
    return failures ? 1 : 0;
}
