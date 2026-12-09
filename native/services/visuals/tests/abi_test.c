/* SPDX-License-Identifier: MIT */
#include <stddef.h>
#include <string.h>
#include "services/kiln_visuals.h"

_Static_assert(KILN_VISUAL_HEAD == 0, "HEAD slot enum");
_Static_assert(KILN_VISUAL_UPPER_BODY == 1, "UPPER_BODY slot enum");
_Static_assert(KILN_VISUAL_ARMS == 2, "ARMS slot enum");
_Static_assert(KILN_VISUAL_LOWER_BODY == 3, "LOWER_BODY slot enum");
_Static_assert(KILN_VISUAL_FEET == 4, "FEET slot enum");
_Static_assert(KILN_VISUAL_SHIELD == 5, "SHIELD slot enum");
_Static_assert(KILN_VISUAL_MAIN_HAND == 6, "MAIN_HAND slot enum");
_Static_assert(KILN_VISUAL_GLIDER == 7, "GLIDER slot enum");
_Static_assert(KILN_VISUAL_SLOT_COUNT == 8, "SLOT_COUNT");

_Static_assert(KILN_VISUAL_NONE == 0, "NONE mode");
_Static_assert(KILN_VISUAL_ITEM == 1, "ITEM mode");
_Static_assert(KILN_VISUAL_HIDE == 2, "HIDE mode");

_Static_assert(KILN_VISUAL_FLAG_NONE == 0, "FLAG_NONE");
_Static_assert(KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY == 1u, "APPLY_WHEN_EMPTY");
_Static_assert(KILN_VISUAL_FLAG_OVERRIDE_DYE == 2u, "OVERRIDE_DYE");
_Static_assert(KILN_VISUAL_FLAG_CLEAR_DYE == 4u, "CLEAR_DYE");
_Static_assert(KILN_VISUAL_FLAG_PRESERVE_ANIM_SETS == 8u, "PRESERVE_ANIM_SETS");
_Static_assert(KILN_VISUAL_FLAG_LOCAL_PREVIEW == 16u, "LOCAL_PREVIEW");

_Static_assert(sizeof(KilnVisualOverride) == 32, "KilnVisualOverride size == 32");
_Static_assert(sizeof(KilnVisualsStatus) == 148, "KilnVisualsStatus size == 148");
_Static_assert(sizeof(KilnVisualsApi) == 64, "KilnVisualsApi size == 64");

_Static_assert(offsetof(KilnVisualsApi, set) == 8, "set slot");
_Static_assert(offsetof(KilnVisualsApi, set_batch) == 16, "set_batch slot");
_Static_assert(offsetof(KilnVisualsApi, clear_slot) == 24, "clear_slot slot");
_Static_assert(offsetof(KilnVisualsApi, clear_entity) == 32, "clear_entity slot");
_Static_assert(offsetof(KilnVisualsApi, clear_owner) == 40, "clear_owner slot");
_Static_assert(offsetof(KilnVisualsApi, get_effective) == 48, "get_effective slot");
_Static_assert(offsetof(KilnVisualsApi, status) == 56, "status slot");

int main(void) {
    if (strcmp(KILN_VISUALS_SERVICE, "kiln.visuals") != 0) return 1;
    if (KILN_VISUALS_VERSION != 1u) return 2;
    return 0;
}
