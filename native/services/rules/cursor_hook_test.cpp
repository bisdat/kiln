// SPDX-License-Identifier: MIT
// Execute the production build-cursor waiver hook (cursor.cpp) without a game: where it patches, that a native mod that
// finds rules/CursorFlags by its first 42 bytes (Building Tools 0.34.0, which then redirects the game's calls to the
// entry) still finds it after Kiln's hook is in, and what the hook clears.
#define KILN_RULES_HOST_TEST
#include "rules.cpp"
#include "cursor.cpp"
#include "fake_gf.h"
#include "fake_game_types.h"
#include "game_bits.h"

#include <cstdlib>
#include <string>
#include <tuple>
#include <utility>
#include <vector>

namespace kiln_rules_creative {
bool idle() { return false; }
bool flame_creative() { return false; }
}  // namespace kiln_rules_creative

// rules.cpp's part, faked: a cursor context's first qword points at a program context whose first u32 is the entity;
// entity 7 has `rule`, others none. `throws` stands in for a fault reading the game's memory.
KilnRulesPlayer rule{};
bool throws = false;
int lookups = 0;
const uint8_t* removal_item = nullptr;
bool kiln_rules_bridge::any_altar_rules() {
    return rule.active_altar_placement || (rule.flags & KILN_RULES_IGNORE_ACTIVE_ALTAR_REMOVAL);
}
bool kiln_rules_bridge::cursor_rules(void* cctx, KilnRulesPlayer* out) {
    ++lookups;
    if (throws) throw 1;
    const auto* entity = *static_cast<uint32_t* const*>(cctx);
    if (!entity || *entity != 7) return false;
    *out = rule;
    return true;
}

