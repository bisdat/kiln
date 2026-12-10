// SPDX-License-Identifier: MIT
// EMF's v27 mod message cases as conformance checks of kiln-emf (kiln#215).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api_net.cpp). There
// they run through EMF's core state, its NetService (loopback) and a dispatcher whose step runs the queued callbacks.
// Here the production api_net.cpp is linked with the net/ service it adapts (EMF's own, MIT: net_service.cpp,
// net_link.cpp, net_line.cpp, net_peers.cpp) and the calls go through the slots fill_net() wires. What stands in for
// EMF's dispatcher is net_after_step() of the world kind a message is for. What stands in for EMF's "host check
// replaced" is what the adapter asks for it: kiln.client says this game hosts the world and its local player is entity 7
// (as tests/net_test.cpp does), plus a fake kiln.chat with that one player. The messages stay in the process (loopback);
// nothing is sent on the chat wire.
//
// A case tagged [differs] asserts what kiln-emf does where that is not what EMF does; the tag's text names the row in
// docs/kiln/emf-parity.md. [differs?] is a difference the parity table does not say is deliberate (the case asserts
// what kiln-emf does today). `conformance_test_api_net --test-case="*[differs*" --list-test-cases` lists both.
//
// Re-seated (3 of EMF's 4).
// Left out (1):
//  - "api v27: the net calls follow image_load": only the table's layout (tests/abi_test.cpp has the slots); every
//    case here fails if fill_net() leaves a slot empty.
//
// The adapter's module statics (the service, the channels, the queue of callbacks) are made new by net_shutdown() and
// net_on_ready() at the start of each case, as a restart of the plugin does.
// Where only the log wording differs, the case asserts Kiln's wording. refuse() and guarded() are test stubs: a faulting
// callback sets a flag, and guarded() then answers false and logs "faulted", as the production guard does.
#include <doctest.h>

#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "emf_internal.h"
#include "game_functions/net.g.h"
#include "net_bridge.h"
#include "net/net_service.h"

namespace kemf {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 1;
uint32_t g_side = KILN_SIDE_CLIENT;
Services S;
Paths P;
thread_local Context t_ctx;
static Mod mod;
static std::vector<std::string> g_lines;
static bool g_fault = false;  // a callback that "faults" sets it; guarded() then answers false, as a caught fault does
Mod* caller_mod(const void*) { return &mod; }
Mod* mod_of_address(const void*) { return &mod; }
void logf(int, const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    g_lines.push_back(vformat(fmt, ap));
    va_end(ap);
}
void mod_logf(const Mod*, int, const char*, ...) {}
void refuse(const Mod*, const char* fn, const char* why, bool) { g_lines.push_back(std::string(fn) + " refused: " + (why ? why : "")); }
void account(Mod*, uint64_t) {}
uint64_t qpc_ns() { return 0; }
static uint64_t g_now = 1000;
uint64_t now_ms() { return g_now; }
bool seh_copy(void* dst, const void* src, size_t n) {
    if (!dst || !src) return false;
    std::memcpy(dst, src, n);
    return true;
}
bool guarded(Mod*, const char* what, ThunkFn fn, void* ctx) {
    g_fault = false;
    fn(ctx);
    const bool ok = !g_fault;
    g_fault = false;
    if (!ok) g_lines.push_back(std::string(what) + " faulted");
    return ok;
}
std::string path_utf8(const std::filesystem::path& p) { return p.string(); }
static EmfWorld* const ws = reinterpret_cast<EmfWorld*>(0x1000);
static EmfWorld* const wc = reinterpret_cast<EmfWorld*>(0x2000);
bool on_thread_of(EmfWorld*) { return true; }
uint8_t world_kind_of(EmfWorld* w) { return w == ws ? EMF_WORLD_SERVER : w == wc ? EMF_WORLD_CLIENT : 0xff; }
EmfWorld* world_of_kind(uint32_t k) { return k == EMF_WORLD_SERVER ? ws : k == EMF_WORLD_CLIENT ? wc : nullptr; }
std::vector<std::unique_ptr<Mod>> g_mods;
std::mutex g_mods_mutex;
void core_note(std::string_view) {}
bool commands_is_admin(uint32_t p, uint64_t a) { return p == 7 && a == 123; }
}  // namespace kemf
using namespace kemf;

