// SPDX-License-Identifier: MIT
// kiln.combat.cast's pure logic (cast_core.h) over fake memory: which state changes are phases, what a phase record holds,
// what each decision does to the state the game gets and to the charge parameters (a refused start or an aborted ready
// goes where the game's own refusal goes, never stuck in a firing state), the SpawnImpact release record, and the refund
// waivers (one step, many workers). No game. Build and run: native/services/combat/tests/run.sh (also under TSan).
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <thread>
#include <vector>

#include "../cast_core.h"

using namespace kc::cast;

// keen::ranged_weapon::State on 27235125 (kiln.types gives them by name in the game)
enum : uint8_t { Holster = 0, Aim = 1, AimAndCharge = 2, Fire = 3, FireEaseOut = 4 };

static int g_failed = 0;
#define CHECK(c)                                                                \
    do {                                                                        \
        if (!(c)) {                                                             \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);            \
            ++g_failed;                                                         \
        }                                                                       \
    } while (0)

// The build's layout as kiln.types reads it on 27235125 (keen::ecs::RangedWeapon, keen::ranged_weapon::*).
static Layout layout() {
    Layout L;
    L.st_holster = Holster, L.st_aim = Aim, L.st_charge = AimAndCharge, L.st_fire = Fire;
    L.rw_machine = 0;
    L.rw_weapon = 0x54 + 8;
    L.rw_ammo = 0x68 + 8;
    L.sm_state = 0, L.sm_start = 8, L.sm_params = 0x18;
    L.p_type = 0, L.p_charge = 8, L.p_fire = 0x10, L.p_channel = 0x18;
    L.in_aim = 0, L.in_charge = 1, L.in_fire = 2, L.in_special = 3;
    L.frame_actor = 0x390, L.frame_iter = 0x660;
    L.trigger = 0x100, L.t_sequence = 0, L.t_used_item = 0x38 - 0x18, L.t_used_ammo = 0x4c - 0x18;
    L.ev_impact = 0x148, L.ev_transform = 0x90, L.ev_targeting = 0x94;
    L.variant_size = 12;
    return L;
}

static void put64(uint8_t* p, int64_t v) { std::memcpy(p, &v, 8); }
static void put32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
static int64_t get64(const uint8_t* p) {
    int64_t v;
    std::memcpy(&v, p, 8);
    return v;
}

struct Fake {
    uint8_t rw[200] = {};     // keen::ecs::RangedWeapon (the machine at +0)
    uint8_t params[32] = {};  // the new WeaponParameters (the caller's stack)
    uint8_t input[4] = {};
};

static Fake staff(uint8_t old_state, int64_t latched_charge, int64_t fresh_charge) {
    const Layout L = layout();
    Fake f;
    f.rw[L.sm_state] = old_state;
    put64(f.rw + L.sm_start, 1000);
    f.rw[L.sm_params + L.p_type] = 1;  // Staff
    put64(f.rw + L.sm_params + L.p_charge, latched_charge);
    put64(f.rw + L.sm_params + L.p_fire, 1000000000);
    put32(f.rw + L.rw_weapon, 0x11111111);
    put32(f.rw + L.rw_ammo, 0x22222222);
    f.params[L.p_type] = 1;
    put64(f.params + L.p_charge, fresh_charge);
    put64(f.params + L.p_fire, 1000000000);
    f.input[L.in_aim] = 1;
    f.input[L.in_charge] = 1;
    f.input[L.in_fire] = 1;
    return f;
}

static void test_phase_of() {
    const Layout L = layout();
    CHECK(phase_of(L, Holster, AimAndCharge) == KILN_CAST_START);
    CHECK(phase_of(L, Aim, AimAndCharge) == KILN_CAST_START);
    CHECK(phase_of(L, Fire, AimAndCharge) == KILN_CAST_START);        // the next cast while the button is held
    CHECK(phase_of(L, FireEaseOut, AimAndCharge) == KILN_CAST_START);
    CHECK(phase_of(L, AimAndCharge, Fire) == KILN_CAST_READY);
    CHECK(phase_of(L, AimAndCharge, AimAndCharge) == 0);              // charging: no change
    CHECK(phase_of(L, Aim, Fire) == 0);                               // a special ability: no charge, not a cast phase
    CHECK(phase_of(L, Fire, FireEaseOut) == 0);
    CHECK(phase_of(L, AimAndCharge, Aim) == 0);                       // released early
    CHECK(phase_of(L, Holster, Aim) == 0);
}

