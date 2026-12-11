/* SPDX-License-Identifier: MIT
 * kiln.combat.resources v1 (Kiln 0.2.0-dev.32.37): the game's usage costs and regeneration rates. Published by
 * kiln-combat.dll. Managed face: Kiln.Combat's Combat.OnCost and Combat.OnRegen. Usage: docs/kiln/services/combat.md
 * ("Usage costs" and "Regeneration rate"); evidence: docs/re/combat.md ("Usage costs", "Regeneration rate").
 *
 * Costs (sigdb feature combat.cost, sigdb/symbols/server.d/combat-costregen.json). The game reads every usage cost
 * through one function: one Sint32 config (stamina 0x727d7f78, mana 0xaf236ece, fuel amount 0xc8492400, fuel charges
 * 0xe99aaff8, special ability 0x2de5f1f5) from the sequence event's impactValues, else the cost item's, ManaCost already
 * times the payer's ManaCostMod. Its callers are the payer (actor_pay_usage_cost: the five reads of each PayUsageCost
 * event, then the attribute is lowered by what they answered) and the can-afford check of player sequences (the same
 * five reads, compared with the pools before an action starts). A mid link at the function's common exit hands each
 * read to the cost dispatcher, which may change `amount`; the game then pays or checks that amount. One answer for both:
 * a check's answer is kept per cost (the attribute view's Stamina and Mana components, the config, the game's amount) and
 * the payment of that cost within 5 s takes it without a dispatcher call (status.cost_shared), so a player is never
 * charged differently from what was checked, whatever the dispatcher would answer the second time. A payment with no
 * such check (a creature's, a sequence that does not check, a long channel's later ticks) is dispatched itself; a new
 * dispatcher forgets the kept answers.
 *   entity: the payment: the payer program's current entity (exact, any actor). The check and other readers: the
 *           player whose Stamina or Mana component the read's attribute view names, among the server world's players
 *           and the client world's local player (0 when it is none of them: a creature's check, or a view Kiln cannot
 *           match; KILN_COST_ENTITY tells).
 *   item:   a dispatched payment only: the cost item's id (0 when the event pays with its own impactValues; the check
 *           has no item, and a payment that takes its check's answer is not dispatched).
 *
 * Regeneration (sigdb feature combat.regen_rate). health_recharge, stamina_recharge, mana_regeneration and
 * bodyheat_recharge share one ramp: nothing until the pool's recharge delay has passed since it last dropped, then
 *   acc += Recharge x smootherstep(ramp-up) x <Pool>RechargeMod x rechargeModifier (BalancingTable, 0.2 for players) x dt
 * and the whole points of acc are added to the pool. A mid link where the rate per second is complete (before the x dt)
 * hands it to the regeneration dispatcher; a changed `rate` is what the game multiplies by the step's seconds, kept in
 * 0..2^30 points per step (the ramp only fills: each program adds the accumulator's whole points once it reaches 1 and
 * resets it only when the pool drops, so a negative rate is 0, never a debt that outlasts the handler). The ramp
 * returns before the site while the delay runs and for a pool whose Recharge is 0 or less (mana_regeneration also skips
 * a full pool): nothing is dispatched then. Health: kiln.combat's own regeneration hold (combat/RegenAdd, EntityHealEvent with
 * cause Regeneration) comes after, on the whole points this rate made.
 *
 * Threads: both dispatchers run on the game's job worker that runs the program, inside the world's step: they must not
 * block or call tick-only functions. set_*_dispatcher on the tick thread (the first non-NULL dispatcher installs the
 * feature's mid link, checked; it stays for the process and does nothing without a dispatcher: one atomic load).
 * Sides: wherever the program runs. The server world (dedicated server, or a hosting client) pays and regenerates; its
 * pools replicate to every client. A client's own sequence checks (its prediction of what it may start) read costs in
 * the client world: a client with the dispatcher answers there too, a vanilla client keeps the game's number.
 *
 * The table only grows at the end; check header.size before using a member added later. */
