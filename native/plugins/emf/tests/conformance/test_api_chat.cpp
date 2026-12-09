// SPDX-License-Identifier: MIT
// EMF's chat API cases as conformance checks of kiln-emf (kiln#215, step 2; the pilot file).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api_chat.cpp).
// There they run through EMF's core over a fake world; here the same calls go through kiln-emf's production
// api_game.cpp over a fake kiln.chat and kiln.client. What a case asserts is the documented behaviour of the call:
// what it returns and which lines reach which player. EMF's own plumbing (its outbox, connection handles and log
// wording) has no counterpart here, so those assertions became the Kiln fact that stands for them, each with a note.
//
// A case tagged [differs] asserts what kiln-emf does where that is not what EMF does; the tag's text names the row in
// docs/kiln/emf-parity.md. `conformance_api_chat --test-case="*[differs]*" --list-test-cases` is the list of differences.
//
// EMF's other cases in this file are in the files named after the kiln-emf source they exercise:
// test_api_chat_on_chat.cpp (on_chat, 2; commands.cpp), test_api_chat_game.cpp (player_name 2, request_save 2;
// api_game.cpp), test_api_chat_v40.cpp (player_character_name 2, player_permissions 1; api_v40.cpp) and
// test_api_chat_helpers.cpp (the emf.hpp helpers, 2). Not re-seated anywhere: the table's layout (1, tests/abi_test.cpp
// has it) and "refused lines use none of the budget" (no budget here).
// The doctest main is conformance/doctest_main.cpp, compiled once by tests/run.sh.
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
static uint64_t clock_ms = 1000;
uint64_t now_ms() { return clock_ms; }
static uint32_t session_id = 1;
uint32_t server_session() { return session_id; }
bool windows_want_frame() { return false; }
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
bool g_on_tick = true, g_send_ok = true;
uintptr_t g_server = 0x1000;
uint32_t g_host = 0;  // the hosting game's own player, 0 on a dedicated server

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
    if (!g_send_ok) return KILN_ERR_UNAVAILABLE;
    g_sent.push_back({to, 0, std::string(text.ptr, text.len)});
    return KILN_OK;
}
KilnResult KILN_CALL say_by(KilnOwner, KilnEntity speaker, KilnStr text, KilnEntity to) {
    if (!g_send_ok) return KILN_ERR_UNAVAILABLE;
    g_sent.push_back({to, speaker, std::string(text.ptr, text.len)});
    return KILN_OK;
}

// One game per case: a dedicated server by default (EMF's Fixture(true)), or a game someone hosts.
struct Fixture {
    KilnApi api{};
    KilnChatApi chat{};
    KilnClientApi client{};
    KilnUiApi ui{};  // a hosted game shows the host's lines as kiln.ui notes
    explicit Fixture(bool dedicated = true) {
        g_sent.clear(), g_roster.clear(), g_posted.clear(), g_lines.clear(), g_notes.clear();
        g_on_tick = g_send_ok = true;
        g_server = 0x1000;
        g_host = 0;
        api.world = [](uint32_t kind) { return kind == KILN_WORLD_SERVER ? g_server : uintptr_t{0}; };
        api.on_tick_thread = [] { return g_on_tick; };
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
        S.chat = &chat;
        S.ui = nullptr;
        S.client = nullptr;
        g_side = dedicated ? KILN_SIDE_SERVER : KILN_SIDE_CLIENT;
        if (!dedicated) {
            client.header = {sizeof client, KILN_CLIENT_VERSION};
            client.state = [](KilnClientState* out) -> KilnResult {
                out->session = g_host ? KILN_SESSION_HOST : KILN_SESSION_NONE;
                out->local_player = g_host;
                return KILN_OK;
            };
            S.client = &client;
            ui.header = {sizeof ui, KILN_UI_VERSION};
            ui.set_demand = [](uint32_t) {};
            ui.subscribe_frame = [](KilnOwner, KilnUiFrameFn, void*, KilnHandle* out) -> KilnResult { return *out = 1, KILN_OK; };
            S.ui = &ui;
        }
    }
    ~Fixture() { S.chat = nullptr, S.client = nullptr, S.ui = nullptr, g_api = nullptr, g_side = KILN_SIDE_SERVER; }
    EmfWorld* w() { return reinterpret_cast<EmfWorld*>(g_server); }
    EmfWorld* c() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x2000}); }  // a client world: not the server's
    void player(uint32_t entity) {
        KilnChatPlayer p{};
        p.size = sizeof p, p.entity = entity, p.connection = entity + 0x40, p.account = entity + 0xA0;
        g_roster.push_back(p);
    }
    void host_player(uint32_t id) { g_host = id; }
    // EMF's "players' chat is off here" ([chat] players=0, or its chat functions not found): here, no kiln.chat
    void chat_off() { S.chat = nullptr; }
    void chat_on() { S.chat = &chat; }
    // inside a server callback: on the tick thread
    template <class F>
    void in_callback(F f) {
        g_on_tick = true;
        f(w());
    }
    // any other thread
    template <class F>
    void off_thread(F f) {
        g_on_tick = false;
        f();
        g_on_tick = true;
    }
    // the server world's next step: what was posted runs
    void step() {
        auto tasks = std::move(g_posted);
        g_posted.clear();
        g_on_tick = true;
        for (auto& t : tasks) t();
    }
};

