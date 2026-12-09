// SPDX-License-Identifier: MIT
// EMF's v14 pattern, hook and game_build cases as conformance checks of kiln-emf (kiln#215).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api_patterns.cpp).
// There they run through EMF's core state over a byte image in memory (its sections, its hook table with a fake
// "make a hook"). Here the production api_hooks.cpp (find_pattern, hook_pattern, hook_address, hook) and api_core.cpp
// (game_build, through fill_core) are linked and the calls go through the slots fill_hooks() and fill_core() wire. What
// stands in for EMF's image is a real PE file under a temporary folder (two sections: .text at RVA 0x1000, 0x800 bytes,
// and .rdata at 0x1800, 0x800 bytes, as EMF's image) that kiln-emf reads from disk as it does the game's exe, plus the
// same bytes "mapped" in memory (with the PE header, which game_build reads there); what stands in for EMF's fake hook
// maker is a fake kiln.hooks v2 whose raw_detour records the link it is asked for (owner, target, label, order) and
// answers with a continuation. The Win32 calls api_hooks.cpp and api_core.cpp make about the exe (its file name, its
// module handle, the memory query, the PE structs) are answered by conformance/host_pe/windows.h from what this file
// sets; safetyhook is a stand-in too (conformance/host_pe/safetyhook.hpp).
//
// A case tagged [differs] asserts what kiln-emf does where that is not what EMF does; the tag's text names the row in
// docs/kiln/emf-parity.md. [differs?] is a difference the parity table does not say is deliberate (the case asserts
// what kiln-emf does today). `conformance_test_api_patterns --test-case="*[differs*" --list-test-cases` lists both.
//
// Re-seated (7 of EMF's 7), and 1 extra case of this file's own (marked in its name).
// Not asserted, and why:
//  - EMF's "hook_pattern" case checks that a second hook on the same function is installed on the first hook's stub.
//    kiln-emf makes each hook a link in kiln.hooks' chain on the same target (newest first); what the chain does with the
//    links is kiln.hooks' own (its host tests in native/services/hooks), so the case checks the links it asked for.
//  - EMF reads a pattern out of the live image, kiln-emf out of the exe's file on disk (docs/kiln/emf-parity.md, row
//    find_pattern / hook_pattern / hook_address (14)); the address it answers is still the live one (module base + RVA).
//
// The exe file is read once per process (a static of api_hooks.cpp), and game_build's answer is computed once (a static of
// api_core.cpp), so they are made once, with every pattern the cases look for, and all cases share them.
#include <doctest.h>

#include <unistd.h>

#include <cstdarg>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "emf/emf.hpp"
#include "emf_internal.h"

// what conformance/host_pe/windows.h and safetyhook.hpp read
std::wstring kemf_test_exe_path;
uintptr_t kemf_test_image_base = 0;
size_t kemf_test_image_size = 0;
bool kemf_test_safetyhook_fails = false;
std::vector<std::pair<void*, void*>> kemf_test_safetyhook_made;

namespace kemf {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 7;
uint32_t g_side = KILN_SIDE_CLIENT;
Services S;
Paths P;
thread_local Context t_ctx;
std::vector<std::unique_ptr<Mod>> g_mods;
std::mutex g_mods_mutex;
static Mod mod;
static std::vector<std::string> g_lines;
Mod* caller_mod(const void*) { return &mod; }
Mod* mod_of_address(const void*) { return &mod; }
void unsupported(const Mod*, const char* fn, const char* why) { g_lines.push_back(std::string(fn) + " unsupported: " + (why ? why : "")); }
void refuse(const Mod*, const char* fn, const char* why, bool) { g_lines.push_back(std::string(fn) + " refused: " + why); }
void logf(int, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    g_lines.push_back(vformat(fmt, ap));
    va_end(ap);
}
void mod_logf(const Mod*, int, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    g_lines.push_back(vformat(fmt, ap));
    va_end(ap);
}
bool seh_copy(void* dst, const void* src, size_t n) {
    if (!dst || !src) return false;
    std::memcpy(dst, src, n);
    return true;
}
// the rest of what api_core.cpp's other functions call; none of them runs here (the case file reads game_build only)
bool seh_read_u8(uintptr_t a, uint8_t* out) { return seh_copy(out, reinterpret_cast<const void*>(a), 1); }
bool seh_read_u32(uintptr_t a, uint32_t* out) { return seh_copy(out, reinterpret_cast<const void*>(a), 4); }
bool seh_read_u64(uintptr_t a, uint64_t* out) { return seh_copy(out, reinterpret_cast<const void*>(a), 8); }
bool seh_call(ThunkFn fn, void* ctx, unsigned long*, uintptr_t*) { return fn(ctx), true; }
bool guarded(Mod*, const char*, ThunkFn fn, void* ctx) { return fn(ctx), true; }
void account(Mod*, uint64_t) {}
uint64_t qpc_ns() { return 0; }
Mod* find_mod(std::string_view) { return nullptr; }
void mod_log(const Mod*, int, std::string_view) {}
std::wstring to_wide(std::string_view s) { return std::wstring(s.begin(), s.end()); }
}  // namespace kemf
using namespace kemf;

