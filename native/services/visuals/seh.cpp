// SPDX-License-Identifier: MIT
// gate: binder visuals (SEH-guarded memory reads/writes and engine lookups in POD-only frames for Clang -EHa)
#include "seh.h"

#include <windows.h>
#include <cstring>

namespace kvis::seh {

namespace {
constexpr uintptr_t kMinUserAddr = 0x10000; // kiln-game-value: not a game value: Win64 null-guard page floor
} // namespace

__declspec(noinline) bool copy_in(uintptr_t addr, void* dst, size_t n) {
    if (addr < kMinUserAddr || !dst) return false;
    if (n == 0) return true;
    __try {
        std::memcpy(dst, reinterpret_cast<const void*>(addr), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) bool copy_out(uintptr_t addr, const void* src, size_t n) {
    if (addr < kMinUserAddr || !src) return false;
    if (n == 0) return true;
    __try {
        std::memcpy(reinterpret_cast<void*>(addr), src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) bool current_entity_id(CurrentEntityIdFn fn, const void* ctx, uint32_t* out_id) {
    if (!fn || reinterpret_cast<uintptr_t>(ctx) < kMinUserAddr || !out_id) return false;
    __try {
        uint32_t id = 0;
        fn(ctx, &id);
        *out_id = id;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *out_id = 0;
        return false;
    }
}

__declspec(noinline) bool item_registry_find(ItemRegistryFindFn fn, uint32_t item_id, const void* registry, const void** out_info) {
    if (!fn || reinterpret_cast<uintptr_t>(registry) < kMinUserAddr || !out_info || item_id == 0) return false;
    __try {
        const void* found = fn(item_id, registry);
        *out_info = found;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        *out_info = nullptr;
        return false;
    }
}

__declspec(noinline) uint32_t command_create_entity(CommandCreateEntityFn fn, void* cmdbuf, uint32_t meta,
                                                    const CreateEntitySpec* spec) {
    if (!fn || reinterpret_cast<uintptr_t>(cmdbuf) < kMinUserAddr || !spec) return 0;
    __try {
        uint32_t out_id = 0;
        fn(cmdbuf, &out_id, meta, 0u, spec);
        return out_id;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return 0;
    }
}

__declspec(noinline) bool cmd_destroy_entity(CmdDestroyEntityFn fn, void* cmdbuf, uint32_t source_entity,
                                             uint32_t target_entity) {
    if (!fn || reinterpret_cast<uintptr_t>(cmdbuf) < kMinUserAddr || target_entity == 0) return false;
    __try {
        return fn(cmdbuf, source_entity, target_entity) != 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

} // namespace kvis::seh
