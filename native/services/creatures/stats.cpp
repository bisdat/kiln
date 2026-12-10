// SPDX-License-Identifier: MIT
// gate: binder creatures (the creatures binder's formula values: two f32 of the game's code, read once from .rdata at sigdb's addresses; never written)
// gate: raw-function reads non-function .rdata constants creatures/HealthGrowthPerLevel and creatures/AttributePointsPerLevel via api->symbol
// kiln.creatures' formula values (creatures.stats, since 0.2.0-dev.32.17; for Kiln.Admin's creature_stats): the two numbers
// of the game's creature formulas that are in its code, not its data (MaxHealth's growth per level, an attack's attribute
// points per level), read from the running exe at the addresses sigdb captured on this build
// (sigdb/symbols/server.d/creature-stats.json; the reader: stats_values.h). When one does not read, the feature's row is
// lowered with the reason and both stay 0: Kiln.Admin's creature_stats is then off on this build. Kiln has no copy of
// them to fall back to.
#include <atomic>
#include <cstring>

#include "internal.h"
#include "services/kiln_caps.h"
#include "stats_values.h"

namespace kcr {

namespace {
std::atomic<float> g_health_growth{0}, g_attribute_points{0};  // written once in on_ready; 0 while unread or refused
}  // namespace

void stats_init() {
    if (!g_api->feature(kstr("creatures.stats"))) return;  // sigdb's own row says which name did not resolve
    StatsValues v;
    const char* why = read_stats_values(
        [](const char* name, uintptr_t* at) { return g_api->symbol(KilnStr{name, std::strlen(name)}, at) == KILN_OK; },
        [](uintptr_t at, float* f) { return seh_read(reinterpret_cast<const void*>(at), f, sizeof *f); }, &v);
    if (why) {
        KC_W("formula values: %s; creatures.stats is off on this build", why);
        const auto* caps = static_cast<const KilnCapsApi*>(g_api->service(kstr(KILN_CAPS_SERVICE), KILN_CAPS_VERSION));
        if (caps && caps->report)
            caps->report(g_owner, kstr("creatures.stats"), KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, kstr(why));
        return;
    }
    g_health_growth.store(v.health_growth_per_level, std::memory_order_release);
    g_attribute_points.store(v.attribute_points_per_level, std::memory_order_release);
    KC_I("formula values (creatures.stats): health growth %g per level, %g attribute points per level",
         static_cast<double>(v.health_growth_per_level), static_cast<double>(v.attribute_points_per_level));
}

void stats_read(float* health_growth_per_level, float* attribute_points_per_level) {
    *health_growth_per_level = g_health_growth.load(std::memory_order_acquire);
    *attribute_points_per_level = g_attribute_points.load(std::memory_order_acquire);
}

}  // namespace kcr
