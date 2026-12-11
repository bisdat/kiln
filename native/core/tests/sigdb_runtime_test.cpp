// SPDX-License-Identifier: MIT
// Exercise the actual resolver, view selection, hole API, scopes and prescan pool on the host.
#ifndef _WIN32
#define __try try
#define __except(x) catch (...)
#endif
#define main sigdisk_helpers_main
#include "sigdisk_test.cpp"
#undef main
#include "../src/sigdb.cpp"
#include "../src/hook_guard.h"
#include <limits>
#include <cstdarg>
#include <chrono>

namespace kiln {
ImageInfo test_image;
bool test_log_throw = false;
bool test_verified = true;  // what config.cpp's build_verified answers for the mapped file's sha256
const ImageInfo& image() { return test_image; }
const Paths& paths() { static Paths p; return p; }  // sigdb names a foreign module's file relative to paths().game
bool build_verified(uint32_t, const std::string&, std::string*) { return test_verified; }
double now_ms() { return 0; }
std::string to_utf8(std::wstring_view w) { return std::string(w.begin(), w.end()); }
std::vector<std::string> test_log;  // kiln.log lines while test_log_keep (level letter, then the text)
bool test_log_keep = false;
namespace log {
void writef(int level, const char*, const char* fmt, ...) {
    if (test_log_throw) { test_log_throw = false; throw std::runtime_error("log allocation failed"); }
    if (!test_log_keep) return;
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    test_log.push_back(std::string(level == KILN_LOG_ERROR ? "E " : level == KILN_LOG_WARN ? "W " : "I ") + buf);
}
}
}

struct Loaded {
    TestPe pe;
    std::vector<uint8_t> live;
    pe::FileText ft;
    // `live_size` past SizeOfImage (0x3000) is room for relays and a module next to the image.
    Loaded(bool tail = false, size_t live_size = 0x3040) : live(live_size, 0) {
        if (tail) put<uint32_t>(pe.file, 0x148 + 8, TestPe::kTextSize + 32);
        std::string err;
        if (!pe::parse_file_text(pe.file.data(), pe.file.size(), ft, err)) std::abort();
        std::vector<uint8_t> text(ft.text_vsize, 0);
        std::memcpy(text.data(), pe.file.data() + ft.text_raw, ft.file_bytes());
        pe::relocate_text(text.data(), text.size(), ft, reinterpret_cast<uintptr_t>(live.data()));
        std::memcpy(live.data() + ft.text_rva, text.data(), text.size());
        auto& img = kiln::test_image;
        img = {};
        img.base = reinterpret_cast<uintptr_t>(live.data());
        img.size = ft.size_of_image;
        img.text = live.data() + ft.text_rva;
        img.text_size = ft.text_vsize;
        img.timestamp = ft.timestamp;
        img.file = pe.file.data();
        img.file_size = pe.file.size();
        sigdb::g_code = {};
        kiln::test_verified = true;
    }
};

static void views_and_holes() {
    test_query = true;
    test_mbi = {reinterpret_cast<void*>(UINTPTR_MAX - 4095), 4095, MEM_COMMIT, 4};
    CHECK(!sigdb::readable(UINTPTR_MAX - 4, 14), "runtime: diagnostic read size cannot wrap around address space");
    test_query = false;
    {
        Loaded x;
        kiln::test_log_throw = true;
        bool threw = false;
        try { sigdb::code_from_disk(); } catch (const std::runtime_error&) { threw = true; }
        CHECK(threw, "runtime: exercise call_once retry after a log allocation failure");
        CHECK(sigdb::code_from_disk(), "runtime: matching executable uses disk code");
        sigdb::Pattern p;
        std::string err;
        sigdb::parse_pattern("48 {n:d32}", p, err);
        int64_t n = 123;
        const auto& cv = sigdb::code();
        CHECK(!sigdb::hole_value_at(p, cv.live + cv.size - 1, "n", &n) && n == 123,
              "runtime: a section-end hole cannot fall through to live bytes");
        CHECK(!sigdb::hole_value_at(p, cv.live + cv.size, "n", &n),
              "runtime: a hole outside .text cannot fall through to live bytes");
        CHECK(!sigdb::hole_value_at(p, cv.live - 1, "n", &n), "runtime: hole before .text rejected");
        CHECK(cv.scope_end(cv.scan + 1, std::numeric_limits<size_t>::max()) == cv.end(),
              "runtime: overflowing scope size clamps within the view");
        CHECK(sigdb::scan(p, cv.scan, cv.end(), 0).empty(), "runtime: zero scan limit returns no hits");
    }
    {
        Loaded x;
        auto* at = x.live.data() + TestPe::kFunc;
        at[0] = 0xE9;
        const int32_t rel = 0x7FFF0000;
        std::memcpy(at + 1, &rel, 4);
        sigdb::init_code();
        CHECK(sigdb::g_code.view.disk, "runtime: a five-byte foreign hook stays on disk scan at the 1%% boundary");
        sigdb::Pattern p;
        std::string err;
        sigdb::parse_pattern("48 B8 {low:d32}", p, err);
        int64_t low = 0;
        CHECK(sigdb::hole_value_at(p, reinterpret_cast<uintptr_t>(at), "low", &low) &&
              low == static_cast<uint32_t>(kiln::test_image.base + 0x1100),
              "runtime: hole bytes under a foreign hook still come from the relocated disk view");
    }
    {
        Loaded x;
        // One byte differs, far below 1%, and layout/metadata are unchanged: no hook, another mod's in-place patch.
        // The file is still the loaded build, so the scan stays on it and the place is counted.
        x.live[0x1050] ^= 1;
        sigdb::init_code();
        CHECK(sigdb::g_code.view.disk, "runtime: a byte patched in place keeps the disk scan");
        CHECK(sigdb::g_code.in_place.sites == 1 && sigdb::g_code.in_place.bytes == 1 &&
                  sigdb::g_code.in_place.first == std::vector<uint32_t>{0x1050 - x.ft.text_rva},
              "runtime: the in-place patch is counted, with its offset in .text");
    }
    {
        Loaded x;
        // The same byte, but the file's hash is no verified build record: the file itself may be the changed one
        // (an exe replaced on disk after the game started), so the live code is scanned as before.
        x.live[0x1050] ^= 1;
        kiln::test_verified = false;
        sigdb::init_code();
        CHECK(!sigdb::g_code.view.disk && sigdb::g_code.in_place.sites == 0 && sigdb::g_code.runs.empty(),
              "runtime: a byte patched in place with no verified build record selects the live scan");
    }
    {
        Loaded x;
        auto* at = x.live.data() + TestPe::kFunc;
        at[0] = 0xE9;
        const int32_t rel = 0x7FFF0000;
        std::memcpy(at + 1, &rel, 4);
        kiln::test_verified = false;
        sigdb::init_code();
        CHECK(sigdb::g_code.view.disk && sigdb::g_code.in_place.sites == 0,
              "runtime: a hook is not counted as an in-place patch, and needs no build record to keep the disk scan");
    }
    {
        Loaded x;
        ++kiln::test_image.timestamp;
        sigdb::init_code();
        CHECK(!sigdb::g_code.view.disk, "runtime: same layout with a different build timestamp selects live scan");
    }
    {
        Loaded x;
        ++kiln::test_image.size;
        sigdb::init_code();
        CHECK(!sigdb::g_code.view.disk, "runtime: mismatched SizeOfImage selects live scan");
    }
    {
        Loaded x(true);
        sigdb::init_code();
        CHECK(sigdb::g_code.view.disk && sigdb::g_code.view.size == x.ft.text_vsize,
              "runtime: the file view includes the loader's zero-filled .text tail");
        CHECK(sigdb::g_code.live_diff_bytes == 0, "runtime: relocation spanning raw data and zero fill matches loader");
        sigdb::Pattern p;
        std::string err;
        sigdb::parse_pattern("?? ?? ?? ?? 00 {tail:d32}", p, err);
        int64_t value = -1;
        CHECK(sigdb::hole_value_at(p, sigdb::g_code.view.live + x.ft.text_rawsize - 4, "tail", &value) && value == 0,
              "runtime: hole spanning raw data and the zero-filled tail uses the full view");
    }
    {
        Loaded x;
        std::memset(x.live.data() + x.ft.text_rva, 0, x.ft.text_vsize);
        sigdb::init_code();
        CHECK(!sigdb::g_code.view.disk, "runtime: greater than 1%% differences select live scan");
    }
    {
        Loaded x;
        kiln::test_image.file = nullptr;
        sigdb::init_code();
        CHECK(!sigdb::g_code.view.disk, "runtime: missing mapping selects live scan");
    }
}

static void pool_and_resolver(const char* dir) {
    Loaded x;
    sigdb::init_code();
    const auto& cv = sigdb::g_code.view;
    sigdb::Pattern p;
    std::string err;
    sigdb::parse_pattern("48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 {helper:rel32}", p, err);
    std::vector<const sigdb::Pattern*> patterns(96, &p);
    std::vector<std::vector<const uint8_t*>> hits;
    std::vector<uint8_t> done;
    sigdb::scan_many(patterns, cv.scan, cv.end(), 2, hits, done);
    const auto expected = sigdb::scan(p, cv.scan, cv.end(), 2);
    CHECK(sigdb::scan_code(p, size_t{UINT32_MAX} + 1).size() == expected.size(),
          "runtime: maximum hooks-API capacity plus its sentinel is a wide scan limit");
    CHECK(expected.size() == 1 && std::all_of(done.begin(), done.end(), [](auto d) { return d == 1; }) &&
          std::all_of(hits.begin(), hits.end(), [&](const auto& h) { return h == expected; }),
          "runtime: pool joins all 96 scans with the sequential result");
    const auto file = std::filesystem::path(dir) / "resolver.json";
    {
        std::ofstream out(file);
        out << R"({"format":1,"symbols":{
          "root":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 {helper:rel32}"}]},
          "scoped":{"find":[{"pattern":"8B 81 {field:d32} C3","scope":{"symbol":"root","size":18446744073709551615}}]},
          "backward":{"find":[{"pattern":"E8 {negative:rel32} 8B 81","scope":{"symbol":"root","size":64}}]}
        }})";
    }
    sigdb::Resolver r;
    CHECK(r.load(file, ""), "runtime: scoped definitions load");
    r.resolve();
    uintptr_t a = 0;
    int64_t field = 0;
    CHECK(r.symbol("root", &a) && a == kiln::test_image.base + TestPe::kFunc,
          "runtime: unscoped disk match translates to live address");
    CHECK(r.symbol("helper", &a) && a == kiln::test_image.base + TestPe::kHelper,
          "runtime: rel32-captured scope symbol translates to live address");
    CHECK(r.symbol("scoped", &a) && a == kiln::test_image.base + TestPe::kFunc + 15 &&
          r.constant("field", &field) && field == 0x1234, "runtime: huge scope remains bounded and captures disk bytes");
    std::filesystem::remove(file);
    // A symbol with a pattern of its own that a capture elsewhere also names: when the two name different addresses,
    // the symbol is not resolved, and stays so through every later pass (the capture is not taken after all).
    {
        std::ofstream out(file);
        out << R"({"format":1,"symbols":{
          "root":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 {helper:rel32}"}]},
          "helper":{"find":[{"pattern":"8B 81 34 12 00 00 C3"}]},
          "later":{"find":[{"pattern":"E8 {negative:rel32} 8B 81","scope":{"symbol":"root","size":64}}]}
        }})";
    }
    sigdb::Resolver bad;
    CHECK(bad.load(file, ""), "runtime: a cross-checked definition loads");
    bad.resolve();
    CHECK(bad.symbol("root", &a) && !bad.symbol("helper", &a),
          "runtime: a symbol whose pattern and capture disagree is not resolved, on any pass");
    {
        std::ofstream out(file);
        out << R"({"format":1,"symbols":{
          "root":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 {helper:rel32}"}]},
          "helper":{"find":[{"pattern":"8B 81 34 12 00 00 C3 FF FF FF FF FF"}]}
        }})";
    }
    sigdb::Resolver fallback;
    CHECK(fallback.load(file, ""), "runtime: a definition with a failing pattern loads");
    fallback.resolve();
    CHECK(fallback.symbol("helper", &a) && a == kiln::test_image.base + TestPe::kHelper,
          "runtime: a symbol whose own pattern matches nothing is still taken from an agreeing capture");
    std::filesystem::remove(file);
}

