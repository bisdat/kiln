// SPDX-License-Identifier: MIT
// kiln.combat.resources (costregen_core.h): the cost reader's exit and the regeneration ramp's rate site over fake
// frames laid out as on server 27235125 / client 27234833 (sigdb combat.cost and combat.regen_rate), the candidate
// table under concurrent publishes, and the dispatch decisions. Built by tests/run.sh with ASan/UBSan and with TSan.
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <map>
#include <thread>
#include <tuple>
#include <vector>

#include "../costregen_core.h"

using namespace kc::res;

static int g_fail = 0, g_pass = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        if (c) {                                                              \
            ++g_pass;                                                         \
        } else {                                                              \
            ++g_fail;                                                         \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
        }                                                                     \
    } while (0)

static bool plain_read(uintptr_t at, void* out, size_t n) {
    if (!at) return false;
    std::memcpy(out, reinterpret_cast<const void*>(at), n);
    return true;
}
static bool plain_write(uintptr_t at, const void* in, size_t n) {
    if (!at) return false;
    std::memcpy(reinterpret_cast<void*>(at), in, n);
    return true;
}

// ---- the game's side, faked ----
static std::map<std::tuple<uintptr_t, uint32_t, uint32_t>, uintptr_t> g_comps;  // (world, hash, entity) -> component
static std::atomic<int> g_get_calls{0};
static uintptr_t fake_get(uintptr_t world, uint32_t hash, uint32_t entity) {
    g_get_calls.fetch_add(1);
    auto it = g_comps.find({world, hash, entity});
    return it == g_comps.end() ? 0 : it->second;
}
static uintptr_t g_prog_ctx = 0;
static uint32_t g_prog_entity = 0;
static uint32_t fake_entity_of(uintptr_t ctx) { return ctx == g_prog_ctx ? g_prog_entity : 0; }

// The layout sigdb gives on both current exes (combat/cost.*: rbp 0xd1, pushes 0x28, config home 0x20, config 0x77, ctx
// 0x7f, view Stamina +8 / Mana +0x10, saved rdi 0x10 / r12 0x18, costItem.itemId +8, result value +8).
static CostLayout layout() {
    CostLayout L;
    L.entry_from_rbp = 0x28 - static_cast<int8_t>(0xd1);
    L.config = 0x77, L.ctx = 0x7f, L.ctx_stamina = 8, L.ctx_mana = 0x10;
    L.saved_rdi = 0x10, L.saved_r12 = 0x18, L.item_id = 8, L.value = 8;
    L.pay_first = 0x1000, L.pay_last = 0x107f;
    L.ids[KILN_COST_STAMINA] = 0x727d7f78u, L.ids[KILN_COST_MANA] = 0xaf236eceu, L.ids[KILN_COST_FUEL] = 0xc8492400u;
    L.ids[KILN_COST_FUEL_CHARGES] = 0xe99aaff8u, L.ids[KILN_COST_SPECIAL] = 0x2de5f1f5u;
    return L;
}

// A reader frame: stack bytes around rbp, the result, the attribute view, the cost item.
struct Frame {
    alignas(16) uint8_t stack[0x200] = {};
    alignas(16) uint8_t result[16] = {};
    alignas(16) uint8_t view[0x50] = {};
    alignas(16) uint8_t item[0x20] = {};
    uintptr_t rbp() { return reinterpret_cast<uintptr_t>(stack) + 0x40; }
    template <class T>
    void put(uintptr_t at, T v) { std::memcpy(reinterpret_cast<void*>(at), &v, sizeof v); }
    void set(const CostLayout& L, uint32_t config, int32_t value, uintptr_t ret, uintptr_t prog, uintptr_t stamina, uintptr_t mana,
             uint32_t item_id) {
        const uintptr_t E = rbp() + L.entry_from_rbp;
        put(E, ret);
        put(rbp() + L.config, config);
        put(rbp() + L.ctx, reinterpret_cast<uintptr_t>(view));
        put(E - L.saved_rdi, prog);
        put(E - L.saved_r12, item_id ? reinterpret_cast<uintptr_t>(item) : uintptr_t{0});
        put(reinterpret_cast<uintptr_t>(item) + L.item_id, item_id);
        put(reinterpret_cast<uintptr_t>(view) + L.ctx_stamina, stamina);
        put(reinterpret_cast<uintptr_t>(view) + L.ctx_mana, mana);
        result[0] = 0;
        put(reinterpret_cast<uintptr_t>(result) + L.value, value);
    }
    int32_t value(const CostLayout& L) {
        int32_t v;
        std::memcpy(&v, result + L.value, 4);
        return v;
    }
};

