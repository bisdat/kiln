// SPDX-License-Identifier: MIT
// gate: raw-function reads return-address anchors (combat/CostPayFirst, CostPayLast, RegenRet*) only to compare them with a stack slot; nothing is called or hooked through them
// gate: binder creatureState (kiln.combat.resources, 0.2.0-dev.32.37: two mid links, the cost reader's exit writes the decided cost into the game's result and the regeneration ramp's rate tap replaces the rate per second in xmm2, decided by Kiln.Combat's handlers, not game data a mod writes)
// kiln.combat.resources (native/core/abi/services/kiln_combat_resources.h; Kiln.Combat's Combat.OnCost and
// Combat.OnRegen): the game's usage costs and regeneration rates. Published by kiln-combat.dll next to kiln.combat.
//
// sigdb features combat.cost and combat.regen_rate (sigdb/symbols/server.d/combat-costregen.json) give the two sites,
// the cost reader's frame slots, the payer's call run and each regeneration program's call into the ramp;
// costregen_core.h is what the links do (host-tested). The links go in through kiln.gate.functions the first time a
// dispatcher is set (checked: no game thread inside the bytes they replace), never before, and stay for the process;
// with no dispatcher each one returns after one atomic load.
#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include "costregen_core.h"
#include "game_functions/combat.g.h"
#include "game_functions/world.g.h"
#include "kiln_api.h"
#include "services/kiln_caps.h"
#include "services/kiln_client.h"
#include "services/kiln_combat_resources.h"
#include "services/kiln_players.h"

namespace kc::res {
void boot(const KilnApi* api, KilnOwner owner);
}  // namespace kc::res