namespace {

// ---------------------------------------------------------------------------------------------- the fakes ------
KilnChatPlayer g_person{};
KilnGameFuncFn g_observe_fn = nullptr;
void* g_observe_user = nullptr;
KilnGameFuncDestroyFn g_observe_destroy = nullptr;
KilnHandle g_observe_handle = 0;
std::vector<std::pair<KilnGameFuncDestroyFn, void*>> g_retired_users;
KilnChatReceiveFn g_receive = nullptr;
std::array<uint8_t, 0xA0 * 7> g_infos{};
std::array<uint8_t, 0x40> g_game_server{};
std::array<uint8_t, 0x200> g_chat_system{};

KilnResult f_symbol(KilnStr, uintptr_t* p) {
    *p = 1;
    return KILN_OK;
}
KilnResult f_constant(KilnStr name, int64_t* p) {
    const auto n = sv(name);
    *p = n == "chat/gs.chat" ? 0x20 : n == "chat/sys.reader_pending" ? 0x14 : 12;
    return KILN_OK;
}
uintptr_t f_singleton(uintptr_t, KilnStr) { return reinterpret_cast<uintptr_t>(g_infos.data()); }
uint32_t KILN_CALL f_gf_state(uint32_t id) {
    return id == kiln::gate::functions::net::serverReceive::kStableId ? KILN_GF_STATE_RESOLVED : KILN_GF_STATE_UNRESOLVED;
}
KilnResult KILN_CALL f_gf_subscribe(KilnOwner, const KilnGameFuncSubDesc* desc, KilnGameFuncFn fn, void* user, KilnHandle* out) {
    if (!desc || desc->func_id != kiln::gate::functions::net::serverReceive::kStableId) return KILN_ERR_UNAVAILABLE;
    g_observe_fn = fn;
    g_observe_user = user;
    g_observe_destroy = desc->destroy_user;
    g_observe_handle = 2;
    if (out) *out = g_observe_handle;
    return KILN_OK;
}
KilnResult KILN_CALL f_gf_unsubscribe(KilnHandle h) {
    if (h != g_observe_handle || !g_observe_handle) return KILN_ERR_NOT_FOUND;
    if (g_observe_destroy) g_retired_users.emplace_back(g_observe_destroy, g_observe_user);
    g_observe_fn = nullptr;
    g_observe_user = nullptr;
    g_observe_destroy = nullptr;
    g_observe_handle = 0;
    return KILN_OK;
}
void drain_retired_users() {
    auto list = std::move(g_retired_users);
    g_retired_users.clear();
    for (auto [d, u] : list) d(u);
}
KilnGateFunctionsApi g_gf_api{};
KilnResult f_client_state(KilnClientState* c) {
    c->local_player = 7;
    c->session = KILN_SESSION_HOST;
    return KILN_OK;
}
KilnResult f_players(KilnChatPlayer* out, uint32_t cap, uint32_t* n) {
    *n = 1;
    if (cap) out[0] = g_person;
    return KILN_OK;
}
KilnResult f_find_player(uint32_t e, KilnChatPlayer* out) {
    if (e != g_person.entity) return KILN_ERR_NOT_FOUND;
    *out = g_person;
    return KILN_OK;
}
KilnResult f_chat_status(KilnChatStatus* s) {
    s->receive_hooked = 1;
    s->send_ready = 1;
    return KILN_OK;
}
KilnResult f_subscribe(KilnOwner, KilnChatReceiveFn fn, void*, KilnHandle* h) {
    g_receive = fn;
    *h = 1;
    return KILN_OK;
}
KilnResult f_unsubscribe(KilnHandle) {
    g_receive = nullptr;
    return KILN_OK;
}
KilnResult f_say(uint32_t, KilnStr, uint32_t) { return KILN_OK; }
KilnApi g_kapi{};
KilnHooksApi g_hooks{};
KilnClientApi g_client{};
KilnChatApi g_chat{};

// ----------------------------------------------------------------------------------------------- the core ------
struct Got {
    EmfWorld* world;
    uint32_t player;
    uint8_t local, admin;
    uint32_t version;
    std::string data;
    void* user;
};
std::vector<Got> g_server, g_player;
int g_boom_calls = 0;
void on_server(EmfWorld* w, const EmfNetFrom* f, const void* d, uint32_t n, void* u) {
    g_server.push_back({w, f->player, f->local, f->admin, f->peer_version, std::string(static_cast<const char*>(d), n), u});
}
void on_player(EmfWorld* w, const EmfNetFrom* f, const void* d, uint32_t n, void* u) {
    g_player.push_back({w, f->player, f->local, f->admin, f->peer_version, std::string(static_cast<const char*>(d), n), u});
}
void faulting(EmfWorld*, const EmfNetFrom*, const void*, uint32_t, void*) {
    ++g_boom_calls;
    g_fault = true;  // the stand-in for a crash inside the callback
}

struct Fixture {
    EmfApi table{};
    Fixture() {
        g_lines.clear();
        g_server.clear();
        g_player.clear();
        g_boom_calls = 0;
        g_fault = false;
        g_now = 1000;
        mod.id = "emf_tests";
        mod.dll.clear();
        g_person = {};
        g_person.size = sizeof g_person;
        g_person.entity = 7;
        g_person.connection = 71;
        g_person.account = 123;
        g_person.reader = 1;
        g_infos.fill(0);
        const uint32_t id = 7;
        const uint64_t a = 123;
        std::memcpy(g_infos.data() + 6 * 0xA0, &id, 4);
        std::memcpy(g_infos.data() + 6 * 0xA0 + 8, &a, 8);
        g_kapi = {};
        g_kapi.singleton = f_singleton;
        g_kapi.symbol = f_symbol;
        g_kapi.constant = f_constant;
        g_api = &g_kapi;
        g_side = KILN_SIDE_CLIENT;
        g_chat_system.fill(0);
        g_game_server.fill(0);
        auto* sys = g_chat_system.data();
        std::memcpy(g_game_server.data() + 0x20, &sys, sizeof sys);
        g_hooks = {};
        S.hooks = &g_hooks;
        g_gf_api = {};
        g_gf_api.header = {sizeof g_gf_api, KILN_GATE_FUNCTIONS_VERSION};
        g_gf_api.state = &f_gf_state;
        g_gf_api.subscribe = &f_gf_subscribe;
        g_gf_api.unsubscribe = &f_gf_unsubscribe;
        kiln::gate::functions::bind(&g_gf_api);
        g_client = {};
        g_client.header.size = sizeof g_client;
        g_client.state = f_client_state;
        S.client = &g_client;
        g_chat = {};
        g_chat.header.size = sizeof g_chat;
        g_chat.subscribe = f_subscribe;
        g_chat.unsubscribe = f_unsubscribe;
        g_chat.players = f_players;
        g_chat.find_player = f_find_player;
        g_chat.status = f_chat_status;
        g_chat.say = f_say;
        S.chat = &g_chat;
        net_shutdown();  // what an earlier case left (its service, its channels)
        table.size = sizeof table;
        table.version = EMF_API_VERSION;
        fill_net(&table);
        REQUIRE(table.net_channel);
        REQUIRE(table.net_to_server);
        REQUIRE(table.net_to_player);
        REQUIRE(table.net_to_players);
        REQUIRE(table.net_peer);
        net_on_ready();
        KilnCallFrame frame{};
        frame.gpr[0] = reinterpret_cast<uintptr_t>(g_game_server.data());
        KilnGameFuncCall call{};
        call.size = sizeof call;
        call.func_id = kiln::gate::functions::net::serverReceive::kStableId;
        call.handle = g_observe_handle;
        call.frame = &frame;
        REQUIRE(g_observe_fn != nullptr);
        g_observe_fn(&call, g_observe_user);  // the game's chat receive ran once: the server's reader is known
        REQUIRE(g_observe_fn != nullptr);      // the capture stays subscribed: every step's GameServer, latest wins
    }
    ~Fixture() {
        net_shutdown();
        drain_retired_users();
        kiln::gate::functions::bind(nullptr);
        S.hooks = nullptr, S.client = nullptr, S.chat = nullptr;
        g_api = nullptr;
    }
    EmfWorld* ws() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x1000}); }
    EmfWorld* wc() { return reinterpret_cast<EmfWorld*>(uintptr_t{0x2000}); }
    void step(uint8_t kind) { net_after_step(kind == EMF_WORLD_SERVER ? ws() : wc(), kind); }
};
bool logged(const std::string& needle) {
    for (const auto& l : g_lines)
        if (l.find(needle) != std::string::npos) return true;
    return false;
}
EmfNetChannel def(const char* name, uint32_t flags, EmfNetCallback srv, EmfNetCallback ply, void* user) {
    EmfNetChannel c{};
    c.size = sizeof c;
    c.version = 2;
    c.name = name;
    c.flags = flags;
    c.on_server = srv;
    c.on_player = ply;
    c.user = user;
    return c;
}

}  // namespace

