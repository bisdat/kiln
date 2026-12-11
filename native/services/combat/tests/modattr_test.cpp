// SPDX-License-Identifier: MIT
// kiln.combat.modattr's core (modattr_core.h) on the host: the six natives' answers for mod attributes with the game's
// semantics (SPIKE.md 1), game ids passed on, the store, changes, clear/sweep, formulas, capacity, and (MODATTR_TSAN) the
// natives' handler on many threads at once with lock-free readers. Run by modattr_test.sh (ASan+UBSan, then TSan).
#include "../modattr_core.h"

#include <cstdio>
#include <thread>
#include <vector>

using namespace kc::modattr;

static int g_fail = 0, g_ok = 0;
#define CHECK(c)                                                                     \
    do {                                                                             \
        if (c) ++g_ok;                                                               \
        else { ++g_fail; std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } \
    } while (0)
static bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

// "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx" in .NET ToByteArray order (as the game stores a GUID)
static void guid(const char* s, uint8_t out[16]) {
    unsigned a, b, c, d[8];
    std::sscanf(s, "%8x-%4x-%4x-%2x%2x-%2x%2x%2x%2x%2x%2x", &a, &b, &c, &d[0], &d[1], &d[2], &d[3], &d[4], &d[5], &d[6], &d[7]);
    std::memcpy(out, &a, 4);
    const uint16_t bb = static_cast<uint16_t>(b), cc = static_cast<uint16_t>(c);
    std::memcpy(out + 4, &bb, 2);
    std::memcpy(out + 6, &cc, 2);
    for (int i = 0; i < 8; ++i) out[8 + i] = static_cast<uint8_t>(d[i]);
}
static uint32_t id_of(const char* g) {
    uint8_t b[16];
    guid(g, b);
    return attr_id(b);
}

// A fake impact instance: an ImpactVariable layout and its data, and the args of one ECALL.
struct Prog {
    std::vector<uint8_t> layout, data;
    std::vector<uint32_t> args;
    uint32_t var(uint32_t type, uint16_t size) {
        const VarLayout vl{};
        const uint32_t idx = static_cast<uint32_t>(layout.size() / vl.stride);
        const uint16_t off = static_cast<uint16_t>((data.size() + 15) & ~size_t{15});
        layout.resize(layout.size() + vl.stride);
        uint8_t* e = layout.data() + idx * vl.stride;
        std::memcpy(e + vl.type, &type, 4);
        std::memcpy(e + vl.size, &size, 2);
        std::memcpy(e + vl.offset, &off, 2);
        data.resize(off + size);
        return 0xFFFF0000u | idx;
    }
    uint8_t* at(uint32_t h) {
        const VarLayout vl{};
        uint16_t off;
        std::memcpy(&off, layout.data() + (h & 0xFFFF) * vl.stride + vl.offset, 2);
        return data.data() + off;
    }
    template <class T> void set(uint32_t h, T v) { std::memcpy(at(h), &v, sizeof v); }
    template <class T> T get(uint32_t h) { T v; std::memcpy(&v, at(h), sizeof v); return v; }
    Call call() { return Call{args.data(), static_cast<uint32_t>(args.size()), layout.data(), layout.size() / VarLayout{}.stride, data.data(), data.size(), {}}; }
};

// ApplyChange/RevertChange's arguments, wired like a game program's: attr, op, storage, sign, entity, override, value.
struct ApplySite {
    Prog p;
    uint32_t attr, op, storage, sign, entity, over = 0, value;
    ApplySite(const char* g, uint32_t ent, uint8_t oper, uint32_t value_type, float v, bool with_override = false,
              const char* og = nullptr) {
        attr = p.var(kTypeAttrRef, 16);
        guid(g, p.at(attr));
        op = p.var(kTypeMathOp, 1);
        p.set<uint8_t>(op, oper);
        storage = p.var(value_type, 4);
        sign = p.var(kTypeBool, 1);
        entity = p.var(kTypeEntity, 4);
        p.set<uint32_t>(entity, ent);
        if (with_override) {
            over = p.var(kTypeAttrRef, 16);
            if (og) guid(og, p.at(over));
        }
        value = p.var(value_type, 4);
        if (value_type == kTypeF32) p.set<float>(value, v);
        else p.set<int32_t>(value, static_cast<int32_t>(v));
        p.args = {attr, op, storage, sign, entity, over, value};
    }
};

