// SPDX-License-Identifier: MIT
// self_invisible_logic.h: the thread rule (the blink of the first 32.37 builds), whose an attached entity is, the
// attachment stage's choice per entity, the shared step tables, and a few client steps of an invisible player whose
// weapons a mod's client program shows again after the game drew them (Dressed to Kill's hotbar copies).
#include "../self_invisible_logic.h"

#include <cstdio>
#include <cstdlib>
#include <thread>
#include <vector>

namespace inv = kui::invisible;

static int g_failed = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            std::fprintf(stderr, "%s:%d: FAILED %s\n", __FILE__, __LINE__, #c); \
            ++g_failed;                                                  \
        }                                                                \
    } while (0)

static void thread_rule() {
    // local_player_hide runs on the game's task workers too (flags 0x1): the body's unhide must run there, every step
    CHECK(inv::may_run(inv::Work::UnhideBody, false));
    CHECK(inv::may_run(inv::Work::UnhideBody, true));
    CHECK(inv::may_run(inv::Work::HideAttachments, false));
    CHECK(inv::may_run(inv::Work::HideAttachments, true));
    CHECK(inv::may_run(inv::Work::Detect, false));
    CHECK(inv::may_run(inv::Work::Detect, true));
    // the renderer only where the game calls it
    CHECK(!inv::may_run(inv::Work::Dissolve, false));
    CHECK(inv::may_run(inv::Work::Dissolve, true));
}

static void owners() {
    CHECK(inv::is_player(1) && inv::is_player(1023));
    CHECK(!inv::is_player(0) && !inv::is_player(1024) && !inv::is_player(70000));
    CHECK(inv::owner_of(5000, 7, 0) == 7);        // a weapon on player 7
    CHECK(inv::owner_of(5000, 1023, 0) == 1023);  // the last player id
    CHECK(inv::owner_of(5000, 0, 7) == 0);        // no parent
    CHECK(inv::owner_of(5000, 5000, 7) == 0);     // its own parent: no owner
    CHECK(inv::owner_of(5001, 5000, 7) == 7);     // a dagger under its pair, the pair noted as player 7's
    CHECK(inv::owner_of(5001, 5000, 0) == 0);     // a parent no one noted: an NPC's weapon, or not linked yet
    CHECK(inv::owner_of(5001, 5000, 6000) == 0);  // a note that is not a player is not an owner
    CHECK(inv::owner_of(5001, 1024, 7) == 7);     // 1024 is not a player: its note decides
}

static void decisions() {
    using inv::Act;
    // owner invisible: hidden, whoever showed it
    CHECK(inv::decide(true, false, false) == Act::Hide);
    CHECK(inv::decide(true, false, true) == Act::Hide);  // Kiln hid it, a mod showed it again after the draw: again
    CHECK(inv::decide(true, true, false) == Act::Keep);  // hidden by the server or a mod: not Kiln's to show later
    CHECK(inv::decide(true, true, true) == Act::Keep);
    // owner visible: only what Kiln hid is shown again
    CHECK(inv::decide(false, true, true) == Act::Show);
    CHECK(inv::decide(false, false, true) == Act::Forget);
    CHECK(inv::decide(false, true, false) == Act::Keep);  // a weapon the game or a mod hides: left hidden
    CHECK(inv::decide(false, false, false) == Act::Keep);
}

