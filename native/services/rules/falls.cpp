// SPDX-License-Identifier: MIT
// gate: binder playerState (rules.noGlider, rules.fallSpeed: the glider's eligibility and the character's fall)
// kiln.rules' NoGlider and FallSpeed (features rules.no_glider, rules.fall_speed; docs/re/rules.md 7.2 and 7.3;
// docs/kiln/services/rules.md "No glider, fall speed").
//
//  - NoGlider: player_can_trigger_glider (server and client, no host-only bit, so a client's prediction runs it too)
//    works out each step whether the player may open the glider (the glider in the slot, the skill, the ground below)
//    and, when that differs from PlayerState's CanTriggerGlider bit, marks PlayerState written and flips the bit. One
//    mid hook where the answer is in cl (rules/GliderAllowed; rbx = the ProgramContext) makes it "no" for an entity
//    whose rules carry KILN_RULES_NO_GLIDER: the game's own code then clears the bit the game's way (written, so it
//    replicates). Nothing else is written; with the rule gone the next step's answer is the game's again.
//  - FallSpeed: gravity_apply_velocity_actor picks the falling gravity (xmm6, at the glider's gravity site in rules.cpp:
//    gravity() below) and later holds the velocity's y to minus a top falling speed (xmm6 at rules/FallLimit). Both are
//    scaled by the entity's fall_speed while it is not gliding (fall_math.h). rdi = the ProgramContext; the Actor at
//    [rbp + (int8)grav.actor], the Velocity at [rbp + (int8)grav.velocity] (its y at velocity.y).
//
// Rules are keyed on the entity as the glider's are (rules.cpp glide_rules): the server world's per-entity rules, else
// the local player's for the local player (a joined client's prediction). The hooks go in late, as glider steering's
// (steer.cpp): on the tick after the first world on which some rule set carries the rule (the server world's tick; since
// 0.2.0-dev.32.16 also a joined game's client world tick, where no server world steps); until then the game's code is
// untouched (other loaders patch these programs' iterator calls; Kiln's sites are elsewhere in them). Every body runs
// under a structured-exception guard: a fault counts, and the game's value stands.
#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

#include "creative.h"
#include "fall_math.h"
#include "game_functions/rules.g.h"
#include "game_functions/world.g.h"

