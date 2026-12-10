// SPDX-License-Identifier: MIT
// gate: binder steamguard (the client's achievement reports to Steam: client-owned, never another player's;
// DESIGN 8.1 G1b)
// gate: raw-function steamguard/AchievementUnlockText (.rdata string anchor; steamguard.reportAchievements hooked via kiln.gate.functions)
// kiln.steamguard: the achievement guard of the game client. Contract:
// native/core/abi/services/kiln_steamguard.h; evidence and the reverse engineering:
// native/services/steamguard/README.md.
//
// What it guards. enshrouded.exe reports an achievement to Steam through one of its own functions, the achievement
// provider's apply method (sigdb steamguard/ReportAchievements, provider vtable slot 6): it walks the queued
// achievement/stat operations and is the single place that calls ISteamUserStats::SetAchievement (interface vtable
// +0x30) and ::StoreStats (+0x48). While the guard is on, kiln.steamguard detours that function and drops the call:
// nothing the game would have reported reaches Steam. An unlocked Steam achievement cannot be taken back, so every
// doubt (the target not verified, the hook not in, another module hooked over it, a read that failed) reads as "not
// protecting".
//
// The hook goes in on the first latch or hold, never at boot: a game where nobody runs a guarded check gets no hook
// on this path. The target is resolved and verified at boot, so TargetVerified is known before anyone asks. There is
// no "off" call: a latch lasts until the game exits, a hold until its token is released; a failure is sticky.
//
// Client only: on a dedicated server there is no Steam user, the symbol is not in the server definitions, and the
// service is not registered (it logs that once).
#ifndef KILN_STEAMGUARD_HOST_TEST
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "game_functions/steamguard.g.h"
#include "kiln_api.h"
#ifndef KILN_STEAMGUARD_HOST_TEST
#include "nlohmann/json.hpp"
#include "services/kiln_hooks.h"
#endif
#include "services/kiln_steamguard.h"

// Kiln.Client's mirror (managed/services/Kiln.Client/SteamGuard.cs) has the same sizes.
static_assert(sizeof(KilnSteamGuardStatus) == 32 + KILN_STEAMGUARD_REASON_MAX);
static_assert(sizeof(KilnSteamGuardApi) == sizeof(KilnServiceHeader) + 4 * sizeof(void*));

namespace {

namespace gf = kiln::gate::functions;

// What a dropped call returns: 0, the function's own result when every operation went through (its result byte is
// the first error code, 0 when none). The game's null provider answers the same slot with 0 too. The caller stores the
// byte with the operation and the client's poll frees the operation without reading it, so no value makes the game
// retry; 0 also keeps the game off its error paths. Evidence: README.md, "What a dropped call returns".
constexpr uint64_t kDropReturn = 0;

// steamguard/ReportAchievements entry bytes, as the sigdb pattern names them (frame displacements wildcarded). The
// guard re-reads the live bytes at boot, before it installs anything, and only verifies the target when they match:
// this catches another engine that hooked the function before Kiln (its live bytes would be a jmp). After the guard
// installs its own detour these bytes are Kiln's jmp, so the check is a boot-time check; its "still holds" part is the
// foreign-over test below.
constexpr uint8_t kEntry[] = {0x40, 0x55, 0x53, 0x41, 0x55, 0x48, 0x8D, 0xAC, 0x24, 0x00, 0x00, 0xFF, 0xFF, 0x48,
                              0x81, 0xEC, 0x00, 0x00, 0x00, 0x00, 0x4C, 0x8B, 0xE9, 0x49, 0x8B, 0xD8, 0x48, 0x8B,
                              0x49, 0x70, 0x48, 0x8B, 0x01, 0xFF, 0x50, 0x08, 0x84, 0xC0, 0x75, 0x00, 0xB0, 0x18};
constexpr uint8_t kEntryMask[] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 0, 1, 1, 1, 1, 1, 0, 0, 1, 1, 1,
                                  1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0, 1, 1};

const char kUnlockTextPrefix[] = "[online] Achievement";  // steamguard/AchievementUnlockText reads back as this

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;

