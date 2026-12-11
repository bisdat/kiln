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
// The game's buffer is 20 bytes (fill() writes the four fields one by one, never the C++ struct's tail padding).
static_assert(offsetof(InstanceInfo, item) == 8 && offsetof(InstanceInfo, pide) == 12 && offsetof(InstanceInfo, state) == 16,
              "keen::ItemInstanceInfo layout");

// The equipment slots whose item the game selects where it lies (EquipLocationKind 4): ranged weapon, arrow, spell, bait.
inline bool in_place_slot(uint8_t game_slot) { return game_slot == 12 || game_slot == 14 || game_slot == 15 || game_slot == 16; }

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
// SlotSelection names for that slot. Fills `out` from the announced cell and returns true only when the game found
// nothing (item 0: the world does not hold the page), the slot is selected in place, and the selection names exactly
// the announced cell of that slot. The item entity (pide) and its state are not on the player's game: 0.
inline bool fill(uint8_t game_slot, uint64_t selected, InstanceInfo* out, const KilnItemsClientStorageCell* cells,
                 uint32_t count) {
    if (!out || out->item != 0 || !in_place_slot(game_slot) || !page_of(selected)) return false;
    for (uint32_t i = 0; i < count; ++i) {
        const auto& c = cells[i];
        if (c.equipment_slot != game_slot || !c.item || !same_cell(c.slot, selected)) continue;
        out->slot = (selected & 0xFFFFFFFFull) | (static_cast<uint64_t>(index_of(selected)) << 32);
        out->item = c.item;
        out->pide = 0;
        out->state = 0;
        return true;
    }
    return false;
}

// A fixed table the client's main thread writes and the game's job workers read without a lock (a sequence lock:
// odd while a write is under way; a reader that sees the sequence change copies again).
struct CellTable {
    std::atomic<uint32_t> seq{0};
    std::atomic<uint32_t> count{0};
    KilnItemsClientStorageCell cells[KILN_ITEMS_CLIENT_MAX_STORAGE_CELLS]{};

    void write(const KilnItemsClientStorageCell* in, uint32_t n) {  // one writer at a time (the caller holds a mutex)
        seq.fetch_add(1, std::memory_order_acq_rel);
        for (uint32_t i = 0; i < KILN_ITEMS_CLIENT_MAX_STORAGE_CELLS; ++i) {
            KilnItemsClientStorageCell c{};
            if (i < n) c = in[i];
            std::memcpy(&cells[i], &c, sizeof c);
        }
        count.store(n, std::memory_order_relaxed);
        seq.fetch_add(1, std::memory_order_release);
    }
    // A consistent copy; false when a write kept running over every try (the caller leaves the game's answer).
    bool read(KilnItemsClientStorageCell* out, uint32_t* n) const {
        for (int tries = 0; tries < 8; ++tries) {
            const uint32_t a = seq.load(std::memory_order_acquire);
            if (a & 1) continue;
            const uint32_t k = count.load(std::memory_order_relaxed);
            std::memcpy(out, cells, sizeof cells);
            std::atomic_thread_fence(std::memory_order_acquire);
            if (seq.load(std::memory_order_relaxed) == a) {
                *n = k > KILN_ITEMS_CLIENT_MAX_STORAGE_CELLS ? KILN_ITEMS_CLIENT_MAX_STORAGE_CELLS : k;
                return true;
            }
        }
        return false;
    }
};

}  // namespace kitems::storage_ammo
