/* SPDX-License-Identifier: MIT
 * kiln.combat.release v1 (Kiln 0.2.0-dev.32.37): the projectile count and spread of a shot. Published by
 * kiln-combat.dll. Managed face: Kiln.Combat's Combat.OnRelease. Usage: docs/kiln/services/combat.md ("Releases:
 * projectile count and spread"); evidence: docs/re/abilities.md (actor_spawn_entity) and the sigdb fragment
 * sigdb/symbols/server.d/combat-release.json.
 *
 * A shot is a SpawnEntityEvent of the shooter's action sequence (a bow's arrow, a wand's bolt, a staff's spell, a thrown
 * item): the arrow item's Attack_Player_Ranged_Bow_Shoot fires its own projectile at 0.4 s and, with the Multi Shot
 * skills, up to three more events at 0.433 to 0.55 s. When an event's time comes, the game's actor sequence spawner
 * (items/ActorSpawnUpdate) checks it (required and forbidden skill, its chance), rolls its count (minSpawnCount to
 * maxSpawnCount, 1 for every vanilla projectile) and spawns that many entities through spawn/ActorSpawnEntity, each with
 * the event's own random orientation (the Multi Shot events' +-2 degrees of yaw).
 *
 * The dispatcher runs once per event that passed those checks, after the roll, with the count the game rolled
 * (`game_count`). It may set `count` (0: the event spawns nothing; above game_count: that many more), `spread` (the yaw
 * step in degrees between the extra projectiles), `consume` (whether the extra projectiles spend the used item as the
 * game's own do), `direction` and `speed_scale` (where every projectile of the event launches and how fast) and `refund`
 * (with count 0: the shooter's costs of this step are not paid). Kiln changes the count the loop runs; the first game_count spawns are the game's own, untouched; each
 * extra one turns about its own up axis (the axis the game's yaw jitter uses) by +1, -1, +2, -2, ... times spread
 * (degrees), so the game's projectile keeps the aim and the extras fan out on both sides, each with the game's own
 * jitter too, and has its consume flag cleared unless `consume` is 1. With `consume` each extra takes one of the used
 * item through the game's own removal, as the game's projectiles do; when none is left the game refuses that spawn, so
 * no extra fires free past the last arrow. Extra projectiles are entities like the game's own (the same template, items
 * and damage): they replicate to every client, vanilla clients included.
 * Direction and speed (since 0.2.0-dev.32.37, SpellEvents). Each spawn's parameters carry the spawn rotation (a
 * quaternion x, y, z, w; local +z is forward, +y up) and the launch velocity in the spawn's own frame (the item's
 * placedEntityLocalSpawnVelocity, or the event's spawnVelocity): spawn/ActorSpawnEntity turns the velocity by the rotation
 * (v' = q v q*). A non-zero `direction` gives every spawn of the event (the game's and the extras) the rotation that
 * points local forward along it with no roll (local up as near the world's +y as the direction allows; straight up or down
 * keeps the game's heading); the extras then fan out from it by `spread`. `speed_scale` multiplies the launch velocity
 * (1: the game's; 0: dropped where it spawns; below 0: backwards). Kiln writes them into the spawn's parameters, so the
 * projectile is the game's own entity with that rotation and velocity (it replicates as it is). A beam's direction is its
 * own ray every step (MoveColliderWithRay), and an entity spawned without a launch velocity (a zone, an explosion, a
 * summon) only turns.
 * Refund (since 0.2.0-dev.32.37). A sequence pays its costs with PayUsageCost events (mana, stamina, fuel, the consumed
 * charge of the used item), most at the same moment as the release they pay for. actor_pay_usage_cost runs after
 * actor_spawn_entity in every step (both touch the Actor: the scheduler orders them by registration), so with `refund` 1
 * and a count of 0 (from a game count above 0) Kiln skips the shooter's PayUsageCost payments of this same step, as if
 * the release had never come (kiln.combat.cast's payment link; status.refunds there). Payments at another moment (a
 * channel's later ticks) are paid.
 * Safety limits (what the game can represent, not a policy): count 0..KILN_RELEASE_MAX_COUNT, the range of the event's
 * own 8-bit count fields, the most the game's data can ever ask of this loop; each projectile is a new replicated entity
 * and the world's entity update queue holds 4096 creates per step (it drops the oldest past that). A spread that is not
 * a finite number counts as 0, and each extra's yaw is taken modulo 360 degrees (no step can turn a spawn's rotation
 * into an infinite or NaN one). A direction that is not finite or is shorter than 1e-6 is the game's; a speed_scale that
 * is not finite is 1, and a scaled velocity that would not be finite keeps the game's (no spawn gets a NaN or infinite
 * rotation or velocity: they replicate).
 *
 * Not seen: events whose skill or chance check failed (they never roll a count), SpawnImpact events (melee hits, area
 * effects) and the per-target spawn events of creature attacks; spawns made by Impact programs (a projectile's
 * explosion, a gem's shards).
 *
 * Threads and side: the dispatcher runs synchronously on the worker thread that runs the server world's actor sequence
 * spawner, inside the simulation step: it must not block or call tick-only functions. Only the server world's calls
 * (a dedicated server, or the host of a local game) are dispatched: a host's client world and prediction storage, and
 * a joined client, keep the game's count. set_dispatcher on the tick thread (it installs two kiln.hooks mid links
 * inside items/ActorSpawnUpdate the first time a dispatcher is set, checked: no game thread inside the bytes they
 * replace; nothing is hooked before, and with no dispatcher each link returns after one atomic load); status on any
 * thread.
 *
 * Per build (sigdb feature combat.release): the two sites, the frame's Actor slot, the spawn parameters' consume byte,
 * rotation and launch velocity; kiln.types: the Actor's trigger context (keen::ecs::Actor.currentAction,
 * keen::actor::ActionSequence.triggerContext, its usedItem, usedAmmunition and sequenceRuntimeId.sequenceId,
 * keen::ItemInstanceInfo.itemId), keen::actor::SpawnEntityEvent's templateReference, requiredSkill, chance, consume and
 * isProjectile, and
 * keen::BlobVariant<keen::SequenceEvent>'s size. Off with its reason when any of them is missing. The table only grows
 * at the end; check header.size before using a member added later. */
