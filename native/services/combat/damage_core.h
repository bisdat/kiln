// SPDX-License-Identifier: MIT
// gate: binder creatureState (kiln.combat.damage: what damage.cpp's mid links inside applyDamage read, and the pending hits of the conclusion it writes, D7; see damage.cpp)
// kiln.combat.damage (native/core/abi/services/kiln_combat_damage.h): the four mid sites inside the game's applyDamage, the
// parts they read, and the dispatch at the point a hit lands. Pure: host-tested by tests/damage_test.cpp over a fake frame
// and a fake pending list, no game. The game side (sigdb, links, the table) is damage.cpp; combat.cpp's conclusion hook
// calls land(). Evidence: docs/re/combat.md "Damage computation".
//
// One applyDamage call passes the sites in this order on one thread (the frame pointer rbp ties them together):
//   raw    after the raw sum:   [rbp+vec_b] = the Damage config (13 floats), eax = its sum; AttackMod's float* at
//                               [rbp+attack_mod] (used when the byte [rbp+attack_mod_off] is 0)
//   hit    after the hit sum:   [rbp+vec_a] = hit, [rbp+vec_b] = base, eax = hit sum; xmm11 crit chance, xmm13 crit
//                               factor, xmm14 weapon scale, xmm15 stat scale; [rbp+healing] byte
//   target before the target:   [rbp+vec_a] = hit + crit + backstab increments
//   final  after the final sum: eax = final sum, [rbp+vec_a] = final, [rbp+vec_b] = after susceptibility; [rsp+crit] crit
//                               byte, [rsp+immune] immune byte; r12d root source, r15d target, sil attack category;
//                               [rbp+ctx] = NativeCtx* (impact id, program id)
// final reads the call's parts; the allocation handoff binds them to their pending slot in the Stash (nothing in the game is written there). The game then pushes the call's
// pending hit. In the same step impact_hit_conclusion takes the pending list; before it does, land() picks the hits it will
// apply (per merge group the largest abs(healthChange), the first of equals; never a repeat it skips), finds each one's
// parts, runs the dispatcher and writes the decided amount and crit flag into every pending hit of the group.
#pragma once
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "hold_filter.h"
#include "services/kiln_combat_damage.h"
#include "services/kiln_hooks.h"

