/* SPDX-License-Identifier: MIT
 * Kiln-internal (NOT core/abi, NOT kiln-abi, NOT the SDK): never an ABI promise.
 *
 * kiln.internal.boot v1: this boot's identity (bootId), for Kiln.Host to stamp into kiln/state/mods.json.
 *  - resolved only through the managed host's KilnApi (api_service_managed_host, api.cpp). The plugin, service
 *    and public views never resolve it, and nobody publishes the name;
 *  - boot_id(): the hex bootId already assigned in boot.cpp for this run (before clr::boot and write_boot_json),
 *    or empty when system random sources failed; never changes during the process.
 * Any thread; never blocks.
 */
#pragma once
#include <cstddef>
#include <cstdint>

#include "kiln_api.h"

#define KILN_BOOT_INTERNAL_SERVICE "kiln.internal.boot"
#define KILN_BOOT_INTERNAL_VERSION 1u

extern "C" {

typedef struct KilnBootInternalApi {
    KilnServiceHeader header; /* { sizeof(KilnBootInternalApi), KILN_BOOT_INTERNAL_VERSION } */
    KilnStr(KILN_CALL* boot_id)(void);
} KilnBootInternalApi;

}  // extern "C"

static_assert(sizeof(KilnBootInternalApi) == 16 && offsetof(KilnBootInternalApi, boot_id) == 8,
              "kiln.internal.boot v1 (Kiln-internal; not an ABI promise)");