namespace kiln_rules_falls {
namespace {

namespace gf = kiln::gate::functions;
using GliderTap = gf::rules::playerCanTriggerGlider::tap_gliderAllowed;
using FallLimitTap = gf::rules::gravityApplyVelocityActor::tap_fallLimit;
using GlideGravTap = gf::rules::gravityApplyVelocityActor::tap_glideGravity;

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

struct Layout {
    int64_t actor = 0;       // gravity_apply_velocity_actor: rbp + (int8)this holds the Actor*
    int64_t velocity = 0;    // rbp + (int8)this holds the Velocity*
    int64_t velocity_y = 0;  // the velocity's y (the game's own read of it)
} L;

// One late hook: resolved at boot, placed on the tick thread once a rule set asks for its rule.
struct Late {
    const char* name;  // for the log and status
    const char* site_name;
    uintptr_t site = 0;
    std::atomic<bool> ready{false}, tried{false}, active{false};
};
Late g_glider{"no glider", "rules/GliderAllowed"};
Late g_fall{"fall speed", "rules/FallLimit"};
struct Subs {
    gf::Subscription glider;
    gf::Subscription fall;
};
Subs& g_subs = *new Subs();
std::atomic<bool> g_world{false};

struct Stats {
    std::atomic<uint64_t> blocked{0}, falls{0}, faults{0};
} S;
std::atomic<bool> g_told_glider{false}, g_told_fall{false};

void* slot(void* rbp, int64_t disp) {
    return *reinterpret_cast<void* const*>(reinterpret_cast<uintptr_t>(rbp) + static_cast<int8_t>(disp));
}

// player_can_trigger_glider, where its answer is in cl: rbx = the ProgramContext.
void glider_body(GliderTap::ModifyEvent& ev) {
    if (!kiln_rules_bridge::any_no_glider()) return;  // no snapshot carries the rule now
    if (ev.canTrigger == 0) return;  // kiln-game-value: not a game value: cl, the low byte of rcx (the game already says no)
    KilnRulesPlayer r;
    if (!kiln_rules_bridge::program_rules(ev.programCtx, &r) || !(r.flags & KILN_RULES_NO_GLIDER)) return;
    ev.canTrigger = 0;  // kiln-game-value: not a game value: cl = 0, "may not open the glider"
    S.blocked.fetch_add(1, std::memory_order_relaxed);
    if (!g_told_glider.exchange(true)) logf(KILN_LOG_INFO, "no glider: first step a player's glider was kept closed");
}

// gravity_apply_velocity_actor at its top falling speed: xmm6 = that speed (positive), rdi = the ProgramContext.
void limit_body(FallLimitTap::ModifyEvent& ev) {
    // the top speed only with its falling gravity (the glider's gravity tap, armed lazily and dropped should it fail):
    // the top speed alone would change the fall's shape
    if (!kiln_rules_bridge::any_fall_speed() || !kiln_rules_bridge::fall_gravity_armed()) return;
    void* actor = slot(ev.frameBase, L.actor);
    if (!actor || kiln_rules_bridge::actor_gliding(actor)) return;  // a glider's sink is GlideSink's
    KilnRulesPlayer r;
    if (!kiln_rules_bridge::program_rules(ev.programCtx, &r)) return;
    float top = ev.topFallSpeed;
    if (!kiln_fall::limit(r.fall_speed, &top)) return;
    ev.topFallSpeed = top;
    S.falls.fetch_add(1, std::memory_order_relaxed);
    if (!g_told_fall.exchange(true))
        logf(KILN_LOG_INFO, "fall speed: first step a player fell at x%.3g of the game's speed", static_cast<double>(r.fall_speed));
}

void hk_glider(GliderTap::ModifyEvent& ev) {
    __try {
        glider_body(ev);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        S.faults.fetch_add(1, std::memory_order_relaxed);
    }
}

void hk_limit(FallLimitTap::ModifyEvent& ev) {
    __try {
        limit_body(ev);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        S.faults.fetch_add(1, std::memory_order_relaxed);
    }
}

// Places one late hook when its rule is in some snapshot: 1 placed, -1 failed (it stays off), 0 nothing to do.
template <typename Tap, typename Handler>
int place(Late& h, gf::Subscription& sub, bool wanted, Handler&& fn) {
    // tried once, by whichever world's tick asks first (the server world's, or a joined game's client world's)
    if (!h.ready.load(std::memory_order_relaxed) || !wanted || h.tried.exchange(true)) return 0;
    const auto rva = static_cast<unsigned long long>(h.site - reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)));
    sub = Tap::modify(g_owner, std::forward<Handler>(fn), 0, 0, h.site_name);
    if (!sub) {
        logf(KILN_LOG_ERROR, "%s: hooking %s at rva 0x%llx failed; the rule stays off", h.name, h.site_name, rva);
        return -1;
    }
    h.active.store(true);
    logf(KILN_LOG_INFO, "%s: %s at rva 0x%llx hooked (a rule set asked for it)", h.name, h.site_name, rva);
    return 1;
}

}  // namespace