std::mutex g_mu;                        // install, the token list and the state booleans; never taken by the detour
std::atomic<bool> g_latched{false};     // a latch is on (until the game exits)
std::atomic<uint32_t> g_holds{0};       // live holds (mirrors g_hold_tokens.size(), read lock-free by the detour)
std::vector<uint64_t> g_hold_tokens;    // live hold tokens, under g_mu (so a replayed release is NOT_FOUND)
std::atomic<bool> g_installed{false};   // the detour is in the game's code
std::atomic<bool> g_failed{false};      // sticky: a check or the install failed
std::atomic<uint64_t> g_dropped{0};
std::atomic<uint64_t> g_passed{0};
std::atomic<uint64_t> g_next_token{1};

bool g_boot_verified = false;  // the boot check passed (symbol, live bytes, second sign)
uintptr_t g_target = 0;        // steamguard/ReportAchievements
uintptr_t g_sign = 0;          // steamguard/AchievementUnlockText (the log string)
char g_reason[KILN_STEAMGUARD_REASON_MAX] = "not asked yet";

void set_reason(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(g_reason, sizeof g_reason, fmt, ap);
    va_end(ap);
}

bool guard_active() { return g_latched.load(std::memory_order_acquire) || g_holds.load(std::memory_order_acquire) != 0; }

void logf(int32_t level, const char* fmt, ...);

// ------------------------------------------------------------------------------------------------- the backend ----
// These operations are the only contact with kiln.hooks / kiln.gate.functions and the game. The host test replaces
// them with stand-ins so the guard's logic runs with no game and no Wine.

bool bk_resolve_target(uintptr_t* out);   // steamguard.reportAchievements via kiln.gate.functions
bool bk_resolve_sign(uintptr_t* out);     // steamguard/AchievementUnlockText (.rdata string anchor)
bool bk_read(uintptr_t addr, void* dst, size_t n);  // SEH-guarded read of game memory
bool bk_install(uintptr_t target);        // subscribe steamguard.reportAchievements; false on any failure
bool bk_link_present(uintptr_t target);   // kiln.hooks still has our link on the target
bool bk_foreign_over(uintptr_t target);   // another module hooked over our detour

// ------------------------------------------------------------------------------------------------- the detour ----

void on_dropped(void* ops) {
    const uint64_t n = g_dropped.fetch_add(1, std::memory_order_relaxed) + 1;
    // Name the operation, best effort and fault-safe (bk_read reports a bad pointer instead of faulting). The batch is
    // {array ptr, count}; each operation's first u32 is the game's achievement/stat id. A read that fails just drops
    // the id from the line; the call is dropped either way.
    uintptr_t base = 0;
    uint64_t count = 0;
    uint32_t id = 0;
    bool have_id = false;
    if (ops && bk_read(reinterpret_cast<uintptr_t>(ops), &base, sizeof base) &&
        bk_read(reinterpret_cast<uintptr_t>(ops) + 8, &count, sizeof count) && base && count &&
        bk_read(base, &id, sizeof id)) {
        have_id = true;
    }
    if (have_id)
        logf(KILN_LOG_WARN, "dropped a Steam achievement/stat report (id 0x%08x, %llu in the batch) while the guard is on; total dropped %llu",
             id, static_cast<unsigned long long>(count), static_cast<unsigned long long>(n));
    else
        logf(KILN_LOG_WARN, "dropped a Steam achievement/stat report while the guard is on; total dropped %llu", static_cast<unsigned long long>(n));
}

// The target's own signature is enough integer arguments for this build (rcx provider, rdx, r8 ops, r9). When the
// guard is on the call is cancelled with kDropReturn: the real function never runs, so nothing reaches Steam. When it
// is off the call passes through and is counted.
void on_report_before(gf::steamguard::reportAchievements::BeforeEvent& ev) {
    if (guard_active()) {
        on_dropped(ev.ops);
        ev.cancel(kDropReturn);
        return;
    }
    g_passed.fetch_add(1, std::memory_order_relaxed);
}

// ------------------------------------------------------------------------------------- boot-time verification ----

