// SPDX-License-Identifier: MIT
// EMF's emf.hpp chat helper cases as conformance checks of kiln-emf (kiln#215).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api_chat.cpp).
// emf.hpp is the header a mod is built with, and kiln-emf ships it (include/emf/emf.hpp), so these cases apply as
// they are: emf::init() takes a table, and emf::tell / broadcast / player_name / on_chat / request_save /
// character_name / has_v19 / has_v30 go through it. The table is filled by the production fill_game(),
// fill_commands() and fill_v40() (api_game.cpp, commands.cpp, api_v40.cpp linked as they are), so the slot wiring of
// all three is covered; the fake services under them are those of the other conformance files.
//
// Holds: "emf.hpp v19 helpers" and "emf.hpp v30 helpers" (2 cases). Left to other files: the calls themselves
// (test_api_chat.cpp, test_api_chat_on_chat.cpp, test_api_chat_game.cpp, test_api_chat_v40.cpp); the table's layout
// is tests/abi_test.cpp's.
//
// Where the helpers meet a Kiln fact the case says so: with no player of that entity kiln.chat has nothing to name
// (EMF: no connection records), and the save is asked of kiln.saves (EMF: its own save function).
#include <doctest.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <map>

#if defined(__SANITIZE_ADDRESS__)
#include <sanitizer/lsan_interface.h>
#endif

#include "character_name.h"
#include "emf/emf.hpp"
#include "emf_internal.h"

namespace kemf {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 7;
uint32_t g_side = KILN_SIDE_SERVER;
Services S;
Paths P;
thread_local Context t_ctx;
std::vector<std::unique_ptr<Mod>> g_mods;
std::mutex g_mods_mutex;
static Mod mod;
static std::vector<std::string> g_lines;
static bool g_on_tick = true;
Mod* caller_mod(const void*) { return &mod; }
Mod* mod_of_address(const void*) { return &mod; }
Mod* find_mod(std::string_view) { return nullptr; }
const char* mod_name(const Mod*) { return "mod"; }
bool valid_mod_id(std::string_view) { return true; }
void unsupported(const Mod*, const char* fn, const char* why) { g_lines.push_back(std::string(fn) + " unsupported: " + why); }
void refuse(const Mod*, const char* fn, const char* why, bool) { g_lines.push_back(std::string(fn) + " refused: " + why); }
void note_call(const char*) {}
void logf(int, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    g_lines.push_back(vformat(fmt, ap));
    va_end(ap);
}
void mod_logf(const Mod*, int, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    g_lines.push_back(vformat(fmt, ap));
    va_end(ap);
}
uint64_t now_ms() { return 1000; }
uint64_t qpc_ns() { return 0; }
uint32_t server_session() { return 1; }
bool windows_want_frame() { return false; }
EmfWorld* world_of_kind(uint32_t kind) { return reinterpret_cast<EmfWorld*>(g_api->world(kind)); }
bool on_thread_of(EmfWorld* w) { return g_on_tick && w == world_of_kind(KILN_WORLD_SERVER); }
bool guarded(Mod*, const char*, ThunkFn fn, void* ctx) { return fn(ctx), true; }
uint32_t type_size(uint32_t) { return 0; }
std::wstring to_wide(std::string_view s) { return std::wstring(s.begin(), s.end()); }
std::string path_utf8(const std::filesystem::path& p) { return p.string(); }
bool write_file_atomic(const std::filesystem::path&, std::string_view) { return false; }
void io_post(const char*, std::function<void()>) {}
void players_world_loaded() {}
uint32_t spawn_pickup_for(Mod*, uint32_t, uint32_t, KilnVec3) { return 0; }
std::string settings_summary(const Mod*) { return {}; }
bool settings_set_text(const char*, const char*, const char*, std::string*) { return false; }
void fill_spawn(EmfApi*) {}
void fill_terrain(EmfApi*) {}
}  // namespace kemf
using namespace kemf;

