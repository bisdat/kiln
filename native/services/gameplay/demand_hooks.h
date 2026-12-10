// SPDX-License-Identifier: MIT
#pragma once
#include <cstdint>
#include "internal.h"
namespace kg {
// On-demand hook installer registered with a gameplay hook group.
// `checked == true`: subscribes via kiln.gate.functions with KILN_GF_SUB_CHECKED (returns KILN_HOOKS_ERR_UNCHECKED if
// threads could not be checked). `checked == false`: no-world fallback without KILN_GF_SUB_CHECKED.
using HookInstallFn = KilnResult (*)(bool checked);
void hook_register(uint32_t group, bool resolved, const char* label, HookInstallFn install);
}
