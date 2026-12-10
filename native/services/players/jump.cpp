// SPDX-License-Identifier: MIT
// gate: binder playerState (jump candidate selection: the chooser's result byte, not a component write)
// Step 1's players.jumpTypeChooser.jumpTypeChosen is the shared epilogue before rbx is restored: rbx=result, rdi=choice context.
// Both pinned exes: the caller S 0xb4590 / C 0x2c9040 stores [r14] at [rbp+0x40] (+0xa7/+0xaa), passes that block
// as rdx (+0x31c), then calls the chooser (+0x34c). r14 is its input iterator (+0x27), whose first slot is the
// ProgramContext (docs/re/world.md, "The update and its iterator"). The chooser keeps rdx in rdi and rcx in rbx;
// tests/jump_sigdb_test.py checks those registers through the shared return on both exes.
// world.currentEntityId reads ProgramContext.index and the job's current entity list, or returns 0.
// items.jobStorage reads the job's +0x30 storage, as rules.cpp world_kind_of and world/writes.cpp prepare do.
// storage.kind (sigdb, 8 on these builds) distinguishes 0 authority / 1 prediction even in a host.
// No game layout offset is guessed here. Only the caller-owned candidate byte at result+8 is written; result+0
// (status), costs and validation remain the game's. No listener: no game-memory reads or writes at all.
#include <windows.h>

#include <cstddef>
#include <cstdio>
#include <cstring>

#include "../../core/src/owners_internal.h"
#include "game_functions/items.g.h"
#include "game_functions/players.g.h"
#include "game_functions/world.g.h"
#include "jump.h"
#include "jump_logic.h"
#include "kiln_hook.hpp"

