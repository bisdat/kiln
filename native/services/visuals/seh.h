// SPDX-License-Identifier: MIT
#ifndef KILN_VISUALS_SEH_H
#define KILN_VISUALS_SEH_H

#include <cstddef>
#include <cstdint>

namespace kvis::seh {

using CurrentEntityIdFn = void (*)(const void* ctx, uint32_t* out_id);
using ItemRegistryFindFn = const void* (*)(uint32_t item_id, const void* registry);

bool copy_in(uintptr_t addr, void* dst, size_t n);
bool copy_out(uintptr_t addr, const void* src, size_t n);
bool current_entity_id(CurrentEntityIdFn fn, const void* ctx, uint32_t* out_id);
bool item_registry_find(ItemRegistryFindFn fn, uint32_t item_id, const void* registry, const void** out_info);

} // namespace kvis::seh

#endif // KILN_VISUALS_SEH_H