// Since 0.2.0-dev.32.15 (pr-q3; tools/sigport/sigdb_check.py's rule): every strategy of a resolved symbol that matches
// exactly once must name the address the symbol resolved to, else the symbol is not resolved, with the reason. Judged
// once everything is settled: scoped strategies too, failures applied together (a failed symbol keeps its address for
// the judging of a strategy scoped to it), probes and one-strategy symbols left alone. Fragments follow the same rule.
static void strategies_agree(const char* dir) {
    Loaded x;
    sigdb::init_code();
    const auto file = std::filesystem::path(dir) / "agree.json";
    {
        // the function at kFunc: 48 B8 <imm64> E8 <rel32> | 8B 81 34 12 00 00 C3 (at kFunc + 15); CC elsewhere
        std::ofstream out(file);
        out << R"({"format":1,"symbols":{
          "root":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 {helper:rel32}"}]},
          "agree":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8"},{"pattern":"8B 81 34 12 00 00 C3","offset":-15}]},
          "split":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8"},{"pattern":"8B 81 34 12 00 00 C3"}]},
          "scoped_split":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8"},
                                  {"pattern":"8B 81 34 12 00 00 C3","scope":{"symbol":"root","size":64}}]},
          "many":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8"},{"pattern":"CC CC CC CC"}]},
          "later":{"find":[{"pattern":"11 22 33 44 55"},{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8"}]},
          "zscoped":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8"},
                             {"pattern":"8B 81 34 12 00 00 C3","offset":-15,"scope":{"symbol":"split","size":64}}]}
        },"features":{"f.agree":{"symbols":["agree","root"]},"f.split":{"symbols":["root","split"]}}})";
    }
    sigdb::Resolver r;
    CHECK(r.load(file, ""), "agree: definitions load");
    r.resolve();
    const uintptr_t fn = kiln::test_image.base + TestPe::kFunc;
    uintptr_t a = 0;
    CHECK(r.symbol("agree", &a) && a == fn, "agree: two strategies that name one address resolve");
    CHECK(!r.symbol("split", &a), "agree: two strategies that name two addresses leave the symbol unresolved");
    std::string name, text;
    bool constant = true;
    CHECK(!r.feature("f.split") && r.feature_problem("f.split", &name, &text, &constant) && name == "split" && !constant &&
              text == "strategies disagree: split is 0x1010, split.find[1] gives 0x101f",
          "agree: the feature is off and names the symbol with sigdb_check's words (got '%s')", text.c_str());
    CHECK(r.feature("f.agree"), "agree: a feature whose strategies agree stays on");
    CHECK(!r.symbol("scoped_split", &a) && r.feature_problem("f.split", nullptr, nullptr, nullptr),
          "agree: a scoped strategy that names another address counts too");
    CHECK(r.symbol("many", &a) && a == fn, "agree: a strategy that matches more than once names no address");
    CHECK(r.symbol("later", &a) && a == fn, "agree: a strategy that matches nowhere names no address");
    CHECK(r.symbol("zscoped", &a) && a == fn,
          "agree: the failures are applied together (a strategy scoped to a failed symbol is judged by its address)");
    sigdb::FragmentSummary fs;
    r.summarize(fs);
    CHECK(std::count_if(fs.problems.begin(), fs.problems.end(), [](const std::string& p) {
              return p.rfind("split: strategies disagree", 0) == 0 || p.rfind("scoped_split: strategies disagree", 0) == 0;
          }) == 2,
          "agree: the summary lists both symbols with the reason");

    // a mod's fragment: the same rule, its strategies scoped to a core symbol too
    const auto frag = std::filesystem::path(dir) / "agree-m.json";
    {
        std::ofstream out(frag);
        out << R"({"format":1,"symbols":{
          "m/split":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8"},
                             {"pattern":"8B 81 34 12 00 00 C3","scope":{"symbol":"root","size":64}}]},
          "m/agree":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8"},
                             {"pattern":"8B 81 34 12 00 00 C3","offset":-15,"scope":{"symbol":"root","size":64}}]}
        }})";
    }
    sigdb::Resolver m(&r);
    CHECK(m.load(frag, "m/"), "agree: a fragment loads");
    m.resolve();
    CHECK(!m.symbol("m/split", &a) && m.symbol("m/agree", &a) && a == fn, "agree: a fragment's strategies must agree too");
    std::filesystem::remove(frag);
    std::filesystem::remove(file);
}

// Since 0.2.0-dev.32.15 (pr-q3): kiln.hooks asks sigdb whether a function starts at a live address (the exe's exception
// table: hooks_fingerprint.h entry_of), and has the features naming a symbol whose entry detour it refused held for
// the rest of the session, beside the build record's holds.
static void function_starts(const char* dir) {
    Loaded x;
    sigdb::init_code();
    // an exception table in the live image at rva 0x2800 (the zeros behind .reloc): the function at kFunc, [0x1010, 0x1027)
    uint8_t* img = x.live.data();
    put<uint32_t>(x.live, 0x2800, TestPe::kFunc);
    put<uint32_t>(x.live, 0x2804, TestPe::kFunc + 0x17);
    put<uint32_t>(x.live, 0x2808, 0x2900);
    img[0x2900] = 1;  // unwind info version 1, no flags
    const kiln::hooks::fp::Pdata p{img, kiln::test_image.size, img + 0x2800, 1};
    const pe::CodeView& cv = sigdb::g_code.view;
    const uintptr_t base = kiln::test_image.base;
    std::string why;
    CHECK(cv.disk && sigdb::function_start_in(&p, cv, base + TestPe::kFunc, &why), "start: the begin of an entry");
    CHECK(!sigdb::function_start_in(&p, cv, base + TestPe::kFunc + 15, &why) &&
              why == "rva 0x101f is 0xf bytes into the function at rva 0x1010, not where a function starts (the exe's "
                     "exception table)",
          "start: inside a function is no start, and says where (got '%s')", why.c_str());
    CHECK(sigdb::function_start_in(&p, cv, base + TestPe::kHelper, &why),
          "start: in no entry, on a 16-byte boundary behind int3 padding: a leaf function");
    x.live[TestPe::kHelper - 1] = 0x00;  // another engine wrote the live byte before it: the exe file's byte decides
    CHECK(sigdb::function_start_in(&p, cv, base + TestPe::kHelper, &why), "start: the byte before is the exe file's");
    CHECK(!sigdb::function_start_in(&p, cv, base + TestPe::kHelper + 4, &why) &&
              why == "rva 0x1184 is in no function of the exe's exception table and not where a function without one "
                     "starts (on a 16-byte boundary behind int3 or ret padding)",
          "start: off a 16-byte boundary between functions is no start (got '%s')", why.c_str());
    CHECK(!sigdb::function_start_in(&p, cv, base + 0x2000, &why) && why == "rva 0x2000 is not in the exe's code (.text)",
          "start: outside .text is no start (got '%s')", why.c_str());
    CHECK(!sigdb::function_start_in(&p, cv, 0x10, &why) && why == "address 0x10 is not in the exe's code (.text)",
          "start: outside the exe is no start (got '%s')", why.c_str());
    CHECK(!sigdb::function_start_in(nullptr, cv, base + TestPe::kFunc, &why) &&
              why == "the exe has no exception table (.pdata), so Kiln cannot tell where its functions start",
          "start: no exception table decides nothing: no start, the safe side (got '%s')", why.c_str());

    // session holds
    const auto file = std::filesystem::path(dir) / "session.json";
    {
        std::ofstream out(file);
        out << R"({"format":1,"symbols":{
          "root":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 {helper:rel32}"}],
                  "sig":{"ret":"u32","args":[{"name":"self","type":"ptr"}]}},
          "tail":{"find":[{"pattern":"8B 81 {field:d32} C3"}]}
        },"features":{"f.root":{"symbols":["root"]},"f.both":{"symbols":["tail","root"]},"f.tail":{"symbols":["tail"]},
                      "f.rec":{"symbols":["tail"]}}})";
    }
    sigdb::Resolver r;
    CHECK(r.load(file, ""), "session: definitions load");
    r.resolve();
    r.set_holds({{"f.rec", "the record holds it", false}});
    uintptr_t a = 0;
    CHECK(r.symbol("root", &a) && a == base + TestPe::kFunc && r.feature("f.root") && r.feature("sig/root"), "session: all on first");
    const std::string reason = "root: rva 0x1010 is not where a function starts";
    std::vector<std::string> held = r.hold_symbols({"root"}, reason);
    std::sort(held.begin(), held.end());
    CHECK((held == std::vector<std::string>{"f.both", "f.root", "sig/root"}),
          "session: every feature naming the symbol, and its sig/ feature, is held (%zu)", held.size());
    CHECK(!r.feature("f.root") && !r.feature("f.both") && !r.feature("sig/root") && r.feature("f.tail") &&
              !r.feature("qualified/f.root"),
          "session: the held features answer false, the others stay on");
    std::string got;
    CHECK(r.held("f.root", &got) && got == reason && r.held("f.rec", &got) && got == "the record holds it",
          "session: held() gives each hold's reason");
    CHECK(!r.feature_problem("f.root", nullptr, nullptr, nullptr), "session: a hold is no unresolved piece");
    const auto failed = r.failed_features();
    CHECK(std::count(failed.begin(), failed.end(), "f.root") == 1 && std::count(failed.begin(), failed.end(), "sig/root") == 1 &&
              std::count(failed.begin(), failed.end(), "f.tail") == 0,
          "session: failed_features lists each held feature once");
    CHECK(r.hold_symbols({"root"}, "again").empty() && r.held("f.root", &got) && got == reason,
          "session: holding again adds nothing and keeps the first reason");
    CHECK(r.hold_symbols({"nothing"}, reason).empty(), "session: a name no feature has holds nothing");
    r.set_holds({});
    CHECK(r.feature("f.rec") && !r.feature("f.root"), "session: set_holds replaces the record's holds only");
    CHECK((r.names_at(base + TestPe::kFunc) == std::vector<std::string>{"root"}) && r.names_at(base + 1).empty(),
          "session: names_at lists the symbols at an address");
    const auto report = std::filesystem::path(dir) / "session-report.json";
    r.write_report(report);
    {
        std::ifstream in(report);
        const auto doc = nlohmann::json::parse(in, nullptr, false);
        CHECK(doc.is_object() && doc["held"].value("f.root", "") == reason && doc["features"].value("f.root", false),
              "session: the report's \"held\" names the session's holds; \"features\" stays what resolved");
    }
    sigdb::Resolver moved;
    moved = std::move(r);
    CHECK(!moved.feature("f.root") && moved.feature("f.tail"), "session: a moved resolver keeps its holds");
    std::filesystem::remove(report);
    std::filesystem::remove(file);
}

// kiln.hooks v2's accessors: the exe file's bytes at a live address, the symbol name at an address, and the symbols whose
// live bytes differed from the file's when they were resolved (with the 16 live bytes found then).
static void live_diff_accessors(const char* dir) {
    Loaded x;
    uint8_t* fn = x.live.data() + TestPe::kFunc;
    fn[0] = 0xE9;  // another engine's jmp over the function's first bytes, to far outside the image
    const int32_t rel = 0x10000000;
    std::memcpy(fn + 1, &rel, 4);
    test_query = true;
    test_mbi = {x.live.data(), x.live.size(), MEM_COMMIT, 4};
    sigdb::init_code();
    const auto file = std::filesystem::path(dir) / "livediff.json";
    {
        std::ofstream out(file);
        out << R"({"format":1,"symbols":{"root":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 {helper:rel32}"}]}}})";
    }
    sigdb::Resolver r;
    r.load(file, "");
    r.resolve();
    uintptr_t a = 0;
    CHECK(r.symbol("root", &a) && a == kiln::test_image.base + TestPe::kFunc, "live diffs: the hooked symbol still resolves on the file");
    std::vector<sigdb::LiveDiff> d;
    r.collect_live_diffs(d);
    CHECK(d.size() == 1 && d[0].symbol == "root" && d[0].address == a && d[0].at == a && d[0].bytes_ok && d[0].bytes[0] == 0xE9 &&
              d[0].by.rfind("jmp to", 0) == 0,
          "live diffs: the symbol is listed with the live bytes seen at resolve time and its jump");
    CHECK(r.name_at(a) == "root" && r.name_at(a + 1).empty(), "live diffs: name_at finds the symbol at an address");
    uint8_t got[5] = {};
    CHECK(sigdb::file_bytes(a, got, sizeof got) && got[0] == 0x48 && got[1] == 0xB8 && fn[0] == 0xE9,
          "live diffs: file_bytes returns the exe file's bytes, not the hook");
    CHECK(!sigdb::file_bytes(kiln::test_image.base + 1, got, sizeof got) &&
              !sigdb::file_bytes(a + x.ft.text_vsize, got, sizeof got),
          "live diffs: file_bytes refuses addresses outside .text");
    test_query = false;
    std::filesystem::remove(file);
}

