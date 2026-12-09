// SPDX-License-Identifier: MIT
// EMF's player_character_name and player_permissions cases as conformance checks of kiln-emf (kiln#215).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api_chat.cpp).
// There they read EMF's server tables (CustomPlayerStringsSystem, BasicPlayerInfos) over a fake world; here the
// production api_v40.cpp is linked and the calls go through the slots fill_v40() wires, over fake kiln.players:
//  - character names: kiln.players.character_name is the owning service's own read_character_name (the header
//    services/players/character_name.h, the code Kiln runs) over a fake of the game's custom-string read
//    (kiln.items.container_name), so what is cut where, and which names are refused, is the service's real answer;
//  - permissions: kiln.players.get records carrying KILN_PLAYER_CAN_* bits and the admin bit.
//
// Holds: player_character_name (2 cases), player_permissions (1). Left to other files: chat_tell / chat_broadcast
// (test_api_chat.cpp), on_chat (test_api_chat_on_chat.cpp), player_name and request_save (test_api_chat_game.cpp),
// the emf.hpp helpers (test_api_chat_helpers.cpp).
#include <doctest.h>

#include <cstdio>
#include <cstring>
#include <map>
#include <string>

#include "character_name.h"
#include "emf_internal.h"

namespace kemf {
const KilnApi* g_api = nullptr;
uint32_t g_side = KILN_SIDE_SERVER;
Services S;
static Mod mod;
Mod* caller_mod(const void*) { return &mod; }
void unsupported(const Mod*, const char*, const char*) {}
void note_call(const char*) {}
void fill_terrain(EmfApi*) {}
}  // namespace kemf
using namespace kemf;

namespace {

bool g_on_tick = true;
std::map<uint32_t, std::string> g_names;  // entity -> the player's character name; none: not known (yet)
std::map<uint32_t, KilnPlayer> g_players;  // kiln.players' records

// the game's custom-string read: the name of an entity, NOT_FOUND for one without
KilnResult KILN_CALL read_name(KilnEntity entity, char* out, uint32_t cap, uint32_t* size) {
    const auto it = g_names.find(entity);
    if (it == g_names.end()) return KILN_ERR_NOT_FOUND;
    *size = static_cast<uint32_t>(it->second.size());
    if (it->second.size() < cap) std::memcpy(out, it->second.c_str(), it->second.size() + 1);
    return KILN_OK;
}
KilnItemsApi g_items{};
KilnResult KILN_CALL character_name(KilnEntity entity, char* buf, uint32_t cap, uint32_t* length) {
    return kiln::players::read_character_name(g_api, &g_items, entity, buf, cap, length);
}
KilnResult KILN_CALL get_player(KilnEntity entity, KilnPlayer* out) {
    const auto it = g_players.find(entity);
    if (it == g_players.end()) return KILN_ERR_NOT_FOUND;
    return *out = it->second, KILN_OK;
}

struct Fixture {
    KilnApi api{};
    KilnPlayersApi players{};
    EmfApi table{};
    Fixture() {
        g_names.clear(), g_players.clear();
        g_on_tick = true;
        api.world = [](uint32_t kind) { return kind == KILN_WORLD_SERVER ? uintptr_t{0x1000} : uintptr_t{0x2000}; };
        api.on_world_thread = [](uint32_t kind) { return g_on_tick && kind == KILN_WORLD_SERVER; };
        api.on_tick_thread = [] { return g_on_tick; };
        g_api = &api;
        g_items.header = {sizeof g_items, KILN_ITEMS_VERSION};
        g_items.container_name = &read_name;
        players.header = {sizeof players, KILN_PLAYERS_VERSION};
        players.character_name = &character_name;
        players.get = &get_player;
        S.players = &players;
        fill_v40(&table);
    }
    ~Fixture() { S.players = nullptr, g_api = nullptr; }
    EmfWorld* w() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x1000}); }
    EmfWorld* c() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x2000}); }  // a client world: not the server's
    // an in-game player whose rights kiln.players knows; `admin` is the game's admin bit
    void player(uint32_t entity, uint32_t rights, bool admin) {
        KilnPlayer p{};
        p.size = sizeof p, p.entity = entity, p.state = KILN_PLAYER_IN_GAME;
        p.flags = KILN_PLAYER_HAS_PERMISSIONS | KILN_PLAYER_HAS_ADMIN;
        p.permissions = rights, p.is_admin = admin ? 1 : 0;
        g_players[entity] = p;
    }
};

}  // namespace

