// SPDX-License-Identifier: MIT
// kiln.combat.modattr's item bonuses (modattr_equip.h, modattr_core.h equip_set) on the host: the equipment layer is exact
// over 10,000 equip/unequip cycles with the game's own grants coming and going, two mods' bonuses stack, an owner's unload
// takes only its own, the registry's edit and an equip in the same step, a player who leaves and a new player under the same
// entity id, a late revert after that, death and respawn, a player who joins with gear on, a two-handed swap and weapon swap
// spam, a definition after the bonus, no work and no allocation while nothing moves, capacity; which slots count (arrows and
// spells sit in theirs without an impact entity); the reflection of Equipment.equipmentImpacts over every build sigdb has
// captured (the current client and server among them) and its fail-safes; and (MODATTR_TSAN) the applier on the tick thread
// while the natives grant and revert on job threads and readers read. Run by modattr_test.sh (ASan+UBSan, then TSan), with the
// repository's sigdb directory as its argument.
#include "../modattr_equip.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <new>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "nlohmann/json.hpp"

using namespace kc::modattr;
using namespace kc::modattr::equip;

// ---- allocation counting (the per-step path allocates nothing) ----
// The replacements below pair malloc and free themselves; GCC's inliner check cannot see that through std::vector.
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmismatched-new-delete"
#endif
static std::atomic<uint64_t> g_allocs{0};
void* operator new(std::size_t n) {
    g_allocs.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new[](std::size_t n) {
    g_allocs.fetch_add(1, std::memory_order_relaxed);
    if (void* p = std::malloc(n ? n : 1)) return p;
    throw std::bad_alloc();
}
void* operator new(std::size_t n, const std::nothrow_t&) noexcept {
    g_allocs.fetch_add(1, std::memory_order_relaxed);
    return std::malloc(n ? n : 1);
}
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }

static int g_fail = 0, g_ok = 0;
#define CHECK(c)                                                                                  \
    do {                                                                                          \
        if (c) ++g_ok;                                                                            \
        else { ++g_fail; std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); }    \
    } while (0)
static bool near(double a, double b) { return std::fabs(a - b) < 1e-4; }
static bool same(float a, float b) { return std::memcmp(&a, &b, 4) == 0; }

// A mod attribute slot's GUID (made up: attribute a, slot s) and its id, FNV-1a-32 of the 16 bytes as the natives hash it.
static void guid_of(uint32_t a, uint32_t s, uint8_t out[16]) {
    for (int i = 0; i < 16; ++i) out[i] = static_cast<uint8_t>(0x30 + i * 7 + a * 13 + s * 3);
}
static uint32_t id_of(uint32_t a, uint32_t s) {
    uint8_t g[16];
    guid_of(a, s, g);
    return attr_id(g);
}
// Two mod attributes: "echo" (index 0, default 0) and "ward" (index 1, default 10, Points-like), each with four ids.
static const uint32_t kEcho = id_of(1, 0), kEchoBase = id_of(1, 1), kEchoMult = id_of(1, 2), kEchoAdd = id_of(1, 3);
static const uint32_t kWard = id_of(2, 0), kWardBase = id_of(2, 1), kWardMult = id_of(2, 2), kWardAdd = id_of(2, 3);
static const uint32_t kLater = id_of(3, 0);  // defined after its bonuses are given

static std::unique_ptr<Table> make_table(bool with_later = false) {
    auto t = std::make_unique<Table>();
    auto def = [&](uint32_t i, uint32_t a, float d) {
        Def& x = t->defs[i];
        for (uint32_t s = 0; s < 4; ++s) x.ids[s] = id_of(a, s);
        x.def = d;
        for (uint32_t s = 0; s < 4; ++s) t->put(x.ids[s], i << 2 | s);
        t->count = i + 1;
    };
    def(0, 1, 0.0f);
    def(1, 2, 10.0f);
    if (with_later) def(2, 3, 0.0f);
    return t;
}

// Item ids (the game's FNV-1a ids in a real game; any nonzero number here).
constexpr uint32_t kSword = 0x5307d001, kAxe = 0x5307d002, kChest = 0xc4e57001, kRing = 0x0a1a0001, kShield = 0x5410001,
                   kBow = 0xb0d0001, kArrow = 0xa770001, kGreatsword = 0x6e47001;
