// SPDX-License-Identifier: MIT
// gate: binder creatureState (kiln.combat.release: what release.cpp's two mid links inside items/ActorSpawnUpdate read and write: the shot's count register and the spawn parameters (the extra projectiles' turn and consume byte, every spawn's rotation and launch velocity when a handler set a direction or speed), D7; decided by Kiln.Combat's handlers, not game data a mod writes)
// kiln.combat.release (native/core/abi/services/kiln_combat_release.h; Kiln.Combat's Combat.OnRelease): the projectile
// count and spread of a SpawnEntityEvent. Pure: host-tested by tests/release_test.cpp over fake memory, no game. The game
// side (sigdb, the links, the table, SEH) is release.cpp. Sites (sigdb/symbols/server.d/combat-release.json), both in the
// SpawnEntityEvent branch of items/ActorSpawnUpdate, on the thread that runs it:
//   count  RollCount returned: eax = the rolled count, rbx = the event's data, rdi = the playing sub-sequence,
//          r12 = the program iterator, [rbp + actor] = the Actor component. count() builds the KilnReleaseEvent,
//          runs the dispatcher, returns the count for eax and arms the Shot for the loop that follows.
//   spawn  each call to spawn/ActorSpawnEntity of that loop: rdx = the ActorSpawnParams, rbx = the event. spawn() gives
//          every call the handler's direction and speed (when set), leaves the first game_count calls' aim otherwise
//          alone, and turns and frees the extra ones.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

#include "services/kiln_combat_release.h"
#include "services/kiln_types.h"

