// SPDX-License-Identifier: MIT
// gate: binder definitions (the drop tables' walk the drops registry's binder and kiln.content's back-ends read through)
// kiln.content: the walk of a drop table (keen::ecs::DefaultInventoryResource, docs/re/content.md 8.4) and what Kiln added to it
// (dev.32 G6b, drop-stack add).
//
// A table is a tree of groups. Legacy Content indexes each group's stacks followed by its child groups, depth first.
// The new-content back-end (newcontent.cpp) adds stacks to any group by giving it a new stacks list (its stacks copied
// with the new ones appended), keeping rootGroup.stacks directly populated even on plain groups (which plant harvests require,
// kiln#198). Both lists start with the game's own elements, in the game's order.
//
// The drops registry lists the game's stacks first, in the game's order, and every stack Kiln added after all of them. A selector's
// appended stacks would otherwise come before its child groups' stacks and move every one of those by as many places. So a game
// stack keeps its index, and its group its number, whatever Kiln adds; the drops registry's appended entries are the ones past the
// game's stacks. newcontent.cpp records each list it extends (drop_extended_set) and takes the record off when the game's list is
// back (drop_extended_clear); a world's end forgets them all.
#pragma once
#include <algorithm>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include "content.h"

namespace kc {

// What a stack of the walk is (DropStackRef::added).
inline constexpr uint8_t kDropGame = 0, kDropAddedContent = 1, kDropAddedRegistry = 2;

struct DropExtensions {
    std::mutex mu;                                     // a leaf lock: taken alone, under store_mutex or without it
    std::unordered_map<uintptr_t, uint32_t> game;      // a group's stacks or groups header -> how many of its elements are the game's
    std::unordered_set<uintptr_t> registry;            // the stacks the drops registry appended (inert until its layers give values)
};
inline DropExtensions g_drop_ext;

inline void drop_extended_set(uintptr_t header, uint32_t game_count) {
    std::lock_guard lock(g_drop_ext.mu);
    g_drop_ext.game[header] = game_count;
}
inline void drop_extended_clear(uintptr_t header) {
    std::lock_guard lock(g_drop_ext.mu);
    g_drop_ext.game.erase(header);
}
inline void drop_registry_stacks(const std::vector<uintptr_t>& gone, const std::vector<uintptr_t>& now) {
    std::lock_guard lock(g_drop_ext.mu);
    for (uintptr_t a : gone) g_drop_ext.registry.erase(a);
    for (uintptr_t a : now) g_drop_ext.registry.insert(a);
}
inline void drop_extended_reset() {
    std::lock_guard lock(g_drop_ext.mu);
    g_drop_ext.game.clear();
    g_drop_ext.registry.clear();
}

namespace drop_walk_detail {
struct List {
    uintptr_t data = 0;
    uint32_t count = 0;
};
inline List list_at(uintptr_t field) {
    int32_t off = 0;
    uint32_t n = 0;
    List a;
    if (!rdv(field, off) || !rdv(field + 4, n) || n > 100000) return a;
    if (n) a.data = field + static_cast<intptr_t>(off);  // as registries.cpp has always read it
    a.count = a.data ? n : 0;
    return a;
}
// how many of the list at header are the game's (all of it unless Kiln extended it)
inline uint32_t game_count(uintptr_t header, uint32_t count) {
    std::lock_guard lock(g_drop_ext.mu);
    const auto it = g_drop_ext.game.find(header);
    return it == g_drop_ext.game.end() ? count : std::min(it->second, count);
}
inline uint8_t added_kind(uintptr_t stack) {
    std::lock_guard lock(g_drop_ext.mu);
    return g_drop_ext.registry.count(stack) ? kDropAddedRegistry : kDropAddedContent;
}
struct Walk {
    uint32_t groups = 0;
    std::vector<DropStackRef>* out = nullptr;
    bool defer_added = true;
    std::vector<DropStackRef> added;                    // Kiln's stacks, listed after the game's
    std::vector<std::pair<uintptr_t, int>> kiln_groups;  // groups Kiln added, walked after every game group
    size_t total() const { return out->size() + added.size(); }
};
inline void group(uintptr_t g, int depth, Walk& w, bool kiln) {
    if (depth > 8 || w.total() > 4096) return;
    const uint32_t me = w.groups++;
    const List st = list_at(g + DL.group_stacks);
    const uint32_t gs = kiln ? 0 : game_count(g + DL.group_stacks, st.count);
    for (uint32_t i = 0; i < st.count && i < 1024; ++i) {
        const uintptr_t a = st.data + static_cast<uintptr_t>(i) * DL.stack_size;
        const bool added = i >= gs;
        auto& stacks = added && w.defer_added ? w.added : *w.out;
        stacks.push_back(DropStackRef{a, me, added ? added_kind(a) : kDropGame});
    }
    const List gr = list_at(g + DL.group_groups);
    const uint32_t gg = kiln ? gr.count : game_count(g + DL.group_groups, gr.count);
    for (uint32_t i = 0; i < gr.count && i < 256; ++i) {
        const uintptr_t c = gr.data + static_cast<uintptr_t>(i) * DL.group_size;
        const bool added = !kiln && i >= gg;
        if (added && w.defer_added) w.kiln_groups.emplace_back(c, depth + 1);
        else group(c, depth + 1, w, kiln || added);
    }
}
}  // namespace drop_walk_detail

// The table's stacks in walk order: the game's, then those Kiln added (each with its group's number; groups Kiln added are
// numbered after the game's).
inline void drop_walk(uintptr_t resource, std::vector<DropStackRef>* out) {
    out->clear();
    drop_walk_detail::Walk w;
    w.out = out;
    drop_walk_detail::group(resource, 0, w, false);
    for (size_t k = 0; k < w.kiln_groups.size(); ++k) drop_walk_detail::group(w.kiln_groups[k].first, w.kiln_groups[k].second, w, true);
    out->insert(out->end(), w.added.begin(), w.added.end());
}

// Legacy Content's indices follow the physical table, including added stacks where their group stores them.
inline void drop_walk_legacy(uintptr_t resource, std::vector<DropStackRef>* out) {
    out->clear();
    drop_walk_detail::Walk w;
    w.out = out;
    w.defer_added = false;
    drop_walk_detail::group(resource, 0, w, false);
}

}  // namespace kc