constexpr uint64_t kModA = 101, kModB = 202;  // two mods' owners (the registry is owner 0)

// One player's 11 slots: MainHand, Shield, Head, UpperBody, Arms, LowerBody, Feet, Ring0, Ring1, Arrow, Spell.
struct Gear {
    uint32_t s[kSlots] = {};
    Gear& hand(uint32_t i) { return s[0] = i, *this; }
    Gear& shield(uint32_t i) { return s[1] = i, *this; }
    Gear& chest(uint32_t i) { return s[3] = i, *this; }
    Gear& rings(uint32_t a, uint32_t b) { return s[7] = a, s[8] = b, *this; }
    Gear& arrows(uint32_t i) { return s[9] = i, *this; }
};

struct World {
    std::unique_ptr<Table> t = make_table();
    std::unique_ptr<Store> st = std::make_unique<Store>();
    Items items;
    std::unique_ptr<Applier> ap = std::make_unique<Applier>();
    uint64_t step = 0;
    bool pump(uint32_t entity, const Gear& g) {
        if (items.dirty()) items.publish();
        return ap->update(*t, *st, items, entity, g.s, ++step);
    }
    float get(uint32_t entity, uint32_t id) {
        uint32_t i = 0, s = 0;
        t->find(id, &i, &s);
        return read_value(*t, st->find(entity), i, s);
    }
};

// ---- the game's own grants (the natives) on the same slots, as modattr_test.cpp wires them ----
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
struct Site {
    Prog p;
    uint32_t attr, op, storage, sign, entity, over = 0, value;
    // the attribute by (a, slot) as guid_of makes it
    Site(uint32_t a, uint32_t slot, uint32_t ent, uint8_t oper, float v) {
        attr = p.var(kTypeAttrRef, 16);
        guid_of(a, slot, p.at(attr));
        op = p.var(kTypeMathOp, 1);
        p.set<uint8_t>(op, oper);
        storage = p.var(kTypeF32, 4);
        sign = p.var(kTypeBool, 1);
        entity = p.var(kTypeEntity, 4);
        p.set<uint32_t>(entity, ent);
        value = p.var(kTypeF32, 4);
        p.set<float>(value, v);
        p.args = {attr, op, storage, sign, entity, over, value};
    }
};

static void test_read_active() {
    std::vector<uint8_t> eq(1380, 0);
    const Layout l{};
    auto put = [&](uint32_t slot, uint32_t item, uint32_t entity) {
        std::memcpy(eq.data() + 8 + slot * 72 + 8, &item, 4);
        std::memcpy(eq.data() + 8 + slot * 72 + 20, &entity, 4);
    };
    put(0, kBow, 900);     // in hand, its impact running
    put(3, kChest, 901);   // worn
    put(9, kArrow, 0);     // the arrows the bow takes: in their slot, and no impact entity (an arrow has none): active
    put(10, 0, 0);         // no spell (the bow takes none)
    uint32_t out[kSlots];
    read_active(eq.data(), eq.size(), l, out);
    CHECK(out[0] == kBow && out[3] == kChest && out[9] == kArrow && out[1] == 0 && out[2] == 0 && out[10] == 0);
    put(9, 0, 0);          // the game cleared the slot (a sword in hand: the bow's arrows leave): nothing
    read_active(eq.data(), eq.size(), l, out);
    CHECK(out[9] == 0 && out[0] == kBow);
    read_active(nullptr, 0, l, out);  // no component: nothing
    CHECK(out[0] == 0 && out[3] == 0);
    read_active(eq.data(), 8 + 2 * 72, l, out);  // a component shorter than the layout: not the Equipment Kiln knows, nothing
    CHECK(out[0] == 0 && out[3] == 0);
    Layout bad = l;
    bad.count = 12;  // another slot count: never read
    read_active(eq.data(), eq.size(), bad, out);
    CHECK(out[0] == 0 && !bad.ok());
}

