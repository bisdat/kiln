// SPDX-License-Identifier: MIT
// gate: binder creatureState (animation state holds: per-owner animation graph state overrides, written in kiln.world's After stage on locomotion_animation)
// kiln.creatures: per-owner animation state holds (used by VillagerCombat for downed poses).
//
// In the server world, locomotion_animation is the last program that writes ServerAnimationGraphInput before
// server_to_network_animation_graph_input (which memcmp-copies 568 bytes to NetworkAnimationGraphInput and marks it
// written when any byte differs) and server_update_animation_graph_2. An After stage on locomotion_animation overrides
// ServerAnimationGraphInput.animationStateId for held entities (and bumps retriggerCount once per requested retrigger,
// plus clears animationRootMotionMask if set). Because the write lands before server_to_network_animation_graph_input,
// changes replicate cleanly to clients with zero redundant network traffic while the state stays constant, and dropping
// the hold immediately returns animation control to locomotion_animation on the next step.
//
// Threads: anim_state_set_api, anim_state_get_api, anim_state_pre, anim_state_release_owner and anim_state_world_event
// run on the tick thread (no slice runs: the published snapshot can be swapped). The After stage runs on the slice's
// thread, reading the snapshot through one atomic load. Retired snapshots are freed two publications later.
#include <algorithm>
#include <cstddef>
#include <cstdio>
#include <cstring>

#include "internal.h"
#include "../owner_retire.h"
#include "services/kiln_caps.h"
#include "services/kiln_world.h"