namespace {

struct Line {
    KilnEntity to, speaker;  // speaker 0: a notice with no name (EMF's system line)
    std::string text;
};
std::vector<Line> g_sent;
std::vector<KilnChatPlayer> g_roster;
std::vector<std::function<void()>> g_posted;
std::map<uint32_t, std::string> g_names;  // the game's custom strings: entity -> character name
std::vector<uint32_t> g_requests;
KilnChatReceiveFn g_receive = nullptr;
// on_chat's registrations live in commands.cpp's statics for the rest of the run: what they hear goes to statics, and a
// registration of an earlier case (another generation) ignores calls
std::vector<std::string> g_said;
int g_said_gen = 0;

KilnResult KILN_CALL find_player(KilnEntity entity, KilnChatPlayer* out) {
    for (const auto& p : g_roster)
        if (p.entity == entity && entity) return *out = p, KILN_OK;
    return KILN_ERR_NOT_FOUND;
}
KilnResult KILN_CALL list_players(KilnChatPlayer* out, uint32_t cap, uint32_t* count) {
    *count = static_cast<uint32_t>(g_roster.size());
    for (uint32_t i = 0; out && i < std::min(cap, *count); ++i) out[i] = g_roster[i];
    return KILN_OK;
}
KilnResult KILN_CALL send_by(KilnOwner, KilnEntity to, KilnStr text, uint32_t*) {
    g_sent.push_back({to, 0, std::string(text.ptr, text.len)});
    return KILN_OK;
}
KilnResult KILN_CALL say_by(KilnOwner, KilnEntity speaker, KilnStr text, KilnEntity to) {
    g_sent.push_back({to, speaker, std::string(text.ptr, text.len)});
    return KILN_OK;
}
KilnResult KILN_CALL subscribe(KilnOwner, KilnChatReceiveFn fn, void*, KilnHandle* out) {
    g_receive = fn;
    *out = 1;
    return KILN_OK;
}
KilnResult KILN_CALL chat_status(KilnChatStatus* out) {
    out->receive_hooked = 1;
    return KILN_OK;
}
KilnResult KILN_CALL save_request(uint32_t reason) {
    g_requests.push_back(reason);
    return KILN_OK;
}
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

// One dedicated server per case, and the table a mod gets from kiln-emf.
struct Fixture {
    KilnApi api{};
    KilnChatApi chat{};
    KilnPlayersApi players{};
    KilnSavesApi saves{};
    EmfApi table{};
    Fixture() {
        g_sent.clear(), g_roster.clear(), g_posted.clear(), g_names.clear(), g_requests.clear(), g_lines.clear();
        g_receive = nullptr;
        P.config = P.emf = std::filesystem::temp_directory_path() / "kiln-emf-conformance-chat-helpers";  // not the CWD
        g_on_tick = true;
        g_side = KILN_SIDE_SERVER;
        api.world = [](uint32_t kind) { return kind == KILN_WORLD_SERVER ? uintptr_t{0x1000} : uintptr_t{0}; };
        api.on_tick_thread = [] { return g_on_tick; };
        api.on_world_thread = [](uint32_t kind) { return g_on_tick && kind == KILN_WORLD_SERVER; };
        api.post = [](KilnOwner, KilnTaskFn fn, void* user) -> KilnResult {
            g_posted.push_back([fn, user] { fn(user); });
            return KILN_OK;
        };
        g_api = &api;
        mod.owner = 42;
        chat.header = {sizeof chat, KILN_CHAT_VERSION};
        chat.find_player = &find_player;
        chat.players = &list_players;
        chat.send_by = &send_by;
        chat.say_by = &say_by;
        chat.subscribe = &subscribe;
        chat.status = &chat_status;
        saves.header = {sizeof saves, KILN_SAVES_VERSION};
        saves.request = &save_request;
        g_items.header = {sizeof g_items, KILN_ITEMS_VERSION};
        g_items.container_name = &read_name;
        players.header = {sizeof players, KILN_PLAYERS_VERSION};
        players.character_name = &character_name;
        S.chat = &chat;
        S.players = nullptr;
        S.saves = nullptr;
        table.size = sizeof table;
        table.version = EMF_API_VERSION;
        fill_game(&table);
        fill_commands(&table);
        fill_v40(&table);
        commands_on_ready();  // on_chat needs kiln.chat's subscription, as at startup
    }
    ~Fixture() { S.chat = nullptr, S.players = nullptr, S.saves = nullptr, g_api = nullptr; }
    EmfWorld* w() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x1000}); }
    void player(uint32_t entity, const char* name) {
        KilnChatPlayer p{};
        p.size = sizeof p, p.entity = entity, p.connection = entity + 0x40, p.account = entity + 0xA0;
        std::snprintf(p.name, sizeof p.name, "%s", name);
        g_roster.push_back(p);
    }
    template <class F>
    void in_callback(F f) {
        g_on_tick = true;
        f(w());
    }
    void step() {
        auto tasks = std::move(g_posted);
        g_posted.clear();
        g_on_tick = true;
        for (auto& t : tasks) t();
    }
};

