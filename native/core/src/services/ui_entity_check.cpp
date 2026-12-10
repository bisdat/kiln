// SPDX-License-Identifier: MIT
// gate: binder gameplay (kiln.ui.entitycheck: the game's own interaction checks run for a player and an entity on the
// server, read only: the query's candidate test called from the game's query update, the press's lock rules with its
// helpers, the press's sequence decoded for the screen it opens; nothing is written; DESIGN 8.1 G15)
// kiln.ui.entitycheck v1 (abi/services/kiln_ui_entity_check.h, since 0.2.0-dev.32.3; EMBER #14d v2): the server's yes or
// no before a client opens a storage chest, a factory or a Flame Altar screen for its player; since 0.2.0-dev.32.17 also
// an altar's subpages (the altar's checks: the press opens the altar, the page is reached from it) and an NPC's or a
// station's crafting screen (parts 1 and 2, and Kiln's protection; not part 3: an NPC's press opens its dialog, the
// client sees the crafting menu drawn itself). The rules over CheckEnv
// (host test: native/core/tests/ui_entity_check_test.cpp); the game's side: ui_entity_check_service.cpp. Evidence:
// sigdb/symbols/server.d/ui-entity-check.json (and client.d for hosted worlds; native/services/ui/tests/
// ui_entity_check_sigdb_test.py), docs/re/game-ui.md "Entity screens v2".
//
// A check (player, target, kind) is decided in three parts, every one the game's own:
//   1. target selection, in the game's code: the query update's mid hook (ui/EntityCheckQueryHook, right after the
//      player's permission byte) calls the game's candidate test (ui/EntityCheckCandidate) for a pending target of the
//      player it iterates, with the update's own block [rbp+block] and permission byte. A second mid hook at the
//      candidate test's first geometry instruction (ui/EntityCheckGeometry), active only during Kiln's call (a thread
//      flag), records "every rule passed" and resumes at the test's refusal exit (ui/EntityCheckRefusal): the range,
//      view and occlusion tests never run for Kiln (no distance limit, as v1). Out 0x1e without that flag is the building
//      spark; 6 without it a rule's refusal.
//      For crafting only (kiln#181), a third hook at ui/EntityCheckOffered's conditional jump clears ZF during Kiln's
//      candidate call: the prompt's isOffered byte is not required. The preceding null-offer check and every other
//      candidate rule still run. Neither hook changes the game's own candidate calls or any component bytes.
//   2. the press's lock rules, on the server tick after that step, copied from ui/EntityCheckLock and calling its own
//      helpers with its own arguments: no InteractionLock template, no DynamicInteractionLock or a destroyed one: no lock
//      rule; a required item never used refuses (the game pays it on acceptance; an open pays nothing); the buff lock
//      (the player's BuffContainer), the permission (PlayerPermissions with the server's BasicPlayerInfos), the daytime
//      lock (the Daytime singleton), the toggle lock (with a ServerToggleState: on and not extinguished), the water lock
//      (DynamicIsInWaterCheck missing or set).
//   3. the screen: the sequence the press would play (the offer's override or default; unlocked with no item pending,
//      the lock's successfulAttempt through GuidToSeq) looked up in the server's ActionSequenceRegistry, every track's
//      events walked as the client's actor_client_play and the event walker do; the kind's screen must be the only one
//      its OpenHudScreen events name (22, 28, 12; an altar page: 12).
//   4. since 0.2.0-dev.32.17, Kiln's protection (kiln.gameplay.protect host_denies with Interact, where it runs): a
//      protected object or a zone at the entity that denies the player Interact refuses (WHY_PROTECTED), as it declines
//      the player's own press. Without kiln.gameplay nothing more is checked.
// done() runs on the server tick thread, never inside the game's step; a fault of the game's code Kiln calls turns it
// off for the session (open checks end NOT_CONFIRMED).
#include "ui_entity_check.h"
#include "game_functions/ui.g.h"
#if defined(_WIN32)
#include "game_functions_host.h"
#endif