namespace {
int failures = 0;
void check(bool ok, const std::string& why) { std::printf("%s %s\n", ok ? "PASS" : "FAIL", why.c_str()); failures += !ok; }

// rules/CursorFlags as sigdb/symbols/server.d/rules.json finds it (its pattern, holes as 0x90) and the stretch
// rules/CursorFlagsStored's pattern covers, at their offsets in both executables (rules_sigdb_test.py checks those on
// the real files). The rest of the function is 0xCC.
constexpr const char* kEntry = "48 89 5C 24 08 48 89 74 24 10 48 89 7C 24 18 55 41 56 41 57 48 8D 6C 24 C0 48 81 EC 40 01 00 00 "
                               "0F B6 85 88 00 00 00 4D 8B F1 88 44 24 28 49 8B F8 0F B6 85 80 00 00 00 4D 8B C8 4D 8B C6 "
                               "88 44 24 20 48 8B F2 48 8B D9 E8 ?? ?? ?? ?? 48 8B 8E ?? ?? ?? ?? B2 07 E8 ?? ?? ?? ?? 45 33 FF 84 C0";
constexpr const char* kStored = "48 8B D7 48 8B CE E8 ?? ?? ?? ?? 8B 13 8B CA 0F BA F1 0C 0F BA EA 0C 84 C0 0F 44 D1 89 13 "
                                "44 38 7F 54 0F 85 ?? ?? ?? ??";
constexpr size_t kStoredAt = 0xdc, kSiteAt = 0xfa;  // the pattern's start and rules/CursorFlagsStored (its offset 30)
// Building Tools 0.34.0 (src/main.cpp SIG_CURSOR_FLAGS): the function's first 42 bytes, exactly; its MissingCall
// signature (SIG_MISSING_CALL) is the material check's call and the store after it, entry + 0xe2 .. + 0xfa.
constexpr size_t kBtEntryBytes = 42, kBtMissingFrom = 0xe2, kBtMissingTo = 0xfa;

std::vector<uint8_t> bytes_of(const char* pattern) {
    std::vector<uint8_t> out;
    for (const char* p = pattern; *p;) {
        while (*p == ' ') ++p;
        if (!*p) break;
        out.push_back(p[0] == '?' ? 0x90 : static_cast<uint8_t>(std::strtoul(std::string(p, 2).c_str(), nullptr, 16)));
        p += 2;
    }
    return out;
}

alignas(16) uint8_t image[0x1000];
constexpr size_t kFn = 0x400;  // rules/CursorFlags in the fake image
uintptr_t fn_at() { return reinterpret_cast<uintptr_t>(image + kFn); }
const uint8_t* begin() { return image; }
const uint8_t* end() { return image + sizeof image; }

void build_image() {
    std::memset(image, 0xcc, sizeof image);
    const auto entry = bytes_of(kEntry), stored = bytes_of(kStored);
    std::memcpy(image + kFn, entry.data(), entry.size());
    std::memcpy(image + kFn + kStoredAt, stored.data(), stored.size());
    // the game's four calls to it (the two cursor programs, primary and secondary): Building Tools redirects these
    for (size_t at : {size_t{0x40}, size_t{0x80}, size_t{0x900}, size_t{0x980}}) {
        image[at] = 0xe8;
        const int32_t rel = static_cast<int32_t>(fn_at() - reinterpret_cast<uintptr_t>(image + at + 5));
        std::memcpy(image + at + 1, &rel, 4);
    }
}

// What kiln.hooks writes at a target (safetyhook's 5-byte jump, the rest of the instructions it moves filled with nop)
void patch(uintptr_t target, size_t moved) {
    auto* p = reinterpret_cast<uint8_t*>(target);
    p[0] = 0xe9;
    std::memset(p + 1, 0x11, 4);
    std::memset(p + 5, 0x90, moved - 5);
}

// Building Tools' install_overlap: find_unique (one exact match of the signature in the code), then hook_calls (every
// E8 that reaches it is redirected; none: "not hooked").
struct BtResult { int matches = 0; const uint8_t* at = nullptr; int calls = 0; };
BtResult bt_scan(const std::vector<uint8_t>& sig) {
    BtResult r;
    for (const uint8_t* p = begin(); p + sig.size() <= end(); ++p)
        if (std::memcmp(p, sig.data(), sig.size()) == 0) ++r.matches, r.at = p;
    if (r.matches != 1) return r;
    for (const uint8_t* p = begin(); p + 5 <= end(); ++p) {
        int32_t rel = 0;
        std::memcpy(&rel, p + 1, 4);
        if (p[0] == 0xe8 && p + 5 + rel == r.at) ++r.calls;
    }
    return r;
}

std::vector<std::string> logs;
void KILN_CALL log(KilnOwner, int32_t, KilnStr text) { logs.emplace_back(text.ptr, text.len); }
bool have_stored = true, have_late = true;
// EMBER #12 (0.2.0-dev.32.2): rules/CursorFlagsOccupied at entry + 0x252, rules/CursorReported in the (fake) server
// cursor program, and the constants that site needs
constexpr size_t kOccupiedAt = 0x252, kReported = 0xa00;
kiln_rules_test::GfHost g_gf;
kiln::gate::functions::ScopedFake g_fake_find_item;
KilnResult KILN_CALL symbol(KilnStr name, uintptr_t* out) {
    const std::string n(name.ptr, name.len);
    *out = n == "rules/CursorFlags" ? fn_at()
         : n == "rules/CursorFlagsStored" && have_stored ? fn_at() + kSiteAt
         : n == "rules/CursorFlagsOccupied" && have_late ? fn_at() + kOccupiedAt
         : n == "rules/CursorReported" && have_late ? reinterpret_cast<uintptr_t>(image + kReported)
         : n == "content/ItemRegistryFind" ? 0x9000 : 0;
    return *out ? KILN_OK : KILN_ERR_NOT_FOUND;
}
const void* KILN_CALL service(KilnStr name, uint32_t) {
    return std::string_view(name.ptr, name.len) == KILN_GATE_FUNCTIONS_SERVICE ? g_gf.table() : nullptr;
}
KilnResult KILN_CALL constant(KilnStr name, int64_t* out) {
    const std::string n(name.ptr, name.len);
    *out = n == "rules/cursor.cctx" ? 0x520 : n == "rules/cursor.primary" ? 0xc : n == "rules/cursor.secondary" ? 0x10 : -1;
    return *out >= 0 ? KILN_OK : KILN_ERR_NOT_FOUND;
}
std::vector<uintptr_t> installed;
void on_install(uintptr_t target) { installed.push_back(target); }
void run_stored(const KilnRegisters& regs) {
    kiln_rules_cursor::hk_stored(kiln_rules_cursor::StoredTap::Event::from_regs_(&regs, 0));
}
void run_occupied(const KilnRegisters& regs) {
    kiln_rules_cursor::hk_occupied(kiln_rules_cursor::OccupiedTap::Event::from_regs_(&regs, 0));
}
void run_reported(const KilnRegisters& regs) {
    kiln_rules_cursor::hk_reported(kiln_rules_cursor::ReportedTap::Event::from_regs_(&regs, 0));
}
void run_altar_capture(const KilnRegisters& regs) {
    kiln_rules_cursor::hk_altar_capture(kiln_rules_cursor::CaptureTap::Event::from_regs_(&regs, 0));
}
void run_altar_final(const KilnRegisters& regs) {
    kiln_rules_cursor::hk_altar_final(kiln_rules_cursor::FinalTap::Event::from_regs_(&regs, 0));
}
void run_altar_removal(const KilnRegisters& regs) {
    kiln_rules_cursor::hk_altar_removal(kiln_rules_cursor::RemovalTap::Event::from_regs_(&regs, 0));
}
bool find_item_faults = false;
void rebuild_gf() {
    g_fake_find_item.reset();
    kiln_rules_cursor::g_subs.stored.reset();
    kiln_rules_cursor::g_subs.occupied.reset();
    kiln_rules_cursor::g_subs.reported.reset();
    kiln_rules_cursor::g_subs.altar_capture.reset();
    kiln_rules_cursor::g_subs.altar_final.reset();
    kiln_rules_cursor::g_subs.altar_removal.reset();
    g_gf.rebuild();
    g_fake_find_item = kiln::gate::functions::content::itemRegistryFind::set_fake(
        [](uint32_t id, void* registry) -> kiln::gate::functions::CallResult<void*> {
            if (find_item_faults) return {KILN_GF_ERR_FAULTED, nullptr};
            return {KILN_OK, id == 42 && registry ? const_cast<uint8_t*>(removal_item) : nullptr};
        });
}
}  // namespace

