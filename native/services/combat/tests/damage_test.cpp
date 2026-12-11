// SPDX-License-Identifier: MIT
// kiln.combat.damage (damage_core.h): applyDamage's four sites over a fake frame (the parts they read, nothing written),
// then land() over a fake pending list: the hit the conclusion applies of each merge group gets the dispatcher once, never
// a repeat; the decision goes into every hit of the group. The numbers are kiln#174's Blizzard tick (normal 124, crit 179
// with crit damage x1.64): base 85.9375 ice, hit 123.75 (+44 % bonuses), the game's crit adds (1.64 - 1) x base = 178.75.
//   g++ -std=c++20 -I native/core/abi native/services/combat/tests/damage_test.cpp && ./a.out
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

#include "../damage_core.h"

using namespace kc::damage;

static int g_fail = 0;
#define CHECK(c)                                                                 \
    do {                                                                         \
        if (!(c)) {                                                              \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);             \
            ++g_fail;                                                            \
        }                                                                        \
    } while (0)

namespace {

constexpr int kIce = 4, kHeal = 7, kCut = 0;

struct Frame {
    std::vector<uint8_t> mem = std::vector<uint8_t>(0x1000, 0);
    uint8_t ctx[0x60] = {};
    float attack_mod_value = 1.f;
    Layout L;
    KilnRegisters r{};
    Frame() {
        L.vec_a = disp8(0xF0), L.vec_b = 0x90, L.raw = disp8(0xA0), L.attack_mod = 0x38, L.attack_mod_off = disp8(0xA4);
        L.healing = 0x728, L.ctx = 0x720, L.crit = 0x41, L.immune = 0x48, L.ctx_impact = 0x40, L.ctx_program = 0x54;
        L.player_limit = 1022;  // captured operand of the game's (rootSource - 1) <= player_limit test
        r.rsp = reinterpret_cast<uintptr_t>(mem.data()) + 0x100;
        r.rbp = reinterpret_cast<uintptr_t>(mem.data()) + 0x800;
        put<uintptr_t>(r.rbp, L.ctx, reinterpret_cast<uintptr_t>(ctx));
        uint32_t impact = 0xABC, program = 0x396274c4;
        std::memcpy(ctx + 0x40, &impact, 4);
        std::memcpy(ctx + 0x54, &program, 4);
        put<float*>(r.rbp, L.attack_mod, &attack_mod_value);
        put<uint8_t>(r.rbp, L.attack_mod_off, 0);  // connected
    }
    template <class T>
    void put(uintptr_t base, int32_t disp, T v) { std::memcpy(at(base, disp), &v, sizeof v); }
    template <class T>
    T get(uintptr_t base, int32_t disp) const {
        T v;
        std::memcpy(&v, at(base, disp), sizeof v);
        return v;
    }
    void vec(int32_t disp, int type, float v) {
        float a[kTypes] = {};
        a[type] = v;
        std::memcpy(at(r.rbp, disp), a, sizeof a);
    }
    void xmm(KilnXmm& x, float f) { std::memcpy(x.bytes, &f, 4); }
};

KilnDamageHit g_seen{};
int g_calls = 0;
int32_t g_set_amount = INT32_MIN;
int g_set_crit = -1;
void KILN_CALL dispatcher(KilnDamageHit* h, void*) {
    ++g_calls;
    g_seen = *h;
    if (g_set_amount != INT32_MIN) h->amount = g_set_amount;
    if (g_set_crit >= 0) h->crit = static_cast<uint8_t>(g_set_crit);
}
uint64_t g_elapsed = 1000;
bool g_fault = false;
bool direct(KilnDamageFn fn, KilnDamageHit* h, void* user, uint64_t* ns) {
    fn(h, user);
    *ns = g_elapsed;
    return !g_fault;
}
void reset_dispatcher() {
    g_seen = {}, g_calls = 0, g_set_amount = INT32_MIN, g_set_crit = -1, g_elapsed = 1000, g_fault = false;
}

// The Blizzard tick's call: raw 60 ice, AttackMod 1, stat scale 1.4322917 (base 85.9375), +44 % (hit 123.75).
void blizzard(Frame& f, Stage& st, bool crit, bool target_stage = true, bool raw_stage = true) {
    if (raw_stage) {
        f.vec(f.L.vec_b, kIce, 60.f);
        f.r.rax = static_cast<uint32_t>(-60);
        on_raw(st, f.r, f.L);
    }
    f.vec(f.L.vec_b, kIce, 85.9375f);
    f.vec(f.L.vec_a, kIce, 123.75f);
    f.r.rax = static_cast<uint32_t>(-124);
    f.xmm(f.r.xmm11, 0.3f), f.xmm(f.r.xmm13, 1.64f), f.xmm(f.r.xmm14, 1.f), f.xmm(f.r.xmm15, 1.4322917f);
    f.put<uint8_t>(f.r.rbp, f.L.healing, 0);
    on_hit(st, f.r, f.L);
    const float pre = crit ? 123.75f + 0.64f * 85.9375f : 123.75f;
    f.vec(f.L.vec_a, kIce, pre);
    if (target_stage) on_target(st, f.r, f.L);
    f.vec(f.L.vec_b, kIce, pre);  // after susceptibility (x1)
    f.vec(f.L.vec_a, kIce, pre);  // after armour (none)
    f.r.rax = static_cast<uint32_t>(crit ? -179 : -124);
    f.r.r12 = 1, f.r.r15 = 2000, f.r.rsi = 0xFFFFFF24;  // sil = Magic | AoE
    f.put<uint8_t>(f.r.rsp, f.L.crit, crit ? 1 : 0);
    f.put<uint8_t>(f.r.rsp, f.L.immune, 0);
}

KilnDamageHit blizzard_parts(bool crit) {
    Frame f;
    Stage st;
    blizzard(f, st, crit);
    KilnDamageHit h{};
    CHECK(on_final(st, f.r, f.L, &h));
    h.reserved0 = 1;
    return h;
}

// A pending list of HitCandidates (0x150 B each): kind, target, root target, impact, healthChange, flags, +0x14D.
struct Hit {
    uint32_t target = 2000, root = 0, impact = 0xABC;
    int32_t hc = -179;
    uint32_t flags = 0x8;
    uint8_t repeatable = 0, kind = 0;
    uint32_t source = 0;  // the direct source (a swing's impact, a projectile)
};
// the pending hit record of servers 26430253 / 27054986 (kiln.combat's H and HitOffsets) and HitEventFlags' bits
HitLayout hit_layout() {
    HitLayout L;
    L.size = 0x150, L.kind = 0x144, L.flags = 0x98, L.health_change = 0xBC, L.ignore_consecutive = 0x14D;
    L.target = 0x94, L.root_target = 0xA0, L.source = 0xA4, L.root_source = 0x90, L.impact = 0xD4;  // sigdb's captures
    L.blocked = 0x1, L.crit = 0x8, L.immune = 0x200, L.backstab = 0x20, L.visceral = 0x10;
    return L;
}
struct List {
    HitLayout L = hit_layout();
    std::vector<uint8_t> b;
    explicit List(std::initializer_list<Hit> hits) {
        b.assign(hits.size() * L.size, 0);
        size_t i = 0;
        for (const Hit& h : hits) {
            uint8_t* r = rec(i++);
            put_field<uint32_t>(r, L.target, h.target);
            put_field<uint32_t>(r, L.root_target, h.root);
            put_field<uint32_t>(r, L.impact, h.impact);
            put_field<int32_t>(r, L.health_change, h.hc);
            put_field<uint32_t>(r, L.flags, h.flags);
            put_field<uint32_t>(r, L.source, h.source);
            r[L.ignore_consecutive] = h.repeatable;
            r[L.kind] = h.kind;
        }
    }
    uint8_t* rec(size_t i) { return b.data() + i * L.size; }
    uint64_t count() const { return b.size() / L.size; }
    int32_t hc(size_t i) { return field<int32_t>(rec(i), L.health_change); }
    uint32_t flags(size_t i) { return field<uint32_t>(rec(i), L.flags); }
};

std::set<std::pair<uint32_t, uint32_t>> g_hit_set;  // the game's per-impact hit sets
auto already = [](uint32_t impact, uint32_t target) { return g_hit_set.count({impact, target}) != 0; };

void test_disp8() {
    CHECK(disp8(0xF0) == -0x10);
    CHECK(disp8(0xA0) == -0x60);
    CHECK(disp8(0x38) == 0x38);
    CHECK(disp8(0x7F) == 0x7F);
    CHECK(disp8(0x80) == -0x80);
    CHECK(disp8(0x720) == 0x720);  // a d32 value stays as it is
}

void test_final_reads_the_parts_and_writes_nothing() {
    Frame f;
    Stage st;
    blizzard(f, st, true);
    const auto before = f.mem;
    const KilnRegisters rb = f.r;
    KilnDamageHit h{};
    CHECK(on_final(st, f.r, f.L, &h));
    CHECK(std::memcmp(&rb, &f.r, sizeof rb) == 0);  // no register written
    CHECK(before == f.mem);                         // no frame byte written
    CHECK(h.size == sizeof(KilnDamageHit));
    CHECK(h.flags == (KILN_DAMAGE_HIT_PLAYER_ATTACKER | KILN_DAMAGE_HIT_RAW | KILN_DAMAGE_HIT_TARGET));
    CHECK(h.attacker == 1 && h.target == 2000);
    CHECK(h.impact_id == 0xABC && h.program_id == 0x396274c4);
    CHECK(h.attack_category == 0x24);
    CHECK(h.raw[kIce] == 60.f && h.raw[kCut] == 0.f);
    CHECK(h.base[kIce] == 85.9375f);
    CHECK(h.hit[kIce] == 123.75f);
    CHECK(std::fabs(h.pre_target[kIce] - 178.75f) < 1e-3f);
    CHECK(std::fabs(h.susceptible[kIce] - 178.75f) < 1e-3f);
    CHECK(std::fabs(h.final_value[kIce] - 178.75f) < 1e-3f);
    CHECK(h.attack_mod == 1.f && h.stat_scale == 1.4322917f && h.weapon_scale == 1.f);
    CHECK(h.crit_chance == 0.3f && h.crit_factor == 1.64f);
    CHECK(h.raw_amount == -60 && h.hit_amount == -124 && h.game_amount == -179 && h.amount == -179);
    CHECK(h.game_crit == 1 && h.crit == 1);
    CHECK(st.seen == 0 && st.frame == 0);  // consumed
    // immune: the computed amount reads 0 (the game forces it)
    Stage s2;
    blizzard(f, s2, false);
    f.put<uint8_t>(f.r.rsp, f.L.immune, 1);
    CHECK(on_final(s2, f.r, f.L, &h));
    CHECK((h.flags & KILN_DAMAGE_HIT_IMMUNE) && h.game_amount == 0);
}

void test_missing_stages() {
    {  // no raw, no target stage: flags say so, pre_target = hit, raw 0, AttackMod 1
        Frame f;
        Stage st;
        f.attack_mod_value = 0.5f;
        blizzard(f, st, false, false, false);
        KilnDamageHit h{};
        CHECK(on_final(st, f.r, f.L, &h));
        CHECK((h.flags & (KILN_DAMAGE_HIT_RAW | KILN_DAMAGE_HIT_TARGET)) == 0);
        CHECK(h.raw[kIce] == 0.f && h.attack_mod == 1.f && h.raw_amount == 0);
        CHECK(h.pre_target[kIce] == 123.75f);
    }
    {  // no hit stage: nothing
        Frame f;
        Stage st;
        f.vec(f.L.vec_b, kIce, 60.f);
        on_raw(st, f.r, f.L);
        KilnDamageHit h{};
        h.size = 7;
        CHECK(!on_final(st, f.r, f.L, &h));
        CHECK(h.size == 7 && st.seen == 0);
    }
    {  // a stage of another call (another frame) is never used
        Frame f;
        Stage st;
        blizzard(f, st, true);
        f.r.rbp += 0x10;
        KilnDamageHit h{};
        CHECK(!on_final(st, f.r, f.L, &h));
        CHECK(st.seen == 0 && st.frame == 0);
    }
    {  // a raw stage of another frame is dropped when the hit stage comes
        Frame f;
        Stage st;
        f.vec(f.L.vec_b, kIce, 60.f);
        on_raw(st, f.r, f.L);
        f.r.rbp -= 0x20;
        blizzard(f, st, false, true, false);
        KilnDamageHit h{};
        CHECK(on_final(st, f.r, f.L, &h));
        CHECK((h.flags & KILN_DAMAGE_HIT_RAW) == 0);
    }
}

void test_attack_mod() {
    for (int c = 0; c < 3; ++c) {
        Frame f;
        Stage st;
        f.attack_mod_value = 0.5f;
        if (c == 1) f.put<uint8_t>(f.r.rbp, f.L.attack_mod_off, 0x18);  // not connected: the game skips the step
        if (c == 2) f.put<float*>(f.r.rbp, f.L.attack_mod, nullptr);
        blizzard(f, st, false);
        KilnDamageHit h{};
        CHECK(on_final(st, f.r, f.L, &h));
        CHECK(h.attack_mod == (c == 0 ? 0.5f : 1.f));
    }
}

void test_healing_and_players() {
    Frame f;
    Stage st;
    f.vec(f.L.vec_b, kHeal, 40.f);
    f.r.rax = 40;
    on_raw(st, f.r, f.L);
    f.vec(f.L.vec_b, kHeal, 40.f), f.vec(f.L.vec_a, kHeal, 40.f);
    f.put<uint8_t>(f.r.rbp, f.L.healing, 1);
    on_hit(st, f.r, f.L);
    on_target(st, f.r, f.L);
    f.r.rax = 40, f.r.r12 = 5000, f.r.r15 = 3;  // a creature heals a player
    KilnDamageHit h{};
    CHECK(on_final(st, f.r, f.L, &h));
    CHECK((h.flags & KILN_DAMAGE_HIT_HEALING) != 0);
    CHECK((h.flags & KILN_DAMAGE_HIT_PLAYER_ATTACKER) == 0);
    CHECK(h.game_amount == 40 && h.raw_amount == 40);
    f.L.player_limit = 3;  // a build with a different game-side player range must change the flag too
    Stage changed;
    blizzard(f, changed, false);
    f.r.r12 = 5;
    CHECK(on_final(changed, f.r, f.L, &h));
    CHECK((h.flags & KILN_DAMAGE_HIT_PLAYER_ATTACKER) == 0);
    f.L.player_limit = 1022;
    for (uint32_t id : {0u, 1023u, 1024u}) {  // root attacker 1023 is a player, 1024 and 0 are not
        Stage s2;
        blizzard(f, s2, false);
        f.r.r12 = id;
        CHECK(on_final(s2, f.r, f.L, &h));
        CHECK(((h.flags & KILN_DAMAGE_HIT_PLAYER_ATTACKER) != 0) == (id == 1023u));
    }
}

void test_stash() {
    Stash s;
    KilnDamageHit h = blizzard_parts(true);
    for (size_t i = 0; i < kStashMax + 3; ++i) s.put(h);
    CHECK(s.full() == 3);
    auto got = s.take();
    CHECK(got.size() == kStashMax);
    CHECK(s.take().empty());
}

void test_land_dispatches_the_landing_hit_once() {
    reset_dispatcher();
    g_hit_set.clear();
    // a zone computed its target 8 times this step (8 pending hits, one merge group): one dispatch, the decision in all 8
    std::vector<KilnDamageHit> parts(8, blizzard_parts(true));
    List l{Hit{}, Hit{}, Hit{}, Hit{}, Hit{}, Hit{}, Hit{}, Hit{}};
    Counters c;
    const Dispatch d{&dispatcher, nullptr};
    g_set_amount = -203;  // kiln#174: crit = hit x crit damage = 124 x 1.64
    CHECK(land(l.b.data(), l.count(), l.L, already, parts, &d, &direct, c) == 1);
    CHECK(g_calls == 1);
    CHECK(g_seen.game_amount == -179 && g_seen.amount == -179 && g_seen.game_crit == 1);
    CHECK(g_seen.base[kIce] == 85.9375f && g_seen.hit[kIce] == 123.75f && g_seen.crit_factor == 1.64f);
    for (size_t i = 0; i < 8; ++i) CHECK(l.hc(i) == -203 && l.flags(i) == 0x8);
    CHECK(c.dispatched == 1 && c.amount_changed == 1 && c.crit_changed == 0 && c.repeats == 0 && c.unmatched == 0);
    // nothing changed: the list is the game's byte for byte
    reset_dispatcher();
    List same{Hit{}, Hit{.hc = -124, .flags = 0}};
    const auto before = same.b;
    CHECK(land(same.b.data(), same.count(), same.L, already, parts, &d, &direct, c) == 1);
    CHECK(before == same.b);
}

void test_land_repeats_and_groups() {
    reset_dispatcher();
    g_hit_set.clear();
    g_hit_set.insert({0xABC, 2000});  // the zone hit 2000 already (its timer has not cleared the set)
    std::vector<KilnDamageHit> parts{blizzard_parts(true)};
    KilnDamageHit other = blizzard_parts(false);
    other.target = 2001;
    other.reserved0 = 2;
    other.game_amount = other.amount = -124;
    parts.push_back(other);
    List l{Hit{.repeatable = 1}, Hit{.target = 2001, .hc = -124, .flags = 0, .repeatable = 1}, Hit{.target = 2001, .hc = -100, .repeatable = 1},
           Hit{.kind = 1}};
    Counters c;
    const Dispatch d{&dispatcher, nullptr};
    g_set_amount = -1;
    CHECK(land(l.b.data(), l.count(), l.L, already, parts, &d, &direct, c) == 1);  // 2000's is a repeat; terrain no hit
    CHECK(c.repeats == 1);
    CHECK(g_seen.target == 2001 && g_seen.game_amount == -124);  // the largest of 2001's group
    CHECK(l.hc(0) == -179);                                       // the repeat: untouched (the game skips it)
    CHECK(l.hc(1) == -1 && l.hc(2) == -1);                        // both of 2001's group
    CHECK(l.hc(3) == -179);                                       // the terrain hit: untouched
    // a root target groups a weak spot's hit with its creature's; the root target's repeat counts too
    reset_dispatcher();
    g_hit_set.clear();
    g_hit_set.insert({0xABC, 3000});
    List w{Hit{.target = 3001, .root = 3000, .repeatable = 1}};
    CHECK(land(w.b.data(), w.count(), w.L, already, parts, &d, &direct, c) == 0);
    CHECK(c.repeats == 2);
    // the first of equals is the one dispatched (the game keeps it)
    reset_dispatcher();
    g_hit_set.clear();
    KilnDamageHit a = blizzard_parts(true);
    a.attack_mod = 0.25f;  // tells it apart: the first record of equals keeps the group's parts
    List eq{Hit{}, Hit{}};
    KilnDamageHit b = a;
    b.attack_mod = 2.f;
    a.reserved0 = 1;  // the pending record's one-based index, not just its rounded amount
    b.reserved0 = 2;
    std::vector<KilnDamageHit> two{a, b};
    CHECK(land(eq.b.data(), eq.count(), eq.L, already, two, &d, &direct, c) == 1);
    CHECK(g_seen.attack_mod == 0.25f);
    // Reducing a weakspot's winning hit must not make the earlier body record win the new tie.
    reset_dispatcher();
    List weak{Hit{.target = 2001, .root = 2000, .hc = -124, .flags = 0},
              Hit{.target = 2002, .root = 2000, .hc = -179, .flags = 0x8}};
    a.target = 2001, a.game_amount = -124, a.reserved0 = 1;
    b.target = 2002, b.game_amount = -179, b.reserved0 = 2;
    two = {a, b};
    g_set_amount = -10;
    CHECK(land(weak.b.data(), weak.count(), weak.L, already, two, &d, &direct, c) == 1);
    CHECK(field<uint32_t>(weak.rec(0), weak.L.target) == 2002);
    CHECK((weak.flags(0) & weak.L.crit) != 0);
}

void test_land_crit_and_blocked() {
    reset_dispatcher();
    g_hit_set.clear();
    std::vector<KilnDamageHit> parts{blizzard_parts(false)};
    const Dispatch d{&dispatcher, nullptr};
    Counters c;
    List l{Hit{.hc = -124, .flags = 0x10000}, Hit{.hc = -124, .flags = 0x10000}};
    g_set_crit = 1, g_set_amount = -203;  // a mod deciding the crit itself
    CHECK(land(l.b.data(), l.count(), l.L, already, parts, &d, &direct, c) == 1);
    CHECK(l.flags(0) == (0x10000u | 0x8u) && l.flags(1) == (0x10000u | 0x8u) && l.hc(0) == -203);
    CHECK(c.crit_changed == 1);
    reset_dispatcher();
    List off{Hit{}};
    std::vector<KilnDamageHit> crit{blizzard_parts(true)};
    g_set_crit = 0;
    CHECK(land(off.b.data(), off.count(), off.L, already, crit, &d, &direct, c) == 1);
    CHECK(off.flags(0) == 0 && off.hc(0) == -179);
    // a blocked hit: healthChange 0, the parts found by impact and target, BLOCKED; a handler may still set an amount
    reset_dispatcher();
    List blocked{Hit{.hc = 0, .flags = 0x1}};
    g_set_amount = -10;
    CHECK(land(blocked.b.data(), blocked.count(), blocked.L, already, parts, &d, &direct, c) == 1);
    CHECK((g_seen.flags & KILN_DAMAGE_HIT_BLOCKED) && g_seen.game_amount == 0 && g_seen.hit_amount == -124);
    CHECK(blocked.hc(0) == -10);
    reset_dispatcher();
    parts[0].target = 9999;  // applyDamage's alternate push redirects the pending record to another entity
    List redirected{Hit{.target = 2000, .hc = -124, .flags = 0}};
    CHECK(land(redirected.b.data(), redirected.count(), redirected.L, already, parts, &d, &direct, c) == 1);
    CHECK(g_seen.target == 2000);
    // a backstab and a visceral hit say so
    reset_dispatcher();
    List back{Hit{.hc = -124, .flags = 0x20}};
    CHECK(land(back.b.data(), back.count(), back.L, already, parts, &d, &direct, c) == 1);
    CHECK((g_seen.flags & KILN_DAMAGE_HIT_BACKSTAB) && !(g_seen.flags & KILN_DAMAGE_HIT_VISCERAL));
    reset_dispatcher();
    List visc{Hit{.hc = -124, .flags = 0x10}};
    CHECK(land(visc.b.data(), visc.count(), visc.L, already, parts, &d, &direct, c) == 1);
    CHECK((g_seen.flags & KILN_DAMAGE_HIT_VISCERAL) && !(g_seen.flags & KILN_DAMAGE_HIT_BACKSTAB));
}

void test_land_no_parts_no_dispatcher() {
    reset_dispatcher();
    g_hit_set.clear();
    Counters c;
    const Dispatch d{&dispatcher, nullptr};
    List l{Hit{.impact = 0xDEF}};  // another engine function's hit: no parts
    std::vector<KilnDamageHit> parts{blizzard_parts(true)};
    parts[0].reserved0 = 2;  // the captured call queued a different slot
    g_set_amount = -1;
    CHECK(land(l.b.data(), l.count(), l.L, already, parts, &d, &direct, c) == 0);
    CHECK(g_calls == 0 && c.unmatched == 1 && l.hc(0) == -179);
    CHECK(land(l.b.data(), l.count(), l.L, already, parts, nullptr, &direct, c) == 0);
    const Dispatch none{};
    CHECK(land(l.b.data(), l.count(), l.L, already, parts, &none, &direct, c) == 0);
    CHECK(c.unmatched == 1);  // without a dispatcher nothing is looked at
}

void test_land_immune_and_faults() {
    reset_dispatcher();
    g_hit_set.clear();
    Counters c;
    const Dispatch d{&dispatcher, nullptr};
    std::vector<KilnDamageHit> parts{blizzard_parts(false)};
    List im{Hit{.hc = 0, .flags = 0x200}};  // the game's Immune
    g_set_amount = -50;
    CHECK(land(im.b.data(), im.count(), im.L, already, parts, &d, &direct, c) == 1);
    CHECK((g_seen.flags & KILN_DAMAGE_HIT_IMMUNE) && im.hc(0) == 0 && c.amount_changed == 0);
    reset_dispatcher();
    List f{Hit{.hc = -124, .flags = 0}};
    g_fault = true, g_set_amount = -1, g_set_crit = 1;
    CHECK(land(f.b.data(), f.count(), f.L, already, parts, &d, &direct, c) == 1);
    CHECK(f.hc(0) == -124 && f.flags(0) == 0 && c.faults == 1);  // the game's result stands
    reset_dispatcher();
    g_elapsed = 250000;  // 0.25 ms
    CHECK(land(f.b.data(), f.count(), f.L, already, parts, &d, &direct, c) == 1);
    CHECK(c.slow == 1);
    // partial parts (no raw stage) are counted
    reset_dispatcher();
    KilnDamageHit p = parts[0];
    p.flags &= ~KILN_DAMAGE_HIT_RAW;
    std::vector<KilnDamageHit> pp{p};
    const uint64_t before = c.partial;
    CHECK(land(f.b.data(), f.count(), f.L, already, pp, &d, &direct, c) == 1);
    CHECK(c.partial == before + 1);
}

// The item the hit came from (since 0.2.0-dev.32.37): the winner's direct source from the pending record, and the items
// that source was made with (kiln.spawn's owner_items; faked here). Unknown sources, no resolver and event-only capture read
// 0; the record is never written for it.
bool fake_items(uint32_t entity, uint32_t* weapon, uint32_t* ammo) {
    switch (entity) {
    case 0x5001: *weapon = 0x5A0D5A0D, *ammo = 0; return true;            // a sword's swing impact
    case 0x5002: *weapon = 0xB0B0B0B0, *ammo = 0xA770A770; return true;   // a bow's arrow
    case 0x5003: *weapon = 0x57AFF000, *ammo = 0x5E11F1BE; return true;   // a staff's Fireball explosion
    default: *weapon = 7, *ammo = 7; return false;                         // garbage on a miss must not leak
    }
}
void test_land_weapon_of_the_source() {
    static_assert(sizeof(KilnDamageHit) == 400 && offsetof(KilnDamageHit, source) == 384 &&
                      offsetof(KilnDamageHit, weapon) == 388 && offsetof(KilnDamageHit, ammunition) == 392,
                  "appended after reserved1: the 0.2.0-dev.32.9 layout is unchanged");
    static_assert(offsetof(KilnDamageHit, crit) == 381, "the old fields stay where they were");
    reset_dispatcher();
    g_hit_set.clear();
    std::vector<KilnDamageHit> parts{blizzard_parts(true)};
    const Dispatch d{&dispatcher, nullptr};
    Counters c;
    for (const auto& [source, weapon, ammo] :
         {std::tuple<uint32_t, uint32_t, uint32_t>{0x5001, 0x5A0D5A0D, 0}, {0x5002, 0xB0B0B0B0, 0xA770A770},
          {0x5003, 0x57AFF000, 0x5E11F1BE}, {0x5009, 0, 0}, {0, 0, 0}}) {
        reset_dispatcher();
        List l{Hit{.source = source}};
        const auto before = l.b;
        CHECK(land(l.b.data(), l.count(), l.L, already, parts, &d, &direct, c, nullptr, &fake_items) == 1);
        CHECK(g_seen.size == sizeof(KilnDamageHit) && g_seen.source == source && g_seen.weapon == weapon && g_seen.ammunition == ammo);
        CHECK(before == l.b);  // read only
    }
    // a record whose source is the attacker itself (a player's swing or shot: no items of its own): the entity the hit's
    // impact runs on (the part's source, from kiln.abilities' impact_self at the applyDamage site) names the items, and is
    // the source; without one, or one with no items, the attacker stays the source and the items 0
    for (const auto& [self, source, weapon, ammo] :
         {std::tuple<uint32_t, uint32_t, uint32_t, uint32_t>{0x5002, 0x5002, 0xB0B0B0B0, 0xA770A770}, {0x5009, 16, 0, 0}, {0, 16, 0, 0},
          {16, 16, 0, 0}}) {
        reset_dispatcher();
        std::vector<KilnDamageHit> own{blizzard_parts(true)};
        own[0].source = self;
        List l{Hit{.source = 16}};
        CHECK(land(l.b.data(), l.count(), l.L, already, own, &d, &direct, c, nullptr, &fake_items) == 1);
        CHECK(g_seen.source == source && g_seen.weapon == weapon && g_seen.ammunition == ammo);
    }
    // a record source with items wins over the impact's entity
    reset_dispatcher();
    {
        std::vector<KilnDamageHit> own{blizzard_parts(true)};
        own[0].source = 0x5003;
        List l{Hit{.source = 0x5001}};
        CHECK(land(l.b.data(), l.count(), l.L, already, own, &d, &direct, c, nullptr, &fake_items) == 1);
        CHECK(g_seen.source == 0x5001 && g_seen.weapon == 0x5A0D5A0D && g_seen.ammunition == 0);
    }
    // the merge group's winner (the largest health change) names the source, not the first record
    reset_dispatcher();
    {
        auto small = blizzard_parts(false), big = blizzard_parts(true);
        small.reserved0 = 1, big.reserved0 = 2;
        std::vector<KilnDamageHit> two{small, big};
        List l{Hit{.hc = -124, .flags = 0, .source = 0x5001}, Hit{.hc = -179, .source = 0x5002}};
        CHECK(land(l.b.data(), l.count(), l.L, already, two, &d, &direct, c, nullptr, &fake_items) == 1);
        CHECK(g_seen.source == 0x5002 && g_seen.weapon == 0xB0B0B0B0 && g_seen.ammunition == 0xA770A770);
    }
    // no resolver (kiln.spawn missing or older): the source still, the items 0
    reset_dispatcher();
    List l{Hit{.source = 0x5002}};
    CHECK(land(l.b.data(), l.count(), l.L, already, parts, &d, &direct, c) == 1);
    CHECK(g_seen.source == 0x5002 && g_seen.weapon == 0 && g_seen.ammunition == 0);
    // a handler that writes them changes nothing in the game's record
    reset_dispatcher();
    List w{Hit{.source = 0x5001}};
    const auto before = w.b;
    struct Writer {
        static void KILN_CALL fn(KilnDamageHit* h, void*) { h->source = 1, h->weapon = 2, h->ammunition = 3; }
    };
    const Dispatch wd{&Writer::fn, nullptr};
    CHECK(land(w.b.data(), w.count(), w.L, already, parts, &wd, &direct, c, nullptr, &fake_items) == 1);
    CHECK(before == w.b);
}

void test_repeat_rule() {
    g_hit_set.clear();
    List l{Hit{.repeatable = 1}, Hit{.repeatable = 0}, Hit{.target = 5, .root = 6, .repeatable = 1}};
    const int64_t off = l.L.ignore_consecutive;
    CHECK(!kc::consecutive_repeat(l.rec(0), l.L, off, already));
    g_hit_set.insert({0xABC, 2000});
    CHECK(kc::consecutive_repeat(l.rec(0), l.L, off, already));
    CHECK(!kc::consecutive_repeat(l.rec(1), l.L, off, already));  // no ignoreConsecutive: never a repeat
    g_hit_set.insert({0xABC, 6});
    CHECK(kc::consecutive_repeat(l.rec(2), l.L, off, already));   // the root target already hit
    // a layout not set (no crit bit from kiln.types, no record size): land reads nothing
    Counters c;
    const Dispatch d{&dispatcher, nullptr};
    std::vector<KilnDamageHit> parts{blizzard_parts(true)};
    HitLayout none;
    CHECK(land(l.b.data(), l.count(), none, already, parts, &d, &direct, c) == 0 && c.repeats == 0);
    // every other field set but one entity capture lost (since 0.2.0-dev.32.16 the entity fields are sigdb's): still nothing
    HitLayout lost = hit_layout();
    lost.root_source = -1;
    CHECK(land(l.b.data(), l.count(), lost, already, parts, &d, &direct, c) == 0 && c.repeats == 0);
    // or one outside the record
    HitLayout outside = hit_layout();
    outside.impact = outside.size - 3;
    CHECK(land(l.b.data(), l.count(), outside, already, parts, &d, &direct, c) == 0 && c.repeats == 0);
}

}  // namespace

