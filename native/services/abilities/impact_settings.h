// SPDX-License-Identifier: MIT
// kiln.json's "impacts" section (since 0.2.0-dev.31.33, kiln#116): the server admin's (or the host's) switches for the
// game's impact memory. Read once at start: kiln.abilities reads the orphan cleanup's, kiln.content the stamina
// LifeTime's (gamedata_impactlife.cpp includes this header). Host test: tests/impact_settings_test.cpp. No windows.h.
//
//   "impacts": {
//     "staminaLifeTime": true,     on by default: the four stamina-damage impact templates of Chain Lightning and
//                                  Lightning Channel get a LifeTime, so each one ends after its hit (docs/re/impact.md)
//     "orphanCleanup": false,      off by default: kiln.abilities ends instances whose impact entity has been gone for
//                                  orphanCleanupAfter seconds, through the game's own end path (impact/ScheduleEnd)
//     "orphanCleanupAfter": 60     10 to 3600 seconds
//   }
// Since 0.2.0-dev.32.37 mods can track and end orphaned instances themselves, case by case (kiln_abilities.h impact_track,
// impact_release; Abilities.Impacts): these switches and their defaults are unchanged.
#pragma once
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>

#include "nlohmann/json.hpp"

namespace kab::iw {

struct ImpactSettings {
    bool stamina_lifetime = true;
    bool orphan_cleanup = false;
    uint32_t cleanup_after_s = 60;
    std::string note;  // what was wrong in the section and what is used instead ("" when nothing)
};
constexpr uint32_t kCleanupAfterMin = 10, kCleanupAfterMax = 3600;

// kiln.json's text -> the section's switches; the defaults for a file, section or key that is missing or not readable,
// and for a value of the wrong type (named in note). Comments allowed, as the core reads kiln.json.
inline ImpactSettings impact_settings(std::string_view kiln_json) {
    ImpactSettings s;
    auto say = [&](const std::string& what) { s.note += (s.note.empty() ? "" : "; ") + what; };
    try {
        const auto doc = nlohmann::json::parse(kiln_json.begin(), kiln_json.end(), nullptr, false, true);
        if (!doc.is_object()) return s;
        const auto sec = doc.find("impacts");
        if (sec == doc.end()) return s;
        if (!sec->is_object()) return say("\"impacts\" is not an object: the defaults are used"), s;
        auto flag = [&](const char* key, bool* out) {
            const auto v = sec->find(key);
            if (v == sec->end()) return;
            if (v->is_boolean()) *out = v->get<bool>();
            else say(std::string("impacts.") + key + " is not true or false: " + (*out ? "true" : "false") + " is used");
        };
        flag("staminaLifeTime", &s.stamina_lifetime);
        flag("orphanCleanup", &s.orphan_cleanup);
        const auto after = sec->find("orphanCleanupAfter");
        if (after != sec->end()) {
            if (!after->is_number() || !std::isfinite(after->get<double>())) {
                say("impacts.orphanCleanupAfter is not a number of seconds: 60 is used");
            } else {
                const double v = std::floor(after->get<double>());
                if (v < kCleanupAfterMin || v > kCleanupAfterMax) {
                    s.cleanup_after_s = v < kCleanupAfterMin ? kCleanupAfterMin : kCleanupAfterMax;
                    say("impacts.orphanCleanupAfter " + after->dump() + " is outside 10 to 3600 seconds: " +
                        std::to_string(s.cleanup_after_s) + " is used");
                } else {
                    s.cleanup_after_s = static_cast<uint32_t>(v);
                }
            }
        }
    } catch (...) {
        return ImpactSettings{};
    }
    return s;
}

}  // namespace kab::iw
