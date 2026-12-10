// SPDX-License-Identifier: MIT
// EMF's v15 command_sender cases as conformance checks of kiln-emf (kiln#215).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api_sender.cpp).
// There they enqueue lines in EMF's CommandCenter. Here the production commands.cpp is linked as it is and its own
// paths are used: a player's chat line reaches the subscription kiln-emf registered with a fake kiln.chat, a line of
// <game>/emf/commands.txt (the console) is taken by commands_poll_files(), commands_after_step() is the server world's
// next step, and the slots are the ones fill_commands() wires. The files are under a temporary folder (P.emf and
// P.config point there; the fixture removes it).
//
// Re-seated (2 of EMF's 2).
//
// What kiln-emf does with a player's line: EMF's CommandSender carries the player's account, connection handle and
// entity; the line from kiln.chat carries the account and the entity (the connection handle is not part of
// EmfCommandSender). A command a player runs from the chat must be one for players (EMF_COMMAND_PLAYERS) unless the
// player is an admin of [chat], so the commands of these cases are registered with that flag. commands.cpp keeps its
// registrations in module statics with no reset: each case registers a command of its own, and what a callback records
// is guarded by the case's generation.
#include <doctest.h>

#include <unistd.h>

#include <cstdarg>
#include <fstream>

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
static Mod mod;
static std::vector<std::string> g_lines;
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
bool guarded(Mod*, const char*, ThunkFn fn, void* ctx) { return fn(ctx), true; }
std::string path_utf8(const std::filesystem::path& p) { return p.string(); }
std::string settings_summary(const Mod*) { return {}; }
bool settings_set_text(const char*, const char*, const char*, std::string*) { return false; }
}  // namespace kemf
using namespace kemf;

namespace {

KilnChatReceiveFn g_receive = nullptr;  // the subscription kiln-emf registered with kiln.chat
int g_gen = 0;
const EmfApi* g_table = nullptr;  // the case's table, for the commands that ask who typed them

KilnResult KILN_CALL subscribe(KilnOwner, KilnChatReceiveFn fn, void*, KilnHandle* out) {
    g_receive = fn;
    *out = 1;
    return KILN_OK;
}
KilnResult KILN_CALL status(KilnChatStatus* out) {
    out->receive_hooked = 1;
    return KILN_OK;
}

struct Seen {
    int gen;
    bool ok;
    EmfCommandSender sender;
};
std::vector<Seen> g_seen;
uint32_t g_size = 0;  // the size field the "sized" command asks with

void me(EmfWorld*, int, const char* const*, void* user) {
    if (static_cast<int>(reinterpret_cast<intptr_t>(user)) != g_gen) return;
    EmfCommandSender s{};
    s.size = sizeof s;
    const bool ok = g_table->command_sender(&s);
    g_seen.push_back({g_gen, ok, s});
}

struct Fixture {
    std::filesystem::path root;
    KilnApi api{};
    KilnChatApi chat{};
    EmfApi table{};
    Fixture() {
        g_lines.clear(), g_seen.clear();
        g_receive = nullptr;
        ++g_gen;
        root = std::filesystem::temp_directory_path() / ("kiln-emf-conformance-sender-" + std::to_string(getpid()) + "-" + std::to_string(g_gen));
        std::filesystem::remove_all(root);
        std::filesystem::create_directories(root);
        P.config = P.emf = root;
        api.on_tick_thread = [] { return true; };
        g_api = &api;
        chat.header = {sizeof chat, KILN_CHAT_VERSION};
        chat.subscribe = &subscribe;
        chat.status = &status;
        S.chat = &chat;
        table.size = sizeof table;
        table.version = EMF_API_VERSION;
        fill_commands(&table);
        g_table = &table;
        commands_on_ready();
        step();  // what an earlier case left waiting runs for nobody of this one
        g_seen.clear(), g_lines.clear();
    }
    ~Fixture() {
        step();
        S.chat = nullptr, g_api = nullptr, g_table = nullptr;
        emf::api_ref() = nullptr;
        std::error_code ec;
        std::filesystem::remove_all(root, ec);
    }
    EmfWorld* w() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x4000}); }
    void step() { commands_after_step(w(), EMF_WORLD_SERVER); }
    // a player's typed line, as kiln.chat hands it over (before the step)
    void say(uint64_t account, uint32_t entity, const std::string& text) {
        REQUIRE(g_receive);
        KilnChatMessage m{};
        m.size = sizeof m;
        m.sender.size = sizeof m.sender;
        m.sender.entity = entity;
        m.sender.account = account;
        m.text = kstr(text);
        CHECK(g_receive(&m, nullptr));  // a command is consumed: nobody else sees the line
    }
    // a line typed into the console: emf/commands.txt, taken while the server world steps
    void console(const std::string& line) {
        std::ofstream(P.emf / "commands.txt") << line << "\n";
        commands_server_pre();
        commands_poll_files();
    }
    bool add(const char* name, EmfCommandCallback cb) {
        EmfCommandDef d{};
        d.size = sizeof d;
        d.name = name;
        d.help = "";
        d.cb = cb;
        d.user = reinterpret_cast<void*>(static_cast<intptr_t>(g_gen));
        d.flags = EMF_COMMAND_PLAYERS;
        return table.register_command_ex(&d);
    }
};

}  // namespace