// Reads the live entry bytes and compares them with the pattern's literal bytes. Returns false when they differ (the
// function was hooked before Kiln looked, or the build moved): fail closed.
bool entry_bytes_ok(uintptr_t target) {
    uint8_t live[sizeof kEntry];
    if (!bk_read(target, live, sizeof live)) return false;
    for (size_t i = 0; i < sizeof kEntry; ++i)
        if (kEntryMask[i] && live[i] != kEntry[i]) return false;
    return true;
}

// Reads the string steamguard/AchievementUnlockText and checks it is the achievement log text: the independent sign
// that this is the function that reports achievements. Re-checkable at any time (the string does not move when the
// detour goes in).
bool second_sign_ok(uintptr_t sign) {
    char buf[sizeof kUnlockTextPrefix];
    if (!bk_read(sign, buf, sizeof buf - 1)) return false;
    buf[sizeof buf - 1] = 0;
    return std::strcmp(buf, kUnlockTextPrefix) == 0;
}

// Runs once, before any install, while the target still holds the game's own bytes.
void verify_at_boot() {
    if (!bk_resolve_target(&g_target) || g_target == 0) {
        set_reason("steamguard.reportAchievements did not resolve on this build");
        g_failed.store(true, std::memory_order_release);
        return;
    }
    if (!bk_resolve_sign(&g_sign) || g_sign == 0) {
        set_reason("the achievement log text (the second sign) did not resolve");
        g_failed.store(true, std::memory_order_release);
        return;
    }
    if (!entry_bytes_ok(g_target)) {
        set_reason("the target's live bytes differ from the signature (hooked before Kiln, or the build moved)");
        g_failed.store(true, std::memory_order_release);
        return;
    }
    if (!second_sign_ok(g_sign)) {
        set_reason("the second sign (the achievement log text) did not read back");
        g_failed.store(true, std::memory_order_release);
        return;
    }
    g_boot_verified = true;
    set_reason("target verified; the hook goes in on the first latch or hold");
}

// True when the target is verified now: the boot check passed, nothing has failed, and the second sign still reads.
bool target_verified_now() {
    if (!g_boot_verified || g_failed.load(std::memory_order_acquire)) return false;
    return second_sign_ok(g_sign);
}

// True when the guard's hook is in, kiln.hooks reports its link on the target, and no foreign hook is there. Called
// under g_mu. A link that disappears or a foreign hook that appears after the install fails the guard for good.
bool hook_installed_now() {
    if (!g_installed.load(std::memory_order_acquire) || g_failed.load(std::memory_order_acquire)) return false;
    if (bk_foreign_over(g_target)) {
        set_reason("another module hooked the achievement report after the guard went in: not protecting");
        g_failed.store(true, std::memory_order_release);
        logf(KILN_LOG_WARN, "%s", g_reason);
        return false;
    }
    if (!bk_link_present(g_target)) {
        set_reason("kiln.hooks no longer reports the guard's link on the target: not protecting");
        g_failed.store(true, std::memory_order_release);
        logf(KILN_LOG_WARN, "%s", g_reason);
        return false;
    }
    return true;
}

// Under g_mu. Puts the detour in once; records why on failure. Returns true when the hook is in and protecting is
// still possible.
bool ensure_installed() {
    if (g_failed.load(std::memory_order_acquire)) return false;
    if (!target_verified_now()) {
        set_reason("the target is not verified: not protecting");
        g_failed.store(true, std::memory_order_release);
        return false;
    }
    if (!g_installed.load(std::memory_order_acquire)) {
        if (!bk_install(g_target)) {
            set_reason("kiln.hooks could not install the guard's detour: not protecting");
            g_failed.store(true, std::memory_order_release);
            return false;
        }
        g_installed.store(true, std::memory_order_release);
    }
    if (bk_foreign_over(g_target)) {
        set_reason("another module hooked over the guard's detour: not protecting");
        g_failed.store(true, std::memory_order_release);
        return false;
    }
    if (!bk_link_present(g_target)) {
        set_reason("kiln.hooks does not report the guard's link in place: not protecting");
        g_failed.store(true, std::memory_order_release);
        return false;
    }
    return true;
}

