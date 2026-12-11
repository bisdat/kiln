/* SPDX-License-Identifier: MIT
 * kiln.special_ability v1: the game's own "special ability full" notification. Since 0.2.0-dev.32.37 (kiln#259).
 * Published by kiln-players.dll on every side.
 *
 * What the game does: its per-step focus update (gameFunctions abilities.specialAbilityUpdate) adds the step's focus
 * gains, then sends a notification when the value started the step below its max and is at or above it now: the
 * entity's SpecialAbilityChargeFx notifier (the weapon glow and its sound). It runs in the server world (a dedicated
 * server, or a host's server world) for every player, and in a game client's prediction storage for the character the
 * client predicts (its own); only the prediction storage's notification is seen and heard, by that player. The HUD's
 * focus-full sound is separate (kiln.ui.playerbars focus_full_cue) and follows the bar reaching its max.
 *
 * Observe: every notification the game is about to send is kept in a ring of the last KILN_SPECIAL_RING records
 * (copy_recent, by sequence number). Fire: fire(entity, world) makes the game's own test pass the next time it runs for
 * that entity in that world, so the game sends its own notification. It only changes the outcome of the test (a value
 * the game does not use afterwards): no focus value, cost or other game state is written. The test runs every step
 * while the entity's focus started the step below its max; at full focus the game has already notified. A request not
 * taken within KILN_SPECIAL_FIRE_MS is dropped.
 *
 * Threads: the tap runs on the game's job threads; every function here is safe from any thread. The tap is installed
 * at the first call of status, copy_recent or fire.
 */
#ifndef KILN_SPECIAL_ABILITY_H
#define KILN_SPECIAL_ABILITY_H
#include "../kiln_api.h"
#ifdef __cplusplus
#include <cstddef>
extern "C" {
#endif

#define KILN_SPECIAL_ABILITY_SERVICE "kiln.special_ability"
#define KILN_SPECIAL_ABILITY_VERSION 1u
#define KILN_SPECIAL_RING 64u
#define KILN_SPECIAL_FIRE_MS 2000u
#define KILN_SPECIAL_REASON_MAX 128

/* The world a notification is in (KilnSpecialFull.world, fire's world). */
#define KILN_SPECIAL_WORLD_SERVER 0u     /* the authoritative server world (dedicated server or host) */
#define KILN_SPECIAL_WORLD_PREDICTION 1u /* a game client's prediction storage (its own character) */

/* KilnSpecialFull.flags */
#define KILN_SPECIAL_FULL_FIRED (1u << 0) /* a fire request made the game's test pass */

typedef struct KilnSpecialFull {
    uint32_t size;
    KilnEntity entity; /* the entity whose focus filled (0 when the engine reported none) */
    uint8_t world;     /* KILN_SPECIAL_WORLD_* */
    uint8_t flags;     /* KILN_SPECIAL_FULL_* */
    uint16_t reserved;
    int32_t previous;  /* focus at the start of the step */
    int32_t value;     /* focus after the step's gains (what the game wrote; unchanged by a fire) */
    int32_t max;
    uint32_t reserved1;
    uint64_t seq; /* 1, 2, ... in the order the notifications were taken */
} KilnSpecialFull;

typedef struct KilnSpecialStatus {
    uint32_t size;
    uint32_t available; /* sigdb feature abilities.special_full and its helpers resolved */
    uint32_t installed; /* the tap is in */
    uint32_t pending;   /* fire requests waiting */
    uint64_t notified;  /* notifications seen since start */
    uint64_t fired;     /* of which a fire request made */
    uint64_t faults;    /* tap runs that faulted (left alone) */
    char reason[KILN_SPECIAL_REASON_MAX];
} KilnSpecialStatus;

typedef struct KilnSpecialAbilityApi {
    KilnServiceHeader header;
    KilnResult(KILN_CALL* status)(KilnSpecialStatus* out);
    /* Records with seq > after_seq, oldest first (capacity at most); *out_last_seq = the newest seq so far. */
    KilnResult(KILN_CALL* copy_recent)(uint64_t after_seq, KilnSpecialFull* out, uint32_t capacity, uint32_t* out_count,
                                       uint64_t* out_last_seq);
    /* entity 0 = the first entity the world's test runs for (the prediction storage predicts one character: the
     * local player's). KILN_ERR_UNAVAILABLE when the tap is not installed. */
    KilnResult(KILN_CALL* fire)(KilnOwner owner, KilnEntity entity, uint32_t world);
} KilnSpecialAbilityApi;

#ifdef __cplusplus
}

static_assert(sizeof(KilnSpecialFull) == 40, "KilnSpecialFull size");
static_assert(offsetof(KilnSpecialFull, previous) == 12, "KilnSpecialFull.previous");
static_assert(offsetof(KilnSpecialFull, seq) == 32, "KilnSpecialFull.seq");
static_assert(sizeof(KilnSpecialStatus) == 40 + KILN_SPECIAL_REASON_MAX, "KilnSpecialStatus size");
static_assert(offsetof(KilnSpecialStatus, notified) == 16, "KilnSpecialStatus.notified");
static_assert(sizeof(KilnSpecialAbilityApi) == sizeof(KilnServiceHeader) + 3 * sizeof(void*), "KilnSpecialAbilityApi");
#endif
#endif
