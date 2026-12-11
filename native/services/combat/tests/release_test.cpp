// SPDX-License-Identifier: MIT
// kiln.combat.release (Combat.OnRelease, 0.2.0-dev.32.37): release_core.h over fake memory, no game. The count the
// dispatcher sets and its clamp, the event as the dispatcher sees it (shooter, items, sequence, the k-th SpawnEntityEvent,
// own projectile, consume), the shot armed for the loop, and each spawn of the loop: the game's own untouched, the extra
// ones turned about their own up axis by +1, -1, +2, -2 steps and freed unless the handler kept consume; another
// event's spawns and a second loop untouched. A direction (every spawn's forward along it, no roll, the game's heading kept
// straight up; the extras fan out from it), a launch speed (the velocity scaled, never to a non-finite one) and the
// refund decision. Threads: each worker's shot is its own (run under TSan too).
//   g++ -std=c++20 -fsanitize=address,undefined -I native/core/abi native/services/combat/tests/release_test.cpp
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <thread>
#include <vector>

#include "../release_core.h"
#include "kiln_game_enum.hpp"

using namespace kc::release;

static int g_fail = 0, g_checks = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        ++g_checks;                                                      \
        if (!(c)) {                                                      \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);     \
            ++g_fail;                                                    \
        }                                                                \
    } while (0)
static bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }

// The layout of server 27235125 / client 27234833 (sigdb and kiln.types there).
static Layout layout() {
    Layout L;
    L.actor = 0x390;
    L.trigger = 0;
    L.sequence_id = 0;
    L.used_item = 0x38;
    L.used_ammo = 0x4c;
    L.ev_template = 0x80;
    L.ev_skill = 0x60;
    L.ev_chance = 0x140;
    L.ev_consume = 0xea;
    L.ev_projectile = 0x148;
    L.variant_size = 12;
    L.params_consume = 0xe0;
    L.params_rot = 0x30;
    L.params_vel = 0x80;
    return L;
}

// q applied to v (x, y, z): v' = q v q*.
static void rotate(const float q[4], const float v[3], float out[3]) {
    const float x = q[0], y = q[1], z = q[2], w = q[3];
    const float tx = 2.f * (y * v[2] - z * v[1]), ty = 2.f * (z * v[0] - x * v[2]), tz = 2.f * (x * v[1] - y * v[0]);
    out[0] = v[0] + w * tx + (y * tz - z * ty);
    out[1] = v[1] + w * ty + (z * tx - x * tz);
    out[2] = v[2] + w * tz + (x * ty - y * tx);
}
static float yaw_of(const float q[4]) {  // the heading of local forward (+z) in the horizontal plane, degrees
    const float f[3] = {0, 0, 1};
    float o[3];
    rotate(q, f, o);
    return std::atan2(o[0], o[2]) * 180.f / 3.14159265f;
}

// A sub-sequence: SequenceEvents {i32 offset, u32 count} at +0, then 12-byte variant headers, then the events' data.
struct FakeSub {
    alignas(8) uint8_t b[4096] = {};
    uint32_t n = 0;
    uint8_t* data[16] = {};
    void add(uint32_t type, size_t size) {
        const size_t headers = 16, first_data = 512;
        size_t at = first_data;
        for (uint32_t i = 0; i < n; ++i) at += 400;
        uint8_t* h = b + headers + n * 12;
        int32_t rel = static_cast<int32_t>((b + at) - (h + 4));
        std::memcpy(h, &type, 4);
        std::memcpy(h + 4, &rel, 4);
        const uint32_t sz = static_cast<uint32_t>(size);
        std::memcpy(h + 8, &sz, 4);
        data[n++] = b + at;
        const int32_t off = 16;
        std::memcpy(b, &off, 4);
        std::memcpy(b + 4, &n, 4);
    }
};
constexpr uint32_t kSpawnEntity = 0x51e20bf3u, kSfx = 0x306db875u, kPay = 0x4e5c0937u;