int main() {
    KilnApi api{};
    api.size = sizeof api;
    api.service = &service;
    api.symbol = &symbol;
    api.constant = &constant;
    api.log = &log;
    g_api = &api;
    g_gf.custom_resolve = [](std::string_view name, uintptr_t* out) {
        return symbol(KilnStr{name.data(), name.size()}, out) == KILN_OK;
    };
    g_gf.on_install = &on_install;
    rebuild_gf();
    build_image();
    const std::vector<uint8_t> entry = bytes_of(kEntry);
    const std::vector<uint8_t> bt_entry(entry.begin(), entry.begin() + kBtEntryBytes);
    const std::vector<uint8_t> missing(image + kFn + kBtMissingFrom, image + kFn + kBtMissingTo);
    {
        const BtResult before = bt_scan(bt_entry);
        check(before.matches == 1 && before.at == image + kFn && before.calls == 4,
              "the fake game: Building Tools finds the entry by its first 42 bytes and its 4 calls");
    }

    // GitHub/Discord (XHL, 2026-11-25): Kiln hooked the entry at load, 4 s before Building Tools scans, so the signature
    // missed and its overlap objects stayed off. The hook goes where the game stores the flags, below both of Building
    // Tools' signatures, and the scan finds the function in either order.
    check(kiln_rules_cursor::install(&api, 1), "the cursor waivers' hook is installed");
    check(installed.size() == 1, "one hook, one target");
    const uintptr_t target = installed.empty() ? 0 : installed[0];
    check(target == fn_at() + kSiteAt, "it is rules/CursorFlagsStored (entry + 0xfa), not the entry");
    check(target >= fn_at() + kBtEntryBytes && target >= fn_at() + kBtMissingTo,
          "below Building Tools' 42-byte entry signature and the end of its MissingCall signature");
    if (target) patch(target, 10);  // cmp byte [rdi+0x54], r15b (4) + jne rel32 (6)
    {
        const BtResult after = bt_scan(bt_entry);
        check(after.matches == 1 && after.at == image + kFn,
              "Building Tools started after Kiln: CursorFlags found (overlap objects available)");
        check(after.calls == 4, "... and the four calls still reach the entry, so its redirect has calls to take");
        check(std::memcmp(image + kFn + kBtMissingFrom, missing.data(), missing.size()) == 0,
              "... and its MissingCall signature's bytes are untouched");
    }

    // What the hook clears: the bits the player's rules waive, in the stored flags, nothing else.
    uint32_t entity = 7;
    uint32_t* program = &entity;
    void* cctx = &program;
    KilnRegisters c{};
    uint32_t flags = 0;
    c.rbx = reinterpret_cast<uintptr_t>(&flags);
    c.rsi = reinterpret_cast<uintptr_t>(cctx);
    using namespace kiln_rules_cursor;
    // server 26430253 / client 26430625's keen::ecs::CursorFlag bits, as on_ready resolves them from kiln.types
    fake_types::use(fake_types::kOld);
    kiln_rules_bits::resolve(fake_types::types(), nullptr);
    const kiln_rules_bits::Cursor& cb = kiln_rules_bits::g_cursor;
    const uint32_t kOutsideZone = cb.outside_zone, kInFog = cb.in_fog, kLenientInhibitor = cb.lenient,
                   kStrictInhibitor = cb.strict, kEnemies = cb.enemies, kMissingMaterials = cb.missing_materials,
                   kNoPermission = cb.no_permission, kTooFar = cb.too_far, kOccupied = cb.occupied,
                   kSurfaceNormal = cb.surface_normal, kVoxelMaterial = cb.voxel_material, kInWater = cb.in_water;
    const uint32_t all = kOutsideZone | kInFog | kLenientInhibitor | kStrictInhibitor | kEnemies | kMissingMaterials |
                         kNoPermission | (1u << 8) | 1u;
    rule = kDefault;
    flags = all;
    StoredTap::trigger_for_test(c);
    check(flags == all && cleared() == 0, "default rules: the game's flags stand");
    rule.flags = KILN_RULES_BUILD_OUTSIDE_BASES | KILN_RULES_IGNORE_ENEMIES;
    StoredTap::trigger_for_test(c);
    check(flags == (all & ~(kOutsideZone | kEnemies)) && cleared() == 1, "BuildOutsideBases and IgnoreEnemiesNearby clear their bits");
    rule.flags = KILN_RULES_IGNORE_NO_BUILD_ZONES | KILN_RULES_IGNORE_SHROUD | KILN_RULES_IGNORE_BASE_PERMISSIONS;
    rule.build_cost = 0.0f;
    flags = all;
    run_stored(c);
    check(flags == (1u | (1u << 8) | kOutsideZone | kEnemies),
          "no-build zones, the Shroud, base permissions and free building clear theirs; invalid transform and AreaOccupied stay");
    entity = 9;
    flags = all;
    run_stored(c);
    check(flags == all, "another player's cursor keeps its flags");
    entity = 7;
    flags = 0;
    const uint64_t before = cleared();
    run_stored(c);
    check(flags == 0 && cleared() == before, "nothing to clear: not counted");
    throws = true;
    flags = all;
    run_stored(c);
    check(flags == all && faults() == 1, "a fault reading the game's memory counts, and the game's flags stand");
    throws = false;
    c.rbx = 0;
    const int seen = lookups;
    run_stored(c);
    check(lookups == seen && faults() == 1, "no flags pointer: nothing read");

    // EMBER #12 (0.2.0-dev.32.2): too far, not enough free space, surface angle, terrain material and water.
    c.rbx = reinterpret_cast<uintptr_t>(&flags);
    rule = kDefault;
    rule.flags = KILN_RULES_IGNORE_TOO_FAR | KILN_RULES_IGNORE_TERRAIN_MATERIAL | KILN_RULES_IGNORE_WATER;
    const uint32_t more = all | kTooFar | kSurfaceNormal | kVoxelMaterial | kInWater | (1u << 15);
    flags = more;
    run_stored(c);
    check(flags == (more & ~(kTooFar | kVoxelMaterial | kInWater)), "too far, terrain material and water clear bits 3, 11 and 17");
    rule.flags = KILN_RULES_IGNORE_OCCUPIED | KILN_RULES_IGNORE_SURFACE_ANGLE;
    flags = more;
    run_stored(c);
    check(flags == (more & ~(kOccupied | kSurfaceNormal)), "not enough free space and surface angle clear bits 8 and 10");
    check(kOccupied == 1u << 8 && kSurfaceNormal == 1u << 10 && kTooFar == 1u << 3 && kVoxelMaterial == 1u << 11 && kInWater == 1u << 17,
          "the bits are keen::ecs::CursorFlag's (AreaOccupied 8, InvalidSurfaceNormal 10, CursorTooFarAway 3, "
          "InvalidCursorVoxelMaterial 11, CursorInsideWater 17)");
    rule.flags = 0;
    flags = more;
    run_stored(c);
    check(flags == more, "without those rules the five refusals stand");

    // Server 27054986 renumbered keen::ecs::CursorFlag (NoPermission split into NoPermissionItem 14 and
    // NoPermissionMaterial 15, CursorInsideWater 17 -> 18): the waivers take the bits from the build's reflection.
    fake_types::use(fake_types::kNew);
    kiln_rules_bits::resolve(fake_types::types(), nullptr);
    rule = kDefault;
    rule.flags = KILN_RULES_IGNORE_WATER;
    flags = (1u << 17) | (1u << 18);
    run_stored(c);
    check(flags == (1u << 17), "27054986: water clears CursorInsideWater (bit 18), not MaxTameAnimalCountReached (17)");
    rule.flags = KILN_RULES_IGNORE_BASE_PERMISSIONS;
    flags = (1u << 14) | (1u << 15) | (1u << 16);
    run_stored(c);
    check(flags == (1u << 16), "27054986: base permissions clear NoPermissionItem and NoPermissionMaterial, not DisableCursor");
    std::string gone;
    fake_types::use(fake_types::kOld);
    kiln_rules_bits::resolve(fake_types::types(), &gone);
    check(gone.empty() && kiln_rules_bits::g_cursor.in_water == 1u << 17 && kiln_rules_bits::g_cursor.no_permission == 1u << 14,
          "26430253 / client 26430625: CursorInsideWater 17, NoPermission 14, every name found");
    kiln_rules_bits::resolve(nullptr, &gone);
    rule.flags = KILN_RULES_IGNORE_WATER | KILN_RULES_BUILD_OUTSIDE_BASES;
    flags = (1u << 17) | (1u << 1);
    run_stored(c);
    check(flags == ((1u << 17) | (1u << 1)) && gone.find("CursorFlag.CursorInsideWater") != std::string::npos,
          "without kiln.types no waiver clears anything, and the missing names are listed");
    fake_types::use(fake_types::kOld);
    kiln_rules_bits::resolve(fake_types::types(), nullptr);

    // The later sites: their own features and hook bits, beside rules/CursorFlagsStored's.
    installed.clear();
    std::string off;
    uint32_t late = install_late(&api, 1, true, true, off);
    check(late == (KILN_RULES_HOOK_CURSOR_OCCUPIED | KILN_RULES_HOOK_CURSOR_REPORTED) && off.empty(),
          "the occupied and the reported sites are hooked");
    check(installed.size() == 2 && installed[0] == fn_at() + kOccupiedAt && installed[1] == reinterpret_cast<uintptr_t>(image + kReported),
          "at rules/CursorFlagsOccupied (entry + 0x252) and rules/CursorReported");
    check(fn_at() + kOccupiedAt > fn_at() + kBtMissingTo, "the occupied site is below Building Tools' signatures too");

    // rules/CursorFlagsOccupied: the collider's bit 8 again, with the same registers as the +0xfa site.
    rule.flags = KILN_RULES_IGNORE_OCCUPIED;
    flags = more;
    OccupiedTap::trigger_for_test(c);
    check(flags == (more & ~kOccupied), "the occupied site clears bit 8 the collider query set");
    rule.flags = 0;
    flags = more;
    run_occupied(c);
    check(flags == more, "... and nothing without the rule");

    // rules/CursorReported: rax the ServerCursor (flags at +0xc and +0x10), rbp + 0x520 the cursor context.
    alignas(8) uint8_t cursor[0x70] = {};
    alignas(8) uint8_t frame[0x600] = {};
    std::memcpy(frame + 0x520, &program, sizeof program);  // the cursor context: its first qword is the ProgramContext
    const uint32_t reported = 1u | kOccupied | kSurfaceNormal | (1u << 15) | kEnemies;
    auto set_words = [&](uint32_t v) { std::memcpy(cursor + 0xc, &v, 4); std::memcpy(cursor + 0x10, &v, 4); };
    auto word = [&](size_t at) { uint32_t v; std::memcpy(&v, cursor + at, 4); return v; };
    KilnRegisters r{};
    r.rax = reinterpret_cast<uintptr_t>(cursor);
    r.rbp = reinterpret_cast<uintptr_t>(frame);
    rule.flags = KILN_RULES_IGNORE_OCCUPIED | KILN_RULES_IGNORE_SURFACE_ANGLE;
    set_words(reported);
    const uint64_t cleared_before = cleared();
    ReportedTap::trigger_for_test(r);
    check(word(0xc) == (reported & ~(kOccupied | kSurfaceNormal)) && word(0x10) == word(0xc),
          "the reported site clears the waived bits a player's game reported in both of ServerCursor's flag words");
    check(cleared() == cleared_before + 1, "... counted once for the two words");
    check(word(0xc) & 1u && word(0xc) & (1u << 15), "invalid transform and DisableCursor (never waived) stay");
    entity = 9;
    set_words(reported);
    run_reported(r);
    check(word(0xc) == reported && word(0x10) == reported, "another player's server cursor keeps them");
    entity = 7;
    throws = true;
    set_words(reported);
    const uint64_t faults_before = faults();
    run_reported(r);
    check(word(0xc) == reported && faults() == faults_before + 1, "a fault there counts, and the game's flags stand");
    throws = false;
    r.rax = 0;
    const int seen2 = lookups;
    run_reported(r);
    check(lookups == seen2, "no ServerCursor: nothing read");

    // Review #12: each new switch alone, with every unrelated bit set, at every site (both server words too).
    // The reported hook intentionally has no client-Kiln check: server rules also govern vanilla players' reports.
    r.rax = reinterpret_cast<uintptr_t>(cursor);
    for (const auto [switch_flag, bit] : {std::pair{KILN_RULES_IGNORE_TOO_FAR, 3u},
                                       std::pair{KILN_RULES_IGNORE_OCCUPIED, 8u},
                                       std::pair{KILN_RULES_IGNORE_SURFACE_ANGLE, 10u},
                                       std::pair{KILN_RULES_IGNORE_TERRAIN_MATERIAL, 11u},
                                       std::pair{KILN_RULES_IGNORE_WATER, 17u}}) {
        const uint32_t expected = UINT32_MAX & ~(1u << bit);
        const std::string label = "single waiver for bit " + std::to_string(bit);
        rule = kDefault;
        rule.flags = switch_flag;
        flags = UINT32_MAX;
        run_stored(c);
        check(flags == expected, label + ": stored site clears only that bit");
        flags = UINT32_MAX;
        run_occupied(c);
        check(flags == expected, label + ": collider site clears only that bit");
        set_words(UINT32_MAX);
        run_reported(r);
        check(word(0xc) == expected && word(0x10) == expected, label + ": reported site clears only that bit in both words");
        entity = 9;
        flags = UINT32_MAX;
        run_stored(c);
        run_occupied(c);
        set_words(UINT32_MAX);
        run_reported(r);
        check(flags == UINT32_MAX && word(0xc) == UINT32_MAX && word(0x10) == UINT32_MAX,
              label + ": no rules for another player leaves every bit intact");
        entity = 7;
    }
    rule = kDefault;
    flags = UINT32_MAX;
    set_words(UINT32_MAX);
    run_stored(c);
    run_occupied(c);
    run_reported(r);
    check(flags == UINT32_MAX && word(0xc) == UINT32_MAX && word(0x10) == UINT32_MAX,
          "default rules leave every bit intact at all sites, including vanilla reports");

    // A build without the later sites: only those are off, said so; rules/CursorFlagsStored is unaffected.
    installed.clear();
    have_late = false;
    rebuild_gf();
    off.clear();
    late = install_late(&api, 1, true, true, off);
    check(late == 0 && installed.empty() && off.find("rules.cursor_occupied") != std::string::npos &&
          off.find("rules.cursor_reported") != std::string::npos, "no later sites on this build: off, naming both features");
    have_late = true;
    rebuild_gf();
    off.clear();
    late = install_late(&api, 1, false, true, off);
    check(late == KILN_RULES_HOOK_CURSOR_REPORTED && off.find("rules.cursor_occupied") != std::string::npos,
          "a feature that did not resolve leaves only its own site off");

    installed.clear();
    rebuild_gf();
    off.clear();
    late = install_late(&api, 1, true, false, off);
    check(late == KILN_RULES_HOOK_CURSOR_OCCUPIED && installed.size() == 1 &&
          off.find("rules.cursor_reported") != std::string::npos,
          "a missing reported feature leaves the collider site on");
    for (const auto [target, other, name] : {
             std::tuple{fn_at() + kOccupiedAt, KILN_RULES_HOOK_CURSOR_REPORTED, "rules/CursorFlagsOccupied"},
             std::tuple{reinterpret_cast<uintptr_t>(image + kReported), KILN_RULES_HOOK_CURSOR_OCCUPIED, "rules/CursorReported"}}) {
        g_gf.fail_target = target;
        installed.clear();
        logs.clear();
        off.clear();
        rebuild_gf();
        late = install_late(&api, 1, true, true, off);
        check(late == static_cast<uint32_t>(other) && installed.size() == 1 && !off.empty(),
              std::string(name) + " install refused: only that hook is off");
        check(logs.size() == 1 && logs[0].find(name) != std::string::npos,
              std::string(name) + " install refused: exactly one log names it");
    }
    g_gf.fail_target = 0;

    // When the site is not there (another build) or kiln.hooks refuses it: off, and said so; never the entry instead.
    installed.clear();
    have_stored = false;
    rebuild_gf();
    check(!kiln_rules_cursor::install(&api, 1) && installed.empty(), "no rules/CursorFlagsStored on this build: no hook at all");
    have_stored = true;
    g_gf.fail_all = true;
    logs.clear();
    rebuild_gf();
    check(!kiln_rules_cursor::install(&api, 1) && installed.empty(), "a refused hook: off");
    check(!logs.empty() && logs.back().find("rules/CursorFlagsStored") != std::string::npos, "... with a kiln.log line naming the site");
    g_gf.fail_all = false;
    rebuild_gf();
    // Simulate the captured helper frame, the outer verdict, and the authority's merge of client-reported words.
    fake_types::use(fake_types::kNew);
    kiln_rules_bits::resolve(fake_types::types(), nullptr);
    const auto& b = kiln_rules_bits::g_cursor;
    auto put = [](void* at, const auto& x) { std::memcpy(at, &x, sizeof x); };
    std::array<uint8_t, 464> access{}, helper_frame{};
    std::array<uint8_t, 184> query{};
    std::array<uint8_t, 80> item{};
    std::array<uint8_t, 48> zones{};
    Base bases[2] = {
        {{{0, 0, 0}, {10, 10, 10}}, {}, 101, 0, 0, 0, 0},
        {{{8, 0, 0}, {18, 10, 10}}, {}, 102, 0, 0, 0, 0},
    };
    put(access.data(), &entity);
    put(access.data() + 0x198, zones.data());
    put(zones.data() + 0x10, List{reinterpret_cast<const uint8_t*>(bases), 2});
    put(query.data() + 0x70, item.data());
    item[8] = 1; // a placed-entity reference in this fixture
    g_altar.zone_list = 0x10;
    g_altar.zones_offset = 0x198;
    g_altar.helper_return = 0x158;
    g_altar.caller_stack = 0x160;
    g_altar.item_offset = 0x70;
    g_altar.bounds_offset = 0x50;
    g_altar.altar_slot = 0;
    g_altar.placed_entity = 8;
    g_altar.voxel_object = 24;
    g_altar.terrain_object = 40;
    g_altar.cursor_main_return = 0x12345;
    put(helper_frame.data() + 0x158, g_altar.cursor_main_return);

    KilnRegisters capture_regs{}, final_regs{};
    capture_regs.rsi = final_regs.rsi = reinterpret_cast<uintptr_t>(access.data());
    capture_regs.r13 = final_regs.rdi = reinterpret_cast<uintptr_t>(query.data());
    capture_regs.rbp = reinterpret_cast<uintptr_t>(helper_frame.data());
    final_regs.rsp = capture_regs.rbp + 0x160;
    g_altar_placement.store(true);
    const uint32_t safe = b.no_permission | b.missing_materials | (1u << 6) | (1u << 13) | (1u << 19) | (1u << 20);
    // Enter through the actual callbacks with no published scopes. No native context or lookup is needed.
    const int idle_lookups = lookups;
    uint32_t idle_flags = 0;
    capture_regs.rdi = final_regs.rbx = reinterpret_cast<uintptr_t>(&idle_flags);
    uint8_t idle_inhibitor = 1;
    KilnRegisters idle_removal{};
    idle_removal.rdi = capture_regs.rsi;
    idle_removal.rsi = capture_regs.r13;
    idle_removal.rsp = reinterpret_cast<uintptr_t>(&idle_inhibitor);
    run_altar_capture(capture_regs);
    run_altar_final(final_regs);
    run_altar_removal(idle_removal);
    check(lookups == idle_lookups, "idle altar hooks skip entity resolution");
    auto incomplete_types = *fake_types::types();
    incomplete_types.type_field = nullptr;
    auto reflection_api = api;
    reflection_api.constant = [](KilnStr name, int64_t* out) -> KilnResult {
        const std::string_view key(name.ptr, name.len);
        if (key == "tools/area.bases") *out = 16;
        else if (key == "tools/area.count") *out = 16 + offsetof(List, count);
        else if (key == "tools/area.shape") *out = offsetof(Base, shape);
        else if (key == "tools/area.abandoned") *out = offsetof(Base, abandoned);
        else if (key == "build/zone.stride") *out = sizeof(Base);
        else if (key == "build/zone.entity") *out = offsetof(Base, entity);
        else return KILN_ERR_NOT_FOUND;
        return KILN_OK;
    };
    const std::vector<fake_types::Enum> item_types{{"keen::ItemInfo", {{"equipment", 0}}, 64, KILN_TYPE_STRUCT}};
    fake_types::use(item_types);
    check(install_altar(&reflection_api, 1, &incomplete_types, true, true) == 0,
          "an enum-capable table with ItemInfo but no field reader leaves both features off");
    fake_types::use(fake_types::kNew);
    rule.active_altar_placement = KILN_RULES_ALTAR_PLACEMENT_MASK;
    const uint32_t relax = altar::waived(rule.active_altar_placement, b);
    auto eval = [&](uint32_t* flags, altar::Bounds bounds, uint32_t verdict) {
        capture_regs.rdi = final_regs.rbx = reinterpret_cast<uintptr_t>(flags);
        put(helper_frame.data() + 0x50, bounds);
        *flags = verdict;
        run_altar_capture(capture_regs);
        run_stored(final_regs);
        run_altar_final(final_regs);
    };
    const altar::Bounds inside{{0, 0, 0}, {9, 9, 9}}, spanning{{7, 0, 0}, {11, 9, 9}};
    auto* primary = reinterpret_cast<uint32_t*>(cursor + 0xc);
    auto* secondary = reinterpret_cast<uint32_t*>(cursor + 0x10);
    eval(primary, inside, safe | relax);
    check(*primary == safe, "full in-zone placement clears only requested bits, including water and tame limits");
    eval(secondary, spanning, safe | relax);
    check(*secondary == (safe | relax | b.outside_zone), "no union of overlapping altars may admit a placement");
    *primary |= b.surface_normal;
    *secondary |= b.surface_normal;
    r.rsp = final_regs.rsp + 0x160;
    r.rbp = final_regs.rsi - g_cctx;
    run_reported(r);
    check(*primary == safe && (*secondary & b.surface_normal), "authority clears the reported bit only for its independently covered action");
    *primary |= b.surface_normal;
    run_reported(r);
    check(*primary & b.surface_normal, "the authority consumes the evaluation once");
    rule.flags = KILN_RULES_BUILD_OUTSIDE_BASES;
    eval(primary, spanning, relax);
    run_reported(r);
    check(*primary & b.outside_zone, "authority preserves the scoped outside denial even with a global outside waiver");
    eval(primary, inside, safe | relax | b.outside_zone);
    check(*primary == (safe | relax), "global outside waiver cannot make a vanilla-outside placement eligible for extra waivers");
    rule.flags = 0;
    eval(primary, inside, safe | relax | b.disabled);
    check(*primary == (safe | relax | b.disabled), "disabled cursor is left untouched");
    eval(primary, inside, safe | relax | b.invalid);
    check(*primary == (safe | relax | b.invalid), "invalid cursor is left untouched");
    eval(primary, inside, safe | relax | b.outside_zone);
    check(*primary == (safe | relax | b.outside_zone), "an inside placement never waives a vanilla outside verdict");
    eval(primary, altar::Bounds{{1, 1, 1}, {10, 9, 9}}, relax);
    check(*primary == (relax | b.outside_zone), "the altar maximum edge is exclusive");
    eval(primary, altar::Bounds{{8, 1, 1}, {7, 9, 9}}, relax);
    check(*primary == relax, "unknown bounds give neither an outside refusal nor an override");
    bases[0].abandoned = 1;
    eval(primary, inside, relax);
    check(*primary == (relax | b.outside_zone), "abandoned altar does not provide coverage");
    bases[0].abandoned = 0;
    item[0] = 1;
    eval(primary, inside, relax);
    check(*primary == relax, "an item that uses an altar slot is excluded");
    item[0] = 0;
    item[8] = 0;
    item[24] = 1;
    eval(primary, inside, relax);
    check(*primary == 0, "an eligible hammer action uses the same full placement check");
    g_altar.removal_zones_offset = 0x198;
    g_altar.registry_offset = 0x1b8;
    g_altar.removal_result = 0xe8;
    g_altar.target_item = 0x60;
    g_altar.target_point = 0x20;
    g_altar.target_handle = 0x10;
    g_altar.target_kind = 0x18;
    put(access.data() + 0x1b8, access.data());
    removal_item = item.data();
    std::array<uint8_t, 0x68> removal_target{};
    std::array<uint8_t, 0x100> removal_stack{};
    KilnRegisters removal_regs{};
    removal_regs.rsp = reinterpret_cast<uintptr_t>(removal_stack.data());
    removal_regs.rsi = reinterpret_cast<uintptr_t>(removal_target.data());
    removal_regs.rdi = reinterpret_cast<uintptr_t>(access.data());
    put(removal_target.data() + 0x10, uint64_t{9});
    put(removal_target.data() + 0x60, uint32_t{42});
    put(removal_target.data() + 0x20, std::array<int64_t, 3>{2, 2, 2});
    removal_target[0x18] = 1;
    uint8_t& inhibited = removal_stack[0xe8];
    inhibited = 1;
    run_altar_removal(removal_regs);
    check(inhibited == 1, "placement rules alone do not waive the removal inhibitor");
    rule.flags = KILN_RULES_IGNORE_ACTIVE_ALTAR_REMOVAL;
    run_altar_removal(removal_regs);
    check(inhibited == 0, "active altar removal waiver clears the inhibitor on a matching voxel target");
    inhibited = 1;
    removal_target[0x18] = 0;
    run_altar_removal(removal_regs);
    check(inhibited == 1, "removal waiver requires the matching item and target kinds");
    item[24] = 0;
    item[8] = 1;
    item[0] = 1;
    run_altar_removal(removal_regs);
    check(inhibited == 1, "the removal inhibitor is kept for an altar-slot item");
    item[0] = 0;
    put(removal_target.data() + 0x20, std::array<int64_t, 3>{20, 2, 2});
    run_altar_removal(removal_regs);
    check(inhibited == 1, "the removal inhibitor is kept beyond an active altar");
    put(removal_target.data() + 0x20, std::array<int64_t, 3>{2, 2, 2});
    run_altar_removal(removal_regs);
    check(inhibited == 0, "active altar removal waiver clears the inhibitor on a matching prop target");
    inhibited = 1;
    find_item_faults = true;
    const uint64_t removal_faults_before = g_faults.load();
    run_altar_removal(removal_regs);
    find_item_faults = false;
    check(inhibited == 1 && g_faults.load() == removal_faults_before + 1,
          "itemRegistryFind fault increments cursor faults and preserves removal inhibitor");
    g_altar_placement.store(false);
    fake_types::use(fake_types::kOld);
    std::printf("cursor hook: %d failure(s)\n", failures);
    return failures ? 1 : 0;
}
