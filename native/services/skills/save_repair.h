// SPDX-License-Identifier: MIT
// kiln.skills (kiln#236): the login guard's repair of a joining character's UnlockedSkillNodes against the tree the worlds load:
// a save made under other edits of the game's tree (a node hidden, a link taken away, a maxLevel lowered, or a mod with such edits
// removed) passes the game's join check instead of losing the whole tree. Pure: no game calls, host-tested
// (tests/tree_edit_test.cpp; tools/kfc/tests/test_skilltree_edits.py on the game's own resource).
//
// The game's join check (player_skilltree, once per spawn) resets the whole tree for free when any rule fails. These are its
// rules as read on server 27094742 (docs/re/abilities.md "Expanding the skill tree"; dev32/out/skilltree-236/re):
//  - SkillUiRebuild (0x93eef0): a node with levels (maxLevel > 0) sets its mask bit only at a level byte >= 0x20 (level 1+); a
//    node without levels sets it whatever its level byte. An id the tree does not know fails it (the strip before this).
//  - LevelsValid (0x981600): every set bit of a node with levels needs 1 <= level <= maxLevel.
//  - TreeConnected (0x9815b0, walk 0x93f880): a depth-first walk from the type-Root nodes over each visited node's
//    outgoingLinks then incomingLinks (direction ignored), stepping only into nodes whose bit is set; every set bit must be
//    reached. A root's own bit is not set by seeding it.
// The repair keeps everything those rules accept and changes only what they would reject: a level above the node's maxLevel is
// cut to it, and an unlocked node the walk does not reach is taken out (its points come back: points are derived, never stored).
#pragma once
#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "tree.h"

namespace kiln::skills::repair {

struct Graph {
    std::vector<RepairNode> nodes;
    std::unordered_map<uint32_t, size_t> at;  // id -> nodes index
    std::vector<uint32_t> roots;              // type Root, in tree order (the game's root list)
};

inline Graph make_graph(std::vector<RepairNode> nodes) {
    Graph g;
    g.nodes = std::move(nodes);
    for (size_t i = 0; i < g.nodes.size(); ++i) {
        g.at.emplace(g.nodes[i].id, i);
        if (g.nodes[i].type == kRoot) g.roots.push_back(g.nodes[i].id);
    }
    return g;
}

struct Plan {
    std::vector<int> strip;                       // slots to clear: unlocked nodes the game's walk would not reach
    std::vector<std::pair<int, uint8_t>> levels;  // slot -> its new level byte: a level above the node's maxLevel, cut to it
    bool empty() const { return strip.empty() && levels.empty(); }
};

// ids / level bytes: the list's `slots` entries (id 0 = a free slot). Ids the graph does not know are left alone (the login
// guard's strip takes out unknown ids before this; a shadow node's id is moved into the shadow table).
inline Plan plan(const Graph& g, const uint32_t* ids, const uint8_t* level_bytes, int slots) {
    Plan p;
    std::unordered_map<uint32_t, int> slot_of;  // first slot of an id
    std::vector<uint8_t> lv(level_bytes, level_bytes + slots);
    for (int i = 0; i < slots; ++i) {
        if (!ids[i]) continue;
        auto it = g.at.find(ids[i]);
        if (it == g.at.end()) continue;
        slot_of.emplace(ids[i], i);
        const RepairNode& n = g.nodes[it->second];
        if (n.max_level > 0 && (lv[i] >> 5) > n.max_level) {
            lv[i] = static_cast<uint8_t>((n.max_level << 5) | (lv[i] & 0x1f));
            p.levels.emplace_back(i, lv[i]);
        }
    }
    auto unlocked = [&](uint32_t id) {
        auto s = slot_of.find(id);
        if (s == slot_of.end()) return false;
        const RepairNode& n = g.nodes[g.at.at(id)];
        return n.max_level == 0 || lv[s->second] >= 0x20;
    };
    std::unordered_set<uint32_t> reached;
    std::vector<uint32_t> stack(g.roots.begin(), g.roots.end());
    while (!stack.empty()) {
        const uint32_t cur = stack.back();
        stack.pop_back();
        auto it = g.at.find(cur);
        if (it == g.at.end()) continue;
        for (uint32_t nb : g.nodes[it->second].links)
            if (unlocked(nb) && reached.insert(nb).second) stack.push_back(nb);
    }
    for (auto& [id, slot] : slot_of)
        if (unlocked(id) && !reached.count(id)) p.strip.push_back(slot);
    std::sort(p.strip.begin(), p.strip.end());
    // a slot taken out needs no level of its own
    std::erase_if(p.levels, [&](const std::pair<int, uint8_t>& l) { return std::binary_search(p.strip.begin(), p.strip.end(), l.first); });
    return p;
}

}  // namespace kiln::skills::repair
