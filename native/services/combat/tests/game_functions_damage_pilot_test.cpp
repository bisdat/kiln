// SPDX-License-Identifier: MIT
// Red-first host pilot test for combat.applyDamage (native/services/combat/damage.cpp) migrated onto
// kiln.gate.functions (native/core/src/services/game_functions_core.cpp + native/core/abi/game_functions.g.h).
// Proves:
//   1. damage.cpp binds kiln.gate.functions at boot() and resolves all 6 taps via tap_info (not raw api->symbol).
//   2. Lazy install order: damageQueuedFallback -> damageQueued -> damageFinal -> damageTarget -> damageHit -> damageRaw,
//      each with checked=true (KILN_GF_SUB_CHECKED), plus clean RAII rollback on partial install failure.
//   3. All 6 taps multiplex cleanly with a second independent observer through real GameFunctionsCore.
//   4. Exact typed register delivery (eax, rbp, rsp, r12d, r15d, sil, xmm11/13/14/15, rax) including upper-bit masking,
//      flowing through damage.cpp's real staging + stash + land_step() dispatcher for both damageQueued and
//      damageQueuedFallback.
//   5. Read-only register isolation: a rogue KILN_GF_TAP_OBSERVE callback mutating every GPR/XMM leaves KilnRegisters
//      bit-for-bit unchanged (write_mask == 0), and KILN_GF_TAP_MODIFY is rejected with KILN_GF_ERR_MODE_DENIED.
//   6. Inactive fast-exit after clearing the dispatcher.
#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "damage_core.h"
#include "game_functions/combat.g.h"
#include "services/game_functions_core.h"
#include "services/kiln_caps.h"
#include "services/kiln_combat_damage.h"
#include "services/kiln_types.h"

namespace kc::damage {
void boot(const KilnApi* api, KilnOwner owner, bool hits, bool (*pending_index)(uintptr_t record, uint32_t* index));
Landings land_step(uint8_t* data, uint64_t count, const HitLayout& layout,
                   bool (*already_hit)(void* user, uint32_t impact, uint32_t target), void* user);
void world_reset();
}  // namespace kc::damage

namespace {

namespace gf = kiln::gate::functions;
namespace ad = kiln::gate::functions::combat::applyDamage;
using kiln::gate::GameFunctionsCore;
using kiln::gate::GameFunctionsEnv;

int g_checks = 0;
int g_failed = 0;

void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("FAIL: %s\n", what);
    }
}

bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }

// ---- Mock GameFunctionsCore host ------------------------------------------------------------------------------------

struct MockHost {
    uint32_t side = KILN_SIDE_SERVER;
    uintptr_t image_base = 0x140000000ull;
    size_t image_size = 0x10000000u;

    std::mutex mu;
    std::map<std::string, uintptr_t> symbols;
    std::map<KilnOwner, std::string> owner_names;

    int fail_tap_on_call = 0;  // 1-based install call number to fail; 0 = never fail
    int tap_install_attempts = 0;
    std::vector<uint32_t> installed_tap_order;
    std::vector<bool> installed_tap_checked;
    KilnHandle next_handle = 500;

    GameFunctionsEnv make_env() {
        GameFunctionsEnv e{};
        e.side = side;
        e.image_base = image_base;
        e.image_size = image_size;
        e.resolve_symbol = [](void* c, std::string_view name, uintptr_t* out) -> bool {
            auto* h = static_cast<MockHost*>(c);
            std::lock_guard l(h->mu);
            auto it = h->symbols.find(std::string(name));
            if (it == h->symbols.end() || it->second == 0) return false;
            *out = it->second;
            return true;
        };
        e.feature_on = [](void*, std::string_view) -> bool { return true; };
        e.on_thread = [](void*, uint32_t) -> bool { return true; };
        e.owner_name = [](void* c, KilnOwner o) -> std::string {
            auto* h = static_cast<MockHost*>(c);
            std::lock_guard l(h->mu);
            auto it = h->owner_names.find(o);
            return it != h->owner_names.end() ? it->second : ("owner:" + std::to_string(o));
        };
        e.owner_alive = [](void*, KilnOwner) -> bool { return true; };
        e.owner_is_advanced_mod = [](void*, KilnOwner) -> bool { return false; };
        e.install_tap_hook = [](void* c, uint32_t, uint32_t tap_idx, uintptr_t, bool checked, KilnMidFn, void*,
                                KilnHandle* out) -> KilnResult {
            auto* h = static_cast<MockHost*>(c);
            std::lock_guard l(h->mu);
            ++h->tap_install_attempts;
            if (h->fail_tap_on_call != 0 && h->tap_install_attempts == h->fail_tap_on_call) {
                return static_cast<KilnResult>(KILN_HOOKS_ERR_UNCHECKED);
            }
            h->installed_tap_order.push_back(tap_idx);
            h->installed_tap_checked.push_back(checked);
            if (out) *out = h->next_handle++;
            return KILN_OK;
        };
        e.ctx = this;
        return e;
    }
};