static void tables() {
    static inv::StepTable<4> t;
    t.clear();
    uint32_t v = 0;
    CHECK(!t.put(0, 1, 10));  // no entity 0
    CHECK(!t.put(9, 1, 0));   // no step 0
    CHECK(t.put(100, 7, 10) && t.count() == 1);
    CHECK(t.get(100, 10, 3, &v) && v == 7);
    CHECK(t.get(100, 13, 3, &v));   // 3 steps on: still fresh
    CHECK(!t.get(100, 14, 3, &v));  // 4 steps on: stale
    CHECK(t.put(100, 8, 14) && t.count() == 1);  // a refresh, not a second entry
    CHECK(t.get(100, 14, 3, &v) && v == 8);
    CHECK(t.put(101, 1, 14) && t.put(102, 1, 14) && t.put(103, 1, 14) && t.count() == 4);
    CHECK(!t.put(104, 1, 14));  // full: refused, nothing evicted
    CHECK(t.find(100) >= 0 && t.find(104) < 0 && t.count() == 4);
    CHECK(t.erase(102) && !t.erase(102) && t.count() == 3);
    CHECK(t.put(104, 1, 15) && t.count() == 4);  // the freed slot is taken
    CHECK(t.any(15, 0) && !t.any(30, 3));
    t.purge(20, 5);  // 14 + 5 < 20: the entries of step 14 go, the one of step 15 stays
    CHECK(t.count() == 1 && t.find(104) >= 0 && t.find(100) < 0);
    CHECK(t.high.load() >= 1);
    t.purge(40, 5);
    CHECK(t.count() == 0 && t.high.load() == 0 && !t.any(40, 100));
    t.put(5, 5, 1);
    t.clear();
    CHECK(t.count() == 0 && t.find(5) < 0);
}

// Many slices at once (the game's workers): distinct entities put, read and erased concurrently.
static void tables_concurrent() {
    static inv::StepTable<512> t;
    t.clear();
    constexpr int kThreads = 8, kPer = 60;
    std::vector<std::thread> threads;
    for (int k = 0; k < kThreads; ++k)
        threads.emplace_back([k] {
            for (int i = 0; i < kPer; ++i) {
                const uint32_t e = 2000 + static_cast<uint32_t>(k * kPer + i);
                t.put(e, e + 1, 5);
                uint32_t v = 0;
                if (!t.get(e, 5, 0, &v) || v != e + 1) std::abort();
                if (i % 3 == 0) t.erase(e);
            }
        });
    for (auto& th : threads) th.join();
    uint32_t present = 0;
    for (uint32_t e = 2000; e < 2000 + kThreads * kPer; ++e) {
        const bool erased = (e - 2000) % kPer % 3 == 0;
        uint32_t v = 0;
        const bool got = t.get(e, 5, 0, &v);
        CHECK(got == !erased);
        if (got) {
            CHECK(v == e + 1);
            ++present;
        }
    }
    CHECK(t.count() == present);
}

// A few client steps. Player 7 is invisible from step 10 to step 19; this client is player 3 (visible), so 7 is "another
// player" here (the local case is the same with `local` = 7). Entities drawn on characters (their DespawnLink parent):
//   W 3001 -> 7     a vanilla sword the server has not hidden yet (Kiln.Players' replicated write comes later)
//   P 3002 -> 7     a dagger pair, D 3003 -> P one of its daggers
//   C 3004 -> 7     a mod's copy of a hotbar weapon, E 3005 -> C a visual under it: the mod's client program shows both
//                   (isHidden 0) after the game drew them, every step
//   S 3006 -> 7     hidden by the server already (the server's replicated write): not Kiln's
//   N 3007 -> 3     the visible player's own weapon
//   M 3008 -> 9000  an NPC's weapon
static void steps() {
    static inv::Shared<8, 16, 16> t;
    t.clear();
    struct Ent {
        uint32_t id, parent;
        uint8_t hidden;
        bool mod_shows;
    };
    Ent ents[] = {{3001, 7, 0, false}, {3002, 7, 0, false}, {3003, 3002, 0, false}, {3004, 7, 1, true},
                  {3005, 3004, 1, true}, {3006, 7, 1, false}, {3007, 3, 0, false}, {3008, 9000, 0, false}};
    constexpr uint32_t kInvisibleBit = 47;
    uint32_t hid_total = 0, shown_total = 0;
    for (uint64_t step = 1; step <= 30; ++step) {
        t.purge(step, 8);
        // the step: local_visual_equipment_hide (+ Kiln's After stage), render_equipment_models_ag2 (+ the finder),
        // dynamic_render_model draws, then the mod's client program
        const bool wanted = t.attach_wanted(false, step, 3);
        for (auto& e : ents) {
            if (!wanted) break;
            const inv::Done d = inv::attach_entity(t, e.id, e.parent, 0, step, 3, [&]() -> uint8_t* { return &e.hidden; });
            hid_total += d == inv::Done::Hid;
            shown_total += d == inv::Done::Shown;
        }
        const bool seven_invisible = step >= 10 && step <= 19;
        t.detect(7, seven_invisible ? (1ull << kInvisibleBit) : 0, kInvisibleBit, step);
        t.detect(3, 0, kInvisibleBit, step);
        t.detect(9000, 1ull << kInvisibleBit, kInvisibleBit, step);  // an invisible NPC: not a player, never noted
        // what dynamic_render_model draws this step
        if (step >= 13 && step <= 19) {
            // from the step after the finder saw 7 (and one more for the dagger and the visual under the copy): all of
            // player 7's are hidden, whatever the mod wrote after the previous draw
            for (const auto& e : ents)
                if (e.parent == 7 || e.parent == 3002 || e.parent == 3004) CHECK(e.hidden == 1);
        }
        if (step >= 24) {
            CHECK(ents[0].hidden == 0);  // W: Kiln's, shown again
            CHECK(ents[1].hidden == 0 && ents[2].hidden == 0);
            CHECK(ents[5].hidden == 1);  // S: the server's, left hidden
        }
        CHECK(ents[6].hidden == 0 && ents[7].hidden == 0);  // N and M are never touched
        // the mod's client program, after the draw: shows its copy and the visual under it
        for (auto& e : ents)
            if (e.mod_shows) e.hidden = 0;
    }
    CHECK(hid_total >= 5);    // W, P, D at least once; C and E every step while 7 is invisible
    CHECK(shown_total == 3);  // W, P, D once each (C and E: the mod showed them before Kiln could: forgotten)
    CHECK(t.hid.count() == 0 && !t.inv.any(30, 3));
    CHECK(!t.attach_wanted(false, 30, 3));
}

