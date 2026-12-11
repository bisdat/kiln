// SPDX-License-Identifier: MIT
// gate: binder creatureState (kiln.combat.cast, 0.2.0-dev.32.37: two mid links, the ranged weapon state machine's join and
// the SpawnImpact count in the actor sequence spawner, and a before link on the cost payer; the state, the count and a
// skipped payment are decided by Kiln.Abilities' SpellEvents handlers (and Combat.OnRelease's for a refund), behaviour
// hooks D7, not game data a mod writes)
// kiln.combat.cast (native/core/abi/services/kiln_combat_cast.h; Kiln.Abilities' SpellEvents): the start and ready phases
// of a ranged cast, the release of SpawnImpact events and the refund of a refused release's costs. Published by
// kiln-combat.dll next to kiln.combat.
//
// sigdb features combat.cast, combat.cast_release and combat.cast_refund (sigdb/symbols/server.d/combat-cast.json) give
// the sites, the spawner's frame slots and the payer's Actor slot; kiln.types gives the ranged weapon's, the trigger
// context's and the event's fields (read when the first dispatcher is set: kiln.types loads after this plugin).
// cast_core.h is what the links do (host-tested). Each link goes in through kiln.gate.functions the first time its
// dispatcher is set (checked), never before, and stays for the process; with no dispatcher it returns after one atomic
// load (the payment link: with nothing waived this step).
#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include "cast_core.h"
#include "game_functions/combat.g.h"
#include "game_functions/items.g.h"
#include "game_functions/world.g.h"
#include "kiln_api.h"
#include "kiln_game_enum.hpp"
#include "services/kiln_caps.h"
#include "services/kiln_combat_cast.h"

namespace kc::cast {
void boot(const KilnApi* api, KilnOwner owner);
bool install_refunds();
void waive(const void* actor);
}  // namespace kc::cast

