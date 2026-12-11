/* SPDX-License-Identifier: MIT
 * kiln.combat.damage v1 (Kiln 0.2.0-dev.32.9, kiln#174): the end of the game's damage computation. Published by
 * kiln-combat.dll. Managed face: Kiln.Combat's Combat.OnDamageCalculated. Usage: docs/kiln/services/combat.md
 * ("Damage calculation"); evidence: docs/re/combat.md ("Damage computation").
 *
 * Every hit the game computes goes through the Impact native applyDamage: weapon swings, projectiles, explosions,
 * creature attacks and the ticks of zone spells (Blizzard's zone computes many calls; the conclusion selects its ticks). Inside it the game
 * builds the hit as 13 per-type values (KILN_DAMAGE_TYPES, DamageSetup's order: Cut Pierce Blunt Fire Ice Fog Lightning
 * Healing Poison Wood Stone Metal Explosion):
 *   raw         the call's Damage config, absolute (weapon/spell power x its type distribution);
 *   base        raw x stat_scale x weapon_scale x attack_mod (types 0-6 and 8; healing x attack_mod; wood..explosion
 *               unscaled): the part a critical hit multiplies;
 *   hit         base + every percent bonus, each added as (f - 1) x base: DamageMod (players), Melee/Ranged/Magic
 *               DamageMod and their per-type parts, ToolDamageMod_*, DamageModSkillShot, DamageModAgainst_*;
 *   pre_target  hit + (crit_factor - 1) x base when the crit roll landed, + the backstab/sneak/merciless increment;
 *   susceptible pre_target x the target's DamageSusceptibility (Physical or Magical, and the type's own);
 *   final       susceptible after the target's armour (Armor_*_Mod, then ArmorPoints_* per type, not below 0).
 * The health change is round_half_away(|healing| - sum of the other twelve): negative for damage.
 *
 * While a dispatcher or HURT/HEAL/DAMAGED event subscriber is present, the six mid links read those parts in every applyDamage call, and the dispatcher runs once
 * for each hit that LANDS: in impact_hit_conclusion, before the game applies the step's pending hits (and before kiln.combat
 * holds them for EntityHurtEvent), for the hit the conclusion will apply of each merge group (root target and impact: the
 * one with the largest abs(healthChange), the first of equals), never for a repeat the game skips (ignoreConsecutiveHits
 * set and the impact already hit that target: a zone spell calls applyDamage several times a step on each target in it,
 * and only its ticks land). It reads the parts and may change `amount` (the health change the hit applies) and `crit`
 * (the hit's Crit flag, HitEvent flag 8: the client's critical number); kiln.combat writes them into every pending hit of
 * the group, so EntityHurtEvent, EntityDamagedEvent and the target's health follow. Nothing changed: the game's own
 * result, byte for byte. Not seen here: Kiln's own hits (kiln.combat damage(): true damage, no applyDamage), fall,
 * drowning and regeneration (no hit), calls that stop before computing (PvP off) and hits whose parts were not read
 * (counted as unmatched: a hit another engine function made). A hit the target blocked comes with BLOCKED and amount 0
 * (the game's block); a target the game makes immune (IMMUNE) takes 0 whatever `amount` says.
 * Since 0.2.0-dev.32.37 the dispatcher also gets the hit's direct `source` (the pending record's) and the items that
 * source was made with (`weapon`, `ammunition`: its ImpactItemConfig, recorded by kiln.spawn when the game created it).
 *
 * Threads: the dispatcher runs on the thread that runs the game's impact_hit_conclusion (a worker of the server world's
 * step), inside the simulation step: it must not block or call tick-only functions. set_dispatcher on the tick thread
 * (it installs six kiln.hooks mid links inside applyDamage the first time a dispatcher is set; nothing is hooked
 * before (HURT/HEAL/DAMAGED subscribers also enable native-only capture for event_parts); it needs kiln.combat's conclusion hook, sigdb combat.hits); status on any thread. Server worlds: a dedicated
 * server, or a client that hosts its own game (its server world runs applyDamage and the conclusion; a joined client
 * runs neither).
 *
 * Per build (sigdb feature combat.damage_calc, sigdb/symbols/server.d/combat-damage.json): the function, the four frame-read sites, two allocation handoffs, the frame slots and the registers they read. Off with its reason when any of them does not resolve. The table
 * only grows at the end; check header.size before using a member added later. */
