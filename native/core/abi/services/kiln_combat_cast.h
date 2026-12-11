/* SPDX-License-Identifier: MIT
 * kiln.combat.cast v1 (Kiln 0.2.0-dev.32.37): the phases of a ranged cast (start, ready), the release of a sequence's
 * SpawnImpact events and the refund of a refused release's costs. Published by kiln-combat.dll. Managed face:
 * Kiln.Abilities' SpellEvents (OnCastStart, OnCastReady, OnCast). Usage: docs/kiln/modding/spell-events.md and
 * docs/kiln/services/combat.md ("Spell cast phases"); evidence: docs/re/abilities.md (section 16) and the sigdb fragment
 * sigdb/symbols/server.d/combat-cast.json.
 *
 * Phases. A player's staff, wand or bow runs one state machine per step (server_player_ranged_weapon: Holster 0, Aim 1,
 * AimAndCharge 2, Fire 3, FireEaseOut 4). All its branches meet where the new state is compared with the old one; a link
 * there sees every change before the game stores it:
 *   START: into AimAndCharge from any other state (the charge begins; on its first step the game starts the cast's
 *          sequence). `charge_ns` and `fire_ns` may be changed: Kiln writes them into the new parameters and into the
 *          state machine's latched copy, so the charge uses them. CANCEL goes where the game goes when it refuses the
 *          input (the cast cannot be paid for): Aim while the player aims, else Holster (from Aim or Holster that is
 *          where it was; after a cast, Fire or FireEaseOut end as with the button let go): no sequence, no cost. The
 *          game asks again next step while the input is held.
 *   READY: AimAndCharge -> Fire (charged; the release follows in the cast's sequence). CANCEL keeps AimAndCharge for
 *          this step (still charged, asked again next step; letting go of the button still leaves the charge, that
 *          change is not dispatched); ABORT goes where a refused start goes (Aim, or Holster when the player no longer
 *          aims): the sequence ends at its next keep-alive gate, nothing spent.
 * Kiln never holds a state the game wants to leave other than these two: AimAndCharge -> Aim/Holster (the button let go,
 * the weapon put away or swapped) and every other change go through untouched, so a handler cannot keep a staff stuck.
 * Only the weapon types in the dispatcher's mask are dispatched (bit 1 << WeaponType: Bow 0, Staff 1, Wand 2).
 *
 * Releases. The game's actor sequence spawner (items/ActorSpawnUpdate) rolls each SpawnImpact event's count when its
 * time comes (a channel's tick, a chain spell's start, an NPC's attack). A link after that roll hands it to the release
 * dispatcher, which may set `count` (0: nothing is spawned) and `refund`. SpawnEntityEvent releases are Combat.OnRelease's
 * (kiln.combat.release), not this service's.
 *
 * Refunds (sigdb feature combat.cast_refund). A refused release (count 0 from a game count above 0) with `refund` 1, here
 * or in kiln.combat.release, waives the shooter's PayUsageCost payments of the same step: a before link on the payer
 * (gameFunctions combat.costPay) cancels each payment of that Actor until the next Pre, so no mana, stamina, fuel or
 * consumed charge goes, as if the release had never come. actor_pay_usage_cost runs after actor_spawn_entity in every
 * step (both touch the Actor: the scheduler orders them by registration), and most casts pay at the moment of their
 * release; a payment at another moment (a channel's later ticks, a cost before the release) is paid. The link goes in with
 * the first release dispatcher of either service and costs one atomic load per payment while nothing is waived.
 *
 * Threads and side: both dispatchers run synchronously on the game's worker thread that runs the program, inside the
 * world's step (several workers at once: one player's state machine or sequence on each): they must not block or call
 * tick-only functions. Only the server world's calls are dispatched (a dedicated server, or the host of a local game); a
 * host's client world and prediction storage, and a joined client, run the game's own decision: the casting client
 * predicted the start and is brought back by the server's replicated state (NetworkRangedWeapon, NetworkActor), as when
 * the server refuses a cast its client thought it could pay for. set_* on the tick thread (the first non-NULL
 * dispatcher installs that feature's mid link, checked; it stays for the process and does nothing without a
 * dispatcher: one atomic load); status on any thread.
 *
 * Per build (sigdb features combat.cast, combat.cast_release and combat.cast_refund): the sites, the spawner's frame
 * slots (the Actor, the program iterator), the payer and its Actor slot; kiln.types: keen::ecs::RangedWeapon, keen::ranged_weapon::StateMachine / WeaponParameters / Input,
 * keen::ItemInstanceInfo.itemId, the Actor's trigger context and keen::actor::SpawnImpact's impact reference. Off with
 * its reason when any of them is missing. The tables only grow at the end; check header.size before using a member
 * added later. */