static void test_values() {
    CHECK(clamp_count(-3) == 0);
    CHECK(clamp_count(0) == 0);
    CHECK(clamp_count(7) == 7);
    CHECK(clamp_count(255) == 255);
    CHECK(clamp_count(256) == 255);
    CHECK(clamp_count(1 << 30) == 255);
    CHECK(clean_spread(12.5f) == 12.5f);
    CHECK(clean_spread(-4.f) == -4.f);
    CHECK(clean_spread(NAN) == 0.f);
    CHECK(clean_spread(INFINITY) == 0.f);
    CHECK(extra_yaw(0, 5.f) == 5.f);
    CHECK(extra_yaw(1, 5.f) == -5.f);
    CHECK(extra_yaw(2, 5.f) == 10.f);
    CHECK(extra_yaw(3, 5.f) == -10.f);
    CHECK(extra_yaw(4, 5.f) == 15.f);
    CHECK(extra_yaw(0, 0.f) == 0.f);
    // a turn is a turn: steps past a full circle wrap, and no finite step makes an infinite or NaN yaw
    CHECK(clean_spread(370.f) == 10.f && clean_spread(-725.f) == -5.f);
    CHECK(std::isfinite(clean_spread(FLT_MAX)) && std::fabs(clean_spread(FLT_MAX)) < 360.f);
    CHECK(extra_yaw(2, 365.f) == 10.f);
    for (int j = 0; j < kMaxCount; ++j)
        for (float step : {FLT_MAX, -FLT_MAX, 1e30f, 359.99f, -1e20f}) {
            const float y = extra_yaw(j, step);
            if (!std::isfinite(y) || std::fabs(y) >= 360.f) {
                CHECK(!"extra_yaw stays a finite turn");
                return;
            }
        }
}

static void test_turn() {
    float q[4] = {0, 0, 0, 1};
    turn_local_yaw(q, 90.f);
    CHECK(near(yaw_of(q), 90.f));
    float q2[4] = {0, 0, 0, 1};
    turn_local_yaw(q2, -10.f);
    CHECK(near(yaw_of(q2), -10.f));
    // a shot aimed 30 degrees up and 40 to the side: the turn is about its own up axis, like the game's yaw jitter
    const float pitch = -30.f * 3.14159265f / 180.f, head = 40.f * 3.14159265f / 180.f;
    const float qy[4] = {0, std::sin(head / 2), 0, std::cos(head / 2)}, qx[4] = {std::sin(pitch / 2), 0, 0, std::cos(pitch / 2)};
    float q3[4] = {qy[3] * qx[0] + qy[0] * qx[3] + qy[1] * qx[2] - qy[2] * qx[1], qy[3] * qx[1] - qy[0] * qx[2] + qy[1] * qx[3] + qy[2] * qx[0],
                   qy[3] * qx[2] + qy[0] * qx[1] - qy[1] * qx[0] + qy[2] * qx[3], qy[3] * qx[3] - qy[0] * qx[0] - qy[1] * qx[1] - qy[2] * qx[2]};
    const float up[3] = {0, 1, 0};
    float up_before[3], up_after[3], fwd_before[3], fwd_after[3];
    const float f[3] = {0, 0, 1};
    rotate(q3, up, up_before);
    rotate(q3, f, fwd_before);
    turn_local_yaw(q3, 7.f);
    rotate(q3, up, up_after);
    rotate(q3, f, fwd_after);
    CHECK(near(up_before[0], up_after[0]) && near(up_before[1], up_after[1]) && near(up_before[2], up_after[2]));
    const float dot = fwd_before[0] * fwd_after[0] + fwd_before[1] * fwd_after[1] + fwd_before[2] * fwd_after[2];
    CHECK(near(std::acos(std::fmin(1.f, dot)) * 180.f / 3.14159265f, 7.f, 1e-2f));
    CHECK(near(q3[0] * q3[0] + q3[1] * q3[1] + q3[2] * q3[2] + q3[3] * q3[3], 1.f));
}

static void test_index() {
    FakeSub s;
    s.add(kSfx, 0xa8);          // 0
    s.add(kSpawnEntity, 336);   // 1: SpawnEntityEvent#0
    s.add(kPay, 0x30);          // 2
    s.add(kSpawnEntity, 336);   // 3: #1
    s.add(kSfx, 0xa8);          // 4
    s.add(kSpawnEntity, 336);   // 5: #2
    CHECK(event_index(s.b, s.data[1], 12) == 0);
    CHECK(event_index(s.b, s.data[3], 12) == 1);
    CHECK(event_index(s.b, s.data[5], 12) == 2);
    CHECK(event_index(s.b, s.data[2], 12) == 0);  // the k-th of its own kind
    CHECK(event_index(s.b, s.b + 3000, 12) == -1);
    CHECK(event_index(nullptr, s.data[1], 12) == -1);
    CHECK(event_index(s.b, s.data[1], 0) == -1);
    FakeSub empty;
    CHECK(event_index(empty.b, s.data[1], 12) == -1);
}