static const char* kRootG = "5f1c2b7e-0a4d-5c1e-9b7a-2d6e8f4a1c3b";  // the GUID the Wine probe hashed with the game's code
static const char* kBaseG = "5f1c2b7e-0a4d-5c1e-9b7a-2d6e8f4a1c3c";
static const char* kMultG = "5f1c2b7e-0a4d-5c1e-9b7a-2d6e8f4a1c3d";
static const char* kAddG = "5f1c2b7e-0a4d-5c1e-9b7a-2d6e8f4a1c3e";
static const char* kGameG = "cef2661a-eba1-47bb-839a-ac1588ad67d8";  // RangedCombat_Arrow_ChargeDurationMod

static Table make_table(float def = 0, float mn = -1e30f, float mx = 1e30f, uint32_t flags = 0) {
    Table t;
    Def& d = t.defs[0];
    d.ids[0] = id_of(kRootG), d.ids[1] = id_of(kBaseG), d.ids[2] = id_of(kMultG), d.ids[3] = id_of(kAddG);
    d.def = def, d.min = mn, d.max = mx, d.flags = flags;
    for (uint32_t s = 0; s < 4; ++s) t.put(d.ids[s], 0u << 2 | s);
    t.count = 1;
    return t;
}

static void test_ids() {
    uint8_t z[16] = {};
    CHECK(attr_id(z) == 0);
    CHECK(id_of(kRootG) == 0x0e0c8334u);  // the game's 0x41550 gave this under Wine (SPIKE.md 1)
    CHECK(id_of(kGameG) == 0xe1b922f1u);  // the container's id of a game attribute
    Table t = make_table();
    uint32_t i = 9, s = 9;
    CHECK(t.find(id_of(kMultG), &i, &s) && i == 0 && s == kMult);
    CHECK(!t.find(id_of(kGameG), &i, &s));
    CHECK(!t.find(0, &i, &s));
}