#ifndef KILN_COMBAT_CAST_H
#define KILN_COMBAT_CAST_H
#include "../kiln_api.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_COMBAT_CAST_SERVICE "kiln.combat.cast"
#define KILN_COMBAT_CAST_VERSION 1u

/* KilnCastPhase.phase */
#define KILN_CAST_START 1u
#define KILN_CAST_READY 2u

/* KilnCastPhase.decision (out) */
#define KILN_CAST_GO 0u     /* the game's change stands */
#define KILN_CAST_CANCEL 1u /* START: the refused state (Aim or Holster); READY: AimAndCharge stays for this step */
#define KILN_CAST_ABORT 2u  /* READY only: the refused state (Aim or Holster) instead of Fire */

/* KilnCastPhase.input (the state machine's input this step) */
#define KILN_CAST_INPUT_AIM 0x1u
#define KILN_CAST_INPUT_CHARGE 0x2u
#define KILN_CAST_INPUT_FIRE 0x4u
#define KILN_CAST_INPUT_SPECIAL 0x8u

/* dispatcher masks: 1u << keen::ranged_weapon::WeaponType */
#define KILN_CAST_WEAPON_BOW 0x1u
#define KILN_CAST_WEAPON_STAFF 0x2u
#define KILN_CAST_WEAPON_WAND 0x4u

typedef struct KilnCastPhase {
    uint32_t size;          /* sizeof(KilnCastPhase) */
    uint32_t phase;         /* KILN_CAST_START or KILN_CAST_READY */
    KilnEntity caster;      /* the player whose weapon changes state */
    uint32_t weapon;        /* RangedWeapon.triggerWeaponInstance's item id (the staff, wand or bow; 0 none) */
    uint32_t ammo;          /* RangedWeapon.triggerAmmunitionInstance's item id (the staff's spell, the arrow; 0 none) */
    uint8_t weapon_type;    /* keen::ranged_weapon::WeaponType of the new parameters: Bow 0, Staff 1, Wand 2 */
    uint8_t old_state;      /* keen::ranged_weapon::State before */
    uint8_t new_state;      /* the state the game decided */
    uint8_t channeling;     /* the new parameters' isChanneling */
    uint8_t input;          /* KILN_CAST_INPUT_* */
    uint8_t reserved0[3];
    uint32_t decision;      /* out: KILN_CAST_GO (the start), KILN_CAST_CANCEL, KILN_CAST_ABORT */
    int64_t now;            /* the program's time (ECS nanoseconds) */
    int64_t state_start;    /* when the old state began (ECS nanoseconds) */
    int64_t charge_ns;      /* START: in/out, the charge duration the cast will use; READY: the latched one (read only) */
    int64_t fire_ns;        /* START: in/out, the fire duration; READY: read only */
} KilnCastPhase;

/* KilnCastRelease.flags (read only) */
#define KILN_CAST_RELEASE_INDEX_KNOWN 0x1u /* event_index was found in the playing sub-sequence */
#define KILN_CAST_RELEASE_TARGETING 0x2u   /* the event's useTargetingPosition */

