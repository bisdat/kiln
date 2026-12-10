// SPDX-License-Identifier: MIT
// Execute the production NoGlider and FallSpeed hooks (falls.cpp, fall_math.h) on fake player_can_trigger_glider and
// gravity_apply_velocity_actor frames, with the real rule snapshots (rules.cpp's store and counters).
#define KILN_RULES_HOST_TEST
#include "rules.cpp"
#include "falls.cpp"
#include "fake_gf.h"

#include <atomic>
#include <cstdlib>
#include <string>
#include <thread>

namespace {
int failures = 0, lookups = 0;
bool throw_lookup = false;
void check(bool ok, const char* why) { std::printf("%s %s\n", ok ? "PASS" : "FAIL", why); failures += !ok; }
uint32_t local = 0;

bool feature_glider = true, feature_fall = true;
bool KILN_CALL feature(KilnStr n) {
    const std::string s(n.ptr, n.len);
    return (s == "rules.no_glider" && feature_glider) || (s == "rules.fall_speed" && feature_fall);
}
kiln_rules_test::GfHost g_gf;
int entity_fn = 0;  // stands in for CurrentEntityId's address
KilnResult KILN_CALL symbol(KilnStr n, uintptr_t* out) {
    const std::string s(n.ptr, n.len);
    if (s == "rules/GliderAllowed") *out = 0x1000;
    else if (s == "rules/FallLimit") *out = 0x2000;
    else if (s == "rules/CurrentEntityId" || s == "world/CurrentEntityId") *out = reinterpret_cast<uintptr_t>(&entity_fn);
    else return KILN_ERR_NOT_FOUND;
    return KILN_OK;
}
const void* KILN_CALL service(KilnStr n, uint32_t) {
    return std::string_view(n.ptr, n.len) == KILN_GATE_FUNCTIONS_SERVICE ? g_gf.table() : nullptr;
}
KilnResult KILN_CALL constant(KilnStr n, int64_t* out) {
    const std::string s(n.ptr, n.len);
    if (s == "rules/grav.actor") *out = 0xd8;  // rbp - 0x28 as the game's disp8
    else if (s == "rules/grav.velocity") *out = 0xcf;  // rbp - 0x31
    else if (s == "rules/velocity.y") *out = 4;
    else return KILN_ERR_NOT_FOUND;
    return KILN_OK;
}

void set_rule(uint32_t e, const KilnRulesPlayer* rule) { store(g_players[e], rule); }

struct FakeActor {
    bool gliding = false;
};
}  // namespace

// rules.cpp's glide_rules and its actor-state test, for a fake ProgramContext (a uint32 entity id) and Actor
bool kiln_rules_bridge::program_rules(void* ctx, KilnRulesPlayer* out) {
    ++lookups;
    if (throw_lookup) throw 1;  // a fault in the game's function (SEH on Windows)
    const uint32_t e = *static_cast<uint32_t*>(ctx);
    if (e == 0) return false;
    if (rules_of(e, out)) return true;
    return local_rules(out) && e == local;
}
bool kiln_rules_bridge::actor_gliding(void* actor) { return static_cast<FakeActor*>(actor)->gliding; }

