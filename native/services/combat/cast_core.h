// SPDX-License-Identifier: MIT
// gate: binder creatureState (kiln.combat.cast: what cast.cpp's two mid links read and write: the ranged state machine's new
// state and the charge parameters, and a SpawnImpact event's rolled count; and the payments its payment link skips; decided
// by Kiln.Abilities' SpellEvents handlers, not game data a mod writes)
// kiln.combat.cast (native/core/abi/services/kiln_combat_cast.h; Kiln.Abilities' SpellEvents.OnCastStart / OnCastReady /
// OnCast): pure logic, host-tested by tests/cast_test.cpp over fake memory, no game. The game side (sigdb, the links, the
// table, SEH) is cast.cpp. Sites (sigdb/symbols/server.d/combat-cast.json):
//   state  the join of the ranged weapon state machine (keen::ranged_weapon, S 0x21499e / C 0x47e96e), before
//          `movzx ecx,[rsi]; cmp al,cl`: al = the new state, rsi = the StateMachine (RangedWeapon +0), rdi = the Input,
//          r14 = the new WeaponParameters, rbx = now, r12 = the update's row accessor (the caller's, preserved).
//   impact the return of RollCount in items/ActorSpawnUpdate's SpawnImpact branch: eax = the count, rsi = the event's
//          data, rdi = the playing sub-sequence, rbp = the frame (the Actor and the program iterator in its slots).
#pragma once
#include <atomic>
#include <cstdint>
#include <cstring>

#include "services/kiln_combat_cast.h"
#include "services/kiln_types.h"

