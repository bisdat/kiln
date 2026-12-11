// SPDX-License-Identifier: MIT
// gate: binder playerState (rules.flight_pose, rules.flight_ranged: how Kiln's character flight looks, and the ranged
// weapon in it)
// kiln.rules' character flight, its look and its actions (since 0.2.0-dev.32.37; docs/re/rules.md 10,
// docs/kiln/services/rules.md "Character flight"). The flight itself is flight.cpp's: the character is in the game's
// BuildingFlying locomotion state, the building spark's, which has no animation.
//
//  - The look (feature rules.flight_pose, KILN_RULES_FLIGHT_POSE_*): locomotion_animation picks the animation state
//    from the locomotion state with a jump table over 0..10. BuildingFlying (11) takes the default branch it shares with
//    the ladder, which writes no animation state, so the graph kept what the last jump or action asked for and a clip
//    that does not loop held its last frame: the character froze. A mid hook right after locomotion_animation reads the
//    state (rules/FlightPoseState: sil the state, rax the DynamicLocomotion, r12 the ProgramContext, the Actor at
//    [rbp + anim.actor]) shows it another state for a character in Kiln's flight (flight_math::shown_state): Diving for
//    Superman (a floating idle; moving, a level swim whose pitch follows the flight), Swimming for Hover (upright,
//    treading the air), Walking while the Grounded flag is set (a low hover on the ground), Falling while a ranged weapon
//    is in use (the game's own mid-air aim and air bow overlay). The game's branch then writes the animation state, its
//    blend inputs and its ids as in water or in a fall, and steps aside while an action plays its own animation (a cast,
//    a swing, a drink: those branches skip their write while Actor's action animation runs), so actions animate over the
//    flight. A second mid hook before the call that makes the locomotion-mode id input (rules/FlightPoseMode, cl) gives
//    that call the same state for the same record, so the graph's mode (feet IK off, the dive variants) matches. All of
//    it is the server's ServerAnimationGraphInput, replicated by the game to every client (a game without Kiln too); the
//    player's own prediction runs the same hooks with the same rules.
//  - The ranged weapon (feature rules.flight_ranged): server_player_ranged_weapon's readiness test answers "blocked"
//    for an actor that is neither Grounded nor already in ranged combat, so a staff could not cast and a bow could not
//    draw in the air. A mid hook right after its Grounded test (rules/FlightRangedGate: al, rsi the iterator) answers
//    "grounded" for a character in Kiln's flight. Dead, sky diving and sliding stay refused before it.
//
// Only characters whose locomotion record is in a flight Kiln started are touched (kiln_rules_flight::kiln_flight): the
// building spark and everyone else keep the game's own. Every body runs under a structured-exception guard; a fault
// counts, and the game's own value stands.
#include <windows.h>

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>

#include "creative.h"
#include "flight_math.h"
#include "game_functions/combat.g.h"
#include "game_functions/rules.g.h"