static void test_apply_revert() {
    auto t = std::make_unique<Table>(make_table(10.0f));
    auto st = std::make_unique<Store>();
    Counters k;
    // a game attribute: not answered, the game's native runs
    ApplySite game(kGameG, 7, kAdd, kTypeF32, 0.5f);
    Answer a = handle(kApply, game.p.call(), *t, *st, k);
    CHECK(!a.answered && k.passed.load() == 1 && !st->find(7));
    // +5 on the root: the Adder; valueStorage |delta|, valueStorageSign "it rose"
    ApplySite add(kRootG, 7, kAdd, kTypeF32, 5.0f);
    a = handle(kApply, add.p.call(), *t, *st, k);
    CHECK(a.answered && a.error == 0 && a.value == 1);
    CHECK(near(add.p.get<float>(add.storage), 5.0f) && add.p.get<uint8_t>(add.sign) == 1);
    CHECK(near(read_value(*t, st->find(7), 0, kRoot), 15.0f));
    CHECK(near(read_value(*t, st->find(7), 0, kAdder), 5.0f) && near(read_value(*t, st->find(7), 0, kBase), 10.0f));
    // apply again at the same site: the game reverts the earlier delta first (no double)
    a = handle(kApply, add.p.call(), *t, *st, k);
    CHECK(a.answered && near(read_value(*t, st->find(7), 0, kRoot), 15.0f));
    // a second site: -3 (sign 0)
    ApplySite sub(kRootG, 7, kSub, kTypeF32, 3.0f);
    handle(kApply, sub.p.call(), *t, *st, k);
    CHECK(near(sub.p.get<float>(sub.storage), 3.0f) && sub.p.get<uint8_t>(sub.sign) == 0);
    CHECK(near(read_value(*t, st->find(7), 0, kRoot), 12.0f));
    // revert both, any order
    a = handle(kRevert, add.p.call(), *t, *st, k);
    CHECK(a.answered && a.value == 1 && near(read_value(*t, st->find(7), 0, kRoot), 7.0f));
    CHECK(add.p.get<float>(add.storage) == 0.0f && add.p.get<uint8_t>(add.sign) == 0);
    a = handle(kRevert, add.p.call(), *t, *st, k);  // a second revert takes nothing back (the storage was zeroed)
    CHECK(near(read_value(*t, st->find(7), 0, kRoot), 7.0f));
    handle(kRevert, sub.p.call(), *t, *st, k);
    CHECK(near(read_value(*t, st->find(7), 0, kRoot), 10.0f));
    // the multiplier slot: x(1 + 0.5) through an Add on it, reverted as the delta it caused
    ApplySite mul(kMultG, 7, kAdd, kTypeF32, 0.5f);
    handle(kApply, mul.p.call(), *t, *st, k);
    CHECK(near(read_value(*t, st->find(7), 0, kMult), 1.5f) && near(read_value(*t, st->find(7), 0, kRoot), 15.0f));
    ApplySite mul2(kMultG, 7, kMul, kTypeF32, 2.0f);  // a Mul: 1.5 -> 3.0, stored as +1.5
    handle(kApply, mul2.p.call(), *t, *st, k);
    CHECK(near(read_value(*t, st->find(7), 0, kMult), 3.0f) && near(mul2.p.get<float>(mul2.storage), 1.5f));
    handle(kRevert, mul2.p.call(), *t, *st, k);
    handle(kRevert, mul.p.call(), *t, *st, k);
    CHECK(near(read_value(*t, st->find(7), 0, kMult), 1.0f) && near(read_value(*t, st->find(7), 0, kRoot), 10.0f));
    // whole numbers (a sint32 program): storage typed like the value
    ApplySite whole(kBaseG, 7, kAdd, kTypeS32, 4);
    handle(kApply, whole.p.call(), *t, *st, k);
    CHECK(whole.p.get<int32_t>(whole.storage) == 4 && near(read_value(*t, st->find(7), 0, kBase), 14.0f));
    handle(kRevert, whole.p.call(), *t, *st, k);
    CHECK(near(read_value(*t, st->find(7), 0, kBase), 10.0f));
    // the override, when connected, names the attribute (as the natives do)
    ApplySite ov(kGameG, 7, kAdd, kTypeF32, 1.0f, true, kRootG);
    a = handle(kApply, ov.p.call(), *t, *st, k);
    CHECK(a.answered && near(read_value(*t, st->find(7), 0, kRoot), 11.0f));
    handle(kRevert, ov.p.call(), *t, *st, k);
    ApplySite ov2(kRootG, 7, kAdd, kTypeF32, 1.0f, true, kGameG);
    a = handle(kApply, ov2.p.call(), *t, *st, k);
    CHECK(!a.answered);
    CHECK(k.answered.load() >= 14 && k.bad_calls.load() == 0);
}