static void test_layout_sanity() {
    const CostLayout L = layout();
    // the slots the reader's own code uses: r9's home and the 5th argument, from the entry rsp
    CHECK(L.entry_from_rbp == 0x57);
    CHECK(L.config == L.entry_from_rbp + 0x20);
    CHECK(L.ctx == L.config + 8);
    CHECK(resource_of(L, 0xaf236eceu) == KILN_COST_MANA);
    CHECK(resource_of(L, 0x727d7f78u) == KILN_COST_STAMINA);
    CHECK(resource_of(L, 0x2de5f1f5u) == KILN_COST_SPECIAL);
    CHECK(resource_of(L, 0x12345678u) == KILN_COST_OTHER);
    CHECK(resource_of(CostLayout{}, 0) == KILN_COST_OTHER);  // an unresolved table names nothing, not id 0
}

static void test_payment() {
    const CostLayout L = layout();
    Frame f;
    int prog_ctx = 0;
    g_prog_ctx = reinterpret_cast<uintptr_t>(&prog_ctx), g_prog_entity = 7;
    f.set(L, 0xaf236eceu, 53, L.pay_first + 0x20, g_prog_ctx, 0, 0, 0xfeed1234u);
    Candidates cand;
    CostEnv env{&L, &plain_read, &fake_entity_of, &fake_get, &cand};
    PayerCache cache;
    KilnCostRead r{};
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r));
    CHECK(r.size == sizeof(KilnCostRead));
    CHECK(r.flags == (KILN_COST_PAYMENT | KILN_COST_ENTITY | KILN_COST_ITEM));
    CHECK(r.entity == 7 && r.item_id == 0xfeed1234u);
    CHECK(r.config_id == 0xaf236eceu && r.resource == KILN_COST_MANA);
    CHECK(r.game_amount == 53 && r.amount == 53);
    // the event's own impactValues: no cost item (r12 holds no item, or the item's id is 0)
    f.set(L, 0x727d7f78u, 25, L.pay_last, g_prog_ctx, 0, 0, 0);
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r));
    CHECK(r.flags == (KILN_COST_PAYMENT | KILN_COST_ENTITY) && r.item_id == 0 && r.resource == KILN_COST_STAMINA);
    // a failed read (the config is in neither list): nothing to dispatch
    f.set(L, 0x727d7f78u, 25, L.pay_last, g_prog_ctx, 0, 0, 0);
    f.result[0] = 0x1f;
    CHECK(!cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r));
}

