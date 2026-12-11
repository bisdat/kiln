// SPDX-License-Identifier: MIT
// Plain decisions of kiln.rules' character flight (flight.cpp), kept apart so the host tests check them without a game
// (docs/re/creative-mode-146.md Part 3 section 6, Part 4).
//
// The character flies in the game's own BuildingFlying locomotion state (11), the building spark's: the state program
// keeps 11 once it is set (LocoNextState returns 11 first of all), and the BuildingFlying mover steers Velocity toward
// DynamicLocomotion.inputVelocity in three dimensions. Kiln decides, after the game's own decision each step:
//  - take-off: armed (the rule, and the server confirmed a real altar zone for "building area only"), airborne (not Grounded), the
//    game says Falling, not dead, gliding, swimming or climbing: BuildingFlying;
//  - while flying: the same conditions keep it; when they fail (the rule ended, the zone left, death, the glider,
//    water) the character falls (Falling: the game decides from there);
//  - landing: grounded while sinking (the player holds the sneak key): Walking;
//  - a BuildingFlying entity Kiln did not put there (the building spark) is left alone.
// The vertical input: Jump climbs, Sneak sinks, Sprint makes both faster; the horizontal part stays the game's.
//
// The take-off (since 0.2.0-dev.32.37): by default a jump (any airborne step) takes off. With the flight key
// (KILN_RULES_FLIGHT_KEY) the rule arms only while the player has turned flight on with it (KILN_RULES_FLIGHT_ON):
// off, a jump is a jump and a flight in progress ends (the character falls); on, the character walks, runs and sprints
// on the ground as in the game and takes off as soon as it leaves the ground. character_flight() decides; next_state
// takes its answer as `armed`.
//
// NoClip (KILN_RULES_NOCLIP; noclip.cpp skips the collision step of a character in this flight) is the same flight with
// three differences: it takes off at once, from the ground and from water too (a character with no collision cannot
// walk: it would fall through the world); water does not end it; and it never lands, because without the collision
// step there is no ground to stand on. Death, the glider, a ladder or a wall end it, and the collision step comes back
// with the same decision.
#pragma once
#include <cstdint>