TEST_CASE("net_channel: under the calling module's name only; refusals are logged") {
    Fixture f;
    const EmfApi* api = &f.table;
    EmfNetChannel c = def("emf_tests/pick", EMF_NET_TO_SERVER, on_server, nullptr, nullptr);
    CHECK(api->net_channel(&c));
    EmfNetChannel other = def("beastmaster/pick", EMF_NET_TO_SERVER, on_server, nullptr, nullptr);
    CHECK_FALSE(api->net_channel(&other));
    CHECK(logged("net_channel"));
    CHECK_FALSE(api->net_channel(nullptr));
    EmfNetChannel short_def = c;
    short_def.size = 8;
    CHECK_FALSE(api->net_channel(&short_def));
}

TEST_CASE("net messages in process: to the server after its step, back to the host after the client's step [differs] (net_to_player, net_to_players (27): by design, only from a world callback on the server world)") {
    // EMF's net_to_player / net_to_players work from any context. kiln-emf needs what the header says ("from a world
    // callback on the server world", emf_api.h): outside one they answer false / 0 (api_net.cpp, server_context()).
    // By design, as emf-parity.md says: the checks outside a callback assert Kiln's answer.
    Fixture f;
    const EmfApi* api = &f.table;
    int tag = 0;
    EmfNetChannel up = def("emf_tests/pick", EMF_NET_TO_SERVER, on_server, nullptr, &tag);
    EmfNetChannel down = def("emf_tests/show", EMF_NET_TO_PLAYERS, nullptr, on_player, &tag);
    REQUIRE(api->net_channel(&up));
    REQUIRE(api->net_channel(&down));
    CHECK(api->net_to_server("emf_tests/pick", "3", 1));
    f.step(EMF_WORLD_SERVER);
    REQUIRE(g_server.size() == 1u);
    CHECK(g_server[0].data == "3");
    CHECK(g_server[0].player == 7u);
    CHECK(g_server[0].local == 1);
    CHECK(g_server[0].admin == 1);
    CHECK(g_server[0].version == 2u);
    CHECK(g_server[0].user == &tag);
    CHECK(g_server[0].world == f.ws());
    CHECK_FALSE(api->net_to_player(f.ws(), 7, "emf_tests/show", "hi", 2));  // EMF: true, from any context
    CHECK(api->net_to_players(f.ws(), "emf_tests/show", "all", 3) == 0u);   // EMF: 1
    {
        ContextScope scope(&mod, f.ws(), true);  // a callback on the server world
        CHECK(api->net_to_player(f.ws(), 7, "emf_tests/show", "hi", 2));
        CHECK_FALSE(api->net_to_player(f.ws(), 8, "emf_tests/show", "hi", 2));
    }
    f.step(EMF_WORLD_CLIENT);
    REQUIRE(g_player.size() == 1u);
    CHECK(g_player[0].data == "hi");
    CHECK(g_player[0].world == f.wc());
    {
        ContextScope scope(&mod, f.ws(), true);
        CHECK(api->net_to_players(f.ws(), "emf_tests/show", "all", 3) == 1u);
    }
    CHECK(api->net_peer(f.ws(), 7, "emf_tests/show") == 2u);
    CHECK(api->net_peer(nullptr, 0, "emf_tests/pick") == 2u);
    CHECK_FALSE(api->net_to_server("emf_tests/pick", nullptr, 1));  // data NULL with a size
    CHECK(api->net_to_server("emf_tests/pick", nullptr, 0));        // an empty message is fine
}

TEST_CASE("net messages: a callback that faults is caught and logged") {
    Fixture f;
    const EmfApi* api = &f.table;
    EmfNetChannel up = def("emf_tests/boom", EMF_NET_TO_SERVER, faulting, nullptr, nullptr);
    REQUIRE(api->net_channel(&up));
    CHECK(api->net_to_server("emf_tests/boom", "x", 1));
    f.step(EMF_WORLD_SERVER);
    CHECK(logged("faulted"));
    CHECK(g_boom_calls == 1);
    // as in EMF the callback is not called again once it faulted
    CHECK(api->net_to_server("emf_tests/boom", "y", 1));
    f.step(EMF_WORLD_SERVER);
    CHECK(g_boom_calls == 1);
}