struct Fake {
    alignas(8) uint8_t frame[0x400] = {};
    alignas(8) uint8_t actor[0x200] = {};
    FakeSub sub;
    uint8_t* event = nullptr;
    Fake() {
        sub.add(kSfx, 0xa8);
        sub.add(kSpawnEntity, 336);
        sub.add(kSpawnEntity, 336);
        event = sub.data[2];
        const uint32_t seq = 0xca6fdde3u, bow = 0x11112222u, arrow = 0x33334444u;
        std::memcpy(actor + 0, &seq, 4);
        std::memcpy(actor + 0x38, &bow, 4);
        std::memcpy(actor + 0x4c, &arrow, 4);
        event[0xea] = 1;
        event[0x148] = 1;
        const float always = 1.f;
        std::memcpy(event + 0x140, &always, 4);
        uint8_t* a = actor;
        std::memcpy(frame + 0x390, &a, sizeof a);
    }
};

static void test_describe() {
    const Layout L = layout();
    Fake f;
    KilnReleaseEvent e = describe(L, f.actor, f.event, f.sub.b, 7, 1);
    CHECK(e.size == sizeof e);
    CHECK(e.shooter == 7);
    CHECK(e.weapon == 0x11112222u);
    CHECK(e.ammo == 0x33334444u);
    CHECK(e.sequence == 0xca6fdde3u);
    CHECK(e.event_index == 1);
    CHECK(e.required_skill == 0);  // the shot's own event: no skill
    CHECK(e.chance == 1.f);
    CHECK(e.game_count == 1 && e.count == 1);
    CHECK(e.spread == kDefaultSpread);
    CHECK(e.consume == 0);
    CHECK(e.flags == (KILN_RELEASE_OWN_PROJECTILE | KILN_RELEASE_EVENT_CONSUMES | KILN_RELEASE_PROJECTILE | KILN_RELEASE_INDEX_KNOWN));
    // a Multi Shot event: its required skill node 036fd20e-45cf-4b3a-ac28-3345cf304229 (id 0xbd804792), chance 0.2
    const uint8_t multi_shot[16] = {0x0e, 0xd2, 0x6f, 0x03, 0xcf, 0x45, 0x3a, 0x4b, 0xac, 0x28, 0x33, 0x45, 0xcf, 0x30, 0x42, 0x29};
    std::memcpy(f.event + 0x60, multi_shot, 16);
    const float fifth = 0.2f;
    std::memcpy(f.event + 0x140, &fifth, 4);
    e = describe(L, f.actor, f.event, f.sub.b, 7, 1);
    CHECK(e.required_skill == 0xbd804792u);
    CHECK(e.chance == 0.2f);
    CHECK(guid_id(multi_shot) == 0xbd804792u);
    static const uint8_t none[16] = {};
    CHECK(guid_id(none) == 0);
    // a fixed template, an event that does not consume, no sub-sequence
    f.event[0x80 + 5] = 0x42;
    f.event[0xea] = 0;
    e = describe(L, nullptr, f.event, nullptr, 7, 2);
    CHECK(e.flags == KILN_RELEASE_PROJECTILE);
    CHECK(e.event_index == -1 && e.weapon == 0 && e.ammo == 0 && e.sequence == 0);
}

struct Params {
    alignas(16) uint8_t b[0x100] = {};
    Params() {
        const float q[4] = {0, 0, 0, 1};
        std::memcpy(b + 0x30, q, sizeof q);
        const float v[3] = {0, 0, 30};  // a fireball's placedEntityLocalSpawnVelocity
        std::memcpy(b + 0x80, v, sizeof v);
        b[0xe0] = 1;
    }
    float yaw() const {
        float q[4];
        std::memcpy(q, b + 0x30, sizeof q);
        return yaw_of(q);
    }
    void rot(float q[4]) const { std::memcpy(q, b + 0x30, 16); }
    void vel(float v[3]) const { std::memcpy(v, b + 0x80, 12); }
    void forward(float out[3]) const {
        float q[4];
        rot(q);
        const float f[3] = {0, 0, 1};
        rotate(q, f, out);
    }
};

