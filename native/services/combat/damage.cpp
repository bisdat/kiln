// SPDX-License-Identifier: MIT
// gate: binder creatureState (kiln.combat.damage, 0.2.0-dev.32.9: six mid links inside the game's applyDamage only read; the decided amount and crit flag go into the step's pending hits in kiln.combat's conclusion hook, behaviour hooks D7, decided by Kiln.Combat's handlers, not game data a mod writes)
// kiln.combat.damage (native/core/abi/services/kiln_combat_damage.h; Kiln.Combat's Combat.OnDamageCalculated): the end of
// the game's damage computation (kiln#174). Published by kiln-combat.dll next to kiln.combat.
//
// sigdb feature combat.damage_calc (sigdb/symbols/server.d/combat-damage.json) gives applyDamage's four frame-read sites, its two allocation handoffs, and the
// frame slots they read; damage_core.h is what they do (host-tested): they read each call's parts into the stash. The
// dispatcher runs in kiln.combat's conclusion hook (land_step, below): once per hit that lands, never for the repeats a
// zone spell computes several times a step. The links go in through kiln.gate.functions the first time a dispatcher is
// set (checked: no game thread inside the bytes they replace), never before, and stay for the process; with no
// dispatcher each one returns at once.
#include <windows.h>

#include <array>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include "damage_core.h"
#include "game_functions/combat.g.h"
#include "kiln_api.h"
#include "kiln_game_enum.hpp"
#include "services/kiln_caps.h"
#include "services/kiln_combat_damage.h"
#include "services/kiln_abilities.h"
#include "services/kiln_spawn.h"

namespace kc::damage {
void boot(const KilnApi* api, KilnOwner owner, bool hits, bool (*pending_index)(uintptr_t record, uint32_t* index));
Landings land_step(uint8_t* data, uint64_t count, const HitLayout& layout, bool (*already_hit)(void* user, uint32_t impact, uint32_t target),
               void* user);
}  // namespace kc::damage