#include <algorithm>
#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <deque>
#include <iterator>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace kiln::entitycheck {
namespace {

constexpr const char* kFeature = "ui.entity_check";
constexpr const char* kQueryLabel = "ui.entity_check/QueryHook";
constexpr const char* kGeometryLabel = "ui.entity_check/Geometry";
constexpr const char* kOfferedLabel = "ui.entity_check/Offered";
// ui_entity_check_sigdb_test.py checks every value below against the exe bytes. The track and event layout, the
// spark code and the helpers' enable flags are the build's sigdb values since 0.2.0-dev.32.16 (Layout below).
constexpr uint32_t kOpenHudType = 0x30f29e01, kOpenHudScreen = 0x60;  // the OpenHudScreen event; its screen byte
constexpr uint8_t kRefusedOut = 6;  // the candidate test's rules' refusal (ui/EntityCheckRefusal's pattern pins it)
// bounds of the walk (data is never trusted): a longer sequence is refused, never judged on the part walked
constexpr uint32_t kTracksMax = 64, kEventsMax = 4096;
// the largest track or event stride the walk steps by (sigdb's are 0x48 and 12 on every measured build)
constexpr int64_t kStrideMax = 0x1000;  // kiln-game-value: not a game value: a bound on sigdb's values
constexpr uint8_t kHudChest = 22, kHudFactory = 28, kHudAltar = 12;

// What Kiln reads from sigdb on the running build, in Layout::f's order. ui/entity_check.block is the raw disp8 of the
// query update's lea rdx,[rbp+block] (sigdb has no signed 8-bit capture): Layout::block() sign-extends it.
constexpr const char* kFieldNames[] = {
    "ui/entity_check.player",          "ui/entity_check.perm",           "ui/entity_check.block",
    "ui/entity_check.offer_offered",   "ui/entity_check.offer_override", "ui/entity_check.offer_default",
    "ui/entity_check.lock_item",       "ui/entity_check.dyn_used",       "ui/entity_check.lock_permission",
    "ui/entity_check.toggle_extinguished", "ui/entity_check.lock_water", "ui/entity_check.lock_success",
    "ui/entity_check.seq_tracks",      "ui/entity_check.seq_count",
    // since 0.2.0-dev.32.16: the buff and daytime helpers' enable flags (their own bodies), the candidate test's spark
    // code (ui/EntityCheckSpark), the sequence's track stride (fixed: only ui/EntityCheckTracks' addressing scale holds
    // it) and the event walk's layout (ui/EntityCheckEventWalk: a track's event count, an event's payload, its stride)
    "ui/entity_check.buff_enable",     "ui/entity_check.daytime_enable", "ui/entity_check.spark_out",
    "ui/entity_check.track_stride",    "ui/entity_check.track_event_count", "ui/entity_check.event_payload",
    "ui/entity_check.event_stride"};
constexpr size_t kFieldCount = std::size(kFieldNames);

// The builds the hooks' sites, the candidate test's layout and the press's rules were measured on, by static analysis
// of each exe (docs/re/game-ui.md "Entity screens v2"), are data: the feature's measured-build qualification in sigdb
// (server.d/ui-entity-check.json; client.d/ui-entity-check.json for a hosting client, with the client's evidence of the
// screen a sequence opens), each build with every value measured there (sigdb::qualified: the running build must be one
// of them and each value sigdb resolves must be its own build's, never another's). Matching signatures alone never
// qualify a build; a new build is one more entry there, measured (ui_entity_check_sigdb_test.py checks the entries
// against the exes).

struct Layout {
    uintptr_t hook = 0, candidate = 0, geometry = 0, offered_hook = 0, refusal = 0, buff = 0, toggle = 0, daytime = 0,
              perms = 0, guid = 0, sequence = 0;
    int64_t f[kFieldCount] = {};
    int64_t player() const { return f[0]; }
    int64_t perm() const { return f[1]; }
    int64_t block() const { return static_cast<int8_t>(static_cast<uint8_t>(f[2])); }  // the iterator block, rbp-relative
    int64_t offered() const { return f[3]; }
    int64_t override_seq() const { return f[4]; }
    int64_t default_seq() const { return f[5]; }
    int64_t item() const { return f[6]; }
    int64_t used() const { return f[7]; }
    int64_t permission() const { return f[8]; }
    int64_t extinguished() const { return f[9]; }
    int64_t water() const { return f[10]; }
    int64_t success() const { return f[11]; }
    int64_t tracks() const { return f[12]; }
    int64_t count() const { return f[13]; }
    int64_t buff_enable() const { return f[14]; }
    int64_t daytime_enable() const { return f[15]; }
    int64_t spark_out() const { return f[16]; }
    int64_t track_stride() const { return f[17]; }
    int64_t track_event_count() const { return f[18]; }
    int64_t event_payload() const { return f[19]; }
    int64_t event_stride() const { return f[20]; }
    // The walk's reads fit what it walks: a track {+0 self-relative events (4), +track_event_count count (4)}, an event
    // {+0 type (4), +event_payload self-relative payload (4)}; flags inside the lock template's reach; a byte's spark
    // code; each stride a record's size the walk can step by (kTracksMax / kEventsMax steps stay inside the sequence's
    // reach, never a wrapped address). Checked after the qualification (each value is already the build's measured one).
    bool fits() const {
        const auto field = [](int64_t at, int64_t size, int64_t whole) { return at >= 4 && at + size <= whole; };
        return track_stride() <= kStrideMax && event_stride() <= kStrideMax &&
               field(track_event_count(), 4, track_stride()) && field(event_payload(), 4, event_stride()) &&
               buff_enable() >= 0 && buff_enable() < 0x1000 && daytime_enable() >= 0 && daytime_enable() < 0x1000 &&
               spark_out() >= 0 && spark_out() <= 0xff;
    }
};
Layout g_l;  // written before the hooks are published

constexpr uint32_t fnv(std::string_view s) {
    uint32_t h = 0x811c9dc5u;
    for (char c : s) h = (h ^ static_cast<uint8_t>(c)) * 0x1000193u;
    return h;
}
// The components' type hashes: FNV-1a 32 of "keen::ecs::<name>", the names the press's access lists give.
constexpr uint32_t kOffer = fnv("keen::ecs::InteractionOfferRuntime"), kLock = fnv("keen::ecs::InteractionLock"),
                   kDynLock = fnv("keen::ecs::DynamicInteractionLock"), kBuffs = fnv("keen::ecs::BuffContainer"),
                   kToggle = fnv("keen::ecs::ServerToggleState"), kWater = fnv("keen::ecs::DynamicIsInWaterCheck");
static_assert(kLock == 0xfba1f222u && kOffer == 0x78ee0f23u && kDynLock == 0x7cd057a3u);

struct Check {
    uint64_t id = 0;
    KilnOwner owner = 0;
    KilnUiEntityCheckDoneFn done = nullptr;
    void* user = nullptr;
    uint32_t player = 0, target = 0, kind = 0;
    uint32_t steps = 0;
    bool queried = false, passed = false, spark = false;
};
struct Ended {
    KilnOwner owner = 0;
    KilnUiEntityCheckDoneFn done = nullptr;
    void* user = nullptr;
    uint64_t id = 0;
    uint32_t why = 0;
    std::string reason;
};
struct State {
    std::mutex mu;  // everything below; never held while game code or a done callback runs
    std::deque<Check> pending;
    std::vector<Ended> ended;  // delivered at the next server tick (never inside the game's step)
    uint64_t next_id = 0;
    int ready = 0;  // 0: not decided, 1: on, -1: off for the session (reason)
    std::string reason;
};
State* g = new State;  // never destroyed: the game's step may run while the process ends

std::mutex g_install_mu;
bool g_tick = false, g_install_requested = false;
std::atomic<bool> g_on{false};      // all three hooks are in
std::atomic<bool> g_waiting{false};  // a check waits for its player's query (the query hook's early out)
thread_local bool t_kiln = false, t_passed = false, t_crafting = false;  // Kiln's own candidate call on this thread

namespace gf = gate::functions;

const KilnGateFunctionsApi* entitycheck_gf_api() noexcept {
    if (const KilnGateFunctionsApi* a = gf::bound()) return a;
#if defined(_WIN32)
    return gate::game_functions::table();
#else
    return nullptr;
#endif
}

struct EntityCheckGfSubs {
    gf::Subscription geometry;
    gf::Subscription offered;
    gf::Subscription query;
};
EntityCheckGfSubs& entitycheck_gf_subs() {
    static auto* s = new EntityCheckGfSubs();
    return *s;
}

void logf(int level, const char* fmt, ...) {
    if (!env().log) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    env().log(level, buf);
}

template <class T>
bool rd(uintptr_t at, T* out) {
    return at && env().read && env().read(out, at, sizeof(T));
}

void refresh_waiting_locked() {
    g_waiting.store(std::any_of(g->pending.begin(), g->pending.end(), [](const Check& c) { return !c.queried; }),
                    std::memory_order_release);
}

// Off for the session (lock not held): every open check ends NOT_CONFIRMED with the reason, delivered at the next
// server tick (off may come from inside the game's step: a fault in the query hook).
void off(const std::string& why) {
    bool first = false;
    {
        std::lock_guard lk(g->mu);
        g_on.store(false, std::memory_order_release);
        first = g->ready >= 0;
        g->ready = -1;
        g->reason = why;
        for (const Check& c : g->pending)
            g->ended.push_back({c.owner, c.done, c.user, c.id, KILN_UI_ENTITY_SCREEN_WHY_NOT_CONFIRMED,
                                "the server's check is off: " + why});
        g->pending.clear();
        refresh_waiting_locked();
    }
    if (first) logf(KILN_LOG_ERROR, "ui.entity_check: the server's check before entity screens is off: %s", why.c_str());
}

bool refuse(const std::string& why) {
    {
        std::lock_guard lk(g->mu);
        if (g->ready < 0) return false;
        g->ready = -1;
        g->reason = why;
    }
    logf(KILN_LOG_WARN, "ui.entity_check: the server's check before entity screens is not available: %s", why.c_str());
    return false;
}

// The screen the press must open for `kind` (0: no screen test, or not a kind check() takes). An altar's page (since
// 0.2.0-dev.32.17) is reached from the altar's screen.
uint8_t hud_of(uint32_t kind) {
    return kind == KILN_UI_ENTITY_SCREEN_STORAGE_CHEST ? kHudChest
           : kind == KILN_UI_ENTITY_SCREEN_FACTORY     ? kHudFactory
           : kind >= KILN_UI_ENTITY_SCREEN_FLAME_ALTAR && kind <= KILN_UI_ENTITY_SCREEN_ALTAR_ITEM_PICKUP ? kHudAltar
                                                       : 0;
}
// since 0.2.0-dev.32.17: the two crafting kinds (no screen test)
bool crafting(uint32_t kind) {
    return kind == KILN_UI_ENTITY_SCREEN_NPC_CRAFTING || kind == KILN_UI_ENTITY_SCREEN_STATION_CRAFTING;
}
// The kinds check() takes (status().screens): bits 1..10.
constexpr uint32_t kKinds = ((1u << (KILN_UI_ENTITY_SCREEN_ALTAR_ITEM_PICKUP + 1)) - 1) & ~1u;
bool takes(uint32_t kind) { return kind < 32 && (kKinds & (1u << kind)) != 0; }
static_assert(KILN_UI_ENTITY_SCREEN_ALTAR_ITEM_PICKUP == 10 && kKinds == 0x7FEu);

// ---- the game's query update (the server world's step; any of its threads) ----

void on_geometry_impl(uint64_t* next_ip) {
    if (!t_kiln) return;  // the game's own candidates go on into their geometry
    t_passed = true;      // every rule before this instruction passed
    *next_ip = g_l.refusal;  // resume at the rules' refusal exit: the test returns through its own epilogue
}

void on_offered_impl(uint64_t* flags) {
    if (t_kiln && t_crafting) *flags &= ~uint64_t{0x40};
}

void on_query_impl(uintptr_t rbp) {
    if (!g_on.load(std::memory_order_acquire) || !g_waiting.load(std::memory_order_acquire) || t_kiln) return;
    uint32_t player = 0;
    uint8_t perm = 0;
    if (!rd(rbp + static_cast<uintptr_t>(g_l.player()), &player) ||
        !rd(rbp + static_cast<uintptr_t>(g_l.perm()), &perm) || !player)
        return;
    std::vector<Check> todo;  // this player's checks, including the kind for the offer-branch hook
    {
        std::lock_guard lk(g->mu);
        for (const Check& c : g->pending)
            if (!c.queried && c.player == player) todo.push_back(c);
    }
    for (const Check& pending : todo) {
        // the game writes +0..+0x14 of it (ui/EntityCheckRefusal's and ui/EntityCheckSpark's patterns pin each store)
        // kiln-game-value: not a game value: Kiln's buffer, larger than the candidate test's out record
        uint8_t out[0x20] = {};
        t_kiln = true;
        t_passed = false;
        t_crafting = crafting(pending.kind);
        bool ok = false;
        try {
            ok = env().call_candidate &&
                 env().call_candidate(g_l.candidate, out, rbp + static_cast<uintptr_t>(g_l.block()), pending.target, perm);
        } catch (...) {
            ok = false;
        }
        const bool passed = t_passed;
        t_kiln = t_passed = t_crafting = false;
        if (!ok) {
            off("the game's interaction test faulted inside Kiln's call");
            return;
        }
        std::lock_guard lk(g->mu);
        for (Check& c : g->pending)
            if (c.id == pending.id) {
                c.queried = true;
                c.passed = passed;
                // kRefusedOut (6), or any other code: a rule's refusal
                c.spark = !passed && out[0] == static_cast<uint8_t>(g_l.spark_out());
            }
        refresh_waiting_locked();
    }
}

}  // namespace

