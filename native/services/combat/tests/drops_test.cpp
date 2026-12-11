// SPDX-License-Identifier: MIT
// kiln.combat's death drops (drops_core.h) on the host: the corpse scan's baseline, second-sighting reports, and (kiln#244,
// since 0.2.0-dev.32.37) the claim of a drop a player opens before any scan reported it.
#include <cstdio>
#include <unordered_set>
#include <vector>

#include "../drops_core.h"

using namespace kc::drops;

static int g_fail = 0;
#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            ++g_fail;                                                        \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
        }                                                                    \
    } while (0)

constexpr uint32_t kCorpse = 2542, kBag = 2558, kChest = 2600, kGrave = 2601, kOther = 2700;
static const std::unordered_set<uint32_t> kLoot = {kBag, kChest, kOther};
static bool is_loot(uint32_t e) { return kLoot.count(e) != 0; }

static uint32_t mine_of(uint32_t) { return kCorpse; }  // one watched corpse: every container is its own

static Corpse fresh() {
    Corpse c;  // as combat.cpp's watch_corpse makes it: the baseline is still to take
    c.at = {10, 0, 10};
    c.killer = 7;
    return c;
}

static void baseline_and_second_sighting() {
    Corpse c = fresh();
    CHECK(c.baseline);
    std::vector<uint32_t> report;
    // at death a chest of a LootContainer template and a grave already lie near the corpse: never reported
    scan(kCorpse, c, {kChest, kGrave}, is_loot, mine_of, report);
    CHECK(!c.baseline && report.empty() && c.before.count(kChest) && c.before.count(kGrave));
    // the bag appears: seen once, reported on the next scan; the chest never
    scan(kCorpse, c, {kChest, kGrave, kBag}, is_loot, mine_of, report);
    CHECK(report.empty() && c.sighted.count(kBag));
    scan(kCorpse, c, {kChest, kGrave, kBag}, is_loot, mine_of, report);
    CHECK(report.size() == 1 && report[0] == kBag);
    report.clear();
    scan(kCorpse, c, {kChest, kGrave, kBag}, is_loot, mine_of, report);
    CHECK(report.empty());  // once
}

static void corpse_with_an_inventory_at_death_still_counts() {
    // the corpse itself is never part of the baseline: it counts once it has an Inventory, whenever it got one
    Corpse c = fresh();
    std::vector<uint32_t> report;
    scan(kCorpse, c, {kCorpse}, is_loot, mine_of, report);
    CHECK(!c.before.count(kCorpse));
    scan(kCorpse, c, {kCorpse}, is_loot, mine_of, report);
    scan(kCorpse, c, {kCorpse}, is_loot, mine_of, report);
    CHECK(report.size() == 1 && report[0] == kCorpse);
}

static void claim_before_the_first_report() {
    Corpses cs;
    cs[kCorpse] = fresh();
    const KilnVec3 at{11, 0, 11}, far{30, 0, 30};
    const auto no_inv = [](uint32_t) { return false; };
    // no baseline yet: nothing is claimed (what was there before cannot be told apart)
    CHECK(claim(cs, kBag, &at, is_loot, no_inv) == 0);
    std::vector<uint32_t> report;
    scan(kCorpse, cs[kCorpse], {kChest}, is_loot, mine_of, report);
    // the bag appeared after the last scan: a player opens it, it is claimed once, and no scan reports it
    CHECK(claim(cs, kBag, &at, is_loot, no_inv) == kCorpse);
    CHECK(claim(cs, kBag, &at, is_loot, no_inv) == 0);
    scan(kCorpse, cs[kCorpse], {kChest, kBag}, is_loot, mine_of, report);
    scan(kCorpse, cs[kCorpse], {kChest, kBag}, is_loot, mine_of, report);
    CHECK(report.empty());
    // the chest that was there before, a grave (not of a loot template), a bag 4 m off, an unknown position: never
    CHECK(claim(cs, kChest, &at, is_loot, no_inv) == 0);
    CHECK(claim(cs, kGrave, &at, is_loot, no_inv) == 0);
    CHECK(claim(cs, kOther, &far, is_loot, no_inv) == 0);
    CHECK(claim(cs, kOther, nullptr, is_loot, no_inv) == 0);
    CHECK(claim(cs, 0, &at, is_loot, no_inv) == 0);
}

