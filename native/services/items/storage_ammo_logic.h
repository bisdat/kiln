// SPDX-License-Identifier: MIT
// The pure half of the storage ammunition lookup (GitHub #186; storage_ammo.cpp, docs/re/items.md section 27): which
// announced storage cell fills the game's empty answer to "what does this equipment slot select", and the checks of
// kiln.items.client's storage_cells(). No game, no Kiln core: the host test (tests/storage_ammo_test.cpp) runs it.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "services/kiln_items_client.h"

namespace kitems::storage_ammo {

// keen::ItemInstanceInfo (reflected, 20 bytes): what items.equippedInstance writes to its first argument.
struct InstanceInfo {
    uint64_t slot;  // InventorySlotId {u32 page entity; u8 index} with padding
    uint32_t item;
    uint32_t pide;
    uint16_t state;
    uint8_t pad[2];
};
// The game's buffer is 20 bytes: fill() writes only the cell and the item (bytes 0..11), never the C++ struct's tail
// padding.
// kiln-game-value: kiln.types keen::ItemInstanceInfo.slotId, .itemId, .pide (layout_ok, before the hook)
static_assert(offsetof(InstanceInfo, item) == 8 && offsetof(InstanceInfo, pide) == 12 && offsetof(InstanceInfo, state) == 16,
              "keen::ItemInstanceInfo layout");

// The equipment slots whose item the game selects where it lies (EquipLocationKind 4): ranged weapon, arrow, spell, bait.
// kiln-game-value: kiln.types keen::EquipmentSlot.RangedWeapon, .Arrow, .Spell, .FishingBait (layout_ok, before the hook)
inline bool in_place_slot(uint8_t game_slot) { return game_slot == 12 || game_slot == 14 || game_slot == 15 || game_slot == 16; }

// What the build's reflection (kiln.types) says of the layouts the hook relies on, gathered by storage_ammo.cpp; 0 or
// false where a name is missing.
struct LayoutFacts {
    uint32_t info_size;                      // keen::ItemInstanceInfo
    uint64_t slot_at, item_at, pide_at;      // its slotId, itemId, pide
    uint32_t slot_size, item_size, pide_size;
    bool equipment_found;                    // keen::ecs::SlotSelection.equipment
    uint64_t equipment_at;
    int64_t value[4];                        // keen::EquipmentSlot RangedWeapon, Arrow, Spell, FishingBait (-1: missing)
    bool cell_found[4];                      // keen::ecs::EquipmentSlotData rangedWeapon, arrow, spell, fishingBait
    uint64_t cell_at[4];
};
inline constexpr const char* kSlotNames[4] = {"RangedWeapon", "Arrow", "Spell", "FishingBait"};
inline constexpr const char* kCellNames[4] = {"rangedWeapon", "arrow", "spell", "fishingBait"};
inline constexpr uint8_t kInPlaceSlots[4] = {12, 14, 15, 16};

// The layouts Kiln compiles in, against the build's: InstanceInfo above, a slot's selected cell at SlotSelection
// + 8 * slot (the hook reads it there), and the four slot values. false names the first difference in *why.
inline bool layout_ok(const LayoutFacts& f, const char** why) {
    // kiln-game-value: kiln.types keen::ItemInstanceInfo (its size, the reflection's answer checked here)
    if (f.info_size != 20) return *why = "keen::ItemInstanceInfo is not 20 bytes", false;
    if (f.slot_at != offsetof(InstanceInfo, slot) || f.slot_size != 8 || f.item_at != offsetof(InstanceInfo, item) ||
        f.item_size != 4 || f.pide_at != offsetof(InstanceInfo, pide) || f.pide_size != 4)
        return *why = "keen::ItemInstanceInfo's slotId, itemId or pide moved", false;
    if (!f.equipment_found || f.equipment_at != 0) return *why = "keen::ecs::SlotSelection.equipment moved", false;
    for (int i = 0; i < 4; ++i) {
        if (f.value[i] != kInPlaceSlots[i]) return *why = "a keen::EquipmentSlot value of the in-place slots changed", false;
        if (!f.cell_found[i] || f.cell_at[i] != 8u * kInPlaceSlots[i])
            return *why = "keen::ecs::EquipmentSlotData's cell of an in-place slot moved", false;
    }
    return true;
}

// The page entity and index of an InventorySlotId: the game compares only these (0xebe990 on client 27234833 reads the
// low u32 and byte 4), so padding bytes 5..7 never decide a match.
inline uint32_t page_of(uint64_t slot) { return static_cast<uint32_t>(slot); }
inline uint8_t index_of(uint64_t slot) { return static_cast<uint8_t>(slot >> 32); }
inline bool same_cell(uint64_t a, uint64_t b) { return page_of(a) == page_of(b) && index_of(a) == index_of(b); }

// storage_cells' argument check; *why names the refusal.
inline bool cells_ok(const KilnItemsClientStorageCell* cells, uint32_t count, const char** why) {
    if (count > KILN_ITEMS_CLIENT_MAX_STORAGE_CELLS) return *why = "more cells than equipment slots", false;
    if (count && !cells) return *why = "no cells", false;
    for (uint32_t i = 0; i < count; ++i) {
        const auto& c = cells[i];
        if (!page_of(c.slot) || index_of(c.slot) > 7) return *why = "a cell is no inventory slot", false;
        if (!c.item) return *why = "a cell without an item", false;
        if (!in_place_slot(c.equipment_slot)) return *why = "an equipment slot that is not selected in place", false;
        if (c.reserved[0] || c.reserved[1] || c.reserved[2]) return *why = "reserved bytes are not 0", false;
        for (uint32_t j = 0; j < i; ++j)
            if (cells[j].equipment_slot == c.equipment_slot) return *why = "one equipment slot twice", false;
    }
    return true;
}

// After the game's lookup: `out` is what it wrote for `game_slot`; `selected` the cell the calling world's
// SlotSelection names for that slot. Fills `out` from the announced cell and returns true only when the game found no
// page at all (cell, item and pide 0: the calling world does not hold the selected page; a world that holds it, such as
// the server world of a hosting game, writes the cell even when it is empty, and is never touched), the slot is
// selected in place, and the selection names exactly the announced cell of that slot (page and index).
// Written: the cell as the game writes it (the selection's 8 bytes, as 0x389e90 on client 27234833 copies them) and the
// item. pide stays 0: the item entity is not on the player's game, and 0 is what a plain stack of the same slots has
// (every read of an item entity on these paths goes through the world's entity map, which answers null for it). The
// state stays as the game left it: for slot 12 the game sets its bit 0 from SlotSelection.cspItemIsBrokenHelper (+0xc4)
// after the lookup, and an item without an entity has no other state bits.
inline bool fill(uint8_t game_slot, uint64_t selected, InstanceInfo* out, const KilnItemsClientStorageCell* cells,
                 uint32_t count) {
    if (!out || out->slot != 0 || out->item != 0 || out->pide != 0 || !in_place_slot(game_slot) || !page_of(selected))
        return false;
    for (uint32_t i = 0; i < count; ++i) {
        const auto& c = cells[i];
        if (c.equipment_slot != game_slot || !c.item || !same_cell(c.slot, selected)) continue;
        out->slot = selected;
        out->item = c.item;
        return true;
    }
    return false;
}

// A fixed table the client's main thread writes and the game's job workers read without a lock: a sequence lock (odd
// while a write is under way; a reader that sees the sequence change copies again) over atomic words, so a reader racing
// a writer reads no torn word and the copy is race-free in the C++ model. No standalone fences (ThreadSanitizer does not
// model them; the host test runs it under TSan): the words are stored with release (after the odd sequence) and loaded
// with acquire (before the sequence is read again), which costs nothing on x64.
struct CellTable {
    static constexpr uint32_t kWords = KILN_ITEMS_CLIENT_MAX_STORAGE_CELLS * sizeof(KilnItemsClientStorageCell) / 8;
    static_assert(sizeof(KilnItemsClientStorageCell) % 8 == 0, "a cell is whole words");
    std::atomic<uint32_t> seq{0};
    std::atomic<uint32_t> count{0};
    std::atomic<uint64_t> words[kWords]{};