static void test_check_path() {
    const CostLayout L = layout();
    g_comps.clear();
    uint8_t s1[16], m1[16], s2[16], m2[16], c1[16];
    const uintptr_t W = 0x5000, C = 0x6000;  // the server world, the client world
    g_comps[{W, kStaminaHash, 1}] = reinterpret_cast<uintptr_t>(s1);
    g_comps[{W, kManaHash, 1}] = reinterpret_cast<uintptr_t>(m1);
    g_comps[{W, kStaminaHash, 2}] = reinterpret_cast<uintptr_t>(s2);
    g_comps[{W, kManaHash, 2}] = reinterpret_cast<uintptr_t>(m2);
    g_comps[{C, kStaminaHash, 2}] = reinterpret_cast<uintptr_t>(c1);
    Candidates cand;
    const Candidate list[3] = {{W, 1}, {W, 2}, {C, 2}};
    cand.publish(list, 3);
    CostEnv env{&L, &plain_read, &fake_entity_of, &fake_get, &cand};
    PayerCache cache;
    Frame f;
    KilnCostRead r{};
    // the can-afford check (its return address is not the payer's): the player whose Mana the view names
    f.set(L, 0xaf236eceu, 40, 0x9999, 0, reinterpret_cast<uintptr_t>(s2), reinterpret_cast<uintptr_t>(m2), 0);
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r));
    CHECK(r.flags == KILN_COST_ENTITY && r.entity == 2 && r.item_id == 0);
    // the same view again: one lookup confirms the cache
    g_get_calls = 0;
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r));
    CHECK(r.entity == 2 && g_get_calls.load() == 1);
    // the client world's local player (a client's own check)
    f.set(L, 0x727d7f78u, 10, 0x9999, 0, reinterpret_cast<uintptr_t>(c1), 0, 0);
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r));
    CHECK(r.flags == KILN_COST_ENTITY && r.entity == 2);
    // a view no candidate owns (a creature): dispatched without an entity
    uint8_t other[16];
    f.set(L, 0x727d7f78u, 10, 0x9999, 0, reinterpret_cast<uintptr_t>(other), 0, 0);
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r));
    CHECK(r.flags == 0 && r.entity == 0);
    // several views on one thread (both worlds of a host): each stays cached
    f.set(L, 0x727d7f78u, 10, 0x9999, 0, reinterpret_cast<uintptr_t>(s2), 0, 0);
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r) && r.entity == 2);
    g_get_calls = 0;
    f.set(L, 0x727d7f78u, 10, 0x9999, 0, reinterpret_cast<uintptr_t>(c1), 0, 0);
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r) && r.entity == 2 && g_get_calls.load() == 1);
    // the player's component moved (a stale cache): the lookup scans again and finds the new owner
    f.set(L, 0x727d7f78u, 10, 0x9999, 0, reinterpret_cast<uintptr_t>(s1), 0, 0);
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r) && r.entity == 1);
    g_comps[{W, kStaminaHash, 1}] = reinterpret_cast<uintptr_t>(s2);
    g_comps[{W, kStaminaHash, 2}] = reinterpret_cast<uintptr_t>(s1);
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r) && r.entity == 2);
    // the payer path that cannot name its program's entity falls back to the view
    f.set(L, 0x727d7f78u, 10, L.pay_first, 0, reinterpret_cast<uintptr_t>(m1), reinterpret_cast<uintptr_t>(m1), 0);
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r));
    CHECK(r.flags == (KILN_COST_PAYMENT | KILN_COST_ENTITY) && r.entity == 1);
}

// ---- dispatch ----
static int g_calls = 0;
static void KILN_CALL halve(KilnCostRead* r, void*) {
    ++g_calls;
    if (r->resource == KILN_COST_MANA) r->amount = r->amount / 2;
}
static void KILN_CALL keep(KilnCostRead*, void*) { ++g_calls; }
static void KILN_CALL refund(KilnCostRead* r, void*) { r->amount = -5; }
static bool run_plain(KilnCostFn fn, KilnCostRead* r, void* user, uint64_t* ns) {
    fn(r, user);
    *ns = 0;
    return true;
}
static bool run_faulting(KilnCostFn fn, KilnCostRead* r, void* user, uint64_t* ns) {
    fn(r, user);
    r->amount = 12345;  // what a handler left before it faulted: must not reach the game
    *ns = 0;
    return false;
}
static bool run_slow(KilnCostFn fn, KilnCostRead* r, void* user, uint64_t* ns) {
    fn(r, user);
    *ns = kSlowNs + 1;
    return true;
}