namespace {

// --------------------------------------------------------------------------------------------- the exe ---------
constexpr size_t kText = 0x1000, kRdata = 0x1800, kImage = 0x2000;
std::vector<uint8_t> g_live;  // the "mapped" exe
std::filesystem::path g_dir;
const std::string kSha(64, 'a');

void put(std::vector<uint8_t>& image, size_t off, std::initializer_list<uint8_t> b) {
    for (uint8_t x : b) image[off++] = x;
}

struct Cleanup {
    ~Cleanup() {
        std::error_code ec;
        if (!g_dir.empty()) std::filesystem::remove_all(g_dir, ec);
    }
} g_cleanup;

// the exe as the cases need it: every pattern a case looks for is in it once
void ensure_exe() {
    static bool done = false;
    if (done) return;
    done = true;
    g_dir = std::filesystem::temp_directory_path() / ("kemf-patterns-" + std::to_string(getpid()));
    std::filesystem::remove_all(g_dir);
    std::filesystem::create_directories(g_dir);
    std::vector<uint8_t> img(kImage, 0xCC);  // by RVA
    put(img, 0x1100, {0x48, 0x89, 0x5C, 0x24, 0x08, 0x57});
    put(img, 0x1900, {0x10, 0x20, 0x30, 0x40});
    put(img, 0x1200, {0x40, 0x53, 0x48, 0x83, 0xEC, 0x20});
    put(img, 0x1400, {0x55, 0x48, 0x8B, 0xEC});
    put(img, 0x1500, {0x40, 0x55, 0x53, 0x56, 0x41, 0x55, 0x48, 0x8D});
    // the headers (RVA 0 to 0x400) and the section table
    std::vector<uint8_t> hdr(0x400, 0);
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(hdr.data());
    dos->e_magic = IMAGE_DOS_SIGNATURE;
    dos->e_lfanew = 0x80;
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS64*>(hdr.data() + 0x80);
    nt->Signature = 0x4550;
    nt->FileHeader.Machine = 0x8664;
    nt->FileHeader.NumberOfSections = 2;
    nt->FileHeader.SizeOfOptionalHeader = sizeof(IMAGE_OPTIONAL_HEADER64);
    nt->OptionalHeader.Magic = 0x20B;
    nt->OptionalHeader.SizeOfImage = kImage;
    nt->OptionalHeader.SizeOfHeaders = 0x400;
    auto* sec = IMAGE_FIRST_SECTION(nt);
    std::memcpy(sec[0].Name, ".text", 5);
    sec[0].Misc.VirtualSize = 0x800;
    sec[0].VirtualAddress = kText;
    sec[0].SizeOfRawData = 0x800;
    sec[0].PointerToRawData = 0x400;
    std::memcpy(sec[1].Name, ".rdata", 6);
    sec[1].Misc.VirtualSize = 0x800;
    sec[1].VirtualAddress = kRdata;
    sec[1].SizeOfRawData = 0x800;
    sec[1].PointerToRawData = 0xC00;
    std::string file(reinterpret_cast<const char*>(hdr.data()), hdr.size());
    file.append(reinterpret_cast<const char*>(&img[kText]), 0x800);
    file.append(reinterpret_cast<const char*>(&img[kRdata]), 0x800);
    const auto exe = g_dir / "game.exe";
    std::ofstream(exe, std::ios::binary) << file;
    kemf_test_exe_path = exe.wstring();
    // the same bytes in memory, with the header; and a hooked function: its first bytes are a jump now (live only)
    g_live = img;
    std::memcpy(g_live.data(), hdr.data(), hdr.size());
    g_live[0x1500] = 0xE9;
    g_live[0x1501] = 0x11;
    g_live[0x1502] = 0x22;
    g_live[0x1503] = 0x33;
    g_live[0x1504] = 0x44;
    kemf_test_image_base = reinterpret_cast<uintptr_t>(g_live.data());
    kemf_test_image_size = g_live.size();
    // the build record game_build reads its number from
    P.kiln = g_dir / "kiln";
    std::filesystem::create_directories(P.kiln / "sigdb" / "builds" / "client");
    std::ofstream(P.kiln / "sigdb" / "builds" / "client" / (kSha + ".json")) << "{\"svn\": 1273043}";
}
uintptr_t at(size_t off) { return kemf_test_image_base + off; }

// ------------------------------------------------------------------------------------------- kiln.hooks --------
struct Link {
    KilnOwner owner;
    uintptr_t target;
    std::string label;
    int32_t priority;
    uint32_t flags;
    void* detour;
};
std::vector<Link> g_links;
KilnResult g_raw_result = KILN_OK;
KilnResult KILN_CALL raw_detour(KilnOwner owner, uintptr_t target, const KilnHookOrder* order, void* fn, void** original, KilnHandle* handle) {
    if (g_raw_result != KILN_OK) return g_raw_result;
    g_links.push_back({owner, target, std::string(order->label.ptr, order->label.len), order->priority, order->flags, fn});
    if (original) *original = reinterpret_cast<void*>(0x7777);  // the continuation, set before the link can be reached
    *handle = g_links.size();
    return KILN_OK;
}
KilnHooksApi g_hooks{};
KilnApi g_kapi{};
const void* KILN_CALL service(KilnStr name, uint32_t) {
    return std::string(name.ptr, name.len) == KILN_HOOKS_SERVICE ? &g_hooks : nullptr;
}
KilnResult KILN_CALL symbol(KilnStr name, uintptr_t* out) {
    if (std::string(name.ptr, name.len) != "GameLog") return KILN_ERR_NOT_FOUND;
    *out = at(0x1300);
    return KILN_OK;
}
KilnResult KILN_CALL build_info(KilnBuildInfo* out) {
    const uint32_t size = out->size;
    *out = {};
    out->size = size;
    out->side = KILN_SIDE_CLIENT;
    std::memcpy(out->exe_sha256, kSha.c_str(), 65);
    out->verified = 1;
    return KILN_OK;
}

void detour_a() {}
void detour_b() {}

EmfPattern pat(const char* bytes, const char* section = nullptr, int32_t offset = 0, uint32_t follow = EMF_FOLLOW_NONE) {
    EmfPattern p{};
    p.size = sizeof p;
    p.bytes = bytes;
    p.section = section;
    p.offset = offset;
    p.follow = follow;
    return p;
}
bool logged(const char* needle) {
    for (const auto& l : g_lines)
        if (l.find(needle) != std::string::npos) return true;
    return false;
}
// the end of rel32_tail: what a v14 mod's size field says, as EMF's api_sizes.h counts it (sizeof adds padding)
constexpr uint32_t kPatternV14Size = offsetof(EmfPattern, rel32_tail) + sizeof(int32_t);
constexpr uint32_t kGameBuildV14Size = offsetof(EmfGameBuild, text_size) + sizeof(uint32_t);

struct Fixture {
    EmfApi table{};
    Fixture() {
        ensure_exe();
        g_lines.clear();
        g_links.clear();
        g_raw_result = KILN_OK;
        kemf_test_safetyhook_fails = false;
        kemf_test_safetyhook_made.clear();
        g_hooks = {};
        g_hooks.header = {sizeof g_hooks, 2};
        g_hooks.raw_detour = &raw_detour;
        g_kapi = {};
        g_kapi.size = sizeof g_kapi;
        g_kapi.service = &service;
        g_kapi.symbol = &symbol;
        g_kapi.build_info = &build_info;
        g_api = &g_kapi;
        g_owner = 7;
        mod.id = "emf_tests";
        mod.owner = 42;  // "emf:emf_tests": the mod's own owner
        table.size = sizeof table;
        table.version = EMF_API_VERSION;
        fill_core(&table);
        fill_hooks(&table);
        REQUIRE(table.find_pattern);
        REQUIRE(table.hook_pattern);
        REQUIRE(table.hook_address);
        REQUIRE(table.hook);
        REQUIRE(table.game_build);
    }
    ~Fixture() {
        emf::api_ref() = nullptr;
        g_api = nullptr;
    }
};

}  // namespace

