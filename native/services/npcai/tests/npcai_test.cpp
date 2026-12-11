// SPDX-License-Identifier: MIT
// Exercise the real service with fake game leaves and hook patching; no game process is needed.
#include <cassert>
#include <thread>
#include <limits>
#include <iostream>
#include "fake_gf.h"
#include "../npcai.cpp"

namespace {
thread_local bool test_tick = true;
uint8_t factions[4] = {0, 3, 5, 3};
bool exists[4] = {false, true, true, true};
bool game_ptr(void* a, void* b) { return a && b && *static_cast<const uint8_t*>(a) != *static_cast<const uint8_t*>(b); }
bool game_val(uint8_t a, uint8_t b) { return a != b; }
bool game_friend(void* a, void* b) { return a && b && *static_cast<const uint8_t*>(a) == *static_cast<const uint8_t*>(b); }
bool game_opt(void* a, void* b, void*) { return game_friend(a, b); }
bool game_friend_val(uint8_t a, uint8_t b) { return a == b; }
bool call_hostile(uint8_t* a, uint8_t* b) { return gf::npcai::factionHostile::invoke_for_test(a, b).value; }
bool call_friend(uint8_t* a, uint8_t* b) { return gf::npcai::factionFriend::invoke_for_test(a, b).value; }
bool call_friend_opt(uint8_t* a, uint8_t* b, void* o) { return gf::npcai::factionFriendOpt::invoke_for_test(a, b, o).value; }
bool call_hostile_val(uint8_t a, uint8_t b) { return gf::npcai::factionHostileValue::invoke_for_test(a, b).value; }
bool call_friend_val(uint8_t a, uint8_t b) { return gf::npcai::factionFriendValue::invoke_for_test(a, b).value; }
void tick() { on_pre(nullptr, nullptr); }
void died(uint32_t e) { gf::spawn::destroyEntity::invoke_for_test(reinterpret_cast<void*>(uintptr_t{0x1000}), e, 0, 0); }
// What the game's DestroyEntity sees of the destroyed creature's row while it runs (the destroy may recycle the
// creature's components before it returns): -1 not looked, 1 the row still answered, 0 it was already gone.
const Snapshot* destroy_probe = nullptr;
int destroy_saw_row = -1;
uint8_t game_destroy(void*, uint32_t, uint8_t, uint8_t) {
    if (destroy_probe) destroy_saw_row = find_row(destroy_probe, &factions[1]) != nullptr;
    return 1;
}
}