namespace kc::release {

// A field of a reflected struct, its own or a base's: keen::ecs::Actor's currentAction is declared in its base
// keen::ecs::BaseActor, and kiln::game_enum::field reads a type's own fields only (Combat.OnRelease was off on every build:
// "keen::ecs::Actor.currentAction is not in this build's reflection", seen in the attr-custom lab on server 27235125). A
// base is at offset 0 (single inheritance, as kiln.abilities' field paths read the Actor). *size: the field's type size,
// typedefs followed.
inline bool reflected_field(const KilnTypesApi* t, const char* type, const char* name, uint64_t* offset, uint32_t* size) {
    if (!t || !t->type_by_name || !t->type_info || !t->type_field || !type || !name) return false;
    const auto strip = [&](const KilnType* ty, KilnTypeInfo* info) -> const KilnType* {
        for (int i = 0; ty && i < 8; ++i) {
            *info = KilnTypeInfo{};
            info->size = sizeof *info;
            if (t->type_info(ty, info) != KILN_OK) return nullptr;
            if (info->kind != KILN_TYPE_TYPEDEF) return ty;
            ty = info->inner;
        }
        return nullptr;
    };
    const size_t n = std::strlen(name);
    const KilnType* st = t->type_by_name(KilnStr{type, std::strlen(type)});
    for (int depth = 0; st && depth < 8; ++depth) {  // the type, then its bases
        KilnTypeInfo ti{};
        st = strip(st, &ti);
        if (!st || ti.kind != KILN_TYPE_STRUCT) return false;
        for (uint32_t i = 0; i < ti.field_count; ++i) {
            KilnTypeField f{};
            if (t->type_field(st, i, &f) != KILN_OK || !f.name.ptr || f.name.len != n || std::memcmp(f.name.ptr, name, n) != 0)
                continue;
            KilnTypeInfo fi{};
            if (!strip(f.type, &fi)) return false;
            *offset = f.offset;
            *size = fi.type_size;
            return true;
        }
        st = ti.inner;
    }
    return false;
}

constexpr int32_t kMaxCount = KILN_RELEASE_MAX_COUNT;
constexpr float kDefaultSpread = KILN_RELEASE_DEFAULT_SPREAD;
constexpr uint32_t kMaxEvents = 4096;  // a sub-sequence with more events is not one the game ships (the most is ~100)

// Where the reads are, per build: sigdb (actor, params_consume, params_rot, params_vel) and kiln.types (the rest). The trigger
// context's offset in the Actor is keen::ecs::Actor.currentAction + keen::actor::ActionSequence.triggerContext.
struct Layout {
    int32_t actor = 0;               // rbp displacement of the Actor component pointer (combat/release.actor)
    uint32_t trigger = 0;            // the ActionSequenceTriggerContext in the Actor
    uint32_t sequence_id = 0;        // ... its sequenceRuntimeId.sequenceId (u32)
    uint32_t used_item = 0;          // ... its usedItem.itemId (u32)
    uint32_t used_ammo = 0;          // ... its usedAmmunition.itemId (u32)
    uint32_t ev_template = 0;        // SpawnEntityEvent.templateReference (16 bytes)
    uint32_t ev_skill = 0;           // SpawnEntityEvent.requiredSkill (a 16-byte node GUID reference)
    uint32_t ev_chance = 0;          // SpawnEntityEvent.chance (float)
    uint32_t ev_consume = 0;         // SpawnEntityEvent.consume (u8)
    uint32_t ev_projectile = 0;      // SpawnEntityEvent.isProjectile (u8)
    uint32_t variant_size = 0;       // keen::BlobVariant<keen::SequenceEvent> (the events' header stride)
    uint32_t params_consume = 0;     // ActorSpawnParams consume byte (combat/release.params_consume)
    uint32_t params_rot = 0;         // ActorSpawnParams rotation quaternion x, y, z, w (combat/release.params_rot)
    uint32_t params_vel = 0;         // ActorSpawnParams launch velocity x, y, z in the spawn's frame (combat/release.params_velocity)
};

// A count as the event can hold it.
inline int32_t clamp_count(int32_t v) { return v < 0 ? 0 : v > kMaxCount ? kMaxCount : v; }

// A spread as Kiln applies it: degrees, a value that is not finite is 0, and a turn is a turn: the step is taken modulo
// 360 (a yaw of 360 + x is the yaw x), so no step makes a turn the spawn's quaternion cannot hold (FLT_MAX x 2 would be
// infinite and its sine NaN: a NaN rotation on a replicated projectile).
inline float clean_spread(float v) { return std::isfinite(v) ? std::fmod(v, 360.f) : 0.f; }

// The yaw (degrees) of extra projectile j (0-based, after the game's own): +1, -1, +2, -2, ... times the step, so the
// game's projectile keeps the aim and the extras fan out evenly on both sides. Taken modulo 360 again (128 rings of a step
// under 360 stay far inside float's exact range), so the turn's sine and cosine are those of a small angle.
inline float extra_yaw(int32_t j, float step) {
    const int32_t ring = j / 2 + 1;
    return std::fmod(static_cast<float>(j % 2 == 0 ? ring : -ring) * clean_spread(step), 360.f);
}

// q (x, y, z, w) turned about its own up axis by `degrees`: q * (0, sin(a/2), 0, cos(a/2)), the local rotation the game's
// random orientation offset applies for its yaw (minY/maxY).
inline void turn_local_yaw(float q[4], float degrees) {
    const float half = degrees * 0.5f * 3.14159265358979323846f / 180.f;
    const float s = std::sin(half), c = std::cos(half);
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    q[0] = x * c - z * s;
    q[1] = w * s + y * c;
    q[2] = x * s + z * c;
    q[3] = w * c - y * s;
}

// A direction as Kiln applies it: true with *out the unit vector of d; false (the game's aim) when d is not finite or
// shorter than 1e-6 (no unit vector to point along).
inline bool clean_direction(const float d[3], float out[3]) {
    if (!std::isfinite(d[0]) || !std::isfinite(d[1]) || !std::isfinite(d[2])) return false;
    // in double: a component near FLT_MAX squares past float's range
    const double len = std::sqrt(static_cast<double>(d[0]) * d[0] + static_cast<double>(d[1]) * d[1] + static_cast<double>(d[2]) * d[2]);
    if (!(len >= 1e-6)) return false;
    for (int i = 0; i < 3; ++i) out[i] = static_cast<float>(d[i] / len);
    return true;
}

// A speed factor as Kiln applies it: not finite is 1 (the game's).
inline float clean_speed(float v) { return std::isfinite(v) ? v : 1.f; }

// The rotation (x, y, z, w) whose local forward (+z) points along the unit vector d with no roll: a yaw about the world's
// +y, then a pitch about the local +x (q = yaw * pitch), so local up stays as near the world's up as d allows. Straight up
// or down has no heading of its own: it keeps the heading `keep` (the game's rotation) points local forward to.
inline void look_rotation(const float d[3], const float keep[4], float q[4]) {
    const float h = std::sqrt(d[0] * d[0] + d[2] * d[2]);
    float yaw = 0.f;
    if (h > 1e-6f) {
        yaw = std::atan2(d[0], d[2]);
    } else {
        // keep's forward: q (0, 0, 1) q*, its x and z
        const float x = keep[0], y = keep[1], z = keep[2], w = keep[3];
        const float fx = 2.f * (x * z + w * y), fz = 1.f - 2.f * (x * x + y * y);
        if (std::isfinite(fx) && std::isfinite(fz) && (fx != 0.f || fz != 0.f)) yaw = std::atan2(fx, fz);
    }
    const float pitch = -std::atan2(d[1], h);  // about +x: a positive pitch takes +z towards -y
    const float sy = std::sin(yaw * 0.5f), cy = std::cos(yaw * 0.5f), sp = std::sin(pitch * 0.5f), cp = std::cos(pitch * 0.5f);
    q[0] = cy * sp;
    q[1] = sy * cp;
    q[2] = -sy * sp;
    q[3] = cy * cp;
}

// The k-th of its kind: the index of `event` (its data) among the sub-sequence's events of the same type, in the list's
// order. The sub-sequence starts with its SequenceEvents, a BlobArray {i32 offset from itself, u32 count} of BlobVariant
// headers {u32 type hash, i32 data offset from the header's +4, u32 size}, `stride` bytes apart. -1 when not found.
inline int32_t event_index(const uint8_t* sub, const uint8_t* event, uint32_t stride) {
    if (!sub || !event || stride < 8) return -1;
    int32_t off = 0;
    uint32_t count = 0;
    std::memcpy(&off, sub, 4);       // kiln-game-value: not a game value: the engine's BlobArray {i32 offset, u32 count}
    std::memcpy(&count, sub + 4, 4); // kiln-game-value: not a game value: the engine's BlobArray {i32 offset, u32 count}
    if (!off || !count || count > kMaxEvents) return -1;
    const uint8_t* first = sub + off;
    uint32_t type = 0;
    bool found = false;
    uint32_t at = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t* h = first + static_cast<size_t>(i) * stride;
        int32_t rel = 0;
        std::memcpy(&rel, h + 4, 4);  // kiln-game-value: not a game value: the engine's BlobVariant {u32 type, i32 offset from +4}
        if (rel && h + 4 + rel == event) {
            std::memcpy(&type, h, 4);
            at = i;
            found = true;
            break;
        }
    }
    if (!found) return -1;
    int32_t k = 0;
    for (uint32_t i = 0; i < at; ++i) {
        uint32_t t = 0;
        std::memcpy(&t, first + static_cast<size_t>(i) * stride, 4);
        if (t == type) ++k;
    }
    return k;
}