// ---- the reflection: every captured build's Equipment (sigdb/types/<side>/<exe>.json), and the fail-safes ----
struct JsonTypes final : TypeView {
    nlohmann::json doc;
    std::map<std::string, const nlohmann::json*> by;
    explicit JsonTypes(nlohmann::json d) : doc(std::move(d)) {
        for (const auto& t : doc["types"]) by[t.value("qualifiedName", "")] = &t;
    }
    const void* named(const char* q) const override {
        const auto it = by.find(q);
        return it == by.end() ? nullptr : it->second;
    }
    bool info(const void* t, uint32_t* kind, uint64_t* size, const void** inner) const override {
        if (!t) return false;
        const auto& j = *static_cast<const nlohmann::json*>(t);
        *kind = j.value("kind", 0u), *size = j.value("size", uint64_t{0});
        *inner = j.contains("inner") && j["inner"].is_string() ? named(j["inner"].get<std::string>().c_str()) : nullptr;
        return true;
    }
    bool own_field(const void* t, std::string_view name, uint64_t* offset, const void** type) const override {
        const auto& j = *static_cast<const nlohmann::json*>(t);
        if (!j.contains("fields")) return false;
        for (const auto& f : j["fields"])
            if (f.value("name", "") == name) {
                *offset = f.value("offset", uint64_t{0});
                *type = named(f.value("type", "").c_str());
                return true;
            }
        return false;
    }
};

static void test_reflect_captures(const std::filesystem::path& sigdb) {
    namespace fs = std::filesystem;
    if (!fs::is_directory(sigdb / "types")) {
        std::fprintf(stderr, "FAIL: no sigdb at %s (modattr_test.sh passes the repository's)\n", sigdb.string().c_str());
        ++g_fail;
        return;
    }
    // the newest build of each side (sigdb/builds: the highest steam_build) must be among the captures
    std::map<std::string, std::pair<int64_t, std::string>> newest;
    for (const auto& f : fs::directory_iterator(sigdb / "builds"))
        for (const char* side : {"client", "server"})
            if (f.is_directory() && f.path().filename() == side)
                for (const auto& b : fs::directory_iterator(f.path())) {
                    std::ifstream in(b.path());
                    const auto j = nlohmann::json::parse(in, nullptr, false);
                    if (!j.is_object() || !j.contains("steam_build") || !j["steam_build"].is_number_integer()) continue;
                    const int64_t sb = j["steam_build"].get<int64_t>();
                    if (sb > newest[side].first) newest[side] = {sb, b.path().stem().string()};
                }
    int captures = 0;
    std::set<std::string> verified;
    for (const char* side : {"client", "server"})
        for (const auto& f : fs::directory_iterator(sigdb / "types" / side)) {
            std::ifstream in(f.path());
            nlohmann::json doc = nlohmann::json::parse(in);
            if (!doc.contains("schema")) {  // a capture of the first format: a few types only (c5c9fe50, nine), no statement on the rest
                std::printf("  %s/%.8s: a partial capture (no schema), not judged\n", side, f.path().stem().string().c_str());
                continue;
            }
            JsonTypes v(std::move(doc));
            Layout l;
            std::string why;
            const bool ok = reflect(v, &l, &why);
            const Layout want{};
            CHECK(ok && l.impacts == want.impacts && l.stride == want.stride && l.count == kSlots && l.item == want.item &&
                  l.component == want.component);
            if (!ok) std::fprintf(stderr, "  %s/%s: %s\n", side, f.path().stem().string().c_str(), why.c_str());
            ++captures;
            verified.insert(std::string(side) + "/" + f.path().stem().string());
        }
    for (const char* side : {"client", "server"}) {
        const bool has = verified.count(std::string(side) + "/" + newest[side].second) > 0;
        CHECK(has);
        std::printf("  the newest %s build (steam %lld, %.8s): Equipment.equipmentImpacts %s\n", side, static_cast<long long>(newest[side].first),
                    newest[side].second.c_str(), has ? "reflected as Kiln reads it" : "NOT CAPTURED in sigdb/types");
    }
    CHECK(captures >= 2);
    // the fail-safes, on the current server build's types with one thing changed each: item bonuses off, never a guess
    const fs::path cur = sigdb / "types" / "server" / (newest["server"].second + ".json");
    std::ifstream in(cur);
    const nlohmann::json base = nlohmann::json::parse(in, nullptr, false);
    if (!base.is_object()) return;
    auto mutate = [&](const std::function<void(nlohmann::json&)>& f) {
        nlohmann::json d = base;
        for (auto& t : d["types"]) f(t);
        JsonTypes v(std::move(d));
        Layout l;
        std::string why;
        const bool ok = reflect(v, &l, &why);
        return ok ? std::string() : why;
    };
    // a twelfth slot
    std::string why = mutate([](nlohmann::json& t) {
        if (t["qualifiedName"] == "keen::StaticArray<keen::ecs::ItemImpact,11>") t["size"] = 12 * 72;
    });
    CHECK(why.find("12 slots") != std::string::npos);
    // an item id of 8 bytes
    why = mutate([](nlohmann::json& t) {
        if (t["qualifiedName"] != "keen::ItemId") return;
        t["size"] = 8;
        t["kind"] = 18;
        t.erase("inner");
    });
    CHECK(why.find("not 4 bytes") != std::string::npos);
    // entityId renamed: not the ItemImpact Kiln knows
    why = mutate([](nlohmann::json& t) {
        if (t["qualifiedName"] == "keen::ecs::ItemImpact")
            for (auto& f : t["fields"])
                if (f["name"] == "entityId") f["name"] = "impactEntity";
    });
    CHECK(why.find("entityId") != std::string::npos);
    // no Equipment at all
    why = mutate([](nlohmann::json& t) {
        if (t["qualifiedName"] == "keen::ecs::Equipment") t["qualifiedName"] = "keen::ecs::Equipment2";
    });
    CHECK(why.find("no keen::ecs::Equipment") != std::string::npos);
    // the array no longer fits in the component
    why = mutate([](nlohmann::json& t) {
        if (t["qualifiedName"] == "keen::ecs::Equipment") t["size"] = 100;
    });
    CHECK(!why.empty());
    std::printf("  %d captured builds reflect Equipment.equipmentImpacts as Kiln reads it\n", captures);
}

