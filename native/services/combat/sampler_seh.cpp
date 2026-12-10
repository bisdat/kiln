// SPDX-License-Identifier: MIT
// gate: binder creatureState (the sampler's guarded engine calls)
// kiln.combat.speed's melee sampler: every read, write and native call it makes, under SEH (sampler_bind.h's SEnv).
// No frame here holds a C++ object with a destructor, as __try requires.
#include <windows.h>

#include <cstdint>
#include <cstring>

namespace kc::sampler::seh {

bool read(uintptr_t at, void* out, size_t n) {
    if (at < 0x10000) return false;
    __try {
        std::memcpy(out, reinterpret_cast<const void*>(at), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool write(uintptr_t at, const void* in, size_t n) {
    if (at < 0x10000) return false;
    __try {
        std::memcpy(reinterpret_cast<void*>(at), in, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}  // namespace kc::sampler::seh