namespace kc::damage {

constexpr uint32_t kTypes = KILN_DAMAGE_TYPES;
constexpr size_t kStashMax = 4096;      // parts kept per step (a step computes far fewer hits)

// sigdb's frame slots: signed displacements from rbp (vec_a, vec_b, raw, attack_mod, attack_mod_off, healing, ctx) or
// rsp (crit, immune), and offsets into the NativeCtx (ctx_impact, ctx_program).
struct Layout {
    int32_t vec_a = 0, vec_b = 0, raw = 0, attack_mod = 0, attack_mod_off = 0, healing = 0, ctx = 0;
    int32_t crit = 0, immune = 0, ctx_impact = 0, ctx_program = 0;
    uint32_t player_limit = 0;  // sigdb: the operand of (rootSource - 1) <= limit
};
// A disp8 hole (sigdb d8, 0..255) as the signed displacement the instruction means.
inline int32_t disp8(int64_t v) {
    return v >= 128 && v <= 255 ? static_cast<int32_t>(v) - 256 : static_cast<int32_t>(v);  // kiln-game-value: not a game value: an x86 disp8's sign
}

// The pending hit record as kiln.combat reads it (its H: size, kind, flags, healthChange and the entity fields of
// HitFields captured by sigdb; ignoreConsecutive its HitOffsets) and the HitEventFlags bits damage.cpp reads from kiln.types
// (keen::ecs::HitEventFlags WasBlocked, WasCrit, WasImmune, WasBackstab, WasVisceral). Zero until set: a record of no size,
// or whose entity fields are not inside it, is never read.
struct HitLayout : HitFields {
    int64_t size = 0, kind = 0, flags = 0, health_change = 0, ignore_consecutive = 0;
    uint32_t blocked = 0, crit = 0, immune = 0, backstab = 0, visceral = 0;
};

enum : uint32_t { kSeenRaw = 1, kSeenHit = 2, kSeenTarget = 4 };

// One call's parts between its sites (thread-local in damage.cpp).
struct Stage {
    uintptr_t frame = 0;  // rbp of the call that filled it
    uint32_t seen = 0;
    float raw[kTypes] = {}, base[kTypes] = {}, hit[kTypes] = {}, pre[kTypes] = {};
    float attack_mod = 1.f, stat = 1.f, weapon = 1.f, chance = 0.f, factor = 1.f;
    int32_t raw_amount = 0, hit_amount = 0;
    uint8_t healing = 0;
};

// The original winning vector, carried with a held hit into its next-Pre event. No game record or old combat ABI grows.
struct Landing {
    uint64_t group = 0;
    uint32_t program_id = 0;
    float final_value[kTypes] = {};
};
using Landings = std::vector<Landing>;

struct Dispatch {
    KilnDamageFn fn = nullptr;
    void* user = nullptr;
};

struct Counters {
    std::atomic<uint64_t> computed{0}, dispatched{0}, repeats{0}, unmatched{0}, amount_changed{0}, crit_changed{0},
        partial{0}, faults{0}, slow{0}, stash_full{0};
};

// The parts of this step's applyDamage calls, from the impact threads until the conclusion takes them.
class Stash {
public:
    void put(const KilnDamageHit& h) {
        std::lock_guard lock(mu_);
        if (items_.size() < kStashMax) items_.push_back(h);
        else ++full_;
    }
    std::vector<KilnDamageHit> take() {
        std::lock_guard lock(mu_);
        std::vector<KilnDamageHit> out;
        out.swap(items_);
        return out;
    }
    uint64_t full() const {
        std::lock_guard lock(mu_);
        return full_;
    }

private:
    mutable std::mutex mu_;
    std::vector<KilnDamageHit> items_;
    uint64_t full_ = 0;
};

// Runs fn(hit, user); false when it faulted (damage.cpp wraps it in SEH; the host test calls it directly).
using GuardedCall = bool (*)(KilnDamageFn fn, KilnDamageHit* hit, void* user, uint64_t* elapsed_ns);

// The items an entity was made with (kiln.spawn's owner_items in damage.cpp; a fake in the host test): false, both 0, when
// unknown. Called on the conclusion's worker thread for each hit that goes to the dispatcher (since 0.2.0-dev.32.37).
using ItemsOf = bool (*)(uint32_t entity, uint32_t* weapon, uint32_t* ammunition);

inline float xmm_float(const KilnXmm& x) {
    float f;
    std::memcpy(&f, x.bytes, sizeof f);
    return f;
}
inline uint8_t* at(uintptr_t base, int32_t disp) { return reinterpret_cast<uint8_t*>(base + static_cast<intptr_t>(disp)); }
inline void read_vec(float* out, uintptr_t base, int32_t disp) { std::memcpy(out, at(base, disp), kTypes * sizeof(float)); }
template <class T>
inline T field(const uint8_t* rec, int64_t off) {
    T v;
    std::memcpy(&v, rec + off, sizeof v);
    return v;
}
template <class T>
inline void put_field(uint8_t* rec, int64_t off, T v) { std::memcpy(rec + off, &v, sizeof v); }

// --------------------------------------------------------------------------------------------------- the sites --

inline void on_raw(Stage& st, const KilnRegisters& r, const Layout& L) {
    st = Stage{};
    st.frame = r.rbp;
    read_vec(st.raw, r.rbp, L.vec_b);
    st.raw_amount = static_cast<int32_t>(static_cast<uint32_t>(r.rax));
    float* mod = nullptr;
    std::memcpy(&mod, at(r.rbp, L.attack_mod), sizeof mod);
    if (*at(r.rbp, L.attack_mod_off) == 0 && mod) st.attack_mod = *mod;  // the game's own test before its AttackMod step
    st.seen = kSeenRaw;
}

inline void on_hit(Stage& st, const KilnRegisters& r, const Layout& L) {
    if (st.frame != r.rbp) {  // no raw stage of this call (a link installed in between, or another call's leftovers)
        st = Stage{};
        st.frame = r.rbp;
    }
    read_vec(st.hit, r.rbp, L.vec_a);
    read_vec(st.base, r.rbp, L.vec_b);
    st.hit_amount = static_cast<int32_t>(static_cast<uint32_t>(r.rax));
    st.chance = xmm_float(r.xmm11);
    st.factor = xmm_float(r.xmm13);
    st.weapon = xmm_float(r.xmm14);
    st.stat = xmm_float(r.xmm15);
    st.healing = *at(r.rbp, L.healing) != 0;
    st.seen |= kSeenHit;
}

inline void on_target(Stage& st, const KilnRegisters& r, const Layout& L) {
    if (st.frame != r.rbp || !(st.seen & kSeenHit)) return;
    read_vec(st.pre, r.rbp, L.vec_a);
    st.seen |= kSeenTarget;
}

// The final site: the call's parts as a KilnDamageHit (amount and crit as the computation left them; land() puts the
// pending hit's in). False, and nothing filled, without the hit stage of this same call. The stage is consumed.
inline bool on_final(Stage& st, const KilnRegisters& r, const Layout& L, KilnDamageHit* out) {
    const bool mine = st.frame == r.rbp && (st.seen & kSeenHit);
    const uint32_t seen = st.seen;
    st.seen = 0, st.frame = 0;
    if (!mine) return false;
    KilnDamageHit h{};
    h.size = sizeof h;
    const bool immune = *at(r.rsp, L.immune) != 0;
    const auto attacker = static_cast<uint32_t>(r.r12);
    h.flags = (st.healing ? KILN_DAMAGE_HIT_HEALING : 0u) | (immune ? KILN_DAMAGE_HIT_IMMUNE : 0u) |
              (attacker != 0 && attacker - 1 <= L.player_limit ? KILN_DAMAGE_HIT_PLAYER_ATTACKER : 0u) |
              ((seen & kSeenRaw) ? KILN_DAMAGE_HIT_RAW : 0u) | ((seen & kSeenTarget) ? KILN_DAMAGE_HIT_TARGET : 0u);
    h.attacker = attacker;
    h.target = static_cast<uint32_t>(r.r15);
    uintptr_t ctx = 0;
    std::memcpy(&ctx, at(r.rbp, L.ctx), sizeof ctx);
    if (ctx) {
        std::memcpy(&h.impact_id, at(ctx, L.ctx_impact), sizeof h.impact_id);
        std::memcpy(&h.program_id, at(ctx, L.ctx_program), sizeof h.program_id);
    }
    h.attack_category = static_cast<uint8_t>(r.rsi);
    if (seen & kSeenRaw) std::memcpy(h.raw, st.raw, sizeof h.raw);
    std::memcpy(h.base, st.base, sizeof h.base);
    std::memcpy(h.hit, st.hit, sizeof h.hit);
    std::memcpy(h.pre_target, (seen & kSeenTarget) ? st.pre : st.hit, sizeof h.pre_target);
    read_vec(h.susceptible, r.rbp, L.vec_b);
    read_vec(h.final_value, r.rbp, L.vec_a);
    h.stat_scale = st.stat, h.weapon_scale = st.weapon;
    h.attack_mod = (seen & kSeenRaw) ? st.attack_mod : 1.f;
    h.crit_chance = st.chance, h.crit_factor = st.factor;
    h.raw_amount = (seen & kSeenRaw) ? st.raw_amount : 0;
    h.hit_amount = st.hit_amount;
    h.game_amount = immune ? 0 : static_cast<int32_t>(static_cast<uint32_t>(r.rax));
    h.amount = h.game_amount;
    h.game_crit = *at(r.rsp, L.crit) != 0;
    h.crit = h.game_crit;
    *out = h;
    return true;
}

// ------------------------------------------------------------------------------------------------- the landing --

// DamageQueued's two allocation-return sites bind the parts to the actual pending slot before its copy. The pool may grow
// later, so keep the index rather than its address. Equal rounded amounts (and blocked / visceral overrides) are not
// identities: two calls on the same target can have different vectors and exactly the same amount.
inline bool bind_pending(KilnDamageHit& h, uintptr_t record, uintptr_t data, uint64_t count, int64_t size) {
    if (!data || size <= 0 || record < data) return false;
    const uint64_t offset = record - data, index = offset / static_cast<uint64_t>(size);
    if (offset % static_cast<uint64_t>(size) || index >= count || index >= UINT32_MAX) return false;
    h.reserved0 = static_cast<uint32_t>(index + 1);  // private correlation marker; 0 means not queued
    return true;
}
inline const KilnDamageHit* parts_of(const std::vector<KilnDamageHit>& parts, uint64_t index) {
    for (const auto& p : parts)
        if (p.reserved0 && p.reserved0 == index + 1) return &p;
    return nullptr;
}

// The step's fresh pending list (data[count] records of L.size bytes), before kiln.combat holds anything: for each hit
// the conclusion will apply, its parts from `parts` go to the dispatcher, and the amount and crit flag it decided go into
// every entity hit of its merge group. already_hit(impact, entity) is the game's repeat test. Returns the hits dispatched.
// items_of (optional): the source's items for the dispatched hit (KilnDamageHit.source / weapon / ammunition).
template <class AlreadyHit>
uint32_t land(uint8_t* data, uint64_t count, const HitLayout& L, AlreadyHit&& already_hit, const std::vector<KilnDamageHit>& parts,
              const Dispatch* d, GuardedCall call, Counters& c, Landings* out = nullptr, ItemsOf items_of = nullptr) {
    if ((!out && (!d || !d->fn)) || !data || !count || L.size <= 0 || !L.crit || !L.fits(L.size)) return 0;
    struct Group {
        uint64_t winner;
        std::vector<uint64_t> members;
    };
    std::unordered_map<uint64_t, size_t> index;
    std::vector<Group> groups;
    for (uint64_t i = 0; i < count; ++i) {
        const uint8_t* rec = data + i * L.size;
        if (field<uint8_t>(rec, L.kind) != 0) continue;  // terrain and building hits change no health
        if (consecutive_repeat(rec, L, L.ignore_consecutive, already_hit)) {  // the conclusion skips it
            c.repeats.fetch_add(1, std::memory_order_relaxed);
            continue;
        }
        auto [it, fresh] = index.try_emplace(hit_group(rec, L), groups.size());
        if (fresh) groups.push_back(Group{i, {}});
        Group& g = groups[it->second];
        g.members.push_back(i);
        const int32_t best = field<int32_t>(data + g.winner * L.size, L.health_change);
        if (std::abs(field<int32_t>(rec, L.health_change)) > std::abs(best)) g.winner = i;  // the first of equals stays
    }
    uint32_t n = 0;
    for (const Group& g : groups) {
        uint8_t* win = data + g.winner * L.size;
        const int32_t hc = field<int32_t>(win, L.health_change);
        const uint32_t flags = field<uint32_t>(win, L.flags);
        const KilnDamageHit* p = parts_of(parts, g.winner);
        if (!p) {
            c.unmatched.fetch_add(1, std::memory_order_relaxed);
            continue;
        }
        if (out) {
            Landing snapshot;
            snapshot.group = hit_group(win, L);
            snapshot.program_id = p->program_id;
            std::memcpy(snapshot.final_value, p->final_value, sizeof snapshot.final_value);
            out->push_back(snapshot);
        }
        if (!d || !d->fn) continue;  // event-only capture: no managed call on the conclusion thread
        KilnDamageHit h = *p;
        const uint32_t impact_self = p->source;  // the part's: the entity the hit's impact instance runs on (damage.cpp)
        h.size = sizeof h;
        h.target = field<uint32_t>(win, L.target);  // the alternate push may redirect the computed target
        // the item the hit came from: the winner's direct source and what it was made with (since 0.2.0-dev.32.37)
        h.source = field<uint32_t>(win, L.source);
        h.weapon = h.ammunition = 0;
        if (items_of && !(h.source && items_of(h.source, &h.weapon, &h.ammunition))) {
            // the record's source is the attacker itself for a player's swing or shot (the attr-custom lab, server 27235125:
            // source = the player, impactId an instance handle): then the entity the hit's impact runs on (the swing's
            // impact, the projectile) is the one made with the items, and the hit's source
            h.weapon = h.ammunition = 0;
            if (impact_self && impact_self != h.source && items_of(impact_self, &h.weapon, &h.ammunition)) h.source = impact_self;
            else h.weapon = h.ammunition = 0;
        }
        if (flags & L.blocked) h.flags |= KILN_DAMAGE_HIT_BLOCKED;
        if (flags & L.immune) h.flags |= KILN_DAMAGE_HIT_IMMUNE;
        if (flags & L.backstab) h.flags |= KILN_DAMAGE_HIT_BACKSTAB;
        if (flags & L.visceral) h.flags |= KILN_DAMAGE_HIT_VISCERAL;
        h.game_amount = h.amount = hc;
        h.game_crit = h.crit = (flags & L.crit) != 0;
        uint64_t ns = 0;
        const bool ok = call(d->fn, &h, d->user, &ns);
        ++n;
        c.dispatched.fetch_add(1, std::memory_order_relaxed);
        if ((h.flags & (KILN_DAMAGE_HIT_RAW | KILN_DAMAGE_HIT_TARGET)) != (KILN_DAMAGE_HIT_RAW | KILN_DAMAGE_HIT_TARGET))
            c.partial.fetch_add(1, std::memory_order_relaxed);
        if (ns > 200000) c.slow.fetch_add(1, std::memory_order_relaxed);
        if (!ok) {
            c.faults.fetch_add(1, std::memory_order_relaxed);
            continue;
        }
        const bool amount = h.amount != hc && !(h.flags & KILN_DAMAGE_HIT_IMMUNE);
        const bool crit = (h.crit != 0) != ((flags & L.crit) != 0);
        if (amount) c.amount_changed.fetch_add(1, std::memory_order_relaxed);
        if (crit) c.crit_changed.fetch_add(1, std::memory_order_relaxed);
        if (!amount && !crit) continue;
        // Equalising the amounts makes the first record win. Keep the original winner's *whole* record first, or
        // a weakspot decision would apply with the body's flags, target, reaction and type mask instead.
        if (amount && g.winner != g.members.front()) {
            uint8_t* first = data + g.members.front() * L.size;
            std::swap_ranges(win, win + L.size, first);
        }
        // every hit of the group: whichever one the conclusion keeps applies the decision
        for (uint64_t m : g.members) {
            uint8_t* rec = data + m * L.size;
            if (amount) put_field<int32_t>(rec, L.health_change, h.amount);
            if (crit) {
                const uint32_t f = field<uint32_t>(rec, L.flags);
                put_field<uint32_t>(rec, L.flags, h.crit ? (f | L.crit) : (f & ~L.crit));
            }
        }
    }
    return n;
}

// The service integration (damage.cpp): tick-only event metadata is visible just while the combat listener runs.
void capture_events(bool enabled);
void clear_events();
void remember_event(uint64_t id, const float* final_value);
void world_reset();

}  // namespace kc::damage