// Descriptors of typed links (dev.28): `sig` in a symbol's entry or under "sigs", checked against the function's code
// as the exe file has it; "sig/<symbol>" is a feature. The test image's code: root = mov rax, imm64; call helper;
// then "scoped" = mov eax, [rcx+0x1234]; ret.
// Since 0.2.0-dev.32.15 (pr-s4): mid-link site contracts. Each one is checked against the code around its site when the
// definitions resolve; one that does not hold, cannot be decided or cannot be read holds every feature naming a symbol at
// its address for the session (load_and_resolve, load_fragment), and kiln.hooks asks site_check before a mid link.
static void site_contracts(const char* dir) {
    Loaded x;
    // the live image's headers and an exception table at rva 0x2800: the function at kFunc, [0x1010, 0x1027)
    std::memcpy(x.live.data(), x.pe.file.data(), 0x400);
    put<uint32_t>(x.live, 0x58 + 112 + 3 * 8, 0x2800);  // IMAGE_DIRECTORY_ENTRY_EXCEPTION
    put<uint32_t>(x.live, 0x58 + 112 + 3 * 8 + 4, 12);
    put<uint32_t>(x.live, 0x2800, TestPe::kFunc);
    put<uint32_t>(x.live, 0x2804, TestPe::kFunc + 0x17);
    put<uint32_t>(x.live, 0x2808, 0x2900);
    x.live[0x2900] = 1;
    sigdb::init_code();
    const uintptr_t base = kiln::test_image.base, fn = base + TestPe::kFunc;
    const auto file = std::filesystem::path(dir) / "sites.json";
    {
        // kFunc: 48 B8 <imm64> (mov rax, imm64) | +10 E8 <rel32> (call helper) | +15 8B 81 34 12 00 00 (mov eax,
        // [rcx+0x1234]) | +21 C3
        std::ofstream out(file);
        out << R"({"format":1,"symbols":{
          "s/good":{"find":[{"pattern":"8B 81 34 12 00 00 C3"}],
                    "site":{"reads":{"rax":["call rel"],"rcx":["call rel"]},"writes":{"rax":["kill: mov eax, dword [rcx+0x1234]"]}}},
          "s/slot":{"find":[{"pattern":"8B 81 {s.field:d32} C3"}]},
          "s/bad":{"find":[{"pattern":"E8 ?? ?? ?? ?? 8B 81"}]},
          "s/unbound":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8"}]},
          "s/odd":{"find":[{"pattern":"34 12 00 00 C3"}]}
        },"sites":{
          "s/slot":{"writes":{"[rcx+{s.field}]":["use: mov eax, dword [rcx+{s.field}]"]}},
          "s/bad":{"reads":{"rax":["mov eax, 0x1"]}},
          "s/unbound":{"reads":{"[rsp+{s.none}]":["entry"],"rcx":["entry"]}},
          "s/odd":{"reads":["r14d"]},
          "s/missing":{"reads":{"rax":["entry"]}}
        },"features":{"f.good":{"symbols":["s/good"]},"f.slot":{"symbols":["s/slot"]},"f.bad":{"symbols":["s/bad"]},
                      "f.mixed":{"symbols":["s/good","s/bad"]},"f.unbound":{"symbols":["s/unbound"]},"f.odd":{"symbols":["s/odd"]}}})";
    }
    {
        sigdb::Resolver r;
        CHECK(r.load(file, ""), "site: a file with site blocks and a sites section loads");
        r.resolve();
        sigdb::SiteInfo info;
        CHECK(r.site("s/good", &info) && info.status == sigdb::SigStatus::Match && info.address == fn + 15 &&
                  info.fingerprint.find(R"("rax":"call rel")") != std::string::npos,
              "site: a contract in the symbol's entry holds (got '%s')", info.text.c_str());
        CHECK(r.site("s/slot", &info) && info.status == sigdb::SigStatus::Match,
              "site: a slot named by a constant the symbol captures (got '%s')", info.text.c_str());
        CHECK(r.site("s/bad", &info) && info.status == sigdb::SigStatus::Mismatch &&
                  info.text == "rax (read by the link): the code before the site sets it with `mov rax, imm64`, the contract "
                               "accepts `mov eax, 0x1`",
              "site: a register set otherwise is a mismatch, in words (got '%s')", info.text.c_str());
        CHECK(r.site("s/unbound", &info) && info.status == sigdb::SigStatus::Match &&
                  info.text == "rcx (read): as measured; not checked: [rsp+{s.none}] (a constant did not resolve)",
              "site: a slot whose constant did not resolve is left out of the check, and says so (got '%s')", info.text.c_str());
        CHECK(r.site("s/odd", &info) && info.status == sigdb::SigStatus::Bad && info.address == fn + 17 &&
                  info.text.rfind("the site contract is malformed: ", 0) == 0,
              "site: a malformed contract on a resolved symbol (got '%s')", info.text.c_str());
        CHECK(r.site("s/missing", &info) && info.status == sigdb::SigStatus::Unresolved && info.text == "not defined" &&
                  info.address == 0,
              "site: a contract for a name nothing defines");
        const auto failed = r.failed_sites();
        CHECK(failed.size() == 2, "site: two resolved sites whose contracts do not hold (%zu)", failed.size());
        std::string why;
        CHECK(r.site_failure(fn + 10, &why) &&
                  why.rfind("s/bad: the mid-link site contract does not hold on this game build: rax (read by the link)", 0) == 0 &&
                  !r.site_failure(fn + 15, &why) && !r.site_failure(base, &why),
              "site: site_failure names the failed site's symbol and reason; a site that holds and a place without one pass");
        CHECK(r.feature("f.bad") && r.feature("f.good"), "site: resolve alone holds nothing (load_and_resolve applies the holds)");
        const auto report = std::filesystem::path(dir) / "sites-report.json";
        r.write_report(report);
        std::ifstream in(report);
        const auto doc = nlohmann::json::parse(in, nullptr, false);
        CHECK(doc.is_object() && doc["sites"]["s/good"].value("status", "") == "match" &&
                  doc["sites"]["s/bad"].value("status", "") == "mismatch" && doc["sites"]["s/odd"].value("status", "") == "bad" &&
                  doc["sites"]["s/good"]["fingerprint"]["reads"].value("rcx", "") == "call rel",
              "site: the report has every contract's status, words and the code's texts");
        in.close();
        std::filesystem::remove(report);
    }
    // the core's own load: the holds are applied, and kiln.hooks' question is answered
    CHECK(sigdb::load_and_resolve(file), "site: the core loads the definitions");
    std::string reason;
    CHECK(!sigdb::feature("f.bad") && !sigdb::feature("f.mixed") && !sigdb::feature("f.odd") && sigdb::feature("f.good") &&
              sigdb::feature("f.slot") && sigdb::feature("f.unbound"),
          "site: every feature naming a symbol at a failed site is off for the session; the others stay on (a contract "
          "with an unbound slot too)");
    CHECK(sigdb::held("f.bad", &reason) &&
              reason.rfind("s/bad: the mid-link site contract does not hold on this game build: rax (read by the link)", 0) == 0,
          "site: held() gives the contract's reason (got '%s')", reason.c_str());
    uintptr_t a = 0;
    CHECK(sigdb::symbol("s/bad", &a) && a == fn + 10, "site: the symbol itself still resolves");
    std::string why;
    CHECK(!sigdb::site_check(fn + 10, &why, true, 0) && why == reason && sigdb::site_check(fn + 15, &why, true, 0) &&
              sigdb::site_check(base, &why, true, 0),
          "site: site_check refuses Kiln's link at the failed site with the same reason and passes the others");
    CHECK(sigdb::site_check(fn + 10, &why, false, 77) && sigdb::site_check(fn + 10, &why, false, 0),
          "site: a mod's link at a site Kiln's contract fails is the mod's (Kiln's measurement is Kiln's)");
    sigdb::SiteInfo info;
    CHECK(sigdb::site("s/good", &info) && info.status == sigdb::SigStatus::Match &&
              (sigdb::site_symbols() == std::vector<std::string>{"s/bad", "s/good", "s/missing", "s/odd", "s/slot", "s/unbound"}),
          "site: site() and site_symbols() read the core's contracts");
    // a mod's fragment with its own contract that does not hold: its feature is held, the core's are untouched
    const auto frag = std::filesystem::path(dir) / "sites-m.json";
    {
        std::ofstream out(frag);
        out << R"({"format":1,"symbols":{"m/at":{"find":[{"pattern":"8B 81 34 12 00 00 C3"}],
                                             "site":{"reads":{"rcx":["mov rcx, rdx"]}}}},
                   "features":{"m/f":{"symbols":["m/at"]}}})";
    }
    std::string err;
    CHECK(sigdb::load_fragment("m", frag, {}, nullptr, &err, 77), "site: a fragment with a contract loads (%s)", err.c_str());
    const auto rows = sigdb::fragment_features("m");
    CHECK(rows.size() == 1 && rows[0].name == "m/f" && !rows[0].ok && rows[0].held.find("m/at: the mid-link site contract") == 0,
          "site: the fragment's feature is held with the reason");
    CHECK(sigdb::site_check(fn + 15, &why, true, 0) && sigdb::feature("f.good") && sigdb::site("m/at", &info) &&
              info.status == sigdb::SigStatus::Mismatch,
          "site: a fragment's contract holds only the fragment's features: the core's feature and Kiln's link at that "
          "address stay (a mod's measurement never takes Kiln's links away)");
    CHECK(!sigdb::site_check(fn + 15, &why, false, 77) && why.rfind("m/at: the mid-link site contract", 0) == 0 &&
              sigdb::site_check(fn + 15, &why, false, 78),
          "site: the owner that loaded the fragment is refused there; another mod is not");
    sigdb::unload_fragment("m");
    std::filesystem::remove(frag);
    sigdb::g_core = sigdb::Resolver{};
    sigdb::g_core_loaded = false;
    std::filesystem::remove(file);
}

// Since 0.2.0-dev.32.15: on sigdb's live-code fallback the site pass reads the live code, so another module's hook in the
// code before a site can fail its contract; the reason says the live code was read and names the hook. The file's code
// (the default) does not see the hook at all.
static void site_contracts_live(const char* dir) {
    for (const bool live : {false, true}) {
        Loaded x(false, 0x4000);
        std::memcpy(x.live.data(), x.pe.file.data(), 0x400);
        put<uint32_t>(x.live, 0x58 + 112 + 3 * 8, 0x2800);  // IMAGE_DIRECTORY_ENTRY_EXCEPTION
        put<uint32_t>(x.live, 0x58 + 112 + 3 * 8 + 4, 12);
        put<uint32_t>(x.live, 0x2800, TestPe::kFunc);
        put<uint32_t>(x.live, 0x2804, TestPe::kFunc + 0x17);
        put<uint32_t>(x.live, 0x2808, 0x2900);
        x.live[0x2900] = 1;
        const uintptr_t base = kiln::test_image.base, fn = base + TestPe::kFunc;
        // another module's hook: the call at kFunc + 10 becomes a jump to relay-mod.dll
        test_module_lo = base + 0x3800;
        test_module_hi = base + 0x3900;
        x.live[TestPe::kFunc + 10] = 0xE9;
        const int32_t rel = static_cast<int32_t>(0x3800 - (TestPe::kFunc + 15));
        std::memcpy(x.live.data() + TestPe::kFunc + 11, &rel, 4);
        test_query = true;
        test_mbi = {x.live.data(), x.live.size(), MEM_COMMIT, 4};
        if (live) kiln::test_image.file = nullptr;
        sigdb::init_code();
        CHECK(sigdb::g_code.view.disk == !live, "site live: the %s code is read", live ? "live" : "file's");
        const auto file = std::filesystem::path(dir) / "sites-live.json";
        {
            std::ofstream out(file);
            out << R"({"format":1,"symbols":{"s/good":{"find":[{"pattern":"8B 81 34 12 00 00 C3"}],
                      "site":{"reads":{"rax":["call rel"],"rcx":["call rel"]}}}},"features":{"f.good":{"symbols":["s/good"]}}})";
        }
        sigdb::Resolver r;
        CHECK(r.load(file, ""), "site live: the definitions load");
        r.resolve();
        sigdb::SiteInfo info;
        CHECK(r.site("s/good", &info) && info.address == fn + 15, "site live: the site resolves");
        if (!live) {
            CHECK(info.status == sigdb::SigStatus::Match, "site live: the file's code has no hook: the contract holds (got '%s')",
                  info.text.c_str());
        } else {
            CHECK(info.status == sigdb::SigStatus::Mismatch &&
                      info.text.find("this start reads the game's live code (the exe file could not be mapped)") != std::string::npos &&
                      info.text.find("another module hooked that code at rva 0x101a (jmp to relay-mod.dll+0x0") != std::string::npos &&
                      info.text.find("that hook, not the game build, may be what the contract sees") != std::string::npos,
                  "site live: the contract fails on the hooked live code and the reason names the hook (got '%s')",
                  info.text.c_str());
            std::string why;
            CHECK(r.site_failure(fn + 15, &why) && why.find("relay-mod.dll") != std::string::npos,
                  "site live: the refusal's reason names it too");
        }
        std::filesystem::remove(file);
        test_query = false;
        test_module_lo = test_module_hi = 0;
    }
}