void KILN_CALL on_geometry(KilnRegisters* r, void*) {
    uint64_t ip = r->rip;
    on_geometry_impl(&ip);
    r->rip = static_cast<uintptr_t>(ip);
}

// kiln#181: isOffered is the interaction prompt's state (its writer is scheduled only with PlayerInRange, and a
// pause/disabled prompt can clear it too), not a crafting-menu prerequisite. This hook is the candidate's JE just
// after its isOffered compare, after the separate null-offer check. Only a crafting request skips that one branch:
// clear the CPU's ZF, leaving the game's component, every other flag and all remaining candidate rules untouched.
void KILN_CALL on_offered(KilnRegisters* r, void*) {
    uint64_t fl = r->rflags;
    on_offered_impl(&fl);
    r->rflags = static_cast<uintptr_t>(fl);
}

void KILN_CALL on_query(KilnRegisters* r, void*) { on_query_impl(r->rbp); }

namespace {

// ---- the decision, on the server tick after the step ----

struct Verdict {
    uint32_t why = KILN_UI_ENTITY_SCREEN_WHY_NONE;
    std::string reason;
};
Verdict no(uint32_t why, std::string reason) { return {why, std::move(reason)}; }

// The OpenHudScreen screens of every track of the sequence `res` (false: unreadable data, or longer than the walk's
// bounds: an event past them could open another screen).
bool screens_of(uintptr_t res, std::vector<uint8_t>* out) {
    int32_t rel = 0;
    uint32_t count = 0;
    if (!rd(res + static_cast<uintptr_t>(g_l.tracks()), &rel) || !rd(res + static_cast<uintptr_t>(g_l.count()), &count))
        return false;
    if (!rel || !count) return true;
    if (count > kTracksMax) return false;
    const uintptr_t tracks = res + static_cast<uintptr_t>(g_l.tracks()) + static_cast<intptr_t>(rel);
    for (uint32_t k = 0; k < count; ++k) {
        const uintptr_t track = tracks + static_cast<uintptr_t>(k) * static_cast<uintptr_t>(g_l.track_stride());
        int32_t erel = 0;
        uint32_t n = 0;
        if (!rd(track, &erel) || !rd(track + static_cast<uintptr_t>(g_l.track_event_count()), &n)) return false;
        if (!erel || !n) continue;
        if (n > kEventsMax) return false;
        const uintptr_t events = track + static_cast<intptr_t>(erel);
        for (uint32_t j = 0; j < n; ++j) {
            const uintptr_t ev = events + static_cast<uintptr_t>(j) * static_cast<uintptr_t>(g_l.event_stride());
            uint32_t type = 0;
            int32_t prel = 0;
            uint8_t screen = 0;
            if (!rd(ev, &type)) return false;
            if (type != kOpenHudType) continue;
            const uintptr_t payload = ev + static_cast<uintptr_t>(g_l.event_payload());  // self-relative
            if (!rd(payload, &prel) || !prel) return false;
            if (!rd(payload + static_cast<intptr_t>(prel) + kOpenHudScreen, &screen)) return false;
            out->push_back(screen);
        }
    }
    return true;
}

// The game's target selection, from its own test; then (since 0.2.0-dev.32.17) Kiln's protection, as for the press.
Verdict selected(const Check& c) {
    if (!c.passed)
        return no(KILN_UI_ENTITY_SCREEN_WHY_NOT_CONFIRMED,
                  c.spark ? "the player flies the building spark: the game offers no interaction then"
                          : "the game's interaction checks refuse this entity for the player (a knowledge lock, an NPC's "
                            "dialogue condition, a verb, its collider or a permission rule)");
    uint32_t object = 0, zone = 0;
    if (env().protect_denies && env().protect_denies(c.player, c.target, &object, &zone)) {
        char text[160];
        if (object)
            std::snprintf(text, sizeof text, "Kiln's protection refuses the player this entity (protected object %u)",
                          object);
        else
            std::snprintf(text, sizeof text, "Kiln's protection refuses the player this entity (zone %u denies Interact)",
                          zone);
        return no(KILN_UI_ENTITY_SCREEN_WHY_PROTECTED, text);
    }
    return {};
}

Verdict decide(const Check& c, uintptr_t world) {
    CheckEnv& e = env();
    auto comp = [&](uint32_t hash, uint32_t entity) { return e.component ? e.component(world, hash, entity) : 0; };
    auto u8at = [](uintptr_t at) {
        uint8_t v = 0;
        return rd(at, &v) ? v : uint8_t{0};
    };
    // The press needs an active offer; crafting opens its menu directly, without playing the interaction.
    // Keep the component/liveness check for every kind, but not the prompt's proximity/state byte for crafting.
    const uintptr_t offer = comp(kOffer, c.target);
    if (!offer) return no(KILN_UI_ENTITY_SCREEN_WHY_NOT_OFFERED, "the entity offers no interaction (not in the server's world, or none)");
    if (!crafting(c.kind) && !u8at(offer + static_cast<uintptr_t>(g_l.offered())))
        return no(KILN_UI_ENTITY_SCREEN_WHY_NOT_OFFERED, "the entity offers no interaction now");
    // the press's lock rules
    const uintptr_t lock = e.template_component ? e.template_component(world, kLock, c.target) : 0;
    const uintptr_t dyn = comp(kDynLock, c.target);
    const bool rules = lock && dyn && !u8at(dyn);
    uint32_t item = 0;
    uint8_t used = 0;
    if (rules) {
        rd(lock + static_cast<uintptr_t>(g_l.item()), &item);
        used = u8at(dyn + static_cast<uintptr_t>(g_l.used()));
        if (item && !used)
            return no(KILN_UI_ENTITY_SCREEN_WHY_LOCKED,
                      "the entity's lock needs an item the player has not used on it yet (the game takes it when the "
                      "player opens the lock; a screen Kiln opens takes nothing)");
        bool locked = false;
        const uintptr_t buffs = comp(kBuffs, c.player);
        if (buffs) {
            if (!e.call_bool || !e.call_bool(g_l.buff, lock, buffs, &locked)) return no(0xFFFF, "the buff lock test");
        } else {
            locked = u8at(lock + static_cast<uintptr_t>(g_l.buff_enable())) != 0;  // no container to test it against
        }
        if (locked) return no(KILN_UI_ENTITY_SCREEN_WHY_LOCKED, "the entity's buff lock refuses the player");
        const uint8_t req = u8at(lock + static_cast<uintptr_t>(g_l.permission()));
        if (req) {
            uint8_t perm = 0;
            const uintptr_t infos = e.singleton ? e.singleton(world, "BasicPlayerInfos") : 0;
            if (infos && (!e.call_permissions || !e.call_permissions(g_l.perms, c.player, infos, &perm)))
                return no(0xFFFF, "the permission test");
            if ((perm & req) != req)
                return no(KILN_UI_ENTITY_SCREEN_WHY_NO_PERMISSION,
                          "the player's user group lacks the permission the entity's lock requires");
        }
        const uintptr_t day = e.singleton ? e.singleton(world, "g38_daytime::Daytime") : 0;
        if (day) {
            if (!e.call_bool || !e.call_bool(g_l.daytime, lock, day, &locked)) return no(0xFFFF, "the daytime lock test");
        } else {
            locked = u8at(lock + static_cast<uintptr_t>(g_l.daytime_enable())) != 0;
        }
        if (locked) return no(KILN_UI_ENTITY_SCREEN_WHY_LOCKED, "the entity's daytime lock refuses now");
        // the press tests the toggle lock only for an entity with a ServerToggleState (its own null test skips it)
        if (const uintptr_t st = comp(kToggle, c.target)) {
            const bool on = u8at(st) && !u8at(st + static_cast<uintptr_t>(g_l.extinguished()));
            if (!e.call_bool || !e.call_bool(g_l.toggle, lock, on ? 1 : 0, &locked))
                return no(0xFFFF, "the toggle lock test");
            if (locked) return no(KILN_UI_ENTITY_SCREEN_WHY_LOCKED, "the entity's toggle lock refuses now");
        }
        if (u8at(lock + static_cast<uintptr_t>(g_l.water()))) {
            const uintptr_t w = comp(kWater, c.target);
            if (!w || u8at(w)) return no(KILN_UI_ENTITY_SCREEN_WHY_LOCKED, "the entity's water lock refuses now");
        }
    }
    // the sequence the press would play, and the screens it opens (not for the crafting kinds)
    if (crafting(c.kind)) return selected(c);
    uint32_t seq = 0;
    rd(offer + static_cast<uintptr_t>(g_l.override_seq()), &seq);
    if (!seq) rd(offer + static_cast<uintptr_t>(g_l.default_seq()), &seq);
    if (rules && (!item || !used)) {
        uint8_t guid[16] = {};
        const uintptr_t at = lock + static_cast<uintptr_t>(g_l.success());
        if (e.read && e.read(guid, at, sizeof guid) && std::any_of(std::begin(guid), std::end(guid), [](uint8_t b) { return b; })) {
            if (!e.call_guid_to_seq || !e.call_guid_to_seq(g_l.guid, at, &seq)) return no(0xFFFF, "GuidToSeq");
        }
    }
    const uintptr_t registry = e.singleton ? e.singleton(world, "ActionSequenceRegistry") : 0;
    uintptr_t res = 0;
    if (seq && registry && (!e.call_sequence || !e.call_sequence(g_l.sequence, seq, registry, &res)))
        return no(0xFFFF, "the sequence lookup");
    if (!res) return no(KILN_UI_ENTITY_SCREEN_WHY_NOT_OFFERED, "the entity's interaction plays no sequence the server knows");
    std::vector<uint8_t> screens;
    if (!screens_of(res, &screens))
        return no(KILN_UI_ENTITY_SCREEN_WHY_NOT_CONFIRMED, "the interaction's sequence could not be read");
    const uint8_t want = hud_of(c.kind);
    if (screens.empty()) return no(KILN_UI_ENTITY_SCREEN_WHY_NOT_OFFERED, "the entity's interaction opens no screen");
    for (uint8_t s : screens)
        if (s != want) {
            char text[128];
            std::snprintf(text, sizeof text, "the entity's interaction opens another screen (%u, not %u)", s, want);
            return no(want == kHudAltar ? KILN_UI_ENTITY_SCREEN_WHY_NOT_AN_ALTAR : KILN_UI_ENTITY_SCREEN_WHY_NOT_OFFERED,
                      text);
        }
    return selected(c);
}

void install_on_tick();

}  // namespace