// ---- Minimal fake KilnApi + kiln.types + kiln.caps ------------------------------------------------------------------

const KilnGateFunctionsApi* g_gf_table = nullptr;
const KilnCombatDamageApi* g_damage_api = nullptr;
uint32_t g_cap_state = 999;

struct EnumEntry {
    const char* name;
    int64_t val;
};
constexpr EnumEntry kHitFlags[] = {
    {"WasBlocked", 0},   // bit 0 -> 1
    {"WasCrit", 1},      // bit 1 -> 2
    {"WasImmune", 2},    // bit 2 -> 4
    {"WasBackstab", 3},  // bit 3 -> 8
    {"WasVisceral", 4},  // bit 4 -> 16
};

const KilnType* KILN_CALL fake_type_by_name(KilnStr name) {
    if (name.len == 24 && std::memcmp(name.ptr, "keen::ecs::HitEventFlags", 24) == 0) {
        return reinterpret_cast<const KilnType*>(static_cast<uintptr_t>(1));
    }
    return nullptr;
}
KilnResult KILN_CALL fake_type_info(const KilnType* t, KilnTypeInfo* out) {
    if (!t || !out) return KILN_ERR_INVALID_ARGUMENT;
    out->kind = KILN_TYPE_ENUM;
    out->type_size = 4;
    out->field_count = static_cast<uint32_t>(sizeof(kHitFlags) / sizeof(kHitFlags[0]));
    return KILN_OK;
}
KilnResult KILN_CALL fake_type_enum(const KilnType* t, uint32_t index, KilnStr* out_name, int64_t* out_val) {
    if (!t || !out_name || !out_val || index >= sizeof(kHitFlags) / sizeof(kHitFlags[0])) return KILN_ERR_NOT_FOUND;
    *out_name = KilnStr{kHitFlags[index].name, std::strlen(kHitFlags[index].name)};
    *out_val = kHitFlags[index].val;
    return KILN_OK;
}
const KilnTypesApi kFakeTypes = [] {
    KilnTypesApi t{};
    t.header = {sizeof(KilnTypesApi), KILN_TYPES_VERSION};
    t.type_by_name = &fake_type_by_name;
    t.type_info = &fake_type_info;
    t.type_enum = &fake_type_enum;
    return t;
}();

KilnResult KILN_CALL fake_cap_report(KilnOwner, KilnStr, uint32_t state, uint32_t, KilnStr) {
    g_cap_state = state;
    return KILN_OK;
}
const KilnCapsApi kFakeCaps = [] {
    KilnCapsApi c{};
    c.header = {sizeof(KilnCapsApi), KILN_CAPS_VERSION};
    c.report = &fake_cap_report;
    return c;
}();