TEST_CASE("api v14: find_pattern searches the exe's .text (or a named section), uniquely; refusals are logged") {
    Fixture f;
    const EmfApi* a = &f.table;
    EmfPattern p = pat("48 89 5C 24 08 57");
    CHECK(a->find_pattern(&p) == at(0x1100));
    p.offset = 5;
    CHECK(a->find_pattern(&p) == at(0x1105));
    EmfPattern data = pat("10 20 30 40");
    CHECK(a->find_pattern(&data) == 0);  // not in .text
    CHECK(logged("no match"));           // EMF: "not found"
    data.section = ".rdata";
    CHECK(a->find_pattern(&data) == at(0x1900));
    EmfPattern nosuch = pat("10 20", ".nope");
    CHECK(a->find_pattern(&nosuch) == 0);
    CHECK(logged(".nope"));
    EmfPattern short_size = pat("10 20");
    short_size.size = 4;
    CHECK(a->find_pattern(&short_size) == 0);
    CHECK(a->find_pattern(nullptr) == 0);
}

TEST_CASE("api sizes: find_pattern takes the v14 size (the end of rel32_tail, not sizeof); game_build likewise [differs?]") {
    // EMF takes a pattern whose size field is the v14 size (36: sizeof is 40 with the padding) and refuses 35. kiln-emf
    // takes only sizeof(EmfPattern) (api_hooks.cpp, find()): a 36-byte pattern is refused as "bad EmfPattern". A mod
    // built with emf.hpp or the header sets sizeof, so only a caller that counts the v14 end itself is refused.
    Fixture f;
    const EmfApi* a = &f.table;
    EmfPattern p = pat("48 89 5C 24 08 57");
    p.size = kPatternV14Size;
    CHECK(a->find_pattern(&p) == 0);  // EMF: at(0x1100)
    CHECK(logged("bad EmfPattern"));
    p.size = sizeof p;
    CHECK(a->find_pattern(&p) == at(0x1100));
    p.size = kPatternV14Size - 1;
    g_lines.clear();
    CHECK(a->find_pattern(&p) == 0);
    CHECK(logged("bad EmfPattern"));  // EMF: "size field is too small"

    alignas(8) uint8_t buf[sizeof(EmfGameBuild) + 8];  // an output struct: nothing is written past its size
    std::memset(buf, 0xAB, sizeof buf);
    auto* b = reinterpret_cast<EmfGameBuild*>(buf);
    b->size = kGameBuildV14Size;
    REQUIRE(a->game_build(b));
    CHECK(b->text_size == 0x800);
    for (size_t i = kGameBuildV14Size; i < sizeof buf; ++i) CHECK(buf[i] == 0xAB);
    b->size = kGameBuildV14Size - 1;
    CHECK_FALSE(a->game_build(b));
}