static void test_change_set_fetch() {
    auto t = std::make_unique<Table>(make_table(2.0f, 0.0f, 100.0f));
    auto st = std::make_unique<Store>();
    Counters k;
    // ChangeAttribute(attr, op, scratch, entity, override, value): scratch gets the old value
    Prog p;
    const uint32_t attr = p.var(kTypeAttrRef, 16), op = p.var(kTypeMathOp, 1), scratch = p.var(kTypeF32, 4),
                   ent = p.var(kTypeEntity, 4), val = p.var(kTypeF32, 4);
    guid(kAddG, p.at(attr));
    p.set<uint8_t>(op, kAdd);
    p.set<uint32_t>(ent, 3);
    p.set<float>(val, 7.5f);
    p.args = {attr, op, scratch, ent, 0, val};
    Answer a = handle(kChange, p.call(), *t, *st, k);
    CHECK(a.answered && a.value == 1 && near(p.get<float>(scratch), 0.0f));
    CHECK(near(read_value(*t, st->find(3), 0, kRoot), 9.5f));
    a = handle(kChange, p.call(), *t, *st, k);
    CHECK(near(p.get<float>(scratch), 7.5f) && near(read_value(*t, st->find(3), 0, kRoot), 17.0f));
    // the clamp
    p.set<float>(val, 500.0f);
    handle(kChange, p.call(), *t, *st, k);
    CHECK(near(read_value(*t, st->find(3), 0, kRoot), 100.0f) && near(read_value(*t, st->find(3), 0, kAdder), 515.0f));
    // SetAttribute(attr, entity, value) on the base
    Prog s;
    const uint32_t sa = s.var(kTypeAttrRef, 16), se = s.var(kTypeEntity, 4), sv = s.var(kTypeS32, 4);
    guid(kBaseG, s.at(sa));
    s.set<uint32_t>(se, 3);
    s.set<int32_t>(sv, -600);
    s.args = {sa, se, sv};
    a = handle(kSetAttr, s.call(), *t, *st, k);
    CHECK(a.answered && a.value == 1 && near(read_value(*t, st->find(3), 0, kBase), -600.0f));
    CHECK(near(read_value(*t, st->find(3), 0, kRoot), 0.0f));  // -600 + 515 clamped to 0
    // FetchAttribute(value out, attr, entity) into a float and a sint32 (truncation, as the game's conversion)
    Prog f;
    const uint32_t fv = f.var(kTypeS32, 4), fa = f.var(kTypeAttrRef, 16), fe = f.var(kTypeEntity, 4);
    guid(kAddG, f.at(fa));
    f.set<uint32_t>(fe, 3);
    f.args = {fv, fa, fe};
    a = handle(kFetch, f.call(), *t, *st, k);
    CHECK(a.answered && a.value == 1 && f.get<int32_t>(fv) == 515);
    guid(kRootG, f.at(fa));
    f.set<uint32_t>(fe, 99);  // an entity without values: the default
    a = handle(kFetchOpt, f.call(), *t, *st, k);
    CHECK(a.answered && f.get<int32_t>(fv) == 2);
    // bad calls: an unconnected entity, a value of an unknown type
    f.args = {fv, fa, 0};
    a = handle(kFetch, f.call(), *t, *st, k);
    CHECK(a.answered && a.error == 0x11);  // fetch's own answer to an unconnected argument
    Prog b;
    const uint32_t ba = b.var(kTypeAttrRef, 16), be = b.var(kTypeEntity, 4), bv = b.var(0x12345678u, 4);
    guid(kRootG, b.at(ba));
    b.set<uint32_t>(be, 3);
    b.args = {ba, be, bv};
    a = handle(kSetAttr, b.call(), *t, *st, k);
    CHECK(a.answered && a.error == 0x2c);
    // a variable outside the instance's data: passed on (the game answers as it does)
    Prog o;
    const uint32_t oa = o.var(kTypeAttrRef, 16);
    guid(kRootG, o.at(oa));
    o.args = {oa | 0x40, 0, 0};  // an index past the layout
    a = handle(kSetAttr, o.call(), *t, *st, k);
    CHECK(!a.answered);
    CHECK(k.bad_calls.load() == 2);
}