namespace kc::cast {

// A field of a reflected struct, its own or a base's (keen::ecs::Actor's currentAction is its base BaseActor's; a base is
// at offset 0, single inheritance). *size: the field's type size, typedefs followed.
inline bool reflected_field(const KilnTypesApi* t, const char* type, const char* name, uint64_t* offset, uint32_t* size) {
    if (!t || !t->type_by_name || !t->type_info || !t->type_field || !type || !name) return false;
    const auto strip = [&](const KilnType* ty, KilnTypeInfo* info) -> const KilnType* {
        for (int i = 0; ty && i < 8; ++i) {
            *info = KilnTypeInfo{};
            info->size = sizeof *info;
            if (t->type_info(ty, info) != KILN_OK) return nullptr;
            if (info->kind != KILN_TYPE_TYPEDEF) return ty;
            ty = info->inner;
        }
        return nullptr;
    };
    const size_t n = std::strlen(name);
    const KilnType* st = t->type_by_name(KilnStr{type, std::strlen(type)});
    for (int depth = 0; st && depth < 8; ++depth) {
        KilnTypeInfo ti{};
        st = strip(st, &ti);
        if (!st || ti.kind != KILN_TYPE_STRUCT) return false;
        for (uint32_t i = 0; i < ti.field_count; ++i) {
            KilnTypeField f{};
            if (t->type_field(st, i, &f) != KILN_OK || !f.name.ptr || f.name.len != n || std::memcmp(f.name.ptr, name, n) != 0)
                continue;
            KilnTypeInfo fi{};
            if (!strip(f.type, &fi)) return false;
            *offset = f.offset;
            *size = fi.type_size;
            return true;
        }
        st = ti.inner;
    }
    return false;
}

// Where the reads are, per build (kiln.types and sigdb).
struct Layout {
    // keen::ranged_weapon::State's values by name (kiln.types): Holster, Aim, AimAndCharge, Fire
    uint8_t st_holster = 0, st_aim = 0, st_charge = 0, st_fire = 0;
    // keen::ecs::RangedWeapon (the state machine is its first field: rsi at the state site)
    uint32_t rw_machine = 0;     // RangedWeapon.stateMachine
    uint32_t rw_weapon = 0;      // RangedWeapon.triggerWeaponInstance + ItemInstanceInfo.itemId
    uint32_t rw_ammo = 0;        // RangedWeapon.triggerAmmunitionInstance + ItemInstanceInfo.itemId
    // keen::ranged_weapon::StateMachine
    uint32_t sm_state = 0, sm_start = 0, sm_params = 0;
    // keen::ranged_weapon::WeaponParameters
    uint32_t p_type = 0, p_charge = 0, p_fire = 0, p_channel = 0;
    // keen::ranged_weapon::Input
    uint32_t in_aim = 0, in_charge = 0, in_fire = 0, in_special = 0;
    // the SpawnImpact site: the frame's slots (sigdb) and the Actor's trigger context, the event's fields (kiln.types)
    int32_t frame_actor = 0;     // rbp displacement of the Actor component pointer
    int32_t frame_iter = 0;      // rbp displacement of the program iterator (the update's first argument's home)
    uint32_t trigger = 0;        // Actor.currentAction + ActionSequence.triggerContext
    uint32_t t_sequence = 0;     // ... sequenceRuntimeId.sequenceId
    uint32_t t_used_item = 0;    // ... usedItem.itemId
    uint32_t t_used_ammo = 0;    // ... usedAmmunition.itemId
    uint32_t ev_impact = 0;      // SpawnImpact.impact (16 bytes, the program reference)
    uint32_t ev_transform = 0;   // SpawnImpact.spawnTransform (u8)
    uint32_t ev_targeting = 0;   // SpawnImpact.useTargetingPosition (u8)
    uint32_t variant_size = 0;   // keen::BlobVariant<keen::SequenceEvent> (the events' header stride)
};

constexpr int32_t kMaxCount = 255;  // the event's own 8-bit count fields: the most the game's data can ask of the loop
constexpr uint32_t kMaxEvents = 4096;

inline int32_t clamp_count(int32_t v) { return v < 0 ? 0 : v > kMaxCount ? kMaxCount : v; }

// The phase a change of state is, or 0 when it is none Kiln dispatches.
inline uint32_t phase_of(const Layout& L, uint8_t old_state, uint8_t new_state) {
    if (old_state == new_state) return 0;
    if (new_state == L.st_charge) return KILN_CAST_START;
    if (old_state == L.st_charge && new_state == L.st_fire) return KILN_CAST_READY;
    return 0;
}

inline int64_t rd64(const uint8_t* p) {
    int64_t v;
    std::memcpy(&v, p, 8);
    return v;
}
inline uint32_t rd32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

// Whether the game copies the new parameters into the machine on this change (S 0x2149a9..0x2149cc): from Holster, to a
// lower state, or a special ability's Fire. Aim -> AimAndCharge keeps the copy latched at Holster -> Aim.
inline bool latches_fresh(const Layout& L, uint8_t old_state, uint8_t new_state, bool special) {
    return old_state == L.st_holster || new_state < old_state || (special && new_state == L.st_fire);
}

// The parameters a phase reports and compares with: what the charge will run with (START) or ran with (READY).
inline const uint8_t* effective_params(const Layout& L, uint32_t phase, uint8_t old_state, uint8_t new_state, const uint8_t* machine,
                                       const uint8_t* params) {
    return phase == KILN_CAST_START && latches_fresh(L, old_state, new_state, false) ? params : machine + L.sm_params;
}

// The record of a change at the state site. `machine` is the StateMachine (rsi), `params` the new parameters (r14),
// `input` the Input (rdi). The RangedWeapon is machine - rw_machine.
inline KilnCastPhase describe(const Layout& L, uint32_t phase, uint8_t new_state, const uint8_t* machine, const uint8_t* params,
                              const uint8_t* input, int64_t now, uint32_t caster) {
    KilnCastPhase e{};
    e.size = sizeof e;
    e.phase = phase;
    e.caster = caster;
    const uint8_t* rw = machine - L.rw_machine;
    e.weapon = rd32(rw + L.rw_weapon);
    e.ammo = rd32(rw + L.rw_ammo);
    e.weapon_type = params[L.p_type];
    e.old_state = machine[L.sm_state];
    e.new_state = new_state;
    e.channeling = params[L.p_channel] != 0;
    e.input = (input[L.in_aim] ? KILN_CAST_INPUT_AIM : 0u) | (input[L.in_charge] ? KILN_CAST_INPUT_CHARGE : 0u) |
              (input[L.in_fire] ? KILN_CAST_INPUT_FIRE : 0u) | (input[L.in_special] ? KILN_CAST_INPUT_SPECIAL : 0u);
    e.decision = KILN_CAST_GO;
    e.now = now;
    e.state_start = rd64(machine + L.sm_start);
    // the parameters the charge uses: a START reports what the game is about to use (the fresh ones when it latches them,
    // else its latched copy); a READY the latched ones the charge ran with
    const uint8_t* p = effective_params(L, phase, machine[L.sm_state], new_state, machine, params);
    e.charge_ns = rd64(p + L.p_charge);
    e.fire_ns = rd64(p + L.p_fire);
    return e;
}

// Where the game goes when it refuses a cast's input (it cannot be paid for: the charge and fire inputs are off): Aim while
// the player aims, else Holster. From Aim or Holster that is (nearly always) where the machine was; after a cast (Fire,
// FireEaseOut) it is where the button let go leads. A refused start and an aborted ready go there.
inline uint8_t refused_state(const Layout& L, const KilnCastPhase& e) { return (e.input & KILN_CAST_INPUT_AIM) ? L.st_aim : L.st_holster; }

// After the dispatcher: the state for al. A START that goes ahead writes changed durations into both the new parameters
// and the latched copy (the game latches the new ones only from Holster or to a lower state; from Aim it keeps its copy),
// never a negative one. True in *wrote when a duration was written.
inline uint8_t decide(const Layout& L, const KilnCastPhase& e, uint8_t new_state, uint8_t* machine, uint8_t* params, bool* wrote) {
    *wrote = false;
    const uint8_t old_state = machine[L.sm_state];
    if (e.phase == KILN_CAST_START) {
        if (e.decision == KILN_CAST_CANCEL) return refused_state(L, e);
        // only what a handler changed is written, into both copies (the game reads whichever it latches)
        const int64_t charge = e.charge_ns < 0 ? 0 : e.charge_ns, fire = e.fire_ns < 0 ? 0 : e.fire_ns;
        const uint8_t* p = effective_params(L, e.phase, old_state, new_state, machine, params);
        if (charge != rd64(p + L.p_charge)) {
            std::memcpy(params + L.p_charge, &charge, 8);
            std::memcpy(machine + L.sm_params + L.p_charge, &charge, 8);
            *wrote = true;
        }
        if (fire != rd64(p + L.p_fire)) {
            std::memcpy(params + L.p_fire, &fire, 8);
            std::memcpy(machine + L.sm_params + L.p_fire, &fire, 8);
            *wrote = true;
        }
        return new_state;
    }
    if (e.phase == KILN_CAST_READY) {
        if (e.decision == KILN_CAST_CANCEL) return old_state;
        if (e.decision == KILN_CAST_ABORT) return refused_state(L, e);
    }
    return new_state;
}

// The refused releases of one server step whose shooters' payments the payment link skips (cast.cpp): Actor pointers,
// added on the workers that run actor_spawn_entity, read on those that run actor_pay_usage_cost after it, cleared in Pre
// (no job runs then). `n` counts the slots taken this step; a slot is written after it is taken, and every add of a step
// happens before every read of it (the two programs are ordered). kWaivers is a buffer bound, not a rule: distinct
// shooters refused with refund in one step (a waiver past it is counted in refunds_lost and paid).
constexpr uint32_t kWaivers = 256;
struct Waivers {
    std::atomic<uint32_t> n{0};
    std::atomic<const void*> actor[kWaivers] = {};