static void sig_blocks(const char* dir) {
    Loaded x;
    uint8_t* fn = x.live.data() + TestPe::kFunc + 15;  // "scoped", hooked in the live image by another engine
    fn[0] = 0xE9;
    const int32_t rel = 0x10000000;
    std::memcpy(fn + 1, &rel, 4);
    test_query = true;
    test_mbi = {x.live.data(), x.live.size(), MEM_COMMIT, 4};
    sigdb::init_code();
    const auto file = std::filesystem::path(dir) / "sigs.json";
    const char* symbols = R"("symbols":{
          "root":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 {helper:rel32}"}],
                  "sig":{"ret":"u32","args":[{"name":"self","type":"keen::Thing*"}],"invoke":"tick"}},
          "helper":{"sig":{"args":[]}},
          "scoped":{"find":[{"pattern":"8B 81 {field:d32} C3","scope":{"symbol":"root","size":64}}]}
        })";
    auto write = [&](const std::string& rest) {
        std::ofstream out(file);
        out << "{\"format\":1," << symbols << rest << "}";
    };
    write(R"(,"structs":{"Pair":{"size":16,"align":8,"fields":[{"name":"a","type":"u64","offset":0},{"name":"b","type":"u64","offset":8}]}},
          "sigs":{"scoped":{"ret":"u32","args":[{"name":"self","type":"ptr"}],"abi":{"reads":["rcx"],"stack":[],"ret":"rax"}},
                  "missing":{"sret":"Pair","args":[{"name":"x","type":"u8"}]}})");
    sigdb::Resolver r;
    CHECK(r.load(file, ""), "sig: a file with sig blocks, a sigs section and structs loads");
    r.resolve();
    uintptr_t a = 0;
    sigdb::SigInfo info;
    CHECK(r.symbol("scoped", &a) && r.sig("scoped", &info) && info.status == sigdb::SigStatus::Match && info.address == a &&
              info.fingerprint.find(R"("reads":["rcx"])") != std::string::npos && fn[0] == 0xE9,
          "sig: a descriptor under \"sigs\" matches its function, read from the file's bytes although the live entry is hooked");
    CHECK(r.feature("sig/scoped") && !r.feature_problem("sig/scoped", nullptr, nullptr, nullptr),
          "sig: sig/<symbol> is a feature that is on");
    CHECK(r.sig("root", &info) && info.status == sigdb::SigStatus::Match && r.feature("sig/root"),
          "sig: a descriptor in the symbol's own entry (the function passes rcx on to its callee)");
    CHECK(r.symbol("helper", &a) && r.sig("helper", &info) && info.status != sigdb::SigStatus::Unresolved && info.address == a,
          "sig: an entry that holds only a descriptor leaves the name to its capture");
    std::string name, text;
    bool constant = true;
    CHECK(r.sig("missing", &info) && info.status == sigdb::SigStatus::Unresolved && !r.feature("sig/missing") &&
              r.feature_problem("sig/missing", &name, &text, &constant) && name == "missing" && text == "not defined" && !constant,
          "sig: a described symbol that does not resolve is off, and says why");
    const auto names = r.feature_names();
    const auto failed = r.failed_features();
    CHECK(std::count(names.begin(), names.end(), "sig/scoped") == 1 && std::count(names.begin(), names.end(), "sig/missing") == 1 &&
              std::count(failed.begin(), failed.end(), "sig/missing") == 1 && std::count(failed.begin(), failed.end(), "sig/scoped") == 0,
          "sig: the features are listed");
    CHECK(r.sig_at(kiln::test_image.base + TestPe::kFunc + 15, &info) && info.symbol == "scoped" && !r.sig_at(1, &info),
          "sig: sig_at finds the described symbol at an address");
    CHECK(!r.sig("nothing", &info) && !r.feature("sig/nothing"), "sig: a symbol without a descriptor has no feature");

    // the function does not fit the descriptor: the feature is off, the symbol still resolves
    write(R"(,"sigs":{"scoped":{"args":[{"name":"scale","type":"f32"}]}})");
    sigdb::Resolver wrong;
    CHECK(wrong.load(file, ""), "sig: a wrong descriptor loads");
    wrong.resolve();
    CHECK(wrong.symbol("scoped", &a) && wrong.sig("scoped", &info) && info.status == sigdb::SigStatus::Mismatch &&
              !wrong.feature("sig/scoped") && wrong.feature_problem("sig/scoped", &name, &text, &constant) &&
              text == "descriptor arg 1 'scale' is xmm0, the function reads [rcx]",
          "sig: a float where the function reads rcx is a mismatch naming the argument; the symbol still resolves");
    write(R"(,"sigs":{"scoped":{"args":[{"name":"self","type":"ptr"}],"abi":{"reads":["rcx","rdx"]}}})");
    sigdb::Resolver stale;
    stale.load(file, "");
    stale.resolve();
    CHECK(stale.sig("scoped", &info) && info.status == sigdb::SigStatus::Mismatch && info.text.find("review the descriptor") != std::string::npos,
          "sig: a stored fingerprint that the code no longer has is a mismatch");
    // malformed descriptors
    write(R"(,"sigs":{"scoped":{"args":[{"name":"v","type":"Vec9"}]}})");
    sigdb::Resolver bad;
    CHECK(bad.load(file, ""), "sig: a descriptor with an unknown type still loads the file");
    bad.resolve();
    CHECK(bad.symbol("scoped", &a) && bad.sig("scoped", &info) && info.status == sigdb::SigStatus::Bad && !bad.feature("sig/scoped") &&
              bad.feature_problem("sig/scoped", &name, &text, &constant) && text.find("Vec9") != std::string::npos,
          "sig: ...and is off with the reason");
    write(R"(,"sigs":{"scoped":{"args":[{"name":"self","type":"ptr"}],"abi":"trust"}})");
    sigdb::Resolver core_trust;
    core_trust.load(file, "");
    core_trust.resolve();
    CHECK(core_trust.sig("scoped", &info) && info.status == sigdb::SigStatus::Bad, "sig: a core descriptor may not say trust");
    write(R"(,"sigs":{"root":{"args":[]}})");
    sigdb::Resolver twice;
    CHECK(!twice.load(file, "") && twice.load_error.find("two sig blocks") != std::string::npos, "sig: two descriptors for one symbol are refused");
    write(R"(,"sigs":{"@probe":{"args":[]}})");
    sigdb::Resolver probe;
    CHECK(!probe.load(file, ""), "sig: a probe cannot carry a descriptor");
    write(R"(,"structs":{"Pair":{"size":0}})");
    sigdb::Resolver bad_struct;
    CHECK(!bad_struct.load(file, ""), "sig: a malformed struct is refused at load");
    // a fragment: names carry its prefix, trust is allowed, the core's structs are visible
    {
        std::ofstream out(file);
        out << R"({"format":1,"symbols":{"mod/scoped":{"find":[{"pattern":"8B 81 34 12 00 00 C3"}],
                 "sig":{"sret":"Pair","args":[],"abi":"trust"}}},
                 "sigs":{"other/x":{"args":[]}}})";
    }
    sigdb::Resolver frag(&r);
    CHECK(!frag.load(file, "mod/") && frag.load_error.find("other/x") != std::string::npos,
          "sig: a fragment's sigs section may only describe its own names");
    {
        std::ofstream out(file);
        out << R"({"format":1,"symbols":{"mod/scoped":{"find":[{"pattern":"8B 81 34 12 00 00 C3"}],
                 "sig":{"sret":"Pair","args":[],"abi":"trust"}}}})";
    }
    sigdb::Resolver frag2(&r);
    CHECK(frag2.load(file, "mod/"), "sig: a fragment with a trusted descriptor loads");
    frag2.resolve();
    CHECK(frag2.sig("mod/scoped", &info) && info.status == sigdb::SigStatus::Match && info.json.find("Pair") != std::string::npos,
          "sig: a fragment's descriptor uses a struct the core declared; its sret buffer is the rcx the function reads");
    uintptr_t status_address = 0;
    sigdb::SigStatus status = sigdb::SigStatus::Unresolved;
    std::string status_text = "old";
    CHECK(frag2.sig_status("mod/scoped", &status_address, &status, &status_text) &&
              status_address == info.address && status == info.status && status_text.empty(),
          "status-only read returns address and Match without diagnostic payloads");
    CHECK(!frag2.sig_status("mod/absent", &status_address, &status, &status_text),
          "status-only read does not invent an absent descriptor");
    const auto stale_report = std::filesystem::path(dir) / "typed-stale-report.json";
    frag2.write_report(stale_report);
    {
        std::ofstream out(file);
        out << R"({"format":1,"symbols":{"mod/scoped":{"find":[{"pattern":"8B 81 34 12 00 00 C3"}],
                 "sig":{"args":[{"name":"scale","type":"f32"}]}}}})";
    }
    sigdb::Resolver mismatch(&r);
    CHECK(mismatch.load(file, "mod/"), "sig query: replacement descriptor loads");
    mismatch.resolve();
    mismatch.write_report(std::filesystem::path(dir)); // opening a directory as a report fails
    CHECK(mismatch.sig("mod/scoped", &info) && info.status == sigdb::SigStatus::Mismatch,
          "sig query: failed report replacement cannot turn a mismatching resolver on");
    CHECK(mismatch.sig_status("mod/scoped", &status_address, &status, &status_text) &&
              status == info.status && status_address == info.address && status_text == info.text,
          "status-only read sees replacement mismatch and its reason");
    {
        std::ifstream in(stale_report);
        nlohmann::json old; in >> old;
        CHECK(old["sigs"]["mod/scoped"]["status"] == "match", "sig query: stale matching report remains readable");
    }
    frag2.write_report(std::filesystem::path(dir));
    CHECK(frag2.sig("mod/scoped", &info) && info.status == sigdb::SigStatus::Match && info.descriptor.sret,
          "sig query: failed report write cannot turn a matching resolver off; parsed descriptor is returned");
    std::filesystem::remove(stale_report);
    test_query = false;
    std::filesystem::remove(file);
}

// Another mod changed a byte of the function in place before Kiln's scan (a player's report of 14 Nov 2026: The Worst
// Map Mod's map marker patches). A scan of the live code no longer finds the function; the file's code does, and the
// symbol is listed as patched in place.
static void in_place_patch(const char* dir) {
    Loaded x;
    uint8_t* fn = x.live.data() + TestPe::kFunc;
    fn[0] = 0x49;  // was 48: mov rax, imm64 became mov r8, imm64
    test_query = true;
    test_mbi = {x.live.data(), x.live.size(), MEM_COMMIT, 4};
    sigdb::init_code();
    sigdb::Pattern p;
    std::string err;
    sigdb::parse_pattern("48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 {helper:rel32}", p, err);
    const uint8_t* live_text = x.live.data() + x.ft.text_rva;
    CHECK(sigdb::scan(p, live_text, live_text + x.ft.text_vsize, 2).empty(),
          "in place: the patched live code hides the function from a live scan");
    const auto file = std::filesystem::path(dir) / "inplace.json";
    {
        std::ofstream out(file);
        out << R"({"format":1,"symbols":{"root":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 {helper:rel32}"}]}}})";
    }
    sigdb::Resolver r;
    r.load(file, "");
    r.resolve();
    uintptr_t a = 0;
    CHECK(sigdb::g_code.view.disk && r.symbol("root", &a) && a == kiln::test_image.base + TestPe::kFunc,
          "in place: the symbol resolves on the file's code");
    std::vector<sigdb::LiveDiff> d;
    r.collect_live_diffs(d);
    CHECK(d.size() == 1 && d[0].symbol == "root" && d[0].at == a && d[0].bytes_ok && d[0].bytes[0] == 0x49 &&
              d[0].by == "bytes changed in place",
          "in place: the symbol is listed with its live bytes, as changed in place");
    test_query = false;
    std::filesystem::remove(file);
}

// The real client exe through the production view selection (a player's report of 14 Nov 2026): every function Kiln
// resolves is hooked by another engine, and The Worst Map Mod's four places (client build 26430625; on another build
// four other bytes) are patched in place, all before Kiln's scan.
static void real_client_in_place(const std::string& exe, const std::filesystem::path& sigdb_dir) {
    std::ifstream in(exe, std::ios::binary);
    if (!in) {
        std::printf("SKIP client view selection: cannot read %s\n", exe.c_str());
        return;
    }
    std::vector<uint8_t> file((std::istreambuf_iterator<char>(in)), {});
    pe::FileText ft;
    std::string err;
    if (!pe::parse_file_text(file.data(), file.size(), ft, err) || ft.file_bytes() < ft.text_vsize ||
        !ft.relocs64.empty() || !ft.relocs32.empty()) {
        std::printf("SKIP client view selection: %s\n", err.empty() ? "the exe needs a private copy of .text" : err.c_str());
        return;
    }
    std::vector<uint8_t> live(ft.size_of_image, 0);
    uint8_t* l_text = live.data() + ft.text_rva;
    const uint8_t* f_text = file.data() + ft.text_raw;
    std::memcpy(l_text, f_text, ft.text_vsize);
    auto& img = kiln::test_image;
    img = {};
    img.base = reinterpret_cast<uintptr_t>(live.data());
    img.size = ft.size_of_image;
    img.text = l_text;
    img.text_size = ft.text_vsize;
    img.timestamp = ft.timestamp;
    img.side = KILN_SIDE_CLIENT;
    img.file = file.data();
    img.file_size = file.size();

    const auto defs = unscoped_defs(sigdb_dir, "client");
    const pe::CodeView on_file{f_text, ft.text_vsize, reinterpret_cast<uintptr_t>(l_text), true};
    std::map<std::string, uintptr_t> want;
    for (const Def& d : defs) {
        const auto h = sigdb::scan(d.p, on_file.scan, on_file.end(), 2);
        if (h.size() == 1) want[d.name] = on_file.to_live(h[0]) + d.offset;
    }
    for (auto& [name, addr] : want) {
        auto* at = reinterpret_cast<uint8_t*>(addr);
        if (at < l_text || at + 5 > l_text + ft.text_vsize) continue;
        at[0] = 0xE9;
        const int32_t rel = 0x7FFF0000;
        std::memcpy(at + 1, &rel, 4);
    }
    // Hooks closer than five bytes overwrite each other and read as no hook; count those before the patches.
    const size_t before = pe::other_differences(f_text, l_text, ft.text_vsize, reinterpret_cast<uintptr_t>(l_text), img.base,
                                                img.size).sites;
    size_t patched = 0;
    for (uint32_t rva : {0x31629du, 0x3168c9u, 0xd33058u, 0xd331eeu})
        if (rva >= ft.text_rva && rva - ft.text_rva < ft.text_vsize) live[rva] ^= 0x01, ++patched;
    auto resolved = [&](const pe::CodeView& cv) {
        size_t n = 0;
        for (const Def& d : defs) {
            const auto it = want.find(d.name);
            if (it == want.end()) continue;
            const auto h = sigdb::scan(d.p, cv.scan, cv.end(), 2);
            if (h.size() == 1 && cv.to_live(h[0]) + d.offset == it->second) ++n;
        }
        return n;
    };

    sigdb::g_code = {};
    kiln::test_verified = true;
    sigdb::init_code();
    CHECK(patched == 4 && sigdb::g_code.view.disk && sigdb::g_code.in_place.sites == before + 4,
          "client: %zu hooked functions and four in-place patches on a verified build keep the disk scan (%zu in-place "
          "places, %zu of them hooks that overwrite each other)",
          want.size(), sigdb::g_code.in_place.sites, before);
    const size_t on_disk = resolved(sigdb::g_code.view);
    CHECK(!want.empty() && on_disk == want.size(), "client: the selected view resolves all %zu symbols (%zu)", want.size(), on_disk);

    sigdb::g_code = {};
    kiln::test_verified = false;
    sigdb::init_code();
    const size_t on_live = resolved(sigdb::g_code.view);
    CHECK(!sigdb::g_code.view.disk && on_live < want.size(),
          "client: the same code with no verified build record is scanned live, where the hooks hide %zu of %zu symbols",
          want.size() - on_live, want.size());
    kiln::test_verified = true;
    sigdb::g_code = {};
    img = {};
}

