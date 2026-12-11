// SPDX-License-Identifier: MIT
// gate: binder creatureState (kiln.combat.release, 0.2.0-dev.32.37: two mid links inside the game's actor sequence spawner; the count register and the spawn parameters (the extras' turn and consume, every spawn's direction and launch speed) are decided by Kiln.Combat's handlers, behaviour hooks D7, not game data a mod writes)
// kiln.combat.release (native/core/abi/services/kiln_combat_release.h; Kiln.Combat's Combat.OnRelease): the projectile
// count and spread of a shot. Published by kiln-combat.dll next to kiln.combat.
//
// sigdb feature combat.release (sigdb/symbols/server.d/combat-release.json) gives the two sites in items/ActorSpawnUpdate's
// SpawnEntityEvent branch (the count RollCount returned, each spawn of the loop), the frame's Actor slot and the spawn
// parameters' consume byte, rotation and launch velocity; kiln.types gives the trigger context's and the event's fields (read when the
// first dispatcher is set: kiln.types loads after this plugin). release_core.h is what the links do (host-tested). The
// links go in through kiln.gate.functions the first time a dispatcher is set (checked), never before, and stay for the
// process; with no dispatcher the count link clears this thread's shot and returns after one atomic load, the spawn
// link finds no shot. A refused release with `refund` hands its Actor to kiln.combat.cast's payment link (cast.cpp), which
// skips the shooter's PayUsageCost payments of the same step.
#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>

#include "game_functions/items.g.h"
#include "game_functions/world.g.h"
#include "kiln_api.h"
#include "kiln_game_enum.hpp"
#include "release_core.h"
#include "services/kiln_caps.h"
#include "services/kiln_combat_release.h"

namespace kc::release {
void boot(const KilnApi* api, KilnOwner owner);
}  // namespace kc::release
namespace kc::cast {
bool install_refunds();       // cast.cpp: tick thread, the payment link (once, checked)
void waive(const void* actor);  // cast.cpp: worker thread, this step's payments of the Actor are skipped
}  // namespace kc::cast

