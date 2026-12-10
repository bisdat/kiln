// SPDX-License-Identifier: MIT
// gate: binder gameplay (guarded reads and subscriber calls of the gameplay events)
// Structured-exception guards around game memory walks and subscriber callbacks. No frame here holds a C++ object
// with a destructor, as __try requires.
#include <windows.h>

#include "game_functions/world.g.h"
#include "internal.h"

namespace kg {
namespace gf = kiln::gate::functions;

bool seh_build_target(uintptr_t target) {
    MEMORY_BASIC_INFORMATION m{};
    if (!VirtualQuery(reinterpret_cast<void*>(target), &m, sizeof m) || m.State != MEM_COMMIT ||
        (m.Protect & (PAGE_GUARD | PAGE_NOACCESS)) ||
        !(m.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) ||
        target + 16 < target || target + 16 > reinterpret_cast<uintptr_t>(m.BaseAddress) + m.RegionSize) return false;
    __try { volatile const uint8_t* p = reinterpret_cast<const uint8_t*>(target); for (int i=0; i<16; ++i) (void)p[i]; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

bool seh_call(WalkFn f, void* ctx, unsigned long* code) {
    __try {
        f(ctx);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_subscriber(KilnGameplayFn f, KilnGameplayEvent* ev, void* user, uint32_t* verdict, unsigned long* code) {
    __try {
        *verdict = f(ev, user);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct PtrSize {
    void* ptr;
    uint64_t size;
};

bool seh_get_component(uintptr_t world, uint32_t hash, uint32_t entity, void** ptr, uint32_t* size) {
    PtrSize out{nullptr, 0};
    const auto res = gf::world::getComponent::call(g_owner, &out, reinterpret_cast<void*>(world), hash, entity);
    if (!res.ok()) {
        *ptr = nullptr;
        *size = 0;
        return false;
    }
    *ptr = out.ptr;
    *size = static_cast<uint32_t>(out.size);
    return true;
}

bool seh_get_transform(uintptr_t world, uint32_t entity, const int64_t** out) {
    const auto res = gf::world::getEntityTransform::call(g_owner, reinterpret_cast<void*>(world), entity);
    if (!res.ok()) {
        *out = nullptr;
        return false;
    }
    *out = static_cast<const int64_t*>(res.value);
    return true;
}

}  // namespace kg