#ifndef KILN_COMBAT_DAMAGE_H
#define KILN_COMBAT_DAMAGE_H
#include "../kiln_api.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_COMBAT_DAMAGE_SERVICE "kiln.combat.damage"
#define KILN_COMBAT_DAMAGE_VERSION 1u
#define KILN_DAMAGE_TYPES 13u

/* KilnDamageHit.flags */
#define KILN_DAMAGE_HIT_HEALING 0x1u         /* a healing hit (its Damage config has Healing): amount is positive */
#define KILN_DAMAGE_HIT_IMMUNE 0x2u          /* the game makes the target immune: it takes 0 whatever amount says */
#define KILN_DAMAGE_HIT_PLAYER_ATTACKER 0x4u /* the root attacker is a player (the build's player entity range, from sigdb) */
#define KILN_DAMAGE_HIT_RAW 0x8u             /* raw and attack_mod were read (else 0 and 1) */
#define KILN_DAMAGE_HIT_TARGET 0x10u         /* pre_target was read (else a copy of hit) */
#define KILN_DAMAGE_HIT_BLOCKED 0x20u        /* the target blocked the hit (HitEvent flag 1): the game's amount is 0 */
#define KILN_DAMAGE_HIT_BACKSTAB 0x40u       /* a backstab (HitEventFlags WasBackstab): pre_target holds DamageModBackstab's increment */
#define KILN_DAMAGE_HIT_VISCERAL 0x80u       /* a visceral attack (WasVisceral): pre_target holds DamageModSneak's or _Merciless' increment */

typedef struct KilnDamageHit {
    uint32_t size;               /* sizeof(KilnDamageHit) */
    uint32_t flags;              /* KILN_DAMAGE_HIT_* */
    KilnEntity attacker;         /* the hit's root source: the player behind a swing, a projectile or a zone tick */
    KilnEntity target;           /* the entity hit */
    uint32_t impact_id;          /* the impact instance (one swing, projectile or zone): the same id as the hit's record */
    uint32_t program_id;         /* the calling Impact program (FNV-1a-32 of its GUID) */
    uint32_t attack_category;    /* the game's AttackCategoryMask after its own adjustments: bit n = keen::impact::AttackCategory n
                                    (Melee 0, Ranged 1, Magic 2, AoE 5 on 26430253 / 27054986) */
    uint32_t reserved0;
    float raw[KILN_DAMAGE_TYPES];
    float base[KILN_DAMAGE_TYPES];
    float hit[KILN_DAMAGE_TYPES];
    float pre_target[KILN_DAMAGE_TYPES];
    float susceptible[KILN_DAMAGE_TYPES];
    float final_value[KILN_DAMAGE_TYPES];
    float stat_scale;            /* 1 + the damageScaleAttribute's points x the balancing table's damage per point (1 without) */
    float weapon_scale;          /* the attacker's float attribute the hit's weapon category names (1 without) */
    float attack_mod;            /* the call's AttackMod (1 when it is not connected or not read): a melee combo's factor
                                    (a hammer's x1 / x1.3 / x2), and what Abilities.OnDamage set */
    float crit_chance;           /* what the game compared its roll with: CritChance + the category and soaked adders */
    float crit_factor;           /* CritDamageMod (+ CritDamageMod_Vs_Soaked on a soaked target): a crit adds
                                    (crit_factor - 1) x base */
    int32_t raw_amount;          /* the game's rounded health change of raw, */
    int32_t hit_amount;          /* of hit (the ordinary hit before crit and target), */
    int32_t game_amount;         /* what the hit applies without a change: final's sum, or 0 when blocked or immune, or the
                                    target's health for a visceral kill (the pending hit's healthChange) */
    int32_t amount;              /* in/out: the health change the hit applies (starts at game_amount; negative = damage) */
    uint8_t game_crit;           /* the game's crit flag: the roll landed and changed a type the target does not negate */
    uint8_t crit;                /* in/out: the hit's Crit flag (starts at game_crit) */
    uint8_t reserved1[2];
    /* ---- appended since 0.2.0-dev.32.37 (size >= 400): the item the hit came from ---- */
    KilnEntity source;           /* the pending hit's direct source: a swing's impact, a projectile, an explosion, a zone; 0
                                    when the record has none */
    uint32_t weapon;             /* ItemId the source entity was made with (keen::ecs::ImpactItemConfig.usedItem, through
                                    kiln.spawn's owner_items): the weapon of a swing, the bow of an arrow, the staff of a
                                    spell, a wand, a thrown item, a perk's carrier. 0 = unknown (a creature's attack, a
                                    trap, Kiln's RunImpact without items, an entity kiln.spawn has no record of) */
    uint32_t ammunition;         /* its ammunition (ImpactItemConfig.ammunitionItem): the arrow, the spell; 0 = none or
                                    unknown */
    uint32_t reserved2;
} KilnDamageHit;