static void test_cost_dispatch() {
    const CostLayout L = layout();
    Frame f;
    Counters c;
    KilnCostRead r{};
    f.set(L, 0xaf236eceu, 53, 0, 0, 0, 0, 0);
    r = KilnCostRead{sizeof(KilnCostRead), 0, 0, 0, 0xaf236eceu, KILN_COST_MANA, 53, 53};
    CHECK(cost_dispatch(&halve, nullptr, &run_plain, &r, reinterpret_cast<uintptr_t>(f.result), L, &plain_write, c));
    CHECK(f.value(L) == 26 && c.cost_changed.load() == 1 && c.cost_seen.load() == 1 && c.cost_no_entity.load() == 1);
    // unchanged: the game's result stays byte for byte
    f.set(L, 0x727d7f78u, 25, 0, 0, 0, 0, 0);
    r = KilnCostRead{sizeof(KilnCostRead), KILN_COST_PAYMENT | KILN_COST_ENTITY, 3, 0, 0x727d7f78u, KILN_COST_STAMINA, 25, 25};
    CHECK(!cost_dispatch(&halve, nullptr, &run_plain, &r, reinterpret_cast<uintptr_t>(f.result), L, &plain_write, c));
    CHECK(f.value(L) == 25 && c.cost_payments.load() == 1 && c.cost_changed.load() == 1);
    // no Kiln-side limit: a negative cost (a refund) goes through as set
    r = KilnCostRead{sizeof(KilnCostRead), 0, 0, 0, 0x727d7f78u, KILN_COST_STAMINA, 25, 25};
    CHECK(cost_dispatch(&refund, nullptr, &run_plain, &r, reinterpret_cast<uintptr_t>(f.result), L, &plain_write, c));
    CHECK(f.value(L) == -5);
    // a faulting dispatcher: the game's value stands, counted
    f.set(L, 0xaf236eceu, 53, 0, 0, 0, 0, 0);
    r = KilnCostRead{sizeof(KilnCostRead), 0, 0, 0, 0xaf236eceu, KILN_COST_MANA, 53, 53};
    CHECK(!cost_dispatch(&halve, nullptr, &run_faulting, &r, reinterpret_cast<uintptr_t>(f.result), L, &plain_write, c));
    CHECK(f.value(L) == 53 && c.faults.load() == 1);
    r = KilnCostRead{sizeof(KilnCostRead), 0, 0, 0, 0xaf236eceu, KILN_COST_MANA, 53, 53};
    g_calls = 0;
    cost_dispatch(&keep, nullptr, &run_slow, &r, reinterpret_cast<uintptr_t>(f.result), L, &plain_write, c);
    CHECK(g_calls == 1 && c.slow.load() == 1);
}

// ---- regeneration ----
static float g_factor = 1.0f;
static uint32_t g_seen_pool = 0, g_seen_entity = 0;
static float g_seen_rate = 0, g_seen_seconds = 0;
static void KILN_CALL scale(KilnRegenStep* s, void*) {
    g_seen_pool = s->pool, g_seen_entity = s->entity, g_seen_rate = s->game_rate, g_seen_seconds = s->seconds;
    if (s->pool == KILN_REGEN_MANA) s->rate *= g_factor;
}
static void KILN_CALL set_rate(KilnRegenStep* s, void* user) { s->rate = *static_cast<float*>(user); }
static bool regen_plain(KilnRegenFn fn, KilnRegenStep* s, void* user, uint64_t* ns) {
    fn(s, user);
    *ns = 0;
    return true;
}
static bool regen_fault(KilnRegenFn fn, KilnRegenStep* s, void* user, uint64_t* ns) {
    fn(s, user);
    *ns = 0;
    return false;
}