static void hook_guard() {
    struct Hook { bool on = true; int restores = 0; bool enabled() { return on; }
                  bool disable() { ++restores; on = false; return true; } } h;
    std::array<uint8_t, 32> bytes{};
    bytes[0] = 0xE9;
    kiln::hooks::HookGuard guard;
    guard.armed(bytes.data());
    int logs = 0;
    CHECK(guard.disable(h, [&] { ++logs; }) && !h.on && h.restores == 1 && !logs,
          "guard: owned jump disables normally");
    h.on = true;
    guard.armed(bytes.data());
    ++bytes[1];  // another E9 destination: opcode-only checks would miss it
    CHECK(!guard.disable(h, [&] { ++logs; }) && h.on && h.restores == 1 && logs == 1,
          "guard: foreign jump stays armed without restoring bytes");
    CHECK(!guard.disable(h, [&] { ++logs; }) && logs == 1, "guard: foreign jump is logged once");
    bytes[0] = 0xFF; bytes[1] = 0x25;
    CHECK(!guard.disable(h, [&] { ++logs; }) && h.on && logs == 1, "guard: far foreign jump stays armed");
}

static void diff_budget() {
    std::array<uint8_t, 1000> file{}, live{};
    file.fill(0xCC);
    live = file;
    const uintptr_t base = 0x100000, text = base + 0x1000;
    auto hook = [&](size_t off) {
        live[off] = 0xE9;
        int32_t d = 0x55555555;
        std::memcpy(live.data() + off + 1, &d, 4);
    };
    hook(20); hook(995);  // exactly 1%, including a hook in the final five bytes
    size_t n = 0;
    pe::diff_runs(file.data(), live.data(), live.size(), 0, &n);
    CHECK(n == live.size() / 100 && pe::only_hook_differences(file.data(), live.data(), live.size(), text, base, 0x2000),
          "runtime: exactly 1%% hook differences, including section-end hook, remain eligible for disk scan");
    live[200] ^= 1;
    CHECK(!pe::only_hook_differences(file.data(), live.data(), live.size(), text, base, 0x2000),
          "runtime: an unrelated code byte is not hidden by recognised hooks");
    live[200] ^= 1;
    // The first difference no form covers is reported, so the fallback can name the patch that tripped it.
    live[200] ^= 1;
    size_t first = 9999;
    CHECK(!pe::only_hook_differences(file.data(), live.data(), live.size(), text, base, 0x2000, nullptr, &first) &&
              first == 200,
          "runtime: the first uncovered difference is reported, past the recognised hooks");
    live[200] ^= 1;
    // A redirected call (ShroudForge's native runtime and the main menu's two Settings calls): the opcode stays, the
    // operand goes from a place in the image to one outside it.
    auto call = [&](std::array<uint8_t, 1000>& code, size_t off, uintptr_t to) {
        code[off] = 0xE8;
        const int32_t d = static_cast<int32_t>(static_cast<int64_t>(to) - static_cast<int64_t>(text + off + 5));
        std::memcpy(code.data() + off + 1, &d, 4);
    };
    const uintptr_t relay = base + 0x40000, in_image = text + 0x300;
    call(file, 300, in_image); call(live, 300, relay);
    call(file, 400, in_image); call(live, 400, relay);
    CHECK(pe::only_hook_differences(file.data(), live.data(), live.size(), text, base, 0x2000),
          "runtime: calls sent from the image to outside it are another engine's, the disk scan stays");
    static uintptr_t asked;
    asked = 0;
    CHECK(pe::only_hook_differences(file.data(), live.data(), live.size(), text, base, 0x2000,
                                    [](uintptr_t to) { asked = to; return true; }) && asked == relay,
          "runtime: the redirected call's target is the one asked about");
    CHECK(!pe::only_hook_differences(file.data(), live.data(), live.size(), text, base, 0x2000, [](uintptr_t) { return false; }),
          "runtime: a call redirected to a place that cannot be called is not accepted");
    call(live, 400, text + 0x380);
    CHECK(!pe::only_hook_differences(file.data(), live.data(), live.size(), text, base, 0x2000),
          "runtime: a call moved to another place inside the image is not a hook");
    call(live, 400, relay);
    file[400] = 0xCC; live[400] = 0xE8;
    CHECK(!pe::only_hook_differences(file.data(), live.data(), live.size(), text, base, 0x2000),
          "runtime: a call written over other bytes is not a redirected call");
    file[400] = 0xE8;
    call(file, 400, base + 0x50000);
    CHECK(!pe::only_hook_differences(file.data(), live.data(), live.size(), text, base, 0x2000),
          "runtime: bytes after an E8 that were no call into the image are not a redirected call");
    call(file, 400, in_image);
    live[399] ^= 1;
    CHECK(!pe::only_hook_differences(file.data(), live.data(), live.size(), text, base, 0x2000),
          "runtime: a changed byte before a redirected call is not covered by it");
    live[399] ^= 1;
    live[405] ^= 1;
    CHECK(!pe::only_hook_differences(file.data(), live.data(), live.size(), text, base, 0x2000),
          "runtime: a changed byte after a redirected call is not covered by it");
    live[405] ^= 1;
    call(file, 995, in_image); call(live, 995, relay);
    CHECK(pe::only_hook_differences(file.data(), live.data(), live.size(), text, base, 0x2000),
          "runtime: a redirected call in the final five bytes is read to the end and no further");
    // A call in the file that went to the image but not to its code (data behind the section) is no call to judge by.
    call(file, 400, base + 0x1800); call(live, 400, relay);
    CHECK(!pe::only_hook_differences(file.data(), live.data(), live.size(), text, base, 0x2000),
          "runtime: bytes after an E8 that pointed into the image but not into its code are not a redirected call");
    call(file, 400, in_image);
    // An E8 inside another instruction's immediate (review of 6a78171d): mov rax, imm64 with other imm64 bytes. Its four
    // bytes read as a call from the code to outside the image; what stands at that place decides.
    const std::array<uint8_t, 10> mov_was{0x48, 0xB8, 0xE8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};
    const std::array<uint8_t, 10> mov_now{0x48, 0xB8, 0xE8, 0xF9, 0xEF, 0x03, 0x00, 0x00, 0x00, 0x00};
    std::memcpy(file.data() + 500, mov_was.data(), 10);
    std::memcpy(live.data() + 500, mov_now.data(), 10);
    CHECK(!pe::only_hook_differences(file.data(), live.data(), live.size(), text, base, 0x2000,
                                     [](uintptr_t to) { return to == 0x100000 + 0x40000; }),
          "runtime: an E8 in an immediate whose bytes point at no relay and no module is not a redirected call");
    std::memcpy(live.data() + 500, mov_was.data(), 10);
    const std::array<uint8_t, 14> abs_jump{0xFF, 0x25, 0, 0, 0, 0, 1, 2, 3, 4, 5, 6, 7, 8};
    const std::array<uint8_t, 14> near_jump{0xE9, 1, 2, 3, 4};
    const std::array<uint8_t, 14> mov_jump{0x48, 0xB8, 1, 2, 3, 4, 5, 6, 7, 8, 0xFF, 0xE0};
    const std::array<uint8_t, 14> plain{0x48, 0x89, 0x5C, 0x24, 0x08, 0x57, 0x48, 0x83, 0xEC, 0x20};
    const std::array<uint8_t, 14> rip_jump{0xFF, 0x25, 0x10, 0, 0, 0};
    CHECK(pe::relay_shape(abs_jump.data()) && pe::relay_shape(near_jump.data()) && pe::relay_shape(mov_jump.data()) &&
              !pe::relay_shape(plain.data()) && !pe::relay_shape(rip_jump.data()),
          "runtime: a relay is an absolute, a near or a register jump, nothing else");
    // The call's opcode among bytes that hold another E8 (review of 6a78171d): E8 E8 00 00 00 -> E8 E8 00 03 00. The
    // first differing byte is the call's fourth; the E8 at its second byte is an operand byte, not the call.
    std::array<uint8_t, 64> f2{}, l2{};
    f2.fill(0xCC);
    const std::array<uint8_t, 7> c_was{0xE8, 0xE8, 0x00, 0x00, 0x00, 0x84, 0xC0}, c_now{0xE8, 0xE8, 0x00, 0x03, 0x00, 0x84, 0xC0};
    std::memcpy(f2.data() + 8, c_was.data(), 7);
    l2 = f2;
    std::memcpy(l2.data() + 8, c_now.data(), 7);
    CHECK(pe::redirected_call_at(f2.data(), l2.data(), 0x400, 8, text, base, 0x2000) &&
              !pe::redirected_call_at(f2.data(), l2.data(), 0x400, 9, text, base, 0x2000) &&
              !pe::redirected_call_at(f2.data(), l2.data(), 0x400, 10, text, base, 0x2000),
          "runtime: the redirected call is the E8 whose targets read as one, not an E8 among its operand bytes");
    CHECK(!pe::redirected_call_at(f2.data(), f2.data(), 0x400, 8, text, base, 0x2000) &&
              !pe::redirected_call_at(f2.data(), l2.data(), 12, 8, text, base, 0x2000) &&
              !pe::redirected_call_at(f2.data(), l2.data(), 64, 64, text, base, 0x2000),
          "runtime: an unchanged call, a call cut off by the end and a place past the end are none");
    sigdb::Pattern p;
    std::string err;
    sigdb::parse_pattern("E8 {back:rel32}", p, err);
    std::array<uint8_t, 5> call5{0xE8};
    const int32_t disp = -12;
    std::memcpy(call5.data() + 1, &disp, 4);
    int64_t target = 0;
    CHECK(sigdb::hole_value_in(p, {call5.data(), call5.size(), text, true}, text, "back", &target) &&
          static_cast<uintptr_t>(target) == text - 7, "runtime: negative rel32 at the section edge uses live address");
}

// A rel32 capture through a redirected call is skipped: the vote would name the hook's relay, not the function,
// so a symbol another engine hooked still resolves from its own pattern. The live scan (fallback) is forced with
// an unrelated changed byte; the file view is retained for the capture check on both paths.
static void redirected_captures_skipped(const char* dir) {
    Loaded x;
    const uintptr_t base = kiln::test_image.base;
    // A relay past the image (SizeOfImage 0x3000) but inside the same allocation: FF25 disp32==0 through a slot
    // naming a landing pad of int3s, so the jump chain ends and the relay shape accepts it.
    uint8_t* relay = x.live.data() + 0x3010;
    relay[0] = 0xFF; relay[1] = 0x25;
    std::memset(relay + 2, 0, 4);
    const uintptr_t landing = base + 0x3020;
    std::memcpy(relay + 6, &landing, 8);
    std::memset(x.live.data() + 0x3020, 0xCC, 16);
    // Redirect the live call in root's pattern (E8 at .text offset 0x1a) at the relay.
    const size_t e8 = x.ft.text_rva + 0x1a;
    const int32_t rel = static_cast<int32_t>(static_cast<int64_t>(base + 0x3010) -
                                             static_cast<int64_t>(base + e8 + 5));
    std::memcpy(x.live.data() + e8 + 1, &rel, 4);
    // An unrelated changed byte forces the live-code fallback; the redirect alone would be recognised. Since the
    // in-place fix (dev.28) such a byte keeps the file scan on a verified build, so the build is no verified one here.
    x.live[x.ft.text_rva + 200] ^= 1;
    kiln::test_verified = false;
    test_query = true;
    test_mbi = {x.live.data(), 0x4000, MEM_COMMIT, 4};  // readable() needs the queried range inside one region
    sigdb::init_code();
    CHECK(!sigdb::g_code.view.disk && sigdb::g_code.file_text != nullptr,
          "runtime: the fallback keeps the file view for the capture check");
    const auto file = std::filesystem::path(dir) / "redirected.json";
    {
        std::ofstream out(file);
        out << R"({"format":1,"symbols":{
          "root":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 {helper:rel32}"}]},
          "helper":{"find":[{"pattern":"8B 81 34 12 00 00 C3"}]}
        }})";
    }
    sigdb::Resolver r;
    CHECK(r.load(file, ""), "runtime: a cross-checked definition loads for the redirected capture");
    r.resolve();
    uintptr_t a = 0;
    CHECK(r.symbol("helper", &a) && a == base + TestPe::kFunc + 15,
          "runtime: a capture through a redirected call is skipped, the pattern value stands");
    std::filesystem::remove(file);
    test_query = false;    kiln::test_verified = true;
}