static void test_items_table() {
    Items it;
    CHECK(it.put(kModA, kSword, kEcho, 0.1) && it.put(kModB, kSword, kEcho, 0.05) && it.put(0, kSword, kEchoBase, 2.0));
    CHECK(!it.put(kModA, kSword, kEcho, NAN) && !it.put(kModA, 0, kEcho, 1) && !it.put(kModA, kSword, 0, 1));
    it.publish();
    const uint64_t g1 = it.generation();
    auto [b, e] = it.of(kSword);
    CHECK(e - b == 2);
    double echo = 0, base = 0;
    for (const Bonus* x = b; x != e; ++x) (x->attribute == kEcho ? echo : base) = x->value;
    CHECK(near(echo, 0.15) && near(base, 2.0));  // two mods' bonuses of one attribute on one item stack
    CHECK(echo == of_q(q_of(0.1 + 0.05)));        // summed as written, then one step: 0.15's (review), not two steps' sum
    // an owner moved, the sum did not: no new generation
    it.put(kModA, kSword, kEcho, 0.05);
    it.put(kModB, kSword, kEcho, 0.1);
    it.publish();
    CHECK(it.generation() == g1);
    // one mod unloads: only its own go
    it.clear(kModA);
    it.publish();
    CHECK(it.generation() == g1 + 1);
    Bonus all[8];
    uint64_t g = 0;
    CHECK(it.copy(0, all, 8, &g) == 2 && g == g1 + 1);
    CHECK(it.copy(kSword, nullptr, 0, nullptr) == 2 && it.copy(kAxe, all, 8, nullptr) == 0 && it.items() == 1);
    // 0 removes
    it.put(kModB, kSword, kEcho, 0);
    it.put(0, kSword, kEchoBase, 0);
    it.publish();
    CHECK(it.copy(0, nullptr, 0, nullptr) == 0 && it.entries() == 0);
}

