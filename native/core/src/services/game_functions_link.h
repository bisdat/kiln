// SPDX-License-Identifier: MIT
// gate: binder raw (kiln.gate.functions: how the multiplexer's kiln.hooks links are ordered; catalog data only)
// The kiln.hooks order of the one physical link kiln.gate.functions places per cataloged function entry or tap
// (game_functions_service.cpp env_install_entry_hook / env_install_tap_hook). Its owner is 0 ("kiln"); the label is the
// function id ("<id>#<tap>" for a tap); priority, before and after come from the catalog's "order"
// (schema/registry/gameFunctions.json), which carries the pins Kiln's own services set on their links before
// gameFunctions (kiln.gameplay's hooks run before kiln.set, kiln.shroudforge and kiln.npcai and after kiln.creatures,
// kiln.build and kiln.rules; the camera's taps at -100, ...). The Kiln services subscribed to the function are added
// as the link's aliases (hooks::chain::add_alias), so other links' before/after naming them still match.
// Portable (no Win32): the host tests build it.
#pragma once

#include <cstdint>
#include <string>

#include "../gate_functions_schema.g.h"
#include "hooks_chain.h"

namespace kiln::gate::game_functions {

inline hooks::chain::Order entry_link_order(const functions_schema::FuncDesc& fd) {
    hooks::chain::Order order;
    if (fd.id) order.label = fd.id;
    order.priority = fd.order_priority;
    if (fd.order_before) order.before = fd.order_before;
    if (fd.order_after) order.after = fd.order_after;
    return order;
}

inline hooks::chain::Order tap_link_order(const functions_schema::FuncDesc& fd, uint32_t tap_idx) {
    hooks::chain::Order order;
    if (!fd.taps || tap_idx >= fd.tap_count) return order;
    const functions_schema::TapDesc& td = fd.taps[tap_idx];
    if (fd.id && td.name) order.label = std::string(fd.id) + "#" + td.name;
    order.priority = td.order_priority;
    if (td.order_before) order.before = td.order_before;
    if (td.order_after) order.after = td.order_after;
    return order;
}

}  // namespace kiln::gate::game_functions