    // true when actor is waived this step (the payment link's question): one load while nothing is waived
    bool has(const void* a) const {
        const uint32_t k = n.load(std::memory_order_acquire);
        if (k == 0 || !a) return false;
        const uint32_t m = k < kWaivers ? k : kWaivers;
        for (uint32_t i = 0; i < m; ++i)
            if (actor[i].load(std::memory_order_acquire) == a) return true;
        return false;
    }
    // 1: waived now, 0: already waived this step, -1: the table is full (paid)
    int add(const void* a) {
        if (!a) return 0;
        if (has(a)) return 0;
        const uint32_t i = n.fetch_add(1, std::memory_order_acq_rel);
        if (i >= kWaivers) return -1;
        actor[i].store(a, std::memory_order_release);
        return 1;
    }
    // Pre: a new step
    void clear() {
        const uint32_t k = n.exchange(0, std::memory_order_acq_rel);
        const uint32_t m = k < kWaivers ? k : kWaivers;
        for (uint32_t i = 0; i < m; ++i) actor[i].store(nullptr, std::memory_order_relaxed);
    }
};

// Whether the handlers refused a SpawnImpact release that would have spawned and asked for its costs back.
inline bool refunds(const KilnCastRelease& r, int32_t decided_count) { return r.refund != 0 && decided_count == 0 && r.game_count > 0; }

// The k-th of its kind: the index of `event` (its data) among the sub-sequence's events of the same type, in the list's
// order. The sub-sequence starts with its SequenceEvents, a BlobArray {i32 offset from itself, u32 count} of BlobVariant
// headers {u32 type hash, i32 data offset from the header's +4, ...}, `stride` bytes apart. -1 when not found.
inline int32_t event_index(const uint8_t* sub, const uint8_t* event, uint32_t stride) {
    if (!sub || !event || stride < 8) return -1;
    int32_t off = 0;
    uint32_t count = 0;
    std::memcpy(&off, sub, 4);       // kiln-game-value: not a game value: the engine's BlobArray {i32 offset, u32 count}
    std::memcpy(&count, sub + 4, 4); // kiln-game-value: not a game value: the engine's BlobArray {i32 offset, u32 count}
    if (!off || !count || count > kMaxEvents) return -1;
    const uint8_t* first = sub + off;
    uint32_t type = 0, at = 0;
    bool found = false;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* h = first + static_cast<size_t>(i) * stride;
        int32_t rel = 0;
        std::memcpy(&rel, h + 4, 4);  // kiln-game-value: not a game value: the engine's BlobVariant {u32 type, i32 offset from +4}
        if (rel && h + 4 + rel == event) {
            std::memcpy(&type, h, 4);
            at = i;
            found = true;
            break;
        }
    }
    if (!found) return -1;
    int32_t k = 0;
    for (uint32_t i = 0; i < at; ++i) {
        uint32_t t = 0;
        std::memcpy(&t, first + static_cast<size_t>(i) * stride, 4);
        if (t == type) ++k;
    }
    return k;
}

// The release record at the SpawnImpact site. actor may be null (then the trigger fields stay 0).
inline KilnCastRelease describe_release(const Layout& L, const uint8_t* actor, const uint8_t* event, const uint8_t* sub,
                                        uint32_t shooter, int32_t game_count) {
    KilnCastRelease r{};
    r.size = sizeof r;
    r.shooter = shooter;
    r.game_count = r.count = game_count;
    r.event_index = -1;
    if (actor) {
        const uint8_t* t = actor + L.trigger;
        r.sequence = rd32(t + L.t_sequence);
        r.weapon = rd32(t + L.t_used_item);
        r.ammo = rd32(t + L.t_used_ammo);
    }
    std::memcpy(r.program, event + L.ev_impact, 16);
    r.spawn_transform = event[L.ev_transform];
    if (event[L.ev_targeting]) r.flags |= KILN_CAST_RELEASE_TARGETING;
    if (sub) {
        r.event_index = event_index(sub, event, L.variant_size);
        if (r.event_index >= 0) r.flags |= KILN_CAST_RELEASE_INDEX_KNOWN;
    }
    return r;
}

}  // namespace kc::cast