static void test_changes_clear_sweep() {
    auto t = std::make_unique<Table>(make_table(1.0f));
    auto st = std::make_unique<Store>();
    float after = 0;
    CHECK(change(*t, *st, 5, 0, kRoot, kAdd, 2.0f, &after) && near(after, 2.0f));
    CHECK(change(*t, *st, 6, 0, kBase, kSet, 4.0f, &after) && near(after, 4.0f));
    CHECK(pending(*st) == 2);
    std::vector<std::pair<uint32_t, float>> got;
    CHECK(collect(*t, *st, 16, [&](uint32_t e, uint32_t i, float v) { got.emplace_back(e, v); CHECK(i == 0); }) == 2);
    CHECK(pending(*st) == 0);
    bool saw5 = false, saw6 = false;
    for (auto& [e, v] : got) saw5 |= e == 5 && near(v, 3.0f), saw6 |= e == 6 && near(v, 4.0f);
    CHECK(saw5 && saw6);
    // a change that does not move the effective value is not reported
    CHECK(change(*t, *st, 5, 0, kRoot, kAdd, 0.0f, &after));
    CHECK(pending(*st) == 0);
    // clear: back to the default, reported once, the row leaves at the sweep after
    st->clear(5);
    CHECK(near(read_value(*t, st->find(5), 0, kRoot), 1.0f));
    got.clear();
    CHECK(collect(*t, *st, 16, [&](uint32_t e, uint32_t, float v) { got.emplace_back(e, v); }) == 1);
    CHECK(got.size() == 1 && got[0].first == 5 && near(got[0].second, 1.0f));
    CHECK(st->count() == 2);
    st->sweep();
    CHECK(st->count() == 1 && !st->find(5) && st->find(6));
    // the recycled row starts clean
    CHECK(change(*t, *st, 77, 0, kRoot, kAdd, 1.0f, &after));
    CHECK(near(read_value(*t, st->find(77), 0, kRoot), 2.0f) && near(read_value(*t, st->find(77), 0, kBase), 1.0f));
    // a redefinition with another default moves Base with it, and (resettle) the effective value it caches
    t->defs[0].def = 5.0f;
    CHECK(near(read_value(*t, st->find(77), 0, kBase), 5.0f));
    collect(*t, *st, 16, [](uint32_t, uint32_t, float) {});
    resettle(*t, *st, 0);
    CHECK(near(read_value(*t, st->find(77), 0, kRoot), 6.0f) && pending(*st) >= 1);
    t->defs[0].max = 4.0f;  // a new Max clamps at once
    resettle(*t, *st, 0);
    CHECK(near(read_value(*t, st->find(77), 0, kRoot), 4.0f));
}

// Equip, unequip, equip... with other grants coming and going: every revert leaves exactly what was there (fixed point).
static void test_no_drift() {
    auto t = std::make_unique<Table>(make_table(0.0f));
    auto st = std::make_unique<Store>();
    Counters k;
    uint32_t seed = 12345;
    auto rnd = [&] { seed = seed * 1664525u + 1013904223u; return 0.01f + static_cast<float>(seed >> 8) / 16777216.0f * 50.0f; };
    int exact = 0, cases = 0;
    for (int trial = 0; trial < 200; ++trial) {
        const uint32_t ent = 500 + static_cast<uint32_t>(trial);
        ApplySite other(kRootG, ent, kAdd, kTypeF32, rnd());  // another grant that stays
        handle(kApply, other.p.call(), *t, *st, k);
        ApplySite mult(kMultG, ent, kMul, kTypeF32, 1.0f + rnd() / 50.0f);  // a multiplier grant too
        handle(kApply, mult.p.call(), *t, *st, k);
        const float v0 = read_value(*t, st->find(ent), 0, kRoot), a0 = read_value(*t, st->find(ent), 0, kAdder);
        ApplySite gear(kRootG, ent, kAdd, kTypeF32, rnd());
        ApplySite gearm(kMultG, ent, kMul, kTypeF32, 1.0f + rnd() / 50.0f);
        for (int c = 0; c < 1000; ++c) {
            handle(kApply, gear.p.call(), *t, *st, k);
            handle(kApply, gearm.p.call(), *t, *st, k);
            handle(kRevert, gear.p.call(), *t, *st, k);
            handle(kRevert, gearm.p.call(), *t, *st, k);
        }
        ++cases;
        const float v1 = read_value(*t, st->find(ent), 0, kRoot), a1 = read_value(*t, st->find(ent), 0, kAdder);
        exact += std::memcmp(&v0, &v1, 4) == 0 && std::memcmp(&a0, &a1, 4) == 0;
        handle(kRevert, other.p.call(), *t, *st, k);
        handle(kRevert, mult.p.call(), *t, *st, k);
        const float z = read_value(*t, st->find(ent), 0, kRoot);
        exact += z == 0.0f;
        ++cases;
    }
    CHECK(exact == cases);
    // a whole-number site keeps a whole delta: x1.5 of 5 moves the Base by 2 (kept) and its revert takes 2 back
    auto tw = std::make_unique<Table>(make_table(5.0f));
    ApplySite wi(kBaseG, 9, kAdd, kTypeS32, 3);
    handle(kApply, wi.p.call(), *tw, *st, k);
    CHECK(wi.p.get<int32_t>(wi.storage) == 3 && near(read_value(*tw, st->find(9), 0, kBase), 8.0f));
    ApplySite wm(kBaseG, 9, kMul, kTypeS32, 0);
    wm.p.set<int32_t>(wm.value, 2);  // x2 of 8: +8
    handle(kApply, wm.p.call(), *tw, *st, k);
    CHECK(wm.p.get<int32_t>(wm.storage) == 8 && near(read_value(*tw, st->find(9), 0, kBase), 16.0f));
    handle(kRevert, wi.p.call(), *tw, *st, k);
    handle(kRevert, wm.p.call(), *tw, *st, k);
    CHECK(read_value(*tw, st->find(9), 0, kBase) == 5.0f);
}