// What one event's handlers decided, for the spawns of its loop (thread-local in release.cpp).
struct Shot {
    const void* event = nullptr;  // the event whose loop runs now; null: nothing to do
    int32_t game_count = 0, count = 0, next = 0;
    float spread = 0.f;
    bool consume = false;
    bool steer = false;           // every spawn points along dir
    float dir[3] = {};            // a unit vector (clean_direction)
    float speed = 1.f;            // the launch velocity's factor (clean_speed; 1: untouched)
};

// spawn()'s answer: what it changed in the params.
constexpr uint32_t kSpawnExtra = 0x1u;   // an extra projectile (turned by the spread, consume cleared unless kept)
constexpr uint32_t kSpawnTurned = 0x2u;  // given the handler's direction
constexpr uint32_t kSpawnScaled = 0x4u;  // its launch velocity scaled

// The game's id of a GUID reference: FNV-1a-32 over its 16 bytes, 0 for the empty one (skill node ids are made so).
inline uint32_t guid_id(const uint8_t g[16]) {
    uint32_t h = 0x811c9dc5u;
    bool zero = true;
    for (int i = 0; i < 16; ++i) {
        zero &= g[i] == 0;
        h = (h ^ g[i]) * 0x01000193u;
    }
    return zero ? 0u : h;
}

