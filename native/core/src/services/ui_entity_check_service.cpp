// SPDX-License-Identifier: MIT
// gate: binder gameplay (kiln.ui.entitycheck's game side: the server world's components and singletons read on the tick
// thread, the game's interaction test and the press's helpers called under structured-exception guards, the three hooks
// in the game's interaction query; nothing is written; DESIGN 8.1 G15)
// kiln.ui.entitycheck v1 (abi/services/kiln_ui_entity_check.h, since 0.2.0-dev.32.3): the production environment of
// ui_entity_check.cpp. Published on a dedicated server and on a game client (which hosts single player and co-op worlds
// with the same server-world code); the measured builds and their values are the logic's (ui_entity_check.cpp:
// kBuilds). GetComponent (dynamic components) and GetTemplateComponent (template data) are the core's sigdb
// names; the server world and its singletons come from KilnApi. Since 0.2.0-dev.32.17 Kiln's protection is asked too
// (kiln.gameplay.protect host_denies with Interact, looked up until found; without it nothing more is checked).
#include <atomic>
#include <cstddef>
#include <cstring>

#include "../api.h"
#include "../gates.h"
#include "../guard.h"
#include "../image.h"
#include "../log.h"
#include "../registry.h"
#include "../sigdb.h"
#include "../crash.h"
#include "game_functions/items.g.h"
#include "game_functions/ui.g.h"
#include "game_functions/world.g.h"
#include "game_functions_host.h"
#include "service.h"
#include "ui_entity_check.h"
#include "services/kiln_gameplay_protect.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace kiln::entitycheck {
namespace {

namespace gf = gate::functions;

KilnOwner g_owner = 0;

template <uint32_t StableId>
uintptr_t cached_gf_addr(const KilnGateFunctionsApi* api) noexcept {
    if (!api) return 0;
    static std::atomic<const KilnGateFunctionsApi*> s_api{nullptr};
    static std::atomic<uintptr_t> s_addr{0};
    if (s_api.load(std::memory_order_acquire) == api) {
        // A cached address holds only while the function is usable now: as address_of, 0 once its capability is off
        // (state UNAVAILABLE), so the caller takes its raw path and gf::call is never refused. One lock-free state() read.
        // (Wave 2 replaces this cache with gf::address().)
        if (const uintptr_t addr = s_addr.load(std::memory_order_relaxed); addr != 0)
            return gf::is_resolved(StableId, api) ? addr : 0;
    }
    const uintptr_t resolved = gf::address_of(StableId, api);
    if (resolved != 0) {
        s_addr.store(resolved, std::memory_order_relaxed);
        s_api.store(api, std::memory_order_release);
    } else if (s_api.load(std::memory_order_acquire) != api) {
        s_addr.store(0, std::memory_order_relaxed);
        s_api.store(api, std::memory_order_release);
    }
    return resolved;
}

uintptr_t component(uintptr_t world, uint32_t hash, uint32_t entity) {
    const KilnGateFunctionsApi* gf_api = gate::game_functions::table();
    if (!gf_api || !world || !entity) return 0;
    struct Slice {
        void* ptr;
        uint64_t size;
    } s = {nullptr, 0};
    if (!gf::world::getComponent::call(gf_api, 0, &s, reinterpret_cast<void*>(world), hash, entity)) return 0;
    return reinterpret_cast<uintptr_t>(s.ptr);
}
uintptr_t template_component(uintptr_t world, uint32_t hash, uint32_t entity) {
    const KilnGateFunctionsApi* gf_api = gate::game_functions::table();
    if (!gf_api || !world || !entity) return 0;
    const auto r = gf::world::getTemplateComponent::call(gf_api, 0, reinterpret_cast<void*>(world), hash, entity);
    return r ? reinterpret_cast<uintptr_t>(r.value) : 0;
}
bool call_candidate(uintptr_t, uint8_t* out, uintptr_t block, uint32_t target, uint8_t perm) {
    const KilnGateFunctionsApi* gf_api = gate::game_functions::table();
    if (!gf_api) return false;
    // r8, a5, a6 and the float are read only by the geometry, which Kiln's geometry hook never lets run
    return static_cast<bool>(gf::ui::entityCheckCandidate::call(
        gf_api, 0, out, reinterpret_cast<void*>(block), nullptr, target, nullptr, nullptr, perm, 0.0f));
}
bool call_bool(uintptr_t fn, uintptr_t a, uintptr_t b, bool* out) {
    const KilnGateFunctionsApi* gf_api = gate::game_functions::table();
    if (!gf_api || !fn) return false;
    if (fn == cached_gf_addr<gf::ui::entityCheckBuffLock::kStableId>(gf_api)) {
        const auto r = gf::ui::entityCheckBuffLock::call(gf_api, 0, reinterpret_cast<const void*>(a),
                                                         reinterpret_cast<const void*>(b));
        if (!r) return false;
        *out = r.value;
        return true;
    }
    if (fn == cached_gf_addr<gf::ui::entityCheckDaytimeLock::kStableId>(gf_api)) {
        const auto r = gf::ui::entityCheckDaytimeLock::call(gf_api, 0, reinterpret_cast<const void*>(a),
                                                            reinterpret_cast<const void*>(b));
        if (!r) return false;
        *out = r.value;
        return true;
    }
    if (fn == cached_gf_addr<gf::ui::entityCheckToggleLock::kStableId>(gf_api)) {
        const auto r = gf::ui::entityCheckToggleLock::call(gf_api, 0, reinterpret_cast<const void*>(a),
                                                           static_cast<uint64_t>(b));
        if (!r) return false;
        *out = r.value;
        return true;
    }
    return false;
}
bool call_permissions(uintptr_t, uint32_t id, uintptr_t infos, uint8_t* out) {
    const KilnGateFunctionsApi* gf_api = gate::game_functions::table();
    if (!gf_api) return false;
    return static_cast<bool>(
        gf::ui::entityCheckPermissions::call(gf_api, 0, out, id, reinterpret_cast<const void*>(infos)));
}
bool call_guid_to_seq(uintptr_t fn, uintptr_t guid, uint32_t* out) {
    const KilnGateFunctionsApi* gf_api = gate::game_functions::table();
    if (!gf_api || !fn) return false;
    // `fn` is ui/EntityCheckGuidToSeq (whole-body pattern, checked against the game's own call at install), the symbol
    // of the catalog's ui.entityCheckGuidToSeq; the call goes to the function the check verified.
    if (cached_gf_addr<gf::ui::entityCheckGuidToSeq::kStableId>(gf_api) != fn) return false;
    const auto r = gf::ui::entityCheckGuidToSeq::call(gf_api, 0, reinterpret_cast<const void*>(guid));
    if (!r) return false;
    *out = r.value;
    return true;
}
bool call_sequence(uintptr_t, uint32_t id, uintptr_t registry, uintptr_t* out) {
    const KilnGateFunctionsApi* gf_api = gate::game_functions::table();
    if (!gf_api) return false;
    const auto r = gf::ui::entityCheckSequence::call(gf_api, 0, id, reinterpret_cast<const void*>(registry));
    if (!r) return false;
    *out = reinterpret_cast<uintptr_t>(r.value);
    return true;
}
bool call_done(KilnUiEntityCheckDoneFn fn, uint64_t id, uint32_t why, const char* reason, void* user) {
    crash::Capture cap{};
    unsigned long code = 0;
    __try {
        fn(id, why, reason, user);
        return true;
    } __except (crash::filter(GetExceptionInformation(), &cap, &code)) {
        crash::report(cap, "kiln.ui.entitycheck done callback", reinterpret_cast<const void*>(fn));
        return false;
    }
}

// kiln.gameplay.protect (kiln-gameplay, which may load after the core): looked up until found, then kept; tick thread
std::atomic<const KilnGameplayProtectApi*> g_protect{nullptr};
const KilnGameplayProtectApi* protect() {
    const KilnGameplayProtectApi* t = g_protect.load(std::memory_order_acquire);
    if (t) return t;
    t = static_cast<const KilnGameplayProtectApi*>(api()->service(
        KilnStr{KILN_GAMEPLAY_PROTECT_SERVICE, sizeof(KILN_GAMEPLAY_PROTECT_SERVICE) - 1}, KILN_GAMEPLAY_PROTECT_VERSION));
    if (!t || t->header.size < offsetof(KilnGameplayProtectApi, host_denies) + sizeof(void*) || !t->host_denies)
        return nullptr;  // not there (yet), or older than 0.2.0-dev.32.17
    g_protect.store(t, std::memory_order_release);
    return t;
}
bool protect_denies(uint32_t player, uint32_t target, uint32_t* object, uint32_t* zone) {
    const KilnGameplayProtectApi* t = protect();
    return t && t->host_denies(player, target, KILN_GAMEPLAY_DENY_INTERACT, object, zone);
}

void (*g_tick_fn)(void*) = nullptr;
void* g_tick_user = nullptr;
void KILN_CALL on_tick(const KilnTickInfo*, void*) {
    if (g_tick_fn) g_tick_fn(g_tick_user);
}

void wire() {
    CheckEnv& e = env();
    e.qualified = [](const char* f, std::string* why) { return sigdb::qualified(f, why); };
    e.feature_open = [](const char* n) { return sigdb::feature(n) && !gates::is_held(n); };
    e.symbol = [](const char* n, uintptr_t* out) { return sigdb::symbol(n, out) && *out != 0; };
    e.constant = [](const char* n, int64_t* out) { return sigdb::constant(n, out); };
    e.hook_mid = nullptr;
    e.subscribe_tick = [](void (*fn)(void*), void* user) {
        g_tick_fn = fn;
        g_tick_user = user;
        KilnHandle h = 0;
        return api()->subscribe_world_tick(g_owner, KILN_WORLD_SERVER, KILN_TICK_POST, &on_tick, nullptr, &h) == KILN_OK;
    };
    e.owner_alive = [](KilnOwner o) { return reg::owner_alive(o); };
    e.world = []() -> uintptr_t { return api()->world(KILN_WORLD_SERVER); };
    e.component = &component;
    e.template_component = &template_component;
    e.singleton = [](uintptr_t world, const char* name) -> uintptr_t {
        return world ? api()->singleton(world, KilnStr{name, std::strlen(name)}) : 0;
    };
    e.read = [](void* dst, uintptr_t src, size_t n) { return src != 0 && guard::copy(dst, src, n); };
    e.call_candidate = &call_candidate;
    e.call_bool = &call_bool;
    e.call_permissions = &call_permissions;
    e.call_guid_to_seq = &call_guid_to_seq;
    e.call_sequence = &call_sequence;
    e.call_done = &call_done;
    e.protect_denies = &protect_denies;
    e.log = [](int level, const char* text) { kiln::log::write(level, "kiln", text); };
}

bool init() {
    wire();
    g_owner = reg::owner_create("kiln.ui.entitycheck");
    if (reg::add_owner_retiring(g_owner, [](KilnOwner owner, void*) { owner_retired(owner); }, nullptr, nullptr) != KILN_OK)
        return false;
    uintptr_t gc = 0, gt = 0;
    if (!sigdb::symbol("GetComponent", &gc) || !gc ||
        !sigdb::symbol("GetTemplateComponent", &gt) || !gt) {
        KLOG_W("ui.entity_check: GetComponent or GetTemplateComponent did not resolve: the server's check is off");
        env().component = nullptr;  // ensure() refuses without them
        env().template_component = nullptr;
    }
    return true;  // availability is per call (status says why not)
}

}  // namespace
}  // namespace kiln::entitycheck

// kiln.ui.entitycheck v1 (0.2.0-dev.32.3, EMBER #14d v2): the server's yes or no before a client opens a chest, factory or
// altar screen; on a dedicated server and on a hosting client. The first status or check schedules its two hooks for the
// next server tick (never patches on a calling worker).
KILN_SERVICE(ui_entity_check, KILN_UI_ENTITY_CHECK_SERVICE, KILN_UI_ENTITY_CHECK_VERSION, kiln::entitycheck::table(),
             &kiln::entitycheck::init);