const void* KILN_CALL fake_service(KilnStr name, uint32_t) {
    const std::string_view sv(name.ptr ? name.ptr : "", name.len);
    if (sv == KILN_GATE_FUNCTIONS_SERVICE) return g_gf_table;
    if (sv == KILN_TYPES_SERVICE) return &kFakeTypes;
    if (sv == KILN_CAPS_SERVICE) return &kFakeCaps;
    // Deliberately return nullptr for kiln.hooks so legacy kiln::MidHook2 cannot succeed.
    return nullptr;
}
KilnResult KILN_CALL fake_register_service(KilnOwner, KilnStr name, const void* table) {
    const std::string_view sv(name.ptr ? name.ptr : "", name.len);
    if (sv == KILN_COMBAT_DAMAGE_SERVICE) g_damage_api = static_cast<const KilnCombatDamageApi*>(table);
    return KILN_OK;
}
void KILN_CALL fake_log(KilnOwner, int32_t, KilnStr) {}
bool KILN_CALL fake_on_tick_thread(void) { return true; }
bool KILN_CALL fake_feature(KilnStr name) {
    const std::string_view sv(name.ptr ? name.ptr : "", name.len);
    return sv == "combat.damage_calc";
}
// Deliberately return NOT_FOUND for raw api->symbol so damage.cpp MUST resolve taps via kiln.gate.functions!
KilnResult KILN_CALL fake_symbol(KilnStr, uintptr_t* out) {
    if (out) *out = 0;
    return KILN_ERR_NOT_FOUND;
}
KilnResult KILN_CALL fake_constant(KilnStr name, int64_t* out) {
    static const std::map<std::string_view, int64_t> kConsts = {
        {"combat/dmg.vec_a", 0xF0},          // disp8 -> -16
        {"combat/dmg.vec_b", 0x90},          // +144
        {"combat/dmg.raw", 0xA0},            // disp8 -> -96
        {"combat/dmg.attack_mod", 0x38},     // +56
        {"combat/dmg.attack_mod_off", 0xA4}, // disp8 -> -92
        {"combat/dmg.healing", 0x728},
        {"combat/dmg.ctx", 0x720},
        {"combat/dmg.crit", 0x41},
        {"combat/dmg.immune", 0x48},
        {"combat/dmg.ctx_impact", 0x40},
        {"combat/dmg.ctx_program", 0x54},
        {"combat/dmg.player_limit", 1022},
    };
    const std::string_view sv(name.ptr ? name.ptr : "", name.len);
    auto it = kConsts.find(sv);
    if (it == kConsts.end()) return KILN_ERR_NOT_FOUND;
    *out = it->second;
    return KILN_OK;
}

const KilnApi kFakeApi = [] {
    KilnApi a{};
    a.size = sizeof(KilnApi);
    a.abi_version = KILN_ABI_VERSION;
    a.log = &fake_log;
    a.service = &fake_service;
    a.register_service = &fake_register_service;
    a.on_tick_thread = &fake_on_tick_thread;
    a.feature = &fake_feature;
    a.symbol = &fake_symbol;
    a.constant = &fake_constant;
    return a;
}();

// ---- Synthetic applyDamage frame & pending hit buffer ---------------------------------------------------------------

constexpr int kIce = 4;
constexpr int64_t kRecSize = 0x80;
alignas(16) uint8_t g_pending_buf[2 * kRecSize] = {};

bool fake_pending_index(uintptr_t record, uint32_t* index) {
    KilnDamageHit tmp{};
    if (!kc::damage::bind_pending(tmp, record, reinterpret_cast<uintptr_t>(g_pending_buf), 2, kRecSize)) return false;
    *index = tmp.reserved0;
    return true;
}

bool fake_already_hit(void*, uint32_t, uint32_t) { return false; }

struct SyntheticFrame {
    std::vector<uint8_t> mem = std::vector<uint8_t>(0x1000, 0);
    uint8_t ctx[0x60] = {};
    float attack_mod_value = 1.25f;
    uintptr_t rsp = 0;
    uintptr_t rbp = 0;

    SyntheticFrame() {
        rsp = reinterpret_cast<uintptr_t>(mem.data()) + 0x100;
        rbp = reinterpret_cast<uintptr_t>(mem.data()) + 0x800;
        put<uintptr_t>(rbp, 0x720, reinterpret_cast<uintptr_t>(ctx));
        const uint32_t impact = 0xABC;
        const uint32_t program = 0x396274c4;
        std::memcpy(ctx + 0x40, &impact, 4);
        std::memcpy(ctx + 0x54, &program, 4);
        put<float*>(rbp, 0x38, &attack_mod_value);
        put<uint8_t>(rbp, kc::damage::disp8(0xA4), 0);  // AttackMod active
    }
    template <class T>
    void put(uintptr_t base, int32_t disp, T v) {
        std::memcpy(kc::damage::at(base, disp), &v, sizeof(v));
    }
    void vec(int32_t disp, int type, float v) {
        float a[kc::damage::kTypes] = {};
        a[type] = v;
        std::memcpy(kc::damage::at(rbp, disp), a, sizeof(a));
    }
};

void set_xmm_f32(KilnXmm& x, float v) {
    std::memset(x.bytes, 0, sizeof(x.bytes));
    std::memcpy(x.bytes, &v, sizeof(v));
}

