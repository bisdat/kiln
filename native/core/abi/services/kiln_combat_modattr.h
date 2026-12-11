/* SPDX-License-Identifier: MIT
 * kiln.combat.modattr v1 (Kiln 0.2.0-dev.32.37): mods' own attributes. Published by kiln-combat.dll.
 * Managed face: Kiln.Combat's Attributes.Define / ModAttribute. Usage: docs/kiln/services/attributes.md ("Mods' own
 * attributes"); evidence: /dev32/out/attr-custom/SPIKE.md (route H), docs/re/abilities.md (natives).
 *
 * A mod attribute is four attribute ids, each FNV-1a-32 of a GUID the mod side derives: the root (the effective value)
 * and three slots in the game's own "mod" shape, Base (starts at the default), Multiplier (starts at 1) and Adder (starts
 * at 0): effective = clamp(Base x Multiplier + Adder, min, max), or a value the managed side computes (a formula over
 * other attributes, KILN_MODATTR_FORMULA). The values live in this service, per entity, on the server world.
 *
 * How the game reaches them: every attribute the game grants or reads from data goes through six impact natives
 * (ApplyChange, RevertChange, ChangeAttribute, SetAttribute, FetchAttribute, FetchOptionalAttribute) that take the
 * attribute as a GUID and hash it when called. While at least one mod attribute is defined, kiln.combat attaches a
 * Before handler to each (kiln.abilities native_attach): a game id goes on to the game's native untouched; a mod id is
 * answered here with the game's semantics (ApplyChange keeps |delta| in valueStorage and "it rose" in valueStorageSign,
 * RevertChange takes the same delta back). So gear perks, buffs, food, skill nodes and Kiln's own status, perk and talent
 * programs grant mod attributes exactly as they grant the game's. A write to the root id acts on the Adder slot. A game
 * without Kiln ignores a mod attribute: its natives answer "Ok, nothing applied" (SPIKE.md 1). The slots are fixed point
 * (2^-28 steps, +-8.6e9), so a revert takes back exactly what its apply added (no drift over equip/unequip cycles); a
 * revert for an entity whose values were cleared since (it left, the world closed) takes nothing back.
 *
 * Item bonuses (appended to v1 in 0.2.0-dev.32.37, lane modattr-equip; check header.size): a mod attribute's bonus on an
 * item is data, as the game's own config bonuses are. item_bonus sets an owner's bonus of an item (a mod's gear blocks
 * under the mod's owner; the items registry's composed values through kiln.internal.modbonus); the table is the sum over
 * owners. Every step, between steps, kiln.combat reads each player's Equipment.equipmentImpacts (the 11 impact slots the
 * game fills after its own rules: the item in hand, the shield, the five armour pieces, the rings, the arrows or spell the
 * weapon in hand takes; a broken item, one the game disables or refuses is not there; a slot's itemInstance.itemId, which
 * the game sets and clears with the item, also for arrows and spells, which run no impact entity) and, when those items,
 * the table or the definitions moved, sets the player's equipment layer to the sum of their bonuses: a slot's value is its
 * own plus that layer, so bonuses come and go with the game's own equipment, never drift, and are derived, never saved
 * (evidence: /dev32/out/modattr-equip/RE.md and its review). Item bonuses are off (equip_status: on 0, detail says why)
 * on a build whose Equipment layout is not the one Kiln reads (another slot count, a missing member). Server worlds only
 * (a dedicated server, a host).
 *
 * Threads: define, change, set_effective, changes, clear on the tick thread; get, slots, entities, status on any thread
 * (lock-free reads). The natives' handler runs on the thread that runs impact_simulation, inside the step. define with
 * the same ids again updates the definition (default, min, max, flags) and every entity's value follows at once; the
 * same definition again publishes nothing.
 */
#ifndef KILN_COMBAT_MODATTR_H
#define KILN_COMBAT_MODATTR_H
#include "../kiln_api.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_COMBAT_MODATTR_SERVICE "kiln.combat.modattr"
#define KILN_COMBAT_MODATTR_VERSION 1u
#define KILN_MODATTR_MAX 256u      /* mod attributes at once, every mod together */
#define KILN_MODATTR_ENTITIES 4096u /* entities holding a value of their own at once (more: their writes are refused) */

#define KILN_MODATTR_SLOTS 11u     /* the game's equipment impact slots (keen::ImpactEquippedItems) */

/* KilnModAttrDef.flags */
enum {
    KILN_MODATTR_WHOLE = 1u << 0,      /* shown in whole numbers (values are still float) */
    KILN_MODATTR_FORMULA = 1u << 1,    /* the effective value comes from set_effective (the managed formula) */
    KILN_MODATTR_REPLICATED = 1u << 2, /* changes are reported by changes() for the Kiln channel */
};