bool protecting_now() {
    return target_verified_now() && hook_installed_now() && guard_active();
}

// --------------------------------------------------------------------------------------------------- the table ----

KilnResult KILN_CALL t_status(KilnSteamGuardStatus* out) {
    if (!out) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t size = out->size;
    if (size < offsetof(KilnSteamGuardStatus, holds)) return KILN_ERR_INVALID_ARGUMENT;  // must cover flags
    std::lock_guard lk(g_mu);
    const bool verified = target_verified_now();
    const bool installed = hook_installed_now();
    const bool active = guard_active();
    uint32_t flags = 0;
    if (verified) flags |= KILN_STEAMGUARD_TARGET_VERIFIED;
    if (installed) flags |= KILN_STEAMGUARD_HOOK_INSTALLED;
    if (active) flags |= KILN_STEAMGUARD_ACTIVE;
    if (g_latched.load(std::memory_order_acquire)) flags |= KILN_STEAMGUARD_LATCHED;
    if (g_failed.load(std::memory_order_acquire)) flags |= KILN_STEAMGUARD_FAILED;
    // Fill only as far as `size` allows; a reader that passed a smaller struct gets just the first fields.
    auto fill = [&](size_t field_end, auto writer) {
        if (size >= field_end) writer();
    };
    out->size = size;
    fill(offsetof(KilnSteamGuardStatus, holds), [&] { out->flags = flags; });
    fill(offsetof(KilnSteamGuardStatus, reserved), [&] { out->holds = g_holds.load(std::memory_order_acquire); });
    fill(offsetof(KilnSteamGuardStatus, dropped), [&] { out->reserved = 0; });
    fill(offsetof(KilnSteamGuardStatus, passed), [&] { out->dropped = g_dropped.load(std::memory_order_relaxed); });
    fill(offsetof(KilnSteamGuardStatus, reason), [&] { out->passed = g_passed.load(std::memory_order_relaxed); });
    if (size >= sizeof(KilnSteamGuardStatus)) {
        std::snprintf(out->reason, sizeof out->reason, "%s", g_reason);
    }
    return KILN_OK;
}

KilnResult KILN_CALL t_latch(KilnStr reason) {
    if (reason.ptr == nullptr || reason.len == 0) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lk(g_mu);
    logf(KILN_LOG_INFO, "latch requested: %.*s", static_cast<int>(reason.len), reason.ptr);
    g_latched.store(true, std::memory_order_release);  // the intent is latched before the install so a racing status reads it
    if (!ensure_installed()) {
        return KILN_ERR_UNAVAILABLE;
    }
    return protecting_now() ? KILN_OK : KILN_ERR_UNAVAILABLE;
}

KilnResult KILN_CALL t_hold(KilnStr reason, uint64_t* out_token) {
    if (out_token) *out_token = 0;
    if (reason.ptr == nullptr || reason.len == 0 || out_token == nullptr) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lk(g_mu);
    logf(KILN_LOG_INFO, "hold requested: %.*s", static_cast<int>(reason.len), reason.ptr);
    const uint64_t token = g_next_token.fetch_add(1, std::memory_order_relaxed);
    g_hold_tokens.push_back(token);
    g_holds.store(static_cast<uint32_t>(g_hold_tokens.size()), std::memory_order_release);  // on before the install
    if (!ensure_installed() || !protecting_now()) {
        g_hold_tokens.pop_back();  // could not protect: nothing is held
        g_holds.store(static_cast<uint32_t>(g_hold_tokens.size()), std::memory_order_release);
        return KILN_ERR_UNAVAILABLE;
    }
    *out_token = token;
    return KILN_OK;
}

KilnResult KILN_CALL t_release(uint64_t token) {
    std::lock_guard lk(g_mu);
    // Each live token is released once. A token never issued, or already released, is NOT_FOUND: a replayed release
    // cannot drop the count twice and so cannot switch the guard off under another holder.
    const auto it = std::find(g_hold_tokens.begin(), g_hold_tokens.end(), token);
    if (it == g_hold_tokens.end()) return KILN_ERR_NOT_FOUND;
    g_hold_tokens.erase(it);
    g_holds.store(static_cast<uint32_t>(g_hold_tokens.size()), std::memory_order_release);
    return KILN_OK;
}

