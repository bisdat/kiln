// SPDX-License-Identifier: MIT
// kiln.combat.resources (kiln_combat_resources.h): what the two mid links do, without Windows or the game, so
// tests/costregen_test.cpp runs the same code over fake frames. costregen.cpp binds it to the sites (sigdb feature
// combat.cost / combat.regen_rate, server.d/combat-costregen.json) and to the game's functions.
//
// Costs, at the cost reader's common exit (rax = the result {u8 err; u32; s32 value}, rbp = the reader's frame base):
//   E (the reader's entry rsp) = rbp - (int8)combat/cost.rbp + combat/cost.pushes; [E] the return address;
//   [rbp + combat/cost.config] the config id (r9's home); [rbp + combat/cost.ctx] the attribute view (5th argument);
//   [E - combat/cost.saved_rdi], [E - combat/cost.saved_r12] the caller's rdi and r12, which the payer's calls leave as
//   its program context and its cost item (combat/CostPayFirst .. combat/CostPayLast are those calls' return addresses).
// Regeneration, before mulss xmm2, xmm1 in the shared ramp: xmm2 the rate per second, xmm1 the step's seconds, rdi the program
// context, [rsp + combat/regen.frame + combat/regen.pushes] the return address into the calling program (the pool).
#pragma once
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

#include "services/kiln_combat_resources.h"

