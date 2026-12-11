// SPDX-License-Identifier: MIT
// gate: binder playerState (the focus update's notify test: a register the game does not use after it, no component write)
// kiln.special_ability v1 (kiln#259): the game's own "special ability full" notification.
//
// The site (sigdb abilities/SpecialAbilityChargeCheck, gameFunctions abilities.specialAbilityUpdate.chargeCheck) is the
// first instruction of the game's test `mov eax, [rsp + max]; cmp [rsp + previous], eax; jge skip; cmp edi, eax; jl
// skip` before it sends its NotifyEvent; edi = the value after the step's gains. edi is dead after the test on both
// paths (the send path reloads rdi from the frame, the skip path from [rbp+..]), so a modify tap raising edi only
// changes the outcome of the test. world comes from the job's storage kind (items.jobStorage + sigdb storage.kind, as
// kiln.jump reads it): 0 authority, 1 prediction; another kind is left alone. entity from world.currentEntityId on the
// ProgramContext in r12 (the update keeps it there and in its home slot for the whole loop and reloads r12 from it
// before the test). The frame slots come from sigdb (abilities/sa.max_slot, abilities/sa.old_slot).
#include <windows.h>

#include <cstddef>
#include <cstdio>
#include <cstring>
#include <mutex>

#include "../../core/src/owners_internal.h"
#include "game_functions/abilities.g.h"
#include "game_functions/items.g.h"
#include "game_functions/world.g.h"
#include "kiln_hook.hpp"
#include "special_full.h"
#include "special_full_logic.h"