const KilnSteamGuardApi kTable = {{sizeof(KilnSteamGuardApi), KILN_STEAMGUARD_VERSION}, &t_status, &t_latch, &t_hold,
                                  &t_release};

// =============================================================================================== real backend ====
#ifndef KILN_STEAMGUARD_HOST_TEST

const KilnHooksApi* g_hooks = nullptr;
KilnHandle g_sub_handle = 0;  // process lifetime; never unsubscribed (the guard has no "off")

void logf(int32_t level, const char* fmt, ...) {
    char buf[320];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (n >= static_cast<int>(sizeof buf)) n = sizeof buf - 1;
    std::string line = "steamguard: ";
    line.append(buf, static_cast<size_t>(n));
    g_api->log(g_owner, level, KilnStr{line.data(), line.size()});
}

bool bk_resolve_target(uintptr_t* out) {
    *out = gf::steamguard::reportAchievements::address();
    return *out != 0;
}

bool bk_resolve_sign(uintptr_t* out) {
    static constexpr const char kSign[] = "steamguard/AchievementUnlockText";
    return g_api->symbol(KilnStr{kSign, sizeof(kSign) - 1}, out) == KILN_OK && *out != 0;
}

bool bk_read(uintptr_t addr, void* dst, size_t n) {
    return g_hooks && g_hooks->read(addr, dst, n) == KILN_OK;
}

// kiln.gate.functions labels the physical kiln.hooks link with the canonical gameFunctions id.
constexpr const char* kLinkLabel = gf::steamguard::reportAchievements::kId;
constexpr int32_t kGuardPriority = 1000000;
constexpr size_t kJumpBytes = 16;     // covers safetyhook's 5-byte rel32 jmp and its 14-byte absolute form
uint8_t g_after_install[kJumpBytes];  // the target's bytes right after our detour went in (Kiln's own jump)

bool bk_install(uintptr_t target) {
    if (!g_hooks || !gf::bound()) return false;
    auto sub = gf::steamguard::reportAchievements::before(g_owner, &on_report_before, kGuardPriority, 0, kLinkLabel);
    if (!sub) {
        logf(KILN_LOG_WARN, "subscribe %s failed (%d)", kLinkLabel, sub.status());
        return false;
    }
    if (!bk_read(target, g_after_install, sizeof g_after_install)) {
        logf(KILN_LOG_WARN, "the target could not be read after the install");
        return false;
    }
    g_sub_handle = sub.detach();
    logf(KILN_LOG_INFO, "detour on %s at 0x%llx", kLinkLabel, static_cast<unsigned long long>(target));
    return true;
}

// What kiln.hooks' map says about the target. Every read failure is "not confirmed": fail closed.
struct MapVerdict {
    bool read = false;     // the map was read and parsed, and has the target
    bool link = false;     // a live link with our label is on the target
    bool foreign = false;  // foreignBefore or foreignOver is set
};