// The event as the dispatcher sees it, from the reads at the count site. actor/sub may be null (then the fields they
// give stay 0 or -1).
inline KilnReleaseEvent describe(const Layout& L, const uint8_t* actor, const uint8_t* event, const uint8_t* sub,
                                 uint32_t shooter, int32_t game_count) {
    KilnReleaseEvent e{};
    e.size = sizeof e;
    e.shooter = shooter;
    e.game_count = e.count = game_count;
    e.spread = kDefaultSpread;
    e.consume = 0;
    e.refund = 0;
    e.speed_scale = 1.f;  // direction stays 0, 0, 0: the game's aim
    e.event_index = -1;
    if (actor) {
        const uint8_t* t = actor + L.trigger;
        std::memcpy(&e.sequence, t + L.sequence_id, 4);
        std::memcpy(&e.weapon, t + L.used_item, 4);
        std::memcpy(&e.ammo, t + L.used_ammo, 4);
    }
    static const uint8_t kZero[16] = {};
    if (std::memcmp(event + L.ev_template, kZero, 16) == 0) e.flags |= KILN_RELEASE_OWN_PROJECTILE;
    e.required_skill = guid_id(event + L.ev_skill);
    std::memcpy(&e.chance, event + L.ev_chance, 4);
    if (event[L.ev_consume]) e.flags |= KILN_RELEASE_EVENT_CONSUMES;
    if (event[L.ev_projectile]) e.flags |= KILN_RELEASE_PROJECTILE;
    if (sub) {
        e.event_index = event_index(sub, event, L.variant_size);
        if (e.event_index >= 0) e.flags |= KILN_RELEASE_INDEX_KNOWN;
    }
    return e;
}

// After the dispatcher: the count for eax and the Shot for the loop. An event is armed when its loop has something to
// change: extra projectiles, a direction or a speed.
inline int32_t decide(const KilnReleaseEvent& e, const void* event, Shot* shot) {
    const int32_t count = clamp_count(e.count);
    *shot = Shot{};
    float dir[3];
    const bool steer = clean_direction(e.direction, dir);
    const float speed = clean_speed(e.speed_scale);
    if (count > 0 && (count > e.game_count || steer || speed != 1.f)) {
        shot->event = event;
        shot->game_count = e.game_count;
        shot->count = count;
        shot->spread = clean_spread(e.spread);
        shot->consume = e.consume != 0;
        shot->steer = steer;
        if (steer) std::memcpy(shot->dir, dir, sizeof dir);
        shot->speed = speed;
    }
    return count;
}

// Whether the handlers refused a release that would have spawned and asked for its costs back (release.cpp then skips the
// shooter's payments of this step).
inline bool refunds(const KilnReleaseEvent& e, int32_t decided_count) { return e.refund != 0 && decided_count == 0 && e.game_count > 0; }

// One call to ActorSpawnEntity of the loop: every spawn gets the handler's direction and speed when set; the game's own
// spawns keep their aim otherwise; an extra one is turned by its yaw (about its own up, after the direction) and freed
// unless the handler kept consume. Returns what it changed (kSpawn*; 0: nothing).
inline uint32_t spawn(Shot* shot, const void* event, uint8_t* params, const Layout& L) {
    if (!shot->event || shot->event != event || !params) return 0;
    const int32_t k = shot->next++;
    if (k >= shot->count) {
        shot->event = nullptr;
        return 0;
    }
    uint32_t changed = 0;
    float q[4];
    std::memcpy(q, params + L.params_rot, sizeof q);
    if (shot->steer) {
        float aimed[4];
        look_rotation(shot->dir, q, aimed);
        std::memcpy(q, aimed, sizeof q);
        changed |= kSpawnTurned;
    }
    if (shot->speed != 1.f) {
        float v[3];
        std::memcpy(v, params + L.params_vel, sizeof v);
        const float s[3] = {v[0] * shot->speed, v[1] * shot->speed, v[2] * shot->speed};
        if (std::isfinite(s[0]) && std::isfinite(s[1]) && std::isfinite(s[2])) {
            std::memcpy(params + L.params_vel, s, sizeof s);
            changed |= kSpawnScaled;
        }
    }
    if (k >= shot->game_count) {
        turn_local_yaw(q, extra_yaw(k - shot->game_count, shot->spread));
        if (!shot->consume) params[L.params_consume] = 0;
        changed |= kSpawnExtra;
    }
    if (changed & (kSpawnTurned | kSpawnExtra)) std::memcpy(params + L.params_rot, q, sizeof q);
    if (k + 1 >= shot->count) shot->event = nullptr;
    return changed;
}

}  // namespace kc::release