static void test_regen() {
    RegenLayout L;
    L.ret_slot = 0x40 + 0x18;
    L.ret[KILN_REGEN_HEALTH] = 0x584e1, L.ret[KILN_REGEN_STAMINA] = 0x5c063, L.ret[KILN_REGEN_MANA] = 0x59a32;
    L.ret[KILN_REGEN_BODY_HEAT] = 0x55a62;
    CHECK(pool_of(L, 0x59a32) == KILN_REGEN_MANA && pool_of(L, 0x584e1) == KILN_REGEN_HEALTH);
    CHECK(pool_of(L, 0x55a62) == KILN_REGEN_BODY_HEAT && pool_of(L, 0x12345) == 0 && pool_of(L, 0) == 0);
    RegenLayout partial;  // a build where only health's call resolved: the others are not keyed
    partial.ret[KILN_REGEN_HEALTH] = 0x584e1;
    CHECK(pool_of(partial, 0) == 0 && pool_of(partial, 0x59a32) == 0 && pool_of(partial, 0x584e1) == KILN_REGEN_HEALTH);

    Counters c;
    // a player's mana at 5 x 0.2 points per second after the ramp, a 1/30 s step
    const float seconds = 1.0f / 30.0f, rate = 1.0f;
    float out = -1;
    g_factor = 1.0f;
    CHECK(!regen_dispatch(&scale, nullptr, &regen_plain, 4, KILN_REGEN_MANA, rate, seconds, c, &out));  // unchanged
    CHECK(out == -1 && g_seen_pool == KILN_REGEN_MANA && g_seen_entity == 4 && g_seen_rate == rate && g_seen_seconds == seconds);
    g_factor = 1.5f;  // a "vigor" of 0.5
    CHECK(regen_dispatch(&scale, nullptr, &regen_plain, 4, KILN_REGEN_MANA, rate, seconds, c, &out));
    CHECK(out == 1.5f && c.regen_changed.load() == 1 && c.regen_seen.load() == 2);
    // another pool: the handler leaves it
    CHECK(!regen_dispatch(&scale, nullptr, &regen_plain, 4, KILN_REGEN_STAMINA, rate, seconds, c, &out));
    // NaN: the game's rate; infinity: kept to what the pool's add can take in this step (rate x seconds <= 2^30)
    float set = std::numeric_limits<float>::quiet_NaN();
    CHECK(!regen_dispatch(&set_rate, &set, &regen_plain, 4, KILN_REGEN_HEALTH, rate, seconds, c, &out));
    set = std::numeric_limits<float>::infinity();
    CHECK(regen_dispatch(&set_rate, &set, &regen_plain, 4, KILN_REGEN_HEALTH, rate, seconds, c, &out) && out == kStepLimit / seconds);
    CHECK(std::isfinite(out * seconds) && out * seconds <= kStepLimit * 1.0001f);
    // the ramp only fills (its programs add the accumulator's whole points at 1 or more and reset it only when the pool
    // drops): a negative rate is 0, never a debt that holds regeneration back after the handler stops
    set = -std::numeric_limits<float>::infinity();
    CHECK(regen_dispatch(&set_rate, &set, &regen_plain, 4, KILN_REGEN_HEALTH, rate, seconds, c, &out) && out == 0.0f);
    set = -3.0f;
    CHECK(regen_dispatch(&set_rate, &set, &regen_plain, 4, KILN_REGEN_HEALTH, rate, seconds, c, &out) && out == 0.0f);
    // mechanism, not policy: zero stops, a large one goes through as set
    set = 0.0f;
    CHECK(regen_dispatch(&set_rate, &set, &regen_plain, 4, KILN_REGEN_HEALTH, rate, seconds, c, &out) && out == 0.0f);
    set = 5000.0f;
    CHECK(regen_dispatch(&set_rate, &set, &regen_plain, 4, KILN_REGEN_HEALTH, rate, seconds, c, &out) && out == 5000.0f);
    // no time passed, or a rate that is not a number: nothing to dispatch
    const uint64_t seen = c.regen_seen.load();
    CHECK(!regen_dispatch(&scale, nullptr, &regen_plain, 4, KILN_REGEN_MANA, rate, 0.0f, c, &out));
    CHECK(!regen_dispatch(&scale, nullptr, &regen_plain, 4, KILN_REGEN_MANA, std::numeric_limits<float>::quiet_NaN(), seconds, c, &out));
    CHECK(c.regen_seen.load() == seen);
    // a faulting dispatcher: the game's rate
    set = 9.0f;
    CHECK(!regen_dispatch(&set_rate, &set, &regen_fault, 4, KILN_REGEN_HEALTH, rate, seconds, c, &out) && c.faults.load() == 1);
}

// ---- one answer for the check and the payment (CheckMemo, cost_link) ----
// A handler that answers differently each time it is asked (a chance roll, an attribute that changed in between): the
// first call halves, every later one charges double.
static int g_fickle_calls = 0;
static void KILN_CALL fickle(KilnCostRead* r, void*) { r->amount = g_fickle_calls++ == 0 ? r->amount / 2 : r->amount * 2; }