/* KilnModAttrDef.slot / the slot part of a lookup */
enum { KILN_MODATTR_ROOT = 0, KILN_MODATTR_BASE = 1, KILN_MODATTR_MULTIPLIER = 2, KILN_MODATTR_ADDER = 3 };

typedef struct KilnModAttrDef {
    uint32_t size;      /* sizeof(KilnModAttrDef) */
    uint32_t ids[4];    /* root, base, multiplier, adder: FNV-1a-32 of each slot's GUID; distinct, never 0 */
    float default_value;/* Base's start */
    float min, max;     /* the clamp of the effective value (min <= max; -inf/+inf for none) */
    uint32_t flags;     /* KILN_MODATTR_* */
} KilnModAttrDef;

/* One entity's values of one mod attribute. */
typedef struct KilnModAttrValue {
    uint32_t size;   /* in: sizeof(KilnModAttrValue) */
    uint32_t own;    /* 1: the entity holds values of its own (else every field is the default) */
    float base, multiplier, adder;
    float inner;     /* clamp(base x multiplier + adder, min, max) */
    float effective; /* inner, or the formula's value */
} KilnModAttrValue;

/* One change of an effective value since the last changes() call. */
typedef struct KilnModAttrChange {
    KilnEntity entity;
    uint32_t index; /* the attribute's index (define's *out_index) */
    float value;    /* the effective value now */
    uint32_t reserved;
} KilnModAttrChange;

typedef struct KilnModAttrStatus {
    uint32_t size;          /* in: sizeof(KilnModAttrStatus) */
    uint32_t defined;       /* mod attributes defined */
    uint32_t attached;      /* natives attached (6 when on) */
    uint32_t entities;      /* entities holding values of their own */
    uint64_t answered;      /* native calls answered for a mod attribute */
    uint64_t passed;        /* native calls that went on to the game's native (a game attribute) */
    uint64_t refused;       /* writes refused: KILN_MODATTR_ENTITIES entities already hold values */
    uint64_t bad_calls;     /* calls answered as the game answers a bad argument (a variable outside the layout, an
                               unknown value type) */
    char detail[160];       /* why attached is 0 ("" when on, or when nothing is defined) */
} KilnModAttrStatus;

/* One mod attribute bonus on one item. */
typedef struct KilnModAttrItemBonus {
    uint32_t item;      /* the item's id (FNV-1a-32 of its GUID) */
    uint32_t attribute; /* any of a mod attribute's four ids: the root (adds to the Adder) or a slot */
    double value;       /* in the attribute's units: 0.15 is 0.15 on the value */
} KilnModAttrItemBonus;

/* What the equipment applier set for one entity. */
typedef struct KilnModAttrEquipped {
    uint32_t size;                        /* in: sizeof(KilnModAttrEquipped) */
    uint32_t items[KILN_MODATTR_SLOTS];   /* the active item of each impact slot (ImpactEquippedItems order: MainHand, Shield,
                                             Armour_Head, Armour_UpperBody, Armour_Arms, Armour_LowerBody, Armour_Feet, Ring0,
                                             Ring1, Arrow, Spell); 0: none */
    uint64_t step;                        /* the Pre it was set in */
    uint64_t generation;                  /* the item table's generation it was computed from */
} KilnModAttrEquipped;

typedef struct KilnModAttrEquipStatus {
    uint32_t size;          /* in: sizeof(KilnModAttrEquipStatus) */
    uint32_t on;            /* 1: the applier reads equipment (a server world runs and Equipment's layout is reflected) */
    uint32_t holders;       /* entities it has looked at */
    uint32_t items;         /* items that carry a bonus */
    uint64_t generation;    /* the item table's generation (moves with every change of the sums) */
    uint64_t applied;       /* equipment layers set */
    uint64_t refused;       /* sets refused (KILN_MODATTR_ENTITIES entities hold values already) */
    char detail[160];       /* why on is 0 ("" when on) */
} KilnModAttrEquipStatus;