// Equip, unequip, swap: the value is exactly the game's own grants plus the active items' bonuses, every time.
static void test_equip_and_exact() {
    World w;
    w.items.put(kModA, kSword, kEcho, 0.15);
    w.items.put(kModA, kChest, kEcho, 0.1);
    w.items.put(kModA, kChest, kWardBase, 3);
    w.items.put(kModA, kRing, kEchoMult, 0.5);  // a multiplier: Base x (1 + 0.5) + Adder
    const uint32_t p = 1;
    CHECK(w.pump(p, Gear{}));  // first look: nothing, no row
    CHECK(!w.st->find(p) && w.get(p, kEcho) == 0.0f);
    w.pump(p, Gear{}.hand(kSword));
    CHECK(near(w.get(p, kEcho), 0.15) && near(w.get(p, kEchoAdd), 0.15));
    w.pump(p, Gear{}.hand(kSword).chest(kChest));
    CHECK(near(w.get(p, kEcho), 0.25) && near(w.get(p, kWard), 13.0) && near(w.get(p, kWardBase), 13.0));
    // a game grant (a buff) on top, through the natives: Base +5
    Counters k;
    Site buff(1, 1, p, kAdd, 5.0f);  // echo's Base
    handle(kApply, buff.p.call(), *w.t, *w.st, k);
    w.pump(p, Gear{}.hand(kSword).chest(kChest).rings(kRing, 0));
    CHECK(near(w.get(p, kEcho), 5 * 1.5 + 0.25));
    // the ring twice: each ring's bonus counts, as each ring runs its own program
    w.pump(p, Gear{}.hand(kSword).chest(kChest).rings(kRing, kRing));
    CHECK(near(w.get(p, kEcho), 5 * 2.0 + 0.25));
    // 10,000 equip/unequip cycles with the buff coming and going between them: bit-exact at the end
    const Gear full = Gear{}.hand(kSword).chest(kChest).rings(kRing, kRing);
    const float v0 = w.get(p, kEcho), w0 = w.get(p, kWard);
    for (int c = 0; c < 10000; ++c) {
        w.pump(p, Gear{});
        if (c % 3 == 0) handle(kRevert, buff.p.call(), *w.t, *w.st, k);
        w.pump(p, Gear{}.hand(kSword));
        if (c % 3 == 0) handle(kApply, buff.p.call(), *w.t, *w.st, k);
        w.pump(p, full);
    }
    CHECK(same(w.get(p, kEcho), v0) && same(w.get(p, kWard), w0));
    w.pump(p, Gear{});
    handle(kRevert, buff.p.call(), *w.t, *w.st, k);
    CHECK(w.get(p, kEcho) == 0.0f && w.get(p, kWard) == 10.0f && w.get(p, kEchoMult) == 1.0f);
    // a set (code's Set, the setAttribute native's) while a bonus is on: the slot is the whole value, as the game's would be
    w.pump(p, Gear{}.hand(kSword));
    float after = 0;
    CHECK(change(*w.t, *w.st, p, 0, kAdder, kSet, 1.0f, &after) && near(after, 1.0) && near(w.get(p, kEcho), 1.0));
    w.pump(p, Gear{});  // the sword goes after the set: its 0.15 goes with it
    CHECK(near(w.get(p, kEcho), 0.85));
    // a multiply (ApplyChange's Mul) of the whole slot, bonus included, and its revert: exactly back
    w.pump(p, Gear{}.hand(kSword));
    Site mul(1, 3, p, kMul, 2.0f);
    handle(kApply, mul.p.call(), *w.t, *w.st, k);
    CHECK(near(w.get(p, kEcho), 2.0));
    handle(kRevert, mul.p.call(), *w.t, *w.st, k);
    CHECK(near(w.get(p, kEcho), 1.0));
    change(*w.t, *w.st, p, 0, kAdder, kSet, 0.15f, &after);
    w.pump(p, Gear{});
    CHECK(near(w.get(p, kEcho), 0.0));
}

