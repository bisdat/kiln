// SPDX-License-Identifier: MIT
// gate: binder localRender (the local player's own body in the client world: its Hide byte, its weapon and back-item
// entities' Hide bytes and the dissolve of all their model instances; nothing of it reaches another player)
// Kiln's self view of an invisible player (since 0.2.0-dev.32.37; Players.SetInvisible, docs/re/player-state.md
// "Invisible players"). The server's Actor.defaultVisibleState false makes the game set the Invisible state every step,
// and its actor_hide sets Hide.isHidden, a component every client gets: nobody draws that player, the player included
// (Kiln.Players also hides the player's weapon and back-item entities, which have no Actor). A Kiln client draws its own
// player faintly instead, so they can still play: every part with the game's own dissolve, the one its fade program
// gives an entity whose Invisible state fades it out (outline/SetDissolve and SetDissolveEdge), at a fixed amount:
//  - each client Pre (main thread): the local player's ClientActor.currentState (the server's, through NetworkActor)
//    says whether the server holds the player invisible: the persistent Invisible bit. A sequence's own Invisible (a
//    teleport's) is in the playback masks, not there, and is left alone;
//  - an After stage on the client world's local_player_hide (Hide is its WRITE slot; it runs on the world's thread
//    right before render_equipment_models_ag2, which reads Hide): isHidden back to 0 for the local player only;
//  - an After stage on render_equipment_models_ag2 (RenderEquipment WRITE, RenderScene SYS_WRITE): the local player's
//    24 equipment model instances (15 body parts with the head, hair, brows and beard, 5 armour pieces, rings, shield,
//    main hand) get the dissolve while invisible, and whole again for a while once it ends;
//  - an After stage on local_visual_equipment_hide (DespawnLink READ, Hide WRITE, with VisualEquipment: every weapon and
//    back-item entity, each linked to its player): the local player's own get isHidden back to 0 and are noted;
//  - an After stage on dynamic_render_model (ModelComponent WRITE, RenderScene SYS_WRITE), which draws those entities:
//    the noted ones' model instances get the same dissolve.
// The setters write only what changed, so a stage every step costs a compare per model. The renderer's SetTransparency
// (the first try, 32.37 builds before this one) is the build-placement ghost's look: a flat dark silhouette on skinned
// armour, ignored by the head and hair, and it never reached the weapons (other entities).
// Off (a log line and the row ui.self_invisible) without feature ui.self_invisible, kiln.world's client-world wraps or
// ECS reads, or kiln.types' layouts: the invisible player then sees nothing of themselves, as on a client without Kiln.
#include <windows.h>

#include <atomic>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include "game_functions/render.g.h"
#include "kiln_game_enum.hpp"
#include "services/kiln_caps.h"
#include "services/kiln_client.h"
#include "services/kiln_world.h"
#include "ui.h"