    void write(const KilnItemsClientStorageCell* in, uint32_t n) {  // one writer at a time (the caller holds a mutex)
        if (n > KILN_ITEMS_CLIENT_MAX_STORAGE_CELLS) n = KILN_ITEMS_CLIENT_MAX_STORAGE_CELLS;
        uint64_t w[kWords] = {};
        if (n) std::memcpy(w, in, n * sizeof(KilnItemsClientStorageCell));
        seq.fetch_add(1, std::memory_order_relaxed);
        for (uint32_t i = 0; i < kWords; ++i) words[i].store(w[i], std::memory_order_release);  // after the odd sequence
        count.store(n, std::memory_order_release);
        seq.fetch_add(1, std::memory_order_release);
    }
    // A consistent copy; false when a write kept running over every try (the caller leaves the game's answer).
    bool read(KilnItemsClientStorageCell* out, uint32_t* n) const {
        for (int tries = 0; tries < 8; ++tries) {
            const uint32_t a = seq.load(std::memory_order_acquire);
            if (a & 1) continue;
            uint64_t w[kWords];
            for (uint32_t i = 0; i < kWords; ++i) w[i] = words[i].load(std::memory_order_acquire);  // before the re-read
            const uint32_t k = count.load(std::memory_order_acquire);
            if (seq.load(std::memory_order_relaxed) == a) {
                std::memcpy(out, w, sizeof w);
                *n = k > KILN_ITEMS_CLIENT_MAX_STORAGE_CELLS ? KILN_ITEMS_CLIENT_MAX_STORAGE_CELLS : k;
                return true;
            }
        }
        return false;
    }
};

}  // namespace kitems::storage_ammo