int main() {
    KilnDamageHit bound{};
    CHECK(bind_pending(bound, 1024 + 3 * 336, 1024, 4, 336) && bound.reserved0 == 4);
    CHECK(!bind_pending(bound, 1025, 1024, 4, 336));
    CHECK(!bind_pending(bound, 1024 + 4 * 336, 1024, 4, 336));
    // Per-type event capture works without a managed calculation dispatcher and retains the actual winner's vector.
    {
        reset_dispatcher();
        g_hit_set.clear();
        List list{Hit{.hc = -124, .flags = 0}, Hit{.hc = -179, .flags = 0x8}};
        auto first = blizzard_parts(false), winner = blizzard_parts(true);
        first.reserved0 = 1, winner.reserved0 = 2;
        first.program_id = 0x11111111u, winner.program_id = 0x396274c4u;
        std::vector<KilnDamageHit> parts{first, winner};
        Landings captured;
        Counters counters;
        CHECK(land(list.b.data(), list.count(), list.L, already, parts, nullptr, &direct, counters, &captured) == 0);
        CHECK(captured.size() == 1);
        CHECK(captured[0].program_id == winner.program_id);
        CHECK(captured[0].final_value[kIce] == winner.final_value[kIce]);
        CHECK(g_calls == 0);
    }
    test_disp8();
    test_final_reads_the_parts_and_writes_nothing();
    test_missing_stages();
    test_attack_mod();
    test_healing_and_players();
    test_stash();
    test_land_dispatches_the_landing_hit_once();
    test_land_repeats_and_groups();
    test_land_crit_and_blocked();
    test_land_no_parts_no_dispatcher();
    test_land_immune_and_faults();
    test_repeat_rule();
    test_land_weapon_of_the_source();
    std::printf("damage: %s (%d failures)\n", g_fail ? "FAIL" : "ok", g_fail);
    return g_fail ? 1 : 0;
}