TEST_CASE("api v14: hook_pattern and hook_address install through the table with the calling mod as owner [differs] (find_pattern, hook_pattern, hook_address (14): each hook is a kiln.hooks v2 raw link, newest first, owned by emf:<id>; a second hook on a function is a second link on that address, not a hook on the first one's stub)") {
    Fixture f;
    const EmfApi* a = &f.table;
    void* original = nullptr;
    EmfPattern p = pat("40 53 48 83 EC 20");
    REQUIRE(a->hook_pattern("my_hook", &p, reinterpret_cast<void*>(&detour_a), &original));
    REQUIRE(g_links.size() == 1u);
    CHECK(g_links[0].target == at(0x1200));
    CHECK(g_links[0].detour == reinterpret_cast<void*>(&detour_a));
    CHECK(original == reinterpret_cast<void*>(0x7777));
    CHECK(g_links[0].label == "my_hook");
    CHECK(g_links[0].owner == 42u);  // the module that called the API: its package's owner
    CHECK(g_links[0].priority == 1);  // a mod's link runs before Kiln's own (priority 0)...
    CHECK(g_links[0].flags == KILN_HOOK_NEWEST_FIRST);  // ...and a later one before an earlier one

    REQUIRE(a->hook_address("second", reinterpret_cast<void*>(at(0x1200)), reinterpret_cast<void*>(&detour_b), nullptr));
    REQUIRE(g_links.size() == 2u);
    CHECK(g_links[1].target == at(0x1200));  // EMF: the first hook's stub; here the same address, chained by kiln.hooks
    CHECK(g_links[1].priority == g_links[0].priority);
    CHECK(g_links[1].flags == KILN_HOOK_NEWEST_FIRST);
    CHECK(g_links[1].label == "second");

    EmfPattern missing = pat("DE AD BE EF");
    CHECK_FALSE(a->hook_pattern("nope", &missing, reinterpret_cast<void*>(&detour_a), nullptr));
    CHECK(logged("hook_pattern"));
    CHECK_FALSE(a->hook_address("null", nullptr, reinterpret_cast<void*>(&detour_a), nullptr));
    CHECK(g_links.size() == 2u);
}