// A stored delta is only taken back from the values it was added to (a player who left, a world that closed).
static void test_stale_storage() {
    auto t = std::make_unique<Table>(make_table(0.0f));
    auto st = std::make_unique<Store>();
    Counters k;
    ApplySite g(kRootG, 3, kAdd, kTypeF32, 5.0f);
    handle(kApply, g.p.call(), *t, *st, k);
    CHECK(near(read_value(*t, st->find(3), 0, kRoot), 5.0f));
    st->clear(3);  // the player left
    Answer a = handle(kRevert, g.p.call(), *t, *st, k);  // a late unequip: nothing to take back
    CHECK(a.answered && a.value == 1 && read_value(*t, st->find(3), 0, kRoot) == 0.0f && g.p.get<float>(g.storage) == 0.0f);
    // a revert for an entity that holds nothing makes no row
    ApplySite h(kRootG, 4, kAdd, kTypeF32, 2.0f);
    h.p.set<float>(h.storage, 2.0f);
    h.p.set<uint8_t>(h.sign, 1);
    a = handle(kRevert, h.p.call(), *t, *st, k);
    CHECK(a.answered && !st->find(4) && h.p.get<float>(h.storage) == 0.0f);
    // an apply whose site still holds a delta from an earlier world: the delta is not taken from the new values
    st->reset();
    ApplySite old(kRootG, 3, kAdd, kTypeF32, 5.0f);
    old.p.set<float>(old.storage, 5.0f);
    old.p.set<uint8_t>(old.sign, 1);
    handle(kApply, old.p.call(), *t, *st, k);
    CHECK(near(read_value(*t, st->find(3), 0, kRoot), 5.0f) && near(old.p.get<float>(old.storage), 5.0f));
    // ... while a second apply at a live site still reverts its own delta first (no double)
    handle(kApply, old.p.call(), *t, *st, k);
    CHECK(near(read_value(*t, st->find(3), 0, kRoot), 5.0f));
}