/* The dispatcher. `hit` lives on the game's stack for the call only. */
typedef void(KILN_CALL* KilnDamageFn)(KilnDamageHit* hit, void* user);

typedef struct KilnDamageStatus {
    uint32_t size;               /* in: sizeof(KilnDamageStatus) */
    uint32_t available;          /* 1: combat.damage_calc resolved on this build and the conclusion hook is in */
    uint32_t installed;          /* 1: the mid links are in */
    uint32_t dispatcher;         /* 1: a dispatcher is set */
    uint64_t computed;           /* applyDamage calls whose parts were read while calculation or event capture was active */
    uint64_t dispatched;         /* hits that landed and went to the dispatcher */
    uint64_t repeats;            /* pending hits the game skips as repeats (not dispatched) */
    uint64_t unmatched;          /* landing hits with no parts read (another engine function made them; not dispatched) */
    uint64_t amount_changed;     /* hits whose amount the dispatcher changed */
    uint64_t crit_changed;       /* hits whose Crit flag it changed */
    uint64_t partial;            /* hits dispatched without the raw or the pre-target stage (flags tell) */
    uint64_t faults;             /* dispatcher calls that faulted (the game's result stood) */
    uint64_t slow;               /* dispatcher calls over 0.2 ms */
    char detail[168];            /* why available or installed is 0 ("" when both are 1), NUL-terminated */
} KilnDamageStatus;

typedef struct KilnCombatDamageApi {
    KilnServiceHeader header; /* { sizeof(KilnCombatDamageApi), KILN_COMBAT_DAMAGE_VERSION } */
    /* Sets the one dispatcher (fn NULL: none; hits are untouched from the next step on). Tick thread. The first non-NULL
     * fn installs the mid links (checked: no thread of the game inside the bytes they replace); they stay for the
     * process and do nothing without a dispatcher. UNAVAILABLE: combat.damage_calc did not resolve, the conclusion
     * hook is not in, or a link could not be installed (status.detail says which); WRONG_THREAD: not the tick thread.
     * `fn`/`user` must stay valid until a call in flight returns after it was replaced. */
    KilnResult(KILN_CALL* set_dispatcher)(KilnDamageFn fn, void* user);
    /* What the service is doing now: whether it is available and installed, its counters and why not. Any thread. */
    KilnResult(KILN_CALL* status)(KilnDamageStatus* out);
    /* Original post-armour type weights for a held or damaged combat event id, available only during the listener call. Tick
     * thread. Copies KILN_DAMAGE_TYPES floats; NOT_FOUND when no applyDamage parts exist (e.g. Kiln true damage). Callers scale
     * them to the event's current amount; no field or stride of the existing kiln.combat event ABI changes. */
    KilnResult(KILN_CALL* event_parts)(uint64_t event_id, float* out, uint32_t count);
} KilnCombatDamageApi;

#ifdef __cplusplus
static_assert(sizeof(KilnDamageHit) == 400 && offsetof(KilnDamageHit, source) == 384,
              "KilnDamageHit layout (managed mirror: Kiln.Combat/DamageNative.cs)");
static_assert(sizeof(KilnDamageStatus) == 256, "KilnDamageStatus layout (managed mirror: Kiln.Combat/DamageNative.cs)");
}
#endif

#endif /* KILN_COMBAT_DAMAGE_H */
