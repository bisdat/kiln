// SPDX-License-Identifier: MIT
// kiln.special_ability inside kiln-players.dll: initialized beside kiln.jump in kiln_plugin_main.
#pragma once
#include "kiln_api.h"

namespace kiln::special {
void main(const KilnApi* api, KilnOwner owner);
}  // namespace kiln::special