// The server tick after a step: the decisions, the bounded waits, every end once.
void on_server_tick(void*) {
    install_on_tick();
    std::vector<Check> ready;
    std::vector<Ended> out;
    {
        std::lock_guard lk(g->mu);
        out.swap(g->ended);  // ends from an off (also after it: its checks are the last)
        for (auto it = g->pending.begin(); g->ready >= 0 && it != g->pending.end();) {
            if (it->queried) {
                ready.push_back(*it);
                it = g->pending.erase(it);
            } else if (g_on.load(std::memory_order_acquire) && ++it->steps >= KILN_UI_ENTITY_CHECK_STEPS) {
                out.push_back({it->owner, it->done, it->user, it->id, KILN_UI_ENTITY_SCREEN_WHY_NOT_CONFIRMED,
                               "the game did not run the player's interaction checks in the wait (no such player in the "
                               "server's world, a teleport, or no step)"});
                it = g->pending.erase(it);
            } else {
                ++it;
            }
        }
        refresh_waiting_locked();
    }
    const uintptr_t world = env().world ? env().world() : 0;
    for (const Check& c : ready) {
        if (!g_on.load(std::memory_order_acquire)) {  // a fault below turned it off: Kiln calls the game no more
            out.push_back({c.owner, c.done, c.user, c.id, KILN_UI_ENTITY_SCREEN_WHY_NOT_CONFIRMED,
                           "the server's check faulted: off for this session"});
            continue;
        }
        Verdict v = world ? decide(c, world) : no(KILN_UI_ENTITY_SCREEN_WHY_NOT_CONFIRMED, "no server world now");
        if (v.why == 0xFFFF) {
            off("the game's " + v.reason + " faulted inside Kiln's call");
            out.push_back({c.owner, c.done, c.user, c.id, KILN_UI_ENTITY_SCREEN_WHY_NOT_CONFIRMED,
                           "the server's check faulted: off for this session"});
            continue;
        }
        out.push_back({c.owner, c.done, c.user, c.id, v.why, v.reason});
    }
    {
        std::lock_guard lk(g->mu);  // an off above queued the other open checks' ends
        for (Ended& e : g->ended) out.push_back(std::move(e));
        g->ended.clear();
    }
    for (const Ended& e : out) {
        if (env().owner_alive && !env().owner_alive(e.owner)) continue;  // revoked since: no call
        if (env().call_done && env().call_done(e.done, e.id, e.why, e.reason.c_str(), e.user)) continue;
        logf(KILN_LOG_WARN, "ui.entity_check: a done callback faulted (check %llu)", static_cast<unsigned long long>(e.id));
    }
}