TEST_CASE("api v15: command_sender tells who typed the running command; false outside commands; has_v15") {
    Fixture f;
    EmfCommandSender outside{};
    outside.size = sizeof outside;
    CHECK_FALSE(f.table.command_sender(&outside));
    REQUIRE(f.add("me", me));
    f.say(0xABCDEF0123456789ull, 7, "/me");
    f.step();
    REQUIRE(g_seen.size() == 1);
    CHECK(g_seen[0].ok);
    CHECK(g_seen[0].sender.from_chat == 1);
    CHECK(g_seen[0].sender.account == 0xABCDEF0123456789ull);
    CHECK(g_seen[0].sender.entity == 7u);
    f.console("me");  // typed into the console
    f.step();
    REQUIRE(g_seen.size() == 2);
    CHECK(g_seen[1].ok);
    CHECK(g_seen[1].sender.from_chat == 0);
    CHECK(g_seen[1].sender.entity == 0u);
    EmfCommandSender tiny{};
    tiny.size = 4;
    CHECK_FALSE(f.table.command_sender(&tiny));

    emf::api_ref() = &f.table;
    CHECK(emf::has_v15());
    EmfApi old = f.table;
    old.size = static_cast<uint32_t>(offsetof(EmfApi, command_sender));
    emf::api_ref() = &old;
    CHECK_FALSE(emf::has_v15());
    emf::api_ref() = nullptr;
}

TEST_CASE("api sizes: command_sender takes the v15 size; less is refused") {
    Fixture f;
    constexpr uint32_t kCommandSenderV15Size = offsetof(EmfCommandSender, pad) + sizeof(EmfCommandSender::pad);  // EMF's
    static_assert(kCommandSenderV15Size == sizeof(EmfCommandSender), "the v15 size is the whole struct");
    REQUIRE(f.add("sized", [](EmfWorld*, int, const char* const*, void* user) {
        if (static_cast<int>(reinterpret_cast<intptr_t>(user)) != g_gen) return;
        EmfCommandSender s{};
        s.size = g_size;
        g_seen.push_back({g_gen, g_table->command_sender(&s), s});
    }));
    g_size = kCommandSenderV15Size;
    f.console("sized");
    f.step();
    g_size = kCommandSenderV15Size - 1;
    f.console("sized");
    f.step();
    REQUIRE(g_seen.size() == 2);
    CHECK(g_seen[0].ok);
    CHECK_FALSE(g_seen[1].ok);
}