bool logged(const std::string& needle) {
    for (const auto& l : g_lines)
        if (l.find(needle) != std::string::npos) return true;
    return false;
}
std::vector<std::string> notes() {
    std::vector<std::string> out;
    for (const auto& n : g_notes) out.push_back(n.text);
    return out;
}
std::vector<std::string> texts_to(KilnEntity to) {
    std::vector<std::string> out;
    for (const auto& l : g_sent)
        if (l.to == to) out.push_back(l.text);
    return out;
}

}  // namespace

// EMF: "each line goes to the outbox with the player's handle and account". Here: each line goes to kiln.chat for
// that player, under the player's own name (kiln.chat supplies the connection and account).
TEST_CASE("chat_tell: in a server callback, each line goes to the player") {
    Fixture f;
    f.player(3);
    bool ok = false;
    f.in_callback([&](EmfWorld* w) { ok = api_chat_tell(w, 3, "Welcome!\nRules: be nice\x07"); });
    CHECK(ok);
    REQUIRE(g_sent.size() == 2);
    CHECK(g_sent[0].to == 3);
    CHECK(g_sent[0].speaker == 3);
    CHECK(g_sent[0].text == "Welcome!");
    CHECK(g_sent[1].text == "Rules: be nice?");  // control characters become '?'
    CHECK(notes().empty());
    CHECK(logged("[tell 3] Welcome!"));  // EMF's log line reads "chat to player 3: Welcome!"
}

TEST_CASE("chat_tell: at most 10 lines per call, then one '...' line") {
    Fixture f;
    f.player(1);
    std::string text;
    for (int i = 0; i < 14; ++i) text += "line " + std::to_string(i) + "\n";
    f.in_callback([&](EmfWorld* w) { CHECK(api_chat_tell(w, 1, text.c_str())); });
    REQUIRE(g_sent.size() == 11);
    CHECK(g_sent[9].text == "line 9");
    CHECK(g_sent[10].text == "...");
}

TEST_CASE("chat_tell: refused for a client world, an unknown player, no text, or players' chat off; logged") {
    Fixture f;
    f.player(1);
    f.in_callback([&](EmfWorld* w) {
        CHECK_FALSE(api_chat_tell(f.c(), 1, "hi"));
        CHECK_FALSE(api_chat_tell(w, 5, "hi"));  // no entry for 5
        CHECK_FALSE(api_chat_tell(w, 1, ""));
        CHECK_FALSE(api_chat_tell(w, 1, nullptr));
        f.chat_off();
        CHECK_FALSE(api_chat_tell(w, 1, "hi"));
    });
    CHECK(g_sent.empty());
    CHECK(logged("not a server world"));
    CHECK(logged("no such player"));
    CHECK(logged("kiln.chat is not available"));  // EMF: "players' chat is off here"
}

TEST_CASE("chat_tell: outside a callback it is sent after the server world's next step, if that world still runs") {
    Fixture f;
    f.player(2);
    f.off_thread([&] { CHECK(api_chat_tell(f.w(), 2, "later")); });
    CHECK(g_sent.empty());
    f.step();
    REQUIRE(g_sent.size() == 1);
    CHECK(g_sent[0].text == "later");
    f.off_thread([&] { CHECK(api_chat_tell(f.w(), 2, "too late")); });
    ++session_id;  // a new session before the next step: the line is for a world that is gone
    f.step();
    CHECK(g_sent.size() == 1);
    CHECK(logged("not sent"));
}

TEST_CASE("chat_tell: in a game you host, a line for the host is a notify (its own game does not show server lines)") {
    Fixture f(false);
    f.host_player(1);
    f.player(1);
    f.player(2);
    f.in_callback([&](EmfWorld* w) {
        CHECK(api_chat_tell(w, 1, "for the host\nsecond"));
        CHECK(api_chat_tell(w, 2, "for the guest"));
    });
    CHECK(notes() == std::vector<std::string>{"for the host", "second"});
    REQUIRE(g_sent.size() == 1);
    CHECK(g_sent[0].text == "for the guest");
    f.chat_off();  // without players' chat the host still gets its notes
    f.in_callback([&](EmfWorld* w) { CHECK(api_chat_tell(w, 1, "still")); });
    CHECK(notes().back() == "still");
}