namespace kcr {

namespace {

constexpr char kBodyRow[] = "villagers.combat.body";
constexpr char kProgram[] = "locomotion_animation";
constexpr char kComponent[] = "ServerAnimationGraphInput";
constexpr int32_t kPriority = 1000000;  // Afters run in reverse priority order: runs last, right before replication
constexpr char kNoView[] = "no slot view";

const KilnWorldApi* W = nullptr;
const KilnCapsApi* g_caps = nullptr;

struct Layer {
    KilnOwner owner = 0;
    uint32_t state_id = 0;
    std::shared_ptr<std::atomic<uint8_t>> retrigger_pending;  // non-null & 1: bump retriggerCount once, then 0
};

struct Hold {
    std::vector<Layer> stack;  // stack.back() wins
};

struct Entry {
    KilnEntity entity = 0;
    uint32_t state_id = 0;
    std::shared_ptr<std::atomic<uint8_t>> retrigger_pending;
};

struct Snapshot {
    std::vector<Entry> entries;  // sorted by entity
};

std::atomic<const Snapshot*> g_live{nullptr};
const Snapshot* g_retired[2] = {nullptr, nullptr};

std::unordered_map<KilnEntity, Hold> g_holds;  // tick

bool g_layout_tried = false;
int64_t g_off_state = -1;        // ServerAnimationGraphInput.animationStateId (4 bytes)
int64_t g_off_retrigger = -1;    // ServerAnimationGraphInput.retriggerCount (4 bytes)
int64_t g_off_root_motion = -1;  // ServerAnimationGraphInput.animationRootMotionMask (1 byte, optional)
std::string g_layout_err;

uint32_t g_state = KILN_VILLAGER_BRAINS_OFF;
int g_armed = -1;  // this world: -1 undecided, 0 idle, 1 armed
KilnHandle g_wrap = 0;
int32_t g_list = -1, g_slot = -1;  // ServerAnimationGraphInput in locomotion_animation's descriptor
std::string g_detail = "no animation state holds active";
std::mutex g_detail_mu;

std::atomic<uint64_t> s_slices{0}, s_writes{0}, s_retriggers{0}, s_slot_misses{0};
std::atomic<uint32_t> s_held{0}, s_state{KILN_VILLAGER_BRAINS_OFF};

void set_detail(std::string text) {
    std::lock_guard lock(g_detail_mu);
    g_detail = std::move(text);
}

const char* state_name(uint32_t st) {
    switch (st) {
        case KILN_VILLAGER_BRAINS_OFF: return "off";
        case KILN_VILLAGER_BRAINS_WAITING: return "waiting";
        case KILN_VILLAGER_BRAINS_PENDING: return "pending";
        case KILN_VILLAGER_BRAINS_ACTIVE: return "active";
        case KILN_VILLAGER_BRAINS_FAILED: return "failed";
        default: return "unknown";
    }
}

void set_state(uint32_t st, std::string text) {
    if (st != g_state || text != g_detail) {
        if (st == KILN_VILLAGER_BRAINS_FAILED) KC_W("anim_state: %s: %s", state_name(st), text.c_str());
        else KC_I("anim_state: %s: %s", state_name(st), text.c_str());
    }
    g_state = st;
    s_state.store(st, std::memory_order_relaxed);
    set_detail(std::move(text));
}

bool resolve_layout() {
    if (g_layout_tried) return g_off_state >= 0;
    g_layout_tried = true;
    TypeInfo t;
    std::string err;
    if (!type_info("keen::ecs::ServerAnimationGraphInput", &t, &err)) {
        g_layout_err = "ServerAnimationGraphInput reflection unavailable: " + err;
        return false;
    }
    uint32_t off = 0, sz = 0;
    if (!field_layout(t, "animationStateId", &off, &sz) || sz != 4) {
        g_layout_err = "ServerAnimationGraphInput.animationStateId field layout unavailable";
        return false;
    }
    g_off_state = static_cast<int64_t>(off);
    if (field_layout(t, "retriggerCount", &off, &sz) && sz == 4) g_off_retrigger = static_cast<int64_t>(off);
    if (field_layout(t, "animationRootMotionMask", &off, &sz) && sz == 1) g_off_root_motion = static_cast<int64_t>(off);
    return true;
}

const Entry* find_entry(const std::vector<Entry>& v, KilnEntity e) {
    auto it = std::lower_bound(v.begin(), v.end(), e, [](const Entry& a, KilnEntity b) { return a.entity < b; });
    return it != v.end() && it->entity == e ? &*it : nullptr;
}

void publish() {
    auto next = std::make_unique<Snapshot>();
    next->entries.reserve(g_holds.size());
    for (const auto& [e, h] : g_holds) {
        if (h.stack.empty()) continue;
        const Layer& top = h.stack.back();
        next->entries.push_back(Entry{e, top.state_id, top.retrigger_pending});
    }
    std::sort(next->entries.begin(), next->entries.end(), [](const Entry& a, const Entry& b) { return a.entity < b.entity; });
    s_held.store(static_cast<uint32_t>(next->entries.size()), std::memory_order_relaxed);
    const Snapshot* old = g_live.exchange(next.release(), std::memory_order_acq_rel);
    delete g_retired[1];
    g_retired[1] = g_retired[0];
    g_retired[0] = old;
}

// ---- the stage (slice thread) ----

struct SliceCtx {
    KilnGameSlice* slice;
    const Snapshot* snap;
    int64_t off_state;
    int64_t off_retrigger;
    int64_t off_root_motion;
};

uint32_t KILN_CALL each(uint64_t* iter, uint32_t, KilnEntity e, void* user) {
    auto& c = *static_cast<SliceCtx*>(user);
    const Entry* ent = find_entry(c.snap->entries, e);
    if (!ent) return 0;
    uint32_t n = 0;
    uint8_t writable = 0;
    auto* d = static_cast<uint8_t*>(W->game_slice_slot(c.slice, iter, g_list, g_slot, &n, &writable));
    if (!d || !writable) {
        s_slot_misses.fetch_add(1, std::memory_order_relaxed);
        return 1;
    }
    if (n && (static_cast<uint64_t>(c.off_state) + 4 > n ||
              (c.off_retrigger >= 0 && static_cast<uint64_t>(c.off_retrigger) + 4 > n) ||
              (c.off_root_motion >= 0 && static_cast<uint64_t>(c.off_root_motion) + 1 > n))) {
        s_slot_misses.fetch_add(1, std::memory_order_relaxed);
        return 1;
    }
    uint32_t cur_state = 0;
    std::memcpy(&cur_state, d + c.off_state, 4);
    const bool need_retrigger = ent->retrigger_pending &&
                                ent->retrigger_pending->load(std::memory_order_relaxed) != 0 &&
                                ent->retrigger_pending->exchange(0, std::memory_order_relaxed) != 0;
    const bool clear_rm = c.off_root_motion >= 0 && d[c.off_root_motion] != 0;
    if (cur_state == ent->state_id && !need_retrigger && !clear_rm) return 0;
    // ServerAnimationGraphInput has no replication change tracker of its own (server_to_network_animation_graph_input
    // compares bytes and marks NetworkAnimationGraphInput), so KILN_ERR_UNAVAILABLE from game_slice_mark is expected.
    W->game_slice_mark(c.slice, iter, g_list, g_slot);
    if (cur_state != ent->state_id) {
        std::memcpy(d + c.off_state, &ent->state_id, 4);
        s_writes.fetch_add(1, std::memory_order_relaxed);
    }
    if (need_retrigger && c.off_retrigger >= 0) {
        uint32_t rc = 0;
        std::memcpy(&rc, d + c.off_retrigger, 4);
        ++rc;
        std::memcpy(d + c.off_retrigger, &rc, 4);
        s_retriggers.fetch_add(1, std::memory_order_relaxed);
    }
    if (clear_rm) d[c.off_root_motion] = 0;
    return 0;
}

void KILN_CALL stage(KilnGameSlice* slice, void*) {
    if (!slice || slice->world_kind != KILN_WORLD_SERVER || !slice->count) return;
    s_slices.fetch_add(1, std::memory_order_relaxed);
    const Snapshot* snap = g_live.load(std::memory_order_acquire);
    if (!snap || snap->entries.empty() || g_off_state < 0) return;
    // Fast skip slices that contain no held entity.
    if (slice->entity_ids && slice->entity_stride >= 4) {
        bool hit = false;
        const auto* base = reinterpret_cast<const uint8_t*>(slice->entity_ids);
        for (uint32_t i = 0; i < slice->count; ++i) {
            uint32_t id = 0;
            std::memcpy(&id, base + static_cast<size_t>(i) * slice->entity_stride, 4);
            if (find_entry(snap->entries, id)) {
                hit = true;
                break;
            }
        }
        if (!hit) return;
    }
    SliceCtx c{slice, snap, g_off_state, g_off_retrigger, g_off_root_motion};
    W->game_slice_iterate(slice, &each, &c);
}

// ---- tick ----

bool wraps_api() {
    return W && W->header.size >= offsetof(KilnWorldApi, game_slice_mark) + sizeof(void*) && W->game_program_find &&
           W->game_program_list && W->game_program_wrap && W->game_wrap_info && W->game_slice_iterate && W->game_slice_slot &&
           W->game_slice_mark;
}

bool find_slot(int32_t index) {
    for (int32_t l : {int32_t(KILN_GAME_LIST_WRITE), int32_t(KILN_GAME_LIST_WRITE_OPT)}) {
        KilnStr names[64]{};
        const int32_t n = W->game_program_list(KILN_WORLD_SERVER, index, l, names, 64);
        for (int32_t i = 0; i < n && i < 64; ++i)
            if (sv(names[i]) == kComponent || sv(names[i]) == "keen::ecs::ServerAnimationGraphInput") {
                g_list = l;
                g_slot = i;
                return true;
            }
    }
    return false;
}

bool has_combat_bodies() {
    if (!g_caps || !g_caps->find) return false;
    KilnCapRow row{};
    row.size = sizeof row;
    return g_caps->find(kstr(kBodyRow), &row) == KILN_OK && row.state == KILN_CAP_AVAILABLE;
}

void ask_for_stage() {
    if (!resolve_layout()) {
        set_state(KILN_VILLAGER_BRAINS_FAILED, g_layout_err);
        return;
    }
    if (!wraps_api()) {
        set_state(KILN_VILLAGER_BRAINS_FAILED, "kiln.world has no program wraps here");
        return;
    }
    const int32_t index = W->game_program_find(KILN_WORLD_SERVER, kstr(kProgram));
    if (index < 0) {
        set_state(KILN_VILLAGER_BRAINS_WAITING, "waiting for locomotion_animation in the server world's program directory");
        return;
    }
    if (!find_slot(index)) {
        set_state(KILN_VILLAGER_BRAINS_FAILED, "locomotion_animation does not write ServerAnimationGraphInput on this build");
        return;
    }
    const KilnResult rc = W->game_program_wrap(g_owner, KILN_WORLD_SERVER, index, KILN_WRAP_AFTER, kPriority, &stage, nullptr, &g_wrap);
    if (rc != KILN_OK || !g_wrap) {
        g_wrap = 0;
        set_state(KILN_VILLAGER_BRAINS_FAILED, "kiln.world refused the After stage on locomotion_animation (" + std::to_string(rc) + ")");
        return;
    }
    set_state(KILN_VILLAGER_BRAINS_PENDING, "the After stage on locomotion_animation is pending (applied in the next Pre)");
}

void follow_stage() {
    if (!g_wrap) return;
    KilnGameWrapInfo info{};
    info.size = sizeof info;
    const bool known = W->game_wrap_info(g_wrap, &info) == KILN_OK;
    info.detail[sizeof info.detail - 1] = 0;
    const bool no_view = known && info.state == KILN_WRAP_ACTIVE && info.disabled == KILN_WRAP_OK &&
                         std::strncmp(info.detail, kNoView, sizeof kNoView - 1) == 0;
    if (no_view || s_slot_misses.load(std::memory_order_relaxed)) {
        set_state(KILN_VILLAGER_BRAINS_FAILED,
                  no_view ? std::string("locomotion_animation's After stage: ") + info.detail
                          : "the After stage on locomotion_animation cannot reach ServerAnimationGraphInput");
        return;
    }
    if (!known) return;
    if (info.state == KILN_WRAP_ACTIVE && info.disabled == KILN_WRAP_OK) {
        set_state(KILN_VILLAGER_BRAINS_ACTIVE, "the After stage on locomotion_animation applies animation state holds");
    } else if (info.state == KILN_WRAP_PENDING) {
        set_state(KILN_VILLAGER_BRAINS_PENDING, "the After stage on locomotion_animation waits for the next Pre");
    } else {
        set_state(KILN_VILLAGER_BRAINS_FAILED,
                  std::string("kiln.world stopped the After stage on locomotion_animation (") + info.detail + ")");
        g_wrap = 0;
    }
}

void KILN_CALL on_world_ev(const KilnWorldEvent* ev, void*) { anim_state_world_event(ev); }

}  // namespace

void anim_state_init(const KilnApi* api) {
    W = static_cast<const KilnWorldApi*>(api->service(kstr(KILN_WORLD_SERVICE), 1));
    g_caps = static_cast<const KilnCapsApi*>(api->service(kstr(KILN_CAPS_SERVICE), KILN_CAPS_VERSION));
    KilnHandle h = 0;
    if (api->size >= offsetof(KilnApi, subscribe_world) + sizeof(api->subscribe_world) && api->subscribe_world)
        api->subscribe_world(g_owner, &on_world_ev, nullptr, &h);
}

void anim_state_pre() {
    if (!world()) return;
    if (g_armed < 0) g_armed = (!g_holds.empty() || has_combat_bodies()) ? 1 : 0;
    else if (g_armed == 0 && !g_holds.empty()) g_armed = 1;
    if (g_armed != 1) return;
    if (!g_wrap && g_state != KILN_VILLAGER_BRAINS_FAILED) ask_for_stage();
    if (g_wrap && g_state != KILN_VILLAGER_BRAINS_FAILED) follow_stage();
    bool dropped = false;
    for (auto it = g_holds.begin(); it != g_holds.end();) {
        if (!entity_exists(it->first)) {
            it = g_holds.erase(it);
            dropped = true;
        } else {
            ++it;
        }
    }
    if (dropped) publish();
}

void anim_state_release_owner(KilnOwner owner) {
    if (!owner) return;
    bool any = false;
    for (auto it = g_holds.begin(); it != g_holds.end();) {
        auto& st = it->second.stack;
        const size_t before = st.size();
        std::erase_if(st, [owner](const Layer& l) { return l.owner == owner; });
        any |= st.size() != before;
        if (st.empty()) it = g_holds.erase(it);
        else ++it;
    }
    if (any && on_tick()) publish();
}

void anim_state_world_event(const KilnWorldEvent* ev) {
    if (!ev || ev->kind != KILN_WORLD_SERVER) return;
    if (ev->event == KILN_WORLD_STOPPING) {
        g_holds.clear();
        g_armed = -1;
        publish();
        if (g_state != KILN_VILLAGER_BRAINS_OFF && g_state != KILN_VILLAGER_BRAINS_FAILED)
            set_state(g_wrap ? KILN_VILLAGER_BRAINS_PENDING : KILN_VILLAGER_BRAINS_WAITING,
                      "the server world stops: animation state holds cleared");
    }
}

KilnResult KILN_CALL anim_state_set_api(KilnOwner owner, KilnEntity e, uint32_t state_id, uint32_t flags) {
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    if (!world()) return KILN_ERR_UNAVAILABLE;
    if (!owner || !e) return KILN_ERR_INVALID_ARGUMENT;
    if (state_id == 0) {
        auto it = g_holds.find(e);
        if (it != g_holds.end()) {
            auto& st = it->second.stack;
            const size_t before = st.size();
            std::erase_if(st, [owner](const Layer& l) { return l.owner == owner; });
            const bool changed = st.size() != before;
            if (st.empty()) g_holds.erase(it);
            if (changed) publish();
        }
        return KILN_OK;
    }
    if (kiln::retire::gone(owner)) return KILN_ERR_REVOKED;
    if (!entity_exists(e)) return KILN_ERR_NOT_FOUND;
    if (!resolve_layout()) return KILN_ERR_UNAVAILABLE;
    g_armed = 1;
    if (!g_wrap && g_state != KILN_VILLAGER_BRAINS_FAILED) ask_for_stage();
    if (g_wrap && g_state != KILN_VILLAGER_BRAINS_FAILED) follow_stage();
    if (g_state == KILN_VILLAGER_BRAINS_FAILED) return KILN_ERR_UNAVAILABLE;
    auto& h = g_holds[e];
    std::erase_if(h.stack, [owner](const Layer& l) { return l.owner == owner; });
    auto pending = (flags & KILN_ANIM_STATE_RETRIGGER) ? std::make_shared<std::atomic<uint8_t>>(1) : nullptr;
    h.stack.push_back(Layer{owner, state_id, std::move(pending)});
    publish();
    return KILN_OK;
}

KilnResult KILN_CALL anim_state_get_api(KilnEntity e, uint32_t* out_state_id) {
    if (!out_state_id || !e) return KILN_ERR_INVALID_ARGUMENT;
    *out_state_id = 0;
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    if (!world()) return KILN_ERR_UNAVAILABLE;
    auto it = g_holds.find(e);
    if (it != g_holds.end() && !it->second.stack.empty()) *out_state_id = it->second.stack.back().state_id;
    return KILN_OK;
}

KilnResult KILN_CALL anim_state_status_api(KilnAnimStateStatus* out) {
    if (!out || out->size < 8) return KILN_ERR_INVALID_ARGUMENT;
    KilnAnimStateStatus s{};
    s.size = sizeof s;
    s.state = s_state.load(std::memory_order_relaxed);
    s.held = s_held.load(std::memory_order_relaxed);
    s.slices = s_slices.load(std::memory_order_relaxed);
    s.writes = s_writes.load(std::memory_order_relaxed);
    s.retriggers = s_retriggers.load(std::memory_order_relaxed);
    {
        std::lock_guard lock(g_detail_mu);
        std::snprintf(s.detail, sizeof s.detail, "%s", g_detail.c_str());
    }
    const uint32_t keep = out->size;
    std::memcpy(out, &s, std::min<size_t>(keep, sizeof s));
    out->size = keep;
    return KILN_OK;
}

}  // namespace kcr