// gravity_apply_velocity_actor's falling gravity, for an actor that is not gliding (rules.cpp's gravity hook calls this
// inside its own guard): xmm6 = the gravity the game picked, rdi = the ProgramContext.
void gravity(GlideGravTap::ModifyEvent& ev) {
    if (!g_fall.active.load(std::memory_order_relaxed) || !kiln_rules_bridge::any_fall_speed()) return;
    void* actor = slot(ev.frameBase, L.actor);
    if (!actor || kiln_rules_bridge::actor_gliding(actor)) return;  // the caller checks too: a glider's sink stays GlideSink's
    const auto* v = static_cast<const uint8_t*>(slot(ev.frameBase, L.velocity));
    if (!v) return;
    KilnRulesPlayer r;
    if (!kiln_rules_bridge::program_rules(ev.programCtx, &r)) return;
    float vy = 0.0f, g = ev.gravity;
    std::memcpy(&vy, v + L.velocity_y, sizeof vy);
    if (kiln_fall::gravity(vy, r.fall_speed, &g)) ev.gravity = g;
}

uint32_t install(const KilnApi* api, KilnOwner owner, bool glide, std::string& off) {
    g_api = api;
    g_owner = owner;
    if (!gf::bound() && api) gf::bind_from(api);
    uint32_t bits = 0;
    auto note = [&off](const std::string& s) { off += (off.empty() ? "" : ", ") + s; };
    g_subs.glider.reset();
    g_subs.fall.reset();
    for (Late* h : {&g_glider, &g_fall}) {
        h->ready.store(false);
        h->tried.store(false);
        h->active.store(false);
        h->site = 0;
    }
    const bool has_entity = gf::world::currentEntityId::is_resolved();
    if (feat("rules.no_glider") && (g_glider.site = GliderTap::address()) != 0 && has_entity) {
        g_glider.ready.store(true);
        bits |= KILN_RULES_HOOK_NO_GLIDER;
    } else {
        note("no glider (rules.no_glider)");
    }
    // the falling gravity rides on the glider's gravity hook: without it the top speed alone would change the fall's shape
    if (glide && feat("rules.fall_speed") && (g_fall.site = FallLimitTap::address()) != 0 && has_entity &&
        cst("rules/grav.actor", &L.actor) && cst("rules/grav.velocity", &L.velocity) && cst("rules/velocity.y", &L.velocity_y)) {
        g_fall.ready.store(true);
        bits |= KILN_RULES_HOOK_FALL_SPEED;
    } else {
        note(glide ? "fall speed (rules.fall_speed)" : "fall speed (needs the glider's gravity hook)");
    }
    if (bits)
        logf(KILN_LOG_INFO, "no glider %s, fall speed %s (each hooked when a rule set first asks for it)",
             (bits & KILN_RULES_HOOK_NO_GLIDER) ? "available" : "OFF", (bits & KILN_RULES_HOOK_FALL_SPEED) ? "available" : "OFF");
    return bits;
}

void world_started() { g_world.store(true, std::memory_order_relaxed); }

uint32_t tick() {
    if (!g_world.load(std::memory_order_relaxed)) return 0;
    uint32_t failed = 0;
    if (place<GliderTap>(g_glider, g_subs.glider, kiln_rules_bridge::any_no_glider(), &hk_glider) < 0)
        failed |= KILN_RULES_HOOK_NO_GLIDER;
    // FallLimit once its falling gravity is armed too (rules.cpp arms it when the rule set lands; never after it failed)
    if (place<FallLimitTap>(g_fall, g_subs.fall,
                            kiln_rules_bridge::any_fall_speed() && kiln_rules_bridge::fall_gravity_armed(), &hk_limit) < 0)
        failed |= KILN_RULES_HOOK_FALL_SPEED;
    return failed;
}

bool active(uint32_t bit) {
    if (bit == KILN_RULES_HOOK_NO_GLIDER) return g_glider.active.load(std::memory_order_relaxed);
    if (bit == KILN_RULES_HOOK_FALL_SPEED) return g_fall.active.load(std::memory_order_relaxed);
    return false;
}
uint64_t blocked() { return S.blocked.load(std::memory_order_relaxed); }
uint64_t falls() { return S.falls.load(std::memory_order_relaxed); }
uint64_t faults() { return S.faults.load(std::memory_order_relaxed); }

}  // namespace kiln_rules_falls