namespace {

// ---- the hooks, once, on the server tick ----

bool ensure(std::string* why) {
    if (g_on.load(std::memory_order_acquire)) return true;
    std::lock_guard ik(g_install_mu);
    {
        std::lock_guard lk(g->mu);
        if (g->ready < 0) return *why = g->reason, false;
        if (g->ready > 0 && g_on.load(std::memory_order_acquire)) return true;
    }
    if (g_install_requested) return true;
    {
        std::string q;
        if (!env().qualified || !env().qualified(kFeature, &q))
            return *why = "the server's check is not measured on this game build: " +
                          (q.empty() ? std::string("no measured-build qualification") : q),
                   refuse(*why);
    }
    if (!env().feature_open || !env().feature_open(kFeature))
        return *why = "the sigdb feature ui.entity_check did not resolve on this game build", refuse(*why);
    if (!env().component || !env().template_component)
        return *why = "the core's GetComponent or GetTemplateComponent did not resolve on this game build", refuse(*why);
    Layout l;
    const std::pair<const char*, uintptr_t*> syms[] = {
        {"ui/EntityCheckQueryHook", &l.hook},     {"ui/EntityCheckCandidate", &l.candidate},
        {"ui/EntityCheckGeometry", &l.geometry},  {"ui/EntityCheckRefusal", &l.refusal},
        {"ui/EntityCheckOffered", &l.offered_hook},
        {"ui/EntityCheckBuffLock", &l.buff},      {"ui/EntityCheckToggleLock", &l.toggle},
        {"ui/EntityCheckDaytimeLock", &l.daytime}, {"ui/EntityCheckPermissions", &l.perms},
        {"ui/EntityCheckGuidToSeq", &l.guid},     {"ui/EntityCheckSequence", &l.sequence}};
    for (const auto& [name, out] : syms)
        if (!env().symbol || !env().symbol(name, out) || !*out)
            return *why = std::string(name) + " did not resolve", refuse(*why);
    // each helper Kiln calls (and the exit it resumes at) is the one the game's own code calls
    const std::pair<const char*, uintptr_t> twins[] = {
        {"ui/EntityCheckBuffLockCall", l.buff},       {"ui/EntityCheckToggleLockCall", l.toggle},
        {"ui/EntityCheckDaytimeLockCall", l.daytime}, {"ui/EntityCheckPermissionsCall", l.perms},
        {"ui/EntityCheckGuidToSeqCall", l.guid},      {"ui/EntityCheckCandidateCallee", l.candidate},
        {"ui/EntityCheckGeometryExit", l.refusal},    {"ui/EntityCheckOfferRefusal", l.refusal}};
    for (const auto& [name, want] : twins) {
        uintptr_t got = 0;
        if (!env().symbol || !env().symbol(name, &got) || got != want)
            return *why = std::string(name) + " is not the function Kiln would call", refuse(*why);
    }
    for (size_t i = 0; i < kFieldCount; ++i)  // each the running build's own measured value (the qualification above)
        if (!env().constant || !env().constant(kFieldNames[i], &l.f[i]))
            return *why = std::string(kFieldNames[i]) + " did not resolve", refuse(*why);
    if (!l.fits())
        return *why = "the measured layout of the press's sequences, lock flags or spark code is not one Kiln can read "
                      "(ui/entity_check.track_*, event_*, buff_enable, daytime_enable, spark_out)",
               refuse(*why);
    if (!g_tick) {
        if (!env().subscribe_tick || !env().subscribe_tick(&on_server_tick, nullptr))
            return *why = "no server tick for the server's check", refuse(*why);
        g_tick = true;
    }
    g_l = l;
    g_install_requested = true;
    return true;
}

void install_on_tick() {
    std::lock_guard ik(g_install_mu);
    if (!g_install_requested) return;
    g_install_requested = false;
    {
        std::lock_guard lk(g->mu);
        if (g->ready < 0) return;
    }
    // Both candidate hooks first: once the query hook asks, Kiln's call must skip only crafting's offer byte and
    // stop before the geometry. Without a Kiln call both hooks leave the game's own query alone.
    bool hooked = false;
    if (const KilnGateFunctionsApi* gf_api = entitycheck_gf_api()) {
        auto g_sub = gf::ui::entityCheckCandidate::tap_geometry::modify(
            gf_api, 0, [](gf::ui::entityCheckCandidate::tap_geometry::ModifyEvent& ev) {
                on_geometry_impl(&ev.nextIp);
            },
            0, 0, kGeometryLabel);
        auto o_sub = g_sub ? gf::ui::entityCheckCandidate::tap_offered::modify(
                                 gf_api, 0, [](gf::ui::entityCheckCandidate::tap_offered::ModifyEvent& ev) {
                                     on_offered_impl(&ev.flags);
                                 },
                                 0, 0, kOfferedLabel)
                           : gf::Subscription{};
        auto q_sub = o_sub ? gf::ui::entityCheckQuery::tap_queryHook::observe(
                                 gf_api, 0, [](const gf::ui::entityCheckQuery::tap_queryHook::Event& ev) {
                                     on_query_impl(reinterpret_cast<uintptr_t>(ev.frameBase));
                                 },
                                 0, 0, kQueryLabel)
                           : gf::Subscription{};
        if (g_sub && o_sub && q_sub) {
            auto& subs = entitycheck_gf_subs();
            subs.geometry = std::move(g_sub);
            subs.offered = std::move(o_sub);
            subs.query = std::move(q_sub);
            hooked = true;
        }
    } else if (env().hook_mid && env().hook_mid(g_l.geometry, kGeometryLabel, &on_geometry) == KILN_OK &&
               env().hook_mid(g_l.offered_hook, kOfferedLabel, &on_offered) == KILN_OK &&
               env().hook_mid(g_l.hook, kQueryLabel, &on_query) == KILN_OK) {
        hooked = true;
    }
    if (!hooked) {
        off("kiln.hooks refused a hook in the game's interaction query (kiln.log says why)");
        return;
    }
    {
        std::lock_guard lk(g->mu);
        if (g->ready < 0) return;
        g->ready = 1;
        g->reason.clear();
        g_on.store(true, std::memory_order_release);
    }
    logf(KILN_LOG_INFO, "ui.entity_check: kiln-core hooks the game's interaction query (the server's yes or no before a "
                        "client opens a chest, factory, altar or crafting screen, or an altar page)");
}

void copy_reason(char (&out)[KILN_UI_ENTITY_SCREENS_REASON], std::string_view why) {
    size_t n = std::min(why.size(), sizeof out - 1);
    while (n > 0 && n < why.size() && (static_cast<unsigned char>(why[n]) & 0xC0) == 0x80) --n;
    if (n) std::memcpy(out, why.data(), n);
    out[n] = 0;
}

KilnResult KILN_CALL status(KilnUiEntityCheckStatus* out) {
    if (!out || out->size < sizeof(KilnUiEntityCheckStatus)) return KILN_ERR_INVALID_ARGUMENT;
    try {
        std::string why;
        const bool on = ensure(&why);
        std::lock_guard lk(g->mu);
        out->available = on && g->ready >= 0 ? 1 : 0;
        out->pending = static_cast<uint32_t>(g->pending.size());
        out->screens = out->available ? kKinds : 0;  // since 0.2.0-dev.32.17 (was reserved, 0)
        copy_reason(out->reason, out->available ? std::string_view() : std::string_view(why.empty() ? g->reason : why));
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

KilnResult KILN_CALL check(KilnOwner owner, KilnEntity player, KilnEntity target, uint32_t screen,
                           KilnUiEntityCheckDoneFn done, void* user, uint64_t* id) {
    if (!id) return KILN_ERR_INVALID_ARGUMENT;
    *id = 0;
    if (!owner || !player || !target || !screen || !done) return KILN_ERR_INVALID_ARGUMENT;
    try {
        if (!env().owner_alive || !env().owner_alive(owner)) return KILN_ERR_REVOKED;
        if (!takes(screen)) return KILN_ERR_UNAVAILABLE;
        std::string why;
        if (!ensure(&why)) return KILN_ERR_UNAVAILABLE;
        std::lock_guard lk(g->mu);
        if (g->ready < 0) return KILN_ERR_UNAVAILABLE;
        if (g->pending.size() >= KILN_UI_ENTITY_CHECK_WAITING) return KILN_ERR_BUFFER_TOO_SMALL;
        // one open check per player: a client asks one at a time, so a second is a hostile or broken client's; it
        // must not take the slots every other player shares, nor run the game's test more than once per update
        if (std::any_of(g->pending.begin(), g->pending.end(), [player](const Check& c) { return c.player == player; }))
            return KILN_ERR_BUFFER_TOO_SMALL;
        if (!env().owner_alive(owner)) return KILN_ERR_REVOKED;
        Check c;
        c.id = ++g->next_id;
        c.owner = owner;
        c.done = done;
        c.user = user;
        c.player = player;
        c.target = target;
        c.kind = screen;
        g->pending.push_back(c);
        refresh_waiting_locked();
        *id = c.id;
        return KILN_OK;
    } catch (...) {
        return KILN_ERR_INTERNAL;
    }
}

const KilnUiEntityCheckApi g_api = {{sizeof(KilnUiEntityCheckApi), KILN_UI_ENTITY_CHECK_VERSION}, &status, &check};

}  // namespace

CheckEnv& env() {
    static CheckEnv e;
    return e;
}

const KilnUiEntityCheckApi* table() { return &g_api; }

void owner_retired(KilnOwner owner) {
    std::lock_guard lk(g->mu);
    std::erase_if(g->pending, [owner](const Check& c) { return c.owner == owner; });
    refresh_waiting_locked();
}

void reset_for_tests() {
    std::lock_guard ik(g_install_mu);
    auto& subs = entitycheck_gf_subs();
    subs.query.reset();
    subs.offered.reset();
    subs.geometry.reset();
    delete g;
    g = new State;
    g_tick = g_install_requested = false;
    g_on.store(false);
    g_waiting.store(false);
    g_l = Layout{};
    t_kiln = t_passed = t_crafting = false;
}

}  // namespace kiln::entitycheck