namespace {
using namespace kui;

// How much of the player's own model is left while invisible: the game's dissolve amount (1 whole, 0 dissolved away; its
// fade program walks it from 1 to 0 when an entity turns Invisible).
// kiln-game-value: not a game value: Kiln's choice of the self view's look
constexpr float kSelfVisible = 0.45f;
// The dissolve's edge brightness while invisible: no glowing edges, a plain faint body.
// kiln-game-value: not a game value: Kiln's choice of the self view's look
constexpr float kSelfEdge = 0.0f;
// A render instance's defaults (client 27234833 0xfeacc: dissolve 1.0, edge 1.0), the same as the 1_Player template's
// Fade.fadeInSettings/fadeOutSettings.dissolveEdgeBrightness 1.0.
// kiln-game-value: kept: the render instance's dissolve/edge defaults, 1.0 in client 27234833 (0xfeacc) and the 1_Player template
constexpr float kWhole = 1.0f, kEdgeDefault = 1.0f;
// kiln-game-value: kiln.types keen::ecs::RenderEquipment.modelHandles (its size is checked against 24 handles at run time)
constexpr uint32_t kSlots = 24;
constexpr uint64_t kEpoch = 1;
// Steps the models are given back whole after the end (a model made again in those steps is whole by itself).
// kiln-game-value: not a game value: Kiln's own restore window, in steps
constexpr uint32_t kRestoreSteps = 30;
// The weapon and back-item entities noted by the local_visual_equipment_hide stage: how many, and for how many steps a
// note holds (the two stages may run in either order in a step).
// kiln-game-value: not a game value: Kiln's own note table
constexpr uint32_t kVisMax = 32;
constexpr uint64_t kVisFresh = 3;

enum Phase : int { kOff = 0, kWaiting = 1, kRunning = 2, kFailed = 3 };
std::atomic<int> g_phase{kOff};
const KilnWorldApi* g_world = nullptr;    // main thread sets it once
const KilnClientApi* g_client = nullptr;  // main thread
int64_t g_renderer_off = 0;
// kiln.types' layouts (main thread, before the stages read them through the atomics below)
uint32_t g_actor_hash = 0, g_hide_hash = 0;
uint64_t g_state_off = 0, g_hidden_off = 0, g_handles_off = 0, g_parent_off = 0, g_model_off = 0;
int g_bit = -1;
std::vector<uint8_t> g_actor;  // a copy of the local player's ClientActor
// the stages' slots (main thread writes them before wrapping)
std::atomic<int32_t> g_hide_slot{-1}, g_scene_slot{-1}, g_equip_slot{-1};
std::atomic<int32_t> g_link_slot{-1}, g_vhide_slot{-1}, g_mscene_slot{-1}, g_model_slot{-1};
std::atomic<uint32_t> g_hidden_at{0}, g_handles_at{0}, g_parent_at{0}, g_model_at{0};
// what the stages do: the local player while invisible, and one whose models go back whole (for kRestoreSteps)
std::atomic<uint32_t> g_local{0}, g_restore{0};
uint32_t g_restore_left = 0;  // main thread
std::atomic<uint64_t> g_unhid{0}, g_sets{0}, g_vis_sets{0}, g_vis_unhid{0};
std::atomic<bool> g_stage_fault{false};
KilnHandle g_wrap_hide = 0, g_wrap_equip = 0, g_wrap_vis = 0, g_wrap_model = 0;
bool g_vis_off = false;  // main thread: the weapon and back-item stages are not on this build (said once)
uint32_t g_wrap_tries = 0;
KilnObjectRef g_ref{};
bool g_ref_open = false;
uint64_t g_session = 0, g_pre = 0;
bool g_said_on = false, g_said_vis = false;

struct VisNote {
    std::atomic<uint32_t> entity{0};
    std::atomic<uint64_t> step{0};
};
VisNote g_vis[kVisMax];

KilnStr ks(const char* s) { return KilnStr{s, std::strlen(s)}; }

const KilnGateFunctionsApi* gf_api() noexcept {
    if (const auto* t = kiln::gate::functions::bound()) return t;
    if (g_api && g_api->size >= offsetof(KilnApi, service) + sizeof(g_api->service) && g_api->service)
        return kiln::gate::functions::bind_from(g_api);
    return nullptr;
}

void report(bool on, const std::string& why) {
    if (const auto* caps = static_cast<const KilnCapsApi*>(g_api->service(ks(KILN_CAPS_SERVICE), 1))) {
        if (on) caps->report(g_owner, ks("ui.self_invisible"), KILN_CAP_AVAILABLE, KILN_CAP_REASON_NONE, KilnStr{"", 0});
        else caps->report(g_owner, ks("ui.self_invisible"), KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, KilnStr{why.data(), why.size()});
    }
}

void vis_clear() {
    for (auto& v : g_vis) {
        v.entity.store(0, std::memory_order_relaxed);
        v.step.store(0, std::memory_order_relaxed);
    }
}

// Main thread (never inside a stage): the stages go, the row says why.
void fail(const std::string& why) {
    if (g_phase.exchange(kFailed) == kFailed) return;
    g_local.store(0);
    g_restore.store(0);
    if (g_world) {
        for (KilnHandle h : {g_wrap_hide, g_wrap_equip, g_wrap_vis, g_wrap_model})
            if (h) g_world->game_program_unwrap(h);
    }
    g_wrap_hide = g_wrap_equip = g_wrap_vis = g_wrap_model = 0;
    logf(KILN_LOG_WARN, "render: an invisible player's own faint body is off: %s", why.c_str());
    report(false, why);
}

// ---- the stages (the client world's thread; local_visual_equipment_hide's maybe a worker) ----
struct Find {
    KilnGameSlice* slice;
    uint32_t local, restore;
};

uint32_t KILN_CALL unhide_one(uint64_t* iter, uint32_t, KilnEntity e, void* user) {
    auto* f = static_cast<Find*>(user);
    if (e != f->local) return 0;
    uint32_t size = 0;
    uint8_t writable = 0;
    auto* hide = static_cast<uint8_t*>(g_world->game_slice_slot(f->slice, iter, KILN_GAME_LIST_WRITE, g_hide_slot.load(), &size, &writable));
    const uint32_t at = g_hidden_at.load();
    if (hide && writable && at < size && hide[at]) {
        hide[at] = 0;  // the client world's own copy: nothing of it is saved or sent
        g_unhid.fetch_add(1, std::memory_order_relaxed);
    }
    return 1;
}

void KILN_CALL stage_hide(KilnGameSlice* slice, void*) {
    const uint32_t local = g_local.load(std::memory_order_relaxed);
    if (!local || !slice || slice->world_kind != KILN_WORLD_CLIENT || !slice->count || !slice->thread_is_world) return;
    Find f{slice, local, 0};
    g_world->game_slice_iterate(slice, &unhide_one, &f);
}

bool seh_copy(const void* from, void* to, size_t n) {
    __try {
        std::memcpy(to, from, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// One model instance: dissolved to kSelfVisible (mine), or whole again. The game's SetDissolve skips a value equal to
// the instance's edge brightness, so the edge goes first on the way in and last on the way back (1.0 = the edge's default).
bool dissolve(void* renderer, uint32_t handle, bool mine) {
    namespace R = kiln::gate::functions::render;
    const KilnGateFunctionsApi* gf = gf_api();
    if (mine)
        return R::outlineSetDissolveEdge::call(gf, g_owner, renderer, handle, kSelfEdge).ok() &&
               R::outlineSetDissolve::call(gf, g_owner, renderer, handle, kSelfVisible).ok();
    return R::outlineSetDissolve::call(gf, g_owner, renderer, handle, kWhole).ok() &&
           R::outlineSetDissolveEdge::call(gf, g_owner, renderer, handle, kEdgeDefault).ok();
}

// The renderer behind a slice's RenderScene (SYS_WRITE), 0 when it cannot be read.
uintptr_t renderer_of(void* scene) {
    uintptr_t renderer = 0;
    if (!scene || !seh_copy(reinterpret_cast<const uint8_t*>(scene) + g_renderer_off, &renderer, sizeof renderer)) return 0;
    return renderer;
}

uint32_t KILN_CALL equip_one(uint64_t* iter, uint32_t, KilnEntity e, void* user) {
    auto* f = static_cast<Find*>(user);
    const bool mine = e == f->local;
    if (!mine && e != f->restore) return 0;
    uint32_t size = 0;
    uint8_t writable = 0;
    void* scene = g_world->game_slice_slot(f->slice, iter, KILN_GAME_LIST_SYS_WRITE, g_scene_slot.load(), &size, &writable);
    const auto* equip = static_cast<const uint8_t*>(
        g_world->game_slice_slot(f->slice, iter, KILN_GAME_LIST_WRITE, g_equip_slot.load(), &size, &writable));
    const uint32_t at = g_handles_at.load();
    if (!scene || !equip || size < at + kSlots * sizeof(uint32_t)) return 0;
    uint32_t all[kSlots] = {};
    if (!seh_copy(equip + at, all, sizeof all)) {
        g_stage_fault.store(true);
        return 1;
    }
    const uintptr_t renderer = renderer_of(scene);
    if (!renderer) return 0;
    for (uint32_t i = 0; i < kSlots; ++i)
        if (all[i] && !dissolve(reinterpret_cast<void*>(renderer), all[i], mine)) {
            g_stage_fault.store(true);
            return 1;
        }
    g_sets.fetch_add(1, std::memory_order_relaxed);
    return 0;  // the other one may be in this slice too
}

void KILN_CALL stage_equip(KilnGameSlice* slice, void*) {
    const uint32_t local = g_local.load(std::memory_order_relaxed), restore = g_restore.load(std::memory_order_relaxed);
    if ((!local && !restore) || !slice || slice->world_kind != KILN_WORLD_CLIENT || !slice->count || !slice->thread_is_world) return;
    Find f{slice, local, restore};
    g_world->game_slice_iterate(slice, &equip_one, &f);
}

// The weapon and back-item entities of the local player: noted (entity and step) for the dynamic_render_model stage.
void vis_note(uint32_t e, uint64_t step) {
    for (auto& v : g_vis)
        if (v.entity.load(std::memory_order_relaxed) == e) {
            v.step.store(step, std::memory_order_relaxed);
            return;
        }
    for (auto& v : g_vis) {
        uint32_t free = 0;
        if (v.entity.compare_exchange_strong(free, e)) {
            v.step.store(step, std::memory_order_relaxed);
            return;
        }
    }
    // all taken: the oldest note goes (a player has far fewer than kVisMax such entities)
    VisNote* oldest = &g_vis[0];
    for (auto& v : g_vis)
        if (v.step.load(std::memory_order_relaxed) < oldest->step.load(std::memory_order_relaxed)) oldest = &v;
    oldest->entity.store(e, std::memory_order_relaxed);
    oldest->step.store(step, std::memory_order_relaxed);
}

// The noted entities fresh at this step (at most kVisMax), into `out`; how many.
uint32_t vis_fresh(uint64_t step, uint32_t* out) {
    uint32_t n = 0;
    for (auto& v : g_vis) {
        const uint32_t e = v.entity.load(std::memory_order_relaxed);
        const uint64_t at = v.step.load(std::memory_order_relaxed);
        if (e && (at <= step ? step - at <= kVisFresh : at - step <= kVisFresh)) out[n++] = e;
    }
    return n;
}

struct VisFind {
    KilnGameSlice* slice;
    uint32_t local, restore;
};

uint32_t KILN_CALL vis_one(uint64_t* iter, uint32_t, KilnEntity e, void* user) {
    auto* f = static_cast<VisFind*>(user);
    uint32_t size = 0;
    uint8_t writable = 0;
    const auto* link = static_cast<const uint8_t*>(
        g_world->game_slice_slot(f->slice, iter, KILN_GAME_LIST_READ, g_link_slot.load(), &size, &writable));
    const uint32_t pat = g_parent_at.load();
    uint32_t parent = 0;
    if (!link || pat + sizeof parent > size) return 0;
    std::memcpy(&parent, link + pat, sizeof parent);
    if (!parent || (parent != f->local && parent != f->restore)) return 0;
    if (parent == f->local) {  // Kiln.Players hides them on the server while the player is invisible: shown here again
        auto* hide = static_cast<uint8_t*>(g_world->game_slice_slot(f->slice, iter, KILN_GAME_LIST_WRITE, g_vhide_slot.load(), &size, &writable));
        const uint32_t at = g_hidden_at.load();
        if (hide && writable && at < size && hide[at]) {
            hide[at] = 0;  // the client world's own copy: nothing of it is saved or sent
            g_vis_unhid.fetch_add(1, std::memory_order_relaxed);
        }
    }
    vis_note(e, f->slice->step);
    return 0;
}

void KILN_CALL stage_vis(KilnGameSlice* slice, void*) {
    const uint32_t local = g_local.load(std::memory_order_relaxed), restore = g_restore.load(std::memory_order_relaxed);
    if ((!local && !restore) || !slice || slice->world_kind != KILN_WORLD_CLIENT || !slice->count) return;
    VisFind f{slice, local, restore};
    g_world->game_slice_iterate(slice, &vis_one, &f);
}

struct ModelFind {
    KilnGameSlice* slice;
    bool mine;
    uintptr_t renderer;
    uint32_t ids[kVisMax];
    uint32_t count;
};

uint32_t KILN_CALL model_one(uint64_t* iter, uint32_t, KilnEntity e, void* user) {
    auto* f = static_cast<ModelFind*>(user);
    bool noted = false;
    for (uint32_t i = 0; i < f->count && !noted; ++i) noted = f->ids[i] == e;
    if (!noted) return 0;
    uint32_t size = 0;
    uint8_t writable = 0;
    if (!f->renderer) {
        f->renderer = renderer_of(g_world->game_slice_slot(f->slice, iter, KILN_GAME_LIST_SYS_WRITE, g_mscene_slot.load(), &size, &writable));
        if (!f->renderer) return 1;
    }
    const auto* model = static_cast<const uint8_t*>(
        g_world->game_slice_slot(f->slice, iter, KILN_GAME_LIST_WRITE, g_model_slot.load(), &size, &writable));
    const uint32_t at = g_model_at.load();
    uint32_t handle = 0;
    if (!model || at + sizeof handle > size) return 0;
    std::memcpy(&handle, model + at, sizeof handle);
    if (!handle) return 0;
    if (!dissolve(reinterpret_cast<void*>(f->renderer), handle, f->mine)) {
        g_stage_fault.store(true);
        return 1;
    }
    g_vis_sets.fetch_add(1, std::memory_order_relaxed);
    return 0;
}

void KILN_CALL stage_model(KilnGameSlice* slice, void*) {
    const uint32_t local = g_local.load(std::memory_order_relaxed), restore = g_restore.load(std::memory_order_relaxed);
    if ((!local && !restore) || !slice || slice->world_kind != KILN_WORLD_CLIENT || !slice->count || !slice->thread_is_world) return;
    ModelFind f{slice, local != 0, 0, {}, 0};
    f.count = vis_fresh(slice->step, f.ids);  // the few noted ones, not each of the program's many entities against all notes
    if (f.count) g_world->game_slice_iterate(slice, &model_one, &f);
}

// ---- the client world's Pre (main thread) ----
int32_t slot_of(int32_t program, int32_t list, const char* name) {
    KilnStr names[32];
    const int32_t n = g_world->game_program_list(KILN_WORLD_CLIENT, program, list, names, 32);
    const size_t len = std::strlen(name);
    for (int32_t i = 0; i < n && i < 32; ++i)
        if (names[i].len == len && std::memcmp(names[i].ptr, name, len) == 0) return i;
    return -1;
}

// kiln.world, kiln.client and kiln.types' layouts, once. False while something is not there yet (asked again).
bool ready() {
    if (g_world && g_client && g_bit >= 0) return true;
    if (!g_world) {
        const auto* w = static_cast<const KilnWorldApi*>(g_api->service(ks(KILN_WORLD_SERVICE), 4));
        if (!w || w->header.size < offsetof(KilnWorldApi, game_slice_slot) + sizeof(void*) ||
            w->header.size < offsetof(KilnWorldApi, ecs_snapshot) + sizeof(void*)) {
            fail("kiln.world is missing or older than 0.2.0-dev.29 (client-world wraps and ECS reads)");
            return false;
        }
        if (!(w->capabilities() & KILN_WORLD_CAP_ECS_READ)) {
            fail("kiln.world cannot read the client world's entities on this build (ECS reads off)");
            return false;
        }
        g_world = w;
        g_actor_hash = w->component_hash(ks("ClientActor"));
        g_hide_hash = w->component_hash(ks("Hide"));
    }
    if (!g_client) {
        g_client = static_cast<const KilnClientApi*>(g_api->service(ks(KILN_CLIENT_SERVICE), KILN_CLIENT_VERSION));
        if (!g_client) return false;
    }
    const KilnTypesApi* t = kiln::game_enum::types(g_api);
    if (!t) return false;  // kiln.types loads after some services: asked again next step
    uint32_t sz = 0, hsz = 0, esz = 0, psz = 0, msz = 0;
    const bool state = kiln::game_enum::field(t, "keen::ecs::ClientActor", "currentState", &g_state_off, &sz) ||
                       kiln::game_enum::field(t, "keen::ecs::BaseActor", "currentState", &g_state_off, &sz);
    const bool hidden = kiln::game_enum::field(t, "keen::ecs::Hide", "isHidden", &g_hidden_off, &hsz);
    const bool handles = kiln::game_enum::field(t, "keen::ecs::RenderEquipment", "modelHandles", &g_handles_off, &esz);
    const int64_t bit = kiln::game_enum::value(t, "keen::actor::StateFlag", "Invisible");
    if (!state || sz != 8 || !hidden || hsz != 1 || !handles || esz != kSlots * sizeof(uint32_t) || bit < 0 || bit > 63) {
        fail("the game's reflection does not have ClientActor.currentState, Hide.isHidden, RenderEquipment.modelHandles[24] "
             "and StateFlag.Invisible as Kiln knows them on this build");
        return false;
    }
    // the weapon and back-item entities (optional: without them the body alone is drawn faintly)
    // kiln-game-value: not a game value: 4 is the byte size Kiln reads these 32-bit fields as (the reflection gives the build's)
    const bool parent = kiln::game_enum::field(t, "keen::ecs::DespawnLink", "parentEntityId", &g_parent_off, &psz) && psz == 4;
    // kiln-game-value: not a game value: 4 is the byte size Kiln reads these 32-bit fields as (the reflection gives the build's)
    const bool model = kiln::game_enum::field(t, "keen::ecs::ModelComponent", "modelHandle", &g_model_off, &msz) && msz == 4;
    if (!parent || !model) {
        g_vis_off = true;
        logf(KILN_LOG_INFO, "render: an invisible player's own weapons and back items stay hidden here: the game's reflection "
                            "has no DespawnLink.parentEntityId or ModelComponent.modelHandle as Kiln knows them");
    }
    g_hidden_at.store(static_cast<uint32_t>(g_hidden_off));
    g_handles_at.store(static_cast<uint32_t>(g_handles_off));
    g_parent_at.store(static_cast<uint32_t>(g_parent_off));
    g_model_at.store(static_cast<uint32_t>(g_model_off));
    g_bit = static_cast<int>(bit);
    return true;
}

bool wrap_one(const char* program, KilnWrapStageFn fn, KilnHandle* out) {
    const int32_t idx = g_world->game_program_find(KILN_WORLD_CLIENT, ks(program));
    if (idx < 0) return false;  // the client world's directory is not read yet
    const KilnResult rc = g_world->game_program_wrap(g_owner, KILN_WORLD_CLIENT, idx, KILN_WRAP_AFTER, 0, fn, nullptr, out);
    if (rc == KILN_ERR_UNAVAILABLE) {
        fail("kiln.world cannot wrap the client world's programs here (systems.wraps.client off, or native SET is loaded)");
        return false;
    }
    if (rc != KILN_OK) {
        if (++g_wrap_tries >= 5) fail(std::string("kiln.world refused the stage on ") + program + " (" + std::to_string(rc) + ")");
        return false;
    }
    return true;
}

// The weapon and back-item stages (local_visual_equipment_hide, dynamic_render_model): off for good, with a line, on a
// build whose programs do not have the slots Kiln knows; the body's stages go on without them.
bool wrap_vis_stages() {
    if (g_vis_off || (g_wrap_vis && g_wrap_model)) return true;
    const int32_t vis = g_world->game_program_find(KILN_WORLD_CLIENT, ks("local_visual_equipment_hide"));
    const int32_t model = g_world->game_program_find(KILN_WORLD_CLIENT, ks("dynamic_render_model"));
    if (vis < 0 || model < 0) return false;
    const int32_t l = slot_of(vis, KILN_GAME_LIST_READ, "DespawnLink");
    const int32_t h = slot_of(vis, KILN_GAME_LIST_WRITE, "Hide");
    const int32_t s = slot_of(model, KILN_GAME_LIST_SYS_WRITE, "RenderScene");
    const int32_t m = slot_of(model, KILN_GAME_LIST_WRITE, "ModelComponent");
    if (l < 0 || h < 0 || s < 0 || m < 0) {
        g_vis_off = true;
        logf(KILN_LOG_INFO, "render: an invisible player's own weapons and back items stay hidden here: "
                            "local_visual_equipment_hide or dynamic_render_model no longer has the lists Kiln knows");
        return true;
    }
    g_link_slot.store(l);
    g_vhide_slot.store(h);
    g_mscene_slot.store(s);
    g_model_slot.store(m);
    if (!g_wrap_vis && !wrap_one("local_visual_equipment_hide", &stage_vis, &g_wrap_vis)) return false;
    if (!g_wrap_model && !wrap_one("dynamic_render_model", &stage_model, &g_wrap_model)) return false;
    return true;
}

bool wrap_stages() {
    if (g_wrap_hide && g_wrap_equip) return wrap_vis_stages();
    const int32_t hide = g_world->game_program_find(KILN_WORLD_CLIENT, ks("local_player_hide"));
    const int32_t equip = g_world->game_program_find(KILN_WORLD_CLIENT, ks("render_equipment_models_ag2"));
    if (hide < 0 || equip < 0) return false;
    const int32_t h = slot_of(hide, KILN_GAME_LIST_WRITE, "Hide");
    const int32_t s = slot_of(equip, KILN_GAME_LIST_SYS_WRITE, "RenderScene");
    const int32_t e = slot_of(equip, KILN_GAME_LIST_WRITE, "RenderEquipment");
    if (h < 0 || s < 0 || e < 0) {
        fail("local_player_hide no longer writes Hide, or render_equipment_models_ag2 RenderScene and RenderEquipment, on this build");
        return false;
    }
    g_hide_slot.store(h);
    g_scene_slot.store(s);
    g_equip_slot.store(e);
    if (!g_wrap_hide && !wrap_one("local_player_hide", &stage_hide, &g_wrap_hide)) return false;
    if (!g_wrap_equip && !wrap_one("render_equipment_models_ag2", &stage_equip, &g_wrap_equip)) return false;
    g_wrap_tries = 0;
    return wrap_vis_stages();
}

void check_stage(KilnHandle h, const char* program) {
    if (!h) return;
    KilnGameWrapInfo w{};
    w.size = sizeof w;
    if (g_world->game_wrap_info(h, &w) != KILN_OK) return;
    if (w.state == KILN_WRAP_REFUSED || w.state == KILN_WRAP_REMOVED || w.disabled != KILN_WRAP_OK)
        fail(std::string("the stage on ") + program + " stopped: " + (w.detail[0] ? w.detail : "refused or disabled"));
}

// The server holds the local player invisible now: the persistent Invisible bit of its ClientActor. While the self view
// is off, the two bytes of its Hide are read first: a player the game does not hide is not invisible, and the 3 KB copy of
// ClientActor is left for the steps that need it.
bool local_invisible(KilnEntity local, bool showing) {
    if (g_ref_open && g_ref.entity == local) {
        KilnObjectInfo info{};
        info.size = sizeof info;
        if (g_world->entity_validate(g_owner, &g_ref, &info) != KILN_OK) g_ref_open = false;
    } else {
        g_ref_open = false;
    }
    if (!g_ref_open) {
        KilnObjectRef ref{};
        ref.size = sizeof ref;
        if (g_world->entity_open(g_owner, kEpoch, KILN_WORLD_CLIENT, 0, local, &ref) != KILN_OK) return false;
        g_ref = ref;
        g_ref_open = true;
    }
    uint32_t need = 0;
    if (!showing) {
        uint8_t hide[16] = {};  // kiln-game-value: not a game value: a buffer larger than keen::ecs::Hide (ecs_snapshot gives its size)
        if (g_world->ecs_snapshot(g_owner, &g_ref, g_hide_hash, hide, sizeof hide, &need) != KILN_OK || need <= g_hidden_off ||
            !hide[g_hidden_off])
            return false;
    }
    if (g_actor.empty()) g_actor.resize(4096);
    KilnResult rc = g_world->ecs_snapshot(g_owner, &g_ref, g_actor_hash, g_actor.data(), static_cast<uint32_t>(g_actor.size()), &need);
    if (rc == KILN_ERR_BUFFER_TOO_SMALL && need > g_actor.size() && need < (1u << 20)) {
        g_actor.resize(need);
        rc = g_world->ecs_snapshot(g_owner, &g_ref, g_actor_hash, g_actor.data(), static_cast<uint32_t>(g_actor.size()), &need);
    }
    if (rc != KILN_OK || need < g_state_off + 8) return false;
    uint64_t state = 0;
    std::memcpy(&state, g_actor.data() + g_state_off, sizeof state);
    return (state >> g_bit) & 1;
}

void KILN_CALL on_client_pre(const KilnTickInfo*, void*) {
    if (g_phase.load() == kFailed || !ready()) return;
    ++g_pre;
    const uint64_t session = g_world->game_world_session(KILN_WORLD_CLIENT);
    if (session != g_session) {  // another world: its entities are new, the stages are applied again by name
        g_session = session;
        g_ref_open = false;
        g_local.store(0);
        g_restore.store(0);
        g_restore_left = 0;
        vis_clear();
    }
    if (g_stage_fault.exchange(false)) {
        fail("the game's renderer faulted under the stage (SetDissolve or the RenderScene)");
        return;
    }
    KilnClientState st{};
    st.size = sizeof st;
    const KilnEntity local = g_client->state(&st) == KILN_OK ? st.local_player : 0;
    const bool invisible = local && local_invisible(local, g_local.load() == local);
    if (invisible) {
        if (!wrap_stages()) return;
        if (!g_said_on) {
            g_said_on = true;
            g_phase.store(kRunning);
            logf(KILN_LOG_INFO, "render: this player is invisible (the server's Invisible state): their own body, head, hair, "
                                "armour, weapons and back items are drawn faintly here with the game's dissolve "
                                "(local_player_hide, render_equipment_models_ag2, local_visual_equipment_hide and "
                                "dynamic_render_model stages)");
        }
        if (!g_said_vis && g_vis_sets.load(std::memory_order_relaxed)) {
            g_said_vis = true;
            logf(KILN_LOG_INFO, "render: the invisible player's weapons and back items are drawn faintly too");
        }
        g_restore.store(0);
        g_restore_left = 0;
        g_local.store(local);
    } else if (const uint32_t was = g_local.exchange(0)) {
        g_restore.store(was);  // the next steps' stages give its models back whole
        g_restore_left = kRestoreSteps;
    } else if (g_restore_left && --g_restore_left == 0) {
        g_restore.store(0);
        vis_clear();
    }
    if (g_pre % 30 == 0) {
        check_stage(g_wrap_hide, "local_player_hide");
        check_stage(g_wrap_equip, "render_equipment_models_ag2");
        check_stage(g_wrap_vis, "local_visual_equipment_hide");
        check_stage(g_wrap_model, "dynamic_render_model");
    }
}

}  // namespace

namespace kui {

// Plugin main: what sigdb found; the client world's Pre does the rest (nothing is wrapped until the player is invisible).
bool self_invisible_init() {
    if (g_api->side() != KILN_SIDE_CLIENT) return false;
    const KilnGateFunctionsApi* gf = gf_api();
    const bool ok = g_api->feature(ks("ui.self_invisible")) && kiln::gate::functions::render::outlineSetDissolve::is_resolved(gf) &&
                    kiln::gate::functions::render::outlineSetDissolveEdge::is_resolved(gf) &&
                    g_api->constant(ks("outline/scene.renderer"), &g_renderer_off) == KILN_OK;
    if (!ok) {
        logf(KILN_LOG_INFO, "render: an invisible player's own faint body is off on this build (feature ui.self_invisible)");
        return false;
    }
    KilnHandle h = 0;
    if (g_api->subscribe_world_tick(g_owner, KILN_WORLD_CLIENT, KILN_TICK_PRE, &on_client_pre, nullptr, &h) != KILN_OK) {
        fail("the client world's tick could not be subscribed");
        return false;
    }
    g_phase.store(kWaiting);
    return true;
}

}  // namespace kui
