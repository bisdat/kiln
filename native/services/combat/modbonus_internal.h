/* SPDX-License-Identifier: MIT
 * Kiln-internal (NOT core/abi, NOT kiln-abi, NOT the SDK): checked with the build stamp, never an ABI promise.
 *
 * kiln.internal.modbonus v1 (0.2.0-dev.32.37, lane modattr-equip): the items registry's mod attribute bonuses, published by
 * kiln-combat next to kiln.combat.modattr, for the items registry in kiln-content (resolved through the KilnApi of
 * kiln/services DLLs only: the core's kiln.internal. name rule).
 *
 * An item's `configs` key that is a mod attribute's id (Attributes.Define: any of its four ids) is that attribute's bonus on
 * the item: Kiln's own value (no game config holds it), composed by the registry like any number (over 0: relative edits
 * stack), handed to kiln.combat after each flush, where it is summed with the mods' gear blocks' bonuses and applied to
 * whoever has the item active (kiln_combat_modattr.h, "Item bonuses"). A consumer takes the table only with
 * header.version == KILN_MODBONUS_INTERNAL_VERSION and header.size covering what it calls.
 */
#pragma once
#include <cstddef>
#include <cstdint>

#include "kiln_api.h"

#define KILN_MODBONUS_INTERNAL_SERVICE "kiln.internal.modbonus"
#define KILN_MODBONUS_INTERNAL_VERSION 1u

extern "C" {

typedef struct KilnModBonusInternalApi {
    KilnServiceHeader header; /* { sizeof(KilnModBonusInternalApi), KILN_MODBONUS_INTERNAL_VERSION } */
    /* Any thread: 1 when `id` is one of a defined mod attribute's ids (any slot), else 0. */
    uint32_t(KILN_CALL* is_mod_attribute)(uint32_t id);
    /* Tick thread: the registry's bonus `attribute` on `item` becomes `value` (0 removes it). KILN_ERR_INVALID_ARGUMENT:
     * item or attribute 0, or a value that is no finite number; KILN_ERR_BUFFER_TOO_SMALL: the table is full;
     * KILN_ERR_WRONG_THREAD: not the tick thread. Harmless on a joined client (no server world applies it there). */
    KilnResult(KILN_CALL* set_registry_item_bonus)(uint32_t item, uint32_t attribute, double value);
    /* Tick thread: every registry bonus goes (a world ends; the next world's bindings give them again). */
    KilnResult(KILN_CALL* clear_registry)(void);
} KilnModBonusInternalApi;

}  // extern "C"

static_assert(sizeof(KilnModBonusInternalApi) == 32 && offsetof(KilnModBonusInternalApi, is_mod_attribute) == 8 &&
                  offsetof(KilnModBonusInternalApi, set_registry_item_bonus) == 16 && offsetof(KilnModBonusInternalApi, clear_registry) == 24,
              "kiln.internal.modbonus v1 (Kiln-internal; checked with the build stamp, not an ABI promise)");
