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

} // namespace kvis::seh