static void test_describe_start() {
    const Layout L = layout();
    Fake f = staff(Aim, 2500000000, 2400000000);
    f.params[L.p_channel] = 1;
    const KilnCastPhase e = describe(L, KILN_CAST_START, AimAndCharge, f.rw, f.params, f.input, 5000, 0x123);
    CHECK(e.size == sizeof(KilnCastPhase));
    CHECK(e.phase == KILN_CAST_START);
    CHECK(e.caster == 0x123);
    CHECK(e.weapon == 0x11111111 && e.ammo == 0x22222222);
    CHECK(e.weapon_type == 1);
    CHECK(e.old_state == Aim && e.new_state == AimAndCharge);
    CHECK(e.channeling == 1);
    CHECK(e.input == (KILN_CAST_INPUT_AIM | KILN_CAST_INPUT_CHARGE | KILN_CAST_INPUT_FIRE));
    CHECK(e.decision == KILN_CAST_GO);
    CHECK(e.now == 5000 && e.state_start == 1000);
    CHECK(e.charge_ns == 2500000000);  // from Aim the game keeps its latched copy: that is what a start reports
    Fake h = staff(Holster, 2500000000, 2400000000);
    CHECK(describe(L, KILN_CAST_START, AimAndCharge, h.rw, h.params, h.input, 0, 1).charge_ns == 2400000000);  // from Holster: fresh
    CHECK(e.fire_ns == 1000000000);
}

static void test_describe_ready() {
    const Layout L = layout();
    Fake f = staff(AimAndCharge, 2500000000, 2400000000);
    const KilnCastPhase e = describe(L, KILN_CAST_READY, Fire, f.rw, f.params, f.input, 5000, 7);
    CHECK(e.phase == KILN_CAST_READY);
    CHECK(e.charge_ns == 2500000000);  // ready reports what the charge ran with (the latched copy)
}

static void test_start_go_keeps_parameters() {
    const Layout L = layout();
    Fake f = staff(Holster, 2400000000, 2400000000);
    KilnCastPhase e = describe(L, KILN_CAST_START, AimAndCharge, f.rw, f.params, f.input, 0, 1);
    bool wrote = true;
    CHECK(decide(L, e, AimAndCharge, f.rw, f.params, &wrote) == AimAndCharge);
    CHECK(!wrote);
    CHECK(get64(f.params + L.p_charge) == 2400000000);
}

// A refused start goes where the game goes when it refuses the input (the charge and fire inputs off): Aim while the
// player aims, else Holster. From Aim that is where it was; after a cast (Fire, FireEaseOut: the button held for the next
// one) it is where letting go leads, so a refused repeat never keeps the staff in Fire (Shooting set) step after step.
static void test_start_cancel_goes_where_a_refusal_goes() {
    const Layout L = layout();
    for (bool aiming : {true, false})
        for (uint8_t old : {Holster, Aim, Fire, FireEaseOut}) {
            Fake f = staff(old, 2500000000, 2500000000);
            f.input[L.in_aim] = aiming ? 1 : 0;
            KilnCastPhase e = describe(L, KILN_CAST_START, AimAndCharge, f.rw, f.params, f.input, 0, 1);
            e.decision = KILN_CAST_CANCEL;
            e.charge_ns = 1;  // ignored: the cast does not start
            bool wrote = true;
            const uint8_t got = decide(L, e, AimAndCharge, f.rw, f.params, &wrote);
            CHECK(got == (aiming ? Aim : Holster));
            CHECK(got != Fire && got != FireEaseOut && got != AimAndCharge);
            CHECK(!wrote);
            CHECK(get64(f.params + L.p_charge) == 2500000000);
            CHECK(get64(f.rw + L.sm_params + L.p_charge) == 2500000000);
        }
    // asked again next step and refused again: the machine settles where it is (no change, no new start time)
    Fake f = staff(Aim, 2500000000, 2500000000);
    KilnCastPhase e = describe(L, KILN_CAST_START, AimAndCharge, f.rw, f.params, f.input, 0, 1);
    e.decision = KILN_CAST_CANCEL;
    bool wrote = false;
    CHECK(decide(L, e, AimAndCharge, f.rw, f.params, &wrote) == f.rw[L.sm_state]);
}