namespace kc::res {

// ---- shared ----
struct Counters {
    std::atomic<uint64_t> cost_seen{0}, cost_changed{0}, cost_payments{0}, cost_no_entity{0}, cost_shared{0};
    std::atomic<uint64_t> regen_seen{0}, regen_changed{0}, regen_unkeyed{0};
    std::atomic<uint64_t> faults{0}, slow{0};
};

// Memory access: SEH-guarded on Windows, plain in the tests. false = the bytes could not be read.
using ReadFn = bool (*)(uintptr_t at, void* out, size_t n);
using WriteFn = bool (*)(uintptr_t at, const void* in, size_t n);

template <class T>
inline bool rd(ReadFn read, uintptr_t at, T* out) {
    return at != 0 && read(at, out, sizeof(T));
}

constexpr uint32_t fnv1a(const char* s) {
    uint32_t h = 0x811c9dc5u;
    for (; *s; ++s) h = (h ^ static_cast<uint8_t>(*s)) * 0x01000193u;
    return h;
}
// the ECS component types of the two pools a usage cost's attribute view names (FNV-1a of the reflected type name)
constexpr uint32_t kStaminaHash = fnv1a("keen::ecs::Stamina");
constexpr uint32_t kManaHash = fnv1a("keen::ecs::Mana");

// ---- who a view belongs to: the players Kiln knows (server world) and the client's local player ----
struct Candidate {
    uintptr_t world = 0;
    uint32_t entity = 0;
};
constexpr uint32_t kMaxCandidates = 64;

// One writer (the tick thread or the client tick, serialized by the caller), many readers on job threads: a seqlock
// over atomic fields (a reader that overlaps a publish sees an odd or changed sequence and tries again). Publishes are
// rare (a player joins or leaves, the local player changes).
class Candidates {
public:
    void publish(const Candidate* c, uint32_t n) {
        if (n > kMaxCandidates) n = kMaxCandidates;
        const uint64_t s = seq_.load(std::memory_order_relaxed);
        seq_.store(s + 1);  // sequentially consistent throughout: no fences (TSan models it), x86 loads stay plain
        for (uint32_t i = 0; i < n; ++i) {
            world_[i].store(c[i].world);
            entity_[i].store(c[i].entity);
        }
        count_.store(n);
        seq_.store(s + 2);
    }
    // Copies the table into `out` (capacity kMaxCandidates); returns how many.
    uint32_t snapshot(Candidate* out) const {
        for (int attempt = 0; attempt < 64; ++attempt) {
            const uint64_t a = seq_.load();
            if (a & 1) continue;
            uint32_t n = count_.load();
            if (n > kMaxCandidates) n = kMaxCandidates;
            for (uint32_t i = 0; i < n; ++i) {
                out[i].world = world_[i].load();
                out[i].entity = entity_[i].load();
            }
            if (seq_.load() == a) return n;
        }
        return 0;
    }
    uint64_t sequence() const { return seq_.load(std::memory_order_acquire); }

private:
    std::atomic<uint64_t> seq_{0};
    std::atomic<uint32_t> count_{0};
    std::atomic<uintptr_t> world_[kMaxCandidates] = {};
    std::atomic<uint32_t> entity_[kMaxCandidates] = {};
};

using GetCompFn = uintptr_t (*)(uintptr_t world, uint32_t hash, uint32_t entity);

// This thread's last matches (a job worker may serve both worlds of a hosting client): each is checked with one
// component lookup before it is trusted.
struct PayerCache {
    struct Entry {
        uintptr_t comp = 0, world = 0;
        uint32_t entity = 0, hash = 0;
    };
    static constexpr uint32_t kEntries = 4;
    Entry e[kEntries];
    uint32_t next = 0;
};

// The entity whose `hash` component is `comp`, among the candidates; 0 when none.
inline uint32_t match_view(const Candidates& cand, uintptr_t comp, uint32_t hash, GetCompFn get, PayerCache& cache) {
    if (!comp || !get) return 0;
    for (auto& x : cache.e)
        if (x.comp == comp && x.hash == hash && x.entity) {
            if (get(x.world, hash, x.entity) == comp) return x.entity;
            x = PayerCache::Entry{};  // moved or gone: look again
            break;
        }
    Candidate c[kMaxCandidates];
    const uint32_t n = cand.snapshot(c);
    for (uint32_t i = 0; i < n; ++i) {
        if (!c[i].world || !c[i].entity) continue;
        if (get(c[i].world, hash, c[i].entity) == comp) {
            cache.e[cache.next++ % PayerCache::kEntries] = PayerCache::Entry{comp, c[i].world, c[i].entity, hash};
            return c[i].entity;
        }
    }
    return 0;
}

// ---- costs ----
struct CostLayout {
    int64_t entry_from_rbp = 0;           // E = rbp + this
    int64_t config = 0, ctx = 0;          // rbp + these: the config id, the attribute view pointer
    int64_t ctx_stamina = 0, ctx_mana = 0;  // the view's Stamina / Mana component pointers
    int64_t saved_rdi = 0, saved_r12 = 0;   // E - these: the caller's rdi and r12
    int64_t item_id = 0;                  // the cost item record's itemId
    int64_t value = 0;                    // the result's s32 value
    uintptr_t pay_first = 0, pay_last = 0;  // the payer's first and last read (return addresses)
    uint32_t ids[6] = {};                 // KILN_COST_* -> config id (index 0 unused)
};

inline uint32_t resource_of(const CostLayout& L, uint32_t config) {
    for (uint32_t r = KILN_COST_STAMINA; r <= KILN_COST_SPECIAL; ++r)
        if (L.ids[r] && L.ids[r] == config) return r;
    return KILN_COST_OTHER;
}

struct CostEnv {
    const CostLayout* L = nullptr;
    ReadFn read = nullptr;
    uint32_t (*entity_of_ctx)(uintptr_t program_ctx) = nullptr;  // world/CurrentEntityId
    GetCompFn get = nullptr;                                      // GetComponent
    const Candidates* cand = nullptr;
};

// Whose pools a read's attribute view names: its Stamina and Mana component pointers (the payer builds its view from the
// program's, the check gets the player's: the same components, so the same key for the same player in the same world).
struct CostKey {
    uintptr_t stamina = 0, mana = 0;
    bool known() const { return stamina || mana; }
};

// Fills `out` for the read that ends at this exit (and `key`, when given, with the view's pools). false: the read failed
// (err != 0) or the frame could not be read: nothing to dispatch.
inline bool cost_read(uintptr_t result, uintptr_t rbp, const CostEnv& env, PayerCache& cache, KilnCostRead* out,
                      CostKey* key = nullptr) {
    const CostLayout& L = *env.L;
    uint8_t err = 1;
    // kiln-game-value: kept: the reader's Result<T> error byte is its first field (`mov byte [rsi], r15b` / `0x1f`, no displacement, both pinned builds; reviewed in attr-custom-costregen)
    if (!rd(env.read, result, &err) || err != 0) return false;
    int32_t value = 0;
    uint32_t config = 0;
    uintptr_t ctx = 0, ret = 0;
    if (!rd(env.read, result + L.value, &value) || !rd(env.read, rbp + L.config, &config) || !rd(env.read, rbp + L.ctx, &ctx))
        return false;
    const uintptr_t entry = rbp + L.entry_from_rbp;
    *out = KilnCostRead{};
    out->size = sizeof(KilnCostRead);
    out->config_id = config;
    out->resource = resource_of(L, config);
    out->game_amount = value;
    out->amount = value;
    if (rd(env.read, entry, &ret) && L.pay_first && ret >= L.pay_first && ret <= L.pay_last) {
        out->flags |= KILN_COST_PAYMENT;
        uintptr_t prog = 0, item = 0;
        if (env.entity_of_ctx && rd(env.read, entry - L.saved_rdi, &prog) && prog) {
            const uint32_t e = env.entity_of_ctx(prog);
            if (e) out->entity = e, out->flags |= KILN_COST_ENTITY;
        }
        uint32_t id = 0;
        if (rd(env.read, entry - L.saved_r12, &item) && item && rd(env.read, item + L.item_id, &id) && id)
            out->item_id = id, out->flags |= KILN_COST_ITEM;
    }
    uintptr_t stamina = 0, mana = 0;
    if (ctx) {
        rd(env.read, ctx + L.ctx_stamina, &stamina);
        rd(env.read, ctx + L.ctx_mana, &mana);
    }
    if (key) *key = CostKey{stamina, mana};
    if (!(out->flags & KILN_COST_ENTITY) && ctx && env.cand) {
        // the view's component of the cost's own pool first (a stamina cost: Stamina), then the other
        uint32_t e = 0;
        if (out->resource == KILN_COST_MANA) {
            e = match_view(*env.cand, mana, kManaHash, env.get, cache);
            if (!e) e = match_view(*env.cand, stamina, kStaminaHash, env.get, cache);
        } else {
            e = match_view(*env.cand, stamina, kStaminaHash, env.get, cache);
            if (!e) e = match_view(*env.cand, mana, kManaHash, env.get, cache);
        }
        if (e) out->entity = e, out->flags |= KILN_COST_ENTITY;
    }
    return true;
}

// The dispatcher under a guard: `guard` calls fn and says whether it returned (false: it faulted) and how long it took.
template <class Fn, class Rec>
using GuardFn = bool (*)(Fn fn, Rec* rec, void* user, uint64_t* elapsed_ns);

constexpr uint64_t kSlowNs = 200000;  // 0.2 ms: a dispatcher call over it is counted (and logged by the caller)

// Runs the cost dispatcher on `r` and writes a changed amount into the result. Returns true when it wrote. *game_reads
// (optional): the amount the game reads now (the handler's, or the game's own when it faulted or nothing was written).
inline bool cost_dispatch(KilnCostFn fn, void* user, GuardFn<KilnCostFn, KilnCostRead> guard, KilnCostRead* r, uintptr_t result,
                          const CostLayout& L, WriteFn write, Counters& c, int32_t* game_reads = nullptr) {
    c.cost_seen.fetch_add(1, std::memory_order_relaxed);
    if (r->flags & KILN_COST_PAYMENT) c.cost_payments.fetch_add(1, std::memory_order_relaxed);
    if (!(r->flags & KILN_COST_ENTITY)) c.cost_no_entity.fetch_add(1, std::memory_order_relaxed);
    uint64_t ns = 0;
    const KilnCostRead before = *r;
    if (game_reads) *game_reads = before.game_amount;
    if (!guard(fn, r, user, &ns)) {
        c.faults.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    if (ns > kSlowNs) c.slow.fetch_add(1, std::memory_order_relaxed);
    if (r->amount == before.game_amount) return false;
    const int32_t v = r->amount;
    if (!write(result + L.value, &v, sizeof v)) return false;
    c.cost_changed.fetch_add(1, std::memory_order_relaxed);
    if (game_reads) *game_reads = v;
    return true;
}

// ---- one answer for the check and the payment ----
// The can-afford check reads an action's costs before it starts and the payer reads them again at its PayUsageCost
// event, both through the reader. So that a player is never charged differently from what was checked (a handler that
// answers the two reads differently, one that rolls a chance, an attribute that changed in between), the check's
// answer is kept per (the view's pools, config, game amount) and the payment of the same cost within kShareMs takes it
// without running the handlers again. A payment with no such check (a creature's, a sequence that does not check, a
// later tick of a long channel) runs the handlers itself. Many job threads write and read at once: each slot is a
// seqlock whose writers take it with a compare-exchange (a reader never sees a torn answer).
constexpr uint64_t kShareMs = 5000;

class CheckMemo {
public:
    static constexpr uint32_t kSlots = 256;

    void put(const CostKey& k, uint32_t config, int32_t game, int32_t amount, uint64_t now_ms) {
        if (!k.known()) return;
        Slot& s = slot(k, config);
        uint64_t q = 0;
        for (int attempt = 0;; ++attempt) {  // two checks of colliding costs at once: the second waits out the first's stores
            q = s.seq.load(std::memory_order_relaxed);
            if (!(q & 1) && s.seq.compare_exchange_weak(q, q + 1, std::memory_order_acquire)) break;
            if (attempt == 256) return;
        }
        // release stores, acquire loads (no fences: TSan models them): a reader that sees one of these sees the odd
        // sequence too, and tries again
        constexpr auto rel = std::memory_order_release;
        s.stamina.store(k.stamina, rel);
        s.mana.store(k.mana, rel);
        s.config.store(config, rel);
        s.game.store(game, rel);
        s.amount.store(amount, rel);
        s.at.store(now_ms, rel);
        s.gen.store(gen_.load(std::memory_order_relaxed), rel);
        s.seq.store(q + 2, rel);
    }

    // The amount the last check of this cost answered, when it is recent and of the current dispatcher.
    bool get(const CostKey& k, uint32_t config, int32_t game, uint64_t now_ms, int32_t* amount) const {
        if (!k.known()) return false;
        const Slot& s = slot(k, config);
        for (int attempt = 0; attempt < 4; ++attempt) {
            const uint64_t a = s.seq.load(std::memory_order_acquire);
            if (a == 0) return false;
            if (a & 1) continue;
            constexpr auto acq = std::memory_order_acquire;
            const bool same = s.stamina.load(acq) == k.stamina && s.mana.load(acq) == k.mana && s.config.load(acq) == config &&
                              s.game.load(acq) == game && s.gen.load(acq) == gen_.load(std::memory_order_relaxed);
            const uint64_t at = s.at.load(acq);
            const int32_t v = s.amount.load(acq);
            if (s.seq.load(std::memory_order_relaxed) != a) continue;
            if (!same || now_ms < at || now_ms - at > kShareMs) return false;
            *amount = v;
            return true;
        }
        return false;
    }

    // A new dispatcher: earlier answers are not its answers.
    void forget() { gen_.fetch_add(1, std::memory_order_relaxed); }

private:
    struct Slot {
        std::atomic<uint64_t> seq{0};
        std::atomic<uintptr_t> stamina{0}, mana{0};
        std::atomic<uint32_t> config{0}, gen{0};
        std::atomic<int32_t> game{0}, amount{0};
        std::atomic<uint64_t> at{0};
    };
    static uint32_t index(const CostKey& k, uint32_t config) {
        uint64_t h = (k.stamina ^ (k.mana * 0x9e3779b97f4a7c15ull)) * 0xff51afd7ed558ccdull ^ config;
        h ^= h >> 29;
        return static_cast<uint32_t>(h) & (kSlots - 1);
    }
    Slot& slot(const CostKey& k, uint32_t config) { return slots_[index(k, config)]; }
    const Slot& slot(const CostKey& k, uint32_t config) const { return slots_[index(k, config)]; }
    Slot slots_[kSlots];
    std::atomic<uint32_t> gen_{0};
};

// The cost link after cost_read: a payment that follows a check of the same cost (CheckMemo) takes the check's answer;
// any other read runs the dispatcher, and a check keeps what the game reads now for its payment. Returns true when the
// result was changed.
inline bool cost_link(KilnCostFn fn, void* user, GuardFn<KilnCostFn, KilnCostRead> guard, KilnCostRead* r, const CostKey& key,
                      uintptr_t result, const CostLayout& L, WriteFn write, Counters& c, CheckMemo& memo, uint64_t now_ms) {
    if (r->flags & KILN_COST_PAYMENT) {
        int32_t checked = 0;
        if (memo.get(key, r->config_id, r->game_amount, now_ms, &checked)) {
            c.cost_shared.fetch_add(1, std::memory_order_relaxed);
            c.cost_payments.fetch_add(1, std::memory_order_relaxed);
            if (checked == r->game_amount) return false;
            if (!write(result + L.value, &checked, sizeof checked)) return false;
            c.cost_changed.fetch_add(1, std::memory_order_relaxed);
            return true;
        }
        return cost_dispatch(fn, user, guard, r, result, L, write, c);
    }
    int32_t reads = r->game_amount;
    const bool wrote = cost_dispatch(fn, user, guard, r, result, L, write, c, &reads);
    memo.put(key, r->config_id, r->game_amount, reads, now_ms);
    return wrote;
}

// ---- regeneration ----
struct RegenLayout {
    int64_t ret_slot = 0;       // rsp + this at the site: the return address into the calling program
    uintptr_t ret[5] = {};      // KILN_REGEN_* -> the return address of that pool's program's call (0: unresolved)
};

inline uint32_t pool_of(const RegenLayout& L, uintptr_t ret) {
    if (!ret) return 0;
    for (uint32_t p = KILN_REGEN_HEALTH; p <= KILN_REGEN_BODY_HEAT; ++p)
        if (L.ret[p] == ret) return p;
    return 0;
}

// What the game's accumulator can take in one step: its whole points go through a truncating float-to-int32, so a
// step (rate x seconds) is kept within 2^30 points (what a 32-bit pool can be changed by in one add).
constexpr float kStepLimit = 1073741824.0f;

// The rate the game multiplies by the step's seconds, from the rate a handler set (a NaN = the game's own rate), kept to
// what the ramp can represent: 0 to the limit. The ramp only fills: each program adds the accumulator's whole points once
// it reaches 1 (`comiss acc, 1.0; jb`, health, stamina, mana and body heat alike) and resets it only when the pool drops,
// so a negative rate would drain nothing and leave a debt that holds regeneration back after the handler stops.
inline float rate_of(float rate, float seconds, float game_rate) {
    if (std::isnan(rate)) return game_rate;
    const float limit = kStepLimit / seconds;
    if (rate > limit) return limit;
    if (!(rate > 0.0f)) return 0.0f;
    return rate;
}

// One ramp step at the rate site (xmm2 = the game's rate per second, xmm1 = the step's seconds). Returns true and sets
// *new_rate when the dispatcher changed the rate; false leaves the game's.
inline bool regen_dispatch(KilnRegenFn fn, void* user, GuardFn<KilnRegenFn, KilnRegenStep> guard, uint32_t entity, uint32_t pool,
                           float rate, float seconds, Counters& c, float* new_rate) {
    if (!(seconds > 0.0f) || !std::isfinite(seconds) || !std::isfinite(rate)) return false;
    KilnRegenStep s{};
    s.size = sizeof s;
    s.entity = entity;
    s.pool = pool;
    s.game_rate = rate;
    s.rate = rate;
    s.seconds = seconds;
    c.regen_seen.fetch_add(1, std::memory_order_relaxed);
    uint64_t ns = 0;
    if (!guard(fn, &s, user, &ns)) {
        c.faults.fetch_add(1, std::memory_order_relaxed);
        return false;
    }
    if (ns > kSlowNs) c.slow.fetch_add(1, std::memory_order_relaxed);
    if (std::isnan(s.rate)) return false;  // NaN: the game's own rate
    uint32_t a = 0, b = 0;
    std::memcpy(&a, &s.rate, 4);
    std::memcpy(&b, &rate, 4);
    if (a == b) return false;  // unchanged, bit for bit: the game's own step
    *new_rate = rate_of(s.rate, seconds, rate);
    c.regen_changed.fetch_add(1, std::memory_order_relaxed);
    return true;
}

}  // namespace kc::res
