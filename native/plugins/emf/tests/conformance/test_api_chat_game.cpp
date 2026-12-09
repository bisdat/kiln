// SPDX-License-Identifier: MIT
// EMF's player_name and request_save cases as conformance checks of kiln-emf (kiln#215; the same shape as
// test_api_chat.cpp: the production api_game.cpp is included, its functions are called directly).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api_chat.cpp).
// There the name comes out of EMF's connection records and the save is the game's requestServerSave called through a
// function pointer; here the name comes from kiln.chat (then kiln.players) and the save is a request to kiln.saves,
// which owns the game's function, its instance and the session check. Those are the Kiln facts that stand for EMF's.
//
// Holds: player_name (2 cases, and one extra [differs?] case for the kiln.players fallback), request_save (2 cases).
// Left to other files: chat_tell / chat_broadcast (test_api_chat.cpp), on_chat (test_api_chat_on_chat.cpp),
// player_character_name and player_permissions (test_api_chat_v40.cpp), the emf.hpp helpers
// (test_api_chat_helpers.cpp).
//
// Not asserted here: that a dead session's save instance is never used and that a fault inside the game's save
// function is caught (parts of EMF's request_save cases): kiln-emf holds no such instance or function, kiln.saves
// does (native/services/saves/tests). player_name's refusal of control and bidi characters in a name is not an
// EMF case and not asserted either: kiln-emf passes on what kiln.chat gives.
#include <doctest.h>

#include "../../src/api_game.cpp"

#include <cstdarg>
#include <cstdio>

namespace kemf {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 7;
uint32_t g_side = KILN_SIDE_SERVER;
Services S;
thread_local Context t_ctx;
static Mod mod;
Mod* caller_mod(const void*) { return &mod; }
static std::vector<std::string> g_lines;  // what a mod's log would hold: its own lines and the refusals' reasons
void unsupported(const Mod*, const char* fn, const char* why) { g_lines.push_back(std::string(fn) + " unsupported: " + why); }
void refuse(const Mod*, const char* fn, const char* why, bool) { g_lines.push_back(std::string(fn) + " refused: " + why); }
void mod_logf(const Mod*, int, const char* fmt, ...) {
    char buf[2048];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    g_lines.emplace_back(buf);
}
uint64_t now_ms() { return 1000; }
uint32_t server_session() { return 1; }
bool windows_want_frame() { return false; }
}  // namespace kemf
using namespace kemf;

namespace {

std::vector<KilnChatPlayer> g_roster;
std::vector<KilnPlayer> g_known;  // kiln.players' records
std::vector<uint32_t> g_requests;  // the reasons kiln.saves was asked to save for
KilnResult g_save_rc = KILN_OK;
bool g_on_tick = true;
uintptr_t g_server = 0x1000;

KilnResult KILN_CALL find_player(KilnEntity entity, KilnChatPlayer* out) {
    for (const auto& p : g_roster)
        if (p.entity == entity && entity) return *out = p, KILN_OK;
    return KILN_ERR_NOT_FOUND;
}
KilnResult KILN_CALL get_player(KilnEntity entity, KilnPlayer* out) {
    for (const auto& p : g_known)
        if (p.entity == entity) return *out = p, KILN_OK;
    return KILN_ERR_NOT_FOUND;
}
KilnResult KILN_CALL save_request(uint32_t reason) {
    if (g_save_rc == KILN_OK) g_requests.push_back(reason);
    return g_save_rc;
}

// One game per case: a dedicated server whose services are the ones a case turns on.
struct Fixture {
    KilnApi api{};
    KilnChatApi chat{};
    KilnPlayersApi players{};
    KilnSavesApi saves{};
    Fixture() {
        g_roster.clear(), g_known.clear(), g_requests.clear(), g_lines.clear();
        g_save_rc = KILN_OK;
        g_on_tick = true;
        g_server = 0x1000;
        api.world = [](uint32_t kind) { return kind == KILN_WORLD_SERVER ? g_server : uintptr_t{0}; };
        api.on_tick_thread = [] { return g_on_tick; };
        g_api = &api;
        chat.header = {sizeof chat, KILN_CHAT_VERSION};
        chat.find_player = &find_player;
        players.header = {sizeof players, KILN_PLAYERS_VERSION};
        players.get = &get_player;
        saves.header = {sizeof saves, KILN_SAVES_VERSION};
        saves.request = &save_request;
        S.chat = &chat;
        S.players = nullptr;
        S.saves = &saves;
        g_side = KILN_SIDE_SERVER;
    }
    ~Fixture() { S.chat = nullptr, S.players = nullptr, S.saves = nullptr, g_api = nullptr; }
    EmfWorld* w() { return reinterpret_cast<EmfWorld*>(g_server); }
    EmfWorld* c() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x2000}); }  // a client world: not the server's
    // a connected player whose name kiln.chat gives (EMF: the name in the player's connection record)
    void player(uint32_t entity, const char* name) {
        KilnChatPlayer p{};
        p.size = sizeof p, p.entity = entity, p.connection = entity + 0x40, p.account = entity + 0xA0;
        std::snprintf(p.name, sizeof p.name, "%s", name);
        g_roster.push_back(p);
    }
    // EMF's "players' chat is off here": no kiln.chat
    void chat_off() { S.chat = nullptr; }
    template <class F>
    void in_callback(F f) {
        g_on_tick = true;
        f();
    }
    template <class F>
    void off_thread(F f) {
        g_on_tick = false;
        f();
        g_on_tick = true;
    }
};