static void claim_of_sighted_reported_and_the_corpse() {
    Corpses cs;
    cs[kCorpse] = fresh();
    std::vector<uint32_t> report;
    const KilnVec3 at{11, 0, 11};
    scan(kCorpse, cs[kCorpse], {}, is_loot, mine_of, report);
    scan(kCorpse, cs[kCorpse], {kBag}, is_loot, mine_of, report);  // sighted once
    // sighted: claimed even where its position is unknown
    CHECK(claim(cs, kBag, nullptr, is_loot, [](uint32_t) { return false; }) == kCorpse);
    // reported by a scan: not claimed again
    scan(kCorpse, cs[kCorpse], {kOther}, is_loot, mine_of, report);
    scan(kCorpse, cs[kCorpse], {kOther}, is_loot, mine_of, report);
    CHECK(report.size() == 1 && report[0] == kOther);
    CHECK(claim(cs, kOther, &at, is_loot, [](uint32_t) { return false; }) == 0);
    // the corpse turned into loot: claimed once it has an Inventory
    CHECK(claim(cs, kCorpse, &at, is_loot, [](uint32_t) { return false; }) == 0);
    CHECK(claim(cs, kCorpse, &at, is_loot, [](uint32_t e) { return e == kCorpse; }) == kCorpse);
    CHECK(claim(cs, kCorpse, &at, is_loot, [](uint32_t e) { return e == kCorpse; }) == 0);
}

static void one_container_belongs_to_one_corpse() {
    // kiln#244 lab: an enemy killed where another died moments before; its bag is the nearest corpse's, the newest on a tie
    Corpses cs;
    cs[kCorpse] = fresh();
    Corpse b = fresh();
    b.step = 10;  // died later, at the same spot
    cs[3000] = b;
    Corpse far = fresh();
    far.at = {13, 0, 10};
    far.step = 20;
    cs[3001] = far;
    std::vector<uint32_t> report;
    for (auto id : {kCorpse, 3000u, 3001u}) scan(id, cs[id], {}, is_loot, mine_of, report);
    const KilnVec3 at{10, 0, 10};
    CHECK(owner(cs, kBag, at) == 3000);                         // the same distance: the later death
    CHECK(owner(cs, kBag, KilnVec3{12.5, 0, 10}) == 3001);     // nearer the third one
    CHECK(owner(cs, kBag, KilnVec3{30, 0, 10}) == 0);
    const auto owner_of = [&](uint32_t e) { return owner(cs, e, at); };
    for (int i = 0; i < 2; ++i)
        for (auto id : {kCorpse, 3000u, 3001u}) scan(id, cs[id], {kBag}, is_loot, owner_of, report);
    CHECK(report.size() == 1 && report[0] == kBag && cs[3000].reported.count(kBag));  // reported once, to its owner
    CHECK(owner(cs, kBag, at) == 0);                            // taken
    CHECK(claim(cs, kBag, &at, is_loot, [](uint32_t) { return false; }) == 0);
    // claimed before any scan: the owner gets it, and no scan reports it again
    CHECK(claim(cs, kOther, &at, is_loot, [](uint32_t) { return false; }) == 3000);
    report.clear();
    for (int i = 0; i < 2; ++i)
        for (auto id : {kCorpse, 3000u, 3001u}) scan(id, cs[id], {kOther}, is_loot, owner_of, report);
    CHECK(report.empty());
}

int main() {
    baseline_and_second_sighting();
    corpse_with_an_inventory_at_death_still_counts();
    claim_before_the_first_report();
    claim_of_sighted_reported_and_the_corpse();
    one_container_belongs_to_one_corpse();
    std::printf("drops_test: %s\n", g_fail ? "FAILED" : "ok");
    return g_fail ? 1 : 0;
}