namespace kiln::jump {
namespace {
namespace gf = kiln::gate::functions;

static_assert(sizeof(KilnJumpChoice) == 12 && offsetof(KilnJumpChoice, chosen) == 10);
static_assert(sizeof(KilnJumpStatus) == 176 && offsetof(KilnJumpStatus, calls) == 16 &&
              offsetof(KilnJumpStatus, reason) == 48);
static_assert(sizeof(KilnJumpApi) == 32 && offsetof(KilnJumpApi, status) == 24);

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
const KilnOwnersInternalApi* g_owners = nullptr;
Listeners g_listeners;
Counters g_counters;
std::atomic<bool> g_available{false}, g_installed{false};
const char* g_reason = "not initialized";  // set once during main(), before publishing the table; static strings only

int64_t g_storage_kind = -1;

KilnStr kstr(const char* text) { return {text, std::strlen(text)}; }

// No C++ objects with destructors inside an SEH frame. Each callback is isolated: a fault rolls back only its choice.
bool guarded_listener(const Listener& listener, KilnJumpChoice& choice) {
    __try {
        listener.fn(&choice, listener.user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

void body(uintptr_t result, uintptr_t context, const ListenerList& listeners) {
    if (!result || !context) return;
    void* program = *reinterpret_cast<void**>(context);
    if (!program) return;
    void* job = *static_cast<void**>(program);
    if (!job) return;
    const auto st_res = gf::items::jobStorage::call(g_owner, job);
    if (!st_res.ok() || !st_res.value) return;
    const auto* storage = static_cast<const uint8_t*>(st_res.value);
    const uint8_t world = storage[g_storage_kind];
    if (world != KILN_JUMP_WORLD_SERVER && world != KILN_JUMP_WORLD_PREDICTION) return;
    KilnEntity entity = 0;
    (void)gf::world::currentEntityId::call(g_owner, program, &entity);
    apply(*reinterpret_cast<uint8_t*>(result + 8), entity, world, listeners, g_counters, guarded_listener);
}

void guarded_body(uintptr_t result, uintptr_t context, const ListenerList& listeners) {
    __try {
        body(result, context, listeners);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_counters.faults.fetch_add(1, std::memory_order_relaxed);
    }
}

void on_chosen(const gf::players::jumpTypeChooser::tap_jumpTypeChosen::Event& ev) {
    if (g_listeners.empty()) return;
    auto read = g_listeners.read();  // lock-free; lifetime stays outside the SEH frame
    if (const auto* list = read.get()) {
        guarded_body(reinterpret_cast<uintptr_t>(ev.jumpResult), reinterpret_cast<uintptr_t>(ev.choiceCtx), *list);
    }
}

void KILN_CALL on_owner_retiring(KilnOwner owner, void*) { g_listeners.remove_owner(owner); }

KilnResult check_owner(KilnOwner owner) {
    if (!owner) return KILN_OK;
    uint32_t grants = 0;
    return g_owners->grants(owner, &grants);  // liveness only; no grant is required for a jump listener
}

KilnResult KILN_CALL t_listen(KilnOwner owner, KilnJumpFn fn, void* user, KilnHandle* out) {
    if (out) *out = 0;
    if (!fn || !out) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_installed.load(std::memory_order_acquire)) return KILN_ERR_UNAVAILABLE;
    return g_listeners.listen(owner, fn, user, out, check_owner);
}

KilnResult KILN_CALL t_unlisten(KilnHandle handle) { return g_listeners.unlisten(handle); }

KilnResult KILN_CALL t_status(KilnJumpStatus* out) {
    if (!out || out->size < sizeof(KilnJumpStatus)) return KILN_ERR_INVALID_ARGUMENT;
    KilnJumpStatus status{};
    status.size = sizeof status;
    status.available = g_available.load(std::memory_order_acquire);
    status.installed = g_installed.load(std::memory_order_acquire);
    status.listeners = g_listeners.count();
    status.calls = g_counters.calls.load(std::memory_order_relaxed);
    status.changed = g_counters.changed.load(std::memory_order_relaxed);
    status.refused = g_counters.refused.load(std::memory_order_relaxed);
    status.faults = g_counters.faults.load(std::memory_order_relaxed);
    std::snprintf(status.reason, sizeof status.reason, "%s", g_reason);
    *out = status;
    return KILN_OK;
}

const KilnJumpApi kTable = {{sizeof(KilnJumpApi), KILN_JUMP_VERSION}, &t_listen, &t_unlisten, &t_status};

void install() {
    if (!g_api->feature(kstr("players.jump_type"))) { g_reason = "players.jump_type is unavailable"; return; }
    using tap = gf::players::jumpTypeChooser::tap_jumpTypeChosen;
    if (!tap::is_resolved()) { g_reason = "players/JumpTypeChosen did not resolve"; return; }
    if (!gf::world::currentEntityId::is_resolved()) { g_reason = "world/CurrentEntityId did not resolve"; return; }
    if (!gf::items::jobStorage::is_resolved()) { g_reason = "items/JobStorage did not resolve"; return; }
    if (g_api->constant(kstr("storage.kind"), &g_storage_kind) != KILN_OK || g_storage_kind < 0) {
        g_reason = "storage.kind did not resolve";
        return;
    }
    g_owners = static_cast<const KilnOwnersInternalApi*>(
        g_api->service(kstr(KILN_OWNERS_INTERNAL_SERVICE), 1));
    if (!g_owners || g_owners->header.size < offsetof(KilnOwnersInternalApi, grants) + sizeof g_owners->grants ||
        !g_owners->grants) {
        g_reason = "owner liveness is unavailable";
        return;
    }
    const auto* hooks = kiln::hooks_v2(g_api);
    KilnHandle observer = 0;
    if (!hooks || hooks->header.size < offsetof(KilnHooksApi, subscribe_owner_retiring) + sizeof hooks->subscribe_owner_retiring ||
        !hooks->subscribe_owner_retiring ||
        hooks->subscribe_owner_retiring(g_owner, on_owner_retiring, nullptr, &observer) != KILN_OK) {
        g_reason = "owner cleanup is unavailable";
        return;
    }
    g_available.store(true, std::memory_order_release);
    auto sub = tap::observe(g_owner, &on_chosen, 0, 0, "players/JumpTypeChosen");
    if (!sub) {
        g_reason = "jump return-site tap installation failed";
        return;
    }
    (void)sub.detach();
    g_reason = "";
    g_installed.store(true, std::memory_order_release);
}

}  // namespace

void main(const KilnApi* api, KilnOwner owner) {
    g_api = api;
    g_owner = owner;
    install();  // the same plugin_main timing as rules.cpp's cursor hook; no guessed fallback
    char line[256];
    const int n = std::snprintf(line, sizeof line, "jump: available %u, installed %u%s%s",
                              unsigned(g_available.load()), unsigned(g_installed.load()),
                              *g_reason ? ": " : "", g_reason);
    if (n > 0) api->log(owner, g_installed.load() ? KILN_LOG_INFO : KILN_LOG_WARN, kstr(line));
    // Always published: status explains failure, listen refuses safely when the hook is unavailable.
    api->register_service(owner, kstr(KILN_JUMP_SERVICE), &kTable);
}

}  // namespace kiln::jump