typedef struct KilnCombatModAttrApi {
    KilnServiceHeader header; /* { sizeof(KilnCombatModAttrApi), KILN_COMBAT_MODATTR_VERSION } */
    /* tick. Defines (or, for the same root id, redefines: default, clamp and flags change; values stay) a mod attribute;
     * *out_index its index. INVALID_ARGUMENT: a bad def (an id 0, ids not distinct, min > max, NaN); an id another mod
     * attribute already uses for another slot (out_index then names that attribute). BUFFER_TOO_SMALL: KILN_MODATTR_MAX
     * attributes already. The first definition attaches the natives (status.attached). */
    KilnResult(KILN_CALL* define)(KilnOwner owner, const KilnModAttrDef* def, uint32_t* out_index);
    /* any thread. The value of `id` (a root: the effective value; a slot id: that slot) for `entity` (no value of its
     * own: the default). NOT_FOUND: no mod attribute has this id. */
    KilnResult(KILN_CALL* get)(KilnEntity entity, uint32_t id, float* out);
    /* any thread. Every value of attribute `index` for `entity`. NOT_FOUND: no attribute at index. */
    KilnResult(KILN_CALL* slots)(KilnEntity entity, uint32_t index, KilnModAttrValue* out);
    /* tick. A one-off change of `id` (a root: Adder) for `entity`: value op= operand (op: 0 add, 1 subtract, 2 multiply,
     * 3 divide, 4 set). *out (may be NULL) the slot's value after. NOT_FOUND: unknown id; BUFFER_TOO_SMALL: no room
     * for another entity; INVALID_ARGUMENT: a bad op, a NaN, a division by 0. */
    KilnResult(KILN_CALL* change)(KilnOwner owner, KilnEntity entity, uint32_t id, uint32_t op, float operand, float* out);
    /* tick. The formula's value of attribute `index` for `entity` (KILN_MODATTR_FORMULA attributes only: else
     * INVALID_ARGUMENT). */
    KilnResult(KILN_CALL* set_effective)(KilnEntity entity, uint32_t index, float value);
    /* tick. The effective values that changed since the last call, at most `capacity` (the rest stay for the next
     * call); returns how many it wrote. out may be NULL with capacity 0: returns how many are waiting. */
    uint32_t(KILN_CALL* changes)(KilnModAttrChange* out, uint32_t capacity);
    /* any thread. The entities holding values of their own, at most `capacity`; returns how many there are. */
    uint32_t(KILN_CALL* entities)(KilnEntity* out, uint32_t capacity);
    /* tick. Drops `entity`'s values (it left, or a mod resets it); the next read is the default. */
    KilnResult(KILN_CALL* clear)(KilnEntity entity);
    /* any thread. */
    KilnResult(KILN_CALL* status)(KilnModAttrStatus* out);
    /* ---- appended in 0.2.0-dev.32.37 (lane modattr-equip): item bonuses applied from equipment; check header.size ---- */
    /* tick. owner's bonus `attribute` on `item` becomes `value` (0 removes it). The attribute need not be defined yet (a
     * bonus of an id no mod attribute has grants nothing until one does). INVALID_ARGUMENT: owner 0, item or attribute 0,
     * a value that is no finite number; BUFFER_TOO_SMALL: the table holds 1,048,576 bonuses already. */
    KilnResult(KILN_CALL* item_bonus)(KilnOwner owner, uint32_t item, uint32_t attribute, double value);
    /* tick. Every bonus of owner goes (its mod unloads). */
    KilnResult(KILN_CALL* item_bonus_clear)(KilnOwner owner);
    /* any thread. The bonuses as applied (summed over owners) of `item`, or of every item for item 0, at most capacity
     * into out (may be NULL); returns how many there are. *out_generation (may be NULL) the table's generation. On the
     * tick thread the latest; elsewhere as of the last step. */
    uint32_t(KILN_CALL* item_bonuses)(uint32_t item, KilnModAttrItemBonus* out, uint32_t capacity, uint64_t* out_generation);
    /* any thread. What the applier last set for `entity`. NOT_FOUND: it has not looked at that entity in this world. */
    KilnResult(KILN_CALL* equipped)(KilnEntity entity, KilnModAttrEquipped* out);
    /* any thread. */
    KilnResult(KILN_CALL* equip_status)(KilnModAttrEquipStatus* out);
} KilnCombatModAttrApi;

#ifdef __cplusplus
static_assert(sizeof(KilnModAttrDef) == 36, "KilnModAttrDef layout (managed mirror: Kiln.Combat/ModAttributeNative.cs)");
static_assert(sizeof(KilnModAttrValue) == 28, "KilnModAttrValue layout (managed mirror)");
static_assert(sizeof(KilnModAttrChange) == 16, "KilnModAttrChange layout (managed mirror)");
static_assert(sizeof(KilnModAttrStatus) == 208, "KilnModAttrStatus layout (managed mirror)");
static_assert(sizeof(KilnModAttrItemBonus) == 16, "KilnModAttrItemBonus layout (managed mirror)");
static_assert(sizeof(KilnModAttrEquipped) == 64, "KilnModAttrEquipped layout (managed mirror)");
static_assert(sizeof(KilnModAttrEquipStatus) == 200, "KilnModAttrEquipStatus layout (managed mirror)");
static_assert(offsetof(KilnCombatModAttrApi, status) == 72 && offsetof(KilnCombatModAttrApi, item_bonus) == 80 &&
                  offsetof(KilnCombatModAttrApi, equip_status) == 112 && sizeof(KilnCombatModAttrApi) == 120,
              "kiln.combat.modattr v1 table: the 0.2.0-dev.32.37 appends after status");
}
#endif

#endif /* KILN_COMBAT_MODATTR_H */
