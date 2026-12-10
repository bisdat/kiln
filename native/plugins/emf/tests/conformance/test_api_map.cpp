// SPDX-License-Identifier: MIT
// EMF's v34 map cases as conformance checks of kiln-emf (kiln#215).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api_map.cpp).
// There they run through EMF's core state over a fake world. Here the production api_map.cpp is linked and the calls
// go through the slots fill_map() wires, over a fake kiln.map (the open map's view), a fake kiln.client and a fake
// kiln.ui (the pointer-press subscription).
//
// Re-seated (1 of EMF's 7): on_map_click / map_cursor.
// Left out (6):
//  - "api v34: version 34, size 952, the four map functions set": only the table's layout (tests/abi_test.cpp has it).
//  - "map_action: refused without mod messages", "map_action: a mod's action is announced and a player's finished
//    gesture reaches it", "map actions: the host's own game hears the list after its world comes up" and
//    "map_send_done: the console's map.act ...": map_action lives in api_actions.cpp (a file of its own, not
//    api_map.cpp), and these cases test EMF's mod-message channel (MapActionsClient, the announce and done messages,
//    the console's map.act), which kiln-emf does not carry: its map actions go through Kiln's own registry.
//  - "ground_at: the server world only; answered after the steps that agree": ground_at lives in api_ground.cpp, on
//    kiln.queries rays.
// The cursor, click translation and the fog and game-marker snapshots of api_map.cpp are checked by tests/map_test.cpp;
// they are not EMF cases.
#include <doctest.h>

#include <cstring>
#include <string>
#include <vector>

#include "emf_internal.h"
#include "services/kiln_map.h"

namespace kemf {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 1;
uint32_t g_side = KILN_SIDE_CLIENT;
Services S;
thread_local Context t_ctx;
static Mod mod;
Mod* caller_mod(const void*) { return &mod; }
void unsupported(const Mod*, const char*, const char*) {}
void note_call(const char*) {}
uint64_t now_ms() { return 1000; }
bool guarded(Mod*, const char*, ThunkFn fn, void* p) {
    fn(p);
    return true;
}
}  // namespace kemf
using namespace kemf;

namespace {

KilnMapApi g_map{};
KilnUiApi g_ui{};
KilnClientApi g_client{};
KilnClientState g_state{};
KilnApi g_kapi{};
KilnMapView g_view{};
bool g_wired = false;

KilnResult KILN_CALL read_view(KilnMapView* out) {
    *out = g_view;
    return KILN_OK;
}
KilnResult KILN_CALL subscribe_pointer(KilnOwner, KilnUiPointerFn, void*, KilnHandle* out) {
    *out = 42;
    return KILN_OK;
}
KilnResult KILN_CALL unsubscribe(KilnHandle) { return KILN_OK; }
KilnResult KILN_CALL client_state(KilnClientState* out) {
    *out = g_state;
    return KILN_OK;
}
const void* KILN_CALL service(KilnStr name, uint32_t) {
    return std::string(name.ptr, name.len) == KILN_MAP_SERVICE ? &g_map : nullptr;
}
uintptr_t KILN_CALL world(uint32_t kind) { return kind == KILN_WORLD_CLIENT ? 0x1000 : 0; }
void on_click(const EmfMapClick*, void*) {}

struct Fixture {
    EmfApi table{};
    Fixture() {
        if (!g_wired) {
            g_wired = true;
            g_map.header = {sizeof g_map, KILN_MAP_VERSION};
            g_map.view = &read_view;
            g_ui.header = {sizeof g_ui, KILN_UI_VERSION};
            g_ui.subscribe_pointer_press = &subscribe_pointer;
            g_ui.unsubscribe = &unsubscribe;
            g_client.state = &client_state;
        }
        g_state = {};
        g_state.size = sizeof g_state;
        g_state.generation = 1;
        g_state.client_session = 9;
        g_view = {};
        g_view.size = sizeof g_view;
        g_view.session = g_state.client_session;
        g_kapi.service = &service;
        g_kapi.world = &world;
        g_api = &g_kapi;
        g_side = KILN_SIDE_CLIENT;
        S.ui = &g_ui;
        S.client = &g_client;
        fill_map(&table);
        REQUIRE(table.map_cursor);
        REQUIRE(table.on_map_click);
    }
    ~Fixture() { g_api = nullptr, S.ui = nullptr, S.client = nullptr; }
};

}  // namespace

TEST_CASE("on_map_click: up to 16 listeners; map_cursor is false with the map closed") {
    Fixture f;
    // the registry of listeners is the adapter's own and has no reset: this is the one case that fills it
    for (int i = 0; i < 16; ++i) CHECK(f.table.on_map_click(on_click, nullptr));
    CHECK_FALSE(f.table.on_map_click(on_click, nullptr));
    CHECK_FALSE(f.table.on_map_click(nullptr, nullptr));
    double x = 0, z = 0;
    CHECK_FALSE(f.table.map_cursor(&x, &z));  // the view says no open map
}