// The map is rebuilt on each map_json call, so it is read at most every 500 ms (status reads may come every frame
// from a HUD). Only a positive verdict is reused; a negative one makes the guard fail for good (sticky).
MapVerdict map_verdict(uintptr_t target) {
    static std::mutex mu;
    static MapVerdict cached;
    static ULONGLONG cached_at = 0;
    std::lock_guard lk(mu);
    const ULONGLONG now = GetTickCount64();
    if (cached.read && cached.link && !cached.foreign && now - cached_at < 500) return cached;
    MapVerdict v;
    if (!g_hooks || !g_hooks->map_json || !g_hooks->image_base) return v;
    size_t len = 0;
    g_hooks->map_json(nullptr, 0, &len);
    if (len == 0) return v;
    std::string text(len + 1, '\0');
    size_t got = 0;
    if (g_hooks->map_json(text.data(), text.size(), &got) != KILN_OK) return v;
    text.resize(got);
    const uintptr_t base = g_hooks->image_base();
    if (base == 0 || target < base) return v;
    char want[24];
    std::snprintf(want, sizeof want, "0x%llx", static_cast<unsigned long long>(target - base));
    try {
        const auto doc = nlohmann::json::parse(text, nullptr, false);
        if (!doc.is_object() || !doc.contains("targets") || !doc["targets"].is_array()) return v;
        for (const auto& t : doc["targets"]) {
            if (!t.is_object() || t.value("rva", std::string()) != want) continue;
            v.read = true;
            if (t.contains("links") && t["links"].is_array())
                for (const auto& l : t["links"])
                    if (l.is_object() && l.value("label", std::string()) == kLinkLabel) v.link = true;
            const bool before = t.contains("foreignBefore") && !t["foreignBefore"].is_null();
            const bool over = t.contains("foreignOver") && !t["foreignOver"].is_null();
            v.foreign = before || over;
            break;
        }
    } catch (...) {
        return MapVerdict{};
    }
    cached = v;
    cached_at = now;
    return v;
}

// kiln.hooks reports our link on the target, kiln.gate.functions still has an active subscriber on
// steamguard.reportAchievements, and the target still begins with the jump our install left there.
bool bk_link_present(uintptr_t target) {
    if (!g_sub_handle) return false;
    const KilnGateFunctionsApi* api = gf::bound();
    KilnGameFuncInfo fi{};
    fi.size = sizeof fi;
    if (!api || !api->info || api->info(gf::steamguard::reportAchievements::kStableId, &fi) != KILN_OK ||
        fi.state != KILN_GF_STATE_HOOKED || fi.subscriber_count == 0) {
        return false;
    }
    uint8_t live[kJumpBytes];
    if (!bk_read(target, live, sizeof live) || std::memcmp(live, g_after_install, sizeof live) != 0) return false;
    const MapVerdict v = map_verdict(target);
    return v.read && v.link;
}

// Another module's hook on the target: the map reports one (before or over Kiln's detour), or someone rewrote the
// jump our install left (seen at once, before the core's own check catches up).
bool bk_foreign_over(uintptr_t target) {
    uint8_t live[kJumpBytes];
    if (g_installed.load(std::memory_order_acquire) &&
        (!bk_read(target, live, sizeof live) || std::memcmp(live, g_after_install, sizeof live) != 0))
        return true;
    const MapVerdict v = map_verdict(target);
    return v.read && v.foreign;
}

bool switched_off() {
    char v[8];
    const DWORD n = GetEnvironmentVariableA("KILN_STEAMGUARD", v, sizeof v);
    return n > 0 && n < sizeof v && std::strcmp(v, "off") == 0;
}

// =============================================================================================== test backend ====
#else

// The host test drives the guard through the real kiln.gate.functions core with these stand-ins for memory reads and
// hook-map checks, so boot verification, before-phase cancellation and every refusal path run with no game and no Wine.
int g_test_installs = 0;
bool g_test_install_ok = true;
bool g_test_link_present = true;
bool g_test_foreign_over = false;
uintptr_t g_test_target_addr = 0;
uintptr_t g_test_sign_addr = 0;
KilnHandle g_test_sub = 0;

void logf(int32_t level, const char* fmt, ...) {
    char buf[320];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    std::printf("[log %d] steamguard: %s\n", level, buf);
}

bool bk_resolve_target(uintptr_t* out) {
    *out = gf::steamguard::reportAchievements::address();
    return *out != 0;
}

bool bk_resolve_sign(uintptr_t* out) {
    *out = g_test_sign_addr;
    return *out != 0;
}

bool bk_read(uintptr_t addr, void* dst, size_t n) {
    if (addr == 0) return false;
    std::memcpy(dst, reinterpret_cast<const void*>(addr), n);
    return true;
}

bool bk_install(uintptr_t) {
    if (!g_test_install_ok) return false;
    auto sub = gf::steamguard::reportAchievements::before(g_owner, &on_report_before, 1000000, 0,
                                                          gf::steamguard::reportAchievements::kId);
    if (!sub) return false;
    g_test_sub = sub.detach();
    ++g_test_installs;
    return true;
}

