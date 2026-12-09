// SPDX-License-Identifier: MIT
// EMF's on_chat cases as conformance checks of kiln-emf (kiln#215; the same shape as test_api_chat.cpp).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api_chat.cpp).
// There they feed lines to EMF's note_chat_line / pump_chat_lines; here the production commands.cpp is linked as it
// is and its own path is used: commands_on_ready() subscribes to a fake kiln.chat, a player's line reaches the
// subscription kiln-emf registered, commands_after_step() is the server world's next step, and the table slot is
// the one fill_commands() wires.
//
// Holds: on_chat (2 cases). Left to other files: chat_tell / chat_broadcast (test_api_chat.cpp), player_name and
// request_save (test_api_chat_game.cpp), player_character_name and player_permissions (test_api_chat_v40.cpp), the
// emf.hpp helpers (test_api_chat_helpers.cpp).
//
// What kiln.chat does for EMF's own plumbing: EMF's note_chat_line takes (account, connection, text) and finds the
// entity itself (entity 0 when it cannot); kiln.chat's message carries the sender's entity, 0 when it has no
// connection record. EMF's "faulted and was switched off" log line is written by guarded() (seh.cpp, Win32
// structured exceptions); here guarded() is a stand-in that reports a fault the listener flags, so the case asserts
// the switch-off (the listener is not called again), not that line. commands.cpp keeps its registrations in module
// statics with no reset: each case's listeners carry the case's generation and ignore calls of an earlier one.
#include <doctest.h>

#include <cstdarg>
#include <deque>

#include "emf_internal.h"

namespace kemf {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 7;
uint32_t g_side = KILN_SIDE_SERVER;
Services S;
Paths P;
thread_local Context t_ctx;
std::vector<std::unique_ptr<Mod>> g_mods;
static Mod mod;
static std::vector<std::string> g_lines;  // what the log would hold: kiln-emf's own lines and the refusals' reasons
static bool g_fault = false;              // set by a listener that "faults"; guarded() reports it
Mod* caller_mod(const void*) { return &mod; }
Mod* mod_of_address(const void*) { return &mod; }
Mod* find_mod(std::string_view) { return nullptr; }
const char* mod_name(const Mod*) { return "mod"; }
void refuse(const Mod*, const char* fn, const char* why, bool) { g_lines.push_back(std::string(fn) + " refused: " + why); }
void logf(int, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    g_lines.push_back(vformat(fmt, ap));
    va_end(ap);
}
uint64_t now_ms() { return 1000; }
bool guarded(Mod*, const char*, ThunkFn fn, void* ctx) {
    fn(ctx);
    const bool faulted = g_fault;
    g_fault = false;
    return !faulted;
}
std::string path_utf8(const std::filesystem::path& p) { return p.string(); }
std::string settings_summary(const Mod*) { return {}; }
bool settings_set_text(const char*, const char*, const char*, std::string*) { return false; }
}  // namespace kemf
using namespace kemf;