static void test_loop() {
    const Layout L = layout();
    Fake f;
    Shot shot;
    // "+2 arrows, 10 degrees apart, free": the game's arrow, then +10 and -10
    KilnReleaseEvent e = describe(L, f.actor, f.event, f.sub.b, 7, 1);
    e.count += 2;
    e.spread = 10.f;
    CHECK(decide(e, f.event, &shot) == 3);
    CHECK(shot.event == f.event && shot.game_count == 1 && shot.count == 3);
    Params p[4];
    CHECK(!spawn(&shot, f.event, p[0].b, L));
    CHECK(near(p[0].yaw(), 0.f) && p[0].b[0xe0] == 1);  // the game's own: untouched
    Params other;
    CHECK(!spawn(&shot, f.sub.data[1], other.b, L));    // another event's spawn: untouched, the shot stays
    CHECK(near(other.yaw(), 0.f) && other.b[0xe0] == 1);
    CHECK(spawn(&shot, f.event, p[1].b, L));
    CHECK(near(p[1].yaw(), 10.f) && p[1].b[0xe0] == 0);
    CHECK(spawn(&shot, f.event, p[2].b, L));
    CHECK(near(p[2].yaw(), -10.f) && p[2].b[0xe0] == 0);
    CHECK(shot.event == nullptr);  // done
    CHECK(!spawn(&shot, f.event, p[3].b, L));  // the event's next loop (no count site armed it): untouched
    CHECK(near(p[3].yaw(), 0.f) && p[3].b[0xe0] == 1);

    // consume kept: the extras spend like the game's own
    e = describe(L, f.actor, f.event, f.sub.b, 7, 1);
    e.count = 2;
    e.consume = 1;
    e.spread = -3.f;
    CHECK(decide(e, f.event, &shot) == 2);
    Params q[2];
    CHECK(!spawn(&shot, f.event, q[0].b, L));
    CHECK(spawn(&shot, f.event, q[1].b, L));
    CHECK(near(q[1].yaw(), -3.f) && q[1].b[0xe0] == 1);

    // fewer, none, too many, a spread that is not a number
    e = describe(L, f.actor, f.event, f.sub.b, 7, 2);
    e.count = 1;
    CHECK(decide(e, f.event, &shot) == 1 && shot.event == nullptr);
    e.count = 0;
    CHECK(decide(e, f.event, &shot) == 0 && shot.event == nullptr);
    e.count = -5;
    CHECK(decide(e, f.event, &shot) == 0);
    e.count = 100000;
    CHECK(decide(e, f.event, &shot) == 255 && shot.count == 255);
    e.count = 3;
    e.spread = NAN;
    CHECK(decide(e, f.event, &shot) == 3 && shot.spread == 0.f);
    Params r[3];
    CHECK(!spawn(&shot, f.event, r[0].b, L) && !spawn(&shot, f.event, r[1].b, L));  // game_count 2
    CHECK(spawn(&shot, f.event, r[2].b, L));
    CHECK(near(r[2].yaw(), 0.f) && r[2].b[0xe0] == 0);
    // the most a handler can ask for: 255 projectiles with the largest finite spread, every one a unit rotation
    e = describe(L, f.actor, f.event, f.sub.b, 7, 1);
    e.count = 1 << 30;
    e.spread = FLT_MAX;
    CHECK(decide(e, f.event, &shot) == kMaxCount);
    int bad = 0, extras = 0;
    for (int k = 0; k < kMaxCount; ++k) {
        Params big;
        extras += spawn(&shot, f.event, big.b, L);
        float q[4];
        std::memcpy(q, big.b + 0x30, sizeof q);
        const float n = q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3];
        if (!std::isfinite(q[0]) || !std::isfinite(q[1]) || !std::isfinite(q[2]) || !std::isfinite(q[3]) || !near(n, 1.f, 1e-3f)) ++bad;
    }
    CHECK(bad == 0 && extras == kMaxCount - 1 && shot.event == nullptr);
    // unchanged count: nothing armed
    e = describe(L, f.actor, f.event, f.sub.b, 7, 1);
    CHECK(decide(e, f.event, &shot) == 1 && shot.event == nullptr);
}

static bool near3(const float a[3], float x, float y, float z, float eps = 1e-4f) {
    return near(a[0], x, eps) && near(a[1], y, eps) && near(a[2], z, eps);
}