namespace kiln::special {
namespace {
namespace gf = kiln::gate::functions;
using tap = gf::abilities::specialAbilityUpdate::tap_chargeCheck;

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
const KilnOwnersInternalApi* g_owners = nullptr;
Fires g_fires;
Ring g_ring;
std::atomic<uint64_t> g_notified{0}, g_fired{0}, g_faults{0};
std::atomic<bool> g_available{false}, g_installed{false};
std::mutex g_install_mu;
bool g_install_tried = false;
const char* g_reason = "not initialized";  // static strings only
int64_t g_storage_kind = -1, g_max_slot = -1, g_old_slot = -1;
// kiln-game-value: not a game value: a sanity bound on the sigdb captures above (frame slots and storage.kind are small)
constexpr int64_t kSlotLimit = 1024;

KilnStr kstr(const char* text) { return {text, std::strlen(text)}; }

// The tap body (job thread). Reads only; the one write is the value register, through the modify event.
void body(tap::ModifyEvent& ev) {
    const auto* frame = static_cast<const uint8_t*>(ev.frame);
    if (!frame) return;
    int32_t previous = 0, max = 0;
    std::memcpy(&max, frame + g_max_slot, sizeof max);
    std::memcpy(&previous, frame + g_old_slot, sizeof previous);
    const int32_t value = static_cast<int32_t>(static_cast<uint32_t>(ev.value));
    const bool natural = game_notifies(previous, value, max);
    if (!natural && (g_fires.pending() == 0 || !can_force(previous, max))) return;  // the per-step fast path
    void* program = const_cast<void*>(ev.programContext);
    if (!program) return;
    void* job = *static_cast<void**>(program);
    if (!job) return;
    const auto st = gf::items::jobStorage::call(g_owner, job);
    if (!st.ok() || !st.value) return;
    const uint8_t world = static_cast<const uint8_t*>(st.value)[g_storage_kind];
    if (world != KILN_SPECIAL_WORLD_SERVER && world != KILN_SPECIAL_WORLD_PREDICTION) return;
    KilnEntity entity = 0;
    (void)gf::world::currentEntityId::call(g_owner, program, &entity);
    TapInput in{previous, value, max, world, entity};
    bool recorded = false;
    if (decide(in, g_fires, g_ring, GetTickCount64(), &recorded)) {
        ev.value = kForcedValue;
        g_fired.fetch_add(1, std::memory_order_relaxed);
    }
    if (recorded) g_notified.fetch_add(1, std::memory_order_relaxed);
}

void guarded_body(tap::ModifyEvent& ev) {
    __try {
        body(ev);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_faults.fetch_add(1, std::memory_order_relaxed);
    }
}

void on_check(tap::ModifyEvent& ev) { guarded_body(ev); }

void KILN_CALL on_owner_retiring(KilnOwner owner, void*) { g_fires.retire_owner(owner); }

// First use: the tap goes in (never at plugin start: an unused service costs no hook on the game's per-step path).
bool ensure_installed() {
    if (g_installed.load(std::memory_order_acquire)) return true;
    if (!g_available.load(std::memory_order_acquire)) return false;
    std::lock_guard lk(g_install_mu);
    if (g_installed.load(std::memory_order_acquire)) return true;
    if (g_install_tried) return false;
    g_install_tried = true;
    auto sub = tap::modify(g_owner, &on_check, 0, 0, "kiln.special_ability/chargeCheck");
    if (!sub) {
        g_reason = "abilities.specialAbilityUpdate.chargeCheck tap installation failed";
        return false;
    }
    (void)sub.detach();
    g_reason = "";
    g_installed.store(true, std::memory_order_release);
    return true;
}

void write_reason(char* dst, size_t cap, const char* src) {
    std::snprintf(dst, cap, "%s", src ? src : "");
}

KilnResult KILN_CALL t_status(KilnSpecialStatus* out) {
    if (!out || out->size < sizeof(KilnSpecialStatus)) return KILN_ERR_INVALID_ARGUMENT;
    (void)ensure_installed();
    KilnSpecialStatus s{};
    s.size = sizeof s;
    s.available = g_available.load(std::memory_order_acquire) ? 1u : 0u;
    s.installed = g_installed.load(std::memory_order_acquire) ? 1u : 0u;
    s.pending = g_fires.pending();
    s.notified = g_notified.load(std::memory_order_relaxed);
    s.fired = g_fired.load(std::memory_order_relaxed);
    s.faults = g_faults.load(std::memory_order_relaxed);
    {
        std::lock_guard lk(g_install_mu);
        write_reason(s.reason, sizeof s.reason, g_reason);
    }
    *out = s;
    return KILN_OK;
}

KilnResult KILN_CALL t_copy_recent(uint64_t after, KilnSpecialFull* out, uint32_t capacity, uint32_t* out_count,
                                   uint64_t* out_last) {
    if (!out_count || (capacity > 0 && !out)) return KILN_ERR_INVALID_ARGUMENT;
    (void)ensure_installed();
    g_ring.copy(after, out, capacity, out_count, out_last);
    return KILN_OK;
}

KilnResult KILN_CALL t_fire(KilnOwner owner, KilnEntity entity, uint32_t world) {
    if (world != KILN_SPECIAL_WORLD_SERVER && world != KILN_SPECIAL_WORLD_PREDICTION) return KILN_ERR_INVALID_ARGUMENT;
    if (owner) {
        uint32_t grants = 0;
        if (g_owners->grants(owner, &grants) != KILN_OK) return KILN_ERR_REVOKED;  // liveness only
    }
    if (!ensure_installed()) return KILN_ERR_UNAVAILABLE;
    const uint64_t now = GetTickCount64();
    g_fires.expire(now);
    g_fires.add(Request{owner, entity, static_cast<uint8_t>(world), now + KILN_SPECIAL_FIRE_MS});
    return KILN_OK;
}

const KilnSpecialAbilityApi kTable = {
    {sizeof(KilnSpecialAbilityApi), KILN_SPECIAL_ABILITY_VERSION}, &t_status, &t_copy_recent, &t_fire};

void check_available() {
    if (!g_api->feature(kstr("abilities.special_full"))) {
        g_reason = "abilities.special_full is unavailable on this game build";
        return;
    }
    if (!tap::is_resolved()) {
        g_reason = "abilities/SpecialAbilityChargeCheck did not resolve";
        return;
    }
    if (!gf::world::currentEntityId::is_resolved() || !gf::items::jobStorage::is_resolved()) {
        g_reason = "world/CurrentEntityId or items/JobStorage did not resolve";
        return;
    }
    if (g_api->constant(kstr("storage.kind"), &g_storage_kind) != KILN_OK || g_storage_kind < 0 ||
        g_api->constant(kstr("abilities/sa.max_slot"), &g_max_slot) != KILN_OK || g_max_slot < 0 ||
        g_api->constant(kstr("abilities/sa.old_slot"), &g_old_slot) != KILN_OK || g_old_slot < 0 ||
        g_max_slot > kSlotLimit || g_old_slot > kSlotLimit || g_storage_kind > kSlotLimit) {
        g_reason = "the focus test's frame slots or storage.kind did not resolve";
        return;
    }
    g_owners = static_cast<const KilnOwnersInternalApi*>(g_api->service(kstr(KILN_OWNERS_INTERNAL_SERVICE), 1));
    if (!g_owners || g_owners->header.size < offsetof(KilnOwnersInternalApi, grants) + sizeof g_owners->grants ||
        !g_owners->grants) {
        g_reason = "owner liveness is unavailable";
        return;
    }
    const auto* hooks = kiln::hooks_v2(g_api);
    KilnHandle observer = 0;
    if (!hooks ||
        hooks->header.size < offsetof(KilnHooksApi, subscribe_owner_retiring) + sizeof hooks->subscribe_owner_retiring ||
        !hooks->subscribe_owner_retiring ||
        hooks->subscribe_owner_retiring(g_owner, on_owner_retiring, nullptr, &observer) != KILN_OK) {
        g_reason = "owner cleanup is unavailable";
        return;
    }
    g_reason = "not used yet (the tap goes in at the first call)";
    g_available.store(true, std::memory_order_release);
}

}  // namespace

void main(const KilnApi* api, KilnOwner owner) {
    g_api = api;
    g_owner = owner;
    check_available();
    char line[256];
    const int n = std::snprintf(line, sizeof line, "special_ability: available %u%s%s",
                                unsigned(g_available.load()), g_available.load() ? "" : ": ",
                                g_available.load() ? "" : g_reason);
    if (n > 0) api->log(owner, g_available.load() ? KILN_LOG_INFO : KILN_LOG_WARN, kstr(line));
    // Always published: status explains why it is off; fire refuses when it cannot work.
    api->register_service(owner, kstr(KILN_SPECIAL_ABILITY_SERVICE), &kTable);
}

}  // namespace kiln::special
