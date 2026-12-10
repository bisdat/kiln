// SPDX-License-Identifier: MIT
// gate: binder worldState (kiln.build's guarded engine memory copy behind its actions)
// Structured-exception guard around raw reads/writes of engine memory. No frame here holds
// a C++ object with a destructor, as __try requires.
#include <windows.h>

#include "internal.h"

namespace kb {

bool seh_copy(void* dst, const void* src, size_t n) {
    __try {
        std::memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}  // namespace kb