namespace {
using namespace kc::cast;
namespace gf = kiln::gate::functions;
namespace rsm = gf::combat::rangedStateMachine;
namespace asu = gf::items::actorSpawnUpdate;
namespace pay = gf::combat::costPay;

struct PhaseDispatch {
    KilnCastPhaseFn fn = nullptr;
    void* user = nullptr;
    uint32_t mask = 0;
};
struct ReleaseDispatch {
    KilnCastReleaseFn fn = nullptr;
    void* user = nullptr;
};

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
Layout g_L;
int64_t g_world_storage = 0, g_storage_kind = 0, g_sm_params = 0;
bool g_phases_available = false, g_release_available = false, g_refunds_available = false;
bool g_phases_reflected = false, g_release_reflected = false;
std::atomic<bool> g_phases_installed{false}, g_release_installed{false}, g_refunds_installed{false};
int64_t g_pay_actor = 0;  // the payer's program iterator: its Actor slot (sigdb combat/cast.pay_actor)
Waivers g_waivers;
std::atomic<const PhaseDispatch*> g_phase{nullptr};
std::atomic<const ReleaseDispatch*> g_release{nullptr};
std::atomic<uint64_t> c_phases{0}, c_canceled{0}, c_releases{0}, c_rel_changed{0}, c_other{0}, c_faults{0}, c_slow{0};
std::atomic<uint64_t> c_refunds{0}, c_skipped{0}, c_refunds_lost{0};
std::mutex g_mu;  // installation, the detail text
std::string g_phase_detail, g_release_detail, g_refund_detail;
LARGE_INTEGER g_freq{};

constexpr char kRowPhases[] = "combat.cast";
constexpr char kRowRelease[] = "combat.cast_release";
constexpr char kRowRefund[] = "combat.cast_refund";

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
#define LOGW(...) logf(KILN_LOG_WARN, "cast: " __VA_ARGS__)
#define LOGI(...) logf(KILN_LOG_INFO, "cast: " __VA_ARGS__)

// ---- reads of game memory under SEH (no C++ object with a destructor in these frames, as __try requires) ----

void* seh_ptr(const void* at) {
    __try {
        return *static_cast<void* const*>(at);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

int seh_byte(const uint8_t* p) {
    __try {
        return *p;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// The program's entity storage is the server world's (not a host's client world or prediction storage).
bool server_storage(void* program_ctx, uintptr_t world) {
    if (!program_ctx || !world) return false;
    void* job = seh_ptr(program_ctx);
    if (!job) return false;
    const auto r = gf::items::jobStorage::call(g_owner, job);
    if (!r.ok() || !r.value) return false;
    const auto* storage = static_cast<const uint8_t*>(r.value);
    if (reinterpret_cast<uintptr_t>(storage) != world + static_cast<uintptr_t>(g_world_storage)) return false;
    return seh_byte(storage + g_storage_kind) == 0;  // 0: the authority's storage (else prediction or client)
}

uint32_t entity_of(void* program_ctx) {
    if (!program_ctx) return 0;
    uint32_t id = 0;
    const auto r = gf::world::currentEntityId::call(g_owner, program_ctx, &id);
    return (r.ok() && r.value) ? *static_cast<uint32_t*>(r.value) : 0;
}

bool seh_describe(uint32_t phase, uint8_t new_state, const uint8_t* machine, const uint8_t* params, const uint8_t* input,
                  int64_t now, uint32_t caster, KilnCastPhase* out) {
    __try {
        *out = describe(g_L, phase, new_state, machine, params, input, now, caster);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_decide(const KilnCastPhase* e, uint8_t new_state, uint8_t* machine, uint8_t* params, uint8_t* out, bool* wrote) {
    __try {
        *out = decide(g_L, *e, new_state, machine, params, wrote);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_describe_release(const uint8_t* frame, const uint8_t* event, const uint8_t* sub, uint32_t shooter, int32_t game_count,
                          KilnCastRelease* out, const void** actor_out) {
    __try {
        const uint8_t* actor = *reinterpret_cast<const uint8_t* const*>(frame + g_L.frame_actor);
        *out = describe_release(g_L, actor, event, sub, shooter, game_count);
        *actor_out = actor;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uint64_t elapsed_ns(const LARGE_INTEGER& a) {
    LARGE_INTEGER b;
    QueryPerformanceCounter(&b);
    return g_freq.QuadPart ? static_cast<uint64_t>((b.QuadPart - a.QuadPart) * 1000000000.0 / g_freq.QuadPart) : 0;
}

bool guarded_phase(KilnCastPhaseFn fn, KilnCastPhase* e, void* user, uint64_t* ns) {
    LARGE_INTEGER a;
    QueryPerformanceCounter(&a);
    bool ok = true;
    __try {
        fn(e, user);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    *ns = elapsed_ns(a);
    return ok;
}

bool guarded_release(KilnCastReleaseFn fn, KilnCastRelease* e, void* user, uint64_t* ns) {
    LARGE_INTEGER a;
    QueryPerformanceCounter(&a);
    bool ok = true;
    __try {
        fn(e, user);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    *ns = elapsed_ns(a);
    return ok;
}

// ---- the mid links (the game's worker thread) ----

void on_state(rsm::tap_castState::ModifyEvent& ev) {
    const PhaseDispatch* d = g_phase.load(std::memory_order_acquire);
    if (!d) return;
    const uint8_t new_state = ev.newState;
    auto* machine = static_cast<uint8_t*>(ev.machine);
    const int old = seh_byte(machine + g_L.sm_state);
    if (old < 0) return;
    const uint32_t phase = phase_of(g_L, static_cast<uint8_t>(old), new_state);
    if (!phase) return;
    auto* params = static_cast<uint8_t*>(ev.params);
    const int type = seh_byte(params + g_L.p_type);
    if (type < 0 || type > 7 || !(d->mask & (1u << type))) return;
    const uintptr_t world = g_api->server_world ? g_api->server_world() : 0;
    if (!server_storage(ev.rowAccessor, world)) {
        c_other.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    KilnCastPhase e;
    if (!seh_describe(phase, new_state, machine, params, static_cast<const uint8_t*>(ev.input), static_cast<int64_t>(ev.now),
                      entity_of(ev.rowAccessor), &e)) {
        if (c_faults.fetch_add(1, std::memory_order_relaxed) < 3) LOGW("a state change could not be read: the game's state stood");
        return;
    }
    uint64_t ns = 0;
    const bool ok = guarded_phase(d->fn, &e, d->user, &ns);
    c_phases.fetch_add(1, std::memory_order_relaxed);
    if (ns > 200000 && c_slow.fetch_add(1, std::memory_order_relaxed) < 5) LOGW("the phase dispatcher took over 0.2 ms");
    if (!ok) {
        if (c_faults.fetch_add(1, std::memory_order_relaxed) < 3) LOGW("the phase dispatcher faulted: the game's state stood");
        return;
    }
    uint8_t decided = new_state;
    bool wrote = false;
    if (!seh_decide(&e, new_state, machine, params, &decided, &wrote)) {
        if (c_faults.fetch_add(1, std::memory_order_relaxed) < 3) LOGW("a decision could not be written: the game's state stood");
        return;
    }
    if (decided != new_state) {
        c_canceled.fetch_add(1, std::memory_order_relaxed);
        ev.newState = decided;
    }
}

void on_impact_count(asu::tap_castImpactCount::ModifyEvent& ev) {
    const ReleaseDispatch* d = g_release.load(std::memory_order_acquire);
    if (!d) return;
    const auto* frame = static_cast<const uint8_t*>(ev.frameBase);
    void* iter = seh_ptr(frame + g_L.frame_iter);
    const uintptr_t world = g_api->server_world ? g_api->server_world() : 0;
    if (!server_storage(iter, world)) {
        c_other.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    KilnCastRelease r;
    const void* actor = nullptr;
    if (!seh_describe_release(frame, static_cast<const uint8_t*>(ev.event), static_cast<const uint8_t*>(ev.subSequence),
                              entity_of(iter), ev.count, &r, &actor)) {
        if (c_faults.fetch_add(1, std::memory_order_relaxed) < 3) LOGW("a SpawnImpact event could not be read: the game's count stood");
        return;
    }
    uint64_t ns = 0;
    const bool ok = guarded_release(d->fn, &r, d->user, &ns);
    c_releases.fetch_add(1, std::memory_order_relaxed);
    if (ns > 200000 && c_slow.fetch_add(1, std::memory_order_relaxed) < 5) LOGW("the release dispatcher took over 0.2 ms");
    if (!ok) {
        if (c_faults.fetch_add(1, std::memory_order_relaxed) < 3) LOGW("the release dispatcher faulted: the game's count stood");
        return;
    }
    const int32_t count = clamp_count(r.count);
    if (count != ev.count) {
        c_rel_changed.fetch_add(1, std::memory_order_relaxed);
        ev.count = count;
    }
    if (refunds(r, count)) kc::cast::waive(actor);
}

// The payer of one PayUsageCost event (actor_pay_usage_cost, after actor_spawn_entity in the same step): a payment of an
// Actor whose release was refused with refund this step does not happen. The Actor is the program iterator's slot; a
// client world's Actor (a host) is another object, so only the server world's waived shooters match.
void on_cost_pay(pay::BeforeEvent& ev) {
    if (g_waivers.n.load(std::memory_order_acquire) == 0) return;
    const void* actor = seh_ptr(static_cast<const uint8_t*>(ev.iterator) + g_pay_actor);
    if (!actor || !g_waivers.has(actor)) return;
    ev.cancel();
    c_skipped.fetch_add(1, std::memory_order_relaxed);
}

void KILN_CALL on_server_pre(const KilnTickInfo*, void*) { g_waivers.clear(); }

// ---- installation (tick thread, under g_mu) ----

struct F {
    const char* type;
    const char* name;
    uint64_t off = 0;
    uint32_t size = 0;
};

bool reflect_all(F* f, size_t n, std::string* detail) {
    const KilnTypesApi* t = kiln::game_enum::types(g_api);
    if (!t) {
        *detail = "kiln.types is not loaded: the fields are read from the build's reflection";
        return false;
    }
    for (size_t i = 0; i < n; ++i)
        if (!reflected_field(t, f[i].type, f[i].name, &f[i].off, &f[i].size)) {
            *detail = std::string(f[i].type) + "." + f[i].name + " is not in this build's reflection (kiln.types)";
            return false;
        }
    return true;
}

bool reflect_phases() {
    if (g_phases_reflected) return true;
    F f[] = {{"keen::ecs::RangedWeapon", "stateMachine"},
             {"keen::ecs::RangedWeapon", "triggerWeaponInstance"},
             {"keen::ecs::RangedWeapon", "triggerAmmunitionInstance"},
             {"keen::ItemInstanceInfo", "itemId"},
             {"keen::ranged_weapon::StateMachine", "currentState"},
             {"keen::ranged_weapon::StateMachine", "stateStartTime"},
             {"keen::ranged_weapon::StateMachine", "weaponParameters"},
             {"keen::ranged_weapon::WeaponParameters", "weaponType"},
             {"keen::ranged_weapon::WeaponParameters", "chargeDuration"},
             {"keen::ranged_weapon::WeaponParameters", "fireDuration"},
             {"keen::ranged_weapon::WeaponParameters", "isChanneling"},
             {"keen::ranged_weapon::Input", "aim"},
             {"keen::ranged_weapon::Input", "charge"},
             {"keen::ranged_weapon::Input", "fire"},
             {"keen::ranged_weapon::Input", "specialAbility"}};
    if (!reflect_all(f, sizeof f / sizeof f[0], &g_phase_detail)) return false;
    // the sizes the reads take: the state and flags are bytes, times 8 bytes, the item id 4; the parameters' place in the
    // machine is the one the game's own code stores at (sigdb combat/cast.sm_params)
    if (f[3].size != 4 || f[4].size != 1 || f[5].size != 8 || f[7].size != 1 || f[8].size != 8 || f[9].size != 8 ||
        f[10].size != 1 || f[11].size != 1 || f[12].size != 1 || f[13].size != 1 || f[14].size != 1 ||
        static_cast<int64_t>(f[6].off) != g_sm_params) {
        g_phase_detail = "the ranged weapon's reflected fields are not the sizes and places kiln.combat.cast reads (kiln.types, sigdb)";
        return false;
    }
    // the states by name (the change into AimAndCharge is a start, AimAndCharge -> Fire a ready, Aim is an abort)
    const KilnTypesApi* t = kiln::game_enum::types(g_api);
    const int64_t st[4] = {kiln::game_enum::value(t, "keen::ranged_weapon::State", "Holster"),
                           kiln::game_enum::value(t, "keen::ranged_weapon::State", "Aim"),
                           kiln::game_enum::value(t, "keen::ranged_weapon::State", "AimAndCharge"),
                           kiln::game_enum::value(t, "keen::ranged_weapon::State", "Fire")};
    for (int64_t v : st)
        if (v < 0 || v > 0xFF) {
            g_phase_detail = "keen::ranged_weapon::State's values are not in this build's reflection (kiln.types)";
            return false;
        }
    g_L.st_holster = static_cast<uint8_t>(st[0]), g_L.st_aim = static_cast<uint8_t>(st[1]);
    g_L.st_charge = static_cast<uint8_t>(st[2]), g_L.st_fire = static_cast<uint8_t>(st[3]);
    g_L.rw_machine = static_cast<uint32_t>(f[0].off);
    g_L.rw_weapon = static_cast<uint32_t>(f[1].off + f[3].off);
    g_L.rw_ammo = static_cast<uint32_t>(f[2].off + f[3].off);
    g_L.sm_state = static_cast<uint32_t>(f[4].off);
    g_L.sm_start = static_cast<uint32_t>(f[5].off);
    g_L.sm_params = static_cast<uint32_t>(f[6].off);
    g_L.p_type = static_cast<uint32_t>(f[7].off);
    g_L.p_charge = static_cast<uint32_t>(f[8].off);
    g_L.p_fire = static_cast<uint32_t>(f[9].off);
    g_L.p_channel = static_cast<uint32_t>(f[10].off);
    g_L.in_aim = static_cast<uint32_t>(f[11].off);
    g_L.in_charge = static_cast<uint32_t>(f[12].off);
    g_L.in_fire = static_cast<uint32_t>(f[13].off);
    g_L.in_special = static_cast<uint32_t>(f[14].off);
    g_phases_reflected = true;
    LOGI("ranged weapon fields from kiln.types: machine +0x%x (state +0x%x, start +0x%x, parameters +0x%x), weapon +0x%x, ammunition +0x%x",
         g_L.rw_machine, g_L.sm_state, g_L.sm_start, g_L.sm_params, g_L.rw_weapon, g_L.rw_ammo);
    return true;
}

bool reflect_release() {
    if (g_release_reflected) return true;
    F f[] = {{"keen::ecs::Actor", "currentAction"},
             {"keen::actor::ActionSequence", "triggerContext"},
             {"keen::actor::ActionSequenceTriggerContext", "sequenceRuntimeId"},
             {"keen::actor::SequenceRuntimeId", "sequenceId"},
             {"keen::actor::ActionSequenceTriggerContext", "usedItem"},
             {"keen::actor::ActionSequenceTriggerContext", "usedAmmunition"},
             {"keen::ItemInstanceInfo", "itemId"},
             {"keen::actor::SpawnImpact", "impact"},
             {"keen::actor::SpawnImpact", "spawnTransform"},
             {"keen::actor::SpawnImpact", "useTargetingPosition"}};
    if (!reflect_all(f, sizeof f / sizeof f[0], &g_release_detail)) return false;
    const KilnTypesApi* t = kiln::game_enum::types(g_api);
    const uint32_t stride = kiln::game_enum::type_size(t, "keen::BlobVariant<keen::SequenceEvent>");
    if (f[3].size != 4 || f[6].size != 4 || f[7].size != 16 || f[8].size != 1 || f[9].size != 1 || stride < 8) {
        g_release_detail = "the SpawnImpact event's reflected fields are not the sizes kiln.combat.cast reads (kiln.types)";
        return false;
    }
    g_L.trigger = static_cast<uint32_t>(f[0].off + f[1].off);
    g_L.t_sequence = static_cast<uint32_t>(f[2].off + f[3].off);
    g_L.t_used_item = static_cast<uint32_t>(f[4].off + f[6].off);
    g_L.t_used_ammo = static_cast<uint32_t>(f[5].off + f[6].off);
    g_L.ev_impact = static_cast<uint32_t>(f[7].off);
    g_L.ev_transform = static_cast<uint32_t>(f[8].off);
    g_L.ev_targeting = static_cast<uint32_t>(f[9].off);
    g_L.variant_size = stride;
    g_release_reflected = true;
    LOGI("SpawnImpact fields from kiln.types: trigger +0x%x, impact +0x%x, spawnTransform +0x%x, header %u bytes", g_L.trigger,
         g_L.ev_impact, g_L.ev_transform, g_L.variant_size);
    return true;
}

bool install_phases() {
    if (g_phases_installed.load()) return true;
    gf::Subscription s = rsm::tap_castState::modify<&on_state>(g_owner, 0, KILN_GF_SUB_CHECKED, "combat/CastState");
    if (!s) {
        LOGW("tap combat/CastState failed (status %d)", static_cast<int>(s.status()));
        g_phase_detail = "the ranged state machine's link could not be installed (kiln.log)";
        return false;
    }
    (void)s.detach();  // kept for the process (revoked on owner retirement)
    g_phase_detail.clear();
    g_phases_installed.store(true);
    LOGI("state link in at %p", reinterpret_cast<void*>(rsm::tap_castState::address()));
    return true;
}

bool install_refunds_locked() {
    if (g_refunds_installed.load()) return true;
    if (!g_refunds_available) return false;
    gf::Subscription s = pay::before<&on_cost_pay>(g_owner, 0, KILN_GF_SUB_CHECKED, "combat/CostPay");
    if (!s) {
        LOGW("link combat/CostPay failed (status %d): refused releases are paid", static_cast<int>(s.status()));
        g_refund_detail = "the payment link could not be installed (kiln.log): refused releases are paid";
        return false;
    }
    (void)s.detach();
    g_refund_detail.clear();
    g_refunds_installed.store(true);
    LOGI("payment link in at %p (refunds)", reinterpret_cast<void*>(pay::address()));
    return true;
}

bool install_release() {
    if (g_release_installed.load()) return true;
    gf::Subscription s = asu::tap_castImpactCount::modify<&on_impact_count>(g_owner, 0, KILN_GF_SUB_CHECKED, "combat/CastImpactCount");
    if (!s) {
        LOGW("tap combat/CastImpactCount failed (status %d)", static_cast<int>(s.status()));
        g_release_detail = "the SpawnImpact count link could not be installed (kiln.log)";
        return false;
    }
    (void)s.detach();
    g_release_detail.clear();
    g_release_installed.store(true);
    LOGI("SpawnImpact link in at %p", reinterpret_cast<void*>(asu::tap_castImpactCount::address()));
    return true;
}

// ---- the table ----
KilnResult KILN_CALL t_set_phase_dispatcher(KilnCastPhaseFn fn, void* user, uint32_t mask) {
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    if (!g_phases_available) return KILN_ERR_UNAVAILABLE;
    if (!fn) {
        g_phase.store(nullptr, std::memory_order_release);
        return KILN_OK;
    }
    std::lock_guard lock(g_mu);
    if (!reflect_phases() || !install_phases()) return KILN_ERR_UNAVAILABLE;
    // kept for the process: a call in flight may still read the one it loaded (dispatchers change a handful of times)
    g_phase.store(new PhaseDispatch{fn, user, mask & 0x7u}, std::memory_order_release);
    return KILN_OK;
}

KilnResult KILN_CALL t_set_release_dispatcher(KilnCastReleaseFn fn, void* user) {
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    if (!g_release_available) return KILN_ERR_UNAVAILABLE;
    if (!fn) {
        g_release.store(nullptr, std::memory_order_release);
        return KILN_OK;
    }
    std::lock_guard lock(g_mu);
    if (!reflect_release() || !install_release()) return KILN_ERR_UNAVAILABLE;
    g_release.store(new ReleaseDispatch{fn, user}, std::memory_order_release);
    (void)install_refunds_locked();  // off: the status says why; the releases work, a refused one is paid
    return KILN_OK;
}

KilnResult KILN_CALL t_status(KilnCastStatus* out) {
    if (!out || out->size < sizeof(KilnCastStatus)) return KILN_ERR_INVALID_ARGUMENT;
    *out = KilnCastStatus{};
    out->size = sizeof *out;
    out->phases_available = g_phases_available;
    out->phases_installed = g_phases_installed.load();
    out->release_available = g_release_available;
    out->release_installed = g_release_installed.load();
    out->refunds_available = g_refunds_available;
    out->refunds_installed = g_refunds_installed.load();
    out->phases = c_phases.load(), out->canceled = c_canceled.load(), out->releases = c_releases.load();
    out->releases_changed = c_rel_changed.load(), out->other_world = c_other.load(), out->faults = c_faults.load();
    out->slow = c_slow.load();
    out->refunds = c_refunds.load(), out->payments_skipped = c_skipped.load(), out->refunds_lost = c_refunds_lost.load();
    std::lock_guard lock(g_mu);
    std::string d = g_phase_detail;
    for (const std::string* x : {&g_release_detail, &g_refund_detail})
        if (!x->empty()) d += (d.empty() ? "" : "; ") + *x;
    std::snprintf(out->detail, sizeof out->detail, "%s", d.c_str());
    return KILN_OK;
}

const KilnCombatCastApi kTable = {{sizeof(KilnCombatCastApi), KILN_COMBAT_CAST_VERSION}, &t_set_phase_dispatcher,
                                  &t_set_release_dispatcher, &t_status};

bool cst(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }

bool resolve_common(std::string* detail) {
    if (!cst("world.storage", &g_world_storage) || !cst("storage.kind", &g_storage_kind) || g_world_storage <= 0 || g_storage_kind < 0) {
        *detail = "the server-world check's constants (world.storage, storage.kind) are missing";
        return false;
    }
    if (!gf::items::jobStorage::is_resolved() || !gf::world::currentEntityId::is_resolved() || !g_api->server_world) {
        *detail = "the server-world check (items/JobStorage, world/CurrentEntityId) is not available on this build";
        return false;
    }
    return true;
}

bool resolve_phases() {
    if (!g_api->feature(KilnStr{kRowPhases, sizeof kRowPhases - 1})) {
        g_phase_detail = "sigdb combat.cast did not resolve on this build (the ranged weapon state machine's join)";
        return false;
    }
    if (!cst("combat/cast.sm_params", &g_sm_params) || g_sm_params <= 0 || g_sm_params > 0x7F) {
        g_phase_detail = "sigdb constant combat/cast.sm_params is missing";
        return false;
    }
    if (!rsm::tap_castState::is_resolved()) {
        g_phase_detail = "the ranged state machine's site is missing";
        return false;
    }
    return resolve_common(&g_phase_detail);
}

bool resolve_release() {
    if (!g_api->feature(KilnStr{kRowRelease, sizeof kRowRelease - 1})) {
        g_release_detail = "sigdb combat.cast_release did not resolve on this build (items/ActorSpawnUpdate's SpawnImpact count)";
        return false;
    }
    int64_t actor = 0, iter = 0;
    if (!cst("combat/cast.actor", &actor) || !cst("combat/cast.iter", &iter) || actor <= 0 || iter <= 0 || actor == iter) {
        g_release_detail = "items/ActorSpawnUpdate's frame slots on this build are not the layout kiln.combat.cast reads";
        return false;
    }
    g_L.frame_actor = static_cast<int32_t>(actor);
    g_L.frame_iter = static_cast<int32_t>(iter);
    if (!asu::tap_castImpactCount::is_resolved()) {
        g_release_detail = "the SpawnImpact count site is missing";
        return false;
    }
    return resolve_common(&g_release_detail);
}

bool resolve_refunds() {
    if (!g_api->feature(KilnStr{kRowRefund, sizeof kRowRefund - 1})) {
        g_refund_detail = "sigdb combat.cast_refund did not resolve on this build (the cost payer's call): refused releases are paid";
        return false;
    }
    if (!cst("combat/cast.pay_actor", &g_pay_actor) || g_pay_actor < 0 || g_pay_actor > 0x138) {
        g_refund_detail = "sigdb constant combat/cast.pay_actor is missing: refused releases are paid";
        return false;
    }
    if (!pay::is_resolved()) {
        g_refund_detail = "the cost payer (combat/CostPay) is missing: refused releases are paid";
        return false;
    }
    return true;
}

void report(const char* row, size_t n, bool ok, const std::string& detail, const char* text_ok) {
    const auto* caps = static_cast<const KilnCapsApi*>(g_api->service(KilnStr{KILN_CAPS_SERVICE, std::strlen(KILN_CAPS_SERVICE)}, 1));
    if (!caps || !caps->report) return;
    const std::string text = ok ? text_ok : detail;
    caps->report(g_owner, KilnStr{row, n}, ok ? KILN_CAP_AVAILABLE : KILN_CAP_UNAVAILABLE,
                 ok ? KILN_CAP_REASON_NONE : KILN_CAP_REASON_SYMBOL_MISSING, KilnStr{text.data(), text.size()});
}

}  // namespace

namespace kc::cast {

void boot(const KilnApi* api, KilnOwner owner) {
    g_api = api;
    g_owner = owner;
    gf::bind_from(api);
    QueryPerformanceFrequency(&g_freq);
    {
        std::lock_guard lock(g_mu);
        g_phases_available = resolve_phases();
        g_release_available = resolve_release();
        g_refunds_available = resolve_refunds();
    }
    // the waivers live for one server step: Pre (no job runs) starts the next one empty
    KilnHandle h = 0;
    if (g_refunds_available) api->subscribe_tick(owner, KILN_TICK_PRE, &on_server_pre, nullptr, &h);
    LOGI("phases %s%s%s; SpawnImpact releases %s%s%s; links go in with the first handler", g_phases_available ? "resolved" : "off",
         g_phases_available ? "" : ": ", g_phase_detail.c_str(), g_release_available ? "resolved" : "off",
         g_release_available ? "" : ": ", g_release_detail.c_str());
    report(kRowPhases, sizeof kRowPhases - 1, g_phases_available, g_phase_detail,
           "a ranged cast's start and ready can be refused or retimed (the server world's ranged weapon state machine)");
    report(kRowRelease, sizeof kRowRelease - 1, g_release_available, g_release_detail,
           "a sequence's SpawnImpact releases can be refused (the server world's actor sequence spawner)");
    report(kRowRefund, sizeof kRowRefund - 1, g_refunds_available, g_refund_detail,
           "a refused release's costs of the same step can be given back (the server world's cost payer)");
    // published even when off: set_* answer UNAVAILABLE and status says why
    api->register_service(owner, KilnStr{KILN_COMBAT_CAST_SERVICE, std::strlen(KILN_COMBAT_CAST_SERVICE)}, &kTable);
}

}  // namespace kc::cast

namespace kc::cast {

// kiln.combat.release's and this service's release dispatchers: the payment link, once (tick thread).
bool install_refunds() {
    std::lock_guard lock(g_mu);
    return install_refunds_locked();
}

// A refused release with refund (the workers that run actor_spawn_entity): the Actor's payments of this step are skipped.
void waive(const void* actor) {
    if (!actor || !g_refunds_installed.load(std::memory_order_acquire)) return;
    const int r = g_waivers.add(actor);
    if (r > 0) {
        c_refunds.fetch_add(1, std::memory_order_relaxed);
    } else if (r < 0 && c_refunds_lost.fetch_add(1, std::memory_order_relaxed) < 3) {
        LOGW("more than %u shooters refused with refund in one step: the rest are paid", kWaivers);
    }
}

}  // namespace kc::cast
