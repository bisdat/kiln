/* SPDX-License-Identifier: MIT
 * kiln.visuals v1 (in-core/service plugin, since 0.2.0-dev.32.30): entity equipment and glider visual override
 * registry and hooks for armor/shield/mainhand transmog, mask recomputation, and glider spawn template substitution.
 *
 * Results:
 *   KILN_OK                    request applied or queried successfully.
 *   KILN_ERR_INVALID_ARGUMENT  null pointer, invalid struct size, out-of-range slot or mode, or unknown flag bits.
 *   KILN_ERR_REVOKED           owner handle was revoked (or not active).
 *   KILN_ERR_UNAVAILABLE       kiln.visuals service has not initialized or requested slot hook is unavailable.
 *
 * Threading:
 *   set, set_batch, clear_slot, clear_entity, clear_owner, get_effective, and status synchronize internally and publish
 *   an immutable snapshot read lock-free on game/render/sim threads during ResolveEquipmentVisuals and
 *   ResolveSpawnEntityRequest.
 *
 * Append-only table: check header.size before calling members added after v1.
 */
#ifndef KILN_VISUALS_H
#define KILN_VISUALS_H
#include "../kiln_api.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_VISUALS_SERVICE "kiln.visuals"
#define KILN_VISUALS_VERSION 1u

/* Target slot for a visual override (maps to VisualEquippedItems slots + Glider spawn substitution). */
enum KilnVisualSlot {
    KILN_VISUAL_HEAD        = 0, /* VisualEquippedItems::Armour_Head (15) */
    KILN_VISUAL_UPPER_BODY  = 1, /* VisualEquippedItems::Armour_UpperBody (16) */
    KILN_VISUAL_ARMS        = 2, /* VisualEquippedItems::Armour_Arms (17) */
    KILN_VISUAL_LOWER_BODY  = 3, /* VisualEquippedItems::Armour_LowerBody (18) */
    KILN_VISUAL_FEET        = 4, /* VisualEquippedItems::Armour_Feet (19) */
    KILN_VISUAL_SHIELD      = 5, /* VisualEquippedItems::Shield (22) */
    KILN_VISUAL_MAIN_HAND   = 6, /* VisualEquippedItems::MainHand (23) */
    KILN_VISUAL_GLIDER      = 7, /* actor_spawn_entity equipment.placedEntity (EquipmentSlotType::Glider) */
    KILN_VISUAL_SLOT_COUNT  = 8
};

enum KilnVisualMode {
    KILN_VISUAL_NONE = 0, /* Remove override for this (owner, entity, slot) */
    KILN_VISUAL_ITEM = 1, /* Render item_id in place of equipped item */
    KILN_VISUAL_HIDE = 2  /* Hide the slot's visual (armor: clear slot; shield/mainhand: hideMask bit) */
};

enum KilnVisualFlags {
    KILN_VISUAL_FLAG_NONE                = 0,
    KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY    = 1u << 0, /* Apply even if real slot has no item */
    KILN_VISUAL_FLAG_OVERRIDE_DYE        = 1u << 1, /* Use dye_item_id instead of worn item's ColorPaletteItem */
    KILN_VISUAL_FLAG_CLEAR_DYE           = 1u << 2, /* Strip worn dye (render base item colors) */
    KILN_VISUAL_FLAG_PRESERVE_ANIM_SETS  = 1u << 3, /* (MainHand/Shield) Keep real item's animation set if class differs */
    KILN_VISUAL_FLAG_LOCAL_PREVIEW       = 1u << 4  /* Client-only local preview layer (highest priority, never synced) */
};

typedef struct KilnVisualOverride {
    uint32_t size;        /* sizeof(KilnVisualOverride) = 32 */
    uint32_t entity_id;   /* ECS EntityId of player/character */
    uint32_t slot;        /* enum KilnVisualSlot */
    uint32_t mode;        /* enum KilnVisualMode */
    uint32_t item_id;     /* FNV-1a ItemId (when mode == KILN_VISUAL_ITEM) */
    uint32_t dye_item_id; /* Optional ColorPalette ItemId (when KILN_VISUAL_FLAG_OVERRIDE_DYE) */
    uint32_t flags;       /* enum KilnVisualFlags */
    int32_t  priority;    /* Higher wins across mods; default 0 */
} KilnVisualOverride;

typedef struct KilnVisualsStatus {
    uint32_t size;                     /* sizeof(KilnVisualsStatus) = 148 */
    uint32_t equipment_hook_installed; /* ResolveEquipmentVisuals hook active */
    uint32_t glider_hook_installed;    /* ResolveSpawnEntityRequest mid-hook active (server) */
    uint32_t active_entities;          /* Entities with >= 1 effective override */
    uint32_t active_entries;           /* Active raw entries across owners */
    char     detail[128];
} KilnVisualsStatus;

typedef struct KilnVisualsApi {
    KilnServiceHeader header; /* { sizeof(KilnVisualsApi), KILN_VISUALS_VERSION } */
    KilnResult (KILN_CALL* set)(KilnOwner owner, const KilnVisualOverride* entry);
    KilnResult (KILN_CALL* set_batch)(KilnOwner owner, const KilnVisualOverride* entries, uint32_t count);
    KilnResult (KILN_CALL* clear_slot)(KilnOwner owner, uint32_t entity_id, uint32_t slot, uint32_t flags);
    KilnResult (KILN_CALL* clear_entity)(KilnOwner owner, uint32_t entity_id, uint32_t flags);
    KilnResult (KILN_CALL* clear_owner)(KilnOwner owner);
    KilnResult (KILN_CALL* get_effective)(uint32_t entity_id, uint32_t slot, KilnVisualOverride* out);
    KilnResult (KILN_CALL* status)(KilnVisualsStatus* out);
} KilnVisualsApi;

#ifdef __cplusplus
static_assert(sizeof(KilnVisualOverride) == 32, "KilnVisualOverride ABI v1 size mismatch");
static_assert(sizeof(KilnVisualsStatus) == 148, "KilnVisualsStatus ABI v1 size mismatch");
static_assert(sizeof(KilnVisualsApi) == 64, "KilnVisualsApi ABI v1 size mismatch");
}
#endif
#endif /* KILN_VISUALS_H */
