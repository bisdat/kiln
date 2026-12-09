// SPDX-License-Identifier: MIT
// A stand-in for kiln.hooks v2 in host tests (no core, no game, runs under plain Wine). raw_detour is a safetyhook inline
// hook on the target that is never removed, *original is its trampoline, revoke does nothing, caller() answers 0.
// fail_nth makes the Nth raw_detour call fail (a hook that cannot be placed). The real registry is tested by
// native/core/tests/test-hooks-v2.sh; this only lets kiln.items' own hook code run against the kiln::RawHook API.
#pragma once
#include <windows.h>

#include <cstring>

#include "game_functions/items.g.h"
#include "kiln_api.h"
#include "kiln_hook.hpp"
#include "safetyhook.hpp"
#include "services/kiln_gate_functions.h"
#include "services/kiln_hooks.h"
#include "services/kiln_spawn.h"

namespace hooks_shim {

inline int calls = 0;       // raw_detour calls so far
inline int fail_nth = 0;    // 0 = never fail
inline int links = 0;       // links placed

struct FakeSlot {
    uint32_t stable_id = 0;
    KilnGameFuncFakeFn fn = nullptr;
    void* user = nullptr;
    KilnHandle handle = 0;
};
inline FakeSlot gf_fakes[8] = {};
inline KilnHandle gf_next_handle = 1;

inline KilnResult KILN_CALL gf_set_fake(uint32_t stable_id, KilnGameFuncFakeFn fn, void* user, KilnHandle* out) {
    if (!fn) return KILN_ERR_INVALID_ARGUMENT;
    FakeSlot* target = nullptr;
    for (auto& s : gf_fakes) {
        if (s.handle != 0 && s.stable_id == stable_id) {
            target = &s;
            break;
        }
        if (!target && s.handle == 0) target = &s;
    }
    if (!target) return KILN_ERR_UNAVAILABLE;
    target->stable_id = stable_id;
    target->fn = fn;
    target->user = user;
    target->handle = gf_next_handle++;
    if (out) *out = target->handle;
    return KILN_OK;
}
inline KilnResult KILN_CALL gf_clear_fake(KilnHandle h) {
    for (auto& s : gf_fakes) {
        if (s.handle == h && h != 0) {
            s = FakeSlot{};
            return KILN_OK;
        }
    }
    return KILN_ERR_NOT_FOUND;
}
inline KilnResult KILN_CALL gf_call(KilnOwner, uint32_t stable_id, KilnCallFrame* frame) {
    if (!frame) return KILN_ERR_INVALID_ARGUMENT;
    for (const auto& s : gf_fakes) {
        if (s.handle != 0 && s.stable_id == stable_id && s.fn) {
            __try {
                return s.fn(frame, s.user);
            } __except (EXCEPTION_EXECUTE_HANDLER) {
                return KILN_GF_ERR_FAULTED;
            }
        }
    }
    return KILN_ERR_UNAVAILABLE;
}
inline const KilnGateFunctionsApi* gf_api() {
    static const KilnGateFunctionsApi table = [] {
        KilnGateFunctionsApi t{};
        t.header = {sizeof t, KILN_GATE_FUNCTIONS_VERSION};
        t.call = &gf_call;
        t.set_fake = &gf_set_fake;
        t.clear_fake = &gf_clear_fake;
        return t;
    }();
    return &table;
}

inline KilnResult KILN_CALL raw_detour(KilnOwner, uintptr_t target, const KilnHookOrder*, void* fn, void** original,
                                       KilnHandle* out) {
    if (!fn || !target) return KILN_ERR_INVALID_ARGUMENT;
    if (++calls == fail_nth) return KILN_ERR_UNAVAILABLE;
    auto* hook = new SafetyHookInline(safetyhook::create_inline(reinterpret_cast<void*>(target), fn));  // never freed
    if (!*hook) return KILN_ERR_UNAVAILABLE;
    if (original) *original = hook->original<void*>();
    if (out) *out = static_cast<KilnHandle>(++links);
    return KILN_OK;
}
inline uintptr_t KILN_CALL caller(KilnHandle) { return 0; }
inline KilnResult KILN_CALL revoke(KilnHandle) { return KILN_OK; }

// What service("kiln.spawn") answers (move_test's received v3: a fake kiln.spawn with origin); null: no kiln.spawn.
inline const void* spawn_table = nullptr;
inline int service_calls = 0;

inline const void* KILN_CALL service(KilnStr name, uint32_t) {
    ++service_calls;
    if (name.ptr && name.len == sizeof(KILN_SPAWN_SERVICE) - 1 && std::memcmp(name.ptr, KILN_SPAWN_SERVICE, name.len) == 0)
        return spawn_table;
    if (name.ptr && name.len == sizeof(KILN_GATE_FUNCTIONS_SERVICE) - 1 &&
        std::memcmp(name.ptr, KILN_GATE_FUNCTIONS_SERVICE, name.len) == 0)
        return gf_api();
    static KilnHooksApi table = [] {
        KilnHooksApi t{};
        t.header = {sizeof t, KILN_HOOKS_VERSION};
        t.raw_detour = &raw_detour;
        t.caller = &caller;
        t.revoke = &revoke;
        return t;
    }();
    return &table;
}

inline const KilnApi* api() {
    static KilnApi a = [] {
        KilnApi x{};
        x.size = sizeof x;
        x.service = &service;
        return x;
    }();
    return &a;
}

}  // namespace hooks_shim
