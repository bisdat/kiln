// SPDX-License-Identifier: MIT
// kiln.items.layout v1 (GitHub issue 168): an equipment layout, worn gear and the player's own backpack and storage cells
// in one transaction (native/core/abi/services/kiln_items_layout.h). Pure: the checks, the planner and the executor work
// on a model of the player's tree plus the storages the layout names (setsnap.h, a model with roots) and drive the game
// through LayoutEngine, so a host test runs every path on made-up memory with a failure injected at every step
// (tests/layout_test.cpp). The game glue is setexec.cpp (the engine) and equip.cpp (the queue, the decision, the result).
//
// The steps, and why only these (docs/re/items.md section 24):
//   Remove(slot, to)  the game's unequip with a declared destination: its selection removal (SelectEquipment, remove,
//                     cell none, the item's own entity) queued first, then its slot transfer from the slot's equipment
//                     cell into `to`. That is UnequipItem's own order (server 0x1b9d8e .. 0x1b9de3); the free-cell search it
//                     makes first queues nothing, so the only difference is the cell. Because the selection is cleared
//                     before the item leaves its cell, the commit's "selection follows the stack" pass (op 4 records a
//                     selected cell that is left, op 5 re-points it along every transfer of the transaction) never
//                     records it: no later step can re-point the slot (that pass is what breaks a swap followed by
//                     another step, the rollback matrix of equipment sets).
//   Fill(slot, from)  the game's equip into a slot that holds nothing at that moment: a plain move into the slot's cell
//                     and the selection; never a swap. Slots that were empty when the layout started are filled first
//                     (as a set's plan), so the free equipment cell the game picks for them is never one a later step
//                     still needs.
//   Move(from, to)    the game's slot transfer of a worn item that had to pass through an explicit empty cell (it
//                     returns into the cell its replacement came from: an exchange), after its replacement left that cell.
// Every cell a step reads or writes is one the layout names (a source, a return cell, an explicit empty), each read again
// in the staged transaction before the step runs. A gear-only request never names a cell an equipment selection names
// (an arrow, spell, bait or ranged weapon selected where it lies, an empty one too). Internal RangedIntent releases only
// its expected slot-12 cell: Deselect first, the cell moves, Select last; the v1 ABI remains gear-only.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "setexec.h"
#include "services/kiln_items_layout.h"

