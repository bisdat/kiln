// SPDX-License-Identifier: MIT
// kiln.npcai's shield of sheltered players (0.2.0-dev.32.1, kiln.combat.shelter): a player kiln.combat shelters is no
// enemy's hostile target from the next Pre, and the game's again once unsheltered; between the players' side nothing
// changes; the hooks come and go with the shelter; a player's slot dies with their entity; the world stop forgets them.
// Real service, fake game leaves and a fake kiln.combat.shelter table.
#include <cassert>
#include <iostream>
#include <set>
#include "fake_gf.h"
#include "../npcai.cpp"

namespace {
thread_local bool test_tick = true;
// entities: 1 Alice and 2 Bob (players), 3 a Vukah, 4 Alice's wolf (PlayerAlly), 5 a skeleton (Skeleton)
uint8_t factions[6] = {0, 7, 7, 3, 11, 5};
bool exists[6] = {false, true, true, true, true, true};
constexpr uint32_t kFaction = 1, kNpc = 2, kHealth = 3;
std::set<KilnEntity> sheltered;  // what kiln.combat.shelter says
// the game's Hostile: never between the players' side, otherwise between different factions
bool side(uint8_t f) { return f == 7 || f == 8 || f == 11; }
bool game_hostile(void* a, void* b) {
    const auto* pa = static_cast<const uint8_t*>(a);
    const auto* pb = static_cast<const uint8_t*>(b);
    return pa && pb && *pa != *pb && !(side(*pa) && side(*pb));
}
bool game_val(uint8_t a, uint8_t b) { return a != b && !(side(a) && side(b)); }
bool game_friend(void* a, void* b) {
    const auto* pa = static_cast<const uint8_t*>(a);
    const auto* pb = static_cast<const uint8_t*>(b);
    return pa && pb && (*pa == *pb || (side(*pa) && side(*pb)));
}
bool game_opt(void* a, void* b, void*) { return game_friend(a, b); }
bool game_friend_val(uint8_t a, uint8_t b) { return a == b || (side(a) && side(b)); }
bool call_hostile(uint8_t* a, uint8_t* b) { return gf::npcai::factionHostile::invoke_for_test(a, b).value; }
bool call_friend(uint8_t* a, uint8_t* b) { return gf::npcai::factionFriend::invoke_for_test(a, b).value; }
bool call_friend_opt(uint8_t* a, uint8_t* b, void* o) { return gf::npcai::factionFriendOpt::invoke_for_test(a, b, o).value; }
bool call_hostile_val(uint8_t a, uint8_t b) { return gf::npcai::factionHostileValue::invoke_for_test(a, b).value; }
void tick() { on_pre(nullptr, nullptr); }
uint8_t* F(int e) { return &factions[e]; }
}  // namespace