// The relay layouts of PR 31's stack, as hooks that land in a loaded module: greeneye's indirect jump through a
// pointer 16 bytes in (FF 25 0A000000), XHL's through a slot of a pointer table elsewhere on the page, and a jump to
// such a relay. A relay whose chain lands in no module and has no relay shape stays refused.
static void relay_layouts() {
    Loaded x(false, 0x4000);
    const uintptr_t base = kiln::test_image.base;
    uint8_t* m = x.live.data();
    test_module_lo = base + 0x3800;  // relay-mod.dll, as module_at sees it
    test_module_hi = base + 0x3900;
    auto ff25 = [&](size_t at, size_t slot, uintptr_t to) {
        const int32_t disp = static_cast<int32_t>(slot - (at + 6));
        m[at] = 0xFF, m[at + 1] = 0x25;
        std::memcpy(m + at + 2, &disp, 4);
        std::memcpy(m + slot, &to, 8);
    };
    ff25(0x3100, 0x3110, base + 0x3800);  // greeneye: jmp [rip+0xA], 10 bytes padding, the pointer
    ff25(0x3200, 0x3318, base + 0x3840);  // XHL: jmp [rip+disp32] into the page's table of 8-byte slots
    m[0x3400] = 0xE9;                     // a near jump to greeneye's relay
    const int32_t jmp_rel = 0x3100 - 0x3405;
    std::memcpy(m + 0x3401, &jmp_rel, 4);
    ff25(0x3500, 0x3510, base + 0x3600);  // greeneye's form, but the pointer names memory no module holds
    std::memset(m + 0x3600, 0xCC, 16);
    test_query = true;
    test_mbi = {m, x.live.size(), MEM_COMMIT, 4};
    CHECK(sigdb::call_lands(base + 0x3100), "relays: greeneye's relay (pointer 16 bytes in) lands in a module");
    CHECK(sigdb::call_lands(base + 0x3200), "relays: XHL's relay (a pointer table slot) lands in a module");
    CHECK(sigdb::call_lands(base + 0x3400), "relays: a jump to a relay lands in a module");
    CHECK(!sigdb::call_lands(base + 0x3500), "relays: a relay that lands in no module is no hook");

    // The call in root's pattern (E8 at RVA kFunc + 10), sent to a relay in the live code only.
    const size_t e8 = TestPe::kFunc + 10;
    const std::array<uint8_t, 4> was{m[e8 + 1], m[e8 + 2], m[e8 + 3], m[e8 + 4]};
    auto redirect = [&](size_t relay) {
        const int32_t rel = static_cast<int32_t>(relay - (e8 + 5));
        std::memcpy(m + e8 + 1, &rel, 4);
    };
    auto start = [&](bool verified) {
        sigdb::g_code = {};
        kiln::test_verified = verified;
        sigdb::init_code();
        return sigdb::g_code.view.disk;
    };
    const std::string first = "first unrecognised difference at RVA ";
    redirect(0x3100);
    CHECK(start(false) && sigdb::g_code.in_place.sites == 0,
          "relays: a call sent to greeneye's relay is a hook, the file scan stands without a verified build");
    redirect(0x3200);
    CHECK(start(false) && sigdb::g_code.in_place.sites == 0,
          "relays: a call sent to XHL's relay is a hook, the file scan stands without a verified build");
    // dev.28's rule beside them: an in-place byte keeps the file scan only on a verified build. A recognised relay
    // counts as a hook, never as a pass for the byte.
    m[0x1000 + 200] ^= 1;
    CHECK(!start(false) && sigdb::g_code.note.find(first + "0x10c8") != std::string::npos,
          "relays: a relay beside an in-place byte on an unverified build: the live scan, the byte named");
    CHECK(start(true) && sigdb::g_code.in_place.sites == 1,
          "relays: a relay beside an in-place byte on a verified build: the file scan, one in-place place");
    m[0x1000 + 200] ^= 1;
    // A call sent to a relay that lands nowhere is no hook: an in-place difference like any other.
    redirect(0x3500);
    CHECK(!start(false) && sigdb::g_code.note.find(first + "0x101b") != std::string::npos,
          "relays: a call to a relay that lands in no module is refused on an unverified build, the call named");
    CHECK(start(true) && sigdb::g_code.in_place.sites == 1,
          "relays: the same call on a verified build keeps the file scan as an in-place place");
    std::memcpy(m + e8 + 1, was.data(), 4);
    test_module_lo = test_module_hi = 0;
    test_query = false;
    kiln::test_verified = true;
}

// On the file scan a rel32 capture reads the file's operand: the function the game's code calls. A call another
// engine sent to a relay in the live code is no reason to drop that vote; a symbol named only by captures (no
// pattern of its own) would go unresolved on every hooked stack.
static void redirected_capture_on_file_scan(const char* dir) {
    Loaded x(false, 0x4000);
    const uintptr_t base = kiln::test_image.base;
    uint8_t* m = x.live.data();
    test_module_lo = base + 0x3800;
    test_module_hi = base + 0x3900;
    m[0x3100] = 0xFF, m[0x3101] = 0x25, m[0x3102] = 0x0A;  // greeneye's relay into relay-mod.dll
    const uintptr_t to = base + 0x3800;
    std::memcpy(m + 0x3110, &to, 8);
    const size_t e8 = TestPe::kFunc + 10;
    const int32_t rel = static_cast<int32_t>(0x3100 - (e8 + 5));
    std::memcpy(m + e8 + 1, &rel, 4);
    test_query = true;
    test_mbi = {m, x.live.size(), MEM_COMMIT, 4};
    kiln::test_verified = false;
    sigdb::init_code();
    CHECK(sigdb::g_code.view.disk, "capture on file: the call sent to a relay is a hook, the file scan stands");
    const auto file = std::filesystem::path(dir) / "redirected-file.json";
    {
        std::ofstream out(file);
        out << R"({"format":1,"symbols":{
          "root":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 {helper:rel32}"}]}
        }})";
    }
    sigdb::Resolver r;
    CHECK(r.load(file, ""), "capture on file: a capture-only definition loads");
    r.resolve();
    uintptr_t a = 0;
    CHECK(r.symbol("helper", &a) && a == base + TestPe::kHelper,
          "capture on file: a capture through a call hooked in the live code reads the file's callee");
    std::filesystem::remove(file);
    test_module_lo = test_module_hi = 0;
    test_query = false;
    kiln::test_verified = true;
}

static void conflict_note_from_a_sampled_function() {
    Loaded x(false, 0x4000);
    uint8_t* const m = x.live.data();
    const uintptr_t base = kiln::test_image.base;
    constexpr size_t start = TestPe::kFunc, call = 10;
    std::array<uint8_t, 32> file{};
    std::memcpy(file.data(), m + start, file.size());
    // Mirrors InventoryPay: an interior call to a different native function, redirected to a loaded mod.
    const int32_t rel = static_cast<int32_t>(0x3840 - (start + call + 5));
    std::memcpy(m + start + call + 1, &rel, 4);
    const uint8_t* const live = m + start;
    const size_t diff = std::mismatch(file.begin(), file.end(), live).first - file.begin();
    test_query = true;
    test_mbi = {m, x.live.size(), MEM_COMMIT, 4};
    test_module_lo = base + 0x3800;
    test_module_hi = base + 0x3900;
    std::array<uint8_t, 32> captured{};
    std::copy_n(live, captured.size(), captured.begin());
    const auto note = sigdb::code_difference_note(base + start, file.data(), captured.data(), file.size(), diff);
    CHECK(note.find("call redirected to relay-mod.dll+0x40") != std::string::npos,
          "conflict note: an interior call whose original target is outside the sampled function names the destination module");
    const int32_t later = static_cast<int32_t>(0x3870 - (start + call + 5));
    std::memcpy(m + start + call + 1, &later, 4);
    const auto original_note = sigdb::code_difference_note(base + start, file.data(), captured.data(), file.size(), diff);
    CHECK(original_note == note && original_note.find("relay-mod.dll+0x70") == std::string::npos,
          "conflict note: replacing the live instruction does not change attribution of the captured instruction");
    test_module_lo = test_module_hi = 0;
    test_query = false;
}

static void mod_build_overrides(const std::filesystem::path& dir) {
    Loaded x;
    const std::string sha(64, 'a');
    kiln::test_image.sha256 = sha;
    sigdb::init_code();
    const auto root = dir / "mod-overrides";
    const auto core = root / "client.json";
    const auto file = root / "mods/client" / (sha + ".json");
    const auto fragment = root / "fragment.json";
    const auto report = root / "report.json";
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(core) << R"({"format":1,"symbols":{}})";
    std::ofstream(fragment) << R"({"format":1,"symbols":{
        "mod/Own":{"find":[{"pattern":"8B 81 34 12 00 00 C3"}]},
        "mod/Site":{"find":[{"pattern":"CC CC CC"}]},
        "mod/AScoped":{"find":[{"pattern":"C3","scope":{"symbol":"mod/ZParent","size":7}}]},
        "mod/ZParent":{"find":[{"pattern":"01 23 45 67 89 AB CD EF","scope":{"symbol":"mod/NoScope","size":64}}]},
        "@mod/Probe":{"find":[{"pattern":"DE AD FA CE E8 {mod/Captured:rel32}"}]},
        "mod/LostContract":{"find":[{"pattern":"DE AD FA CE {mod/ownValue:d8}"}]},
        "mod/Read":{"find":[{"pattern":"8B 81 {mod/keep:d32} C3"}]},
        "mod/Clobber":{"find":[{"pattern":"DE AD FA CE"}]},
        "mod/Twice":{"find":[{"pattern":"DE AD FA CE {mod/layout:d32}"}]},
        "mod/FixedClobber":{"find":[{"pattern":"DE AD FA CE"}]},
        "mod/Rogue":{"find":[{"pattern":"DE AD FA CE"}]},
        "mod/Missing":{"find":[{"pattern":"01 23 45 67 89 AB CD EF"}]},
        "mod/Invalid":{"find":[{"pattern":"01 23 45 67 89 AB CD EF"}]},
        "mod/ForeignOperand":{"find":[{"pattern":"01 23 45 67 89 AB CD EF"}]}
    },"constants":{"mod/layout":{"min_votes":1},"mod/fixed":{"value":7}}})";
    auto write = [&](const char* side, const std::string& exe) {
        std::ofstream(file) << "{\"format\":1,\"side\":\"" << side
            << "\",\"exe_sha256\":\"" << exe << R"(","mods":{"mod":{
                "mod/Own":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8"}],
                "mod/Site":[{"pattern":"8B 81 {mod/layout:d32} C3","offset":6}],
                "mod/AScoped":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8"}],
                "mod/ZParent":[{"pattern":"8B 81 34 12 00 00 C3"}],
                "mod/Captured":[{"pattern":"8B 81 34 12 00 00 C3"}],
                "mod/LostContract":[{"pattern":"8B 81 34 12 00 00 C3"}],
                "mod/Clobber":[{"pattern":"8B 81 34 {mod/keep:d8} 00 00 C3"}],
                "mod/Twice":[{"pattern":"8B 81 {mod/layout:d8} {mod/layout:d8} 00 00 C3"}],
                "mod/FixedClobber":[{"pattern":"8B 81 34 {mod/fixed:d8} 00 00 C3"}],
                "mod/Rogue":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 {mod/Undeclared:rel32}"}],
                "mod/Missing":[{"pattern":"CC CC CC"}],
                "mod/Invalid":[{"pattern":"8B 81 34 12 00 00 C3","offset":9223372036854775807}],
                "mod/ForeignOperand":[{"pattern":"8B 81 {other/layout:d32} C3"}],
                "mod/Unshipped":[{"pattern":"8B 81 34 12 00 00 C3"}]
            },"another-mod":{"mod/Missing":[{"pattern":"8B 81 34 12 00 00 C3"}]}}})";
    };
    write("server", sha);
    CHECK(sigdb::read_mod_overrides(core, sha).is_null(), "overrides: side must match even under the correct path");
    write("client", std::string(64, 'b'));
    CHECK(sigdb::read_mod_overrides(core, sha).is_null(), "overrides: document and running SHA must agree");
    write("client", sha);
    CHECK(sigdb::load_and_resolve(core), "overrides: core and release data load");
    sigdb::FragmentSummary summary;
    std::string err;
    const KilnOwner mod_owner = 7;  // a mod loads its fragment (pr-q3: the owner whose refused entry detours hold it)
    CHECK(sigdb::load_fragment("mod", fragment, report, &summary, &err, mod_owner) && summary.symbols_ok == 6,
          "overrides: valid symbols resolve while invalid and ambiguous overrides do not");
    const uintptr_t original = kiln::test_image.base + TestPe::kFunc;
    uintptr_t at = 0;
    int64_t operand = 0;
    CHECK(sigdb::any_symbol("mod/Own", &at) && at == original + 15, "overrides: mod's unique answer wins");
    CHECK(sigdb::any_symbol("mod/Site", &at) && at == original + 21 &&
          sigdb::any_constant("mod/layout", &operand) && operand == 0x1234,
          "overrides: ambiguous original falls back to named mid site and reads operand");
    CHECK(sigdb::any_symbol("mod/AScoped", &at) && at == original + 21,
          "overrides: a shipped scoped strategy wins when the scope has been ported");
    CHECK(sigdb::any_symbol("mod/Captured", &at) && at == original + 15,
          "overrides: a mod-declared rel32-only symbol can be restored directly");
    CHECK(!sigdb::any_symbol("mod/LostContract", nullptr), "overrides: missing shipped read-back operands reject the row");
    CHECK(!sigdb::any_symbol("mod/Twice", nullptr), "overrides: each repeated operand is read at its own position");
    CHECK(!sigdb::any_symbol("mod/Rogue", nullptr) && !sigdb::any_symbol("mod/Undeclared", nullptr),
          "overrides: a release cannot create a name using a same-namespace branch operand");
    CHECK(!sigdb::any_symbol("mod/Clobber", nullptr) && sigdb::any_constant("mod/keep", &operand) && operand == 0x1234 &&
          !sigdb::any_symbol("mod/FixedClobber", nullptr) && sigdb::any_constant("mod/fixed", &operand) && operand == 7,
          "overrides: malformed operands cannot invalidate an agreeing authored capture or fixed constant");
    CHECK(!sigdb::any_symbol("mod/Unshipped", nullptr) && !sigdb::any_symbol("mod/Missing", nullptr) &&
          !sigdb::any_constant("other/layout", nullptr), "overrides: name, mod and operand isolation");
    std::ifstream in(report);
    const auto reports = sigdb::json::parse(in);
    CHECK(reports["symbols"]["mod/Site"]["source"] == "build override: mod/Site.find[1]" &&
          reports["symbols"]["mod/Own"]["source"] == "mod/Own.find[0]", "overrides: reports name the winning source");
    CHECK(sigdb::unload_fragment("mod") && !sigdb::any_symbol("mod/Site", nullptr),
          "overrides: releasing the mod also releases the ported symbol");
}