static void test_check_then_payment() {
    const CostLayout L = layout();
    g_comps.clear();
    uint8_t s1[16], m1[16], s2[16], m2[16];
    const uintptr_t W = 0x5000;
    g_comps[{W, kStaminaHash, 1}] = reinterpret_cast<uintptr_t>(s1);
    g_comps[{W, kManaHash, 1}] = reinterpret_cast<uintptr_t>(m1);
    Candidates cand;
    const Candidate list[1] = {{W, 1}};
    cand.publish(list, 1);
    int prog_ctx = 0;
    g_prog_ctx = reinterpret_cast<uintptr_t>(&prog_ctx), g_prog_entity = 1;
    CostEnv env{&L, &plain_read, &fake_entity_of, &fake_get, &cand};
    PayerCache cache;
    CheckMemo memo;
    Counters c;
    Frame f;
    KilnCostRead r{};
    CostKey key;
    const uintptr_t S1 = reinterpret_cast<uintptr_t>(s1), M1 = reinterpret_cast<uintptr_t>(m1);
    auto check = [&](int32_t game, uint64_t now) {
        f.set(L, 0xaf236eceu, game, 0x9999, 0, S1, M1, 0);
        CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r, &key));
        CHECK(!(r.flags & KILN_COST_PAYMENT) && key.stamina == S1 && key.mana == M1);
        cost_link(&fickle, nullptr, &run_plain, &r, key, reinterpret_cast<uintptr_t>(f.result), L, &plain_write, c, memo, now);
        return f.value(L);
    };
    auto pay = [&](int32_t game, uint64_t now, uintptr_t stamina = 0, uintptr_t mana = 0) {
        f.set(L, 0xaf236eceu, game, L.pay_first + 8, g_prog_ctx, stamina ? stamina : S1, mana ? mana : M1, 0xfeed1234u);
        CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r, &key));
        CHECK((r.flags & KILN_COST_PAYMENT) && r.entity == 1);
        cost_link(&fickle, nullptr, &run_plain, &r, key, reinterpret_cast<uintptr_t>(f.result), L, &plain_write, c, memo, now);
        return f.value(L);
    };
    // the check answers 26 (half of 53); the payment 0.65 s later is charged 26 too, without asking the handler again
    // (which would now say 106)
    g_fickle_calls = 0;
    CHECK(check(53, 1000) == 26);
    CHECK(pay(53, 1650) == 26 && g_fickle_calls == 1 && c.cost_shared.load() == 1 && c.cost_payments.load() == 1);
    // a channel's next payments within the window: the same answer
    CHECK(pay(53, 3000) == 26 && g_fickle_calls == 1 && c.cost_shared.load() == 2);
    // past the window: the payment asks the handlers itself
    CHECK(pay(53, 1000 + kShareMs + 1) == 106 && g_fickle_calls == 2 && c.cost_shared.load() == 2);
    // another cost of the same player (a different game amount), another player's pools: their own answers
    g_fickle_calls = 1;
    CHECK(check(40, 9000) == 80);
    CHECK(pay(53, 9001) == 106 && g_fickle_calls == 3);
    g_comps[{W, kStaminaHash, 2}] = reinterpret_cast<uintptr_t>(s2);
    g_comps[{W, kManaHash, 2}] = reinterpret_cast<uintptr_t>(m2);
    CHECK(pay(40, 9002, reinterpret_cast<uintptr_t>(s2), reinterpret_cast<uintptr_t>(m2)) == 80 && g_fickle_calls == 4);
    CHECK(pay(40, 9003) == 80 && g_fickle_calls == 4);  // player 1's check of 40 still stands
    // an unchanged check (the handler kept the game's number) is an answer too: the payment keeps it, the handler unasked
    f.set(L, 0x727d7f78u, 25, 0x9999, 0, S1, M1, 0);
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r, &key));
    g_calls = 0;
    cost_link(&keep, nullptr, &run_plain, &r, key, reinterpret_cast<uintptr_t>(f.result), L, &plain_write, c, memo, 9100);
    CHECK(g_calls == 1 && f.value(L) == 25);
    f.set(L, 0x727d7f78u, 25, L.pay_first, g_prog_ctx, S1, M1, 0);
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r, &key));
    cost_link(&halve, nullptr, &run_plain, &r, key, reinterpret_cast<uintptr_t>(f.result), L, &plain_write, c, memo, 9200);
    CHECK(g_calls == 1 && f.value(L) == 25);
    // a check whose handler faulted: the game's number stood there, so it stands at the payment too
    f.set(L, 0xaf236eceu, 70, 0x9999, 0, S1, M1, 0);
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r, &key));
    cost_link(&halve, nullptr, &run_faulting, &r, key, reinterpret_cast<uintptr_t>(f.result), L, &plain_write, c, memo, 9300);
    CHECK(f.value(L) == 70);
    g_fickle_calls = 0;
    CHECK(pay(70, 9400) == 70 && g_fickle_calls == 0);
    // a new dispatcher forgets every kept answer
    memo.forget();
    CHECK(pay(70, 9500) == 35 && g_fickle_calls == 1);
    // a view without pools (no key): no answer is kept, the payment asks
    f.set(L, 0xaf236eceu, 90, 0x9999, 0, 0, 0, 0);
    CHECK(cost_read(reinterpret_cast<uintptr_t>(f.result), f.rbp(), env, cache, &r, &key) && !key.known());
    cost_link(&halve, nullptr, &run_plain, &r, key, reinterpret_cast<uintptr_t>(f.result), L, &plain_write, c, memo, 9600);
    int32_t kept = 0;
    CHECK(!memo.get(key, 0xaf236eceu, 90, 9601, &kept));
    // the clock going backwards (another thread's older now): not an answer
    memo.put(CostKey{S1, M1}, 0xc8492400u, 3, 1, 20000);
    CHECK(!memo.get(CostKey{S1, M1}, 0xc8492400u, 3, 19999, &kept) && memo.get(CostKey{S1, M1}, 0xc8492400u, 3, 20000, &kept) && kept == 1);
}