namespace {

KilnChatReceiveFn g_receive = nullptr;  // the subscription kiln-emf registered with kiln.chat
bool g_subscribe_ok = true;

struct Listener {
    int gen;
};
std::deque<Listener> g_listeners;  // stable addresses: the registrations outlive the case
int g_gen = 0;

struct Heard {
    EmfWorld* world;
    uint64_t account;
    uint32_t entity;
    std::string text;
};
std::vector<Heard> g_heard;
int g_fault_calls = 0;

void hear(EmfWorld* w, uint64_t account, uint32_t entity, const char* text, void* user) {
    if (static_cast<Listener*>(user)->gen != g_gen) return;
    g_heard.push_back({w, account, entity, text});
}
void faulting_listener(EmfWorld*, uint64_t, uint32_t, const char*, void* user) {
    if (static_cast<Listener*>(user)->gen != g_gen) return;
    ++g_fault_calls;
    g_fault = true;  // the stand-in for a crash inside the listener
}

KilnResult KILN_CALL subscribe(KilnOwner, KilnChatReceiveFn fn, void*, KilnHandle* out) {
    if (!g_subscribe_ok) return KILN_ERR_UNAVAILABLE;
    g_receive = fn;
    *out = 1;
    return KILN_OK;
}
KilnResult KILN_CALL status(KilnChatStatus* out) {
    out->receive_hooked = 1;
    return KILN_OK;
}

struct Fixture {
    KilnApi api{};
    KilnChatApi chat{};
    EmfApi table{};
    explicit Fixture(bool chat_receives = true) {
        g_lines.clear(), g_heard.clear();
        g_receive = nullptr;
        P.config = P.emf = std::filesystem::temp_directory_path() / "kiln-emf-conformance-chat-on-chat";  // not the CWD
        g_fault = false;
        g_fault_calls = 0;
        ++g_gen;
        g_api = &api;
        api.on_tick_thread = [] { return true; };
        chat.header = {sizeof chat, KILN_CHAT_VERSION};
        chat.subscribe = &subscribe;
        chat.status = &status;
        S.chat = &chat;
        fill_commands(&table);
        start_chat(chat_receives);
        step();  // lines of an earlier case that were still waiting: told to nobody of this one
        g_heard.clear(), g_lines.clear();
    }
    ~Fixture() { S.chat = nullptr, g_api = nullptr; }
    // kiln-emf's startup: subscribes to kiln.chat; when that is refused, players' chat is off here
    void start_chat(bool receives) {
        g_subscribe_ok = receives;
        commands_on_ready();
    }
    Listener* listener() {
        g_listeners.push_back({g_gen});
        return &g_listeners.back();
    }
    EmfWorld* w() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x1000}); }
    // a player's typed line, as kiln.chat hands it over (before the step); entity 0: no connection record found
    void say(uint64_t account, uint32_t entity, const std::string& text) {
        REQUIRE(g_receive);
        KilnChatMessage m{};
        m.size = sizeof m;
        m.sender.size = sizeof m.sender;
        m.sender.entity = entity;
        m.sender.account = account;
        m.text = kstr(text);
        CHECK_FALSE(g_receive(&m, nullptr));  // a line that is no command is left in the chat as usual
    }
    // the server world's next step
    void step() { commands_after_step(w(), EMF_WORLD_SERVER); }
};

bool logged(const std::string& needle) {
    for (const auto& l : g_lines)
        if (l.find(needle) != std::string::npos) return true;
    return false;
}

}  // namespace

TEST_CASE("on_chat: refused while players' chat is off; lines reach every listener on the server world with the entity") {
    Fixture f(false);  // kiln.chat refuses the subscription: players' lines do not reach mods here
    Listener* l = f.listener();
    CHECK_FALSE(f.table.on_chat(hear, l));
    CHECK(logged("on_chat refused"));
    CHECK(g_receive == nullptr);  // EMF dropped a line at once, with no listener; here no line arrives at all
    f.start_chat(true);
    REQUIRE(f.table.on_chat(hear, l));
    CHECK_FALSE(f.table.on_chat(nullptr, nullptr));
    f.say(0xA1, 3, "hello");
    f.say(0xC3, 0, "who am i");  // EMF: an account it could not tell the entity of; here: no record, entity 0
    CHECK(g_heard.empty());      // not before the server world's step
    f.step();
    REQUIRE(g_heard.size() == 2);
    CHECK(g_heard[0].world == f.w());
    CHECK(g_heard[0].account == 0xA1);
    CHECK(g_heard[0].entity == 3u);
    CHECK(g_heard[0].text == "hello");
    CHECK(g_heard[1].entity == 0u);  // could not be told
    f.step();
    CHECK(g_heard.size() == 2);  // each line once
}

TEST_CASE("on_chat: at most 256 lines wait for the step (the rest dropped, logged); a faulting listener is switched off") {
    Fixture f;
    REQUIRE(f.table.on_chat(faulting_listener, f.listener()));
    REQUIRE(f.table.on_chat(hear, f.listener()));
    for (int i = 0; i < 300; ++i) f.say(0xA1, 3, "spam " + std::to_string(i));
    CHECK(logged("more than 256"));  // kiln-emf says so once per run
    f.step();
    CHECK(g_heard.size() == 256);
    CHECK(g_heard.front().text == "spam 0");  // the first 256 are kept, the rest dropped
    CHECK(g_fault_calls == 1);                // faulted on its first line and was switched off (EMF also logs that)
    f.say(0xA1, 3, "after");
    f.step();
    CHECK(g_heard.back().text == "after");
    CHECK(g_fault_calls == 1);  // still off
}