int main() {
    KilnApi api{};
    api.on_tick_thread = [] { return test_tick; };
    api.server_world = [] { return uintptr_t{0x1000}; };
    api.log = [](KilnOwner, int32_t, KilnStr) {};
    static KilnCapsApi caps{};
    caps.find = [](KilnStr, KilnCapRow*) -> KilnResult { return KILN_ERR_NOT_FOUND; };  // no villager bodies in this start
    static KilnCombatShelterApi shelter{};
    shelter.header.size = sizeof shelter;
    shelter.list = [](KilnEntity* out, uint32_t cap) -> uint32_t {
        uint32_t n = 0;
        for (KilnEntity e : sheltered) {
            if (out && n < cap) out[n] = e;
            ++n;
        }
        return n;
    };
    api.service = [](KilnStr name, uint32_t) -> const void* {
        const std::string n(name.ptr, name.len);
        if (n == KILN_CAPS_SERVICE) return &caps;
        if (n == KILN_COMBAT_SHELTER_SERVICE) return &shelter;
        return nullptr;
    };
    g_api = &api;
    static KilnWorldApi world{};
    world.exists = [](KilnEntity e) { return e < 6 && exists[e]; };
    world.component = [](KilnEntity e, uint32_t hash, uint32_t* n) -> const void* {
        *n = 1;
        if (e >= 6 || !exists[e]) return nullptr;
        return hash == kFaction ? &factions[e] : nullptr;
    };
    world.find = [](uint32_t, KilnEntity*, uint32_t, uint32_t* count) -> KilnResult {
        *count = 0;
        return KILN_OK;
    };
    g_world = &world;
    g_faction_hash = kFaction, g_npc_hash = kNpc, g_health_hash = kHealth;
    g_storage_offset = 0, g_lifecycle = true;
    static uint8_t destroy_site[32] = {};
    kiln_npcai_test::GfHost gf_host;
    gf_host.symbols["spawn/DestroyEntity"] = reinterpret_cast<uintptr_t>(destroy_site);
    gf_host.symbols["npcai/FactionHostile"] = 0x2001000;
    gf_host.symbols["npcai/FactionHostileValue"] = 0x2002000;
    gf_host.symbols["npcai/FactionFriend"] = 0x2003000;
    gf_host.symbols["npcai/FactionFriendOpt"] = 0x2004000;
    gf_host.symbols["npcai/FactionFriendValue"] = 0x2005000;
    gf_host.rebuild();
    auto fake_destroy = gf::spawn::destroyEntity::set_fake([](void*, uint32_t, uint8_t, uint8_t) -> uint8_t { return 1; });
    auto fake_h = gf::npcai::factionHostile::set_fake(&game_hostile);
    auto fake_hv = gf::npcai::factionHostileValue::set_fake(&game_val);
    auto fake_f = gf::npcai::factionFriend::set_fake(&game_friend);
    auto fake_fo = gf::npcai::factionFriendOpt::set_fake(&game_opt);
    auto fake_fv = gf::npcai::factionFriendValue::set_fake(&game_friend_val);
    g_destroy_at = gf::spawn::destroyEntity::address();
    resolve();
    assert(prepare());
    // on_ready finds the table (the same lookup the service makes)
    g_shelter = static_cast<const KilnCombatShelterApi*>(
        api.service(KilnStr{KILN_COMBAT_SHELTER_SERVICE, sizeof(KILN_COMBAT_SHELTER_SERVICE) - 1}, KILN_COMBAT_SHELTER_VERSION));
    assert(g_shelter == &shelter);

    // nothing sheltered: no hooks, the game answers
    tick();
    assert(g_sheltered.empty() && !g_answering);
    // Alice sheltered: the hooks go in at the next Pre for her alone
    sheltered = {1};
    tick();
    assert(g_sheltered.count(1) && g_installed == 31 && g_answering);
    assert(!call_hostile(F(3), F(1)));  // the Vukah does not take her as a target
    assert(!call_hostile(F(5), F(1)));  // nor does the skeleton
    assert(call_hostile(F(3), F(2)));   // Bob is the game's: the Vukah fights him
    assert(call_hostile(F(1), F(3)));   // she still fights the Vukah (player-to-creature is unchanged)
    assert(call_hostile(F(4), F(3)));   // and so does her wolf
    // between the players' side nothing changes (the game never makes them hostile; PvP is kiln.combat.hostility's)
    assert(!call_hostile(F(2), F(1)) && !call_hostile(F(4), F(1)));
    assert(call_friend(F(2), F(1)) && call_friend_opt(F(4), F(1), nullptr));
    // the by-value leaves are not per entity: unchanged
    assert(call_hostile_val(3, 7));
    // Bob too, then Alice is unsheltered: she is the game's again, Bob stays shielded
    sheltered = {1, 2};
    tick();
    assert(!call_hostile(F(3), F(2)));
    sheltered = {2};
    tick();
    assert(call_hostile(F(3), F(1)) && !call_hostile(F(3), F(2)));
    // Bob's entity is destroyed (he leaves): his slot dies at once, before kiln.combat drops his holds
    gf::spawn::destroyEntity::invoke_for_test(reinterpret_cast<void*>(uintptr_t{0x1000}), 2u, 0u, 0u);
    assert(call_hostile(F(3), F(2)));
    exists[2] = false;
    tick();
    assert(g_sheltered.empty());  // gone from the world: not shielded even while still listed
    // he joins again into the same entity and is sheltered again: a fresh lifetime
    exists[2] = true;
    tick();
    assert(g_sheltered.count(2) && g_sheltered[2]->alive.load() && !call_hostile(F(3), F(2)));
    // the last one is unsheltered: nothing to answer for, the links go out as for any idle spell
    sheltered.clear();
    tick();
    assert(g_sheltered.empty() && !g_answering && call_hostile(F(3), F(2)));
    // the world stops: forgotten; the next world's Pre reads the list again
    sheltered = {1};
    tick();
    KilnWorldEvent stop{};
    stop.kind = KILN_WORLD_SERVER, stop.event = KILN_WORLD_STOPPING;
    on_world(&stop, nullptr);
    assert(g_sheltered.empty());
    tick();
    assert(g_sheltered.count(1) && !call_hostile(F(3), F(1)));
    // without kiln.combat.shelter (an older kiln-combat.dll) nothing of this runs
    g_shelter = nullptr;
    tick();
    assert(g_sheltered.empty() && call_hostile(F(3), F(1)));
    std::cout << "npcai shelter-test: ok" << std::endl;
}
