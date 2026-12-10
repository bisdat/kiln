// SPDX-License-Identifier: MIT
// The *_gf_api() helpers' fast path, for host tests: each helper returns gf::bound() when a table is bound, and looks the
// kiln.gate.functions service up (bind_from, which goes through the core's service registry and its lock) only while
// none is. A test's KilnApi::service calls note_gf_lookup() when it is asked for that service; a lookup made while a
// table was already bound is a helper that skipped its fast path, so gf_lookups_while_bound() must stay 0 (a one-time
// start such as preview_ready may look it up again: measure past it).
#pragma once
#include <atomic>
#include <cstdint>

#include "game_functions/common.g.h"

namespace kiln_test {
inline std::atomic<uint32_t>& gf_lookups() {
    static std::atomic<uint32_t> n{0};
    return n;
}
inline std::atomic<uint32_t>& gf_lookups_while_bound() {
    static std::atomic<uint32_t> n{0};
    return n;
}
inline void note_gf_lookup() noexcept {
    gf_lookups().fetch_add(1, std::memory_order_relaxed);
    if (kiln::gate::functions::bound()) gf_lookups_while_bound().fetch_add(1, std::memory_order_relaxed);
}
}  // namespace kiln_test