TEST_CASE("player_character_name (v30): the name from the server's table; false before it is known or on a client world; needs no players' chat") {
    Fixture f;  // no kiln.chat in this fixture: players' chat is not needed
    g_names[2] = "Character 2";
    const EmfApi* api = &f.table;
    REQUIRE(api->player_character_name);
    char buf[64] = "junk";
    CHECK(api->player_character_name(f.w(), 2, buf, sizeof buf));
    CHECK(std::string(buf) == "Character 2");
    char tiny[4];
    CHECK(api->player_character_name(f.w(), 2, tiny, sizeof tiny));
    CHECK(std::string(tiny) == "Cha");  // cut to size - 1
    CHECK_FALSE(api->player_character_name(f.w(), 3, buf, sizeof buf));  // no CustomPlayerString
    CHECK(buf[0] == '\0');
    CHECK_FALSE(api->player_character_name(f.c(), 2, buf, sizeof buf));  // a client world
    CHECK_FALSE(api->player_character_name(f.w(), 2, buf, 1));
    CHECK_FALSE(api->player_character_name(f.w(), 2, nullptr, 8));
    g_names.clear();  // the player's game has not sent it yet
    CHECK_FALSE(api->player_character_name(f.w(), 2, buf, sizeof buf));
    g_names[3] = "Character 3";  // a name for another entity, none for this one
    CHECK_FALSE(api->player_character_name(f.w(), 2, buf, sizeof buf));
}

TEST_CASE("player_character_name (v30): a short buffer is cut between characters, never inside one") {
    Fixture f;
    const std::string name = "\xc3\x85sa \xc3\x96" "berg";  // two letters of two bytes each
    g_names[2] = name;
    const EmfApi* api = &f.table;
    char buf[64];
    REQUIRE(api->player_character_name(f.w(), 2, buf, sizeof buf));
    CHECK(std::string(buf) == name);
    char seven[7];  // 6 bytes fit: "\xc3\x85sa " and the first byte of the second letter
    CHECK(api->player_character_name(f.w(), 2, seven, sizeof seven));
    CHECK(std::string(seven) == "\xc3\x85sa ");
    char two[2];  // 1 byte fits: half the first letter, so nothing
    api->player_character_name(f.w(), 2, two, sizeof two);
    CHECK(std::string(two).empty());
}

TEST_CASE("player_permissions (v43): the game's PlayerPermissions byte of the player's entry; false on a client world or without an entry") {
    Fixture f;
    f.player(2, 0x3F, true);  // the host, or the Admin group: every bit
    f.player(3, KILN_PLAYER_CAN_EDIT_BASE | KILN_PLAYER_CAN_RECEIVE_EXP, false);  // a friend: edit base, receive XP
    f.player(4, 0xFFFFFFFFu, true);  // bits the game does not name are masked off
    const EmfApi* api = &f.table;
    REQUIRE(api->player_permissions);
    uint32_t perms = 99;
    CHECK(api->player_permissions(f.w(), 2, &perms));
    CHECK(perms == (EMF_PERM_KICK_BAN | EMF_PERM_ACCESS_INVENTORIES | EMF_PERM_EDIT_BASE | EMF_PERM_EDIT_WORLD |
                    EMF_PERM_EXTEND_BASE | EMF_PERM_RECEIVE_EXP));
    CHECK(api->player_permissions(f.w(), 3, &perms));
    CHECK(perms == (EMF_PERM_EDIT_BASE | EMF_PERM_RECEIVE_EXP));
    CHECK(api->player_permissions(f.w(), 4, &perms));
    CHECK(perms == 0x3Fu);
    perms = 99;
    CHECK_FALSE(api->player_permissions(f.w(), 5, &perms));  // no entry of its own
    CHECK(perms == 0u);
    CHECK_FALSE(api->player_permissions(f.w(), 0, &perms));
    CHECK_FALSE(api->player_permissions(f.c(), 2, &perms));  // a client world
    CHECK_FALSE(api->player_permissions(f.w(), 2, nullptr));
}