// sigdb_runtime_test <scratch folder> [--client <enshrouded.exe>] [--sigdb <sigdb/symbols>]
// A build pack's definitions overlay (sigdb.h load_overlay, docs/kiln/build-packs.md): its entries replace the loaded
// ones by name (an appended strategy, a feature's new list), new names are added, "remove" drops names, an entry's own
// descriptor goes with it; a file that is not an overlay, or one with a bad pattern, is refused as a whole.
static void pack_overlay(const char* dir) {
    Loaded x;
    sigdb::init_code();
    const auto defs = std::filesystem::path(dir) / "overlay-defs.json";
    const auto over = std::filesystem::path(dir) / "overlay.json";
    auto put = [](const std::filesystem::path& f, const char* text) { std::ofstream(f) << text; };
    put(defs, R"({"format":1,"symbols":{
          "root":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 FF FF FF FF"}],
                  "sig":{"ret":"u32","args":[{"name":"self","type":"keen::Thing*"}],"invoke":"tick"}},
          "@probe":{"find":[{"pattern":"8B 81 {field:d32} C3"},{"pattern":"77 77 77 77"}]},
          "gone":{"find":[{"pattern":"8B 81"}]}},
        "constants":{"limit":{"value":3}},
        "features":{"f.root":{"symbols":["root"]},"f.field":{"symbols":["@probe"],"constants":["field"]},"f.gone":{"symbols":["gone"]}}})");
    put(over, R"({"format":1,"overlay":1,"side":"server",
        "symbols":{"root":{"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 FF FF FF FF"},
                                   {"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 {helper:rel32}"}]},
                   "fieldsite":{"find":[{"pattern":"8B 81 {field:d32} C3"}]}},
        "constants":{"limit":{"value":4}},
        "features":{"f.field":{"symbols":["fieldsite"],"constants":["field"]}},
        "remove":{"symbols":["@probe","gone"],"features":["f.gone"]}})");
    sigdb::Resolver base;
    CHECK(base.load(defs, ""), "overlay: the release's definitions load");
    base.resolve();
    uintptr_t a = 0;
    int64_t v = 0;
    CHECK(!base.feature("f.root") && !base.feature("f.field") && base.feature("sig/root") == false,
          "overlay: without it the new build's code is not found (the old strategy, the probe's second pattern)");
    sigdb::Resolver r;
    std::string why;
    CHECK(r.load(defs, "") && r.load_overlay(over, &why), "overlay: loads over the definitions (%s)", why.c_str());
    r.resolve();
    CHECK(r.symbol("root", &a) && a == kiln::test_image.base + TestPe::kFunc && r.feature("f.root"),
          "overlay: an appended strategy finds the symbol");
    CHECK(r.symbol("fieldsite", &a) && r.constant("field", &v) && v == 0x1234 && r.feature("f.field"),
          "overlay: a new symbol and a feature's new list");
    CHECK(r.constant("limit", &v) && v == 4, "overlay: a constant replaced");
    const auto names = r.feature_names();
    CHECK(std::count(names.begin(), names.end(), "f.gone") == 0 && !r.symbol("gone", &a),
          "overlay: removed names are gone");
    sigdb::SigInfo info;
    CHECK(!r.sig("root", &info) && std::count(names.begin(), names.end(), "sig/root") == 0,
          "overlay: a symbol entry replaced without a descriptor drops the descriptor it carried");
    // refusals: not an overlay, a bad pattern; the check without a resolver says the same
    put(over, R"({"format":1,"symbols":{}})");
    sigdb::Resolver n1;
    CHECK(n1.load(defs, "") && !n1.load_overlay(over, &why) && why.find("overlay") != std::string::npos,
          "overlay: a definitions file without \"overlay\": 1 is refused (%s)", why.c_str());
    CHECK(!sigdb::check_overlay(defs, over, &why), "overlay: check_overlay refuses it too");
    put(over, R"({"format":1,"overlay":1,"symbols":{"root":{"find":[{"pattern":"GG"}]}}})");
    sigdb::Resolver n2;
    CHECK(n2.load(defs, "") && !n2.load_overlay(over, &why) && why.find("root") != std::string::npos,
          "overlay: a bad pattern refuses the whole overlay (%s)", why.c_str());
    CHECK(!sigdb::check_overlay(defs, over, &why) && why.find("root") != std::string::npos, "overlay: check_overlay says why");
    put(over, R"({"format":1,"overlay":1,"side":"server","sigs":{"root":{"args":[]}},"structs":{"P":{"size":8}}})");
    CHECK(sigdb::check_overlay(defs, over, &why), "overlay: sigs and structs replace by name (%s)", why.c_str());
    CHECK(!sigdb::check_overlay(std::filesystem::path(dir) / "no-defs.json", over, &why) && why.find("definitions") != std::string::npos,
          "overlay: no overlay is checked without this Kiln's definitions (%s)", why.c_str());
    // pr-q6's rules hold with a pack: a key given twice, or an exe listed twice, refuses the overlay
    put(over, R"({"format":1,"overlay":1,"constants":{"limit":{"value":4},"limit":{"value":5}}})");
    CHECK(!sigdb::check_overlay(defs, over, &why) && why.find("twice") != std::string::npos,
          "overlay: a key given twice in one object refuses it (%s)", why.c_str());
    const std::string exe(64, 'a'), other(64, 'b');
    kiln::test_image.sha256 = exe;
    const std::string twice = R"({"format":1,"overlay":1,"features":{"f.root":{"symbols":["root"],"qualification":{"builds":[)"
                              R"({"exe_sha256":")" + other + R"("},{"exe_sha256":")" + other + R"("}]}}}})";
    put(over, twice.c_str());
    CHECK(!sigdb::check_overlay(defs, over, &why) && why.find("twice") != std::string::npos,
          "overlay: a qualification that lists an exe twice refuses it (%s)", why.c_str());
    // a definition's values measured on the running exe: an overlay never changes or drops them (a pack's record could
    // then qualify the feature without the measurement)
    const auto mdefs = std::filesystem::path(dir) / "measured-defs.json";
    const std::string measured = R"({"format":1,"symbols":{"root":{"find":[{"pattern":"48 B8"}]}},"constants":{"limit":{"value":3}},)"
                                 R"("features":{"f.m":{"symbols":["root"],"constants":["limit"],"qualification":{"builds":[)"
                                 R"({"exe_sha256":")" + exe + R"(","constants":{"limit":3}},{"exe_sha256":")" + other + R"(","constants":{"limit":3}}]}}}})";
    put(mdefs, measured.c_str());
    const auto overlay_with = [&](const std::string& builds) {
        put(over, (R"({"format":1,"overlay":1,"features":{"f.m":{"symbols":["root"],"constants":["limit"],"qualification":{"builds":[)" +
                   builds + "]}}}}").c_str());
    };
    const std::string mine = R"({"exe_sha256":")" + exe + R"(","constants":{"limit":3}})";
    const std::string mine4 = R"({"exe_sha256":")" + exe + R"(","constants":{"limit":4}})";
    const std::string theirs4 = R"({"exe_sha256":")" + other + R"(","constants":{"limit":4}})";
    overlay_with(mine4);
    CHECK(!sigdb::check_overlay(mdefs, over, &why) && why.find("measured") != std::string::npos,
          "overlay: a measured value of the running exe changed: refused (%s)", why.c_str());
    overlay_with(theirs4);
    CHECK(!sigdb::check_overlay(mdefs, over, &why), "overlay: the running exe's measured entry dropped: refused (%s)", why.c_str());
    put(over, R"({"format":1,"overlay":1,"features":{"f.m":{"symbols":["root"]}}})");
    CHECK(!sigdb::check_overlay(mdefs, over, &why), "overlay: the feature replaced without its qualification: refused");
    put(over, R"({"format":1,"overlay":1,"remove":{"features":["f.m"]}})");
    CHECK(!sigdb::check_overlay(mdefs, over, &why), "overlay: the measured feature removed: refused");
    overlay_with(mine + "," + theirs4);
    CHECK(sigdb::check_overlay(mdefs, over, &why), "overlay: another exe's entry may change; the running exe's kept (%s)", why.c_str());
    kiln::test_image.sha256 = other;
    overlay_with(mine4);
    CHECK(!sigdb::check_overlay(mdefs, over, &why), "overlay: on the other exe its own measurement is the one kept");
    kiln::test_image.sha256.clear();
    // a feature the loaded definitions give twice (a .d file and the side file): the overlay's entry replaces both
    const auto ddir = std::filesystem::path(dir) / "measured-defs.d";
    std::filesystem::create_directories(ddir);
    put(ddir / "x.json", R"({"format":1,"features":{"f.m":{"symbols":["nothing"]}}})");
    put(over, R"({"format":1,"overlay":1,"features":{"f.m":{"symbols":["root"],"constants":["limit"]}}})");
    sigdb::Resolver both;
    CHECK(both.load(mdefs, "") && both.load(ddir / "x.json", "") && both.load_overlay(over, &why), "overlay: over a feature given twice (%s)", why.c_str());
    both.resolve();
    const auto fn = both.feature_names();
    CHECK(std::count(fn.begin(), fn.end(), "f.m") == 1, "overlay: one definition of the feature is left, the overlay's");
    std::filesystem::remove_all(ddir);
    std::filesystem::remove(mdefs);
    // mid-link site contracts with a pack: they replace by name like descriptors. A symbol entry replaced without "site"
    // drops the contract it carried, one with "site" replaces it, a "sites" entry replaces one, remove.sites drops one.
    // The release's contracts here are malformed (status bad); the overlay's are well formed on symbols the test image
    // does not have (status unresolved), so the status says whose contract is in force.
    const auto sdefs = std::filesystem::path(dir) / "site-defs.json";
    put(sdefs, R"({"format":1,"symbols":{
          "s/drop":{"find":[{"pattern":"77 77 77 77"}],"site":{"reads":["r14d"]}},
          "s/inline":{"find":[{"pattern":"77 77 77 77"}],"site":{"reads":["r14d"]}},
          "s/section":{"find":[{"pattern":"77 77 77 77"}]},
          "s/gone":{"find":[{"pattern":"77 77 77 77"}]},
          "s/kept":{"find":[{"pattern":"77 77 77 77"}]}},
        "sites":{"s/section":{"reads":["r14d"]},"s/gone":{"reads":["r14d"]},"s/kept":{"reads":["r14d"]}}})");
    put(over, R"({"format":1,"overlay":1,"symbols":{
          "s/drop":{"find":[{"pattern":"76 76 76 76"}]},
          "s/inline":{"find":[{"pattern":"76 76 76 76"}],"site":{"reads":{"rax":["entry"]}}},
          "s/kept":{"find":[{"pattern":"76 76 76 76"}]}},
        "sites":{"s/section":{"reads":{"rax":["entry"]}}},"remove":{"sites":["s/gone"]}})");
    sigdb::Resolver sr;
    CHECK(sr.load(sdefs, "") && sr.load_overlay(over, &why), "overlay: over site contracts (%s)", why.c_str());
    sr.resolve();
    sigdb::SiteInfo si;
    CHECK(!sr.site("s/drop", &si), "overlay: a symbol entry replaced without \"site\" drops the contract it carried");
    CHECK(sr.site("s/inline", &si) && si.status == sigdb::SigStatus::Unresolved,
          "overlay: a symbol entry with \"site\" replaces its contract (status %d)", static_cast<int>(si.status));
    CHECK(sr.site("s/section", &si) && si.status == sigdb::SigStatus::Unresolved,
          "overlay: a \"sites\" entry replaces the contract (status %d)", static_cast<int>(si.status));
    CHECK(!sr.site("s/gone", &si), "overlay: remove.sites drops a contract");
    CHECK(sr.site("s/kept", &si) && si.status == sigdb::SigStatus::Bad,
          "overlay: a contract from a \"sites\" section stays when only the symbol's entry is replaced");
    std::filesystem::remove(sdefs);
    std::filesystem::remove(defs);
    std::filesystem::remove(over);
}