namespace {
using namespace kc::release;
namespace gf = kiln::gate::functions;
namespace asu = gf::items::actorSpawnUpdate;

struct Dispatch {
    KilnReleaseFn fn = nullptr;
    void* user = nullptr;
};

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
Layout g_L;
int64_t g_world_storage = 0, g_storage_kind = 0;
bool g_available = false;
bool g_reflected = false;
std::atomic<bool> g_installed{false};
std::atomic<const Dispatch*> g_dispatch{nullptr};
std::atomic<uint64_t> c_dispatched{0}, c_changed{0}, c_extras{0}, c_other{0}, c_faults{0}, c_slow{0}, c_turned{0}, c_scaled{0};
std::mutex g_mu;       // installation, the detail text
std::string g_detail;  // why available / installed is 0
thread_local Shot t_shot;
LARGE_INTEGER g_freq{};

constexpr char kRow[] = "combat.release";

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
#define LOGW(...) logf(KILN_LOG_WARN, "release: " __VA_ARGS__)
#define LOGI(...) logf(KILN_LOG_INFO, "release: " __VA_ARGS__)

// ---- reads of game memory under SEH (no C++ object with a destructor in these frames, as __try requires) ----

void* seh_job(void* program_ctx) {
    __try {
        return *static_cast<void**>(program_ctx);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return nullptr;
    }
}

int seh_byte(const uint8_t* p) {
    __try {
        return *p;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

// The program's entity storage is the server world's (not a host's client world or prediction storage).
bool server_storage(void* program_ctx, uintptr_t world) {
    if (!program_ctx || !world) return false;
    void* job = seh_job(program_ctx);
    if (!job) return false;
    const auto r = gf::items::jobStorage::call(g_owner, job);
    if (!r.ok() || !r.value) return false;
    const auto* storage = static_cast<const uint8_t*>(r.value);
    if (reinterpret_cast<uintptr_t>(storage) != world + static_cast<uintptr_t>(g_world_storage)) return false;
    return seh_byte(storage + g_storage_kind) == 0;  // 0: the authority's storage (else prediction or client)
}

bool seh_describe(const uint8_t* frame, const uint8_t* event, const uint8_t* sub, uint32_t shooter, int32_t game_count,
                  KilnReleaseEvent* out, const void** actor_out) {
    __try {
        const uint8_t* actor = *reinterpret_cast<const uint8_t* const*>(frame + g_L.actor);
        *out = describe(g_L, actor, event, sub, shooter, game_count);
        *actor_out = actor;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

uint32_t seh_spawn(Shot* shot, const void* event, uint8_t* params) {
    __try {
        return spawn(shot, event, params, g_L);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        shot->event = nullptr;
        return 0;
    }
}

bool guarded(KilnReleaseFn fn, KilnReleaseEvent* e, void* user, uint64_t* elapsed_ns) {
    LARGE_INTEGER a, b;
    QueryPerformanceCounter(&a);
    bool ok = true;
    __try {
        fn(e, user);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        ok = false;
    }
    QueryPerformanceCounter(&b);
    *elapsed_ns = g_freq.QuadPart ? static_cast<uint64_t>((b.QuadPart - a.QuadPart) * 1000000000.0 / g_freq.QuadPart) : 0;
    return ok;
}

uint32_t shooter_of(void* program_ctx) {
    if (!program_ctx) return 0;
    uint32_t id = 0;
    const auto r = gf::world::currentEntityId::call(g_owner, program_ctx, &id);
    return (r.ok() && r.value) ? *static_cast<uint32_t*>(r.value) : 0;
}

// ---- the mid links (the game's worker thread) ----

void on_count(asu::tap_releaseCount::ModifyEvent& ev) {
    t_shot.event = nullptr;  // a shot never outlives its own loop
    const Dispatch* d = g_dispatch.load(std::memory_order_acquire);
    if (!d) return;
    const uintptr_t world = g_api->server_world ? g_api->server_world() : 0;
    if (!server_storage(ev.programCtx, world)) {
        c_other.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    KilnReleaseEvent e;
    const void* actor = nullptr;
    if (!seh_describe(static_cast<const uint8_t*>(ev.frameBase), static_cast<const uint8_t*>(ev.event),
                      static_cast<const uint8_t*>(ev.subSequence), shooter_of(ev.programCtx), ev.count, &e, &actor)) {
        if (c_faults.fetch_add(1, std::memory_order_relaxed) < 3) LOGW("an event could not be read: the game's count stood");
        return;
    }
    uint64_t ns = 0;
    const bool ok = guarded(d->fn, &e, d->user, &ns);
    c_dispatched.fetch_add(1, std::memory_order_relaxed);
    if (ns > 200000 && c_slow.fetch_add(1, std::memory_order_relaxed) < 5) LOGW("the dispatcher took over 0.2 ms");
    if (!ok) {
        if (c_faults.fetch_add(1, std::memory_order_relaxed) < 3) LOGW("the dispatcher faulted: the game's count stood");
        return;
    }
    const int32_t count = decide(e, ev.event, &t_shot);
    if (count != ev.count) {
        c_changed.fetch_add(1, std::memory_order_relaxed);
        ev.count = count;
    }
    if (refunds(e, count) && actor) kc::cast::waive(actor);
}

void on_spawn(const asu::tap_releaseSpawn::Event& ev) {
    if (!t_shot.event) return;
    const uint32_t changed = seh_spawn(&t_shot, ev.event, static_cast<uint8_t*>(ev.params));
    if (changed & kSpawnExtra) c_extras.fetch_add(1, std::memory_order_relaxed);
    if (changed & kSpawnTurned) c_turned.fetch_add(1, std::memory_order_relaxed);
    if (changed & kSpawnScaled) c_scaled.fetch_add(1, std::memory_order_relaxed);
}

// ---- installation (tick thread, under g_mu) ----

// The trigger context's and the event's fields, by name from the build's reflection (kiln.types loads after this plugin).
bool reflect() {
    if (g_reflected) return true;
    const KilnTypesApi* t = kiln::game_enum::types(g_api);
    if (!t) {
        g_detail = "kiln.types is not loaded: the shot's fields are read from the build's reflection";
        return false;
    }
    struct F {
        const char* type;
        const char* name;
        uint64_t off = 0;
        uint32_t size = 0;
    } f[] = {{"keen::ecs::Actor", "currentAction"},
             {"keen::actor::ActionSequence", "triggerContext"},
             {"keen::actor::ActionSequenceTriggerContext", "sequenceRuntimeId"},
             {"keen::actor::SequenceRuntimeId", "sequenceId"},
             {"keen::actor::ActionSequenceTriggerContext", "usedItem"},
             {"keen::actor::ActionSequenceTriggerContext", "usedAmmunition"},
             {"keen::ItemInstanceInfo", "itemId"},
             {"keen::actor::SpawnEntityEvent", "templateReference"},
             {"keen::actor::SpawnEntityEvent", "consume"},
             {"keen::actor::SpawnEntityEvent", "isProjectile"},
             {"keen::actor::SpawnEntityEvent", "requiredSkill"},
             {"keen::actor::SpawnEntityEvent", "chance"}};
    for (auto& x : f)
        if (!reflected_field(t, x.type, x.name, &x.off, &x.size)) {  // a base's fields too (Actor.currentAction is BaseActor's)
            g_detail = std::string(x.type) + "." + x.name + " is not in this build's reflection (kiln.types)";
            return false;
        }
    const uint32_t stride = kiln::game_enum::type_size(t, "keen::BlobVariant<keen::SequenceEvent>");
    // the sizes the reads take: ids and the sequence id are 4 bytes, the template a 16-byte reference, the flags bytes
    if (f[3].size != 4 || f[6].size != 4 || f[7].size != 16 || f[8].size != 1 || f[9].size != 1 || f[10].size != 16 ||
        f[11].size != 4 || stride < 8) {
        g_detail = "the shot's reflected fields are not the sizes kiln.combat.release reads (kiln.types)";
        return false;
    }
    g_L.trigger = static_cast<uint32_t>(f[0].off + f[1].off);
    g_L.sequence_id = static_cast<uint32_t>(f[2].off + f[3].off);
    g_L.used_item = static_cast<uint32_t>(f[4].off + f[6].off);
    g_L.used_ammo = static_cast<uint32_t>(f[5].off + f[6].off);
    g_L.ev_template = static_cast<uint32_t>(f[7].off);
    g_L.ev_consume = static_cast<uint32_t>(f[8].off);
    g_L.ev_projectile = static_cast<uint32_t>(f[9].off);
    g_L.ev_skill = static_cast<uint32_t>(f[10].off);
    g_L.ev_chance = static_cast<uint32_t>(f[11].off);
    g_L.variant_size = stride;
    g_reflected = true;
    LOGI("fields from kiln.types: trigger +0x%x (sequence +0x%x, used item +0x%x, ammunition +0x%x), event template +0x%x, "
         "requiredSkill +0x%x, chance +0x%x, consume +0x%x, isProjectile +0x%x, event header %u bytes",
         g_L.trigger, g_L.sequence_id, g_L.used_item, g_L.used_ammo, g_L.ev_template, g_L.ev_skill, g_L.ev_chance,
         g_L.ev_consume, g_L.ev_projectile, g_L.variant_size);
    return true;
}

bool install_links() {
    if (g_installed.load()) return true;
    auto fail = [&](const char* label, KilnResult rc) {
        if (rc == KILN_HOOKS_ERR_UNCHECKED)
            LOGW("tap %s failed: a thread could not be checked (status %d)", label, static_cast<int>(rc));
        else
            LOGW("tap %s failed (status %d)", label, static_cast<int>(rc));
        g_detail = "a mid link inside items/ActorSpawnUpdate could not be installed (kiln.log)";
        return false;
    };
    // the spawn link first: a count link without it would add projectiles it cannot turn
    gf::Subscription s_spawn = asu::tap_releaseSpawn::observe<&on_spawn>(g_owner, 0, KILN_GF_SUB_CHECKED, "combat/ReleaseSpawn");
    if (!s_spawn) return fail("combat/ReleaseSpawn", s_spawn.status());
    gf::Subscription s_count = asu::tap_releaseCount::modify<&on_count>(g_owner, 0, KILN_GF_SUB_CHECKED, "combat/ReleaseCount");
    if (!s_count) return fail("combat/ReleaseCount", s_count.status());
    // kept for the process (revoked on owner retirement; never unhooked during DLL_PROCESS_DETACH)
    (void)s_spawn.detach();
    (void)s_count.detach();
    g_detail.clear();
    g_installed.store(true);
    LOGI("links in: count %p, spawn %p", reinterpret_cast<void*>(asu::tap_releaseCount::address()),
         reinterpret_cast<void*>(asu::tap_releaseSpawn::address()));
    return true;
}

// ---- the table ----
KilnResult KILN_CALL t_set_dispatcher(KilnReleaseFn fn, void* user) {
    if (!g_api->on_tick_thread()) return KILN_ERR_WRONG_THREAD;
    if (!g_available) return KILN_ERR_UNAVAILABLE;
    if (!fn) {
        g_dispatch.store(nullptr, std::memory_order_release);
        return KILN_OK;
    }
    {
        std::lock_guard lock(g_mu);
        if (!reflect() || !install_links()) return KILN_ERR_UNAVAILABLE;
        // kept for the process: a call in flight may still read the one it loaded (dispatchers change a handful of times)
        g_dispatch.store(new Dispatch{fn, user}, std::memory_order_release);
    }
    // refunds: the payment link (kiln.combat.cast's); off there (its status says why), a refused release is paid as the game would
    (void)kc::cast::install_refunds();
    return KILN_OK;
}

KilnResult KILN_CALL t_status(KilnReleaseStatus* out) {
    if (!out || out->size < sizeof(KilnReleaseStatus)) return KILN_ERR_INVALID_ARGUMENT;
    *out = KilnReleaseStatus{};
    out->size = sizeof *out;
    out->available = g_available;
    out->installed = g_installed.load();
    out->dispatcher = g_dispatch.load() != nullptr;
    out->dispatched = c_dispatched.load(), out->changed = c_changed.load(), out->extras = c_extras.load();
    out->other_world = c_other.load(), out->faults = c_faults.load(), out->slow = c_slow.load();
    out->turned = c_turned.load(), out->scaled = c_scaled.load();
    std::lock_guard lock(g_mu);
    std::snprintf(out->detail, sizeof out->detail, "%s", g_detail.c_str());
    return KILN_OK;
}

const KilnCombatReleaseApi kTable = {{sizeof(KilnCombatReleaseApi), KILN_COMBAT_RELEASE_VERSION}, &t_set_dispatcher, &t_status};

bool cst(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }

bool resolve() {
    if (!g_api->feature(KilnStr{kRow, sizeof kRow - 1})) {
        g_detail = "sigdb combat.release did not resolve on this build (items/ActorSpawnUpdate's spawn sites or its frame slots)";
        return false;
    }
    int64_t v[6] = {};
    static const char* const kNames[6] = {"combat/release.actor", "combat/release.params_consume", "combat/release.params_rot",
                                          "world.storage", "storage.kind", "combat/release.params_velocity"};
    for (int i = 0; i < 6; ++i)
        if (!cst(kNames[i], &v[i])) {
            g_detail = std::string("sigdb constant ") + kNames[i] + " is missing";
            return false;
        }
    // the rotation is 4 floats, the velocity 3; the consume byte lies outside both and they do not overlap; the Actor
    // slot is a frame displacement
    const auto inside = [](int64_t at, int64_t from, int64_t size) { return at >= from && at < from + size; };
    if (v[0] == 0 || v[1] <= 0 || v[2] <= 0 || v[5] <= 0 || v[1] > 0x1000 || v[2] > 0x1000 || v[5] > 0x1000 ||
        inside(v[1], v[2], 16) || inside(v[1], v[5], 12) || inside(v[5], v[2], 16) || inside(v[2], v[5], 12) || v[3] <= 0 ||
        v[4] < 0) {
        g_detail = "items/ActorSpawnUpdate's frame slots on this build are not the layout kiln.combat.release reads";
        return false;
    }
    g_L.actor = static_cast<int32_t>(v[0]);
    g_L.params_consume = static_cast<uint32_t>(v[1]);
    g_L.params_rot = static_cast<uint32_t>(v[2]);
    g_L.params_vel = static_cast<uint32_t>(v[5]);
    g_world_storage = v[3];
    g_storage_kind = v[4];
    if (!asu::tap_releaseCount::is_resolved() || !asu::tap_releaseSpawn::is_resolved()) {
        g_detail = "a mid site of items/ActorSpawnUpdate is missing";
        return false;
    }
    if (!gf::items::jobStorage::is_resolved() || !gf::world::currentEntityId::is_resolved() || !g_api->server_world) {
        g_detail = "the server-world check (items/JobStorage, world/CurrentEntityId) is not available on this build";
        return false;
    }
    return true;
}

void report_row() {
    const auto* caps = static_cast<const KilnCapsApi*>(g_api->service(KilnStr{KILN_CAPS_SERVICE, std::strlen(KILN_CAPS_SERVICE)}, 1));
    if (!caps || !caps->report) return;
    const std::string text = g_available ? "a shot's projectile count, spread, direction and launch speed can be changed (the server world's actor sequence spawner)"
                                         : g_detail;
    caps->report(g_owner, KilnStr{kRow, sizeof kRow - 1}, g_available ? KILN_CAP_AVAILABLE : KILN_CAP_UNAVAILABLE,
                 g_available ? KILN_CAP_REASON_NONE : KILN_CAP_REASON_SYMBOL_MISSING, KilnStr{text.data(), text.size()});
}

}  // namespace

namespace kc::release {

void boot(const KilnApi* api, KilnOwner owner) {
    g_api = api;
    g_owner = owner;
    gf::bind_from(api);
    QueryPerformanceFrequency(&g_freq);
    {
        std::lock_guard lock(g_mu);
        g_available = resolve();
    }
    if (g_available)
        LOGI("spawn sites resolved (Actor at rbp%+d, params consume +0x%x, rotation +0x%x, velocity +0x%x); links go in with the first handler",
             g_L.actor, g_L.params_consume, g_L.params_rot, g_L.params_vel);
    else
        LOGI("off: %s", g_detail.c_str());
    report_row();
    // published even when off: set_dispatcher answers UNAVAILABLE and status says why
    api->register_service(owner, KilnStr{KILN_COMBAT_RELEASE_SERVICE, std::strlen(KILN_COMBAT_RELEASE_SERVICE)}, &kTable);
}

}  // namespace kc::release