#ifndef KILN_COMBAT_RESOURCES_H
#define KILN_COMBAT_RESOURCES_H
#include "../kiln_api.h"
#ifdef __cplusplus
extern "C" {
#endif

#define KILN_COMBAT_RESOURCES_SERVICE "kiln.combat.resources"
#define KILN_COMBAT_RESOURCES_VERSION 1u

/* KilnCostRead.resource */
enum {
    KILN_COST_OTHER = 0,          /* a config this service does not name (config_id says which) */
    KILN_COST_STAMINA = 1,        /* StaminaCost */
    KILN_COST_MANA = 2,           /* ManaCost (after ManaCostMod) */
    KILN_COST_FUEL = 3,           /* the fuel amount a tool or lantern uses */
    KILN_COST_FUEL_CHARGES = 4,   /* fuel charges */
    KILN_COST_SPECIAL = 5,        /* the special ability (focus) charge */
};

/* KilnCostRead.flags */
#define KILN_COST_PAYMENT 0x1u /* the payer's read: the attribute is lowered by `amount` right after */
#define KILN_COST_ENTITY 0x2u  /* entity is known */
#define KILN_COST_ITEM 0x4u    /* item_id is the cost item */

typedef struct KilnCostRead {
    uint32_t size;        /* sizeof(KilnCostRead) */
    uint32_t flags;       /* KILN_COST_* flags */
    KilnEntity entity;    /* who pays (0 unless KILN_COST_ENTITY) */
    uint32_t item_id;     /* the cost item (0 unless KILN_COST_ITEM) */
    uint32_t config_id;   /* the impactValues config the game read */
    uint32_t resource;    /* KILN_COST_OTHER .. KILN_COST_SPECIAL */
    int32_t game_amount;  /* what the game read (ManaCost after ManaCostMod) */
    int32_t amount;       /* in/out: what the game pays or checks (starts at game_amount) */
} KilnCostRead;

/* KilnRegenStep.pool */
enum {
    KILN_REGEN_HEALTH = 1,
    KILN_REGEN_STAMINA = 2,
    KILN_REGEN_MANA = 3,
    KILN_REGEN_BODY_HEAT = 4,
};

typedef struct KilnRegenStep {
    uint32_t size;        /* sizeof(KilnRegenStep) */
    uint32_t flags;       /* 0 */
    KilnEntity entity;    /* whose pool (the program's current entity) */
    uint32_t pool;        /* KILN_REGEN_* */
    float game_rate;      /* the game's rate this step, points per second (Recharge x ramp x mod x factor) */
    float rate;           /* in/out: the rate applied this step (starts at game_rate); NaN = the game's; below 0 is 0 (the
                             ramp cannot drain); the step it makes (rate x seconds) is kept within 2^30 points */
    float seconds;        /* the step's seconds (> 0) */
    uint32_t reserved;
} KilnRegenStep;

/* The dispatchers. The record lives on the game's job thread's stack for the call only. */
typedef void(KILN_CALL* KilnCostFn)(KilnCostRead* read, void* user);
typedef void(KILN_CALL* KilnRegenFn)(KilnRegenStep* step, void* user);

typedef struct KilnResourcesStatus {
    uint32_t size;               /* in: sizeof(KilnResourcesStatus) */
    uint32_t cost_available;     /* 1: combat.cost resolved on this build */
    uint32_t cost_installed;     /* 1: its mid link is in */
    uint32_t cost_dispatcher;    /* 1: a cost dispatcher is set */
    uint32_t regen_available;    /* 1: combat.regen_rate resolved on this build */
    uint32_t regen_installed;
    uint32_t regen_dispatcher;
    uint32_t regen_pools;        /* bit (1 << KILN_REGEN_*): the pools whose program call resolved */
    uint64_t cost_seen;          /* reads dispatched */
    uint64_t cost_changed;       /* reads whose amount the dispatcher changed */
    uint64_t cost_payments;      /* payments (dispatched, or sharing their check's answer) */
    uint64_t cost_no_entity;     /* reads dispatched without an entity */
    uint64_t regen_seen;         /* ramp steps dispatched */
    uint64_t regen_changed;      /* steps whose rate the dispatcher changed */
    uint64_t regen_unkeyed;      /* ramp steps from a caller that is not a known pool's program (not dispatched) */
    uint64_t faults;             /* dispatcher calls that faulted (the game's value stood) */
    uint64_t slow;               /* dispatcher calls over 0.2 ms */
    uint64_t cost_shared;        /* payments that took their check's answer (no dispatcher call) */
    char detail[152];            /* why a feature is off ("" when both are available), NUL-terminated */
} KilnResourcesStatus;

typedef struct KilnCombatResourcesApi {
    KilnServiceHeader header; /* { sizeof(KilnCombatResourcesApi), KILN_COMBAT_RESOURCES_VERSION } */
    /* Sets the one cost dispatcher (fn NULL: none). Tick thread. The first non-NULL fn installs the mid link.
     * UNAVAILABLE: combat.cost did not resolve or the link could not go in (status.detail); WRONG_THREAD. */
    KilnResult(KILN_CALL* set_cost_dispatcher)(KilnCostFn fn, void* user);
    /* The same for regeneration (combat.regen_rate). */
    KilnResult(KILN_CALL* set_regen_dispatcher)(KilnRegenFn fn, void* user);
    /* Any thread. */
    KilnResult(KILN_CALL* status)(KilnResourcesStatus* out);
} KilnCombatResourcesApi;

#ifdef __cplusplus
}
static_assert(sizeof(KilnCostRead) == 32, "KilnCostRead");
static_assert(sizeof(KilnRegenStep) == 32, "KilnRegenStep");
static_assert(sizeof(KilnResourcesStatus) == 264 && offsetof(KilnResourcesStatus, cost_shared) == 104 &&
                  offsetof(KilnResourcesStatus, detail) == 112,
              "KilnResourcesStatus (managed mirror: Kiln.Combat/CostRegenNative.cs)");
#endif
#endif