static void test_start_charge_written_to_both_copies() {
    const Layout L = layout();
    // from Aim the game keeps the parameters it latched at Holster -> Aim: Kiln writes the latched copy too
    Fake f = staff(Aim, 2500000000, 2400000000);
    KilnCastPhase e = describe(L, KILN_CAST_START, AimAndCharge, f.rw, f.params, f.input, 0, 1);
    e.charge_ns = 500000000;
    e.fire_ns = 250000000;
    bool wrote = false;
    CHECK(decide(L, e, AimAndCharge, f.rw, f.params, &wrote) == AimAndCharge);
    CHECK(wrote);
    CHECK(get64(f.params + L.p_charge) == 500000000 && get64(f.rw + L.sm_params + L.p_charge) == 500000000);
    CHECK(get64(f.params + L.p_fire) == 250000000 && get64(f.rw + L.sm_params + L.p_fire) == 250000000);
    // a negative duration is 0 (the charge test is elapsed >= duration: at once)
    Fake g = staff(Holster, 2500000000, 2500000000);
    e = describe(L, KILN_CAST_START, AimAndCharge, g.rw, g.params, g.input, 0, 1);
    e.charge_ns = -5;
    CHECK(decide(L, e, AimAndCharge, g.rw, g.params, &wrote) == AimAndCharge);
    CHECK(get64(g.params + L.p_charge) == 0 && get64(g.rw + L.sm_params + L.p_charge) == 0);
    // the fresh and latched copies differ and the handler changed nothing: nothing is written, the game keeps its own
    for (uint8_t old : {Holster, Aim, Fire}) {
        Fake h = staff(old, 2500000000, 2400000000);
        e = describe(L, KILN_CAST_START, AimAndCharge, h.rw, h.params, h.input, 0, 1);
        CHECK(decide(L, e, AimAndCharge, h.rw, h.params, &wrote) == AimAndCharge);
        CHECK(!wrote && get64(h.rw + L.sm_params + L.p_charge) == 2500000000 && get64(h.params + L.p_charge) == 2400000000);
    }
    CHECK(latches_fresh(L, Holster, AimAndCharge, false) && !latches_fresh(L, Aim, AimAndCharge, false));
    CHECK(latches_fresh(L, Fire, AimAndCharge, false) && latches_fresh(L, Aim, Fire, true) && !latches_fresh(L, Aim, Fire, false));
}

static void test_ready_decisions() {
    const Layout L = layout();
    Fake f = staff(AimAndCharge, 2500000000, 2500000000);
    KilnCastPhase e = describe(L, KILN_CAST_READY, Fire, f.rw, f.params, f.input, 0, 1);
    bool wrote = true;
    CHECK(decide(L, e, Fire, f.rw, f.params, &wrote) == Fire);
    e.decision = KILN_CAST_CANCEL;
    CHECK(decide(L, e, Fire, f.rw, f.params, &wrote) == AimAndCharge);
    e.decision = KILN_CAST_ABORT;
    CHECK(decide(L, e, Fire, f.rw, f.params, &wrote) == Aim);
    CHECK(!wrote);
    // an abort while the player no longer aims (the fire button alone held): Holster, as the game's refusal
    Fake g = staff(AimAndCharge, 2500000000, 2500000000);
    g.input[L.in_aim] = 0;
    KilnCastPhase a = describe(L, KILN_CAST_READY, Fire, g.rw, g.params, g.input, 0, 1);
    a.decision = KILN_CAST_ABORT;
    CHECK(decide(L, a, Fire, g.rw, g.params, &wrote) == Holster);
    // a held charge (cancel at ready, step after step) never blocks the way out: AimAndCharge -> Aim/Holster (the button
    // let go, the staff put away or swapped) is no phase, so nothing is dispatched or refused there
    CHECK(phase_of(L, AimAndCharge, Aim) == 0 && phase_of(L, AimAndCharge, Holster) == 0);
    // a ready never writes the durations, whatever the record says
    e.decision = KILN_CAST_GO;
    e.charge_ns = 1;
    CHECK(decide(L, e, Fire, f.rw, f.params, &wrote) == Fire);
    CHECK(get64(f.rw + L.sm_params + L.p_charge) == 2500000000);
}