bool bk_link_present(uintptr_t) {
    if (!g_test_link_present || !g_test_sub) return false;
    const KilnGateFunctionsApi* api = gf::bound();
    KilnGameFuncInfo fi{};
    fi.size = sizeof fi;
    return api && api->info && api->info(gf::steamguard::reportAchievements::kStableId, &fi) == KILN_OK &&
           fi.state == KILN_GF_STATE_HOOKED && fi.subscriber_count > 0;
}
bool bk_foreign_over(uintptr_t) { return g_test_foreign_over; }

// Drop every piece of state between test cases.
void test_reset() {
    g_latched.store(false);
    g_holds.store(0);
    g_hold_tokens.clear();
    g_installed.store(false);
    g_failed.store(false);
    g_dropped.store(0);
    g_passed.store(0);
    g_next_token.store(1);
    g_boot_verified = false;
    g_target = 0;
    g_sign = 0;
    std::snprintf(g_reason, sizeof g_reason, "not asked yet");
    g_test_installs = 0;
    g_test_install_ok = true;
    g_test_link_present = true;
    g_test_foreign_over = false;
    g_test_sub = 0;
}

#endif  // !KILN_STEAMGUARD_HOST_TEST

}  // namespace

#ifndef KILN_STEAMGUARD_HOST_TEST
// kiln-core reads this when kiln_plugin_main answers unavailable (since 0.2.0-dev.32.17; api.cpp dll_manifest, caps.cpp
// parse_manifest): the sides this DLL serves and every table it publishes, so that on a side it does not serve their rows
// say wrong-side instead of service-missing. Keep "services" in step with the register_service calls below
// (native/core/tests/test-caps.sh checks it).
extern "C" KILN_EXPORT const char* KILN_CALL kiln_service_manifest(void) {
    return "{\"format\":1,\"sides\":[\"client\"],\"services\":[\"" KILN_STEAMGUARD_SERVICE "\"]}";
}

extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_plugin_main(const KilnApi* api, KilnOwner owner, KilnPluginInfo* info) {
    if (api->abi_version != KILN_ABI_VERSION || api->size < offsetof(KilnApi, side) + sizeof(void*)) return KILN_ERR_UNAVAILABLE;
    g_api = api;
    g_owner = owner;
    info->id = KilnStr{KILN_STEAMGUARD_SERVICE, sizeof(KILN_STEAMGUARD_SERVICE) - 1};
    info->version = KilnStr{"1", 1};
    if (api->side() != KILN_SIDE_CLIENT) {
        logf(KILN_LOG_INFO, "no Steam user on a dedicated server: the achievement guard is not needed here");
        return KILN_ERR_UNAVAILABLE;
    }
    if (switched_off()) {
        logf(KILN_LOG_INFO, "off by KILN_STEAMGUARD=off: the achievement guard will report not available");
        return KILN_ERR_UNAVAILABLE;
    }
    g_hooks = static_cast<const KilnHooksApi*>(
        api->service(KilnStr{KILN_HOOKS_SERVICE, sizeof(KILN_HOOKS_SERVICE) - 1}, 2));
    gf::bind_from(api);
    if (!g_hooks || g_hooks->header.version < 2 || !gf::bound()) {
        set_reason("kiln.hooks v2 or kiln.gate.functions is not available: the guard cannot hook the achievement report");
        g_failed.store(true, std::memory_order_release);
        logf(KILN_LOG_WARN, "%s", g_reason);
        return api->register_service(owner, KilnStr{KILN_STEAMGUARD_SERVICE, sizeof(KILN_STEAMGUARD_SERVICE) - 1}, &kTable);
    }
    verify_at_boot();
    logf(g_boot_verified ? KILN_LOG_INFO : KILN_LOG_WARN, "%s", g_reason);
    return api->register_service(owner, KilnStr{KILN_STEAMGUARD_SERVICE, sizeof(KILN_STEAMGUARD_SERVICE) - 1}, &kTable);
}
#endif  // !KILN_STEAMGUARD_HOST_TEST
