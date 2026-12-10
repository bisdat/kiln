// SPDX-License-Identifier: MIT
#ifndef KILN_VISUALS_SEH_H
#define KILN_VISUALS_SEH_H

#include <cstddef>
#include <cstdint>

namespace kvis::seh {

bool copy_in(uintptr_t addr, void* dst, size_t n);
bool copy_out(uintptr_t addr, const void* src, size_t n);

} // namespace kvis::seh

#endif // KILN_VISUALS_SEH_H