// Two mods stack; one mod's unload mid-equip takes only its own; the registry layer (owner 0) and a block's add.
static void test_owners_and_unload() {
    World w;
    const uint32_t p = 2;
    w.items.put(kModA, kSword, kEcho, 0.1);   // mod A's gear block
    w.items.put(kModB, kSword, kEcho, 0.05);  // mod B adds to mod A's sword (or to a game sword) through the registry
    w.items.put(0, kSword, kEcho, 0.02);      // the registry's composed value
    w.pump(p, Gear{}.hand(kSword));
    CHECK(near(w.get(p, kEcho), 0.17));
    w.items.clear(kModA);  // mod A unloads while the sword is in hand
    w.pump(p, Gear{}.hand(kSword));
    CHECK(near(w.get(p, kEcho), 0.07));
    // one mod alters another's bonus: the registry's composed value replaces its own layer's
    w.items.put(0, kSword, kEcho, 0.12);
    w.pump(p, Gear{}.hand(kSword));
    CHECK(near(w.get(p, kEcho), 0.17));
    // a registry edit and an equip change in the same step: one set, the new item with the new value
    w.items.put(0, kAxe, kEcho, 0.3);
    w.items.put(0, kSword, kEcho, 0);
    w.pump(p, Gear{}.hand(kAxe));
    CHECK(near(w.get(p, kEcho), 0.3));
    // every owner gone (a world's end for the registry, unloads): nothing left
    w.items.clear(0);
    w.items.clear(kModB);
    w.pump(p, Gear{}.hand(kAxe));
    CHECK(w.get(p, kEcho) == 0.0f);
}

// A player leaves with bonuses live; another player gets the same entity id; a late revert of the first's buff arrives.
static void test_leave_and_id_reuse() {
    World w;
    const uint32_t p = 3;
    w.items.put(kModA, kSword, kEcho, 0.4);
    w.items.put(kModA, kChest, kEcho, 0.2);
    Counters k;
    Site buff(1, 0, p, kAdd, 1.0f);
    handle(kApply, buff.p.call(), *w.t, *w.st, k);
    w.pump(p, Gear{}.hand(kSword));
    CHECK(near(w.get(p, kEcho), 1.4));
    // the player leaves: the store clears the row, the applier forgets the holder
    w.st->clear(p);
    w.ap->forget(p);
    CHECK(w.get(p, kEcho) == 0.0f);
    // the next player under the same id wears only the chest
    w.pump(p, Gear{}.chest(kChest));
    CHECK(near(w.get(p, kEcho), 0.2));
    // the first player's buff ends late: nothing is taken from the new player
    handle(kRevert, buff.p.call(), *w.t, *w.st, k);
    CHECK(near(w.get(p, kEcho), 0.2));
    // a clear the applier was not told of (a mod reset the entity): its row's generation moved, so it sets it again
    w.st->clear(p);
    CHECK(w.get(p, kEcho) == 0.0f);
    CHECK(w.pump(p, Gear{}.chest(kChest)) && near(w.get(p, kEcho), 0.2));
    // the world closes: everything goes; the next world's first look sets it again
    w.st->reset();
    w.ap->reset();
    w.pump(p, Gear{}.chest(kChest));
    CHECK(near(w.get(p, kEcho), 0.2));
}

// Death and respawn (review of lane modattr-equip; the lab cannot kill its bot): the game clears the player's impact slots while
// it is dead (or keeps them: either way Kiln follows the slots), the entity keeps its id, or the sweep finds it gone and clears its
// row; at respawn the slots fill again. Every value is exactly the gear's again, the game's own grants from before death taken
// back exactly when they end.
static void test_death_and_respawn() {
    World w;
    const uint32_t p = 6;
    w.items.put(kModA, kSword, kEcho, 0.4);
    w.items.put(kModA, kChest, kWardBase, 3);
    const Gear gear = Gear{}.hand(kSword).chest(kChest);
    Counters k;
    Site food(1, 0, p, kAdd, 1.0f);  // a food buff on Echo from before the death
    handle(kApply, food.p.call(), *w.t, *w.st, k);
    w.pump(p, gear);
    CHECK(near(w.get(p, kEcho), 1.4) && near(w.get(p, kWard), 13.0));
    // dead: the game empties the slots for some steps (the gear stays in the inventory)
    for (int i = 0; i < 30; ++i) w.pump(p, Gear{});
    CHECK(near(w.get(p, kEcho), 1.0) && near(w.get(p, kWard), 10.0));
    // the buff ends while dead (its revert): exactly the buff's amount goes
    handle(kRevert, food.p.call(), *w.t, *w.st, k);
    CHECK(w.get(p, kEcho) == 0.0f);
    // respawn: the slots fill again
    w.pump(p, gear);
    CHECK(near(w.get(p, kEcho), 0.4) && near(w.get(p, kWard), 13.0));
    // a death the slots never show (the game keeps them), and the sweep clearing the row meanwhile (the entity was gone at a sweep):
    // the row's generation moved, so the same gear is set again at the next look
    w.st->clear(p);
    CHECK(w.get(p, kEcho) == 0.0f);
    CHECK(w.pump(p, gear) && near(w.get(p, kEcho), 0.4) && near(w.get(p, kWard), 13.0));
    // 200 deaths: bit-exact
    const float e0 = w.get(p, kEcho), w0 = w.get(p, kWard);
    for (int d = 0; d < 200; ++d) {
        handle(kApply, food.p.call(), *w.t, *w.st, k);
        w.pump(p, Gear{});
        if (d % 2) w.st->clear(p);  // half of them with the row cleared too
        handle(kRevert, food.p.call(), *w.t, *w.st, k);
        w.pump(p, gear);
    }
    CHECK(same(w.get(p, kEcho), e0) && same(w.get(p, kWard), w0));
}