// Checks and payments on many job threads at once (TSan build): an answer is never torn (each writer stores amount =
// game x 3 for its own game number), and a payment reads either a whole answer or none.
static void test_memo_concurrent() {
    CheckMemo memo;
    std::atomic<bool> stop{false};
    std::atomic<int> torn{0}, hits{0};
    std::vector<std::thread> ts;
    const CostKey k{0x1000, 0x2000};
    for (int t = 0; t < 4; ++t)
        ts.emplace_back([&, t] {
            for (int i = 0; i < 20000; ++i) {
                const int32_t game = 1 + (i + t) % 7;
                memo.put(k, 0xaf236eceu, game, game * 3, 100);
                int32_t v = 0;
                for (int32_t g = 1; g <= 7; ++g)
                    if (memo.get(k, 0xaf236eceu, g, 101, &v)) {
                        hits.fetch_add(1, std::memory_order_relaxed);
                        if (v != g * 3) torn.fetch_add(1, std::memory_order_relaxed);
                    }
            }
        });
    for (auto& t : ts) t.join();
    CHECK(torn.load() == 0);
    CHECK(hits.load() > 0);
}

// ---- the candidate table under concurrent publishes (TSan build) ----
static void test_candidates_concurrent() {
    Candidates cand;
    std::atomic<bool> stop{false};
    std::atomic<int> torn{0}, reads{0};
    std::vector<std::thread> readers;
    for (int t = 0; t < 4; ++t)
        readers.emplace_back([&] {
            Candidate c[kMaxCandidates];
            while (!stop.load(std::memory_order_relaxed)) {
                const uint32_t n = cand.snapshot(c);
                for (uint32_t i = 0; i < n; ++i)  // every publish writes pairs (world k, entity k) of one generation
                    if (c[i].world != c[0].world || c[i].entity != c[0].world + i) torn.fetch_add(1);
                reads.fetch_add(1);
            }
        });
    Candidate list[kMaxCandidates];
    for (uint32_t gen = 1; gen < 20000; ++gen) {
        const uint32_t n = 1 + gen % 16;
        for (uint32_t i = 0; i < n; ++i) list[i] = Candidate{gen, static_cast<uint32_t>(gen + i)};
        cand.publish(list, n);
    }
    // the publishes can all be done before a reader thread has run once (16 fast CPUs, no TSan): let them read the end
    while (reads.load() < 4) std::this_thread::yield();
    stop = true;
    for (auto& t : readers) t.join();
    CHECK(torn.load() == 0);
    CHECK(reads.load() > 0);
    Candidate c[kMaxCandidates];
    CHECK(cand.snapshot(c) == 1 + 19999 % 16);
    Candidate big[kMaxCandidates + 8];
    for (uint32_t i = 0; i < kMaxCandidates + 8; ++i) big[i] = Candidate{1, i + 1};
    cand.publish(big, kMaxCandidates + 8);  // clipped to the table
    CHECK(cand.snapshot(c) == kMaxCandidates && c[kMaxCandidates - 1].entity == kMaxCandidates);
}

int main() {
    test_layout_sanity();
    test_payment();
    test_check_path();
    test_cost_dispatch();
    test_regen();
    test_check_then_payment();
    test_memo_concurrent();
    test_candidates_concurrent();
    std::printf("costregen: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