void write_pending_record(size_t idx, uint32_t impact, uint32_t target, int32_t health_change, uint32_t flags) {
    uint8_t* rec = g_pending_buf + idx * kRecSize;
    std::memset(rec, 0, kRecSize);
    kc::damage::put_field<uint8_t>(rec, 0x00, 0);  // kind = entity hit
    kc::damage::put_field<uint32_t>(rec, 0x04, impact);
    kc::damage::put_field<uint32_t>(rec, 0x08, target);
    kc::damage::put_field<uint32_t>(rec, 0x0c, target);  // root_target
    kc::damage::put_field<uint32_t>(rec, 0x10, 1);       // root_source
    kc::damage::put_field<uint32_t>(rec, 0x14, 1);       // source
    kc::damage::put_field<uint32_t>(rec, 0x18, flags);
    kc::damage::put_field<int32_t>(rec, 0x1c, health_change);
    kc::damage::put_field<uint8_t>(rec, 0x20, 0);        // ignore_consecutive
}

kc::damage::HitLayout make_hit_layout() {
    kc::damage::HitLayout L{};
    L.size = kRecSize;
    L.kind = 0x00;
    L.impact = 0x04;
    L.target = 0x08;
    L.root_target = 0x0c;
    L.root_source = 0x10;
    L.source = 0x14;
    L.flags = 0x18;
    L.health_change = 0x1c;
    L.ignore_consecutive = 0x20;
    return L;
}

std::vector<KilnDamageHit> g_dispatched;
void KILN_CALL test_dispatcher(KilnDamageHit* h, void*) {
    g_dispatched.push_back(*h);
    h->amount = h->amount * 2;  // modify amount to confirm writeback still works
}

// Rogue callback that scribbles over every register to verify read-only tap isolation.
void KILN_CALL rogue_mutator(KilnRegisters* r, uintptr_t, void*) {
    std::memset(r, 0xAA, sizeof(KilnRegisters));
}

}  // namespace