// Leftover files (sigdb.cpp load_definitions, docs/kiln/dedicated-servers.md "Old Kiln files in kiln/sigdb"): an update
// by hand over FTP leaves the old install's .d files beside the new ones. A player's server (32.36 over an older
// install) lost quests.json from quests/NpcEvalUnlocks on, so every quests.* feature was off. With the release's
// parts list its files load and the older ones are ignored; a file newer than the list loads (a stale list never turns
// a feature off) but loses every clash to a listed one; without a list, a file that clashes is left out whole and the
// newer of two is kept.
static void leftover_files(const char* dir) {
    namespace fs = std::filesystem;
    Loaded x;
    sigdb::init_code();
    const fs::path root = fs::path(dir) / "leftover";
    fs::remove_all(root);
    fs::create_directories(root / "server.d");
    const fs::path defs = root / "server.json", list = root / "server.parts.json", d = root / "server.d";
    auto put = [](const fs::path& f, const std::string& text) { std::ofstream(f) << text; };
    using json = nlohmann::ordered_json;
    const std::string good = R"({"find":[{"pattern":"48 B8 ?? ?? ?? ?? ?? ?? ?? ?? E8 ?? ?? ?? ??"}]})";
    put(defs, R"({"format":1,"symbols":{"core/Root":)" + good + "}}");
    // this Kiln's quests.json: quests/A, then quests/B (after the clash in name order), the feature on both
    put(d / "quests.json", R"({"format":1,"symbols":{"quests/A":)" + good + R"(,"quests/B":)" + good +
                               R"(},"features":{"quests.knowledge":{"symbols":["quests/A","quests/B"]}}})");
    // an older install's file, earlier in name order: quests/A again, its own quests/Old, and the feature's old list
    put(d / "npc-old.json", R"({"format":1,"symbols":{"quests/A":)" + good + R"(,"quests/Old":)" + good +
                                R"(},"features":{"quests.knowledge":{"symbols":["quests/Gone"]}}})");
    // an older install's file that names the side file's symbol
    put(d / "core-old.json", R"({"format":1,"symbols":{"core/Root":{"find":[{"pattern":"8B 81"}]}}})");
    // an older install's file that clashes in nothing but the feature: its old list, later in name order (it was judged)
    put(d / "zz-old.json", R"({"format":1,"features":{"quests.knowledge":{"symbols":["quests/Gone"]}}})");
    const auto now = fs::file_time_type::clock::now();
    const auto old = now - std::chrono::hours(48);
    for (const char* f : {"npc-old.json", "core-old.json", "zz-old.json"}) fs::last_write_time(d / f, old);
    fs::last_write_time(d / "quests.json", now - std::chrono::hours(2));
    const auto has = [](const sigdb::Resolver& r, const char* name) {
        return !r.taken(json{{"symbols", {{name, {{"find", json::array()}}}}}}).empty();
    };
    const auto logged = [](const char* text) {
        return std::any_of(kiln::test_log.begin(), kiln::test_log.end(),
                           [&](const std::string& l) { return l.find(text) != std::string::npos; });
    };
    const auto knowledge = [](sigdb::Resolver& r) {  // quests.knowledge on: it is judged by quests.json's list
        r.resolve();
        return r.feature("quests.knowledge");
    };

    // without a parts list: the older npc-old.json, core-old.json and zz-old.json are left out whole, quests.json loads
    kiln::test_log.clear();
    kiln::test_log_keep = true;
    {
        sigdb::Resolver r;
        json files;
        CHECK(sigdb::load_definitions(r, defs, true, &files), "leftover: the definitions load");
        CHECK(has(r, "quests/A") && has(r, "quests/B"), "leftover: this Kiln's quests.json loads whole (quests/B after the clash)");
        CHECK(!has(r, "quests/Old"), "leftover: the older file with a clash is left out whole");
        CHECK(knowledge(r), "leftover: the feature keeps this Kiln's list (zz-old.json's old one, later by name, is left out)");
        CHECK(files["parts_list"] == false && files["loaded"] == 1 && files["left_out"].size() == 3 &&
                  files["left_out"][0].get<std::string>().rfind("core-old.json: it defines symbol core/Root, as server.json does", 0) == 0 &&
                  files["left_out"][1].get<std::string>().rfind("npc-old.json: it defines symbol quests/A, as quests.json does", 0) == 0 &&
                  files["left_out"][2].get<std::string>().rfind("zz-old.json: it defines feature quests.knowledge, as quests.json does", 0) == 0,
              "leftover: the report names the files left out and why (%s)", files.dump().c_str());
        CHECK(logged("left out") && logged("old Kiln files found in kiln/sigdb/server.d (3 files") &&
                  logged("upload it again from this Kiln's server pack"),
              "leftover: kiln.log names them and says how to clean up");
    }
    // the same files with one write time: the later name is kept (and no file is half loaded)
    fs::last_write_time(d / "npc-old.json", now - std::chrono::hours(2));
    {
        sigdb::Resolver r;
        json files;
        CHECK(sigdb::load_definitions(r, defs, false, &files), "leftover: one time: loads");
        CHECK(has(r, "quests/A") && has(r, "quests/B") && !has(r, "quests/Old"), "leftover: one time: quests.json (the later name) kept whole");
    }
    fs::last_write_time(d / "npc-old.json", old);

    // with this Kiln's parts list (written after its files, the leftovers older still): only its files load, the others
    // are ignored and named, a listed one missing is named; the list's names match whatever the case of the files'
    put(list, R"({"format":1,"side":"server","files":["Quests.json","quests-extra.json"]})");
    fs::last_write_time(list, now - std::chrono::hours(1));
    kiln::test_log.clear();
    {
        sigdb::Resolver r;
        json files;
        CHECK(sigdb::load_definitions(r, defs, true, &files), "leftover: listed: the definitions load");
        CHECK(has(r, "quests/A") && has(r, "quests/B") && !has(r, "quests/Old"), "leftover: listed: only this Kiln's files");
        CHECK(knowledge(r), "leftover: listed: the feature has this Kiln's list (zz-old.json's old one is ignored)");
        CHECK(files["parts_list"] == true &&
                  files["ignored"] == json::array({"core-old.json", "npc-old.json", "zz-old.json"}) && files["added"].empty() &&
                  files["missing"] == json::array({"quests-extra.json"}) && files["left_out"].empty() && files["loaded"] == 1,
              "leftover: listed: the report (%s)", files.dump().c_str());
        CHECK(logged("kiln/sigdb/server.d/zz-old.json ignored") &&
                  logged("old Kiln files found in kiln/sigdb/server.d (3 files from an older install: core-old.json, npc-old.json, zz-old.json): they are ignored"),
              "leftover: listed: each ignored file and the clean-up line in kiln.log");
        CHECK(logged("1 of this Kiln's files are missing from kiln/sigdb/server.d") && logged("quests-extra.json"),
              "leftover: listed: the missing file in kiln.log");
    }
    // a stale list (a file put there after it, by hand or by a deploy that did not write the list): the newer unlisted
    // file loads with a warning, unless it clashes with a listed one, which then wins although it is older
    put(d / "extra.json", R"({"format":1,"symbols":{"quests/C":)" + good + R"(},"features":{"quests.extra":{"symbols":["quests/C"]}}})");
    put(d / "a-new.json", R"({"format":1,"symbols":{"quests/B":{"find":[{"pattern":"8B 81"}]}},"features":{"quests.knowledge":{"symbols":["quests/Gone"]}}})");
    fs::last_write_time(d / "extra.json", now);
    fs::last_write_time(d / "a-new.json", now);
    kiln::test_log.clear();
    {
        sigdb::Resolver r;
        json files;
        CHECK(sigdb::load_definitions(r, defs, true, &files), "leftover: stale list: loads");
        CHECK(has(r, "quests/C") && has(r, "quests/B") && knowledge(r) && r.feature("quests.extra"),
              "leftover: stale list: the newer unlisted file loads, its feature on; the listed file keeps its own");
        CHECK(files["added"] == json::array({"extra.json"}) && files["loaded"] == 2 && files["left_out"].size() == 1 &&
                  files["left_out"][0].get<std::string>().rfind("a-new.json: it defines symbol quests/B, as quests.json does", 0) == 0 &&
                  files["ignored"].size() == 3,
              "leftover: stale list: the report (%s)", files.dump().c_str());
        CHECK(logged("kiln/sigdb/server.d/extra.json loads although server.parts.json does not list it"),
              "leftover: stale list: the unlisted file is named in kiln.log");
    }
    fs::remove(d / "extra.json");
    fs::remove(d / "a-new.json");
    // a list that does not read: every file loads as without one, with a warning
    put(list, R"({"format":1,"files":"quests.json"})");
    kiln::test_log.clear();
    {
        sigdb::Resolver r;
        json files;
        CHECK(sigdb::load_definitions(r, defs, true, &files) && files["parts_list"] == false && has(r, "quests/B"),
              "leftover: an unreadable list: the newer files load");
        CHECK(logged("server.parts.json does not read"), "leftover: an unreadable list is named");
    }
    // the release's own files (no leftovers) with their list: nothing ignored, left out or missing, nothing logged
    for (const char* f : {"npc-old.json", "core-old.json", "zz-old.json"}) fs::remove(d / f);
    put(list, R"({"format":1,"side":"server","files":["quests.json"]})");
    kiln::test_log.clear();
    {
        sigdb::Resolver r;
        json files;
        CHECK(sigdb::load_definitions(r, defs, true, &files) && files["ignored"].empty() && files["missing"].empty() &&
                  files["added"].empty() && files["left_out"].empty() && files["loaded"] == 1 && kiln::test_log.empty(),
              "leftover: a clean install: no lines (%zu)", kiln::test_log.size());
    }
    kiln::test_log_keep = false;
    fs::remove_all(root);
}

// A deployed kiln/sigdb (test-sigdisk.sh: the repository's server.d with `sides.py parts`, the client.d `sides.py
// compose` writes; stage.sh and deploy-server.sh do the same): every listed file loads, nothing is ignored, added, left
// out or missing, and the load logs no warning or error. A definition two files give (sides.py merged's FAIL) would
// leave a release file out on every install: this is where it shows.
static void deployed_sigdb(const std::filesystem::path& dir) {
    for (const char* side : {"server", "client"}) {
        const auto defs = dir / (std::string(side) + ".json");
        if (!std::filesystem::exists(defs)) {
            CHECK(false, "deployed: %s is missing", defs.string().c_str());
            continue;
        }
        size_t files_there = 0;
        for (auto& e : std::filesystem::directory_iterator(dir / (std::string(side) + ".d")))
            files_there += e.path().extension() == ".json";
        kiln::test_log.clear();
        kiln::test_log_keep = true;
        sigdb::Resolver r;
        nlohmann::ordered_json files;
        const bool ok = sigdb::load_definitions(r, defs, true, &files);
        kiln::test_log_keep = false;
        std::string lines;
        for (const std::string& l : kiln::test_log) lines += "\n  " + l;
        CHECK(ok && files["parts_list"] == true && files["loaded"] == files_there && files_there > 50 && files["ignored"].empty() &&
                  files["added"].empty() && files["missing"].empty() && files["left_out"].empty() && kiln::test_log.empty(),
              "deployed: %s: every one of the %zu .d files loads (%s)%s", side, files_there, files.dump().c_str(), lines.c_str());
        if (ok && files["left_out"].empty() && files["ignored"].empty())
            std::printf("deployed: %s: %zu .d files listed and loaded, none ignored or left out\n", side, files_there);
    }
}

int main(int argc, char** argv) {
    if (argc < 2) return 2;
    views_and_holes();
    pool_and_resolver(argv[1]);
    strategies_agree(argv[1]);
    function_starts(argv[1]);
    live_diff_accessors(argv[1]);
    sig_blocks(argv[1]);
    site_contracts(argv[1]);
    site_contracts_live(argv[1]);
    in_place_patch(argv[1]);
    hook_guard();
    diff_budget();
    redirected_captures_skipped(argv[1]);
    relay_layouts();
    conflict_note_from_a_sampled_function();
    redirected_capture_on_file_scan(argv[1]);
    mod_build_overrides(argv[1]);
    pack_overlay(argv[1]);
    leftover_files(argv[1]);
    std::filesystem::path sigdb_dir = std::filesystem::path(__FILE__).parent_path() / "../../../sigdb/symbols";
    for (int i = 2; i + 1 < argc; i += 2) {
        const std::string opt = argv[i];
        if (opt == "--sigdb") sigdb_dir = argv[i + 1];
        else if (opt == "--deployed") deployed_sigdb(argv[i + 1]);
        else if (opt == "--client") real_client_in_place(argv[i + 1], sigdb_dir);
    }
    return g_fail ? 1 : 0;
}