// A player who joins with gear on: the first look already finds the slots filled (the game fills them in its first steps), maybe
// after the natives gave the player a grant of their own (food eaten before Kiln's first Pre): the layer goes on top of it, and the
// grant's revert takes back only the grant.
static void test_join_with_gear() {
    World w;
    const uint32_t p = 7;
    w.items.put(kModA, kChest, kEcho, 0.25);
    w.items.put(kModA, kRing, kEchoMult, 0.5);
    Counters k;
    Site food(1, 1, p, kAdd, 2.0f);  // Echo's Base +2 before the first look
    handle(kApply, food.p.call(), *w.t, *w.st, k);
    CHECK(w.pump(p, Gear{}.chest(kChest).rings(kRing, 0)));  // the very first look: gear on
    CHECK(near(w.get(p, kEcho), 2 * 1.5 + 0.25));
    const Holder* h = w.ap->find(p);
    CHECK(h && h->set && h->items[3] == kChest && h->items[7] == kRing);
    handle(kRevert, food.p.call(), *w.t, *w.st, k);
    CHECK(near(w.get(p, kEcho), 0.25));
    // a second player joins under another id with the same gear: computed on its own
    CHECK(w.pump(8, Gear{}.chest(kChest)) && near(w.get(8, kEcho), 0.25) && near(w.get(p, kEcho), 0.25));
}

// What the game decides is what counts: a two-handed weapon takes the shield out of its slot (the game leaves the slot
// empty), arrows count with the bow in hand only (the game fills the Arrow slot then), a swap is two steps (out, then in).
static void test_game_rules_are_the_slots() {
    World w;
    const uint32_t p = 4;
    w.items.put(kModA, kShield, kEcho, 0.2);
    w.items.put(kModA, kGreatsword, kEcho, 0.5);
    w.items.put(kModA, kSword, kEcho, 0.1);
    w.items.put(kModA, kBow, kEcho, 0.05);
    w.items.put(kModA, kArrow, kEcho, 0.01);
    w.pump(p, Gear{}.hand(kSword).shield(kShield));
    CHECK(near(w.get(p, kEcho), 0.3));
    w.pump(p, Gear{}.shield(kShield));          // the game's swap: the sword's impact goes first
    w.pump(p, Gear{}.hand(kGreatsword));        // the greatsword in, the shield's slot disabled by it
    CHECK(near(w.get(p, kEcho), 0.5));
    w.pump(p, Gear{}.hand(kBow).arrows(kArrow));
    CHECK(near(w.get(p, kEcho), 0.06));
    // weapon swap spam: 5,000 swaps, every set exact
    for (int i = 0; i < 5000; ++i) w.pump(p, i % 2 ? Gear{}.hand(kSword).shield(kShield) : Gear{}.hand(kGreatsword));
    CHECK(near(w.get(p, kEcho), 0.3));  // the last (4,999) holds the sword and the shield
    w.pump(p, Gear{});
    CHECK(w.get(p, kEcho) == 0.0f);
}

