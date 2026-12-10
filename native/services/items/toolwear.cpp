// SPDX-License-Identifier: MIT
// gate: binder toolwear (kiln.toolwear: per-use debits counted per rule owner as the Gate's event:ToolWear, lock-free; the registry band is G11's items.toolWear back-end; rules stay gen-0 owned layers)
// kiln.toolwear's hooks (toolwear.h has what they decide): a detour of WearItem that acts at the weapon site of
// durability_loss, a mid hook at the call of WearDelta after a projectile spawn, and a detour of WearDelta that only
// looks: it sees the debit the spawn site armed on this thread and passes every other call on untouched (Kiln's own
// costs call WearDelta in their own programs; the torch burndown has its own caller).
//
// Each hook runs inside a game program, on whichever thread the scheduler gave it. The original is called exactly once
// on every path, with the game's own arguments unless every check of toolwear.h passed. A fault in Kiln's part turns the
// hooks off for this process (they keep forwarding) and lowers items.tool_wear_debit; the game's call still happens.
#include "toolwear.h"

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <cstring>

#include "engine.h"
#include "game_functions/items.g.h"
#include "game_functions/world.g.h"
#include "instances.h"
#include "kiln_api.h"
#include "services/kiln_caps.h"
#include "services/kiln_world.h"
#include "xfer.h"
#include "../../core/src/gate_events.h"

namespace kitems {
uint64_t current_step();
}