static void test_formula() {
    auto t = std::make_unique<Table>(make_table(0.0f, 0.0f, 50.0f, kFormula));
    auto st = std::make_unique<Store>();
    float after = 0;
    change(*t, *st, 2, 0, kRoot, kAdd, 3.0f, &after);
    CHECK(near(read_value(*t, st->find(2), 0, kRoot), 3.0f));  // no formula value yet: the inner value
    collect(*t, *st, 16, [](uint32_t, uint32_t, float) {});
    CHECK(set_formula(*t, *st, 2, 0, 12.0f) && near(read_value(*t, st->find(2), 0, kRoot), 12.0f));
    CHECK(pending(*st) == 1);
    change(*t, *st, 2, 0, kRoot, kAdd, 1.0f, &after);  // slots move, the formula's value stays until it is set again
    CHECK(near(read_value(*t, st->find(2), 0, kRoot), 12.0f) && near(st->find(2)->cells[0].inner.load(), 4.0f));
    CHECK(set_formula(*t, *st, 2, 0, 90.0f) && near(read_value(*t, st->find(2), 0, kRoot), 50.0f));  // clamped
    // the formula goes (its mod unloaded, or a definition without one): the slots' value at once
    t->defs[0].flags &= ~kFormula;
    resettle(*t, *st, 0);
    CHECK(near(read_value(*t, st->find(2), 0, kRoot), 4.0f));
}

static void test_capacity() {
    auto t = std::make_unique<Table>(make_table());
    auto st = std::make_unique<Store>();
    Counters k;
    float after;
    for (uint32_t e = 1; e <= kEntities; ++e)
        if (!change(*t, *st, e, 0, kRoot, kAdd, 1.0f, &after)) {
            CHECK(false);
            break;
        }
    CHECK(st->count() == kEntities);
    CHECK(!change(*t, *st, kEntities + 1, 0, kRoot, kAdd, 1.0f, &after));
    ApplySite add(kRootG, kEntities + 5, kAdd, kTypeF32, 1.0f);
    const Answer a = handle(kApply, add.p.call(), *t, *st, k);
    CHECK(a.answered && a.error == 0 && a.value == 0 && k.refused.load() == 1);  // Ok, nothing applied
    // clearing and sweeping makes room again; the map stays fast with many tombstones (rehash)
    for (uint32_t e = 1; e <= kEntities; ++e) st->clear(e);
    collect(*t, *st, UINT32_MAX, [](uint32_t, uint32_t, float) {});
    st->sweep();
    CHECK(st->count() == 0);
    CHECK(change(*t, *st, kEntities + 1, 0, kRoot, kAdd, 1.0f, &after) && near(after, 1.0f));
    st->reset();
    CHECK(st->count() == 0 && !st->find(kEntities + 1));
}

#ifdef MODATTR_TSAN
// Many threads apply/revert on a few shared entities and their own, while readers read: no race, and the books balance.
static void test_threads() {
    auto t = std::make_unique<Table>(make_table(0.0f));
    auto st = std::make_unique<Store>();
    Counters k;
    constexpr int kThreads = 8, kRounds = 2000;
    std::atomic<bool> stop{false};
    std::vector<std::thread> th;
    for (int i = 0; i < kThreads; ++i)
        th.emplace_back([&, i] {
            for (int r = 0; r < kRounds; ++r) {
                const uint32_t ent = (r % 2) ? 1u : static_cast<uint32_t>(100 + i * 1000 + r % 50);
                ApplySite s(kRootG, ent, kAdd, kTypeF32, 1.0f);
                handle(kApply, s.p.call(), *t, *st, k);
                handle(kRevert, s.p.call(), *t, *st, k);
            }
        });
    std::thread reader([&] {
        float sink = 0;
        while (!stop.load()) {
            for (uint32_t e : {1u, 100u, 1100u}) sink += read_value(*t, st->find(e), 0, kRoot);
        }
        (void)sink;
    });
    for (auto& x : th) x.join();
    stop = true;
    reader.join();
    CHECK(near(read_value(*t, st->find(1), 0, kRoot), 0.0f));
    CHECK(k.answered.load() == static_cast<uint64_t>(kThreads) * kRounds * 2);
}
#endif

int main() {
    test_ids();
    test_apply_revert();
    test_change_set_fetch();
    test_changes_clear_sweep();
    test_no_drift();
    test_stale_storage();
    test_formula();
    test_capacity();
#ifdef MODATTR_TSAN
    test_threads();
#endif
    std::printf("modattr: %d checks passed, %d failed\n", g_ok, g_fail);
    return g_fail ? 1 : 0;
}
