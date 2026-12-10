// SPDX-License-Identifier: MIT
// gate: binder creatureState (guarded mod callback at the inline before-hit
// seam)
#include "combat_internal.h"
#include "game_functions/world.g.h"
#include "inline_hit.h"
#include <windows.h>
namespace kc::inlinehit {
const void *template_component(uintptr_t world, uint32_t entity) {
    if (!world || !entity)
        return nullptr;
    const auto r = kiln::gate::functions::world::getTemplateComponent::call(
        E.owner, reinterpret_cast<void *>(world), fnv1a("keen::ecs::Destructible"), entity);
    return r.ok() ? r.value : nullptr;
}
bool guarded(KilnInlineHitFn fn, const KilnInlineHit *facts, KilnInlineHitChange *change, void *user) {
    __try {
        fn(facts, change, user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
} // namespace kc::inlinehit

#include "environment_damage.h"
namespace kc::environment {
bool guarded(KilnEnvironmentDamageFn fn, const KilnEnvironmentDamage *event, void *user) {
    __try {
        fn(event, user);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
} // namespace kc::environment