TEST_CASE("api v14: hook by signature name (v1) goes through the table too") {
    // EMF has the signature's address from its own table; kiln-emf asks the core's sigdb symbol of that name (api_hooks.cpp
    // kAliases)
    Fixture f;
    const EmfApi* a = &f.table;
    REQUIRE(a->hook("GameLog", reinterpret_cast<void*>(&detour_a), nullptr));
    REQUIRE(g_links.size() == 1u);
    CHECK(g_links[0].label == "GameLog");
    CHECK(g_links[0].target == at(0x1300));
}

TEST_CASE("api v14: game_build tells the build, its hash, where the exe is; has_v14 checks the size") {
    Fixture f;
    const EmfApi* a = &f.table;
    EmfGameBuild b{};
    b.size = sizeof b;
    REQUIRE(a->game_build(&b));
    CHECK(b.number == 1273043u);  // from the build's record in the sigdb (EMF: its own table)
    CHECK(b.known == 1);
    CHECK(b.server == 0);
    CHECK(std::string(b.sha256) == kSha);
    CHECK(b.module_base == at(0));
    CHECK(b.text_rva == 0x1000u);
    CHECK(b.text_size == 0x800u);
    EmfGameBuild tiny{};
    tiny.size = 8;
    CHECK_FALSE(a->game_build(&tiny));

    emf::api_ref() = a;
    CHECK(emf::has_v14());
    EmfApi old = *a;
    old.size = static_cast<uint32_t>(offsetof(EmfApi, find_pattern));
    emf::api_ref() = &old;
    CHECK_FALSE(emf::has_v14());
    emf::api_ref() = nullptr;
}

TEST_CASE("emf.hpp v14: find_pattern and hook_pattern helpers") {
    Fixture f;
    REQUIRE(emf::init(&f.table));
    CHECK(emf::find_pattern("55 48 8B EC") == at(0x1400));
    void* original = nullptr;
    CHECK(emf::hook_pattern("helper_hook", "55 48 8B EC", reinterpret_cast<void*>(&detour_a), &original));
    REQUIRE(g_links.size() == 1u);
    CHECK(g_links[0].target == at(0x1400));
    CHECK(emf::game_build().has_value());
}

TEST_CASE("api v14: patterns match the exe as it is on disk, so a hooked function (first bytes now a jump) is found") {
    // the live bytes at 0x1500 start with a jump (E9 ...), the file's with the function's own start
    Fixture f;
    const EmfApi* a = &f.table;
    REQUIRE(g_live[0x1500] == 0xE9);
    EmfPattern p = pat("40 55 53 56 41 55 48 8D");
    CHECK(a->find_pattern(&p) == at(0x1500));  // the live address
    void* original = nullptr;
    CHECK(a->hook_pattern("chained", &p, reinterpret_cast<void*>(&detour_a), &original));
    REQUIRE(g_links.size() == 1u);
    CHECK(g_links.back().target == at(0x1500));
}

TEST_CASE("api v14: a target kiln.hooks cannot take is a plain inline hook; one outside the exe's image is refused, extra case") {
    // not an EMF case: the fallback of api_hooks.cpp install() (docs/kiln/emf-parity.md, row find_pattern / hook_pattern /
    // hook_address (14): outside the exe, or when kiln.hooks has no free target slot: plain safetyhook)
    Fixture f;
    const EmfApi* a = &f.table;
    g_raw_result = KILN_ERR_INVALID_ARGUMENT;  // kiln.hooks: not the game exe's code
    void* original = nullptr;
    CHECK(a->hook_address("plain", reinterpret_cast<void*>(at(0x1200)), reinterpret_cast<void*>(&detour_a), &original));
    CHECK(g_links.empty());
    REQUIRE(kemf_test_safetyhook_made.size() == 1u);
    CHECK(kemf_test_safetyhook_made[0].first == reinterpret_cast<void*>(at(0x1200)));
    CHECK(original == reinterpret_cast<void*>(0x5AFE));  // the plain hook's own trampoline
    g_raw_result = KILN_ERR_UNAVAILABLE;  // refused for another reason: no fallback
    CHECK_FALSE(a->hook_address("refused", reinterpret_cast<void*>(at(0x1200)), reinterpret_cast<void*>(&detour_a), nullptr));
    CHECK(kemf_test_safetyhook_made.size() == 1u);
    CHECK(logged("kiln.hooks result"));
    g_raw_result = KILN_OK;
    int somewhere_else = 0;  // not in the exe's image
    CHECK_FALSE(a->hook_address("heap", &somewhere_else, reinterpret_cast<void*>(&detour_a), nullptr));
    CHECK(logged("not executable code of a loaded image"));
    CHECK(g_links.empty());
}