bool logged(const std::string& needle) {
    for (const auto& l : g_lines)
        if (l.find(needle) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST_CASE("player_name: the name in the player's connection record; false without records, for a non-player or a client world") {
    Fixture f;
    f.player(2, "Ember");
    char buf[64] = "junk";
    CHECK(api_player_name(f.w(), 2, buf, sizeof buf));
    CHECK(std::string(buf) == "Ember");
    char tiny[4];
    CHECK(api_player_name(f.w(), 2, tiny, sizeof tiny));
    CHECK(std::string(tiny) == "Emb");  // cut to size - 1
    CHECK_FALSE(api_player_name(f.w(), 3, buf, sizeof buf));  // no such player
    CHECK(buf[0] == '\0');
    CHECK_FALSE(api_player_name(f.c(), 2, buf, sizeof buf));  // a client world
    f.chat_off();  // players' chat is off (and no kiln.players either): no records
    CHECK_FALSE(api_player_name(f.w(), 2, buf, sizeof buf));
}

TEST_CASE("player_name: a short buffer is cut between characters, never inside one") {
    Fixture f;
    f.player(2, "Zo\xc3\xab");  // Zoe with a diaeresis: 4 bytes, the last two one letter
    char whole[5];
    CHECK(api_player_name(f.w(), 2, whole, sizeof whole));
    CHECK(std::string(whole) == "Zo\xc3\xab");
    char tiny[4];
    CHECK(api_player_name(f.w(), 2, tiny, sizeof tiny));
    CHECK(std::string(tiny) == "Zo");  // not "Zo" and half a letter
}

// EMF reads the name only from its connection records, which exist only while players' chat is on: without them it
// answers false. kiln-emf asks kiln.players next when kiln.chat has no name for the player (api_game.cpp); the parity
// table (docs/kiln/emf-parity.md) does not say that this is meant, so it is asserted as it is, not as a decision.
TEST_CASE("player_name: with players' chat off the name still comes from kiln.players [differs?] (player_name: kiln.players fallback not in the parity row)") {
    Fixture f;
    KilnPlayer p{};
    p.size = sizeof p, p.entity = 2, p.name_len = 5;
    std::snprintf(p.name, sizeof p.name, "Ember");
    g_known.push_back(p);
    S.players = &f.players;
    f.chat_off();
    char buf[64] = "junk";
    CHECK(api_player_name(f.w(), 2, buf, sizeof buf));  // EMF: false
    CHECK(std::string(buf) == "Ember");
    CHECK_FALSE(api_player_name(f.w(), 3, buf, sizeof buf));
    CHECK(buf[0] == '\0');
}

// EMF: the game's save function must be found, and a world save of this session loaded; the save runs at once inside
// a server callback and after the server world's next step anywhere else. Here kiln.saves has all of that: it keeps
// the game's function and session, and its request() "asks the game for a world save at the start of the next step"
// from any thread (kiln_saves.h). What kiln-emf adds is the three refusals below.
TEST_CASE("request_save: off without the game's function; needs this session's instance; runs on the server thread") {
    Fixture f;
    S.saves = nullptr;  // EMF: "RequestServerSave signature is not usable"
    CHECK_FALSE(api_request_save());
    CHECK(logged("kiln.saves is not available"));
    S.saves = &f.saves;
    g_save_rc = KILN_ERR_UNAVAILABLE;  // EMF: no load seen yet in this session; here kiln.saves has no save to ask for
    f.in_callback([] { CHECK_FALSE(api_request_save()); });
    CHECK(logged("the save request is off on this game build"));
    CHECK(g_requests.empty());
    g_save_rc = KILN_OK;
    f.in_callback([] { CHECK(api_request_save()); });
    REQUIRE(g_requests.size() == 1);
    CHECK(g_requests[0] == KILN_SAVE_REASON_REQUEST);
    // from another thread (a command file, the console): accepted too; kiln.saves holds it for the next step
    f.off_thread([] { CHECK(api_request_save()); });
    CHECK(g_requests.size() == 2);
}

TEST_CASE("request_save: a fault in the game's function is caught and logged; no server world refuses") {
    Fixture f;
    g_save_rc = KILN_ERR_INTERNAL;  // what kiln.saves answers when the game's function did not run
    f.in_callback([] { CHECK_FALSE(api_request_save()); });
    CHECK(logged("the save request is off on this game build"));  // EMF: "faulted"
    g_save_rc = KILN_OK;
    g_server = 0;  // this game hosts no world
    CHECK_FALSE(api_request_save());
    CHECK(logged("this game hosts no world"));
    CHECK(g_requests.empty());
}