#ifndef KILN_COMBAT_RELEASE_H
#define KILN_COMBAT_RELEASE_H
#include "../kiln_api.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_COMBAT_RELEASE_SERVICE "kiln.combat.release"
#define KILN_COMBAT_RELEASE_VERSION 1u
#define KILN_RELEASE_MAX_COUNT 255    /* safety limit: the most projectiles one event spawns (its count fields are 8-bit) */
#define KILN_RELEASE_DEFAULT_SPREAD 5.0f /* degrees between extra projectiles when the dispatcher sets none */

/* KilnReleaseEvent.flags (from the event's data; read only) */
#define KILN_RELEASE_OWN_PROJECTILE 0x1u /* templateReference is empty: the event spawns the used item's own projectile
                                            (the ammunition's when there is one: an arrow, a spell; else the weapon's:
                                            a wand's bolt, a thrown item); else a fixed template (a skill's effect) */
#define KILN_RELEASE_EVENT_CONSUMES 0x2u /* the event's consume flag: each of the game's projectiles spends one of the
                                            used item (regular and special arrows; not eternal arrows, not Multi Shot
                                            Spread's free arrow) */
#define KILN_RELEASE_PROJECTILE 0x4u     /* the event's isProjectile flag (the game's weapon wear after a shot) */
#define KILN_RELEASE_INDEX_KNOWN 0x8u    /* event_index was found in the playing sub-sequence */

typedef struct KilnReleaseEvent {
    uint32_t size;          /* sizeof(KilnReleaseEvent) */
    uint32_t flags;         /* KILN_RELEASE_* */
    KilnEntity shooter;     /* the actor whose sequence fires: the player (or creature) */
    uint32_t weapon;        /* the used item's id (the trigger's usedItem: the held bow, wand, staff or thrown item; 0 none) */
    uint32_t ammo;          /* the ammunition's id (the trigger's usedAmmunition: the arrow, the spell; 0 none) */
    uint32_t sequence;      /* the playing action sequence: FNV-1a of its ActorSequenceResource GUID */
    uint32_t required_skill; /* the event's requiredSkill: FNV-1a of the skill node's GUID (Multi Shot 0xbd804792, Multi
                               Shot Spread 0xb66eb956, Multi Shot Trigger 0xb5331fa3); 0 = none (the shot's own event) */
    int32_t event_index;    /* the event among the playing sub-sequence's SpawnEntityEvents, in its order (0-based;
                               Kiln's registry's SpawnEntityEvent#k); -1 when not found (no INDEX_KNOWN) */
    int32_t game_count;     /* the count the game rolled */
    int32_t count;          /* in/out: the projectiles the event spawns (starts at game_count; kept in 0..MAX_COUNT) */
    float spread;           /* in/out: degrees of yaw between extra projectiles (starts at KILN_RELEASE_DEFAULT_SPREAD;
                               not finite: 0; each extra's turn is taken modulo 360) */
    float chance;           /* the event's chance (1: always; Multi Shot's 0.2); it already passed */
    uint8_t consume;        /* in/out: 1 = the extra projectiles spend the used item as the game's own do (only where the
                               event consumes; an extra with none left does not spawn); 0 (the start) = they are free */
    uint8_t refund;         /* in/out: 1 = when the count ends at 0 (from a game_count above 0), the shooter's
                               PayUsageCost payments of this step are skipped (mana, stamina, fuel, the consumed charge);
                               0 (the start) = they are paid, the game's rule for a cast stopped after its cost */
    uint8_t reserved[6];
    float direction[3];     /* in/out: the world direction every projectile of the event launches along (x, y, z; any
                               length); 0, 0, 0 (the start) = the game's aim. Not finite or shorter than 1e-6: the game's */
    float speed_scale;      /* in/out: the factor of every projectile's launch velocity: 1 (the start) = the game's; not
                               finite: 1 */
} KilnReleaseEvent;

/* The dispatcher. `release` lives on the game's stack for the call only. */
typedef void(KILN_CALL* KilnReleaseFn)(KilnReleaseEvent* release, void* user);

typedef struct KilnReleaseStatus {
    uint32_t size;          /* in: sizeof(KilnReleaseStatus) */
    uint32_t available;     /* 1: combat.release resolved on this build (sites, slots, reflection) */
    uint32_t installed;     /* 1: the mid links are in */
    uint32_t dispatcher;    /* 1: a dispatcher is set */
    uint64_t dispatched;    /* events that went to the dispatcher */
    uint64_t changed;       /* events whose count it changed */
    uint64_t extras;        /* extra projectiles turned (and freed unless consume) */
    uint64_t other_world;   /* events seen outside the server world (a host's client world or prediction): left alone */
    uint64_t faults;        /* dispatcher calls or reads that faulted (the game's count stood) */
    uint64_t slow;          /* dispatcher calls over 0.2 ms */
    uint64_t turned;        /* spawns given a handler's direction */
    uint64_t scaled;        /* spawns whose launch velocity a handler's speed_scale changed */
    char detail[168];       /* why available or installed is 0 ("" when both are 1), NUL-terminated */
} KilnReleaseStatus;

typedef struct KilnCombatReleaseApi {
    KilnServiceHeader header; /* { sizeof(KilnCombatReleaseApi), KILN_COMBAT_RELEASE_VERSION } */
    /* Sets the one dispatcher (fn NULL: none; events keep the game's count from the next one on). Tick thread. The first
     * non-NULL fn installs the mid links (checked); they stay for the process and do nothing without a dispatcher.
     * UNAVAILABLE: combat.release did not resolve, or a link could not be installed (status.detail says which);
     * WRONG_THREAD: not the tick thread. `fn`/`user` must stay valid until a call in flight returns after it was
     * replaced. */
    KilnResult(KILN_CALL* set_dispatcher)(KilnReleaseFn fn, void* user);
    /* What the service is doing now: whether it is available and installed, its counters and why not. Any thread. */
    KilnResult(KILN_CALL* status)(KilnReleaseStatus* out);
} KilnCombatReleaseApi;

#ifdef __cplusplus
static_assert(sizeof(KilnReleaseEvent) == 72 && offsetof(KilnReleaseEvent, direction) == 56,
              "KilnReleaseEvent layout (managed mirror: Kiln.Combat/ReleaseNative.cs)");
static_assert(sizeof(KilnReleaseStatus) == 248, "KilnReleaseStatus layout (managed mirror: Kiln.Combat/ReleaseNative.cs)");
}
#endif

#endif /* KILN_COMBAT_RELEASE_H */