int main() {
    KilnApi api{};
    api.on_tick_thread = [] { return test_tick; };
    api.server_world = [] { return uintptr_t{0x1000}; };
    api.log = [](KilnOwner, int32_t, KilnStr) {};
    g_api = &api;
    KilnWorldApi world{};
    world.exists = [](KilnEntity e) { return e < 4 && exists[e]; };
    world.component = [](KilnEntity e, uint32_t, uint32_t* n) -> const void* {
        *n = 1; return e < 4 && exists[e] ? &factions[e] : nullptr;
    };
    g_world = &world; g_faction_hash = 1; g_storage_offset = 0; g_lifecycle = true;
    // The observer's link goes in only once spawn/DestroyEntity resolved (as in the game).
    static uint8_t destroy_site[32] = {};
    kiln_npcai_test::GfHost gf_host;
    gf_host.symbols["spawn/DestroyEntity"] = reinterpret_cast<uintptr_t>(destroy_site);
    gf_host.symbols["npcai/FactionHostile"] = 0x2001000;
    gf_host.symbols["npcai/FactionHostileValue"] = 0x2002000;
    gf_host.symbols["npcai/FactionFriend"] = 0x2003000;
    gf_host.symbols["npcai/FactionFriendOpt"] = 0x2004000;
    gf_host.symbols["npcai/FactionFriendValue"] = 0x2005000;
    // kiln.npcai's own entries: another service's capability (combat.pvp, held or off on this build) must not turn its
    // faction hooks and queries off (one function, combat.isEnemyFaction/isFriendFaction, under combat's capability).
    gf_host.features_off.insert("combat.pvp");
    gf_host.symbols["combat/pvp.IsEnemyFaction"] = 0x2002000;  // the game's one function, under both entries
    gf_host.symbols["combat/pvp.IsFriendFaction"] = 0x2005000;
    gf_host.rebuild();
    auto fake_destroy = gf::spawn::destroyEntity::set_fake(&game_destroy);
    auto fake_h = gf::npcai::factionHostile::set_fake(&game_ptr);
    auto fake_hv = gf::npcai::factionHostileValue::set_fake(&game_val);
    auto fake_f = gf::npcai::factionFriend::set_fake(&game_friend);
    auto fake_fo = gf::npcai::factionFriendOpt::set_fake(&game_opt);
    auto fake_fv = gf::npcai::factionFriendValue::set_fake(&game_friend_val);
    g_destroy_at = gf::spawn::destroyEntity::address();
    g_resolved = 1;
    assert(!usable() && !prepare());
    assert(relation_set(1, 3, 5, 3) == KILN_ERR_UNAVAILABLE);
    resolve();
    assert(prepare());
    // The entity lifetime observer's refusal is final for its target: entity_support() runs per tracked creature per
    // tick, so one refused subscribe gives one warning and is not tried again; the same target stays refused after the
    // refusal clears; a target resolved again is tried once more (before gameFunctions: core/tests/npcai_hook_guard_test).
    // Here, before anything links it: kiln.gate.functions installs a function's entry hook once and keeps it.
    {
        static int warnings = 0;
        api.log = [](KilnOwner, int32_t level, KilnStr) { warnings += level == KILN_LOG_WARN; };
        const uintptr_t at = g_destroy_at;
        gf_host.fail_target = at;
        const int refusals = gf_host.refusals.load();
        assert(!entity_support() && !g_destroy_h && warnings == 1 && gf_host.refusals.load() == refusals + 1);
        for (int i = 0; i < 100; ++i) assert(!entity_support());
        assert(warnings == 1 && gf_host.refusals.load() == refusals + 1);
        gf_host.fail_target = 0;
        assert(!entity_support() && gf_host.refusals.load() == refusals + 1);  // the same target stays refused
        g_destroy_at = at + 1;  // resolved again: one new try, which goes in
        const int subs = gf_host.subscribes.load();
        assert(entity_support() && g_destroy_h && gf_host.subscribes.load() == subs + 1 && warnings == 1);
        unsub(g_destroy_h);
        g_destroy_at = at;
        g_destroy_refused_at = 0;
        api.log = [](KilnOwner, int32_t, KilnStr) {};
    }
    assert(g_installed == 0);
    for (auto& hook : g_h) assert(!hook);
    g_table[(3 << 8) | 5] = KILN_REL_NEUTRAL; g_table_n = 1;
    gf_host.on_install = [](uintptr_t) { assert(call_hostile(&factions[1], &factions[2])); }; // no partial-family answers
    gf_host.fail_target = 0x2003000;
    const int revokes = gf_host.unsubscribes.load();
    assert(!install() && g_installed == 0);
    for (auto& hook : g_h) assert(!hook);
    assert(gf_host.unsubscribes.load() == revokes + 2); // the two links already in were revoked, not left half-installed
    assert(g_install_failed && relation_set(1, 3, 5, 3) == KILN_ERR_UNAVAILABLE);
    gf_host.fail_target = 0;
    g_install_failed = false;
    gf_host.on_install = nullptr;

    assert(relation_set(1, 3, 5, KILN_REL_NEUTRAL) == KILN_OK);
    tick(); assert(g_installed == 31);
    assert(!call_hostile(&factions[1], &factions[2]));
    assert(!call_friend(&factions[1], &factions[2]));
    assert(!call_friend_opt(&factions[1], &factions[2], nullptr));
    assert(!call_hostile_val(3, 5) && !call_friend_val(3, 5));
    assert(relation_set(2, 3, 5, KILN_REL_FRIENDLY) == KILN_OK);
    assert(call_friend_val(3, 5));
    owner_release(2); assert(relation_get(3, 5) == KILN_REL_NEUTRAL);
    owner_release(1); tick(); assert(g_installed == 0);
    assert(call_hostile_val(3, 5)); // original remains callable after removal

    uint8_t row[256]{};
    assert(entity_row(1, 1, row) == KILN_OK);
    tick(); assert(g_installed == 0 && g_rows.empty());
    row[5] = KILN_REL_FRIENDLY;
    g_lifecycle = false;
    assert(entity_row(1, 1, row) == KILN_ERR_UNAVAILABLE);
    g_lifecycle = true;
    assert(entity_row(1, 1, row) == KILN_OK);
    entity_row(2, 1, nullptr); assert(g_rows.size() == 1); // an owner cannot clear another's row
    tick(); assert(call_friend(&factions[1], &factions[2]));
    auto before_query = g_by_row.load();
    uint32_t h = 0, f = 0;
    assert(query(1, 2, &h, &f) == KILN_OK && !h && f);
    assert(g_by_row == before_query); // explicit diagnostics must not count as worker answers
    auto old = g_live.load();
    auto lifetime = entity_lifetime(1);
    assert(pair_set(1, 1, 2, KILN_REL_NEUTRAL, 0) == KILN_OK);
    tick(); assert(!call_friend(&factions[1], &factions[2]));
    pair_set(2, 1, 2, KILN_REL_GAME, 0); assert(g_pairs.size() == 1);
    assert(pair_set(1, 1, 2, 1, std::numeric_limits<float>::quiet_NaN()) == KILN_ERR_INVALID_ARGUMENT);
    assert(pair_set(1, 1, 2, 1, -1) == KILN_ERR_INVALID_ARGUMENT);
    // Same id and exact same component address, with no observable exists=false gap.
    // The row is invalid at the destroy's entry, before the game's DestroyEntity runs (the entry hook's contract).
    destroy_probe = old.get();
    destroy_saw_row = -1;
    died(1);
    destroy_probe = nullptr;
    assert(destroy_saw_row == 0);
    assert(!find_row(old.get(), &factions[1]));
    assert(call_hostile(&factions[1], &factions[2]));
    assert(entity_lifetime(1) != lifetime);
    tick(); assert(g_rows.empty() && g_pairs.empty() && g_installed == 0);
    assert(entity_row(1, 1, row) == KILN_OK);
    tick(); assert(call_friend(&factions[1], &factions[2]));
    assert(pair_set(1, 1, 2, KILN_REL_NEUTRAL, 0.1f) == KILN_OK);
    tick(); test_now += 200; tick(); assert(g_pairs.empty());

    owner_release(1); tick(); assert(g_installed == 0);
    pair_set(1, 1, 2, KILN_REL_NEUTRAL, 0.1f); tick(); assert(g_installed == 31);
    test_now += 200; tick(); assert(g_pairs.empty() && g_installed == 0); // the last expiring pair removes all five
    {   // a world stop before the cap takes the links out (with the observer); the next relation puts them back
        KilnWorldEvent early{};
        early.kind = KILN_WORLD_SERVER; early.event = KILN_WORLD_STOPPING;
        assert(pair_set(1, 1, 2, KILN_REL_NEUTRAL, 0) == KILN_OK);
        tick(); assert(g_installed == 31 && g_destroy_h);
        const int revokes0 = gf_host.unsubscribes.load();
        on_world(&early, nullptr);
        assert(g_installed == 0 && !g_destroy_h && !g_answering && gf_host.unsubscribes.load() == revokes0 + 6);
    }

    // After kMaxCycles sets, the subscriptions stay active through idle spells without answering.
    const int installs0 = gf_host.subscribes.load();
    for (int i = 0; i < 200; ++i) {
        assert(pair_set(1, 1, 2, KILN_REL_NEUTRAL, 0.1f) == KILN_OK);
        tick(); assert(g_answering && !call_hostile(&factions[1], &factions[2]));
        test_now += 200; tick(); assert(g_pairs.empty() && !g_answering);
        if (g_cycles >= kMaxCycles) assert(g_installed == 31 && g_destroy_h);
    }
    assert(g_cycles == kMaxCycles && g_installed == 31);
    assert(gf_host.subscribes.load() - installs0 <= 6 * static_cast<int>(kMaxCycles));
    assert(call_hostile(&factions[1], &factions[2]));  // idle: the game decides
    assert(pair_set(1, 1, 2, KILN_REL_NEUTRAL, 0) == KILN_OK);
    tick(); assert(g_answering && !call_hostile(&factions[1], &factions[2]));  // the same links answer again
    assert(gf_host.subscribes.load() - installs0 <= 6 * static_cast<int>(kMaxCycles));
    owner_release(1); tick(); assert(!g_answering && g_installed == 31);

    // A world stop goes through the same cap: past kMaxCycles its links stay in (answers stop), so the next world's first
    // relation adds none; before the cap it takes them out like any idle spell.
    KilnWorldEvent stopped{};
    stopped.kind = KILN_WORLD_SERVER; stopped.event = KILN_WORLD_STOPPING;
    {
        const int installs1 = gf_host.subscribes.load(), revokes1 = gf_host.unsubscribes.load();
        assert(pair_set(1, 1, 2, KILN_REL_NEUTRAL, 0) == KILN_OK);
        tick(); assert(g_answering);
        on_world(&stopped, nullptr);
        assert(g_installed == 31 && !g_answering && g_destroy_h && gf_host.unsubscribes.load() == revokes1);
        assert(pair_set(1, 1, 2, KILN_REL_NEUTRAL, 0) == KILN_OK);  // the next world
        tick(); assert(g_answering && g_installed == 31 && gf_host.subscribes.load() == installs1);
        owner_release(1); tick(); assert(!g_answering && g_installed == 31);
    }

    std::atomic<bool> stop{false};
    std::thread worker([&] {
        test_tick = false;
        while (!stop.load()) {
            uint32_t h = 0, f = 0;
            assert(query_factions(3, 5, &h, &f) == KILN_OK);
            assert(relation_get(3, 5) <= 3);
            call_hostile(&factions[1], &factions[2]);
            KilnNpcAiStatus status_value{}; status_value.size = sizeof status_value;
            assert(status(&status_value) == KILN_OK);
        }
    });
    for (int i = 0; i < 1000; ++i) {
        relation_set(1, 3, 5, i % 4);
        row[5] = i % 4;
        entity_row(1, 1, row);
        tick();
        if (i % 3 == 0) died(1);
    }
    stop = true; worker.join();
    on_world(&stopped, nullptr);
    assert(g_installed == 31 && !g_answering);  // at the cap the links stay through the world stop
    assert(g_rows.empty() && g_pairs.empty() && g_cells.empty() && g_table_n == 0);
    on_unload(nullptr);
    assert(g_installed == 0 && !g_destroy_h && !g_live.load() && !g_life_index.load());
    for (auto& hook : g_h) assert(!hook);
    std::cout << "npcai host tests passed\n";
}
