/* SPDX-License-Identifier: MIT
 * Kiln-internal (NOT core/abi, NOT kiln-abi, NOT the SDK): checked with the build stamp, never an ABI promise.
 *
 * kiln.internal.actionspeed v1 (0.2.0-dev.32 attr-gear): the per-item action speed factor of the items registry's
 * attackSpeed field, published by kiln-combat next to kiln.combat.speed, for the items registry's live back-end in
 * kiln-content (resolved through the KilnApi of kiln/services DLLs only: the core's kiln.internal. name rule).
 *
 * An item's factor multiplies the action speed of every classified action that uses the item (Kiln.ActionSpeed: kind x
 * weapon class x item, clamped to [0.5, 10]), on the authority (server or host); joined clients get the effective rates
 * through kiln.combat.speed's own relay. The registry's value sits beside the mods' ActionSpeed.SetItem values: they
 * multiply. A consumer takes the table only with header.version == KILN_ACTIONSPEED_INTERNAL_VERSION and header.size
 * covering what it calls.
 */
#pragma once
#include <cstddef>
#include <cstdint>

#include "kiln_api.h"

#define KILN_ACTIONSPEED_INTERNAL_SERVICE "kiln.internal.actionspeed"
#define KILN_ACTIONSPEED_INTERNAL_VERSION 1u

extern "C" {

typedef struct KilnActionSpeedInternalApi {
    KilnServiceHeader header; /* { sizeof(KilnActionSpeedInternalApi), KILN_ACTIONSPEED_INTERNAL_VERSION } */
    /* Tick thread: the items registry's factor for one item (0.5..10; 1 or a value <= 0 removes it) and whose write it is.
     * KILN_ERR_INVALID_ARGUMENT: item 0, NaN, infinite or outside 0.5..10; KILN_ERR_BUFFER_TOO_SMALL: the table is full;
     * KILN_ERR_WRONG_THREAD: not the tick thread. A joined client takes the value too (its own prediction follows the
     * server's rates, never this table), so the call is harmless there. */
    KilnResult(KILN_CALL* set_registry_item_rate)(uint32_t item, double rate, KilnOwner owner);
    /* Any thread: the registry's factor for the item (1.0: none) and whose value it is (owner may be NULL) */
    double(KILN_CALL* registry_item_rate)(uint32_t item, KilnOwner* owner);
} KilnActionSpeedInternalApi;

}  // extern "C"

static_assert(sizeof(KilnActionSpeedInternalApi) == 24 && offsetof(KilnActionSpeedInternalApi, set_registry_item_rate) == 8 &&
                  offsetof(KilnActionSpeedInternalApi, registry_item_rate) == 16,
              "kiln.internal.actionspeed v1 (Kiln-internal; checked with the build stamp, not an ABI promise)");
