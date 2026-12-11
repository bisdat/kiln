// SPDX-License-Identifier: MIT
// kiln.combat's death drops (DROPS events): which loot entities near a watched corpse are its drops, without the game, so
// the host tests run it (tests/drops_test.cpp). combat.cpp scans the DestroyOnLoot entities every 12 steps while a corpse is
// watched (scan below) and, since 0.2.0-dev.32.37 (kiln#244), answers claim() when a player is about to open a container
// it has not reported yet: most enemy containers fill on that first open, so EntityDropsEvent has to come before it.
#pragma once
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "kiln_api.h"

namespace kc::drops {

struct Corpse {
    KilnVec3 at{};
    uint64_t step = 0;
    uint32_t killer = 0;
    bool baseline = true;                     // next scan records what was already there
    std::unordered_set<uint32_t> before;      // loot entities near it at death (never reported)
    std::unordered_set<uint32_t> sighted;     // seen once; reported on the next scan
    std::unordered_set<uint32_t> reported;    // reported by a scan or claimed
};

using Corpses = std::unordered_map<uint32_t, Corpse>;

// A drop is within 4 m of the corpse.
inline bool within_4m(const KilnVec3& a, const KilnVec3& b) {
    const double dx = a.x - b.x, dy = a.y - b.y, dz = a.z - b.z;
    return dx * dx + dy * dy + dz * dz <= 16.0;
}

// Some corpse reported (or claimed) the loot entity already.
inline bool taken(const Corpses& corpses, uint32_t e) {
    for (const auto& [id, c] : corpses)
        if (c.reported.count(e)) return true;
    return false;
}

// The corpse a loot entity at `at` belongs to: the nearest watched corpse within 4 m that has taken its baseline and did
// not have it near at its death; on a tie, the latest death. 0: none, or another corpse took it already. One container is
// one drop (kiln#244 lab: enemies killed where another died moments before had their containers reported to both).
inline uint32_t owner(const Corpses& corpses, uint32_t e, const KilnVec3& at) {
    if (taken(corpses, e)) return 0;
    uint32_t best = 0;
    double best_d = 0;
    uint64_t best_step = 0;
    for (const auto& [id, c] : corpses) {
        if (c.baseline || c.before.count(e)) continue;
        const double dx = at.x - c.at.x, dy = at.y - c.at.y, dz = at.z - c.at.z, d = dx * dx + dy * dy + dz * dz;
        if (d > 16.0) continue;
        if (!best || d < best_d || (d == best_d && c.step > best_step)) best = id, best_d = d, best_step = c.step;
    }
    return best;
}

// One scan of one corpse. `nearby`: the loot entities within 4 m of it (and the corpse itself once it has an Inventory);
// is_loot(e): e is of a LootContainer_* template; owner_of(e): owner() of e at its position. Appends the containers to
// report now. The first scan after the death is the baseline (what was there before is never reported); a container is
// reported on its second sighting (>= 12 steps old), so a container the game fills as it appears (default_inventory) has
// filled; a container another corpse owns is left to it.
template <class IsLoot, class OwnerOf>
void scan(uint32_t corpse_id, Corpse& c, const std::vector<uint32_t>& nearby, IsLoot&& is_loot, OwnerOf&& owner_of,
          std::vector<uint32_t>& report) {
    if (c.baseline) {
        c.baseline = false;
        for (uint32_t e : nearby)
            if (e != corpse_id) c.before.insert(e);  // the corpse itself counts once it has an Inventory, whenever it got it
        return;
    }
    for (uint32_t e : nearby) {
        if (c.before.count(e) || c.reported.count(e)) continue;
        if (e != corpse_id && !is_loot(e)) {  // e.g. a player's grave next to the corpse: never touch it
            c.before.insert(e);
            continue;
        }
        if (e != corpse_id && owner_of(e) != corpse_id) continue;  // another corpse's (or reported by it)
        if (c.sighted.insert(e).second) continue;  // first sighting: report on the next scan (inventory filled)
        c.reported.insert(e);
        report.push_back(e);
    }
}

// A player is about to open `container` (kiln#244): when it is a drop of a watched corpse that no scan reported yet, it is
// claimed (marked reported: no scan reports it again) and its corpse returned; else 0 (not a drop, or reported already).
// at: the container's position (nullptr: unknown, only the corpse itself and containers already sighted are claimed);
// is_loot(e): of a LootContainer_* template; has_inventory(e): the corpse turned into loot. The corpse is owner()'s.
template <class IsLoot, class HasInventory>
uint32_t claim(Corpses& corpses, uint32_t container, const KilnVec3* at, IsLoot&& is_loot, HasInventory&& has_inventory) {
    if (!container || taken(corpses, container)) return 0;
    uint32_t id = 0;
    if (corpses.count(container)) {
        if (has_inventory(container)) id = container;
    } else if (at) {
        if (is_loot(container)) id = owner(corpses, container, *at);
    } else {
        for (const auto& [cid, c] : corpses)
            if (c.sighted.count(container)) {
                id = cid;
                break;
            }
    }
    if (!id) return 0;
    corpses[id].reported.insert(container);
    return id;
}

}  // namespace kc::drops
