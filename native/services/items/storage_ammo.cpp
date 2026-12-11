// SPDX-License-Identifier: MIT
// kiln.items.client v3 storage_cells (since 0.2.0-dev.32.37, GitHub #186): an arrow or spell selected in place in a
// player storage charges and draws on the player's own game.
//
// The game asks items.equippedInstance (sigdb items/EquippedInstance) what an equipment slot selects; it reads the
// selected cell's page BY ENTITY. A player storage page is a server entity no player's game holds, so on the owner's game
// (its client and prediction worlds; also a hosting game's) the answer is all zero for a storage-selected arrow or spell,
// and the ranged weapon's cast builder (speed/BowParams) then returns no charge and no fire time: the spell casts at once
// and the bow fires undrawn, while the server, which holds the page, fires and debits normally. The server announces
// the cells (Kiln.Items' kiln:storage message 4, PlayerStorageMirror); this file keeps them and, after the game's lookup,
// fills an answer that found no page at all, for exactly that slot and cell. docs/re/items.md section 27.
#include <atomic>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "client_items.h"
#include "equip_logic.h"
#include "game_functions/items.g.h"
#include "kiln_game_enum.hpp"
#include "services/kiln_items_client.h"
#include "storage_ammo_logic.h"
#include "xfer.h"

namespace kitems {
namespace {

namespace gf = kiln::gate::functions;
namespace sa = storage_ammo;

constexpr const char* kFeature = "items.storage.ammo_lookup";

KilnStr str(const char* s) { return KilnStr{s, std::strlen(s)}; }

std::mutex g_mu;          // writers of g_cells and the hook's placement
sa::CellTable g_cells;    // read by the hook on the game's job workers without a lock
bool g_hooked = false;    // under g_mu
bool g_off = false;       // under g_mu: the layout check or placing the hook failed; storage_cells answers UNAVAILABLE from then on
char g_off_why[160] = "";  // under g_mu: why g_off
std::atomic<uint64_t> g_filled{0};
std::atomic<bool> g_told{false};

void on_after(gf::items::equippedInstance::AfterEvent& ev) {
    if (ev.unwinding() || !ev.resultOut || !ev.selection || !sa::in_place_slot(ev.equipSlot)) return;
    auto* out = static_cast<sa::InstanceInfo*>(ev.resultOut);
    // the game found the page (its own pages, or a server world that holds the storage page, even with the cell empty)
    if (out->slot != 0 || out->item != 0 || out->pide != 0) return;
    KilnItemsClientStorageCell cells[KILN_ITEMS_CLIENT_MAX_STORAGE_CELLS];
    uint32_t n = 0;
    if (g_cells.count.load(std::memory_order_relaxed) == 0 || !g_cells.read(cells, &n) || n == 0) return;
    const int idx = selection_index(ev.equipSlot);
    if (idx < 0) return;
    uint64_t selected = 0;  // SlotSelection.equipment (at 0) + 8 * slot: layout_ok checked it against the build
    std::memcpy(&selected, static_cast<const uint8_t*>(ev.selection) + static_cast<size_t>(idx) * 8, sizeof selected);
    if (sa::fill(ev.equipSlot, selected, out, cells, n) && g_filled.fetch_add(1, std::memory_order_relaxed) == 0)
        g_told.store(true, std::memory_order_release);
}

// The layouts the hook relies on, from the build's reflection.
sa::LayoutFacts layout_facts(const KilnTypesApi* t) {
    namespace ge = kiln::game_enum;
    sa::LayoutFacts f{};
    f.info_size = ge::type_size(t, "keen::ItemInstanceInfo");
    ge::field(t, "keen::ItemInstanceInfo", "slotId", &f.slot_at, &f.slot_size);
    ge::field(t, "keen::ItemInstanceInfo", "itemId", &f.item_at, &f.item_size);
    ge::field(t, "keen::ItemInstanceInfo", "pide", &f.pide_at, &f.pide_size);
    uint32_t size = 0;
    f.equipment_found = ge::field(t, "keen::ecs::SlotSelection", "equipment", &f.equipment_at, &size);
    for (int i = 0; i < 4; ++i) {
        f.value[i] = ge::value(t, "keen::EquipmentSlot", sa::kSlotNames[i]);
        f.cell_found[i] = ge::field(t, "keen::ecs::EquipmentSlotData", sa::kCellNames[i], &f.cell_at[i], &size);
    }
    return f;
}

// Under g_mu. kiln.types not loaded yet is not latched (the next call tries again); everything else is.
bool ensure_hook_locked(char* why, size_t cap) {
    if (g_hooked) return true;
    if (g_off) return std::snprintf(why, cap, "%s", g_off_why), false;
    const KilnApi* api = items_api();
    if (!api || api->side() != KILN_SIDE_CLIENT) return std::snprintf(why, cap, "not a game client"), false;
    if (!api->feature(str(kFeature))) return std::snprintf(why, cap, "%s did not resolve on this game build", kFeature), false;
    const KilnTypesApi* t = kiln::game_enum::types(api);
    if (!t) return std::snprintf(why, cap, "kiln.types is not loaded: the lookup's layout cannot be checked yet"), false;
    const char* bad = nullptr;
    if (!sa::layout_ok(layout_facts(t), &bad)) {
        g_off = true;
        std::snprintf(g_off_why, sizeof g_off_why, "this build's reflection differs: %s", bad);
        return std::snprintf(why, cap, "%s", g_off_why), false;
    }
    gf::bind_from(api);
    auto sub = gf::items::equippedInstance::after(items_owner(), &on_after, 0, 0, "items.storage.ammo_lookup");
    if (!sub) {
        g_off = true;
        std::snprintf(g_off_why, sizeof g_off_why, "hooking items.equippedInstance failed (status %d)", static_cast<int>(sub.status()));
        return std::snprintf(why, cap, "%s", g_off_why), false;
    }
    (void)sub.detach();  // kept for the process (revoked with kiln.items' owner)
    g_hooked = true;
    items_log(KILN_LOG_INFO, "player-storage: storage-selected arrows and spells charge on this game (after-hook on items.equippedInstance)");
    return true;
}

}  // namespace

KilnResult KILN_CALL storage_ammo_cells(const KilnItemsClientStorageCell* cells, uint32_t count) {
    const char* bad = nullptr;
    if (!sa::cells_ok(cells, count, &bad)) {
        items_log(KILN_LOG_WARN, "player-storage: storage_cells refused: %s", bad);
        return KILN_ERR_INVALID_ARGUMENT;
    }
    std::lock_guard lock(g_mu);
    if (count == 0) {
        g_cells.write(nullptr, 0);
        return KILN_OK;
    }
    char why[160] = "";
    if (!ensure_hook_locked(why, sizeof why)) {
        static char logged[160] = "";  // under g_mu: each reason once (kiln.types not loaded yet can give way to another)
        if (std::strcmp(logged, why) != 0)
            items_log(KILN_LOG_WARN, "player-storage: storage-selected arrows and spells take no charge time on this game: %s", why);
        std::snprintf(logged, sizeof logged, "%s", why);
        g_cells.write(nullptr, 0);
        return KILN_ERR_UNAVAILABLE;
    }
    g_cells.write(cells, count);
    if (g_told.exchange(false, std::memory_order_acq_rel))
        items_log(KILN_LOG_INFO, "player-storage: the game's lookup took a storage-selected item from the server's announcement");
    return KILN_OK;
}

}  // namespace kitems