namespace kiln_rules_flight_pose {
namespace {

namespace gf = kiln::gate::functions;
using StateTap = gf::rules::locomotionAnimation::tap_flightPoseState;
using ModeTap = gf::rules::locomotionAnimation::tap_flightPoseMode;
using RangedTap = gf::rules::rangedWeaponReady::tap_flightRangedGate;

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;

void logf(int level, const char* fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0) kiln_rules_bridge::log(level, b);
}

bool cst(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }
bool feat(const char* name) { return g_api->feature(KilnStr{name, std::strlen(name)}); }

struct Subs {
    gf::Subscription state;
    gf::Subscription mode;
    gf::Subscription ranged;
};
Subs& g_subs = *new Subs();

struct Layout {
    int64_t anim_dyn = 0;    // locomotion_animation: the DynamicLocomotion slot, rbp + (int8)
    int64_t anim_actor = 0;  // locomotion_animation: the Actor slot, rbp + (int8)
    int64_t ranged_dyn = 0;  // the ranged weapon's iterator: DynamicLocomotion
} L;

// keen::actor::StateFlag bits (unchanged since 26430253)
// kiln-game-value: kept: keen::actor::StateFlag's InRangeCombat bit, 25 in the sigdb/types captures of all nine pinned builds
constexpr uint8_t kGrounded = 0, kInRangeCombat = 25;

struct Stats {
    std::atomic<uint64_t> shown{0}, modes{0}, ranged{0}, faults{0};
} S;

// The state tap's answer for the mode tap later in the same entity's pass: one program thread runs the whole pass, and
// the record's address ties the two (an answer of another record, or none, leaves the mode the game's).
thread_local const void* t_dyn = nullptr;
thread_local uint8_t t_shown = 0;

bool actor_flag(void* actor, uint8_t flag) {
    const auto res = gf::combat::actorStateTest::call(g_owner, actor, flag);
    if (res.status == KILN_GF_ERR_FAULTED) S.faults.fetch_add(1, std::memory_order_relaxed);
    return res.ok() && res.value;
}

// ---- locomotion_animation, right after it reads the state ----
void state_body(StateTap::ModifyEvent& ev) {
    t_dyn = nullptr;
    if (ev.state != flight_math::kBuildingFlying) return;
    const auto* dyn = static_cast<const uint8_t*>(ev.dynLoco);
    KilnRulesPlayer r{};
    bool faulted = false;
    if (!kiln_rules_flight::kiln_flight(ev.programCtx, dyn, &r, &faulted)) {
        if (faulted) S.faults.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    const flight_math::Pose pose = flight_math::pose_of(r.flags);
    if (pose == flight_math::Pose::None) return;
    void* actor = *reinterpret_cast<void**>(reinterpret_cast<uintptr_t>(ev.frameBase) + static_cast<int8_t>(L.anim_actor));
    const bool grounded = actor && actor_flag(actor, kGrounded);
    const bool aiming = actor && actor_flag(actor, kInRangeCombat);
    const uint8_t shown = flight_math::shown_state(ev.state, true, pose, grounded, aiming);
    if (shown == ev.state) return;
    ev.state = shown;
    t_dyn = dyn;
    t_shown = shown;
    S.shown.fetch_add(1, std::memory_order_relaxed);
}

// ---- locomotion_animation, before the locomotion-mode id is made from the state ----
void mode_body(ModeTap::ModifyEvent& ev) {
    const void* want = t_dyn;
    t_dyn = nullptr;
    if (!want || ev.state != flight_math::kBuildingFlying) return;
    const void* dyn = *reinterpret_cast<void* const*>(reinterpret_cast<uintptr_t>(ev.frameBase) + static_cast<int8_t>(L.anim_dyn));
    if (dyn != want) return;
    ev.state = t_shown;
    S.modes.fetch_add(1, std::memory_order_relaxed);
}

// ---- the ranged weapon's readiness test, right after its Grounded test ----
void ranged_body(RangedTap::ModifyEvent& ev) {
    if (ev.grounded || !ev.iterator) return;
    auto* it = static_cast<uint8_t*>(ev.iterator);
    void* ctx = *reinterpret_cast<void**>(it);  // the program iterator's first qword (the engine's IterBegin stores it)
    const auto* dyn = *reinterpret_cast<const uint8_t* const*>(it + L.ranged_dyn);
    bool faulted = false;
    const bool flying = ctx && kiln_rules_flight::kiln_flight(ctx, dyn, nullptr, &faulted);
    if (faulted) S.faults.fetch_add(1, std::memory_order_relaxed);
    if (!flight_math::ranged_ready(false, flying)) return;
    ev.grounded = 1;
    S.ranged.fetch_add(1, std::memory_order_relaxed);
}

void hk_state(StateTap::ModifyEvent& ev) {
    __try {
        state_body(ev);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        t_dyn = nullptr;
        S.faults.fetch_add(1, std::memory_order_relaxed);
    }
}

void hk_mode(ModeTap::ModifyEvent& ev) {
    __try {
        mode_body(ev);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        S.faults.fetch_add(1, std::memory_order_relaxed);
    }
}

void hk_ranged(RangedTap::ModifyEvent& ev) {
    __try {
        ranged_body(ev);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        S.faults.fetch_add(1, std::memory_order_relaxed);
    }
}

}  // namespace

uint32_t install(const KilnApi* api, KilnOwner owner, bool flight, std::string& off) {
    g_api = api;
    g_owner = owner;
    if (!gf::bound() && api) gf::bind_from(api);
    g_subs.state.reset();
    g_subs.mode.reset();
    g_subs.ranged.reset();
    auto note = [&off](const char* what) { off += off.empty() ? what : std::string(", ") + what; };
    uint32_t hooks = 0;
    if (!flight) {
        // the ownership of a flight is flight.cpp's: without its hooks no character is in Kiln's flight
        note("character flight's look and ranged weapon (character flight is off)");
        return 0;
    }
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const uintptr_t state_site = StateTap::address(), mode_site = ModeTap::address(), ranged_site = RangedTap::address();
    if (feat("rules.flight_pose") && gf::combat::actorStateTest::is_resolved() && state_site && mode_site &&
        cst("rules/anim.dynloco", &L.anim_dyn) && cst("rules/anim.actor", &L.anim_actor)) {
        // both or neither: a mode that follows no state, or a state whose mode stays the default, is not the pose
        g_subs.mode = ModeTap::modify<&hk_mode>(owner, 0, 0, "rules/FlightPoseMode");
        if (g_subs.mode) g_subs.state = StateTap::modify<&hk_state>(owner, 0, 0, "rules/FlightPoseState");
        if (g_subs.state && g_subs.mode) {
            hooks |= KILN_RULES_HOOK_FLIGHT_POSE;
            logf(KILN_LOG_INFO, "character flight's look: locomotion_animation's state rva 0x%llx and mode rva 0x%llx",
                 (unsigned long long)(state_site - base), (unsigned long long)(mode_site - base));
        } else {
            logf(KILN_LOG_ERROR, "character flight's look: hooking failed (state %d, mode %d); the flight keeps the game's look",
                 bool(g_subs.state), bool(g_subs.mode));
            g_subs.state.reset();
            g_subs.mode.reset();
            note("character flight's look (rules.flight_pose: hook failed)");
        }
    } else {
        note("character flight's look (rules.flight_pose)");
    }
    if (feat("rules.flight_ranged") && ranged_site && cst("rules/ranged.dynloco", &L.ranged_dyn) && L.ranged_dyn > 0 &&
        L.ranged_dyn < 0x400 && L.ranged_dyn % 8 == 0) {
        g_subs.ranged = RangedTap::modify<&hk_ranged>(owner, 0, 0, "rules/FlightRangedGate");
        if (g_subs.ranged) {
            hooks |= KILN_RULES_HOOK_FLIGHT_RANGED;
            logf(KILN_LOG_INFO, "character flight's ranged weapon: the readiness test's grounded answer at rva 0x%llx",
                 (unsigned long long)(ranged_site - base));
        } else {
            logf(KILN_LOG_ERROR, "character flight's ranged weapon: hooking failed; ranged weapons wait for the ground in flight");
            note("character flight's ranged weapon (rules.flight_ranged: hook failed)");
        }
    } else {
        note("character flight's ranged weapon (rules.flight_ranged)");
    }
    return hooks;
}

void counters(uint64_t* shown, uint64_t* modes, uint64_t* ranged, uint64_t* faults) {
    *shown = S.shown.load();
    *modes = S.modes.load();
    *ranged = S.ranged.load();
    *faults = S.faults.load();
}

}  // namespace kiln_rules_flight_pose