int main() {
    namespace fl = kiln_rules_falls;
    KilnApi api{};
    api.size = sizeof api;
    api.service = &service;
    api.feature = &feature;
    api.symbol = &symbol;
    api.constant = &constant;
    g_gf.custom_resolve = [](std::string_view name, uintptr_t* out) {
        return symbol(KilnStr{name.data(), name.size()}, out) == KILN_OK;
    };
    g_gf.custom_feature = [](std::string_view name) {
        return feature(KilnStr{name.data(), name.size()});
    };
    g_gf.rebuild();

    // ---- the arithmetic ----
    {
        float g = 20.0f, top = 40.0f;
        check(!kiln_fall::gravity(-1.0f, 1.0f, &g) && g == 20.0f && !kiln_fall::limit(1.0f, &top) && top == 40.0f,
              "a factor of 1 is the game's fall: nothing changes");
        check(kiln_fall::gravity(-1.0f, 0.5f, &g) && g == 10.0f, "falling: the gravity scales with the factor");
        g = 20.0f;
        check(kiln_fall::gravity(0.0f, 0.5f, &g) && g == 10.0f, "at the top of a jump (y 0) the falling gravity scales");
        g = 20.0f;
        check(!kiln_fall::gravity(3.0f, 0.5f, &g) && g == 20.0f, "rising (a jump): the game's gravity, so jumps stay as high");
        check(!kiln_fall::gravity(NAN, 0.5f, &g) && g == 20.0f, "a velocity that is not finite is left to the game");
        check(kiln_fall::limit(0.25f, &top) && top == 10.0f, "the top falling speed scales with the factor");
        top = 40.0f;
        check(kiln_fall::limit(0.0f, &top) && top == 0.0f, "0: no falling (the top speed is 0)");
        top = NAN;
        check(!kiln_fall::limit(0.5f, &top), "a top speed that is not finite is left to the game");
        top = -3.0f;
        check(!kiln_fall::limit(0.5f, &top) && top == -3.0f, "a negative top speed (another mod's) is left as it is");
        check(kiln_fall::clean(NAN) == 1.0f && kiln_fall::clean(-2.0f) == 1.0f && kiln_fall::clean(0.0f) == 0.0f &&
                  kiln_fall::clean(25.0f) == kiln_fall::kMaxFactor && kiln_fall::clean(2.5f) == 2.5f,
              "a caller's factor: not finite or negative is the game's, at most 10");
    }

    // ---- install ----
    std::string off;
    feature_glider = feature_fall = false;
    check(fl::install(&api, 0, true, off) == 0 && off.find("rules.no_glider") != std::string::npos &&
              off.find("rules.fall_speed") != std::string::npos,
          "without rules.no_glider and rules.fall_speed nothing is available and status says why");
    feature_glider = feature_fall = true;
    off.clear();
    check(fl::install(&api, 0, false, off) == KILN_RULES_HOOK_NO_GLIDER && off.find("glider's gravity hook") != std::string::npos,
          "without the glider's gravity hook the fall speed stays off (its falling gravity rides on that hook)");
    off.clear();
    const int attempts_at_boot = g_gf.attempts.load();
    check(fl::install(&api, 0, true, off) == (KILN_RULES_HOOK_NO_GLIDER | KILN_RULES_HOOK_FALL_SPEED) && off.empty() &&
              g_gf.attempts.load() == attempts_at_boot && !fl::active(KILN_RULES_HOOK_NO_GLIDER) &&
              !fl::active(KILN_RULES_HOOK_FALL_SPEED),
          "with both features both rules are available, and nothing is hooked at boot");
    auto noglider = kDefault;
    noglider.flags = KILN_RULES_NO_GLIDER;
    set_rule(3, &noglider);
    check(fl::tick() == 0 && !fl::active(KILN_RULES_HOOK_NO_GLIDER) && g_gf.attempts.load() == attempts_at_boot,
          "before the first world a tick hooks nothing");
    set_rule(3, nullptr);
    fl::world_started();
    check(fl::tick() == 0 && g_gf.attempts.load() == attempts_at_boot,
          "no rule set carries either rule: player_can_trigger_glider and gravity_apply_velocity_actor stay unhooked");

    // ---- NoGlider on a fake player_can_trigger_glider step ----
    uint32_t e = 3;
    KilnRegisters c{};
    c.rbx = reinterpret_cast<uintptr_t>(&e);
    auto answer = [&](uintptr_t cl) {
        c.rcx = 0xabcd00 | cl;
        if (fl::active(KILN_RULES_HOOK_NO_GLIDER)) {
            fl::GliderTap::trigger_for_test(c);
        } else {
            auto ev = fl::GliderTap::ModifyEvent::from_regs_(&c, 0);
            fl::hk_glider(ev);
            ev.flush_(&c);
        }
        return c.rcx;
    };
    check(answer(1) == 0xabcd01 && lookups == 0, "no rule set carries NoGlider: no lookup, the game's answer");
    set_rule(3, &noglider);
    check(fl::tick() == 0 && fl::active(KILN_RULES_HOOK_NO_GLIDER) && !fl::active(KILN_RULES_HOOK_FALL_SPEED) &&
              g_gf.attempts.load() == attempts_at_boot + 1,
          "the first rule set with NoGlider: the next tick after the first world places its hook only");
    check(fl::tick() == 0 && g_gf.attempts.load() == attempts_at_boot + 1, "placed once");
    const uint64_t blocked = fl::blocked();
    check(answer(1) == 0xabcd00 && fl::blocked() == blocked + 1,
          "the rule's player: the answer is \"no\" (cl 0, the rest of rcx kept), counted");
    const int before_no = lookups;
    check(answer(0) == 0xabcd00 && lookups == before_no, "the game already says no: no lookup, nothing written");
    e = 4;
    check(answer(1) == 0xabcd01, "another player (no rules): the game's answer");
    auto other = kDefault;
    other.flags = KILN_RULES_GLIDE_UNLIMITED;
    set_rule(5, &other);
    e = 5;
    check(answer(1) == 0xabcd01, "a player whose rules have no NO_GLIDER: the game's answer");
    set_rule(5, nullptr);
    // a joined client's prediction: the local player's rules for the local player
    e = 3;
    set_rule(3, nullptr);
    check(!kiln_rules_bridge::any_no_glider() && answer(1) == 0xabcd01,
          "the rule revoked: the exact count is 0 again, the game's answer (the next step opens the glider again)");
    store(g_local, &noglider);
    local = 7;
    e = 7;
    check(answer(1) == 0xabcd00, "a joined client's prediction keeps the local player's glider closed from the local rules");
    e = 8;
    check(answer(1) == 0xabcd01, "a joined client: another player's prediction keeps the game's answer");
    local = 0;
    store(g_local, nullptr);

    // ---- FallSpeed on a fake gravity_apply_velocity_actor frame ----
    alignas(16) uint8_t frame[0x200]{};
    uint8_t* rbp = frame + 0x100;
    FakeActor actor;
    float velocity[3] = {0.0f, -5.0f, 0.0f};
    void* ap = &actor;
    void* vp = velocity;
    std::memcpy(rbp - 0x28, &ap, sizeof ap);
    std::memcpy(rbp - 0x31, &vp, sizeof vp);
    KilnRegisters f{};
    f.rbp = reinterpret_cast<uintptr_t>(rbp);
    uint32_t fe = 3;
    f.rdi = reinterpret_cast<uintptr_t>(&fe);
    auto top = [&](float game) {
        std::memcpy(f.xmm6.bytes, &game, sizeof game);
        if (fl::active(KILN_RULES_HOOK_FALL_SPEED)) {
            fl::FallLimitTap::trigger_for_test(f);
        } else {
            auto ev = fl::FallLimitTap::ModifyEvent::from_regs_(&f, 0);
            fl::hk_limit(ev);
            ev.flush_(&f);
        }
        float out = 0.0f;
        std::memcpy(&out, f.xmm6.bytes, sizeof out);
        return out;
    };
    auto gravity = [&](float game) {
        std::memcpy(f.xmm6.bytes, &game, sizeof game);
        auto ev = fl::GlideGravTap::ModifyEvent::from_regs_(&f, 0);
        fl::gravity(ev);
        ev.flush_(&f);
        float out = 0.0f;
        std::memcpy(&out, f.xmm6.bytes, sizeof out);
        return out;
    };
    auto slow = kDefault;
    slow.fall_speed = 0.5f;
    set_rule(3, &slow);
    check(gravity(20.0f) == 20.0f, "before its hook is placed the falling gravity stays the game's (the shapes stay whole)");
    // rules.cpp arms the glider's gravity tap lazily (sync_rule_hooks; the host stub arms it with the rule kind)
    check(kiln_rules_bridge::fall_gravity_armed(), "a fall-speed rule arms the glider's gravity tap");
    g_grav_armed.store(false);  // not armed yet (the tick ran first), or its subscription failed (drop_glide)
    check(fl::tick() == 0 && !fl::active(KILN_RULES_HOOK_FALL_SPEED) && g_gf.attempts.load() == attempts_at_boot + 1,
          "without the falling gravity armed the top-speed hook is not placed (and not marked tried)");
    check(top(40.0f) == 40.0f, "without the falling gravity armed the top speed stays the game's");
    g_grav_armed.store(true);
    check(fl::tick() == 0 && fl::active(KILN_RULES_HOOK_FALL_SPEED) && g_gf.attempts.load() == attempts_at_boot + 2,
          "the first rule set with a fall speed: the next tick places the top-speed hook");
    const uint64_t falls = fl::falls();
    check(top(40.0f) == 20.0f && fl::falls() == falls + 1, "the rule's player falls at half the game's top speed (counted)");
    g_grav_armed.store(false);  // the glider's gravity tap dropped at runtime (rules.cpp drop_glide)
    check(top(40.0f) == 40.0f && fl::falls() == falls + 1,
          "the falling gravity dropped after placement: the placed top-speed hook leaves the game's fall whole");
    g_grav_armed.store(true);
    check(gravity(20.0f) == 10.0f, "and with half the game's falling gravity");
    velocity[1] = 3.0f;
    check(gravity(20.0f) == 20.0f, "rising: the game's gravity (a jump is as high as before)");
    velocity[1] = -5.0f;
    actor.gliding = true;
    check(top(40.0f) == 40.0f && gravity(20.0f) == 20.0f, "gliding: the fall is GlideSink's, not FallSpeed's");
    actor.gliding = false;
    fe = 4;
    check(top(40.0f) == 40.0f && gravity(20.0f) == 20.0f, "another player (no rules): the game's fall");
    fe = 3;
    slow.fall_speed = 3.0f;
    set_rule(3, &slow);
    check(top(40.0f) == 120.0f && gravity(20.0f) == 60.0f, "a factor above 1 falls faster");
    slow.fall_speed = 0.0f;
    set_rule(3, &slow);
    check(top(40.0f) == 0.0f && gravity(20.0f) == 0.0f, "0: no falling (no falling gravity, no top speed)");
    void* none = nullptr;
    std::memcpy(rbp - 0x28, &none, sizeof none);
    check(top(40.0f) == 40.0f, "no Actor: the game's top speed");
    std::memcpy(rbp - 0x28, &ap, sizeof ap);
    std::memcpy(rbp - 0x31, &none, sizeof none);
    check(gravity(20.0f) == 20.0f, "no Velocity: the game's gravity");
    std::memcpy(rbp - 0x31, &vp, sizeof vp);
    store(g_local, &slow);
    set_rule(3, nullptr);
    local = 9;
    fe = 9;
    check(top(40.0f) == 0.0f, "a joined client's prediction falls by the local player's rules");
    local = 0;
    store(g_local, nullptr);
    check(!kiln_rules_bridge::any_fall_speed() && top(40.0f) == 40.0f, "every fall rule revoked: the exact count is 0, the game's fall");

    // a fault in a game function counts and the game's value stands
    set_rule(3, &noglider);
    slow.fall_speed = 0.5f;
    set_rule(4, &slow);
    throw_lookup = true;
    const uint64_t faults = fl::faults();
    e = 3;
    fe = 4;
    check(answer(1) == 0xabcd01 && top(40.0f) == 40.0f && fl::faults() == faults + 2, "a fault counts and the game's value stands");
    throw_lookup = false;
    set_rule(3, nullptr);
    set_rule(4, nullptr);

    // a hook that fails when it is placed leaves its rule off, tried once
    off.clear();
    fl::g_subs.glider.reset();
    fl::g_subs.fall.reset();
    g_gf.rebuild();
    check(fl::install(&api, 0, true, off) == (KILN_RULES_HOOK_NO_GLIDER | KILN_RULES_HOOK_FALL_SPEED) &&
              !fl::active(KILN_RULES_HOOK_NO_GLIDER) && !fl::active(KILN_RULES_HOOK_FALL_SPEED),
          "a second install starts unplaced again");
    g_gf.fail_all = true;
    set_rule(3, &noglider);
    set_rule(4, &slow);
    check(fl::tick() == (KILN_RULES_HOOK_NO_GLIDER | KILN_RULES_HOOK_FALL_SPEED) && fl::tick() == 0 &&
              !fl::active(KILN_RULES_HOOK_NO_GLIDER) && !fl::active(KILN_RULES_HOOK_FALL_SPEED),
          "hooks that fail when their rule first asks leave those rules off (reported once), tried once");
    g_gf.fail_all = false;
    set_rule(3, nullptr);
    set_rule(4, nullptr);

    // since 0.2.0-dev.32.16 two world ticks may ask (the server world's, and a joined game's client world's): whichever
    // asks first places each hook, once, also when both ask at the same moment
    {
        int twice = 0;
        set_rule(3, &noglider);  // one rule: one install per round
        for (int round = 0; round < 200; ++round) {
            off.clear();
            fl::g_subs.glider.reset();
            fl::g_subs.fall.reset();
            g_gf.rebuild();
            fl::install(&api, 0, true, off);
            const int before = g_gf.attempts.load();
            std::atomic<int> waiting{2};
            auto tick = [&] {
                waiting.fetch_sub(1);
                while (waiting.load() != 0) {
                }
                fl::tick();
            };
            std::thread a(tick), b(tick);
            a.join();
            b.join();
            if (g_gf.attempts.load() - before != 1 || !fl::active(KILN_RULES_HOOK_NO_GLIDER)) ++twice;
        }
        check(twice == 0, "two world ticks at once: the late hook is placed exactly once (200 rounds)");
        set_rule(3, nullptr);
    }
    std::printf("falls hook: %d failure(s)\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