// The local player: invisible from the Pre's own read, before the finder's note.
static void local_player() {
    static inv::Shared<8, 16, 16> t;
    t.clear();
    uint8_t hidden = 0;
    CHECK(t.attach_wanted(true, 1, 3));
    CHECK(inv::attach_entity(t, 4000, 5, 5, 1, 3, [&]() -> uint8_t* { return &hidden; }) == inv::Done::Hid && hidden == 1);
    hidden = 0;  // a mod shows it after the draw
    CHECK(inv::attach_entity(t, 4000, 5, 5, 2, 3, [&]() -> uint8_t* { return &hidden; }) == inv::Done::Hid && hidden == 1);
    CHECK(inv::attach_entity(t, 4000, 5, 0, 3, 3, [&]() -> uint8_t* { return &hidden; }) == inv::Done::Shown && hidden == 0);
    // no Hide byte here: nothing written, nothing noted
    CHECK(inv::attach_entity(t, 4001, 5, 5, 4, 3, []() -> uint8_t* { return nullptr; }) == inv::Done::Nothing);
    CHECK(t.hid.count() == 0);
    // a full table: left shown, never hidden without a note
    static inv::Shared<8, 16, 1> small;
    small.clear();
    uint8_t a = 0, b = 0;
    CHECK(inv::attach_entity(small, 4100, 5, 5, 1, 3, [&]() -> uint8_t* { return &a; }) == inv::Done::Hid);
    CHECK(inv::attach_entity(small, 4101, 5, 5, 1, 3, [&]() -> uint8_t* { return &b; }) == inv::Done::Full && b == 0);
}