// Nothing moved: no set, no work, no allocation; a definition after the bonus applies when it comes; capacity.
static void test_no_work_and_definitions() {
    World w;
    const uint32_t p = 5;
    w.items.put(kModA, kSword, kLater, 2.0);  // an attribute no mod has defined yet
    w.items.put(kModA, kSword, kEcho, 0.1);
    CHECK(w.pump(p, Gear{}.hand(kSword)));
    CHECK(near(w.get(p, kEcho), 0.1));
    const uint64_t applied = w.ap->applied();
    const uint64_t a0 = g_allocs.load();
    for (int i = 0; i < 1000; ++i) CHECK(!w.pump(p, Gear{}.hand(kSword)));
    CHECK(w.ap->applied() == applied);
    // a change of items allocates nothing either (the layer exists)
    for (int i = 0; i < 1000; ++i) w.pump(p, i % 2 ? Gear{}.hand(kSword) : Gear{});
    CHECK(g_allocs.load() == a0);
    // the attribute is defined now (a new table): the holder is computed again and the bonus counts
    w.t = make_table(true);  // the same definitions, plus the later one (a new table, as define publishes)
    CHECK(w.pump(p, Gear{}.hand(kSword)));
    uint32_t i = 0, s = 0;
    CHECK(w.t->find(kLater, &i, &s) && near(read_value(*w.t, w.st->find(p), i, kRoot), 2.0));
    // the store full: the set is refused and counted, and tried again at the next step
    World full;
    for (uint32_t e = 100; e < 100 + kEntities; ++e) {
        float after;
        change(*full.t, *full.st, e, 0, kRoot, kAdd, 1.0f, &after);
    }
    full.items.put(kModA, kSword, kEcho, 0.1);
    CHECK(!full.pump(7, Gear{}.hand(kSword)) && full.ap->refused() == 1);
    CHECK(!full.pump(7, Gear{}.hand(kSword)) && full.ap->refused() == 2);
}

#ifdef MODATTR_TSAN
// The applier on the tick thread while the natives grant and revert on job threads and readers read on their own threads.
static void test_threads() {
    World w;
    w.items.put(kModA, kSword, kEcho, 0.25);
    w.items.put(kModA, kChest, kEchoBase, 1.0);
    constexpr uint32_t kPlayers = 4;
    std::atomic<bool> stop{false};
    Counters k;
    std::vector<std::thread> jobs;
    for (int j = 0; j < 4; ++j)
        jobs.emplace_back([&, j] {
            for (int r = 0; r < 3000; ++r) {
                Site s(1, 0, 1 + (r + j) % kPlayers, kAdd, 1.0f);
                handle(kApply, s.p.call(), *w.t, *w.st, k);
                handle(kRevert, s.p.call(), *w.t, *w.st, k);
            }
        });
    std::thread reader([&] {
        double sink = 0;
        while (!stop.load()) {
            for (uint32_t e = 1; e <= kPlayers; ++e) sink += read_value(*w.t, w.st->find(e), 0, kRoot);
            Bonus b[4];
            w.items.copy(0, b, 4, nullptr);
        }
        (void)sink;
    });
    for (int step = 0; step < 4000; ++step)
        for (uint32_t e = 1; e <= kPlayers; ++e)
            w.pump(e, (step + e) % 3 == 0 ? Gear{} : (step % 2 ? Gear{}.hand(kSword) : Gear{}.hand(kSword).chest(kChest)));
    for (auto& x : jobs) x.join();
    stop = true;
    reader.join();
    for (uint32_t e = 1; e <= kPlayers; ++e) w.pump(e, Gear{});
    for (uint32_t e = 1; e <= kPlayers; ++e) CHECK(w.get(e, kEcho) == 0.0f && w.get(e, kEchoBase) == 0.0f);
}
#endif

int main(int argc, char** argv) {
    CHECK(kEcho && kEchoBase != kEcho && kWard != kEcho && kLater != kWard);  // distinct ids
    test_read_active();
    test_reflect_captures(argc > 1 ? std::filesystem::path(argv[1]) : std::filesystem::path(__FILE__).parent_path() / "../../../../sigdb");
    test_items_table();
    test_equip_and_exact();
    test_owners_and_unload();
    test_leave_and_id_reuse();
    test_death_and_respawn();
    test_join_with_gear();
    test_game_rules_are_the_slots();
    test_no_work_and_definitions();
#ifdef MODATTR_TSAN
    test_threads();
#endif
    std::printf("modattr equip: %d checks passed, %d failed\n", g_ok, g_fail);
    return g_fail ? 1 : 0;
}