// EMF: "a mod may send 30 lines in 10 s; more are refused whole, then a new window".
TEST_CASE("chat_tell / chat_broadcast: no line budget, a burst is sent whole [differs] (chat_tell, chat_broadcast: by design)") {
    Fixture f;
    f.player(1);
    const std::string ten = "1\n2\n3\n4\n5\n6\n7\n8\n9\n10";
    f.in_callback([&](EmfWorld* w) {
        for (int i = 0; i < 4; ++i) CHECK(api_chat_tell(w, 1, ten.c_str()));  // 40 lines, EMF stops at 30
        CHECK(api_chat_broadcast(ten.c_str()));
    });
    CHECK(g_sent.size() == 50);
    CHECK_FALSE(logged("more than 30"));
}

// EMF: "a full outbox refuses (logged)": its outbox holds a fixed number of lines. kiln.chat has no outbox to fill;
// what stands for it is kiln.chat refusing the line.
TEST_CASE("chat_tell: a line kiln.chat does not take refuses (logged)") {
    Fixture f;
    f.player(1);
    g_send_ok = false;
    f.in_callback([&](EmfWorld* w) { CHECK_FALSE(api_chat_tell(w, 1, "hi")); });
    CHECK(logged("kiln.chat could not send the line"));  // EMF: "too many chat lines are waiting"
}

// EMF queues one line for everyone; here each connected player gets a copy under their own name.
TEST_CASE("chat_broadcast: every connected player on a dedicated server; any thread") {
    Fixture f;
    f.player(1);
    f.player(2);
    f.off_thread([&] { CHECK(api_chat_broadcast("Server restart in 10 minutes\nsave your work")); });
    f.step();
    const std::vector<std::string> both{"Server restart in 10 minutes", "save your work"};
    CHECK(texts_to(1) == both);
    CHECK(texts_to(2) == both);
    CHECK(notes().empty());
    CHECK(logged("[broadcast] Server restart in 10 minutes"));  // EMF: "chat to everyone: ..."
    CHECK_FALSE(api_chat_broadcast(""));
    f.chat_off();  // a dedicated server without players' chat
    CHECK_FALSE(api_chat_broadcast("nobody"));
}

TEST_CASE("chat_broadcast: in a game you host the host gets a notify and the guests the line; without players' chat only the host") {
    Fixture f(false);
    f.host_player(1);
    f.player(1);
    f.player(2);
    CHECK(api_chat_broadcast("hello all"));
    CHECK(notes() == std::vector<std::string>{"hello all"});
    CHECK(texts_to(2) == std::vector<std::string>{"hello all"});
    CHECK(texts_to(1).empty());  // the host is not sent its own copy
    f.chat_off();
    CHECK(api_chat_broadcast("host only"));
    CHECK(notes().back() == "host only");
    CHECK(g_sent.size() == 1);
    // EMF also logs "shown to the host only" here; kiln-emf does not say so.
}

TEST_CASE("chat_broadcast on a joined client (this game hosts no server world): false, and no note") {
    Fixture f(false);
    f.host_player(1);
    g_server = 0;  // the server world is someone else's game
    CHECK_FALSE(api_chat_broadcast("not from a client"));
    CHECK(notes().empty());
    CHECK(g_sent.empty());
    CHECK(logged("this game hosts no world"));
}

TEST_CASE("chat_tell_ex (v30): EMF_CHAT_SYSTEM queues system lines, flags 0 plain ones; unknown flags are refused, logged") {
    Fixture f;
    f.player(2);
    f.in_callback([&](EmfWorld* w) {
        CHECK(api_chat_tell_ex(w, 2, "system line", EMF_CHAT_SYSTEM));
        CHECK(api_chat_tell_ex(w, 2, "plain line", 0));
        CHECK_FALSE(api_chat_tell_ex(w, 2, "odd", 2));
    });
    REQUIRE(g_sent.size() == 2);
    CHECK(g_sent[0].text == "system line");
    CHECK(g_sent[0].speaker == 0);  // a notice with no name
    CHECK(g_sent[1].text == "plain line");
    CHECK(g_sent[1].speaker == 2);
    CHECK(logged("chat_tell_ex refused: unknown flags"));  // EMF adds the value: "unknown flags 0x2"
    f.in_callback([&](EmfWorld* w) { CHECK(api_chat_tell(w, 2, "old call")); });
    REQUIRE(g_sent.size() == 3);
    CHECK(g_sent[2].speaker == 2);
}

TEST_CASE("chat_broadcast_ex (v30): EMF_CHAT_SYSTEM for every player; unknown flags are refused, logged") {
    Fixture f;
    f.player(1);
    f.player(2);
    CHECK(api_chat_broadcast_ex("restart soon", EMF_CHAT_SYSTEM));
    REQUIRE(g_sent.size() == 1);  // one notice for everyone
    CHECK(g_sent[0].to == 0);
    CHECK(g_sent[0].speaker == 0);
    CHECK(api_chat_broadcast_ex("plain", 0));
    CHECK(texts_to(1) == std::vector<std::string>{"plain"});
    CHECK(texts_to(2) == std::vector<std::string>{"plain"});
    CHECK_FALSE(api_chat_broadcast_ex("odd", 0x80));
    CHECK(logged("chat_broadcast_ex refused: unknown flags"));
}