// The walk stops at kMaxDepth links (as Kiln.Players' InvisibleOwners on the server): a chain of entities under player 7,
// each one link deeper, is found one level per step down to depth 4; the fifth is never hidden.
static void depth_limit() {
    static inv::Shared<8, 16, 16> t;
    t.clear();
    CHECK(inv::note_owner(inv::link_note(7, 3)) == 7 && inv::note_depth(inv::link_note(7, 3)) == 3);
    CHECK(inv::note_owner(inv::link_note(1023, inv::kMaxDepth)) == 1023);
    // 6001 -> 7, 6002 -> 6001, 6003 -> 6002, 6004 -> 6003, 6005 -> 6004
    uint32_t parent[] = {7, 6001, 6002, 6003, 6004};
    uint8_t hidden[5] = {};
    for (uint64_t step = 1; step <= 10; ++step) {
        t.detect(7, 1ull << 47, 47, step);
        for (uint32_t i = 0; i < 5; ++i)
            inv::attach_entity(t, 6001 + i, parent[i], 0, step, 3, [&]() -> uint8_t* { return &hidden[i]; });
    }
    CHECK(hidden[0] == 1 && hidden[1] == 1 && hidden[2] == 1 && hidden[3] == 1);  // depths 1 to 4
    CHECK(hidden[4] == 0);                                                          // depth 5: no owner
    uint32_t note = 0;
    CHECK(t.link.get(6004, 10, 3, &note) && inv::note_depth(note) == 4 && inv::note_owner(note) == 7);
    CHECK(t.link.find(6005) < 0);
}

// An id Kiln hid that names another entity by now (the first one despawned, its id taken within kKeep steps) is not
// shown: the note keeps the owner it was hidden for.
static void id_reuse() {
    static inv::Shared<8, 16, 16> t;
    t.clear();
    uint8_t hidden = 0;
    t.detect(7, 1ull << 47, 47, 1);
    CHECK(inv::attach_entity(t, 5000, 7, 0, 1, 3, [&]() -> uint8_t* { return &hidden; }) == inv::Done::Hid && hidden == 1);
    // step 2: 5000 is gone; step 3: a new 5000, another (visible) player's weapon, spawned hidden by its mod
    uint8_t other = 1;
    t.detect(7, 1ull << 47, 47, 3);
    CHECK(inv::attach_entity(t, 5000, 9, 0, 3, 3, [&]() -> uint8_t* { return &other; }) == inv::Done::Forgot);
    CHECK(other == 1 && t.hid.count() == 0);  // left as its mod wants it
    // an owner not known at the end (a dagger whose pair was not seen lately): shown, never left hidden for good
    uint8_t dagger = 0;
    t.detect(7, 1ull << 47, 47, 4);
    t.link.put(5002, inv::link_note(7, 1), 4);
    CHECK(inv::attach_entity(t, 5003, 5002, 0, 4, 3, [&]() -> uint8_t* { return &dagger; }) == inv::Done::Hid);
    CHECK(inv::attach_entity(t, 5003, 5002, 0, 30, 3, [&]() -> uint8_t* { return &dagger; }) == inv::Done::Shown && dagger == 0);
    // the same player's entity under a reused id is the same case as a kept note: shown again when it ends
    uint8_t mine = 0;
    CHECK(inv::attach_entity(t, 5001, 7, 0, 3, 3, [&]() -> uint8_t* { return &mine; }) == inv::Done::Hid);
    CHECK(inv::attach_entity(t, 5001, 7, 0, 20, 3, [&]() -> uint8_t* { return &mine; }) == inv::Done::Shown && mine == 0);
}

// Two invisible players; one ends: only that one's entities come back.
static void two_players() {
    static inv::Shared<8, 16, 16> t;
    t.clear();
    uint8_t a = 0, b = 0;
    for (uint64_t step = 1; step <= 12; ++step) {
        t.detect(7, 1ull << 47, 47, step);
        t.detect(8, step <= 5 ? 1ull << 47 : 0, 47, step);
        inv::attach_entity(t, 5100, 7, 0, step, 3, [&]() -> uint8_t* { return &a; });
        inv::attach_entity(t, 5200, 8, 0, step, 3, [&]() -> uint8_t* { return &b; });
        if (step == 4) CHECK(a == 1 && b == 1);
    }
    CHECK(a == 1 && b == 0);
    CHECK(t.hid.find(5100) >= 0 && t.hid.find(5200) < 0);
}

int main() {
    thread_rule();
    owners();
    decisions();
    tables();
    tables_concurrent();
    steps();
    local_player();
    depth_limit();
    id_reuse();
    two_players();
    if (g_failed) {
        std::fprintf(stderr, "self_invisible_test: %d FAILED\n", g_failed);
        return 1;
    }
    std::printf("self_invisible_test: all passed\n");
    return 0;
}