// A sub-sequence: SequenceEvents BlobArray at +0, headers of 12 bytes {type, rel from +4, size}.
static void test_event_index_and_release() {
    const Layout L = layout();
    static uint8_t blob[4096] = {};
    uint8_t* sub = blob;
    uint8_t* headers = blob + 64;
    put32(sub, static_cast<uint32_t>(headers - sub));  // offset from itself
    put32(sub + 4, 4);
    const uint32_t kImpact = 0x64b5dc20, kSpawn = 0x51e20bf3;
    uint8_t* data[4] = {blob + 512, blob + 1024, blob + 1536, blob + 2048};
    const uint32_t types[4] = {kImpact, kSpawn, kImpact, kImpact};
    for (int i = 0; i < 4; ++i) {
        uint8_t* h = headers + i * 12;
        put32(h, types[i]);
        put32(h + 4, static_cast<uint32_t>(data[i] - (h + 4)));
    }
    CHECK(event_index(sub, data[0], 12) == 0);
    CHECK(event_index(sub, data[1], 12) == 0);  // the first of its own kind
    CHECK(event_index(sub, data[2], 12) == 1);
    CHECK(event_index(sub, data[3], 12) == 2);
    CHECK(event_index(sub, blob + 3000, 12) == -1);
    CHECK(event_index(nullptr, data[0], 12) == -1);

    uint8_t* ev = data[2];
    for (int i = 0; i < 16; ++i) ev[L.ev_impact + i] = static_cast<uint8_t>(0xa0 + i);
    ev[L.ev_transform] = 2;  // Crosshair
    ev[L.ev_targeting] = 1;
    static uint8_t actor[0x400] = {};
    put32(actor + L.trigger + L.t_sequence, 0xfeedbeef);
    put32(actor + L.trigger + L.t_used_item, 0x11111111);
    put32(actor + L.trigger + L.t_used_ammo, 0x22222222);
    KilnCastRelease r = describe_release(L, actor, ev, sub, 0x77, 1);
    CHECK(r.size == sizeof(KilnCastRelease));
    CHECK(r.shooter == 0x77 && r.game_count == 1 && r.count == 1);
    CHECK(r.sequence == 0xfeedbeef && r.weapon == 0x11111111 && r.ammo == 0x22222222);
    CHECK(r.event_index == 1 && (r.flags & KILN_CAST_RELEASE_INDEX_KNOWN));
    CHECK(r.flags & KILN_CAST_RELEASE_TARGETING);
    CHECK(r.spawn_transform == 2);
    CHECK(r.program[0] == 0xa0 && r.program[15] == 0xaf);
    CHECK(r.refund == 0);  // the record starts paid: the managed side sets a spell's default
    r = describe_release(L, nullptr, ev, nullptr, 0x77, 1);  // no actor, no sub-sequence: zeros and -1
    CHECK(r.sequence == 0 && r.weapon == 0 && r.event_index == -1 && !(r.flags & KILN_CAST_RELEASE_INDEX_KNOWN));
    CHECK(clamp_count(-3) == 0 && clamp_count(300) == 255 && clamp_count(4) == 4);
    // a refund only for a release the handlers took to 0 from a count the game rolled
    r.game_count = 1;
    r.refund = 1;
    CHECK(refunds(r, 0) && !refunds(r, 1));
    r.refund = 0;
    CHECK(!refunds(r, 0));
    r.refund = 1;
    r.game_count = 0;
    CHECK(!refunds(r, 0));
}

// The refund waivers: one step's refused shooters (Actor pointers), added on the workers that run actor_spawn_entity,
// asked on those that run actor_pay_usage_cost after it, cleared in Pre.
static void test_waivers() {
    static Waivers w;
    int a = 0, b = 0, c = 0;
    CHECK(!w.has(&a) && w.n.load() == 0);
    CHECK(w.add(&a) == 1);
    CHECK(w.add(&a) == 0);  // the same shooter twice in a step: one waiver
    CHECK(w.add(&b) == 1);
    CHECK(w.has(&a) && w.has(&b) && !w.has(&c) && !w.has(nullptr));
    CHECK(w.add(nullptr) == 0);
    w.clear();  // Pre: the next step pays again
    CHECK(!w.has(&a) && !w.has(&b) && w.n.load() == 0);
    // a full table (a buffer bound): the ones past it are paid, the ones in it stay waived
    static int many[kWaivers + 3];
    int full = 0;
    for (uint32_t i = 0; i < kWaivers + 3; ++i) full += w.add(&many[i]) < 0;
    CHECK(full == 3 && w.has(&many[0]) && w.has(&many[kWaivers - 1]) && !w.has(&many[kWaivers]));
    w.clear();
    // one step: 8 workers add their shooters, then (the next program) 8 workers ask; every shooter is found, no other is
    static int shooters[8][16];
    std::vector<std::thread> ts;
    for (int t = 0; t < 8; ++t)
        ts.emplace_back([t] {
            for (int i = 0; i < 16; ++i) w.add(&shooters[t][i]);
        });
    for (auto& t : ts) t.join();
    ts.clear();
    int missing[8] = {}, wrong[8] = {};
    for (int t = 0; t < 8; ++t)
        ts.emplace_back([t, &missing, &wrong] {
            static int other;
            for (int i = 0; i < 16; ++i) missing[t] += !w.has(&shooters[t][i]);
            wrong[t] += w.has(&other);
        });
    for (auto& t : ts) t.join();
    int m = 0, x = 0;
    for (int t = 0; t < 8; ++t) m += missing[t], x += wrong[t];
    CHECK(m == 0 && x == 0 && w.n.load() == 128);
    w.clear();
}

int main() {
    test_phase_of();
    test_describe_start();
    test_describe_ready();
    test_start_go_keeps_parameters();
    test_start_cancel_goes_where_a_refusal_goes();
    test_start_charge_written_to_both_copies();
    test_ready_decisions();
    test_event_index_and_release();
    test_waivers();
    if (g_failed) {
        std::printf("cast_test: %d FAILED\n", g_failed);
        return 1;
    }
    std::printf("cast_test: all passed\n");
    return 0;
}
