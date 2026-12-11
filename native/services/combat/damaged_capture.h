// SPDX-License-Identifier: MIT
// Active-step hit metadata for EntityDamagedEvent (program_id and post-armour type weights), across held and unheld
// paths without forcing a 1-step hit hold when no pre-apply hit subscriber exists.
#pragma once
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "damage_core.h"
#include "services/kiln_combat.h"

namespace kc::damaged {

struct ActiveHitMeta {
    uint32_t program_id = 0;
    bool has_damage_parts = false;
    float final_value[KILN_DAMAGE_TYPES] = {};
};

using ActiveLandings = std::unordered_map<uint64_t, ActiveHitMeta>;

struct DamagedParts {
    uint64_t id = 0;
    float final_value[KILN_DAMAGE_TYPES] = {};
};

inline bool wants_damage_capture(uint32_t interest) {
    return (interest & (KILN_COMBAT_MASK(KILN_COMBAT_HURT) | KILN_COMBAT_MASK(KILN_COMBAT_HEAL) |
                        KILN_COMBAT_MASK(KILN_COMBAT_DAMAGED))) != 0;
}

inline void stage_unheld(ActiveLandings& active, const kc::damage::Landings& parts,
                         const std::unordered_set<uint64_t>& held_groups) {
    for (const auto& p : parts) {
        if (!held_groups.empty() && held_groups.count(p.group) != 0) continue;
        ActiveHitMeta meta;
        meta.program_id = p.program_id;
        meta.has_damage_parts = true;
        std::memcpy(meta.final_value, p.final_value, sizeof meta.final_value);
        active[p.group] = meta;
    }
}

inline void stage_released(ActiveLandings& active, uint64_t group, uint32_t program_id, bool has_damage_parts,
                           const float* final_value) {
    if (!has_damage_parts && !program_id) return;
    ActiveHitMeta meta;
    meta.program_id = program_id;
    meta.has_damage_parts = has_damage_parts;
    if (has_damage_parts && final_value) std::memcpy(meta.final_value, final_value, sizeof meta.final_value);
    active[group] = meta;
}

// The DAMAGED event of one level of a hit (0.2.0-dev.32.37). The conclusion calls applyHitToEntity once per ImpactHierarchy
// level of the hit (a weak spot, its parent, the creature; docs/re/combat.md "The hit pipeline"), and each level whose Health
// changed reports itself: `target` is that level. `part` is the hit's root target (fill_from_hit put it in `target`: the
// record's rootTarget, else its target), the same on every level, so (impact_id, part) is one hit however many levels it
// changed (Kiln.Abilities' hit-dealt trigger counts it once; EntityDamagedEvent.RootTarget).
inline void level_identity(KilnCombatEvent& ev, uint32_t level_target) {
    ev.part = ev.target ? ev.target : level_target;
    ev.target = level_target;
}

inline void attach_damaged(const ActiveLandings& active, uint64_t group, bool kiln, KilnCombatEvent& ev,
                           std::vector<DamagedParts>& out_parts, size_t max_parts = 20000) {
    if (kiln) {
        ev.program_id = 0;
        return;
    }
    const auto it = active.find(group);
    if (it == active.end()) return;
    ev.program_id = it->second.program_id;
    if (it->second.has_damage_parts && out_parts.size() < max_parts) {
        DamagedParts dp;
        dp.id = ev.id;
        std::memcpy(dp.final_value, it->second.final_value, sizeof dp.final_value);
        out_parts.push_back(dp);
    }
}

}  // namespace kc::damaged