namespace flight_math {

constexpr uint8_t kWalking = 0, kSliding = 1, kFalling = 2, kSwimming = 9, kDiving = 10, kBuildingFlying = 11;
constexpr float kClimb = 8.0f;  // m/s up or down
constexpr float kFast = 2.5f;   // x with sprint held

// The actor state flags flight looks at (keen::actor::StateFlag).
struct Actor {
    bool grounded = false;   // Grounded 0
    bool dead = false;       // Dead 7
    bool gliding = false;    // HangGliding 37
    bool water = false;      // FloatingOnWater 43, UnderWater 44
    bool climbing = false;   // Climbing 34, Attached 36
    bool near_zone = false;  // IsNearBuildingZone 54
};

// The character-flight rule arms now: the rule (KILN_RULES_CHARACTER_FLIGHT), and with the flight key (`key`,
// KILN_RULES_FLIGHT_KEY) only while the player turned flight on (`on`, KILN_RULES_FLIGHT_ON).
inline bool character_flight(bool rule, bool key, bool on) { return rule && (!key || on); }

// The rule allows flight now.
inline bool allowed(bool armed, bool base_only, const Actor& a) {
    // The server resolves BuildingArea against actual altar bounds and sends an ordinary flight bit on both sides.
    // A raw base-only request cannot safely use IsNearBuildingZone (build-anywhere forces that actor flag).
    return armed && !base_only && !a.dead && !a.gliding && !a.water && !a.climbing;
}

// NoClip allows its flight now: everywhere, water included.
inline bool allowed_noclip(bool noclip, const Actor& a) { return noclip && !a.dead && !a.gliding && !a.climbing; }

// The game states NoClip takes off from: every state in which the character's own body moves it. Not the glider, the
// hook and the climbing states (the game is moving the character along something), and not the game's own Flying.
inline bool noclip_takeoff(uint8_t game) {
    return game == kWalking || game == kSliding || game == kFalling || game == kSwimming || game == kDiving;
}

// The state after the game's decision `game` for an entity in state `cur`. `ours`: the entity has rules (a spark never
// has) or Kiln owns its flight (its rules just ended). `input_vy`: DynamicLocomotion.inputVelocity.y (the sink).
// `noclip`: the entity's rules carry NoClip (and Kiln's flight is not idle).
inline uint8_t next_state(uint8_t cur, uint8_t game, bool ours, bool armed, bool base_only, const Actor& a, float input_vy,
                          bool noclip = false) {
    const bool clip = allowed_noclip(noclip, a);
    const bool ok = clip || allowed(armed, base_only, a);
    if (cur == kBuildingFlying) {
        if (game != kBuildingFlying || !ours) return game;  // not sticky (another build) or the building spark
        if (!ok) return kFalling;
        if (!clip && a.grounded && input_vy < 0.0f) return kWalking;  // landed (NoClip has no ground)
        return kBuildingFlying;
    }
    if (ours && clip && noclip_takeoff(game)) return kBuildingFlying;
    if (ours && ok && game == kFalling && !a.grounded) return kBuildingFlying;
    return game;
}

// ---- the flight's look and the actions in it (since 0.2.0-dev.32.37; flight_pose.cpp, docs/re/rules.md 10) ----
//
// locomotion_animation picks the player's animation state from the locomotion state with a jump table over 0..10;
// BuildingFlying (11) takes the default branch it shares with the ladder, which writes no animation state at all. So in
// Kiln's flight the animation graph kept whatever the last jump or action asked for, and a clip that does not loop held
// its last frame: the character froze. Kiln shows locomotion_animation another state for a character in its flight, so
// the game's own branch picks the animation, its blend inputs and its id inputs, and steps aside for an action that
// plays its own animation, as in water or in a fall. The physics stay BuildingFlying.
//
// KilnRulesPlayer.flags bits 26-27 (KILN_RULES_FLIGHT_POSE_*): which look.
enum class Pose : uint8_t {
    Superman = 0,  // the game's diving: a floating idle, a level swim with the body pitched along the flight when moving
    Hover = 1,     // the game's swimming: upright, treading the air; a swim stroke when moving
    None = 2,      // Kiln shows nothing: the game's own (no flying animation; for a mod that animates the flight itself)
};
constexpr uint32_t kPoseShift = 26, kPoseMask = 3u << kPoseShift;

inline Pose pose_of(uint32_t flags) {
    const uint32_t v = (flags & kPoseMask) >> kPoseShift;
    return v == 1 ? Pose::Hover : v == 2 ? Pose::None : Pose::Superman;  // 3 is not a pose yet: the default
}

// What the animation sees of a character in Kiln's flight (`kiln_flight`: its locomotion record is in a flight Kiln
// started). `grounded`: the Grounded actor flag (a low hover that touches the ground: the game's standing and walking);
// `aiming`: a ranged weapon is in use (InRangeCombat; the game's own mid-air aim and its air bow overlay, as in a jump).
// Every other state, and a BuildingFlying that is not Kiln's (the building spark), is shown as it is.
inline uint8_t shown_state(uint8_t state, bool kiln_flight, Pose pose, bool grounded, bool aiming) {
    if (state != kBuildingFlying || !kiln_flight || pose == Pose::None) return state;
    if (grounded) return kWalking;
    if (aiming) return kFalling;
    return pose == Pose::Hover ? kSwimming : kDiving;
}

// The ranged weapon's gate (server_player_ranged_weapon's "may the weapon act": the actor is Grounded, or already in
// ranged combat; dead, sky diving or sliding stay refused before this test). A character in Kiln's flight counts as on
// the ground there, so a staff casts and a bow draws in the air as on the ground.
inline bool ranged_ready(bool game_answer, bool kiln_flight) { return game_answer || kiln_flight; }

// DynamicLocomotion.inputVelocity.y while flying.
inline float climb(bool jump, bool sneak, bool sprint) {
    const float v = (jump ? kClimb : 0.0f) - (sneak ? kClimb : 0.0f);
    return sprint ? v * kFast : v;
}

// The mover's spring-acceleration rows (Locomotion.springAccelerationConfig, after its `enabled` bool): velocityDefault,
// velocityCrouched, strafingDefault, strafingCrouched, four floats each (walk, run, sprint acceleration, braking). The
// mover takes row InSneakMode + 2 x Strafing. A player body's crouched and strafing rows hold -1 for sprint and braking,
// and -1 means "do not steer": the velocity is left as it is. So in the game's sneak mode (the sneak key's own toggle) a
// flight at speed did not answer the sneak key at all, and with no key held it drifted on instead of stopping.
constexpr int kRows = 4, kRowBytes = 16;
constexpr int kRowsMax = 0x40;  // the rows' offset in Locomotion is small (4 on 26430253); a larger one is not this layout
constexpr int kPinnedBytes = kRowsMax + kRows * kRowBytes;

// Fills `out` (kPinnedBytes) so that the mover, given `out` for the Locomotion slot, finds velocityDefault in every row:
// `out` + rows_at + 16 x k is the default row for k = 0..3. The bytes before the rows are copied as they are. False
// (nothing to pin) for a rows offset outside 0..kRowsMax.
inline bool pin_rows(const uint8_t* locomotion, int64_t rows_at, uint8_t* out) {
    if (!locomotion || rows_at < 0 || rows_at > kRowsMax) return false;
    for (int64_t i = 0; i < rows_at; ++i) out[i] = locomotion[i];
    for (int k = 0; k < kRows; ++k)
        for (int b = 0; b < kRowBytes; ++b) out[rows_at + k * kRowBytes + b] = locomotion[rows_at + b];
    return true;
}

}  // namespace flight_math