typedef struct KilnCastRelease {
    uint32_t size;          /* sizeof(KilnCastRelease) */
    uint32_t flags;         /* KILN_CAST_RELEASE_* */
    KilnEntity shooter;     /* the actor whose sequence fires */
    uint32_t weapon;        /* the trigger's usedItem id (the staff; 0 none) */
    uint32_t ammo;          /* the trigger's usedAmmunition id (the spell; 0 none) */
    uint32_t sequence;      /* the playing action sequence: FNV-1a of its ActorSequenceResource GUID */
    int32_t event_index;    /* the event among the playing sub-sequence's SpawnImpact events (0-based); -1 unknown */
    int32_t game_count;     /* the count the game rolled */
    int32_t count;          /* in/out: how many it spawns (starts at game_count; 0..255) */
    uint8_t spawn_transform; /* keen::actor::SpawnEntityTransform (Spawner 0, Cursor 1, Crosshair 2, ...) */
    uint8_t refund;         /* in/out: 1 = when the count ends at 0 (from a game_count above 0), the shooter's PayUsageCost
                               payments of this step are skipped (see Refunds); 0 (the start) = they are paid */
    uint8_t reserved0[2];
    uint8_t program[16];    /* the event's impact program GUID (as stored: .NET byte order) */
} KilnCastRelease;

/* The dispatchers. The records live on the game's stack for the call only. */
typedef void(KILN_CALL* KilnCastPhaseFn)(KilnCastPhase* phase, void* user);
typedef void(KILN_CALL* KilnCastReleaseFn)(KilnCastRelease* release, void* user);

typedef struct KilnCastStatus {
    uint32_t size;          /* in: sizeof(KilnCastStatus) */
    uint32_t phases_available;   /* 1: combat.cast resolved (the state machine's join, the reflection) */
    uint32_t phases_installed;   /* 1: its link is in */
    uint32_t release_available;  /* 1: combat.cast_release resolved (the SpawnImpact count, the frame slots) */
    uint32_t release_installed;
    uint32_t refunds_available;  /* 1: combat.cast_refund resolved (the payer, its Actor slot) */
    uint32_t refunds_installed;  /* 1: the payment link is in */
    uint32_t reserved;
    uint64_t phases;        /* START/READY changes dispatched */
    uint64_t canceled;      /* of them canceled or aborted */
    uint64_t releases;      /* SpawnImpact releases dispatched */
    uint64_t releases_changed;
    uint64_t other_world;   /* changes seen outside the server world: left alone */
    uint64_t faults;        /* dispatcher calls or reads that faulted (the game's decision stood) */
    uint64_t slow;          /* dispatcher calls over 0.2 ms */
    uint64_t refunds;       /* refused releases whose shooter's payments of the step were waived (both services) */
    uint64_t payments_skipped; /* PayUsageCost payments the payment link skipped */
    uint64_t refunds_lost;  /* waivers past the step's table (kWaivers distinct shooters): those were paid */
    char detail[168];       /* why something is 0 ("" when all is on), NUL-terminated */
} KilnCastStatus;

typedef struct KilnCombatCastApi {
    KilnServiceHeader header; /* { sizeof(KilnCombatCastApi), KILN_COMBAT_CAST_VERSION } */
    /* The one phase dispatcher (fn NULL: none) and the weapon types it gets (KILN_CAST_WEAPON_*). Tick thread. The first
     * non-NULL fn installs the state machine's link (checked). UNAVAILABLE: combat.cast did not resolve or the link could
     * not go in (status.detail); WRONG_THREAD: not the tick thread. fn/user stay valid until a call in flight returns. */
    KilnResult(KILN_CALL* set_phase_dispatcher)(KilnCastPhaseFn fn, void* user, uint32_t weapon_mask);
    /* The one SpawnImpact release dispatcher (fn NULL: none). As above, combat.cast_release. The first non-NULL fn (here or
     * kiln.combat.release's set_dispatcher) also installs the refunds' payment link when combat.cast_refund resolved. */
    KilnResult(KILN_CALL* set_release_dispatcher)(KilnCastReleaseFn fn, void* user);
    /* What the service is doing now. Any thread. */
    KilnResult(KILN_CALL* status)(KilnCastStatus* out);
} KilnCombatCastApi;

#ifdef __cplusplus
static_assert(sizeof(KilnCastPhase) == 64, "KilnCastPhase layout (managed mirror: Kiln.Abilities/SpellsNative.cs)");
static_assert(sizeof(KilnCastRelease) == 56, "KilnCastRelease layout (managed mirror: Kiln.Abilities/SpellsNative.cs)");
static_assert(sizeof(KilnCastStatus) == 280, "KilnCastStatus layout (managed mirror: Kiln.Abilities/SpellsNative.cs)");
}
#endif

#endif /* KILN_COMBAT_CAST_H */