namespace {
using namespace kc::res;
namespace gf = kiln::gate::functions;

struct CostDispatch {
    KilnCostFn fn;
    void* user;
};
struct RegenDispatch {
    KilnRegenFn fn;
    void* user;
};

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
const KilnPlayersApi* g_players = nullptr;
const KilnClientApi* g_client = nullptr;
CostLayout g_cost;
RegenLayout g_regen;
uint32_t g_regen_pools = 0;
bool g_cost_available = false, g_regen_available = false;
std::atomic<bool> g_cost_installed{false}, g_regen_installed{false};
std::atomic<const CostDispatch*> g_cost_fn{nullptr};
std::atomic<const RegenDispatch*> g_regen_fn{nullptr};
Counters g_c;
Candidates g_cand;
CheckMemo g_memo;  // the checks' answers, for their payments (one answer per cost)
std::mutex g_mu;             // installation, the detail text, the candidate parts
std::string g_cost_detail, g_regen_detail;
Candidate g_server_part[kMaxCandidates];  // under g_mu
uint32_t g_server_n = 0;
Candidate g_client_part{};                // under g_mu
uint64_t g_players_seq = ~0ull;            // tick thread
uintptr_t g_players_world = 0;             // tick thread
thread_local PayerCache t_cache;
LARGE_INTEGER g_freq{};

constexpr char kCostRow[] = "combat.cost";
constexpr char kRegenRow[] = "combat.regen_rate";

void logf(int32_t level, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (static_cast<size_t>(n) >= sizeof buf) n = sizeof buf - 1;
    g_api->log(g_owner, level, KilnStr{buf, static_cast<size_t>(n)});
}
#define LOGW(...) logf(KILN_LOG_WARN, "resources: " __VA_ARGS__)
#define LOGI(...) logf(KILN_LOG_INFO, "resources: " __VA_ARGS__)

// ---- guarded memory and dispatcher calls (no C++ object with a destructor in a __try frame) ----
bool seh_read(uintptr_t at, void* out, size_t n) {
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(at), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
bool seh_write(uintptr_t at, const void* in, size_t n) {
    __try {
        std::memcpy(reinterpret_cast<void*>(at), in, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
uint64_t elapsed(const LARGE_INTEGER& a, const LARGE_INTEGER& b) {
    return g_freq.QuadPart ? static_cast<uint64_t>((b.QuadPart - a.QuadPart) * 1000000000.0 / g_freq.QuadPart) : 0;
}
bool guarded_cost(KilnCostFn fn, KilnCostRead* r, void* user, uint64_t* ns) {
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    bool ok = true;
    __try {
        fn(r, user);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    QueryPerformanceCounter(&b);
    *ns = elapsed(a, b);
    return ok;
}
bool guarded_regen(KilnRegenFn fn, KilnRegenStep* s, void* user, uint64_t* ns) {
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    bool ok = true;
    __try {
        fn(s, user);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    QueryPerformanceCounter(&b);
    *ns = elapsed(a, b);
    return ok;
}

uint32_t entity_of_ctx(uintptr_t ctx) {
    if (!ctx) return 0;
    uint32_t id = 0;
    const auto r = gf::world::currentEntityId::call(g_owner, reinterpret_cast<void*>(ctx), &id);
    return (r.ok() && r.value) ? *static_cast<uint32_t*>(r.value) : 0;
}

uintptr_t get_comp(uintptr_t world, uint32_t hash, uint32_t entity) {
    if (!world || !entity) return 0;
    struct {
        void* ptr;
        uint64_t size;
    } s{};
    if (!gf::world::getComponent::call(g_owner, &s, reinterpret_cast<void*>(world), hash, entity).ok()) return 0;
    return reinterpret_cast<uintptr_t>(s.ptr);
}

void log_after(uint64_t faults, uint64_t slow) {
    const uint64_t f2 = g_c.faults.load(std::memory_order_relaxed), s2 = g_c.slow.load(std::memory_order_relaxed);
    if (f2 != faults && f2 <= 3) LOGW("a dispatcher faulted (fault %llu): the game's value stood", static_cast<unsigned long long>(f2));
    if (s2 != slow && s2 <= 5) LOGW("a dispatcher took over 0.2 ms (slow call %llu)", static_cast<unsigned long long>(s2));
}

// ---- the links (the game's job workers) ----
void on_cost(const gf::combat::costReader::tap_costResult::Event& ev) {
    const CostDispatch* d = g_cost_fn.load(std::memory_order_acquire);
    if (!d) return;
    CostEnv env;
    env.L = &g_cost, env.read = &seh_read, env.entity_of_ctx = &entity_of_ctx, env.get = &get_comp, env.cand = &g_cand;
    KilnCostRead r;
    CostKey key;
    const uintptr_t result = reinterpret_cast<uintptr_t>(ev.result);
    if (!cost_read(result, reinterpret_cast<uintptr_t>(ev.frameBase), env, t_cache, &r, &key)) return;
    const uint64_t faults = g_c.faults.load(std::memory_order_relaxed), slow = g_c.slow.load(std::memory_order_relaxed);
    cost_link(d->fn, d->user, &guarded_cost, &r, key, result, g_cost, &seh_write, g_c, g_memo, GetTickCount64());
    log_after(faults, slow);
}

void on_regen(gf::combat::regenRamp::tap_regenRate::ModifyEvent& ev) {
    const RegenDispatch* d = g_regen_fn.load(std::memory_order_acquire);
    if (!d) return;
    uintptr_t ret = 0;
    if (!seh_read(reinterpret_cast<uintptr_t>(ev.stackPtr) + static_cast<uintptr_t>(g_regen.ret_slot), &ret, sizeof ret)) return;
    const uint32_t pool = pool_of(g_regen, ret);
    if (!pool) {
        g_c.regen_unkeyed.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const uint32_t e = entity_of_ctx(reinterpret_cast<uintptr_t>(ev.programCtx));
    if (!e) return;
    const uint64_t faults = g_c.faults.load(std::memory_order_relaxed), slow = g_c.slow.load(std::memory_order_relaxed);
    float rate = ev.ratePerSecond;
    if (regen_dispatch(d->fn, d->user, &guarded_regen, e, pool, ev.ratePerSecond, ev.deltaSeconds, g_c, &rate)) ev.ratePerSecond = rate;
    log_after(faults, slow);
}

// ---- who pays: the server world's players (its Pre) and the client's local player (the client world's Pre) ----
void publish_locked() {
    Candidate all[kMaxCandidates];
    uint32_t n = 0;
    for (uint32_t i = 0; i < g_server_n && n < kMaxCandidates; ++i) all[n++] = g_server_part[i];
    if (g_client_part.world && g_client_part.entity && n < kMaxCandidates) all[n++] = g_client_part;
    g_cand.publish(all, n);
}

void KILN_CALL on_server_pre(const KilnTickInfo*, void*) {
    if (!g_cost_fn.load(std::memory_order_relaxed) || !g_players || !g_players->list) return;
    const uintptr_t w = g_api->server_world ? g_api->server_world() : 0;
    const uint64_t seq = g_players->last_seq ? g_players->last_seq() : 0;
    if (w == g_players_world && seq == g_players_seq) return;
    static KilnPlayer list[KILN_PLAYERS_MAX_SLOTS];  // tick thread only
    uint32_t count = 0;
    for (auto& p : list) p.size = sizeof(KilnPlayer);
    const KilnResult rc = w ? g_players->list(KILN_PLAYERS_LIST_IN_GAME, list, KILN_PLAYERS_MAX_SLOTS, &count) : KILN_OK;
    if (rc != KILN_OK && rc != KILN_ERR_BUFFER_TOO_SMALL) return;
    if (count > KILN_PLAYERS_MAX_SLOTS) count = KILN_PLAYERS_MAX_SLOTS;
    std::lock_guard lock(g_mu);
    g_server_n = 0;
    for (uint32_t i = 0; w && i < count && g_server_n < kMaxCandidates; ++i)
        if (list[i].entity && list[i].state != KILN_PLAYER_LEAVING) g_server_part[g_server_n++] = Candidate{w, list[i].entity};
    publish_locked();
    g_players_world = w, g_players_seq = seq;
}

void KILN_CALL on_client_pre(const KilnTickInfo*, void*) {
    if (!g_cost_fn.load(std::memory_order_relaxed) || !g_client || !g_client->state || !g_client->client_world) return;
    KilnClientState st{};
    st.size = sizeof st;
    const uintptr_t w = g_client->client_world();
    const uint32_t e = (g_client->state(&st) == KILN_OK && (st.flags & KILN_CLIENT_LOCAL_PLAYER)) ? st.local_player : 0;
    if (w == g_client_part.world && e == g_client_part.entity) return;  // the main thread is the only writer
    std::lock_guard lock(g_mu);
    g_client_part = Candidate{w, e};
    publish_locked();
}

// ---- installation (tick thread, under g_mu) ----
bool install_cost() {
    if (g_cost_installed.load()) return true;
    gf::Subscription s = gf::combat::costReader::tap_costResult::observe<&on_cost>(g_owner, 0, KILN_GF_SUB_CHECKED, "combat/CostResult");
    if (!s) {
        LOGW("the cost link failed (status %d)", static_cast<int>(s.status()));
        g_cost_detail = "the mid link at the cost reader's exit could not be installed (kiln.log)";
        return false;
    }
    (void)s.detach();  // kept for the process (revoked with the owner)
    if (g_client && g_client->subscribe_tick) {
        KilnHandle h = 0;
        g_client->subscribe_tick(g_owner, KILN_TICK_PRE, &on_client_pre, nullptr, &h);
    }
    g_cost_installed.store(true);
    LOGI("cost link in at %p", reinterpret_cast<void*>(gf::combat::costReader::tap_costResult::address()));
    return true;
}

bool install_regen() {
    if (g_regen_installed.load()) return true;
    gf::Subscription s = gf::combat::regenRamp::tap_regenRate::modify<&on_regen>(g_owner, 0, KILN_GF_SUB_CHECKED, "combat/RegenRate");
    if (!s) {
        LOGW("the regeneration link failed (status %d)", static_cast<int>(s.status()));
        g_regen_detail = "the mid link in the regeneration ramp could not be installed (kiln.log)";
        return false;
    }
    (void)s.detach();
    g_regen_installed.store(true);
    LOGI("regeneration link in at %p (pools 0x%x)", reinterpret_cast<void*>(gf::combat::regenRamp::tap_regenRate::address()),
         g_regen_pools);
    return true;
}

// ---- the table ----
KilnResult KILN_CALL t_set_cost(KilnCostFn fn, void* user) {
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    if (!g_cost_available) return KILN_ERR_UNAVAILABLE;
    g_memo.forget();  // the answers so far were another dispatcher's
    if (!fn) {
        g_cost_fn.store(nullptr, std::memory_order_release);
        return KILN_OK;
    }
    std::lock_guard lock(g_mu);
    if (!install_cost()) return KILN_ERR_UNAVAILABLE;
    // kept for the process: a read in flight may still use the one it loaded (dispatchers change a handful of times)
    g_cost_fn.store(new CostDispatch{fn, user}, std::memory_order_release);
    g_players_seq = ~0ull;  // list the players at the next Pre
    return KILN_OK;
}

KilnResult KILN_CALL t_set_regen(KilnRegenFn fn, void* user) {
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    if (!g_regen_available) return KILN_ERR_UNAVAILABLE;
    if (!fn) {
        g_regen_fn.store(nullptr, std::memory_order_release);
        return KILN_OK;
    }
    std::lock_guard lock(g_mu);
    if (!install_regen()) return KILN_ERR_UNAVAILABLE;
    g_regen_fn.store(new RegenDispatch{fn, user}, std::memory_order_release);
    return KILN_OK;
}

KilnResult KILN_CALL t_status(KilnResourcesStatus* out) {
    if (!out || out->size < sizeof(KilnResourcesStatus)) return KILN_ERR_INVALID_ARGUMENT;
    *out = KilnResourcesStatus{};
    out->size = sizeof *out;
    out->cost_available = g_cost_available, out->cost_installed = g_cost_installed.load();
    out->cost_dispatcher = g_cost_fn.load() != nullptr;
    out->regen_available = g_regen_available, out->regen_installed = g_regen_installed.load();
    out->regen_dispatcher = g_regen_fn.load() != nullptr;
    out->regen_pools = g_regen_pools;
    out->cost_seen = g_c.cost_seen.load(), out->cost_changed = g_c.cost_changed.load();
    out->cost_payments = g_c.cost_payments.load(), out->cost_no_entity = g_c.cost_no_entity.load();
    out->cost_shared = g_c.cost_shared.load();
    out->regen_seen = g_c.regen_seen.load(), out->regen_changed = g_c.regen_changed.load();
    out->regen_unkeyed = g_c.regen_unkeyed.load();
    out->faults = g_c.faults.load(), out->slow = g_c.slow.load();
    std::lock_guard lock(g_mu);
    std::string d = g_cost_detail;
    if (!g_regen_detail.empty()) d += (d.empty() ? "" : "; ") + g_regen_detail;
    std::snprintf(out->detail, sizeof out->detail, "%s", d.c_str());
    return KILN_OK;
}

const KilnCombatResourcesApi kTable = {{sizeof(KilnCombatResourcesApi), KILN_COMBAT_RESOURCES_VERSION}, &t_set_cost, &t_set_regen,
                                       &t_status};

// ---- resolve (boot) ----
bool cst(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }
uintptr_t sym(const char* name) {
    uintptr_t a = 0;
    return g_api->symbol(KilnStr{name, std::strlen(name)}, &a) == KILN_OK ? a : 0;
}

bool resolve_cost(std::string* why) {
    if (!g_api->feature(KilnStr{kCostRow, sizeof kCostRow - 1}))
        return *why = "sigdb combat.cost did not resolve on this build (the cost reader, its exit or the payer's reads)", false;
    static const char* const kNames[] = {"combat/cost.rbp",        "combat/cost.pushes",       "combat/cost.config_home",
                                         "combat/cost.config",     "combat/cost.ctx",          "combat/cost.ctx_stamina",
                                         "combat/cost.ctx_mana",   "combat/cost.saved_rdi",    "combat/cost.saved_r12",
                                         "combat/cost.item_id",    "combat/cost.value",        "combat/cost.id_stamina",
                                         "combat/cost.id_mana",    "combat/cost.id_fuel",      "combat/cost.id_fuel_charges",
                                         "combat/cost.id_special"};
    int64_t v[16] = {};
    for (int i = 0; i < 16; ++i)
        if (!cst(kNames[i], &v[i])) return *why = std::string("sigdb constant ") + kNames[i] + " is missing", false;
    const int64_t rbp_disp = static_cast<int8_t>(static_cast<uint8_t>(v[0]));  // lea rbp, [rsp + disp8]
    g_cost.entry_from_rbp = v[1] - rbp_disp;
    g_cost.config = v[3], g_cost.ctx = v[4], g_cost.ctx_stamina = v[5], g_cost.ctx_mana = v[6];
    g_cost.saved_rdi = v[7], g_cost.saved_r12 = v[8], g_cost.item_id = v[9], g_cost.value = v[10];
    for (int r = KILN_COST_STAMINA; r <= KILN_COST_SPECIAL; ++r) g_cost.ids[r] = static_cast<uint32_t>(v[10 + r]);
    // the config id is r9's home and the view the 5th argument: both above the entry rsp, 8 bytes apart
    if (g_cost.config != g_cost.entry_from_rbp + v[2] || g_cost.ctx != g_cost.config + static_cast<int64_t>(sizeof(uint64_t)) ||
        g_cost.saved_rdi <= 0 || g_cost.saved_r12 <= g_cost.saved_rdi || g_cost.saved_r12 > v[1])
        return *why = "the cost reader's frame on this build is not the layout kiln.combat.resources reads", false;
    g_cost.pay_first = sym("combat/CostPayFirst"), g_cost.pay_last = sym("combat/CostPayLast");
    if (!g_cost.pay_first || g_cost.pay_last < g_cost.pay_first || !gf::combat::costReader::tap_costResult::is_resolved() ||
        !gf::world::currentEntityId::is_resolved() || !gf::world::getComponent::is_resolved())
        return *why = "a site of combat.cost is missing (the reader's exit, the payer's reads, CurrentEntityId or GetComponent)", false;
    return true;
}

bool resolve_regen(std::string* why) {
    if (!g_api->feature(KilnStr{kRegenRow, sizeof kRegenRow - 1}))
        return *why = "sigdb combat.regen_rate did not resolve on this build (the regeneration ramp or its rate site)", false;
    int64_t frame = 0, pushes = 0;
    if (!cst("combat/regen.frame", &frame) || !cst("combat/regen.pushes", &pushes) || frame <= 0 || pushes <= 0)
        return *why = "sigdb constant combat/regen.frame or combat/regen.pushes is missing", false;
    g_regen.ret_slot = frame + pushes;
    static const char* const kRet[5] = {nullptr, "combat/RegenRetHealth", "combat/RegenRetStamina", "combat/RegenRetMana",
                                        "combat/RegenRetBodyHeat"};
    g_regen_pools = 0;
    for (uint32_t p = KILN_REGEN_HEALTH; p <= KILN_REGEN_BODY_HEAT; ++p)
        if ((g_regen.ret[p] = sym(kRet[p])) != 0) g_regen_pools |= 1u << p;
    if (!g_regen_pools || !gf::combat::regenRamp::tap_regenRate::is_resolved() || !gf::world::currentEntityId::is_resolved())
        return *why = "a site of combat.regen_rate is missing (the rate site, every pool's program call, or CurrentEntityId)", false;
    return true;
}

void report(const char* row, size_t len, bool ok, const std::string& detail, const char* what) {
    const auto* caps = static_cast<const KilnCapsApi*>(g_api->service(KilnStr{KILN_CAPS_SERVICE, std::strlen(KILN_CAPS_SERVICE)}, 1));
    if (!caps || !caps->report) return;
    const std::string text = ok ? what : detail;
    caps->report(g_owner, KilnStr{row, len}, ok ? KILN_CAP_AVAILABLE : KILN_CAP_UNAVAILABLE,
                 ok ? KILN_CAP_REASON_NONE : KILN_CAP_REASON_SYMBOL_MISSING, KilnStr{text.data(), text.size()});
}

}  // namespace

namespace kc::res {

void boot(const KilnApi* api, KilnOwner owner) {
    g_api = api;
    g_owner = owner;
    gf::bind_from(api);
    QueryPerformanceFrequency(&g_freq);
    g_players = static_cast<const KilnPlayersApi*>(api->service(KilnStr{KILN_PLAYERS_SERVICE, std::strlen(KILN_PLAYERS_SERVICE)}, 1));
    g_client = static_cast<const KilnClientApi*>(api->service(KilnStr{KILN_CLIENT_SERVICE, std::strlen(KILN_CLIENT_SERVICE)}, 1));
    {
        std::lock_guard lock(g_mu);
        g_cost_available = resolve_cost(&g_cost_detail);
        g_regen_available = resolve_regen(&g_regen_detail);
    }
    if (g_cost_available)
        LOGI("cost reader resolved (entry rbp%+lld, config rbp%+lld, payer reads %p..%p); its link goes in with the first handler",
             static_cast<long long>(g_cost.entry_from_rbp), static_cast<long long>(g_cost.config),
             reinterpret_cast<void*>(g_cost.pay_first), reinterpret_cast<void*>(g_cost.pay_last));
    else
        LOGI("costs off: %s", g_cost_detail.c_str());
    if (g_regen_available)
        LOGI("regeneration ramp resolved (pools 0x%x); its link goes in with the first handler", g_regen_pools);
    else
        LOGI("regeneration off: %s", g_regen_detail.c_str());
    report(kCostRow, sizeof kCostRow - 1, g_cost_available, g_cost_detail,
           "the game's usage costs (stamina, mana, fuel, special ability) can be read and changed");
    report(kRegenRow, sizeof kRegenRow - 1, g_regen_available, g_regen_detail,
           "the regeneration rate of health, stamina, mana and body heat can be read and changed");
    KilnHandle h = 0;
    api->subscribe_tick(owner, KILN_TICK_PRE, &on_server_pre, nullptr, &h);
    // published even when off: set_*_dispatcher answers UNAVAILABLE and status says why
    api->register_service(owner, KilnStr{KILN_COMBAT_RESOURCES_SERVICE, std::strlen(KILN_COMBAT_RESOURCES_SERVICE)}, &kTable);
}

}  // namespace kc::res
