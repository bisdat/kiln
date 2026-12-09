// SPDX-License-Identifier: MIT
#pragma once
// The dev bridge's switch: it does anything at all only when BOTH hold: kiln.json says "developer_debugging": true and
// <control>/devbridge.on exists. The first is read the way the core reads it (native/core/src/config.cpp read_debugging
// and apply_side: the top level, then the "server" or "client" section of this process's side replaces it when it holds
// a boolean; a value that is not true or false is ignored; comments are allowed; an unreadable file means off), so the
// plugin and the core never disagree about the same file. No file or Windows API here.
#include <string>
#include <string_view>

#include "nlohmann/json.hpp"

namespace kiln::devbridge {

struct SwitchState {
    bool developer_debugging = false;  // kiln.json
    bool marker = false;               // kiln/control/devbridge.on
    bool on() const { return developer_debugging && marker; }
};

// kiln.json's "developer_debugging" for a process of `client_side` (true: the game client, false: the dedicated server).
// `text` is the file's content, or null when there is no file.
inline bool developer_debugging_from(const std::string* text, bool client_side) {
    if (!text) return false;
    const nlohmann::json doc = nlohmann::json::parse(text->begin(), text->end(), nullptr, false, true);
    if (doc.is_discarded() || !doc.is_object()) return false;
    bool on = false;
    auto read = [&on](const nlohmann::json& sec) {
        const auto it = sec.find("developer_debugging");
        if (it != sec.end() && it->is_boolean()) on = it->get<bool>();
    };
    read(doc);
    const auto side = doc.find(client_side ? "client" : "server");
    if (side != doc.end() && side->is_object()) read(*side);
    return on;
}

// One log line that says which of the two is missing; "" when both are there.
inline std::string why_off(const SwitchState& s) {
    if (s.on()) return "";
    std::string w = "dev bridge: off (";
    if (!s.developer_debugging) w += "kiln.json does not have \"developer_debugging\": true";
    if (!s.developer_debugging && !s.marker) w += " and ";
    if (!s.marker) w += "kiln/control/devbridge.on does not exist";
    return w + "; it needs both)";
}

}  // namespace kiln::devbridge
