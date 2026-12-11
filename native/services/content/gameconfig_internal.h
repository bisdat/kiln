/* SPDX-License-Identifier: MIT
 * Kiln-internal (NOT core/abi, NOT kiln-abi, NOT the SDK): checked with the build stamp, never an ABI promise.
 *
 * kiln.internal.gameconfig v1 (0.2.0-dev.32.37, review of lane modattr-equip): the game's config ids as kiln.gamedata's config
 * vocabulary knows them, published by kiln-content for kiln.combat. A mod attribute's ids (FNV-1a-32 of a GUID made from its
 * key) share items.configs' key space with the game's config ids (the same hash of the configs' GUIDs): kiln.combat checks a
 * new attribute's four ids here and reports a clash, which the items registry refuses (registry/compose.h g_map_key_facts).
 * A consumer takes the table only with header.version == KILN_GAMECONFIG_INTERNAL_VERSION and header.size covering it.
 */
#pragma once
#include <cstddef>
#include <cstdint>

#include "kiln_api.h"

#define KILN_GAMECONFIG_INTERNAL_SERVICE "kiln.internal.gameconfig"
#define KILN_GAMECONFIG_INTERNAL_VERSION 1u

extern "C" {

enum { KILN_GAMECONFIG_NO = 0u, KILN_GAMECONFIG_YES = 1u, KILN_GAMECONFIG_UNKNOWN = 2u };

typedef struct KilnGameConfigInternalApi {
    KilnServiceHeader header; /* { sizeof(KilnGameConfigInternalApi), KILN_GAMECONFIG_INTERNAL_VERSION } */
    /* Any thread, never waits on a walk: KILN_GAMECONFIG_YES when a program of the game's data (or a mod's, served by
     * kiln.assets) declares a variable of config `id` or the game's C++ reads it; NO when not; UNKNOWN while the vocabulary has
     * not been built from the programs yet (it is built by the first registry composition or kiln.gamedata reader). */
    uint32_t(KILN_CALL* declared)(uint32_t id);
} KilnGameConfigInternalApi;

}  // extern "C"

static_assert(sizeof(KilnGameConfigInternalApi) == 16 && offsetof(KilnGameConfigInternalApi, declared) == 8,
              "kiln.internal.gameconfig v1 (Kiln-internal; checked with the build stamp, not an ABI promise)");