static void test_direction_and_speed() {
    const Layout L = layout();
    Fake f;
    Shot shot;
    // the describe start: no direction, speed 1, paid
    KilnReleaseEvent e = describe(L, f.actor, f.event, f.sub.b, 7, 1);
    CHECK(e.direction[0] == 0.f && e.direction[1] == 0.f && e.direction[2] == 0.f && e.speed_scale == 1.f && e.refund == 0);
    CHECK(sizeof(KilnReleaseEvent) == 72);

    // the game's own projectile steered east (any length): armed with no extra; forward east, up the world's up
    e.direction[0] = 5.f;
    CHECK(decide(e, f.event, &shot) == 1 && shot.event == f.event && shot.steer);
    Params p;
    CHECK(spawn(&shot, f.event, p.b, L) == kSpawnTurned);
    float fw[3], q[4], v[3];
    p.forward(fw);
    CHECK(near3(fw, 1, 0, 0));
    p.rot(q);
    CHECK(near(q[0] * q[0] + q[1] * q[1] + q[2] * q[2] + q[3] * q[3], 1.f));
    const float right[3] = {1, 0, 0}, up[3] = {0, 1, 0};
    float r[3], u[3];
    rotate(q, right, r);
    rotate(q, up, u);
    CHECK(near(r[1], 0.f) && near3(u, 0, 1, 0));  // no roll
    p.vel(v);
    CHECK(near3(v, 0, 0, 30));                     // the local velocity: the game turns it by the rotation
    CHECK(p.b[0xe0] == 1);                         // the game's own: still spends its item
    CHECK(shot.event == nullptr);

    // straight up keeps the game's heading (30 degrees): forward up, local up pointing back along the heading
    e = describe(L, f.actor, f.event, f.sub.b, 7, 1);
    e.direction[1] = 1.f;
    CHECK(decide(e, f.event, &shot) == 1);
    Params g;
    g.rot(q);
    turn_local_yaw(q, 30.f);
    std::memcpy(g.b + 0x30, q, sizeof q);
    CHECK(spawn(&shot, f.event, g.b, L) == kSpawnTurned);
    g.forward(fw);
    CHECK(near3(fw, 0, 1, 0));
    g.rot(q);
    rotate(q, up, u);
    CHECK(near(std::atan2(u[0], u[2]) * 180.f / 3.14159265f, -150.f, 1e-2f));

    // aimed down and back, with two extras 10 degrees apart: they fan out about the new aim's own up
    e = describe(L, f.actor, f.event, f.sub.b, 7, 1);
    e.direction[1] = -1.f;
    e.direction[2] = -1.f;
    e.count = 3;
    e.spread = 10.f;
    CHECK(decide(e, f.event, &shot) == 3);
    Params a[3];
    CHECK(spawn(&shot, f.event, a[0].b, L) == kSpawnTurned);
    CHECK(spawn(&shot, f.event, a[1].b, L) == (kSpawnTurned | kSpawnExtra));
    CHECK(spawn(&shot, f.event, a[2].b, L) == (kSpawnTurned | kSpawnExtra));
    a[0].forward(fw);
    const float h = std::sqrt(0.5f);
    CHECK(near3(fw, 0, -h, -h));
    float f1[3], f2[3];
    a[1].forward(f1);
    a[2].forward(f2);
    const float d1 = fw[0] * f1[0] + fw[1] * f1[1] + fw[2] * f1[2], d2 = fw[0] * f2[0] + fw[1] * f2[1] + fw[2] * f2[2];
    CHECK(near(std::acos(std::fmin(1.f, d1)) * 180.f / 3.14159265f, 10.f, 1e-2f));
    CHECK(near(std::acos(std::fmin(1.f, d2)) * 180.f / 3.14159265f, 10.f, 1e-2f));
    CHECK(near(f1[1], f2[1]) && near(f1[0], -f2[0]));  // one each side, at the same height
    CHECK(a[1].b[0xe0] == 0 && a[0].b[0xe0] == 1);

    // twice as fast: the velocity doubles, the aim stays the game's
    e = describe(L, f.actor, f.event, f.sub.b, 7, 1);
    e.speed_scale = 2.f;
    CHECK(decide(e, f.event, &shot) == 1 && !shot.steer && shot.speed == 2.f);
    Params s2;
    CHECK(spawn(&shot, f.event, s2.b, L) == kSpawnScaled);
    s2.vel(v);
    CHECK(near3(v, 0, 0, 60) && near(s2.yaw(), 0.f));
    // backwards and stopped are values, not errors
    for (float k : {-1.f, 0.f}) {
        e.speed_scale = k;
        CHECK(decide(e, f.event, &shot) == 1);
        Params b;
        CHECK(spawn(&shot, f.event, b.b, L) == kSpawnScaled);
        b.vel(v);
        CHECK(near3(v, 0, 0, 30 * k));
    }
    // a factor whose velocity would not be finite keeps the game's; a factor that is not a number is 1 (nothing armed)
    e.speed_scale = FLT_MAX;
    CHECK(decide(e, f.event, &shot) == 1);
    Params big;
    CHECK(spawn(&shot, f.event, big.b, L) == 0);
    big.vel(v);
    CHECK(near3(v, 0, 0, 30));
    e.speed_scale = NAN;
    CHECK(decide(e, f.event, &shot) == 1 && shot.event == nullptr);
    // a direction that is not finite or has no length is the game's aim (nothing armed)
    e = describe(L, f.actor, f.event, f.sub.b, 7, 1);
    for (float invalid : {NAN, INFINITY}) {
        e.direction[0] = invalid;
        CHECK(decide(e, f.event, &shot) == 1 && shot.event == nullptr);
    }
    e.direction[0] = 1e-9f;
    CHECK(decide(e, f.event, &shot) == 1 && shot.event == nullptr);
    float unit[3];
    const float huge[3] = {FLT_MAX, FLT_MAX, 0};
    CHECK(clean_direction(huge, unit) && near3(unit, h, h, 0));  // no overflow on the way to a unit
    // nothing fires: nothing to steer
    e.direction[0] = 1.f;
    e.count = 0;
    CHECK(decide(e, f.event, &shot) == 0 && shot.event == nullptr);

    // every direction: forward along it, a unit rotation, no roll
    int bad = 0;
    for (int i = 0; i < 2000; ++i) {
        const float d[3] = {std::sin(i * 0.37f) * (i % 7), std::cos(i * 1.3f) * 3.f - 1.f, std::sin(i * 2.1f) * (i % 5 - 2)};
        float n[3];
        if (!clean_direction(d, n)) continue;
        const float keep[4] = {0, 0, 0, 1};
        float o[4], fo[3], ro[3];
        look_rotation(n, keep, o);
        const float z[3] = {0, 0, 1};
        rotate(o, z, fo);
        rotate(o, right, ro);
        const float norm = o[0] * o[0] + o[1] * o[1] + o[2] * o[2] + o[3] * o[3];
        if (!near3(fo, n[0], n[1], n[2], 1e-3f) || !near(norm, 1.f, 1e-3f) || !near(ro[1], 0.f, 1e-3f)) ++bad;
    }
    CHECK(bad == 0);
}