namespace kitems::sets {

struct RangedIntent {
    bool present = false;
    uint64_t expect_cell = 0;
    uint32_t expect_pide = 0;
    uint64_t source_cell = 0;
    uint32_t want_pide = 0;
    uint32_t want_item = 0;
    uint64_t final_cell = 0;
    uint64_t old_return = 0;
    uint32_t expect_item = 0, expect_stamp = 0, want_stamp = 0;  // populated by the stamped ABI request
};

inline RangedIntent ranged_intent(const KilnLayoutRangedV1& r) {
    RangedIntent out;
    out.present = r.size != 0;
    out.expect_cell = r.expect_cell, out.expect_pide = r.expect_entity;
    out.source_cell = r.source_cell, out.want_pide = r.want_entity, out.want_item = r.want_item;
    out.final_cell = r.final_cell, out.old_return = r.old_return;
    out.expect_item = r.expect_item, out.expect_stamp = static_cast<uint32_t>(r.expect_stamp), out.want_stamp = static_cast<uint32_t>(r.want_stamp);
    return out;
}

enum class LayoutOp : uint8_t { Remove = 1, Fill = 2, Move = 3, Deselect = 4, Select = 5 };

struct LayoutStep {
    LayoutOp op = LayoutOp::Remove;
    uint8_t game_slot = 0;  // Remove, Fill, Deselect, Select: keen::EquipmentSlot
    uint8_t entry = 0xFF;   // the layout entry it serves
    uint32_t item = 0, pide = 0, stamp = 0;
    uint64_t from = 0, to = 0;  // Remove/Move: from -> to; Fill: from -> the slot; Deselect/Select: the old/final cell in from
};

struct LayoutPlan {
    // Unavailable: a storage the layout names cannot be changed now (LayoutRules::writable)
    enum Status : uint32_t { Planned = 0, NoChange = 1, Stale = 4, Refused = 5, Unavailable = 9 } status = NoChange;
    uint32_t refusal = KILN_SET_REFUSAL_NONE;
    uint32_t failed_entry = UINT32_MAX;
    char reason[256] = "";
    std::vector<LayoutStep> steps;
};

// What the planner asks of the world besides the model (storage filters, item slot types). Host tests fake them.
struct LayoutRules {
    void* ctx = nullptr;
    SlotTypeOf slot_type = nullptr;  // an item type's EquipmentSlotType (0: unknown, the game's equip decides)
    // whether `item` may lie in storage cell `cell` (its storage's filter; `pide`: it has its own item entity); null: yes
    bool (*accepts)(void* ctx, uint64_t cell, uint32_t item, bool pide) = nullptr;
    // whether the storage of `cell` can be changed now (kiln.items.storage: its persistence is on and the storage is not
    // being taken down); null: yes. Asked at the call and again inside the program, as a single equip from storage does.
    bool (*writable)(void* ctx, uint64_t cell) = nullptr;
};

// The gear slots a layout may name: vanity, armour, rings, shield, hook, glider. Not the ranged weapon (12): its type
// (RangeWeapon) is one the game selects where it lies (EquipLocationKind 4, docs/re/items.md section 22), as the arrow,
// spell and bait slots (14-16), so its equip moves nothing into the slot (a fill would leave the item in its source cell).
inline bool layout_slot(uint8_t game_slot) { return game_slot <= 11 || game_slot == 13 || game_slot == 21 || game_slot == 22; }

inline bool layout_cell(uint64_t c) { return c != 0 && (c >> 40) == 0 && KILN_SLOT_INDEX(c) < kSlotsPerPage && KILN_SLOT_INVENTORY(c) != 0; }

// The request as the C ABI allows it (kiln_items_layout.h). False with the reason.
inline bool valid_layout(const KilnLayoutSlotV1* e, uint32_t count, const uint64_t* empties, uint32_t empty_count, char* why, size_t cap,
                         bool has_ranged = false) {
    if ((!count && !has_ranged) || count > KILN_LAYOUT_MAX_SLOTS || (count && !e))
        return std::snprintf(why, cap, "%s", has_ranged ? "a layout names 1 to 20 slots, or a ranged change" : "a layout names 1 to 20 slots"), false;
    if (empty_count > KILN_LAYOUT_MAX_EMPTIES || (empty_count && !empties)) return std::snprintf(why, cap, "a layout names at most 32 empty cells"), false;
    bool seen[kSelectionSlots] = {};
    for (uint32_t i = 0; i < count; ++i) {
        const KilnLayoutSlotV1& s = e[i];
        if (s.size != sizeof(KilnLayoutSlotV1) || s.reserved) return std::snprintf(why, cap, "slot entry %u: bad size or reserved field", i), false;
        if (!layout_slot(s.equipment_slot))
            return std::snprintf(why, cap,
                                 "slot entry %u: %u is not a gear slot a layout changes (0-11, 13, 21, 22: not the ranged weapon, arrow, spell or bait "
                                 "slot, whose items the game selects where they lie, nor the backpack)",
                                 i, s.equipment_slot),
                   false;
        const int x = selection_index(s.equipment_slot);
        if (seen[x]) return std::snprintf(why, cap, "slot entry %u: equipment slot %u is named twice", i, s.equipment_slot), false;
        seen[x] = true;
        if (s.worn_kind > KILN_LAYOUT_ITEM || s.incoming_kind > KILN_LAYOUT_ITEM) return std::snprintf(why, cap, "slot entry %u: unknown kind", i), false;
        auto entity_ok = [](uint32_t ent, uint32_t item, uint64_t stamp) {
            return ent >= 1024 && ent <= 0x7FFFFFFFu && item != 0 && stamp != 0 && stamp <= 0xFFFFFFFFull;
        };
        if (s.worn_kind == KILN_LAYOUT_NOTHING) {
            if (s.worn_entity || s.worn_item || s.worn_stamp || s.return_cell)
                return std::snprintf(why, cap, "slot entry %u: an empty slot carries a worn item or a return cell", i), false;
        } else if (!entity_ok(s.worn_entity, s.worn_item, s.worn_stamp) || !layout_cell(s.return_cell)) {
            return std::snprintf(why, cap, "slot entry %u: a worn item needs its item entity, item id, stamp and a return cell", i), false;
        }
        if (s.incoming_kind == KILN_LAYOUT_NOTHING) {
            if (s.incoming_entity || s.incoming_item || s.incoming_stamp || s.source_cell)
                return std::snprintf(why, cap, "slot entry %u: a clear carries an incoming item or a source cell", i), false;
        } else if (!entity_ok(s.incoming_entity, s.incoming_item, s.incoming_stamp) || !layout_cell(s.source_cell)) {
            return std::snprintf(why, cap, "slot entry %u: an incoming item needs its item entity, item id, stamp and its source cell", i), false;
        }
        for (uint32_t j = 0; j < i; ++j) {
            const KilnLayoutSlotV1& o = e[j];
            if (s.incoming_kind && o.incoming_kind && s.incoming_entity == o.incoming_entity)
                return std::snprintf(why, cap, "slot entry %u: item entity %u comes in twice", i, s.incoming_entity), false;
            if (s.incoming_kind && o.incoming_kind && s.source_cell == o.source_cell)
                return std::snprintf(why, cap, "slot entry %u: two items come from one cell", i), false;
            if (s.worn_kind && o.worn_kind && (s.return_cell == o.return_cell || s.worn_entity == o.worn_entity))
                return std::snprintf(why, cap, "slot entry %u: two worn items share a return cell or an item entity", i), false;
        }
        for (uint32_t j = 0; j < count; ++j) {
            const KilnLayoutSlotV1& o = e[j];
            if (s.worn_kind && o.incoming_kind && s.worn_entity == o.incoming_entity)
                return std::snprintf(why, cap, "slot entry %u: item entity %u is worn and comes in: a slot that keeps its item, or an item that moves between "
                                     "two worn slots, is left out of a layout", i, s.worn_entity), false;
        }
    }
    for (uint32_t i = 0; i < empty_count; ++i) {
        if (!layout_cell(empties[i])) return std::snprintf(why, cap, "empty cell %u is not a cell", i), false;
        for (uint32_t j = 0; j < i; ++j)
            if (empties[j] == empties[i]) return std::snprintf(why, cap, "empty cell %u is named twice", i), false;
        for (uint32_t k = 0; k < count; ++k)
            if (e[k].incoming_kind && e[k].source_cell == empties[i])
                return std::snprintf(why, cap, "empty cell %u is also slot entry %u's source cell", i, k), false;
    }
    return true;
}

// Read a ranged tail only after both opt-in checks. V1 callers may allocate exactly 112 bytes.
inline bool valid_layout_request(const KilnLayoutRequestV1* r, KilnLayoutRangedV1* ranged, char* why, size_t cap) {
    *ranged = {};
    if (!r || r->size < KILN_LAYOUT_REQUEST_V1_SIZE || !r->player || r->reserved ||
        (r->flags & ~(KILN_LAYOUT_REQUEST_DRY_RUN | KILN_LAYOUT_REQUEST_RANGED)))
        return std::snprintf(why, cap, "bad layout request size, player, flags or reserved field"), false;
    const bool has = (r->flags & KILN_LAYOUT_REQUEST_RANGED) != 0;
    if (has) {
        if (r->size < sizeof(KilnLayoutRequestV1) || !r->ranged)
            return std::snprintf(why, cap, "the ranged flag needs a 120-byte request and a ranged pointer"), false;
        const KilnLayoutRangedV1& v = *r->ranged;
        auto identity = [](uint32_t entity, uint32_t item, uint64_t stamp) {
            return entity ? entity >= 1024 && entity <= 0x7FFFFFFFu && item && stamp && stamp <= UINT32_MAX : item == 0 && stamp == 0;
        };
        if (v.size != sizeof v || v.reserved || !identity(v.expect_entity, v.expect_item, v.expect_stamp) ||
            !identity(v.want_entity, v.want_item, v.want_stamp) ||
            (v.expect_entity ? !layout_cell(v.expect_cell) : v.expect_cell != 0 || v.old_return != 0) ||
            (v.want_entity ? !layout_cell(v.source_cell) || !layout_cell(v.final_cell) : v.source_cell != 0 || v.final_cell != 0) ||
            (v.old_return && !layout_cell(v.old_return)))
            return std::snprintf(why, cap, "bad ranged size, reserved field, stamped identity or cell"), false;
        *ranged = v;
    }
    return valid_layout(r->slots, r->slot_count, r->empty_cells, r->empty_count, why, cap, has);
}

namespace layout_detail {

// Where a cell of the model lies.
enum class Where : uint8_t { None, Backpack, Storage, Other };

struct Domain {
    std::vector<std::pair<uint32_t, Where>> pages;  // leaf inventory -> where
    Where of(uint64_t cell) const {
        for (const auto& p : pages)
            if (p.first == KILN_SLOT_INVENTORY(cell)) return p.second;
        return Where::None;
    }
};

// The backpack: leaves linked Generic (4) from the player's own nodes (the root and the Virtual nodes it reaches, the worn
// bag's pages too), never an action-bar page. Storage: every leaf of a node under one of the layout's roots. The nodes are
// in walk order: the player's first (depth 0, then deeper), each root's subtree after it (each root a depth-0 node).
inline Domain domain_of(const SetModel& m) {
    Domain d;
    bool under_root = false;
    for (size_t i = 0; i < m.nodes.size(); ++i) {
        const NodeRec& n = m.nodes[i];
        if (n.depth == 0) under_root = i != 0;
        for (uint32_t k = 0; k < n.link_count; ++k) {
            if (n.link_cat[k] == kCatVirtual) continue;
            const uint32_t page = n.link_entity[k];
            Where w = under_root ? Where::Storage : n.link_cat[k] == kCatGeneric ? Where::Backpack : Where::Other;
            if (!under_root && (page == m.actionbar[0] || page == m.actionbar[1])) w = Where::Other;
            bool known = false;
            for (auto& p : d.pages)
                if (p.first == page) known = true, p.second = p.second == Where::Other ? Where::Other : w;
            if (!known) d.pages.push_back({page, w});
        }
    }
    return d;
}

struct Tok {
    uint32_t item = 0, pide = 0, count = 0;
    bool empty() const { return item == 0 || count == 0; }
};
inline Tok tok(const Stack* s) {
    Tok t;
    if (!s || is_empty(*s)) return t;
    t.item = s->item, t.pide = s->pide, t.count = s->count;
    return t;
}

}  // namespace layout_detail

// Checks `e` against model `m` and plans it. Stale: an expectation does not hold (the reason names it). Refused: a form
// Kiln does not run (a cell that is not the player's own, an item that does not fit, a storage filter, no cell to pass
// through). NoChange: every entry is an expectation only.
inline LayoutPlan plan_layout(const SetModel& m, const KilnLayoutSlotV1* e, uint32_t count, const uint64_t* empties, uint32_t empty_count,
                              const LayoutRules& rules, const RangedIntent& ranged = {}) {
    using namespace layout_detail;
    LayoutPlan p;
#define KLAY_END(st, code, entry, ...)                          \
    do {                                                        \
        p.status = (st);                                        \
        p.refusal = (code);                                     \
        p.failed_entry = (entry);                               \
        p.steps.clear();                                        \
        std::snprintf(p.reason, sizeof p.reason, __VA_ARGS__);  \
        return p;                                               \
    } while (0)
#define KLAY_STALE(entry, ...) KLAY_END(LayoutPlan::Stale, KILN_SET_REFUSAL_STALE, entry, __VA_ARGS__)
#define KLAY_REFUSE(code, entry, ...) KLAY_END(LayoutPlan::Refused, code, entry, __VA_ARGS__)
    const Domain dom = domain_of(m);
    auto own = [&](uint64_t c) { const Where w = dom.of(c); return w == Where::Backpack || w == Where::Storage; };
    auto stack = [&](uint64_t c) { return m.stack_at(c); };
    auto stamp_of = [&](uint32_t pide) -> uint32_t { const ItemRec* r = m.item(pide); return r ? r->stamp : 0; };
    auto accepts = [&](uint64_t c, uint32_t item) {
        return dom.of(c) != Where::Storage || !rules.accepts || rules.accepts(rules.ctx, c, item, true);
    };
    auto writable = [&](uint64_t c) { return dom.of(c) != Where::Storage || !rules.writable || rules.writable(rules.ctx, c); };
    // the equipment slot whose selection names cell `c` (an item selected where it lies, or a spent stack's empty cell), or -1
    auto selected_by = [&](uint64_t c) -> int {
        for (uint32_t y = 0; y < kSelectionSlots; ++y) {
            if (ranged.present && y == static_cast<uint32_t>(selection_index(12)) && c == ranged.expect_cell) continue;
            if (m.equipment[y] == c) return game_slot_of(static_cast<int>(y));
        }
        return -1;
    };
#define KLAY_CELL(c, entry, role)                                                                                                         \
    do {                                                                                                                                 \
        if (const int sel_ = selected_by(c); sel_ >= 0)                                                                                  \
            KLAY_REFUSE(KILN_SET_REFUSAL_NOT_HERE, entry, "%s %u:%u is the cell equipment slot %d selects (an item it selects where it lies, or " \
                        "its spent stack's): a layout does not use it", role, KILN_SLOT_INVENTORY(c), KILN_SLOT_INDEX(c), sel_);              \
        if (!writable(c))                                                                                                                \
            KLAY_END(LayoutPlan::Unavailable, KILN_SET_REFUSAL_NONE, entry,                                                             \
                     "the storage of %s %u:%u cannot be changed now (player storage persistence is unavailable, or the storage is going "  \
                     "away): nothing changed", role, KILN_SLOT_INVENTORY(c), KILN_SLOT_INDEX(c));                                        \
    } while (0)
    // The ranged selection is independent of equipment-page cells. Release only its own protection, then put its
    // ordinary cell moves in the same graph as the gear moves; deselection brackets the graph before final selection.
    const uint64_t ranged_cell = ranged.present ? m.equipment[selection_index(12)] : 0;
    const Stack* old_ranged = ranged_cell ? stack(ranged_cell) : nullptr;
    uint64_t ranged_source = ranged.source_cell;
    if (ranged.present) {
        const uint32_t old_pide = old_ranged && !is_empty(*old_ranged) ? pide_of(*old_ranged) : 0;
        if (ranged_cell != ranged.expect_cell || old_pide != ranged.expect_pide ||
            (ranged.expect_item && (!old_ranged || old_ranged->item != ranged.expect_item)) ||
            (ranged.expect_stamp && stamp_of(old_pide) != ranged.expect_stamp))
            KLAY_STALE(UINT32_MAX, "the ranged selection cell or item entity is not what the layout expects");
        if (ranged_cell && (!old_ranged || is_empty(*old_ranged) || !old_pide || old_ranged->count != 1))
            KLAY_REFUSE(KILN_SET_REFUSAL_SHAPE, UINT32_MAX, "the selected ranged cell does not hold one item entity that can be deselected");
        if (ranged_cell) KLAY_CELL(ranged_cell, UINT32_MAX, "selected ranged cell");
        if (ranged.old_return) {
            if (!old_ranged || !layout_cell(ranged.old_return) || !own(ranged.old_return))
                KLAY_REFUSE(KILN_SET_REFUSAL_NOT_HERE, UINT32_MAX, "the ranged old_return must be a cell of the player's backpack or own storages");
            KLAY_CELL(ranged.old_return, UINT32_MAX, "ranged return cell");
            if (!accepts(ranged.old_return, old_ranged->item))
                KLAY_REFUSE(KILN_SET_REFUSAL_FILTERED, UINT32_MAX, "the ranged return cell's storage filter refuses the old weapon");
        }
        if (ranged.final_cell) {
            if (!layout_cell(ranged.final_cell) || dom.of(ranged.final_cell) != Where::Backpack)
                KLAY_REFUSE(KILN_SET_REFUSAL_NOT_HERE, UINT32_MAX, "the ranged final_cell must be in the player's linked backpack, not PlayerStorage");
            KLAY_CELL(ranged.final_cell, UINT32_MAX, "ranged final cell");
            const Stack* final = stack(ranged.final_cell);
            if (final && !is_empty(*final) && final->pide == ranged.want_pide && final->item == ranged.want_item) ranged_source = ranged.final_cell;
            const Stack* incoming = stack(ranged_source);
            if (!ranged.want_pide || !incoming || is_empty(*incoming) || incoming->pide != ranged.want_pide || incoming->item != ranged.want_item || incoming->count != 1 ||
                (ranged.want_stamp && stamp_of(ranged.want_pide) != ranged.want_stamp))
                KLAY_STALE(UINT32_MAX, "the wanted ranged item entity is not in source_cell or already in final_cell");
            if (!layout_cell(ranged_source) || !own(ranged_source))
                KLAY_REFUSE(KILN_SET_REFUSAL_NOT_HERE, UINT32_MAX, "the ranged source must be in the player's backpack or own storages");
            KLAY_CELL(ranged_source, UINT32_MAX, "ranged source cell");
            if (const uint8_t t = rules.slot_type ? rules.slot_type(ranged.want_item, rules.ctx) : 0; t && t != slot_type_of(12))
                KLAY_REFUSE(KILN_SET_REFUSAL_SLOT_TYPE, UINT32_MAX, "the incoming item is not a ranged weapon (staff or bow)");
            if (ranged.want_pide == ranged.expect_pide && ranged.old_return && ranged.old_return != ranged.final_cell)
                KLAY_REFUSE(KILN_SET_REFUSAL_NOT_HERE, UINT32_MAX, "one ranged weapon cannot finish in both old_return and a different final_cell");
        } else if (ranged.want_pide || ranged.want_item || ranged.source_cell) {
            KLAY_REFUSE(KILN_SET_REFUSAL_SHAPE, UINT32_MAX, "a ranged clear carries no incoming item or source cell");
        }
        for (uint32_t i = 0; i < count; ++i)
            if ((e[i].incoming_kind && (e[i].incoming_entity == ranged.expect_pide || e[i].incoming_entity == ranged.want_pide)) ||
                (e[i].worn_kind && (e[i].worn_entity == ranged.expect_pide || e[i].worn_entity == ranged.want_pide)))
                KLAY_REFUSE(KILN_SET_REFUSAL_NOT_HERE, i, "one item entity cannot be both a ranged weapon and a worn-gear change");
    }
    // ---- the expectations, and that every cell is the player's own ----
    for (uint32_t i = 0; i < count; ++i) {
        const KilnLayoutSlotV1& s = e[i];
        const int x = selection_index(s.equipment_slot);
        const uint64_t at = m.equipment[x];
        const Stack* worn = at ? stack(at) : nullptr;
        if (at && !worn)
            KLAY_REFUSE(KILN_SET_REFUSAL_SHAPE, i, "equipment slot %u points at %u:%u, which is not one of the player's inventories", s.equipment_slot,
                        KILN_SLOT_INVENTORY(at), KILN_SLOT_INDEX(at));
        if (s.worn_kind == KILN_LAYOUT_NOTHING) {
            if (worn && !is_empty(*worn))
                KLAY_STALE(i, "equipment slot %u holds item 0x%08x (entity %u), the layout expects it empty", s.equipment_slot, worn->item, worn->pide);
        } else {
            if (!worn || is_empty(*worn) || worn->pide != s.worn_entity || worn->item != s.worn_item || stamp_of(worn->pide) != static_cast<uint32_t>(s.worn_stamp))
                KLAY_STALE(i, "equipment slot %u does not hold item entity %u (item 0x%08x, stamp %u) as the layout expects", s.equipment_slot, s.worn_entity,
                           s.worn_item, static_cast<uint32_t>(s.worn_stamp));
            if (!own(s.return_cell))
                KLAY_REFUSE(KILN_SET_REFUSAL_NOT_HERE, i, "return cell %u:%u of equipment slot %u is not a cell of the player's backpack or own storages",
                            KILN_SLOT_INVENTORY(s.return_cell), KILN_SLOT_INDEX(s.return_cell), s.equipment_slot);
            KLAY_CELL(s.return_cell, i, "return cell");
            if (!accepts(s.return_cell, s.worn_item))
                KLAY_REFUSE(KILN_SET_REFUSAL_FILTERED, i, "the storage of return cell %u:%u does not take item 0x%08x (its filter)",
                            KILN_SLOT_INVENTORY(s.return_cell), KILN_SLOT_INDEX(s.return_cell), s.worn_item);
            const Stack* r = stack(s.return_cell);
            bool vacated = ranged.present && ((ranged.final_cell && ranged_source == s.return_cell && ranged_source != ranged.final_cell) ||
                                              (ranged.old_return && ranged_cell == s.return_cell && ranged.old_return != ranged_cell));
            for (uint32_t j = 0; j < count; ++j) vacated = vacated || (e[j].incoming_kind && e[j].source_cell == s.return_cell);
            if (r && !is_empty(*r) && !vacated)
                KLAY_STALE(i, "return cell %u:%u of equipment slot %u holds item 0x%08x, and nothing in the layout moves it out",
                           KILN_SLOT_INVENTORY(s.return_cell), KILN_SLOT_INDEX(s.return_cell), s.equipment_slot, r->item);
        }
        if (s.incoming_kind == KILN_LAYOUT_ITEM) {
            if (!own(s.source_cell))
                KLAY_REFUSE(KILN_SET_REFUSAL_NOT_HERE, i, "source cell %u:%u of equipment slot %u is not a cell of the player's backpack or own storages",
                            KILN_SLOT_INVENTORY(s.source_cell), KILN_SLOT_INDEX(s.source_cell), s.equipment_slot);
            KLAY_CELL(s.source_cell, i, "source cell");
            const Stack* src = stack(s.source_cell);
            if (!src || is_empty(*src) || src->pide != s.incoming_entity || src->item != s.incoming_item || src->count != 1 ||
                stamp_of(src->pide) != static_cast<uint32_t>(s.incoming_stamp))
                KLAY_STALE(i, "source cell %u:%u does not hold item entity %u (item 0x%08x, stamp %u) as the layout expects", KILN_SLOT_INVENTORY(s.source_cell),
                           KILN_SLOT_INDEX(s.source_cell), s.incoming_entity, s.incoming_item, static_cast<uint32_t>(s.incoming_stamp));
            if (const uint8_t t = rules.slot_type ? rules.slot_type(s.incoming_item, rules.ctx) : 0; t && t != slot_type_of(s.equipment_slot))
                KLAY_REFUSE(KILN_SET_REFUSAL_SLOT_TYPE, i, "item 0x%08x does not fit equipment slot %u", s.incoming_item, s.equipment_slot);
        }
    }
    for (uint32_t k = 0; k < empty_count; ++k) {
        if (!own(empties[k]))
            KLAY_REFUSE(KILN_SET_REFUSAL_NOT_HERE, UINT32_MAX, "empty cell %u:%u is not a cell of the player's backpack or own storages",
                        KILN_SLOT_INVENTORY(empties[k]), KILN_SLOT_INDEX(empties[k]));
        KLAY_CELL(empties[k], UINT32_MAX, "empty cell");
        if (const Stack* s = stack(empties[k]); s && !is_empty(*s))
            KLAY_STALE(UINT32_MAX, "cell %u:%u holds item 0x%08x, the layout expects it empty", KILN_SLOT_INVENTORY(empties[k]), KILN_SLOT_INDEX(empties[k]), s->item);
    }

    // ---- the plan. Each slot's worn item moves out (its equipment cell -> its return cell) and its incoming item in (its
    // source cell -> the equipment cell). Every location is left by at most one move and entered by at most one, so the
    // moves form paths and cycles: a path runs back to front (each move into a location that is empty by then), a cycle
    // (items returning into the cells their replacements come from) is opened by parking one worn item in a named cell
    // that is empty at that moment, and closed by moving it on. Slots empty at the start are filled first; cycles run
    // before paths, while the free cells a path will fill are still free. ----
    struct Mv {
        bool worn = false, done = false;
        uint32_t e = 0;
        uint64_t from = 0, to = 0;  // locations: a cell, or kEq | the selection index of a slot
        bool ranged = false;       // a cell-to-cell move, not a gear slot's remove/fill
    };
    constexpr uint64_t kEq = 1ull << 62;
    std::vector<Mv> mv;
    for (uint32_t i = 0; i < count; ++i) {
        const uint64_t loc = kEq | static_cast<uint64_t>(selection_index(e[i].equipment_slot));
        if (e[i].worn_kind) mv.push_back(Mv{true, false, i, loc, e[i].return_cell});
        if (e[i].incoming_kind) mv.push_back(Mv{false, false, i, e[i].source_cell, loc});
    }
    if (ranged.present) {
        if (old_ranged) {
            LayoutStep s;
            s.op = LayoutOp::Deselect, s.game_slot = 12;
            s.from = ranged_cell, s.item = old_ranged->item, s.pide = old_ranged->pide, s.stamp = stamp_of(s.pide);
            p.steps.push_back(s);
            if (ranged.old_return && ranged.old_return != ranged_cell && (!ranged.final_cell || ranged.want_pide != ranged.expect_pide))
                mv.push_back(Mv{true, false, UINT32_MAX, ranged_cell, ranged.old_return, true});
        }
        if (ranged.final_cell && ranged_source != ranged.final_cell)
            mv.push_back(Mv{false, false, UINT32_MAX, ranged_source, ranged.final_cell, true});
    }
    if (mv.empty() && !ranged.present) return p;  // expectations only: NoChange
    for (size_t i = 0; i < mv.size(); ++i) {
        for (size_t j = 0; j < i; ++j)
            if (mv[i].from == mv[j].from || mv[i].to == mv[j].to)
                KLAY_REFUSE(KILN_SET_REFUSAL_NOT_HERE, mv[i].e, "two layout moves use the same source or destination");
        if (!(mv[i].to & kEq) && stack(mv[i].to) && !is_empty(*stack(mv[i].to))) {
            bool vacated = false;
            for (const Mv& other : mv) vacated = vacated || other.from == mv[i].to;
            if (!vacated) KLAY_REFUSE(KILN_SET_REFUSAL_NOT_HERE, mv[i].e, "a layout destination is occupied and no layout move vacates it");
        }
    }
    std::vector<std::pair<uint64_t, bool>> occ;  // location -> holds something now
    auto held = [&](uint64_t loc) -> bool& {
        for (auto& o : occ)
            if (o.first == loc) return o.second;
        bool now = false;
        if (loc & kEq) {
            const uint64_t at = m.equipment[loc & 0xFF];
            now = at && stack(at) && !is_empty(*stack(at));
        } else {
            now = stack(loc) && !is_empty(*stack(loc));
        }
        occ.push_back({loc, now});
        return occ.back().second;
    };
    auto step_of = [&](const Mv& x, uint64_t to) {
        LayoutStep s;
        if (x.ranged) {
            const Stack* moving = stack(x.from);
            s.op = LayoutOp::Move, s.game_slot = 12;
            s.item = moving->item, s.pide = moving->pide, s.stamp = stamp_of(s.pide);
            s.from = x.from, s.to = to;
            return s;
        }
        s.game_slot = e[x.e].equipment_slot;
        s.entry = static_cast<uint8_t>(x.e);
        if (x.worn) {
            s.op = LayoutOp::Remove;
            s.item = e[x.e].worn_item, s.pide = e[x.e].worn_entity, s.stamp = static_cast<uint32_t>(e[x.e].worn_stamp);
            s.from = m.equipment[x.from & 0xFF], s.to = to;
        } else {
            s.op = LayoutOp::Fill;
            s.item = e[x.e].incoming_item, s.pide = e[x.e].incoming_entity, s.stamp = static_cast<uint32_t>(e[x.e].incoming_stamp);
            s.from = x.from;
        }
        return s;
    };
    auto run = [&](Mv& x) {
        p.steps.push_back(step_of(x, x.to));
        held(x.to) = true;
        held(x.from) = false;
        x.done = true;
    };
    // runs every move of `only` (all when null) whose destination is empty, until none can run
    auto drain = [&](const std::vector<size_t>* only) {
        for (bool progress = true; progress;) {
            progress = false;
            for (size_t k = 0; k < mv.size(); ++k) {
                if (mv[k].done || held(mv[k].to)) continue;
                if (only && std::find(only->begin(), only->end(), k) == only->end()) continue;
                run(mv[k]);
                progress = true;
            }
        }
    };
    // A: slots that are empty now
    for (Mv& x : mv)
        if (!x.worn && !held(x.to)) run(x);
    // C: cycles
    auto leaving = [&](uint64_t loc) -> long {
        for (size_t k = 0; k < mv.size(); ++k)
            if (!mv[k].done && mv[k].from == loc) return static_cast<long>(k);
        return -1;
    };
    std::vector<uint64_t> named;  // the cells a worn item may pass through, in this order
    for (uint32_t k = 0; k < empty_count; ++k) named.push_back(empties[k]);
    for (uint32_t i = 0; i < count; ++i)
        if (e[i].worn_kind) named.push_back(e[i].return_cell);
    for (uint32_t i = 0; i < count; ++i)
        if (e[i].incoming_kind) named.push_back(e[i].source_cell);
    for (size_t k = 0; k < mv.size(); ++k) {
        if (mv[k].done) continue;
        std::vector<size_t> ring{k};
        bool cycle = false;
        for (long nx = leaving(mv[k].to); nx >= 0 && ring.size() <= mv.size(); nx = leaving(mv[static_cast<size_t>(nx)].to)) {
            if (static_cast<size_t>(nx) == k) {
                cycle = true;
                break;
            }
            ring.push_back(static_cast<size_t>(nx));
        }
        if (!cycle) continue;
        size_t w = SIZE_MAX;  // the worn item that passes through a cell: the lowest slot entry of the cycle
        for (size_t r : ring)
            if (mv[r].worn && (w == SIZE_MAX || mv[r].e < mv[w].e)) w = r;
        if (w == SIZE_MAX) KLAY_REFUSE(KILN_SET_REFUSAL_NOT_HERE, UINT32_MAX, "the layout cannot be planned (a cycle without a worn item)");
        const uint32_t x = mv[w].e;
        const LayoutStep opening = step_of(mv[w], 0);
        uint64_t through = 0;
        const bool ranged_cycle = std::any_of(ring.begin(), ring.end(), [&](size_t r) { return mv[r].ranged; });
        for (size_t n = 0; n < named.size(); ++n) {
            if (ranged_cycle && n >= empty_count) break;  // every cycle involving ranged moves uses an expressly named empty scratch cell
            const uint64_t c = named[n];
            if (!through && !held(c) && accepts(c, opening.item)) through = c;
        }
        if (!through)
            KLAY_REFUSE(KILN_SET_REFUSAL_NO_ROOM, x,
                        "equipment slot %u's item returns into a cell an incoming item still occupies (an exchange): it passes through one empty cell, and "
                        "the layout names none that is free then (an explicit empty, or a return cell) and takes the item", opening.game_slot);
        p.steps.push_back(step_of(mv[w], through));  // the removal or ordinary move into the cell it passes through
        held(through) = true;
        held(mv[w].from) = false;
        mv[w].done = true;
        std::vector<size_t> rest(ring.begin(), ring.end());
        drain(&rest);
        if (held(mv[w].to)) KLAY_REFUSE(KILN_SET_REFUSAL_NOT_HERE, x, "the layout cannot be planned (an exchange does not close)");
        LayoutStep s = opening;
        s.op = LayoutOp::Move;
        s.from = through, s.to = mv[w].to;
        p.steps.push_back(s);
        held(through) = false;
        held(mv[w].to) = true;
    }
    // P: the paths, back to front
    drain(nullptr);
    for (const Mv& x : mv)
        if (!x.done) KLAY_REFUSE(KILN_SET_REFUSAL_NOT_HERE, x.e, "the layout cannot be planned");
    if (ranged.present && ranged.final_cell) {
        LayoutStep s;
        s.op = LayoutOp::Select, s.game_slot = 12;
        s.from = ranged.final_cell, s.item = ranged.want_item, s.pide = ranged.want_pide, s.stamp = stamp_of(s.pide);
        p.steps.push_back(s);
    }
    if (p.steps.empty()) return p;
    if (p.steps.size() > kMaxSteps) KLAY_REFUSE(KILN_SET_REFUSAL_TOO_MANY_STEPS, UINT32_MAX, "the layout needs more than %u steps", kMaxSteps);
    p.status = LayoutPlan::Planned;
    return p;
#undef KLAY_CELL
#undef KLAY_REFUSE
#undef KLAY_STALE
#undef KLAY_END
}

// The layout as a set's entries, for the decision (PlayerEquippingEvent): what each slot gets.
inline uint32_t layout_set_ops(const KilnLayoutSlotV1* e, uint32_t count, KilnSetOpV1* out, const KilnLayoutRangedV1* ranged = nullptr) {
    for (uint32_t i = 0; i < count; ++i) {
        KilnSetOpV1 o{};
        o.size = sizeof o;
        o.equipment_slot = e[i].equipment_slot;
        if (e[i].incoming_kind == KILN_LAYOUT_ITEM) {
            o.kind = 1;
            o.item_entity = e[i].incoming_entity;
            o.item_id = e[i].incoming_item;
            o.instance_stamp = e[i].incoming_stamp;
        }
        out[i] = o;
    }
    if (ranged && ranged->size) {
        KilnSetOpV1 o{};
        o.size = sizeof o, o.equipment_slot = 12;
        o.kind = ranged->want_entity ? 1 : 0;
        o.item_entity = ranged->want_entity, o.item_id = ranged->want_item, o.instance_stamp = ranged->want_stamp;
        out[count++] = o;
    }
    return count;
}

// The game, as the layout's executor drives it: a set's engine (setexec.h) plus the layout's own calls.
class LayoutEngine : public SetEngine {
public:
    // the staged stack of one cell (all zero when empty); false: the call faulted
    virtual bool peek(uint64_t cell, Stack* out) = 0;
    // the game's selection removal of game_slot (cell none) for item entity pide of item, queued in the open
    // transaction, no move: *error 0 when it took
    virtual bool deselect(uint8_t game_slot, uint32_t pide, uint32_t item, uint8_t* error) = 0;
    // the game's selection removal of `game_slot` (cell none, item entity `pide` of `item`), then its slot transfer from
    // `equipped` into `to`: *error 0 when both took
    virtual bool remove_to(uint8_t game_slot, uint64_t equipped, uint64_t to, uint32_t pide, uint32_t item, uint8_t* error) = 0;
    // the game's slot transfer of the whole stack in `from` into `to`
    virtual bool move(uint64_t from, uint64_t to, uint8_t* error) = 0;
};

namespace layout_detail {

inline SlotValue cell_value(const SetModel& m, uint64_t c) {
    SlotValue v;
    const Stack* s = m.stack_at(c);
    if (!s || is_empty(*s)) return v;
    v.item = s->item, v.pide = s->pide, v.count = s->count, v.slot = c;
    if (const ItemRec* r = s->pide ? m.item(s->pide) : nullptr) v.stamp = r->stamp;
    return v;
}

// Every backpack or storage cell of the model whose stack differs, in leaf order (equipment cells are the slots' changes).
inline std::vector<CellChange> cell_deltas(const SetModel& before, const SetModel& after) {
    std::vector<CellChange> out;
    const Domain dom = domain_of(before);
    for (const LeafRec& l : before.leaves)
        for (const Stack& s : l.s) {
            if (const Where w = dom.of(s.slot); w != Where::Backpack && w != Where::Storage) continue;
            CellChange c;
            c.cell = s.slot;
            c.before = cell_value(before, s.slot);
            c.after = cell_value(after, s.slot);
            if (!(c.before == c.after)) out.push_back(c);
        }
    return out;
}

// Whether `after` is what the layout asks: each named slot holds its incoming item (or nothing), each worn item lies in
// its return cell, each source and explicit empty cell is empty (unless it is a return cell), every other slot and cell
// of the model is as before, and the stacks, item entities, owners, the trees and the action bars are conserved.
inline bool layout_desired(const SetModel& before, const SetModel& after, const SetJob& j, char* why, size_t cap, const RangedIntent& ranged = {}) {
    bool named[kSelectionSlots] = {};
    std::vector<uint64_t> touched;
    for (const KilnLayoutSlotV1& s : j.layout) {
        const int x = selection_index(s.equipment_slot);
        named[x] = true;
        const SlotValue v = exec_detail::value_at(after, static_cast<uint32_t>(x));
        const bool ok = s.incoming_kind ? v.pide == s.incoming_entity && v.item == s.incoming_item && v.stamp == static_cast<uint32_t>(s.incoming_stamp)
                                        : v.item == 0;
        if (!ok)
            return std::snprintf(why, cap, "equipment slot %u holds item 0x%08x entity %u, not what the layout asked", s.equipment_slot, v.item, v.pide), false;
        if (s.worn_kind) {
            const SlotValue r = cell_value(after, s.return_cell);
            if (r.pide != s.worn_entity || r.item != s.worn_item || r.stamp != static_cast<uint32_t>(s.worn_stamp))
                return std::snprintf(why, cap, "return cell %u:%u does not hold item entity %u", KILN_SLOT_INVENTORY(s.return_cell), KILN_SLOT_INDEX(s.return_cell),
                                     s.worn_entity),
                       false;
            touched.push_back(s.return_cell);
        }
        if (s.incoming_kind) touched.push_back(s.source_cell);
    }
    uint64_t old_ranged_end = 0;
    if (ranged.present) {
        named[selection_index(12)] = true;
        const SlotValue selected = cell_value(after, ranged.final_cell);
        if (after.equipment[selection_index(12)] != ranged.final_cell || selected.pide != ranged.want_pide || selected.item != ranged.want_item)
            return std::snprintf(why, cap, "the ranged selection is not final_cell with the wanted item entity (or raw zero for a clear)"), false;
        if (ranged.expect_pide) {
            old_ranged_end = ranged.old_return ? ranged.old_return
                            : ranged.final_cell && ranged.want_pide == ranged.expect_pide ? ranged.final_cell : ranged.expect_cell;
            const SlotValue old = cell_value(after, old_ranged_end), was = cell_value(before, ranged.expect_cell);
            if (old.pide != ranged.expect_pide || old.item != was.item || old.stamp != was.stamp)
                return std::snprintf(why, cap, "the old ranged weapon is not in old_return, its unchanged cell, or its requested final_cell"), false;
            touched.push_back(ranged.expect_cell);
            touched.push_back(old_ranged_end);
        }
        if (ranged.final_cell) {
            const SlotValue already = cell_value(before, ranged.final_cell);
            const uint64_t source = already.pide == ranged.want_pide && already.item == ranged.want_item ? ranged.final_cell : ranged.source_cell;
            touched.push_back(source);
            touched.push_back(ranged.final_cell);
        }
    }
    for (uint64_t c : j.empties) touched.push_back(c);
    for (uint64_t c : touched) {
        bool is_return = false;
        for (const KilnLayoutSlotV1& s : j.layout) is_return = is_return || (s.worn_kind && s.return_cell == c);
        const bool ranged_occupied = ranged.present && ((ranged.final_cell && c == ranged.final_cell) || (old_ranged_end && c == old_ranged_end));
        if (!is_return && !ranged_occupied && cell_value(after, c).item != 0)
            return std::snprintf(why, cap, "cell %u:%u is not empty after the layout", KILN_SLOT_INVENTORY(c), KILN_SLOT_INDEX(c)), false;
    }
    for (uint32_t x = 0; x < kSelectionSlots; ++x)
        if (!named[x] && ((ranged.present && before.equipment[x] != after.equipment[x]) ||
                          !(exec_detail::value_at(before, x) == exec_detail::value_at(after, x))))
            return std::snprintf(why, cap, "equipment slot %u changed although the layout leaves it out", game_slot_of(static_cast<int>(x))), false;
    for (const LeafRec& l : before.leaves)
        for (const Stack& s : l.s) {
            if (std::find(touched.begin(), touched.end(), s.slot) != touched.end()) continue;
            bool equipment = false;
            for (uint32_t x = 0; x < kSelectionSlots; ++x) equipment = equipment || before.equipment[x] == s.slot || after.equipment[x] == s.slot;
            if (equipment) continue;  // the slots, checked above
            if (!(cell_value(before, s.slot) == cell_value(after, s.slot)))
                return std::snprintf(why, cap, "cell %u:%u changed although the layout does not name it", KILN_SLOT_INVENTORY(s.slot), KILN_SLOT_INDEX(s.slot)), false;
        }
    if (!exec_detail::conserved(before, after))
        return std::snprintf(why, cap, "the inventory stacks, instance membership, topology or action bars changed unexpectedly"), false;
    return true;
}

}  // namespace layout_detail

// Runs a layout job inside the program (its session checked in this step's Pre). The state machine is the set's
// (setexec.h execute): stale -> no transaction; refusal or dry run -> rollback once and compare (the canonical model with
// the storages, and every byte of the program's seven components of every entity of it); commit once, never a rollback
// after it; a fault: InvariantFailure, nothing repaired.
inline SetOutcome execute_layout(LayoutEngine& g, const SetJob& job, const LayoutRules& rules, const RangedIntent& ranged = {}) {
    using namespace exec_detail;
    using namespace layout_detail;
    SetOutcome o;
    const bool dry = (job.flags & kRequestDryRun) != 0;
    if (dry) o.flags |= kResultDryRun;
    uint32_t at_step = UINT32_MAX, of_steps = 0;
    auto fault = [&](const char* where, bool tx_open, bool commit_called) {
        o.status = SetStatus::InvariantFailure;
        o.engine_fault = true;
        o.seh = true;
        if (tx_open) o.flags |= kResultMayHaveMutated;
        if (commit_called) o.flags |= kResultCommitted;
        o.failed_operation = at_step;
        o.changes.clear();
        o.cells.clear();
        char at[48] = "";
        if (at_step != UINT32_MAX) std::snprintf(at, sizeof at, " at step %u of %u", at_step, of_steps);
        std::snprintf(o.reason, sizeof o.reason, "the game faulted %s%s%s", where, at,
                      tx_open ? ": the worn gear and the storages may be in an unknown state (not rolled back); sets, layouts and equips are off until "
                                "the server, or the hosting player's game, restarts; other item calls still run"
                              : ": nothing was changed; sets, layouts and equips are off until the server, or the hosting player's game, restarts; other "
                                "item calls still run");
        return o;
    };
    auto read_fault = [&](const char* what) {
        o.status = SetStatus::InvariantFailure;
        o.engine_fault = true;
        o.seh = true;
        std::snprintf(o.reason, sizeof o.reason,
                      "the game faulted %s before the transaction opened: nothing was changed; sets, layouts and equips are off until the server, or the "
                      "hosting player's game, restarts; other item calls still run",
                      what);
        return o;
    };
    const uint32_t n = static_cast<uint32_t>(job.layout.size()), ne = static_cast<uint32_t>(job.empties.size());

    // ---- the state the transaction starts from: the model as it was taken in Pre, and every expectation ----
    SetModel now;
    SnapStatus st = SnapStatus::Ok;
    if (!g.read(&now, &st)) return read_fault("reading the player's inventory and storages inside the program");
    std::vector<uint8_t> bytes;
    if (st == SnapStatus::Ok) encode(job.prefix, now, &bytes);
    if (st != SnapStatus::Ok || bytes != job.baseline) {
        o.status = SetStatus::StaleSnapshot;
        o.refusal = KILN_SET_REFUSAL_STALE;
        if (st != SnapStatus::Ok) std::snprintf(o.reason, sizeof o.reason, "the player's inventory or storages cannot be read as they were (%s)", snap_status_text(st));
        else std::snprintf(o.reason, sizeof o.reason, "the player's inventory, storages, equipment or item ownership changed since the layout was checked");
        return o;
    }
    const LayoutPlan plan = plan_layout(now, job.layout.data(), n, job.empties.data(), ne, rules, ranged);
    o.steps = 0;
    if (plan.status == LayoutPlan::NoChange) return o.status = SetStatus::NoChange, o;
    if (plan.status != LayoutPlan::Planned) {
        o.status = plan.status == LayoutPlan::Stale         ? SetStatus::StaleSnapshot
                   : plan.status == LayoutPlan::Unavailable ? SetStatus::Unavailable
                                                            : SetStatus::Refused;
        o.refusal = plan.refusal;
        std::snprintf(o.reason, sizeof o.reason, "%s", plan.reason);
        return o;
    }
    std::vector<uint8_t> whole;
    if (!g.full(now, &whole)) return read_fault("reading the player's and the storages' components inside the program");
    if (char why[160] = ""; full_unreadable(whole, why, sizeof why)) {
        o.status = SetStatus::Unavailable;
        std::snprintf(o.reason, sizeof o.reason, "%s: a rollback could not be checked, so the layout is refused before anything changed", why);
        return o;
    }

    // ---- TxOpen: every step, each one's cells read again in the staged transaction first ----
    if (!g.tx_open(dry)) return fault("setting up the transaction", true, false);
    if (const KilnResult call_err = g.last_call_error(); call_err != KILN_OK) {
        o.status = SetStatus::Unavailable;
        std::snprintf(o.reason, sizeof o.reason, "setting up the transaction is unavailable (status %d)", static_cast<int>(call_err));
        return o;
    }
    bool refused = false;
    bool unavailable = false;
    of_steps = static_cast<uint32_t>(plan.steps.size());
    for (uint32_t i = 0; i < plan.steps.size() && !refused; ++i) {
        const LayoutStep& s = plan.steps[i];
        at_step = i;
        Stack a{}, b{};
        const uint64_t from = s.from, to = s.op == LayoutOp::Fill ? 0 : s.to;
        if (!g.peek(from, &a)) return fault("reading a cell in the transaction", true, false);
        if (const KilnResult call_err = g.last_call_error(); call_err != KILN_OK) {
            refused = true;
            unavailable = true;
            o.failed_operation = i;
            std::snprintf(o.reason, sizeof o.reason, "step %u: reading a cell in the transaction is unavailable (status %d)", i,
                          static_cast<int>(call_err));
            break;
        }
        if (to) {
            if (!g.peek(to, &b)) return fault("reading a cell in the transaction", true, false);
            if (const KilnResult call_err = g.last_call_error(); call_err != KILN_OK) {
                refused = true;
                unavailable = true;
                o.failed_operation = i;
                std::snprintf(o.reason, sizeof o.reason, "step %u: reading a cell in the transaction is unavailable (status %d)", i,
                              static_cast<int>(call_err));
                break;
            }
        }
        // a fill into a slot that names its cell: that cell must be empty now (the game's equip would swap otherwise)
        Stack eqc{};
        const uint64_t named = s.op == LayoutOp::Fill ? now.equipment[selection_index(s.game_slot)] : 0;
        if (named) {
            if (!g.peek(named, &eqc)) return fault("reading a cell in the transaction", true, false);
            if (const KilnResult call_err = g.last_call_error(); call_err != KILN_OK) {
                refused = true;
                unavailable = true;
                o.failed_operation = i;
                std::snprintf(o.reason, sizeof o.reason, "step %u: reading a cell in the transaction is unavailable (status %d)", i,
                              static_cast<int>(call_err));
                break;
            }
        }
        if (is_empty(a) || pide_of(a) != s.pide || a.item != s.item || (to && !is_empty(b)) || (named && !is_empty(eqc))) {
            refused = true;
            o.failed_operation = i;
            o.refusal = KILN_SET_REFUSAL_NOT_HERE;
            std::snprintf(o.reason, sizeof o.reason, "step %u: item entity %u is not where the plan put it, or its destination is not empty", i, s.pide);
            break;
        }
        uint8_t err = 0;
        bool called = false;
        switch (s.op) {
            case LayoutOp::Remove: called = g.remove_to(s.game_slot, from, to, s.pide, s.item, &err); break;
            case LayoutOp::Fill: called = g.equip(from, s.game_slot, &err); break;
            case LayoutOp::Move: called = g.move(from, to, &err); break;
            case LayoutOp::Deselect: called = g.deselect(12, s.pide, s.item, &err); break;
            case LayoutOp::Select: called = g.equip(from, 12, &err); break;
        }
        if (!called)
            return fault(s.op == LayoutOp::Remove ? "in its removal" : s.op == LayoutOp::Fill || s.op == LayoutOp::Select ? "in its equip"
                         : s.op == LayoutOp::Deselect ? "in its deselection" : "in its slot transfer", true, false);
        if (const KilnResult call_err = g.last_call_error(); call_err != KILN_OK) {
            refused = true;
            unavailable = true;
            o.failed_operation = i;
            std::snprintf(o.reason, sizeof o.reason, "step %u (%s equipment slot %u): call unavailable (status %d)", i,
                          s.op == LayoutOp::Remove ? "remove from" : s.op == LayoutOp::Fill ? "equip into" : s.op == LayoutOp::Deselect ? "deselect"
                          : s.op == LayoutOp::Select ? "select into" : "pass through a cell for", s.game_slot, static_cast<int>(call_err));
            break;
        }
        ++o.steps;
        if (err != 0) {
            refused = true;
            o.failed_operation = i;
            o.game_error = err;
            std::snprintf(o.reason, sizeof o.reason, "step %u (%s equipment slot %u): the game refused it (error 0x%02x)", i,
                          s.op == LayoutOp::Remove ? "remove from" : s.op == LayoutOp::Fill ? "equip into" : s.op == LayoutOp::Deselect ? "deselect"
                          : s.op == LayoutOp::Select ? "select into" : "pass through a cell for", s.game_slot, err);
        }
    }
    at_step = UINT32_MAX;
    bool would = false;
    if (!refused && !dry) {
        if (!g.guards(&would)) return fault("reading the transaction's guards", true, false);
        if (would) {
            refused = true;
            std::snprintf(o.reason, sizeof o.reason, "the commit would roll the transaction back by itself (its flags or its InventoryEmptyState accessor): refused before the commit");
        }
    }

    // ---- refusal or dry run: rollback once, compare the gear and the storages, free once ----
    auto rollback_and_verify = [&]() {
        if (!g.rollback()) return fault("in its rollback", true, false);
        SetModel back;
        SnapStatus bst = SnapStatus::Ok;
        if (!g.read(&back, &bst)) return fault("reading the inventory after the rollback", true, false);
        std::vector<uint8_t> after, whole_after;
        if (bst == SnapStatus::Ok) encode(job.prefix, back, &after);
        const bool restored = bst == SnapStatus::Ok && after == job.baseline;
        if (restored && !g.full(now, &whole_after)) return fault("reading the components after the rollback", true, false);
        char differs[160] = "";
        const bool intact = restored && same_full(whole, whole_after, differs, sizeof differs);
        if (!g.free_arrays()) return fault("freeing the transaction", true, false);
        if (!intact) {
            o.status = SetStatus::InvariantFailure;
            o.engine_fault = true;
            o.flags |= kResultMayHaveMutated;
            if (bst == SnapStatus::Ok) o.changes = deltas(now, back), o.cells = cell_deltas(now, back);
            char was[256];
            std::snprintf(was, sizeof was, "%s", o.reason);
            if (restored) std::snprintf(o.reason, sizeof o.reason, "after the rollback (%s) %s%s%s", dry ? "a dry run" : "a refusal", differs, was[0] ? "; " : "", was);
            else
                std::snprintf(o.reason, sizeof o.reason, "after the rollback the worn gear and the storages are not as they were (%s)%s%s", dry ? "a dry run" : "a refusal",
                              was[0] ? ": " : "", was);
            return o;
        }
        o.status = unavailable ? SetStatus::Unavailable : (refused ? SetStatus::Refused : SetStatus::Simulated);
        return o;
    };
    if (refused || dry) return rollback_and_verify();

    // ---- CommitCalled: never a rollback after it ----
    if (!g.commit()) return fault("in its commit", true, true);
    if (const KilnResult call_err = g.last_call_error(); call_err != KILN_OK) {
        refused = true;
        unavailable = true;
        std::snprintf(o.reason, sizeof o.reason, "committing the transaction is unavailable (status %d)", static_cast<int>(call_err));
        return rollback_and_verify();
    }
    if (!g.free_arrays()) return fault("freeing the transaction after its commit", true, true);
    SetModel done;
    SnapStatus dst = SnapStatus::Ok;
    if (!g.read(&done, &dst)) return fault("reading the inventory after the commit", true, true);
    char why[160] = "";
    if (dst == SnapStatus::Ok && layout_desired(now, done, job, why, sizeof why, ranged)) {
        o.status = SetStatus::Done;
        o.flags |= kResultCommitted;
        o.changes = deltas(now, done);
        o.cells = cell_deltas(now, done);
        return o;
    }
    std::vector<uint8_t> after;
    if (dst == SnapStatus::Ok) encode(job.prefix, done, &after);
    if (dst == SnapStatus::Ok && after == job.baseline) {
        std::vector<uint8_t> whole_after;
        if (!g.full(now, &whole_after)) return fault("reading the components after the commit", true, true);
        char differs[160] = "";
        if (same_full(whole, whole_after, differs, sizeof differs)) {
            o.status = SetStatus::CommitRolledBack;
            std::snprintf(o.reason, sizeof o.reason, "the game's commit rolled the transaction back by itself; the worn gear and the storages are as they were");
            return o;
        }
        o.status = SetStatus::InvariantFailure;
        o.engine_fault = true;
        o.flags |= kResultMayHaveMutated | kResultCommitted;
        std::snprintf(o.reason, sizeof o.reason, "the game's commit rolled the transaction back by itself, but %s", differs);
        return o;
    }
    o.status = SetStatus::InvariantFailure;
    o.engine_fault = true;
    o.flags |= kResultMayHaveMutated | kResultCommitted;
    if (dst == SnapStatus::Ok) o.changes = deltas(now, done), o.cells = cell_deltas(now, done);
    std::snprintf(o.reason, sizeof o.reason, "after the commit the worn gear and the storages are neither as asked nor as they were (%s)",
                  dst == SnapStatus::Ok ? why : snap_status_text(dst));
    return o;
}

}  // namespace kitems::sets