namespace {
using namespace kc::damage;
namespace gf = kiln::gate::functions;

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
Layout g_L;
uintptr_t g_raw = 0, g_hit = 0, g_target = 0, g_final = 0;
bool (*g_pending_index)(uintptr_t record, uint32_t* index) = nullptr;
bool g_available = false;
std::atomic<bool> g_installed{false};
std::atomic<bool> g_capture{false};
std::unordered_map<uint64_t, std::array<float, kTypes>> g_event_parts;  // tick only
std::atomic<const Dispatch*> g_dispatch{nullptr};
// kiln.spawn's owner_items (since 0.2.0-dev.32.37): looked up on the tick thread when a dispatcher is set, read by the
// conclusion's worker; null without kiln.spawn or with one older than owner_items (the hits' weapon is then 0)
std::atomic<KilnResult(KILN_CALL*)(KilnEntity, uint32_t*, uint32_t*)> g_owner_items{nullptr};

// kiln.abilities' impact_self (since 0.2.0-dev.32.37): the entity a hit's impact instance runs on, read at the applyDamage
// site on the impact's own job thread (the instance is alive there); null without it (only the record's source is asked)
std::atomic<KilnResult(KILN_CALL*)(uint32_t, KilnEntity*)> g_impact_self{nullptr};

bool items_of(uint32_t entity, uint32_t* weapon, uint32_t* ammunition) {
    const auto fn = g_owner_items.load(std::memory_order_acquire);
    return fn && fn(entity, weapon, ammunition) == KILN_OK;
}

Counters g_c;
Stash g_stash;
std::atomic<uint32_t> g_bit_blocked{0}, g_bit_crit{0}, g_bit_immune{0}, g_bit_backstab{0}, g_bit_visceral{0};  // keen::ecs::HitEventFlags, from kiln.types
std::mutex g_mu;          // installation, the detail text
std::string g_detail;     // why available / installed is 0
thread_local Stage t_stage;
thread_local KilnDamageHit t_pending;
thread_local uintptr_t t_pending_frame = 0;

constexpr char kRow[] = "combat.damage_calc";

void logf(int32_t level, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (static_cast<size_t>(n) >= sizeof buf) n = sizeof buf - 1;
    g_api->log(g_owner, level, KilnStr{buf, static_cast<size_t>(n)});
}
#define LOGW(...) logf(KILN_LOG_WARN, "damage: " __VA_ARGS__)
#define LOGI(...) logf(KILN_LOG_INFO, "damage: " __VA_ARGS__)

// The dispatcher under SEH (no C++ object with a destructor in this frame, as __try requires).
LARGE_INTEGER g_freq{};
bool guarded(KilnDamageFn fn, KilnDamageHit* hit, void* user, uint64_t* elapsed_ns) {
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    bool ok = true;
    __try {
        fn(hit, user);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    QueryPerformanceCounter(&b);
    *elapsed_ns = g_freq.QuadPart ? static_cast<uint64_t>((b.QuadPart - a.QuadPart) * 1000000000.0 / g_freq.QuadPart) : 0;
    return ok;
}

// ---- the mid taps (the game's Impact thread; read-only via kiln.gate.functions) ----
bool active() { return g_capture.load(std::memory_order_acquire) || g_dispatch.load(std::memory_order_acquire); }

void on_tap_raw(const gf::combat::applyDamage::tap_damageRaw::Event& ev) {
    t_pending_frame = 0;
    if (!active()) return;
    KilnRegisters r{};
    r.rax = static_cast<uintptr_t>(static_cast<uint32_t>(ev.rawSum));
    r.rbp = reinterpret_cast<uintptr_t>(ev.frameBase);
    on_raw(t_stage, r, g_L);
}

void on_tap_hit(const gf::combat::applyDamage::tap_damageHit::Event& ev) {
    if (!active()) return;
    KilnRegisters r{};
    r.rax = static_cast<uintptr_t>(static_cast<uint32_t>(ev.hitSum));
    r.rbp = reinterpret_cast<uintptr_t>(ev.frameBase);
    std::memcpy(r.xmm11.bytes, &ev.critChance, sizeof(float));
    std::memcpy(r.xmm13.bytes, &ev.critFactor, sizeof(float));
    std::memcpy(r.xmm14.bytes, &ev.weaponScale, sizeof(float));
    std::memcpy(r.xmm15.bytes, &ev.statScale, sizeof(float));
    on_hit(t_stage, r, g_L);
}

void on_tap_target(const gf::combat::applyDamage::tap_damageTarget::Event& ev) {
    if (!active()) return;
    KilnRegisters r{};
    r.rbp = reinterpret_cast<uintptr_t>(ev.frameBase);
    on_target(t_stage, r, g_L);
}

void on_tap_final(const gf::combat::applyDamage::tap_damageFinal::Event& ev) {
    if (!active()) {
        t_stage.seen = 0;
        return;
    }
    KilnRegisters r{};
    r.rax = static_cast<uintptr_t>(static_cast<uint32_t>(ev.finalSum));
    r.rbp = reinterpret_cast<uintptr_t>(ev.frameBase);
    r.rsp = reinterpret_cast<uintptr_t>(ev.stackPtr);
    r.r12 = static_cast<uintptr_t>(ev.attacker);
    r.r15 = static_cast<uintptr_t>(ev.target);
    r.rsi = static_cast<uintptr_t>(ev.attackCategory);
    KilnDamageHit h;
    if (on_final(t_stage, r, g_L, &h)) {
        // the part's source: the entity the hit's impact runs on (land() asks it for the items when the record's source,
        // the attacker itself for a player's swing or shot, has none)
        h.source = 0;
        if (const auto self = g_impact_self.load(std::memory_order_acquire); self && h.impact_id) {
            KilnEntity e = 0;
            if (self(h.impact_id, &e) == KILN_OK) h.source = e;
        }
        t_pending = h;
        t_pending_frame = r.rbp;
        g_c.computed.fetch_add(1, std::memory_order_relaxed);
    }
}

void on_tap_queued(void* hit_record, void* frame_base) {
    const uintptr_t frame = reinterpret_cast<uintptr_t>(frame_base);
    if (t_pending_frame != frame) return;
    t_pending_frame = 0;
    uint32_t index = 0;
    if (active() && g_pending_index && g_pending_index(reinterpret_cast<uintptr_t>(hit_record), &index)) {
        t_pending.reserved0 = index;
        g_stash.put(t_pending);
    }
}

// ---- installation (tick thread, under g_mu) ----
bool install_links() {
    if (g_installed.load()) return true;
    // the last site first: a call that passes a link installed before the others finds no stage and is not dispatched
    namespace ad = gf::combat::applyDamage;
    auto fail_tap = [&](const char* label, KilnResult rc) {
        if (rc == KILN_HOOKS_ERR_UNCHECKED) {
            LOGW("tap %s failed: a thread could not be checked (status %d)", label, static_cast<int>(rc));
        } else {
            LOGW("tap %s failed (status %d)", label, static_cast<int>(rc));
        }
        g_detail = "a mid link inside applyDamage could not be installed (kiln.log)";
        return false;
    };
    gf::Subscription s_queued_fallback = ad::tap_damageQueuedFallback::observe(
        g_owner, [](const ad::tap_damageQueuedFallback::Event& ev) { on_tap_queued(ev.hitRecord, ev.frameBase); }, 0,
        KILN_GF_SUB_CHECKED);
    if (!s_queued_fallback) return fail_tap("combat/DamageQueuedFallback", s_queued_fallback.status());

    gf::Subscription s_queued = ad::tap_damageQueued::observe(
        g_owner, [](const ad::tap_damageQueued::Event& ev) { on_tap_queued(ev.hitRecord, ev.frameBase); }, 0,
        KILN_GF_SUB_CHECKED);
    if (!s_queued) return fail_tap("combat/DamageQueued", s_queued.status());

    gf::Subscription s_final = ad::tap_damageFinal::observe(
        g_owner, [](const ad::tap_damageFinal::Event& ev) { on_tap_final(ev); }, 0, KILN_GF_SUB_CHECKED);
    if (!s_final) return fail_tap("combat/DamageFinal", s_final.status());

    gf::Subscription s_target = ad::tap_damageTarget::observe(
        g_owner, [](const ad::tap_damageTarget::Event& ev) { on_tap_target(ev); }, 0, KILN_GF_SUB_CHECKED);
    if (!s_target) return fail_tap("combat/DamageTarget", s_target.status());

    gf::Subscription s_hit = ad::tap_damageHit::observe(
        g_owner, [](const ad::tap_damageHit::Event& ev) { on_tap_hit(ev); }, 0, KILN_GF_SUB_CHECKED);
    if (!s_hit) return fail_tap("combat/DamageHit", s_hit.status());

    gf::Subscription s_raw = ad::tap_damageRaw::observe(
        g_owner, [](const ad::tap_damageRaw::Event& ev) { on_tap_raw(ev); }, 0, KILN_GF_SUB_CHECKED);
    if (!s_raw) return fail_tap("combat/DamageRaw", s_raw.status());

    // Keep live for process lifetime (revoked on owner retirement; avoids calling into kiln-core during DLL_PROCESS_DETACH).
    (void)s_queued_fallback.detach();
    (void)s_queued.detach();
    (void)s_final.detach();
    (void)s_target.detach();
    (void)s_hit.detach();
    (void)s_raw.detach();
    g_detail.clear();
    g_installed.store(true);
    LOGI("links in: applyDamage raw %p, hit %p, target %p, final %p", reinterpret_cast<void*>(g_raw),
         reinterpret_cast<void*>(g_hit), reinterpret_cast<void*>(g_target), reinterpret_cast<void*>(g_final));
    return true;
}

bool prepare() {
    if (!g_bit_crit.load()) {  // the record's flag bits by name from the build's reflection (kiln.types loads late)
        const KilnTypesApi* t = kiln::game_enum::types(g_api);
        const uint64_t blocked = kiln::game_enum::bit(t, "keen::ecs::HitEventFlags", "WasBlocked");
        const uint64_t crit = kiln::game_enum::bit(t, "keen::ecs::HitEventFlags", "WasCrit");
        const uint64_t immune = kiln::game_enum::bit(t, "keen::ecs::HitEventFlags", "WasImmune");
        if (!crit || !blocked || !immune) {
            g_detail = t ? "keen::ecs::HitEventFlags has no WasCrit / WasBlocked / WasImmune on this build (kiln.types)"
                         : "kiln.types is not loaded: the hit record's flag bits are read from the build's reflection";
            return false;
        }
        g_bit_blocked.store(static_cast<uint32_t>(blocked)), g_bit_immune.store(static_cast<uint32_t>(immune));
        g_bit_crit.store(static_cast<uint32_t>(crit));
        // informative only: a build without them reports no backstab / visceral flag
        g_bit_backstab.store(static_cast<uint32_t>(kiln::game_enum::bit(t, "keen::ecs::HitEventFlags", "WasBackstab")));
        g_bit_visceral.store(static_cast<uint32_t>(kiln::game_enum::bit(t, "keen::ecs::HitEventFlags", "WasVisceral")));
        LOGI("hit flags from kiln.types: WasCrit 0x%llx, WasBlocked 0x%llx, WasImmune 0x%llx", static_cast<unsigned long long>(crit),
             static_cast<unsigned long long>(blocked), static_cast<unsigned long long>(immune));
    }
    if (!install_links()) return false;
    return true;
}

// ---- the table ----
void bind_spawn_items() {
    if (g_owner_items.load(std::memory_order_acquire)) return;
    const auto* sp = static_cast<const KilnSpawnApi*>(g_api->service(KilnStr{KILN_SPAWN_SERVICE, std::strlen(KILN_SPAWN_SERVICE)}, 1));
    if (sp && sp->header.size >= offsetof(KilnSpawnApi, owner_items) + sizeof(void*) && sp->owner_items)
        g_owner_items.store(sp->owner_items, std::memory_order_release);
    else
        LOGI("kiln.spawn has no owner_items here: the hits' weapon and ammunition read 0");
    if (g_impact_self.load(std::memory_order_acquire)) return;
    const auto* ab = static_cast<const KilnAbilitiesApi*>(g_api->service(KilnStr{KILN_ABILITIES_SERVICE, std::strlen(KILN_ABILITIES_SERVICE)}, 1));
    if (ab && ab->header.size >= offsetof(KilnAbilitiesApi, impact_self) + sizeof(void*) && ab->impact_self)
        g_impact_self.store(ab->impact_self, std::memory_order_release);
    else
        LOGI("kiln.abilities has no impact_self here: a hit whose record names the attacker itself (a player's swing or shot) reads weapon 0");
}

KilnResult KILN_CALL t_set_dispatcher(KilnDamageFn fn, void* user) {
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    if (!g_available) return KILN_ERR_UNAVAILABLE;
    if (!fn) {
        g_dispatch.store(nullptr, std::memory_order_release);
        return KILN_OK;
    }
    std::lock_guard lock(g_mu);
    if (!prepare()) return KILN_ERR_UNAVAILABLE;
    bind_spawn_items();
    // kept for the process: a call in flight may still read the one it loaded (dispatchers change a handful of times)
    g_dispatch.store(new Dispatch{fn, user}, std::memory_order_release);
    return KILN_OK;
}

KilnResult KILN_CALL t_status(KilnDamageStatus* out) {
    if (!out || out->size < sizeof(KilnDamageStatus)) return KILN_ERR_INVALID_ARGUMENT;
    *out = KilnDamageStatus{};
    out->size = sizeof *out;
    out->available = g_available;
    out->installed = g_installed.load();
    out->dispatcher = g_dispatch.load() != nullptr;
    out->computed = g_c.computed.load(), out->dispatched = g_c.dispatched.load();
    out->repeats = g_c.repeats.load(), out->unmatched = g_c.unmatched.load();
    out->amount_changed = g_c.amount_changed.load(), out->crit_changed = g_c.crit_changed.load();
    out->partial = g_c.partial.load(), out->faults = g_c.faults.load(), out->slow = g_c.slow.load();
    std::lock_guard lock(g_mu);
    std::snprintf(out->detail, sizeof out->detail, "%s", g_detail.c_str());
    return KILN_OK;
}

KilnResult KILN_CALL t_event_parts(uint64_t id, float* out, uint32_t count) {
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    if (!out || count < kTypes) return KILN_ERR_INVALID_ARGUMENT;
    auto it = g_event_parts.find(id);
    if (it == g_event_parts.end()) return KILN_ERR_NOT_FOUND;
    std::memcpy(out, it->second.data(), kTypes * sizeof(float));
    return KILN_OK;
}

const KilnCombatDamageApi kTable = {{sizeof(KilnCombatDamageApi), KILN_COMBAT_DAMAGE_VERSION}, &t_set_dispatcher, &t_status, &t_event_parts};

bool cst(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }

bool tap_resolved(const KilnGateFunctionsApi* gf_api, uint32_t tap_index, uintptr_t* out_addr) {
    if (!gf_api || !gf_api->tap_info) return false;
    KilnGameFuncTapInfo ti{};
    ti.size = sizeof ti;
    if (gf_api->tap_info(gf::combat::applyDamage::kStableId, tap_index, &ti) != KILN_OK) return false;
    if ((ti.state != KILN_GF_STATE_RESOLVED && ti.state != KILN_GF_STATE_HOOKED) || ti.address == 0) return false;
    if (out_addr) *out_addr = ti.address;
    return true;
}

// The captures as signed displacements; the two vectors and the stack bytes must be distinct slots (sigdb's votes check
// the values themselves).
bool resolve() {
    if (!g_api->feature(KilnStr{kRow, sizeof kRow - 1})) {
        g_detail = "sigdb combat.damage_calc did not resolve on this build (applyDamage's sites or frame slots)";
        return false;
    }
    int64_t v[12] = {};
    static const char* const kNames[12] = {"combat/dmg.vec_a", "combat/dmg.vec_b", "combat/dmg.raw", "combat/dmg.attack_mod",
                                           "combat/dmg.attack_mod_off", "combat/dmg.healing", "combat/dmg.ctx", "combat/dmg.crit",
                                           "combat/dmg.immune", "combat/dmg.ctx_impact", "combat/dmg.ctx_program", "combat/dmg.player_limit"};
    for (int i = 0; i < 12; ++i)
        if (!cst(kNames[i], &v[i])) {
            g_detail = std::string("sigdb constant ") + kNames[i] + " is missing";
            return false;
        }
    g_L.vec_a = disp8(v[0]), g_L.vec_b = static_cast<int32_t>(v[1]), g_L.raw = disp8(v[2]);
    g_L.attack_mod = disp8(v[3]), g_L.attack_mod_off = disp8(v[4]), g_L.healing = static_cast<int32_t>(v[5]);
    g_L.ctx = static_cast<int32_t>(v[6]), g_L.crit = disp8(v[7]), g_L.immune = disp8(v[8]);
    g_L.ctx_impact = disp8(v[9]), g_L.ctx_program = disp8(v[10]);
    g_L.player_limit = static_cast<uint32_t>(v[11]);
    if (g_L.vec_a == g_L.vec_b || g_L.crit < 0 || g_L.immune < 0 || g_L.crit == g_L.immune || g_L.ctx_impact < 0 ||
        g_L.ctx_program < 0 || v[11] < 0 || v[11] >= UINT32_MAX) {
        g_detail = "applyDamage's frame slots on this build are not the layout kiln.combat.damage reads";
        return false;
    }
    namespace ad = gf::combat::applyDamage;
    const KilnGateFunctionsApi* gf_api = gf::bound();
    if (!tap_resolved(gf_api, ad::tap_damageRaw::kTapIndex, &g_raw) ||
        !tap_resolved(gf_api, ad::tap_damageHit::kTapIndex, &g_hit) ||
        !tap_resolved(gf_api, ad::tap_damageTarget::kTapIndex, &g_target) ||
        !tap_resolved(gf_api, ad::tap_damageFinal::kTapIndex, &g_final) ||
        !tap_resolved(gf_api, ad::tap_damageQueued::kTapIndex, nullptr) ||
        !tap_resolved(gf_api, ad::tap_damageQueuedFallback::kTapIndex, nullptr)) {
        g_detail = "a mid site of applyDamage is missing";
        return false;
    }
    return true;
}

void report_row() {
    const auto* caps = static_cast<const KilnCapsApi*>(g_api->service(KilnStr{KILN_CAPS_SERVICE, std::strlen(KILN_CAPS_SERVICE)}, 1));
    if (!caps || !caps->report) return;
    const std::string text = g_available ? "the end of the game's damage computation (applyDamage) can be read and changed"
                                         : g_detail;
    caps->report(g_owner, KilnStr{kRow, sizeof kRow - 1}, g_available ? KILN_CAP_AVAILABLE : KILN_CAP_UNAVAILABLE,
                 g_available ? KILN_CAP_REASON_NONE : KILN_CAP_REASON_SYMBOL_MISSING, KilnStr{text.data(), text.size()});
}

}  // namespace

namespace kc::damage {

void boot(const KilnApi* api, KilnOwner owner, bool hits, bool (*pending_index)(uintptr_t record, uint32_t* index)) {
    g_pending_index = pending_index;
    g_api = api;
    g_owner = owner;
    gf::bind_from(api);
    QueryPerformanceFrequency(&g_freq);
    {
        std::lock_guard lock(g_mu);
        g_available = resolve();
        if (g_available && !hits) {
            g_available = false;
            g_detail = "kiln.combat's conclusion hook is not in on this build (sigdb combat.hits): no point where hits land";
        }
    }
    if (g_available)
        LOGI("applyDamage sites resolved (frame: hit %d, base %d, raw %d, ctx %d; crit rsp+%d, immune rsp+%d); links go in "
             "with the first handler", g_L.vec_a, g_L.vec_b, g_L.raw, g_L.ctx, g_L.crit, g_L.immune);
    else
        LOGI("off: %s", g_detail.c_str());
    report_row();
    // published even when off: set_dispatcher answers UNAVAILABLE and status says why
    api->register_service(owner, KilnStr{KILN_COMBAT_DAMAGE_SERVICE, std::strlen(KILN_COMBAT_DAMAGE_SERVICE)}, &kTable);
}

// kiln.combat's conclusion hook, before anything else touches the step's pending list (worker thread, no kiln.combat lock
// held): the hits that land get the dispatcher, the parts of the step's applyDamage calls are let go.
Landings land_step(uint8_t* data, uint64_t count, const HitLayout& layout, bool (*already_hit)(void* user, uint32_t impact, uint32_t target),
               void* user) {
    const Dispatch* d = g_dispatch.load(std::memory_order_acquire);
    const std::vector<KilnDamageHit> parts = g_stash.take();  // drain even an empty pending step
    Landings out;
    if ((!d && !g_capture.load()) || parts.empty() || !data || !count) return out;
    HitLayout L = layout;
    L.blocked = g_bit_blocked.load(), L.crit = g_bit_crit.load(), L.immune = g_bit_immune.load();
    L.backstab = g_bit_backstab.load(), L.visceral = g_bit_visceral.load();
    const uint64_t faults = g_c.faults.load(std::memory_order_relaxed), slow = g_c.slow.load(std::memory_order_relaxed);
    land(data, count, L, [&](uint32_t impact, uint32_t target) { return already_hit(user, impact, target); }, parts, d,
         &guarded, g_c, g_capture.load() ? &out : nullptr, &items_of);
    const uint64_t f2 = g_c.faults.load(std::memory_order_relaxed), s2 = g_c.slow.load(std::memory_order_relaxed);
    if (f2 != faults && f2 <= 3) LOGW("the dispatcher faulted (fault %llu): the game's result stood", static_cast<unsigned long long>(f2));
    if (s2 != slow && s2 <= 5) LOGW("the dispatcher took over 0.2 ms (slow call %llu)", static_cast<unsigned long long>(s2));
    return out;
}

void capture_events(bool enabled) {
    if (!enabled) {
        g_capture.store(false, std::memory_order_release);
        return;
    }
    if (g_capture.load() || !g_available) return;
    std::lock_guard lock(g_mu);
    if (prepare()) g_capture.store(true, std::memory_order_release);
}
void clear_events() { g_event_parts.clear(); }
void remember_event(uint64_t id, const float* final_value) {
    auto& out = g_event_parts[id];
    std::memcpy(out.data(), final_value, kTypes * sizeof(float));
}
void world_reset() {
    g_stash.take();
    clear_events();
}

}  // namespace kc::damage