static void test_refund_decision() {
    const Layout L = layout();
    Fake f;
    KilnReleaseEvent e = describe(L, f.actor, f.event, f.sub.b, 7, 1);
    e.refund = 1;
    CHECK(refunds(e, 0));    // refused with refund: the shooter's payments of the step are skipped
    CHECK(!refunds(e, 1));   // it fired: paid
    e.refund = 0;
    CHECK(!refunds(e, 0));   // refused, paid (Combat.OnRelease's start)
    e = describe(L, f.actor, f.event, f.sub.b, 7, 0);
    e.refund = 1;
    CHECK(!refunds(e, 0));   // the game rolled none: nothing was refused
}

// One shot per worker (release.cpp's thread_local): two workers firing the same event (the same sequence data) at once
// each turn only their own spawns.
static thread_local Shot t_shot;
static void test_threads() {
    const Layout L = layout();
    Fake f;
    std::vector<std::thread> ts;
    int bad[4] = {};
    for (int w = 0; w < 4; ++w)
        ts.emplace_back([&, w] {
            for (int round = 0; round < 2000; ++round) {
                KilnReleaseEvent e = describe(L, f.actor, f.event, f.sub.b, static_cast<uint32_t>(w), 1);
                e.count = 1 + w;
                e.spread = 4.f;
                t_shot.event = nullptr;
                const int32_t n = decide(e, f.event, &t_shot);
                for (int k = 0; k < n; ++k) {
                    Params p;
                    spawn(&t_shot, f.event, p.b, L);
                    const float want = k == 0 ? 0.f : extra_yaw(k - 1, 4.f);
                    if (!near(p.yaw(), want, 1e-3f) || p.b[0xe0] != (k == 0 ? 1 : 0)) ++bad[w];
                }
                if (t_shot.event) ++bad[w];
            }
        });
    for (auto& t : ts) t.join();
    for (int w = 0; w < 4; ++w) CHECK(bad[w] == 0);
}

