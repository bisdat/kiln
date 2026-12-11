/* SPDX-License-Identifier: MIT
 * kiln.attributes v1 (since 0.2.0-dev.32.37): any of the game's attributes of any entity, read by id through the game's own
 * attribute registry (its AttrFind: id -> group root and slot). All 307 attributes of the game's
 * keen::AttributeContainerResource, not only the five pairs kiln.combat writes. Registered by kiln-combat.dll, which reads
 * the attribute resource; usage and the catalog of ids: docs/kiln/services/attributes.md (Kiln.Api's GameAttributes).
 *
 * A value read here is the effective one: the game re-runs a group's formulas after every change, so the slot a formula
 * writes (CritChance = Clamp(Base * Multiplier + Adder, 0, Max)) already holds gear, skills, buffs and the Flame level.
 *
 * Threads: the server world's thread with no sim step running (Pre or Post), also on a host. status() any thread. A joined
 * client has no server world: KILN_ERR_UNAVAILABLE (the game keeps attribute components on the server; a client sees only
 * the Attributes screen's copy, keen::ecs::NetworkPlayerAttributes, through kiln.playerstate's attributes_bytes). */
#ifndef KILN_ATTRIBUTES_H
#define KILN_ATTRIBUTES_H
#include "../kiln_api.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_ATTRIBUTES_SERVICE "kiln.attributes"
#define KILN_ATTRIBUTES_VERSION 1u

/* KilnAttributeRead.type: the group's value type (BaseAttributeResource.type) */
enum {
    KILN_ATTRIBUTE_SINT32 = 0,
    KILN_ATTRIBUTE_UINT32 = 1,
    KILN_ATTRIBUTE_FLOAT32 = 2,
    KILN_ATTRIBUTE_UNKNOWN_TYPE = 0xFF, /* a type hash Kiln does not know: `value` is the bits as a signed integer */
};

typedef struct KilnAttributeRead {
    uint32_t size;      /* set to sizeof(KilnAttributeRead) before calling */
    uint32_t id;        /* the attribute asked for */
    uint32_t root;      /* its group's root id (the component's rootId); 0 in read_many: not read */
    uint16_t slot;      /* its slot in the group's component */
    uint8_t type;       /* KILN_ATTRIBUTE_* */
    uint8_t reserved;
    uint32_t bits;      /* the slot's four bytes as the game holds them */
    uint32_t component; /* FNV-1a-32 of the component's type name (keen::ecs::<root>) */
    double value;       /* `bits` as a number: signed, unsigned or float by `type` */
} KilnAttributeRead;

typedef struct KilnAttributesStatus {
    uint32_t size;       /* set to sizeof(KilnAttributesStatus) before calling */
    uint8_t ready;       /* 1: the groups were read from the game's resource and the registry answers */
    uint8_t reserved[3];
    uint32_t groups;     /* attribute groups read */
    uint32_t attributes; /* attributes in them */
    char detail[160];    /* why not ready (empty when ready) */
} KilnAttributesStatus;

typedef struct KilnAttributesApi {
    KilnServiceHeader header;
    /* Any thread. */
    KilnResult(KILN_CALL* status)(KilnAttributesStatus* out);
    /* One attribute of `entity`. The id's group and slot come from an index built once from the resource and checked
     * against the game's registry (an id it lacks asks AttrFind); the entity's component is looked up now, by id, so a
     * despawned entity is KILN_ERR_NOT_FOUND and an id the game reused reads its new entity. No allocation.
     * KILN_ERR_INVALID_ARGUMENT: a bad `out`, or an id the game's registry does not know.
     * KILN_ERR_NOT_FOUND: the entity does not carry the attribute's group (a creature without mana, players and the four
     * groups the player template lacks: ThreatBonus, Durability, Fuel, ManaRechargeMod), or no such entity.
     * KILN_ERR_UNAVAILABLE: no server world (a joined client), or attributes are off on this build (status). */
    KilnResult(KILN_CALL* read)(KilnEntity entity, uint32_t id, KilnAttributeRead* out);
    /* Several attributes of one entity in one call: out[i] for ids[i] (each out[i].size set by the caller). An attribute
     * that could not be read keeps root 0. `found` (optional): how many were read. The results of read() otherwise; one bad
     * id does not stop the others. Each group's component is looked up once per call. */
    KilnResult(KILN_CALL* read_many)(KilnEntity entity, const uint32_t* ids, uint32_t count, KilnAttributeRead* out, uint32_t* found);
} KilnAttributesApi;

#ifdef __cplusplus
}
#endif
#endif