std::vector<std::string> texts_to(KilnEntity to) {
    std::vector<std::string> out;
    for (const auto& l : g_sent)
        if (l.to == to) out.push_back(l.text);
    return out;
}

}  // namespace

TEST_CASE("emf.hpp v19 helpers: tell, broadcast, player_name, on_chat, request_save through the table") {
    Fixture f;
    f.player(1, "Ember");
    REQUIRE(emf::init(&f.table));
    CHECK(emf::has_v19());
    f.in_callback([](EmfWorld* w) { CHECK(emf::tell(emf::World(w), 1, "100% sure")); });  // no format: '%' stays
    REQUIRE(g_sent.size() == 1);
    CHECK(g_sent[0].text == "100% sure");
    CHECK(emf::broadcast("all"));
    f.step();
    CHECK(texts_to(1) == std::vector<std::string>{"100% sure", "all"});
    CHECK_FALSE(emf::player_name(emf::World(f.w()), 2).has_value());  // no player here to name (EMF: no connection records)
    CHECK(emf::player_name(emf::World(f.w()), 1) == std::optional<std::string>("Ember"));
    g_said.clear();
    const int gen = ++g_said_gen;
    // emf.hpp keeps the callback's holder for as long as the mod lives (it has no way to take it back): not a leak here
#if defined(__SANITIZE_ADDRESS__)
    __lsan_disable();
#endif
    const bool registered = emf::on_chat("test", [gen](emf::World, uint64_t, uint32_t, const std::string& t) {
        if (gen == g_said_gen) g_said.push_back(t);  // a registration of an earlier case hears nothing
    });
#if defined(__SANITIZE_ADDRESS__)
    __lsan_enable();
#endif
    CHECK(registered);
    REQUIRE(g_receive);
    KilnChatMessage m{};
    m.size = sizeof m;
    m.sender.size = sizeof m.sender;
    m.sender.entity = 1;
    m.sender.account = 0xA1;
    m.text = kstr("hi");
    CHECK_FALSE(g_receive(&m, nullptr));
    commands_after_step(f.w(), EMF_WORLD_SERVER);
    CHECK(g_said == std::vector<std::string>{"hi"});
    S.saves = nullptr;  // no kiln.saves: nothing to ask (EMF: no save function)
    CHECK_FALSE(emf::request_save());
    S.saves = &f.saves;
    CHECK(emf::request_save());
    CHECK(g_requests == std::vector<uint32_t>{KILN_SAVE_REASON_REQUEST});
}

TEST_CASE("emf.hpp v30 helpers: tell and broadcast with system, character_name, has_v30") {
    Fixture f;
    f.player(1, "Ember");
    f.player(2, "Runa");
    REQUIRE(emf::init(&f.table));
    CHECK(emf::has_v30());
    f.in_callback([](EmfWorld* w) {
        CHECK(emf::tell(emf::World(w), 1, "system", true));
        CHECK(emf::tell(emf::World(w), 1, "plain"));
    });
    REQUIRE(g_sent.size() == 2);
    CHECK(g_sent[0].speaker == 0);  // a notice with no name
    CHECK(g_sent[1].speaker == 1);  // a plain line is the player's own
    CHECK(emf::broadcast("all system", true));
    REQUIRE(g_sent.size() == 3);  // one notice for everyone
    CHECK(g_sent[2].to == 0);
    CHECK(g_sent[2].speaker == 0);
    CHECK(emf::broadcast("all plain"));
    f.step();
    CHECK(g_sent.size() == 5);
    CHECK(texts_to(1).back() == "all plain");
    CHECK(texts_to(2).back() == "all plain");
    S.players = &f.players;
    CHECK_FALSE(emf::character_name(emf::World(f.w()), 1).has_value());  // no name table entry in this world
    g_names[2] = "Character 2";
    const auto name = emf::character_name(emf::World(f.w()), 2);
    REQUIRE(name.has_value());
    CHECK(*name == "Character 2");
}