namespace kitems::toolwear {
namespace {

namespace gf = kiln::gate::functions;

State g;  // static storage: the queue is large
thread_local Frame t_frame;
thread_local bool t_tw_gf_faulted = false;

constexpr size_t kCallDepth = 4;
struct HitSlot {
    uint32_t item_entity = 0;
    void* env = nullptr;
    HitPending pending{};
};
struct DeltaSlot {
    void* durability = nullptr;
    void* env = nullptr;
    Frame active{};
    bool ours = false;
};
thread_local HitSlot t_hit_stack[kCallDepth];
thread_local size_t t_hit_depth = 0;
thread_local size_t t_hit_overflow = 0;
thread_local DeltaSlot t_delta_stack[kCallDepth];
thread_local size_t t_delta_depth = 0;
thread_local size_t t_delta_overflow = 0;

const KilnApi* g_api = nullptr;
uint64_t g_owner = 0;
std::atomic<bool> g_installed{false}, g_faulted{false};
char g_why[160] = "not installed";
std::mutex g_why_mu;  // status is any-thread; activation/program verification can replace the reason on tick
std::atomic<uint32_t> g_thread_ids[8] = {};
std::atomic<uint32_t> g_threads{0};

KilnStr str(const char* s) { return KilnStr{s, std::strlen(s)}; }

// The distinct threads the hooks ran on (the proof that they are worker-safe needs more than one): lock-free, up to 8.
void seen_thread() {
    const uint32_t id = GetCurrentThreadId();
    for (auto& slot : g_thread_ids) {
        uint32_t have = slot.load(std::memory_order_relaxed);
        if (have == id) return;
        if (have == 0) {
            if (slot.compare_exchange_strong(have, id)) {
                g_threads.fetch_add(1, std::memory_order_relaxed);
                return;
            }
            if (have == id) return;
        }
    }
}

// Off for this process. Called from a hook that faulted: no allocation; the log line and the capability row are
// written by the next tick (status() says faulted, items.cpp's Pre reports it).
void fault() {
    g.on.store(false, std::memory_order_release);
    g_faulted.store(true, std::memory_order_release);
}

// ---- guarded steps: plain data in and out, no C++ object with a destructor in a frame that has __try ---------------

int32_t guarded_hit_before(uintptr_t caller, uint64_t dur_write, uint32_t actor, uint32_t item_entity, int32_t delta, wear::WearEnv* env,
                           HitPending* p) {
    const bool prev_fault = t_tw_gf_faulted;
    t_tw_gf_faulted = false;
    int32_t out = delta;
    bool seh_ok = false;
    __try {
        out = hit_before(g, caller, dur_write, actor, item_entity, delta, env, p);
        seh_ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        seh_ok = false;
    }
    const bool gf_fault = t_tw_gf_faulted;
    t_tw_gf_faulted = prev_fault;
    if (!seh_ok || gf_fault) {
        *p = HitPending{};
        fault();
        return delta;
    }
    return out;
}

void guarded_hit_after(const HitPending* p, uint64_t dur_write, wear::WearEnv* env) {
    const bool prev_fault = t_tw_gf_faulted;
    t_tw_gf_faulted = false;
    bool seh_ok = false;
    __try {
        hit_after(g, *p, dur_write, env);
        seh_ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        seh_ok = false;
    }
    const bool gf_fault = t_tw_gf_faulted;
    t_tw_gf_faulted = prev_fault;
    if (!seh_ok || gf_fault) fault();
}

void guarded_spawn_before(SpawnRegs* r, Frame* f) {
    const uintptr_t asked = r->r8;
    const bool prev_fault = t_tw_gf_faulted;
    t_tw_gf_faulted = false;
    bool seh_ok = false;
    __try {
        spawn_before(g, *r, f);
        seh_ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        seh_ok = false;
    }
    const bool gf_fault = t_tw_gf_faulted;
    t_tw_gf_faulted = prev_fault;
    if (!seh_ok || gf_fault) {
        r->r8 = asked;
        *f = Frame{};
        fault();
    }
}

bool guarded_delta_before(Frame* f, void* durability, uint32_t notify_actor, wear::WearEnv* env) {
    const bool prev_fault = t_tw_gf_faulted;
    t_tw_gf_faulted = false;
    bool ours = false;
    bool seh_ok = false;
    __try {
        ours = delta_before(f, durability, notify_actor, env);
        seh_ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        seh_ok = false;
    }
    const bool gf_fault = t_tw_gf_faulted;
    t_tw_gf_faulted = prev_fault;
    if (!seh_ok || gf_fault) {
        *f = Frame{};
        fault();
        return false;
    }
    return ours;
}

void guarded_delta_after(Frame* f, void* durability) {
    const bool prev_fault = t_tw_gf_faulted;
    t_tw_gf_faulted = false;
    bool seh_ok = false;
    __try {
        delta_after(g, f, durability);
        seh_ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        seh_ok = false;
    }
    const bool gf_fault = t_tw_gf_faulted;
    t_tw_gf_faulted = prev_fault;
    if (!seh_ok || gf_fault) {
        *f = Frame{};
        fault();
    }
}

// ---- the hooks --------------------------------------------------------------------------------------------------------

void on_wear_item_before(gf::items::wearItem::BeforeEvent& ev) {
    if (ev.cancelled()) return;
    HitPending p{};
    if (g.on.load(std::memory_order_acquire)) {
        seen_thread();
        ev.delta = guarded_hit_before(ev.caller(), ev.durabilityWrite, ev.actor, ev.itemEntity, ev.delta,
                                      static_cast<wear::WearEnv*>(ev.env), &p);
    }
    if (t_hit_overflow > 0 || t_hit_depth >= kCallDepth) {
        ++t_hit_overflow;
    } else {
        t_hit_stack[t_hit_depth++] = HitSlot{ev.itemEntity, ev.env, p};
    }
}

void on_wear_item_after(gf::items::wearItem::AfterEvent& ev) {
    if (t_hit_overflow > 0) {
        --t_hit_overflow;
        return;
    }
    if (t_hit_depth == 0) return;
    const HitSlot& top = t_hit_stack[t_hit_depth - 1];
    if (top.item_entity != ev.itemEntity || top.env != ev.env) return;
    --t_hit_depth;
    const HitPending p = t_hit_stack[t_hit_depth].pending;
    t_hit_stack[t_hit_depth] = HitSlot{};
    if (!ev.cancelled() && p.applied) guarded_hit_after(&p, ev.durabilityWrite, static_cast<wear::WearEnv*>(ev.env));
}

void on_spawn_call(gf::items::actorSpawnUpdate::tap_spawnWearCall::ModifyEvent& ev) {
    if (!g.on.load(std::memory_order_acquire)) return;
    seen_thread();
    SpawnRegs s{reinterpret_cast<uintptr_t>(ev.durability), 0, static_cast<uint32_t>(ev.delta), ev.actor,
                reinterpret_cast<uintptr_t>(ev.programCtx), ev.durAccessor, reinterpret_cast<uintptr_t>(ev.frameBase),
                reinterpret_cast<uintptr_t>(ev.stackPtr)};
    guarded_spawn_before(&s, &t_frame);
    ev.delta = static_cast<int32_t>(static_cast<uint32_t>(s.r8));  // the only register a rule changes: -1 or -cost, as a 32-bit value
}

void on_wear_delta_before(gf::items::wearDelta::BeforeEvent& ev) {
    if (ev.cancelled()) return;
    if (g.on.load(std::memory_order_acquire)) seen_thread();  // also the calls it only passes on (the torch's burndown runs on workers)
    Frame active = t_frame;
    const bool ours = active.armed && guarded_delta_before(&t_frame, ev.durability, ev.notifyActor, static_cast<wear::WearEnv*>(ev.env));
    if (t_delta_overflow > 0 || t_delta_depth >= kCallDepth) {
        ++t_delta_overflow;
    } else {
        t_delta_stack[t_delta_depth++] = DeltaSlot{ev.durability, ev.env, active, ours};
    }
}

void on_wear_delta_after(gf::items::wearDelta::AfterEvent& ev) {
    if (t_delta_overflow > 0) {
        --t_delta_overflow;
        return;
    }
    if (t_delta_depth == 0) return;
    const DeltaSlot& top = t_delta_stack[t_delta_depth - 1];
    if (top.durability != ev.durability || top.env != ev.env) return;
    --t_delta_depth;
    DeltaSlot slot = t_delta_stack[t_delta_depth];
    t_delta_stack[t_delta_depth] = DeltaSlot{};
    if (!ev.cancelled() && slot.ours) guarded_delta_after(&slot.active, ev.durability);
}

// ---- Ops over the item service's engine ---------------------------------------------------------------------------------

void* op_job_storage(void* job) {
    const auto r = gf::items::jobStorage::call(g_owner, job);
    if (r.status == KILN_GF_ERR_FAULTED) t_tw_gf_faulted = true;
    return r.ok() ? r.value : nullptr;
}
Slice* op_read_other(Slice* out, void* storage, uint64_t accessor, uint32_t entity) {
    PtrSize ps{};
    const auto r = gf::world::readOther::call(g_owner, &ps, storage, accessor, entity);
    if (r.status == KILN_GF_ERR_FAULTED) t_tw_gf_faulted = true;
    if (r.ok()) {
        out->ptr = ps.ptr;
        out->size = ps.size;
    } else {
        out->ptr = nullptr;
        out->size = 0;
    }
    return out;
}
void op_iter_begin(void* ctx, uint64_t* iter, uint32_t size) {
    const auto r = gf::world::iterBegin::call(g_owner, ctx, iter, size);
    if (r.status == KILN_GF_ERR_FAULTED) t_tw_gf_faulted = true;
}
uint16_t* op_component_map_find(void* map, const uint32_t* hash) {
    const auto r = gf::items::componentMapFind::call(g_owner, map, hash);
    if (r.status == KILN_GF_ERR_FAULTED) t_tw_gf_faulted = true;
    return r.ok() ? static_cast<uint16_t*>(r.value) : nullptr;
}
uintptr_t op_server_world() { return g_api->server_world(); }
bool op_capture(uint32_t entity, uint32_t item, uint64_t step, uint32_t* stamp, uint64_t* epoch) {
    return instances_capture(entity, item, step, stamp, epoch);
}
uint64_t op_step() { return current_step(); }
int op_max_index(void* attributes) {
    bool faulted = false;
    const int idx = wear::attribute_index(attributes, E.attr_durability_max, &faulted);
    if (faulted) t_tw_gf_faulted = true;
    return idx;
}

void off(uint32_t reason, const char* why) {
    g.on.store(false, std::memory_order_release);
    {
        std::lock_guard lock(g_why_mu);
        std::snprintf(g_why, sizeof g_why, "%s", why);
    }
    items_log(KILN_LOG_WARN, "tool wear: off: %s", why);
    const auto* caps = static_cast<const KilnCapsApi*>(g_api->service(str(KILN_CAPS_SERVICE), KILN_CAPS_VERSION));
    if (caps && caps->report) caps->report(g_owner, str(wear::kFeature), KILN_CAP_UNAVAILABLE, reason, str(why));
}

}  // namespace

bool install(const KilnApi* api, uint64_t owner) {
    g_api = api;
    g_owner = owner;
    const wear::Facts& f = wear::facts();
    if (!f.ok) {
        std::lock_guard lock(g_why_mu);
        std::snprintf(g_why, sizeof g_why, "%s", f.why);  // wear::resolve said so and lowered the row
        return false;
    }
    if (!gf::items::jobStorage::is_resolved() || !gf::world::readOther::is_resolved() || !gf::world::iterBegin::is_resolved() ||
        !gf::items::componentMapFind::is_resolved() || !gf::items::attrFind::is_resolved() || !E.instances_ok) {
        off(KILN_CAP_REASON_SYMBOL_MISSING, "the item service's reads or item instances are not available on this build");
        return false;
    }
    g.ops = Ops{};
    g.ops.job_storage = &op_job_storage;
    g.ops.read_other = &op_read_other;
    g.ops.iter_begin = &op_iter_begin;
    g.ops.component_map_find = &op_component_map_find;
    g.ops.server_world = &op_server_world;
    g.ops.capture = &op_capture;
    g.ops.step = &op_step;
    g.ops.max_index = &op_max_index;
    g.ops.world_storage = f.world_storage;
    g.ops.storage_kind = f.storage_kind;
    g.ops.registry_components = f.registry_components;
    g.ops.weapon_return = f.weapon_return;
    g.ops.spawn_request_local = f.spawn_request_local;
    g.ops.spawn_durability_local = f.spawn_durability_local;
    g.ops.spawn_request_pide = f.spawn_request_pide;
    g.ops.spawn_iter_base = f.spawn_iter_base;
    g.ops.spawn_itemstate_slot = f.spawn_itemstate_slot;
    {
        std::lock_guard lock(g_why_mu);
        g_why[0] = 0;
    }
    g.on.store(true, std::memory_order_release);  // ready; no game code is intercepted until a rule is requested
    return true;
}

bool activate() {
    // Called only by define on the authoritative tick, before its rule becomes visible to workers.
    if (!g.on.load(std::memory_order_acquire)) return false;
    if (g_installed.load(std::memory_order_acquire)) return true;
    const auto owner = g_owner;
    // The observing detour first: were a later hook to fail, a WearDelta detour that only looks changes nothing.
    // Local subscriptions auto-unsubscribe if any subsequent subscription fails.
    auto s_delta_after = gf::items::wearDelta::after<&on_wear_delta_after>(owner, 0, 0, "items/toolwear-delta-after");
    auto s_delta_before = s_delta_after.ok() ? gf::items::wearDelta::before<&on_wear_delta_before>(owner, 0, 0, "items/toolwear-delta-before")
                                             : gf::Subscription{};
    auto s_item_after = s_delta_before.ok() ? gf::items::wearItem::after<&on_wear_item_after>(owner, 0, 0, "items/toolwear-item-after")
                                            : gf::Subscription{};
    auto s_item_before = s_item_after.ok() ? gf::items::wearItem::before<&on_wear_item_before>(owner, 0, 0, "items/toolwear-item-before")
                                           : gf::Subscription{};
    auto s_spawn = s_item_before.ok() ? gf::items::actorSpawnUpdate::tap_spawnWearCall::modify<&on_spawn_call>(owner, 0, 0, "items/toolwear-spawn")
                                      : gf::Subscription{};
    if (!s_spawn.ok()) {
        off(KILN_CAP_REASON_FAULTED, "a hook of the durability debit could not be placed (kiln.log has the hook registry's reason)");
        return false;
    }
    s_delta_after.detach();
    s_delta_before.detach();
    s_item_after.detach();
    s_item_before.detach();
    s_spawn.detach();
    g_installed.store(true, std::memory_order_release);
    items_log(KILN_LOG_INFO, "tool wear: hooks in (WearItem at the weapon site, the projectile spawn's debit, WearDelta observed)");
    return true;
}

void verify_programs(const void* world_api) {
    static bool done = false;
    if (done || !g_installed.load() || !world_api) return;
    const auto* w = static_cast<const KilnWorldApi*>(world_api);
    if (w->header.size < offsetof(KilnWorldApi, game_program_info) + sizeof(void*) || !w->game_program_find || !w->game_program_info) {
        done = true;  // an older kiln.world: no directory to ask
        return;
    }
    const wear::Facts& f = wear::facts();
    const uintptr_t base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const struct {
        const char* name;
        uintptr_t update;
    } want[] = {{"durability_loss", f.hit_update}, {"actor_spawn_entity", f.spawn_update}};
    for (const auto& p : want) {
        const int32_t index = w->game_program_find(KILN_WORLD_SERVER, str(p.name));
        if (index < 0) return;  // no directory of a server world yet: asked again in the next Pre
        KilnGameProgramInfo info{};
        info.size = sizeof info;
        if (w->game_program_info(KILN_WORLD_SERVER, index, &info) != KILN_OK) return;
        if (info.update_rva != p.update - base) {
            done = true;
            g.on.store(false, std::memory_order_release);
            char why[160];
            std::snprintf(why, sizeof why, "the game's program %s updates at +0x%llx, the debit's signature found +0x%llx", p.name,
                          static_cast<unsigned long long>(info.update_rva), static_cast<unsigned long long>(p.update - base));
            off(KILN_CAP_REASON_SYMBOL_MISSING, why);
            return;
        }
    }
    done = true;
    items_log(KILN_LOG_INFO, "tool wear: durability_loss and actor_spawn_entity are the programs the signatures found");
}

void world_reset() { g.queue.clear(); }

bool set_rule(uint32_t item, int32_t cost) { return g.rules.set(item, cost); }
int32_t rule(uint32_t item) { return g.rules.find(item); }
void set_rule_owner(uint32_t item, uint64_t owner) { g.rules.set_owner(item, owner); }

// ---- the per-use back-end of a registry row (G11) and the Gate's per-use counts (lane G10) ----
bool set_registry_cost(uint32_t item, int32_t cost, uint64_t owner) {
    if (!g.registry.set(item, cost)) return false;
    if (cost >= 0) g.registry.set_owner(item, owner);
    return true;
}
int32_t rules_cost(uint32_t item, uint64_t* owner) { return g.rules.find(item, owner); }
int32_t registry_cost(uint32_t item, uint64_t* owner) { return g.registry.find(item, owner); }
std::string owner_mod(uint64_t owner) {
    if (!owner || !g_api) return {};
    const auto* gi = static_cast<const KilnGateInternalApi*>(
        g_api->service(KilnStr{KILN_GATE_INTERNAL_SERVICE, sizeof KILN_GATE_INTERNAL_SERVICE - 1}, KILN_GATE_INTERNAL_VERSION));
    if (!gi || gi->header.size < offsetof(KilnGateInternalApi, owner_info) + sizeof(void*) || !gi->owner_info) return {};
    KilnGateOwnerInfo info{};
    info.size = sizeof info;
    if (gi->owner_info(owner, &info) != KILN_OK) return {};
    info.mod[sizeof info.mod - 1] = 0;
    return info.mod;
}
int32_t effective_cost(uint32_t item, uint64_t* owner) { return toolwear::effective_cost(g, item, owner); }
uint64_t pending_uses() { return g.uses.pending(); }

// kiln.internal.toolwear v1 (toolwear_internal.h), the table over the back-end above, is published by toolwear_table.cpp beside
// define, whose hook placement its set_registry_cost shares (review-gate-g11b: so its host test covers it)

kiln::gate::events::Kind g_gate_wear("event:ToolWear", {{"debit", KILN_REGISTRY_TYPE_INT}});
bool g_gate_tried = false;
size_t flush_uses() {
    if (!g_gate_tried && g_api) {
        g_gate_tried = true;
        const auto* gi = static_cast<const KilnGateInternalApi*>(
            g_api->service(KilnStr{KILN_GATE_INTERNAL_SERVICE, sizeof KILN_GATE_INTERNAL_SERVICE - 1}, KILN_GATE_INTERNAL_VERSION));
        const auto* gate = static_cast<const KilnGateApi*>(g_api->service(KilnStr{KILN_GATE_SERVICE, sizeof KILN_GATE_SERVICE - 1}, KILN_GATE_VERSION));
        if (gi && gate) g_gate_wear.attach(gi, gate, g_owner);
    }
    return g_gate_wear.attached() ? g_gate_wear.flush(g.uses, 0) : 0;
}

void tick() {
    flush_uses();  // the Gate counts the per-use applications of each owner's rule (lane G10)
    // a fault is said once, here on the tick thread, never in the hook
    static bool told = false;
    if (g_faulted.load(std::memory_order_acquire) && !told) {
        told = true;
        off(KILN_CAP_REASON_FAULTED, "a hook of the durability debit faulted: tool wear rules are off until the game restarts, the game's own debits go on");
    }
}

size_t drain(Change* out, size_t max) {
    size_t n = g.queue.drain(out, max), kept = 0;
    const uint64_t epoch = instances_epoch();
    for (size_t i = 0; i < n; ++i)
        if (out[i].epoch == epoch && out[i].stamp != 0 && instances_peek(out[i].item_entity) == out[i].stamp) out[kept++] = out[i];
    return kept;
}

Status status() {
    Status s;
    s.on = g.on.load(std::memory_order_acquire);
    s.faulted = g_faulted.load(std::memory_order_acquire);
    {
        std::lock_guard lock(g_why_mu);
        std::snprintf(s.why, sizeof s.why, "%s", s.faulted ? "a hook faulted" : g_why);
    }
    s.dropped = g.queue.dropped();
    s.hit_seen = g.hit_seen.load(std::memory_order_relaxed);
    s.hit_applied = g.hit_applied.load(std::memory_order_relaxed);
    s.spawn_seen = g.spawn_seen.load(std::memory_order_relaxed);
    s.spawn_applied = g.spawn_applied.load(std::memory_order_relaxed);
    s.threads = g_threads.load(std::memory_order_relaxed);
    return s;
}

}  // namespace kitems::toolwear