int main() {
    MockHost host;
    host.side = KILN_SIDE_SERVER;
    // All 6 tap addresses >= 16 bytes apart so overlap check passes cleanly.
    host.symbols["combat/ApplyDamage"] = host.image_base + 0x20000;
    host.symbols["combat/DamageRaw"] = host.image_base + 0x20100;
    host.symbols["combat/DamageHit"] = host.image_base + 0x20200;
    host.symbols["combat/DamageTarget"] = host.image_base + 0x20300;
    host.symbols["combat/DamageFinal"] = host.image_base + 0x20400;
    host.symbols["combat/DamageQueued"] = host.image_base + 0x20500;
    host.symbols["combat/DamageQueuedFallback"] = host.image_base + 0x20600;
    host.owner_names[100] = "kiln.combat";
    host.owner_names[200] = "test.second_observer";
    host.owner_names[300] = "test.rogue_observer";

    GameFunctionsCore core(host.make_env());
    g_gf_table = core.table();

    // 1. Boot damage.cpp -> binds kiln.gate.functions and resolves all 6 taps via tap_info (raw api->symbol fails!).
    kc::damage::boot(&kFakeApi, 100, true, &fake_pending_index);
    check(g_damage_api != nullptr, "boot: published kiln.combat.damage service");
    if (!g_damage_api) {
        std::printf("game_functions_damage_pilot_test: %d checks, %d failed\n", g_checks, g_failed);
        return 1;
    }
    KilnDamageStatus st{};
    st.size = sizeof(st);
    check(g_damage_api->status(&st) == KILN_OK && st.available == 1 && st.installed == 0,
          "boot: available=1 (resolved via gameFunctions tap_info), installed=0 (lazy)");
    check(g_cap_state == KILN_CAP_AVAILABLE, "boot: capability combat.damage_calc reported available");
    check(host.tap_install_attempts == 0, "boot: zero tap hooks installed before first dispatcher");

    // 2. Partial install failure rolls back all earlier tap subscriptions cleanly.
    host.fail_tap_on_call = 4;  // fail on 4th tap (damageTarget)
    check(g_damage_api->set_dispatcher(&test_dispatcher, nullptr) == KILN_ERR_UNAVAILABLE,
          "partial install failure returns KILN_ERR_UNAVAILABLE");
    st = KilnDamageStatus{};
    st.size = sizeof(st);
    check(g_damage_api->status(&st) == KILN_OK && st.installed == 0 && st.dispatcher == 0 && st.detail[0] != '\0',
          "partial install failure leaves installed=0, dispatcher=0, and non-empty detail");
    for (uint32_t ti = 0; ti < 6; ++ti) {
        KilnGameFuncTapInfo tinfo{};
        tinfo.size = sizeof(tinfo);
        check(g_gf_table->tap_info(ad::kStableId, ti, &tinfo) == KILN_OK && tinfo.subscriber_count == 0,
              "partial install failure rolled back tap subscriber_count to 0");
    }

    // 3. Full install succeeds in exact reverse site order with checked=true on every tap.
    host.fail_tap_on_call = 0;
    host.tap_install_attempts = 0;
    host.installed_tap_order.clear();
    host.installed_tap_checked.clear();
    check(g_damage_api->set_dispatcher(&test_dispatcher, nullptr) == KILN_OK,
          "set_dispatcher installs all 6 taps cleanly");
    st = KilnDamageStatus{};
    st.size = sizeof(st);
    check(g_damage_api->status(&st) == KILN_OK && st.installed == 1 && st.dispatcher == 1 && st.detail[0] == '\0',
          "status reports installed=1, dispatcher=1, and cleared detail after retry");
    // Exact lazy install order: damageQueuedFallback(5) -> damageQueued(4) -> damageFinal(3) ->
    // damageTarget(2) -> damageHit(1) -> damageRaw(0). Note taps 5,4,3 were physically hooked on the partial attempt
    // above, so the remaining taps 2,1,0 hook on retry (all 6 checked=true, all 6 have subscriber_count==1).
    check(host.installed_tap_order.size() == 3 && host.installed_tap_order[0] == 2 &&
              host.installed_tap_order[1] == 1 && host.installed_tap_order[2] == 0,
          "retry installs remaining taps in exact order: damageTarget(2), damageHit(1), damageRaw(0)");
    for (bool chk : host.installed_tap_checked) {
        check(chk, "every tap hook installed with checked=true (KILN_GF_SUB_CHECKED)");
    }
    for (uint32_t ti = 0; ti < 6; ++ti) {
        KilnGameFuncTapInfo tinfo{};
        tinfo.size = sizeof(tinfo);
        check(g_gf_table->tap_info(ad::kStableId, ti, &tinfo) == KILN_OK && tinfo.subscriber_count == 1 &&
                  tinfo.state == KILN_GF_STATE_HOOKED,
              "all 6 taps hooked with subscriber_count == 1");
    }

    // 4. Multiplexing: attach a second independent observer on all 6 taps and verify exact register delivery!
    struct SecondObs {
        int raw_calls = 0, hit_calls = 0, target_calls = 0, final_calls = 0, queued_calls = 0, fallback_calls = 0;
        int32_t raw_sum = 0, hit_sum = 0, final_sum = 0;
        void* raw_rbp = nullptr;
        void* hit_rbp = nullptr;
        void* target_rbp = nullptr;
        void* final_rbp = nullptr;
        void* final_rsp = nullptr;
        float crit_chance = 0.f, crit_factor = 0.f, weapon_scale = 0.f, stat_scale = 0.f;
        uint32_t attacker = 0, target = 0;
        uint8_t attack_category = 0;
        void* queued_rec = nullptr;
        void* queued_rbp = nullptr;
        void* fallback_rec = nullptr;
        void* fallback_rbp = nullptr;
    } obs;

    auto sub_raw = ad::tap_damageRaw::observe(200, [&](const ad::tap_damageRaw::Event& ev) {
        ++obs.raw_calls;
        obs.raw_sum = ev.rawSum;
        obs.raw_rbp = ev.frameBase;
    });
    auto sub_hit = ad::tap_damageHit::observe(200, [&](const ad::tap_damageHit::Event& ev) {
        ++obs.hit_calls;
        obs.hit_sum = ev.hitSum;
        obs.hit_rbp = ev.frameBase;
        obs.crit_chance = ev.critChance;
        obs.crit_factor = ev.critFactor;
        obs.weapon_scale = ev.weaponScale;
        obs.stat_scale = ev.statScale;
    });
    auto sub_target = ad::tap_damageTarget::observe(200, [&](const ad::tap_damageTarget::Event& ev) {
        ++obs.target_calls;
        obs.target_rbp = ev.frameBase;
    });
    auto sub_final = ad::tap_damageFinal::observe(200, [&](const ad::tap_damageFinal::Event& ev) {
        ++obs.final_calls;
        obs.final_sum = ev.finalSum;
        obs.final_rbp = ev.frameBase;
        obs.final_rsp = ev.stackPtr;
        obs.attacker = ev.attacker;
        obs.target = ev.target;
        obs.attack_category = ev.attackCategory;
    });
    auto sub_queued = ad::tap_damageQueued::observe(200, [&](const ad::tap_damageQueued::Event& ev) {
        ++obs.queued_calls;
        obs.queued_rec = ev.hitRecord;
        obs.queued_rbp = ev.frameBase;
    });
    auto sub_fallback = ad::tap_damageQueuedFallback::observe(200, [&](const ad::tap_damageQueuedFallback::Event& ev) {
        ++obs.fallback_calls;
        obs.fallback_rec = ev.hitRecord;
        obs.fallback_rbp = ev.frameBase;
    });
    check(sub_raw && sub_hit && sub_target && sub_final && sub_queued && sub_fallback,
          "multiplex: second observer subscribed to all 6 taps");
    for (uint32_t ti = 0; ti < 6; ++ti) {
        KilnGameFuncTapInfo tinfo{};
        tinfo.size = sizeof(tinfo);
        check(g_gf_table->tap_info(ad::kStableId, ti, &tinfo) == KILN_OK && tinfo.subscriber_count == 2,
              "multiplex: subscriber_count == 2 on tap");
    }

    // Drive Hit #1 (crit Blizzard tick) through taps 0..4 (damageQueued).
    SyntheticFrame f;
    write_pending_record(0, 0xABC, 2000, -179, 2u /*WasCrit*/);
    write_pending_record(1, 0xABC, 2001, -124, 0u);

    KilnRegisters r{};
    r.rbp = f.rbp;
    r.rsp = f.rsp;
    f.vec(0x90, kIce, 60.f);
    r.rax = 0x1234567800000000ull | static_cast<uint32_t>(-60);  // poisoned upper 32 bits
    check(ad::tap_damageRaw::trigger_for_test(r) == KILN_OK, "trigger damageRaw");

    f.vec(0x90, kIce, 85.9375f);
    f.vec(kc::damage::disp8(0xF0), kIce, 123.75f);
    r.rax = 0xABCD000000000000ull | static_cast<uint32_t>(-124);
    set_xmm_f32(r.xmm11, 0.3f);
    set_xmm_f32(r.xmm13, 1.64f);
    set_xmm_f32(r.xmm14, 1.0f);
    set_xmm_f32(r.xmm15, 1.4322917f);
    f.put<uint8_t>(f.rbp, 0x728, 0);
    check(ad::tap_damageHit::trigger_for_test(r) == KILN_OK, "trigger damageHit");

    const float pre_crit = 123.75f + 0.64f * 85.9375f;
    f.vec(kc::damage::disp8(0xF0), kIce, pre_crit);
    check(ad::tap_damageTarget::trigger_for_test(r) == KILN_OK, "trigger damageTarget");

    f.vec(0x90, kIce, pre_crit);
    f.vec(kc::damage::disp8(0xF0), kIce, pre_crit);
    r.rax = 0x9999999900000000ull | static_cast<uint32_t>(-179);
    r.r12 = 0xDEAD000000000001ull;  // attacker = 1 (upper 32 bits poisoned)
    r.r15 = 0xBEEF0000000007D0ull;  // target = 2000 (upper 32 bits poisoned)
    r.rsi = 0xCAFEBABEFFFFFF24ull;  // attackCategory = 0x24 (upper 56 bits poisoned)
    f.put<uint8_t>(f.rsp, 0x41, 1);
    f.put<uint8_t>(f.rsp, 0x48, 0);
    check(ad::tap_damageFinal::trigger_for_test(r) == KILN_OK, "trigger damageFinal");

    r.rax = reinterpret_cast<uintptr_t>(g_pending_buf + 0 * kRecSize);
    check(ad::tap_damageQueued::trigger_for_test(r) == KILN_OK, "trigger damageQueued");

    // Verify exact typed values seen by second observer on Hit #1!
    check(obs.raw_calls == 1 && obs.raw_sum == -60 && obs.raw_rbp == reinterpret_cast<void*>(f.rbp),
          "damageRaw delivered exact eax (-60) and rbp");
    check(obs.hit_calls == 1 && obs.hit_sum == -124 && obs.hit_rbp == reinterpret_cast<void*>(f.rbp) &&
              near(obs.crit_chance, 0.3f) && near(obs.crit_factor, 1.64f) && near(obs.weapon_scale, 1.0f) &&
              near(obs.stat_scale, 1.4322917f),
          "damageHit delivered exact eax (-124), rbp, xmm11, xmm13, xmm14, xmm15");
    check(obs.target_calls == 1 && obs.target_rbp == reinterpret_cast<void*>(f.rbp),
          "damageTarget delivered exact rbp");
    check(obs.final_calls == 1 && obs.final_sum == -179 && obs.final_rbp == reinterpret_cast<void*>(f.rbp) &&
              obs.final_rsp == reinterpret_cast<void*>(f.rsp) && obs.attacker == 1u && obs.target == 2000u &&
              obs.attack_category == 0x24u,
          "damageFinal delivered exact eax (-179), rbp, rsp, r12d (1), r15d (2000), sil (0x24)");
    check(obs.queued_calls == 1 && obs.queued_rec == g_pending_buf && obs.queued_rbp == reinterpret_cast<void*>(f.rbp),
          "damageQueued delivered exact rax (hitRecord) and rbp");

    // Drive Hit #2 (non-crit) through taps 0..3 + tap 5 (damageQueuedFallback).
    r = KilnRegisters{};
    r.rbp = f.rbp;
    r.rsp = f.rsp;
    f.vec(0x90, kIce, 60.f);
    r.rax = static_cast<uint32_t>(-60);
    check(ad::tap_damageRaw::trigger_for_test(r) == KILN_OK, "hit2 trigger damageRaw");

    f.vec(0x90, kIce, 85.9375f);
    f.vec(kc::damage::disp8(0xF0), kIce, 123.75f);
    r.rax = static_cast<uint32_t>(-124);
    set_xmm_f32(r.xmm11, 0.3f);
    set_xmm_f32(r.xmm13, 1.64f);
    set_xmm_f32(r.xmm14, 1.0f);
    set_xmm_f32(r.xmm15, 1.4322917f);
    check(ad::tap_damageHit::trigger_for_test(r) == KILN_OK, "hit2 trigger damageHit");

    f.vec(kc::damage::disp8(0xF0), kIce, 123.75f);
    check(ad::tap_damageTarget::trigger_for_test(r) == KILN_OK, "hit2 trigger damageTarget");

    f.vec(0x90, kIce, 123.75f);
    f.vec(kc::damage::disp8(0xF0), kIce, 123.75f);
    r.rax = static_cast<uint32_t>(-124);
    r.r12 = 1;
    r.r15 = 2001;
    r.rsi = 0x24;
    f.put<uint8_t>(f.rsp, 0x41, 0);
    f.put<uint8_t>(f.rsp, 0x48, 0);
    check(ad::tap_damageFinal::trigger_for_test(r) == KILN_OK, "hit2 trigger damageFinal");

    r.rax = reinterpret_cast<uintptr_t>(g_pending_buf + 1 * kRecSize);
    check(ad::tap_damageQueuedFallback::trigger_for_test(r) == KILN_OK, "hit2 trigger damageQueuedFallback");
    check(obs.fallback_calls == 1 && obs.fallback_rec == g_pending_buf + kRecSize &&
              obs.fallback_rbp == reinterpret_cast<void*>(f.rbp),
          "damageQueuedFallback delivered exact rax (hitRecord) and rbp");

    // Land both hits through damage.cpp's real land_step() and verify dispatched KilnDamageHit structs!
    g_dispatched.clear();
    const auto hit_layout = make_hit_layout();
    (void)kc::damage::land_step(g_pending_buf, 2, hit_layout, &fake_already_hit, nullptr);
    check(g_dispatched.size() == 2, "land_step dispatched both damageQueued and damageQueuedFallback hits");
    if (g_dispatched.size() == 2) {
        const auto& h0 = g_dispatched[0];
        const auto& h1 = g_dispatched[1];
        check(h0.attacker == 1 && h0.target == 2000 && h0.attack_category == 0x24 && h0.game_amount == -179 &&
                  h0.game_crit == 1 && near(h0.raw[kIce], 60.f) && near(h0.base[kIce], 85.9375f) &&
                  near(h0.hit[kIce], 123.75f) && near(h0.final_value[kIce], pre_crit) &&
                  near(h0.attack_mod, 1.25f) && near(h0.crit_chance, 0.3f) && near(h0.crit_factor, 1.64f) &&
                  near(h0.weapon_scale, 1.0f) && near(h0.stat_scale, 1.4322917f) && h0.impact_id == 0xABC &&
                  h0.program_id == 0x396274c4,
              "hit 0 (damageQueued) landed with exact staged parts and dispatcher values");
        check(h1.attacker == 1 && h1.target == 2001 && h1.attack_category == 0x24 && h1.game_amount == -124 &&
                  h1.game_crit == 0 && near(h1.final_value[kIce], 123.75f),
              "hit 1 (damageQueuedFallback) landed with exact staged parts");
        check(kc::damage::field<int32_t>(g_pending_buf + 0 * kRecSize, hit_layout.health_change) == -358 &&
                  kc::damage::field<int32_t>(g_pending_buf + 1 * kRecSize, hit_layout.health_change) == -248,
              "land_step wrote dispatcher's decided amounts back to pending records");
    }

    // 5. Read-only register isolation on all 6 taps + KILN_GF_TAP_MODIFY denial!
    for (uint32_t ti = 0; ti < 6; ++ti) {
        KilnGameFuncTapDesc modify_desc{};
        modify_desc.size = sizeof(modify_desc);
        modify_desc.func_id = ad::kStableId;
        modify_desc.tap_index = ti;
        modify_desc.mode = KILN_GF_TAP_MODIFY;
        modify_desc.flags = KILN_GF_SUB_CHECKED;
        KilnHandle h_mod = 0;
        check(g_gf_table->subscribe_tap(300, &modify_desc, &rogue_mutator, nullptr, &h_mod) == KILN_GF_ERR_MODE_DENIED,
              "read-only tap rejects KILN_GF_TAP_MODIFY with KILN_GF_ERR_MODE_DENIED");

        KilnGameFuncTapDesc rogue_desc{};
        rogue_desc.size = sizeof(rogue_desc);
        rogue_desc.func_id = ad::kStableId;
        rogue_desc.tap_index = ti;
        rogue_desc.mode = KILN_GF_TAP_OBSERVE;
        rogue_desc.flags = KILN_GF_SUB_CHECKED;
        KilnHandle h_rogue = 0;
        check(g_gf_table->subscribe_tap(300, &rogue_desc, &rogue_mutator, nullptr, &h_rogue) == KILN_OK,
              "subscribed rogue observe callback for isolation check");

        KilnRegisters regs{};
        std::memset(&regs, 0x55, sizeof(regs));
        regs.rbp = f.rbp;
        regs.rsp = f.rsp;
        regs.rax = reinterpret_cast<uintptr_t>(g_pending_buf);
        const KilnRegisters snapshot = regs;
        check(g_gf_table->trigger_tap_for_test(ad::kStableId, ti, &regs, 0x140099999ull) == KILN_OK,
              "trigger_tap_for_test with rogue mutator succeeds");
        check(std::memcmp(&regs, &snapshot, sizeof(KilnRegisters)) == 0,
              "read-only tap restored ALL registers (write_mask == 0)");
        check(g_gf_table->unsubscribe(h_rogue) == KILN_OK, "unsubscribed rogue callback");
    }

    // 6. Inactive fast-exit after clearing dispatcher.
    kc::damage::world_reset();
    g_dispatched.clear();
    check(g_damage_api->set_dispatcher(nullptr, nullptr) == KILN_OK, "cleared dispatcher");
    st = KilnDamageStatus{};
    st.size = sizeof(st);
    g_damage_api->status(&st);
    const uint64_t computed_before = st.computed;

    r = KilnRegisters{};
    r.rbp = f.rbp;
    r.rsp = f.rsp;
    check(ad::tap_damageRaw::trigger_for_test(r) == KILN_OK, "inactive trigger damageRaw");
    check(ad::tap_damageHit::trigger_for_test(r) == KILN_OK, "inactive trigger damageHit");
    check(ad::tap_damageTarget::trigger_for_test(r) == KILN_OK, "inactive trigger damageTarget");
    check(ad::tap_damageFinal::trigger_for_test(r) == KILN_OK, "inactive trigger damageFinal");
    r.rax = reinterpret_cast<uintptr_t>(g_pending_buf);
    check(ad::tap_damageQueued::trigger_for_test(r) == KILN_OK, "inactive trigger damageQueued");

    st = KilnDamageStatus{};
    st.size = sizeof(st);
    g_damage_api->status(&st);
    check(st.computed == computed_before, "inactive fast-exit: computed did not increment");
    (void)kc::damage::land_step(g_pending_buf, 2, hit_layout, &fake_already_hit, nullptr);
    check(g_dispatched.empty(), "inactive fast-exit: zero hits dispatched");

    // Verify owner revocation cleans up cleanly without leaking.
    sub_raw.reset();
    sub_hit.reset();
    sub_target.reset();
    sub_final.reset();
    sub_queued.reset();
    sub_fallback.reset();
    check(g_gf_table->revoke_owner(100) == 6u, "revoke_owner(kiln.combat) removes all 6 damage.cpp tap subscriptions");

    std::printf("game_functions_damage_pilot_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