// ---- reflection: a field of the type or of a base (keen::ecs::Actor.currentAction is keen::ecs::BaseActor's) ----
struct FakeField { const char* name; const struct FakeType* type; uint64_t offset; };
struct FakeType {
    const char* name;
    uint8_t kind;
    uint32_t size;
    const FakeType* inner;
    std::vector<FakeField> fields;
};
static std::vector<const FakeType*> g_ftypes;
static const KilnType* KILN_CALL ft_by_name(KilnStr n) {
    for (auto* t : g_ftypes)
        if (std::strlen(t->name) == n.len && std::memcmp(t->name, n.ptr, n.len) == 0) return reinterpret_cast<const KilnType*>(t);
    return nullptr;
}
static KilnResult KILN_CALL ft_info(const KilnType* ty, KilnTypeInfo* out) {
    auto* t = reinterpret_cast<const FakeType*>(ty);
    if (!t || !out) return KILN_ERR_INVALID_ARGUMENT;
    out->qualified_name = KilnStr{t->name, std::strlen(t->name)};
    out->type_size = t->size;
    out->kind = t->kind;
    out->field_count = static_cast<uint32_t>(t->fields.size());
    out->inner = reinterpret_cast<const KilnType*>(t->inner);
    return KILN_OK;
}
static KilnResult KILN_CALL ft_field(const KilnType* ty, uint32_t i, KilnTypeField* out) {
    auto* t = reinterpret_cast<const FakeType*>(ty);
    if (i >= t->fields.size()) return KILN_ERR_NOT_FOUND;
    out->name = KilnStr{t->fields[i].name, std::strlen(t->fields[i].name)};
    out->type = reinterpret_cast<const KilnType*>(t->fields[i].type);
    out->offset = t->fields[i].offset;
    return KILN_OK;
}
static void test_reflection() {
    static const FakeType u32{"keen::uint32", KILN_TYPE_U32, 4, nullptr, {}};
    static const FakeType id{"keen::SequenceId", KILN_TYPE_TYPEDEF, 4, &u32, {}};
    static const FakeType action{"keen::actor::ActionSequence", KILN_TYPE_STRUCT, 0x200, nullptr, {{"triggerContext", &u32, 0x40}}};
    static const FakeType base{"keen::ecs::BaseActor", KILN_TYPE_STRUCT, 0x400, nullptr, {{"currentAction", &action, 0x180}, {"seq", &id, 0x10}}};
    static const FakeType actor{"keen::ecs::Actor", KILN_TYPE_STRUCT, 0x500, &base, {{"own", &u32, 0x400}}};
    g_ftypes = {&u32, &id, &action, &base, &actor};
    KilnTypesApi api{};
    api.header = KilnServiceHeader{sizeof(KilnTypesApi), KILN_TYPES_VERSION};
    api.type_by_name = &ft_by_name;
    api.type_info = &ft_info;
    api.type_field = &ft_field;
    uint64_t off = 0;
    uint32_t size = 0;
    CHECK(reflected_field(&api, "keen::ecs::Actor", "currentAction", &off, &size) && off == 0x180 && size == 0x200);  // the base's
    CHECK(reflected_field(&api, "keen::ecs::Actor", "own", &off, &size) && off == 0x400 && size == 4);                // its own
    CHECK(reflected_field(&api, "keen::ecs::Actor", "seq", &off, &size) && off == 0x10 && size == 4);                 // a typedef's size
    CHECK(!reflected_field(&api, "keen::ecs::Actor", "missing", &off, &size));
    CHECK(!reflected_field(&api, "keen::ecs::Nothing", "currentAction", &off, &size));
    CHECK(!reflected_field(nullptr, "keen::ecs::Actor", "currentAction", &off, &size));
    // what release.cpp read before: the type's own fields only, so OnRelease never came on
    CHECK(!kiln::game_enum::field(&api, "keen::ecs::Actor", "currentAction", &off, &size));
}

int main() {
    test_values();
    test_reflection();
    test_turn();
    test_index();
    test_describe();
    test_loop();
    test_direction_and_speed();
    test_refund_decision();
    test_threads();
    std::printf("release: %d checks, %d failed\n", g_checks, g_fail);
    return g_fail ? 1 : 0;
}
