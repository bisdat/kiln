// SPDX-License-Identifier: MIT
// EMF's main API file, the item cases, as conformance checks of kiln-emf (kiln#215).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api.cpp; the list of all
// its cases and where each went is in the header of test_api_core.cpp). There they run through EMF's core state, a fake
// world with an item registry singleton, its inventory service and the game's text. Here the production api_game.cpp (the
// item functions, item_data, set_item_max_stack, put_items, put_items_ex, take_items) and api_text.cpp (item_name,
// game_language) are linked and the calls go through the slots fill_game() and fill_text() wire. What stands in for EMF's
// item registry is a fake kiln.items (the item catalog, give and take that record the request and answer when the case
// says so) and a fake kiln.content (ItemInfo entries, the one field set_item_max_stack writes, the game's text languages and
// item names); what stands in for EMF's world check is a fake KilnApi with a server and a client world and a tick thread
// flag.
//
// Holds these cases of EMF's test_api.cpp (names as in EMF), by their number in the list in test_api_core.cpp: 24, 26, 27,
// 32, 43, 44, 50, 51, 52 (the put_items_ex / take_items half; the wheel half is in test_api_core_ui.cpp), 54 (10 of the
// 63); no case of its own.
// Left out (2 of this area):
//  - 33 "api v7: set_item_max_stack writes an ItemInfo shared by both worlds once": EMF has one item registry per world and
//    the case is about the two worlds sharing one ItemInfo. kiln-emf makes one kiln.content call per set_item_max_stack;
//    kiln.content owns the one ItemInfo table (its own host tests).
//  - 35 "api v7: set_item_max_stack works inside the server world's own callback even when its last tick is old": the
//    age of EMF's tick stamp (its WorldTracker's rule). kiln-emf asks KilnApi.on_tick_thread; the case below that sets the
//    maximum from the tick thread is the same call.
// (Case 25, the v5 table, is in test_api_core_spawn.cpp: it names spawn_ex too.)
//
// A case tagged [differs] asserts what kiln-emf does where that is not what EMF does; the tag's text names the row in
// docs/kiln/emf-parity.md.
// `conformance_test_api_core_items --test-case="*[differs*" --list-test-cases` lists them.
// Where only the log wording differs, the case asserts Kiln's wording. refuse() is a test stub that records every call and
// whether the call said "once" (the keep-it-to-once rule is util.cpp's, Win32, not linked here).
#include <doctest.h>

#include <cstdarg>
#include <cstring>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <vector>

#include "emf/emf.hpp"
#include "emf_internal.h"
#include "slow_parts.h"

namespace kemf {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 7;
uint32_t g_side = KILN_SIDE_CLIENT;
Services S;
Paths P;
thread_local Context t_ctx;
std::vector<std::unique_ptr<Mod>> g_mods;
std::mutex g_mods_mutex;
static Mod mod;
static std::vector<std::string> g_lines;
static std::vector<std::string> g_refusals_once;  // "fn: why" of every refuse() that said "once"
static std::map<uint32_t, uint32_t> g_type_sizes;
static bool g_on_thread = true;
Mod* caller_mod(const void*) { return &mod; }
Mod* mod_of_address(const void*) { return &mod; }
Mod* find_mod(std::string_view) { return nullptr; }
const char* mod_name(const Mod*) { return "mod"; }
bool valid_mod_id(std::string_view) { return true; }
void unsupported(const Mod*, const char* fn, const char* why) { g_lines.push_back(std::string(fn) + " unsupported: " + (why ? why : "")); }
void refuse(const Mod*, const char* fn, const char* why, bool once) {
    g_lines.push_back(std::string(fn) + " refused: " + why);
    if (once) g_refusals_once.push_back(std::string(fn) + ": " + why);
}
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
bool on_thread_of(EmfWorld* w) { return w && g_on_thread; }
bool guarded(Mod*, const char*, ThunkFn fn, void* ctx) { return fn(ctx), true; }
uint32_t type_size(uint32_t h) {
    const auto it = g_type_sizes.find(h);
    return it == g_type_sizes.end() ? 0 : it->second;
}
std::wstring to_wide(std::string_view s) { return std::wstring(s.begin(), s.end()); }
std::string path_utf8(const std::filesystem::path& p) { return p.string(); }
void io_post(const char*, std::function<void()>) {}
bool write_file_atomic(const std::filesystem::path&, std::string_view) { return false; }
void players_world_loaded() {}
uint32_t spawn_pickup_for(Mod*, uint32_t, uint32_t, KilnVec3) { return 0; }
std::string settings_summary(const Mod*) { return {}; }
bool settings_set_text(const char*, const char*, const char*, std::string*) { return false; }
void fill_spawn(EmfApi*) {}
}  // namespace kemf
using namespace kemf;

namespace {

uint8_t g_server_obj[16], g_client_obj[16];
EmfWorld* ws() { return reinterpret_cast<EmfWorld*>(g_server_obj); }
EmfWorld* wc() { return reinterpret_cast<EmfWorld*>(g_client_obj); }
bool g_on_tick = true;

uintptr_t KILN_CALL k_world(uint32_t kind) {
    return kind == KILN_WORLD_SERVER ? reinterpret_cast<uintptr_t>(g_server_obj) : kind == KILN_WORLD_CLIENT ? reinterpret_cast<uintptr_t>(g_client_obj) : 0;
}
bool KILN_CALL k_on_tick_thread() { return g_on_tick; }
KilnApi g_kapi{};

// ------------------------------------------------------------------------------------------------ kiln.items ------
struct Item {
    KilnItemId id;
    uint8_t guid0;
    uint16_t max_stack;
    const char* name;
};
const Item kItems[] = {{0x11, 10, 20, "Wood_Log"}, {0x22, 40, 1, "Torch"}};
uint32_t KILN_CALL i_count() { return 2; }
void fill_info(const Item& it, KilnItemInfo* out) {
    const uint32_t size = out->size;
    *out = {};
    out->size = size;
    out->id = it.id;
    out->guid[0] = it.guid0;
    out->max_stack = it.max_stack;
    out->name = KilnStr{it.name, std::strlen(it.name)};
}
KilnResult KILN_CALL i_at(uint32_t index, KilnItemInfo* out) {
    if (index >= 2) return KILN_ERR_NOT_FOUND;
    fill_info(kItems[index], out);
    return KILN_OK;
}
KilnResult KILN_CALL i_info(KilnItemId id, KilnItemInfo* out) {
    for (const Item& it : kItems)
        if (it.id == id) return fill_info(it, out), KILN_OK;
    return KILN_ERR_NOT_FOUND;
}
KilnItemId KILN_CALL i_find(KilnStr name) {
    const std::string n = lower(std::string(name.ptr, name.len));  // exact, else case-insensitive: one pass of the lower case here
    for (const Item& it : kItems)
        if (lower(it.name) == n) return it.id;
    return 0;
}
struct Request {
    bool give;
    KilnItemsRequest r;
    KilnItemsDoneFn done;
    void* user;
    bool answered = false;
};
std::vector<Request> g_requests;
KilnResult g_items_result = KILN_OK;
KilnResult KILN_CALL i_give(KilnOwner, const KilnItemsRequest* r, KilnItemsDoneFn done, void* user, uint64_t*) {
    if (g_items_result != KILN_OK) return g_items_result;
    g_requests.push_back({true, *r, done, user});
    return KILN_OK;
}
KilnResult KILN_CALL i_take(KilnOwner, const KilnItemsRequest* r, KilnItemsDoneFn done, void* user, uint64_t*) {
    if (g_items_result != KILN_OK) return g_items_result;
    g_requests.push_back({false, *r, done, user});
    return KILN_OK;
}
KilnItemsApi g_kitems{};

// answers a request the way the game's transaction would for an item the registry has or has not
void answer(size_t i, int32_t status, uint32_t done) {
    KilnItemsResult res{};
    res.size = sizeof res;
    res.status = status;
    res.entity = g_requests[i].r.entity;
    res.item = g_requests[i].r.item;
    res.requested = g_requests[i].r.count;
    res.done = done;
    g_requests[i].answered = true;
    g_requests[i].done(&res, g_requests[i].user);  // kiln-emf frees its record of the request here
}

// ---------------------------------------------------------------------------------------------- kiln.content ------
alignas(8) uint8_t g_item_info[2][0x40];  // the "ItemInfo structs in game memory"; the first 4 bytes are the id
struct Set {
    KilnOwner owner;
    uint32_t id;
    std::string path;
    int64_t value;
};
std::vector<Set> g_sets;
std::map<uint32_t, int64_t> g_live_max;
KilnResult KILN_CALL c_find(uint32_t kind, KilnStr key, KilnContentEntry* out) {
    if (kind != KILN_CONTENT_ITEMS) return KILN_ERR_NOT_FOUND;
    for (size_t i = 0; i < 2; ++i) {
        char k[16];
        std::snprintf(k, sizeof k, "0x%08x", kItems[i].id);
        if (std::string(key.ptr, key.len) == k) {
            out->address = reinterpret_cast<uint64_t>(g_item_info[i]);
            out->id = kItems[i].id;
            return KILN_OK;
        }
    }
    return KILN_ERR_NOT_FOUND;
}
KilnResult KILN_CALL c_get(uint32_t, uint32_t id, KilnStr path, KilnContentValue* v, KilnContentValue*) {
    if (std::string(path.ptr, path.len) != "maxStackSize") return KILN_ERR_NOT_FOUND;
    const auto it = g_live_max.find(id);
    if (it == g_live_max.end()) return KILN_ERR_NOT_FOUND;
    v->type = KILN_CV_INT;
    v->i = it->second;
    return KILN_OK;
}
KilnResult KILN_CALL c_set(KilnOwner owner, uint32_t, uint32_t id, KilnStr path, const KilnContentValue* v) {
    bool known = false;
    for (const Item& it : kItems) known |= it.id == id;
    if (!known) return KILN_ERR_NOT_FOUND;
    g_sets.push_back({owner, id, std::string(path.ptr, path.len), v->i});
    g_live_max[id] = v->i;
    return KILN_OK;
}
// the game's text: its languages and the item names the game shows
KilnContentTextLanguage g_lang{};
KilnResult KILN_CALL c_text_language(KilnContentTextLanguage* out) {
    const uint32_t size = out->size;
    *out = g_lang;
    out->size = size;
    return KILN_OK;
}
std::map<uint32_t, std::string> g_names;
KilnResult KILN_CALL c_item_name(uint32_t id, uint32_t flags, char* buf, size_t cap, size_t* len) {
    const auto it = g_names.find(id);
    if (it == g_names.end()) return KILN_ERR_NOT_FOUND;
    (void)flags;
    *len = it->second.size();
    if (cap <= it->second.size()) return KILN_ERR_BUFFER_TOO_SMALL;
    std::memcpy(buf, it->second.c_str(), it->second.size() + 1);
    return KILN_OK;
}
KilnContentApi g_kcontent{};

bool logged(const std::string& needle) {
    for (const auto& l : g_lines)
        if (l.find(needle) != std::string::npos) return true;
    return false;
}

struct Fixture {
    EmfApi table{};
    Fixture() {
        g_lines.clear();
        g_refusals_once.clear();
        g_requests.clear();
        g_items_result = KILN_OK;
        g_sets.clear();
        g_live_max.clear();
        g_names.clear();
        g_type_sizes.clear();
        g_lang = {};
        g_on_tick = true;
        g_on_thread = true;
        g_side = KILN_SIDE_CLIENT;
        std::memset(g_item_info, 0, sizeof g_item_info);
        for (size_t i = 0; i < 2; ++i) std::memcpy(g_item_info[i], &kItems[i].id, 4);
        g_kapi = {};
        g_kapi.size = sizeof g_kapi;
        g_kapi.world = &k_world;
        g_kapi.on_tick_thread = &k_on_tick_thread;
        g_api = &g_kapi;
        g_kitems = {};
        g_kitems.header = {sizeof g_kitems, KILN_ITEMS_VERSION};
        g_kitems.item_count = &i_count;
        g_kitems.item_at = &i_at;
        g_kitems.item_info = &i_info;
        g_kitems.find_item = &i_find;
        g_kitems.give = &i_give;
        g_kitems.take = &i_take;
        S.items = &g_kitems;
        g_kcontent = {};
        g_kcontent.header = {sizeof g_kcontent, KILN_CONTENT_VERSION};
        g_kcontent.find = &c_find;
        g_kcontent.get = &c_get;
        g_kcontent.set = &c_set;
        g_kcontent.text_language = &c_text_language;
        g_kcontent.item_name = &c_item_name;
        S.content = &g_kcontent;
        S.ui = nullptr;
        mod.id = "emf_tests";
        mod.owner = 42;
        table.size = sizeof table;
        table.version = EMF_API_VERSION;
        fill_game(&table);
        fill_text(&table);
    }
    ~Fixture() {
        for (size_t i = 0; i < g_requests.size(); ++i)  // the game answers every request in the end
            if (!g_requests[i].answered) answer(i, KILN_ITEMS_DROPPED, 0);
        S.items = nullptr;
        S.content = nullptr;
        g_api = nullptr;
    }
    // the game's text is known: German, the language id 3
    void language_known() {
        g_lang.size = sizeof g_lang;
        g_lang.state = KILN_CAP_AVAILABLE;
        g_lang.flags = KILN_CONTENT_TEXT_SELECTED_LOADED | KILN_CONTENT_TEXT_ITEM_NAMES;
        g_lang.selected = g_lang.effective = 3;
        g_lang.fallback = 1;
        std::strcpy(g_lang.selected_key, "de-de");
        std::strcpy(g_lang.effective_key, "de-de");
        std::strcpy(g_lang.fallback_key, "en-us");
    }
};

void v8_put_done(EmfWorld*, uint32_t, uint32_t, uint32_t, uint32_t, void*) {}
}  // namespace

// ---- v29: item names and the game's language ----
TEST_CASE("api v29: item_name and game_language through the game's text; nothing without it") {
    Fixture f;
    const EmfApi* api = &f.table;
    REQUIRE(api->item_name);
    REQUIRE(api->game_language);
    g_names[0x11] = "Wood Logs";  // Wood_Log has a name tag, Torch none
    char buf[32];
    std::memset(buf, 'x', sizeof buf);
    // the game's text is not known yet (kiln.content says its row is unavailable)
    g_lang.size = sizeof g_lang;
    g_lang.state = KILN_CAP_UNAVAILABLE;
    CHECK(api->item_name(ws(), 0x11, 0, buf, sizeof buf) == 0);
    CHECK(buf[0] == 0);
    char code[16];
    std::memset(code, 'x', sizeof code);
    CHECK(api->game_language(code, sizeof code) == 0);
    CHECK(code[0] == 0);
    f.language_known();
    CHECK(api->item_name(ws(), 0x11, 0, buf, sizeof buf) == 9);
    CHECK(std::string(buf) == "Wood Logs");
    CHECK(api->item_name(ws(), 0x11, EMF_ITEM_NAME_GAME_TEXT, buf, sizeof buf) == 9);
    char tiny[5];
    CHECK(api->item_name(ws(), 0x11, 0, tiny, sizeof tiny) == 9);  // the full length; the copy cut
    CHECK(std::string(tiny) == "Wood");
    CHECK(api->item_name(ws(), 0x11, 0, nullptr, 0) == 9);
    CHECK(api->item_name(ws(), 0x22, 0, buf, sizeof buf) == 0);  // no name tag
    CHECK(api->item_name(ws(), 0x99, 0, buf, sizeof buf) == 0);  // no such item
    CHECK(api->item_name(nullptr, 0x11, 0, buf, sizeof buf) == 0);  // no world
    CHECK(api->game_language(code, sizeof code) == 3);
    CHECK(std::string(code) == "de_de");
    CHECK(api->game_language(nullptr, 0) == 3);
}

TEST_CASE("api v5: list, find and describe items through the world's item registry [differs] (find_item (5): by design)") {
    // EMF reads the registry singleton of the world it is given, so a world without one has no items. kiln-emf asks
    // kiln.items' one catalog and does not look at the world argument at all (api_game.cpp, api_find_item).
    Fixture f;
    const EmfApi* api = &f.table;
    std::vector<std::string> names;
    api->for_each_item(ws(), [](const EmfItemInfo* i, void* u) { static_cast<std::vector<std::string>*>(u)->push_back(i->name); }, &names);
    CHECK(names.size() == 2);
    CHECK(api->find_item(ws(), "Torch") == 0x22u);
    CHECK(api->find_item(ws(), "torch") == 0x22u);
    CHECK(api->find_item(ws(), "Nothing") == 0u);
    EmfItemInfo info{};
    info.size = sizeof(info);
    REQUIRE(api->item_info(ws(), 0x11, &info));
    CHECK(std::string(info.name) == "Wood_Log");
    CHECK(info.max_stack == 20);
    CHECK(info.guid[0] == 10);
    CHECK_FALSE(api->item_info(ws(), 0x99, &info));
    EmfItemInfo short_info{};
    short_info.size = 8;
    CHECK_FALSE(api->item_info(ws(), 0x11, &short_info));
    uint8_t bare[16];  // a world with no registry: EMF 0
    CHECK(api->find_item(reinterpret_cast<EmfWorld*>(bare), "Torch") == 0x22u);  // EMF: 0
    CHECK(api->find_item(nullptr, "Torch") == 0x22u);
}

TEST_CASE("api sizes: item_info takes the v5 size (the end of name, not sizeof) and writes nothing past it") {
    // Same as EMF: a caller whose size field is the v5 size (122: the end of name; sizeof is 124 with the padding) is
    // served and nothing is written past that size. Anything smaller is refused.
    Fixture f;
    const EmfApi* api = &f.table;
    constexpr uint32_t kItemInfoV5Size = offsetof(EmfItemInfo, name) + sizeof(EmfItemInfo::name);
    static_assert(kItemInfoV5Size == 122, "the v5 size is the end of name");
    alignas(8) uint8_t buf[sizeof(EmfItemInfo) + 8];
    std::memset(buf, 0xAB, sizeof buf);
    auto* info = reinterpret_cast<EmfItemInfo*>(buf);
    info->size = kItemInfoV5Size;
    REQUIRE(api->item_info(ws(), 0x11, info));
    CHECK(std::string(info->name) == "Wood_Log");
    for (size_t i = kItemInfoV5Size; i < sizeof buf; ++i) CHECK(buf[i] == 0xAB);
    std::memset(buf, 0xAB, sizeof buf);
    info->size = sizeof(EmfItemInfo);
    REQUIRE(api->item_info(ws(), 0x11, info));
    CHECK(std::string(info->name) == "Wood_Log");
    for (size_t i = sizeof(EmfItemInfo); i < sizeof buf; ++i) CHECK(buf[i] == 0xAB);
    info->size = kItemInfoV5Size - 1;
    CHECK_FALSE(api->item_info(ws(), 0x11, info));
}

// ---- v7: item definition writes ----
TEST_CASE("api v7: item_data gives the ItemInfo and its size; set_item_max_stack changes every live world's registry [differs] (item_data, set_item_max_stack (7): by design)") {
    // EMF takes item_data and set_item_max_stack from any thread while a world runs (set_item_max_stack changes the
    // registry of every live world). kiln-emf wants the world's thread for both (item_data on the world passed, the max
    // stack on the tick thread: api_game.cpp) and makes one kiln.content call, as the owner of the calling mod.
    Fixture f;
    const EmfApi* api = &f.table;
    REQUIRE(api->item_data);
    REQUIRE(api->set_item_max_stack);
    g_type_sizes[fnv1a("keen::ItemInfo")] = 0x828;
    g_on_tick = false;
    g_on_thread = false;
    CHECK_FALSE(api->set_item_max_stack(0x11, 999));  // off the tick thread: refused (EMF: accepted once a world is live)
    CHECK(logged("set_item_max_stack refused: call it from a world callback"));
    CHECK(g_sets.empty());
    CHECK(api->item_data(ws(), 0x11, nullptr) == nullptr);
    g_on_tick = true;
    g_on_thread = true;
    uint64_t size = 0;
    void* info = api->item_data(ws(), 0x11, &size);
    REQUIRE(info != nullptr);
    CHECK(size == 0x828);
    CHECK(*static_cast<uint32_t*>(info) == 0x11);
    CHECK(api->item_data(ws(), 0x99, &size) == nullptr);
    CHECK(size == 0);
    CHECK(api->item_data(nullptr, 0x11, nullptr) == nullptr);
    CHECK(api->set_item_max_stack(0x11, 999));
    REQUIRE(g_sets.size() == 1);
    CHECK(g_sets[0].id == 0x11);
    CHECK(g_sets[0].path == "maxStackSize");
    CHECK(g_sets[0].value == 999);
    CHECK(g_sets[0].owner == 42);  // the calling mod's own owner
    EmfItemInfo shown{};
    shown.size = sizeof shown;
    REQUIRE(api->item_info(ws(), 0x11, &shown));
    CHECK(shown.max_stack == 999);  // item_info shows the live value on the tick thread
    CHECK_FALSE(api->set_item_max_stack(0x11, 0));
    CHECK_FALSE(api->set_item_max_stack(0x99, 10));
}

// ---- v8: put_items ----
TEST_CASE("api v8: put_items is in the table") {
    Fixture f;
    CHECK(f.table.put_items);
}

TEST_CASE("api v8: put_items queues a request for the server world; bad input or no inventory feature is refused [differs] (put_items (8): by design)") {
    // EMF checks the item against the world's registry at the call (an unknown item is false, "unknown item"). kiln-emf
    // leaves that to kiln.items: an item id the registry does not have is accepted and comes back as done 0 in the result
    // callback (KILN_ITEMS_UNKNOWN_ITEM). The no-service wording differs too (the log only).
    Fixture f;
    const EmfApi* api = &f.table;
    S.items = nullptr;  // no inventory service on this build
    CHECK_FALSE(api->put_items(ws(), 1, 0x11, 5, v8_put_done, nullptr));
    CHECK(logged("put_items unsupported: kiln.items is not available"));
    S.items = &g_kitems;
    g_lines.clear();
    CHECK(api->put_items(ws(), 1, 0x11, 5, v8_put_done, nullptr));
    CHECK(g_requests.size() == 1);
    CHECK(g_requests[0].give);
    CHECK(g_requests[0].r.entity == 1);
    CHECK(g_requests[0].r.item == 0x11);
    CHECK(g_requests[0].r.count == 5);
    CHECK_FALSE(api->put_items(wc(), 1, 0x11, 5, v8_put_done, nullptr));
    CHECK(logged("put_items refused: not the server world (host only)"));
    CHECK(api->put_items(ws(), 1, 0x99, 5, v8_put_done, nullptr));  // EMF: false, "unknown item"
    CHECK(g_requests.size() == 2);
    CHECK_FALSE(api->put_items(ws(), 0, 0x11, 5, v8_put_done, nullptr));
    CHECK_FALSE(api->put_items(ws(), 1, 0x11, 0, v8_put_done, nullptr));
    CHECK_FALSE(api->put_items(nullptr, 1, 0x11, 5, v8_put_done, nullptr));
    CHECK(g_requests.size() == 2);
    // the answer of the game for the unknown item reaches the mod's callback with nothing done
    static uint32_t done_seen = 99;
    done_seen = 99;
    CHECK(api->put_items(ws(), 1, 0x99, 5, [](EmfWorld*, uint32_t, uint32_t, uint32_t, uint32_t done, void*) { done_seen = done; }, nullptr));
    answer(g_requests.size() - 1, KILN_ITEMS_UNKNOWN_ITEM, 0);
    CHECK(done_seen == 0);
}

// ---- v11: put_items_ex and take_items ----
TEST_CASE("api v11: put_items_ex and take_items validate the request and queue it on the server world") {
    Fixture f;
    const EmfApi* api = &f.table;
    CHECK(api->version >= 11);
    REQUIRE(api->put_items_ex);
    REQUIRE(api->take_items);
    EmfItemsRequest r{};
    r.size = sizeof(EmfItemsRequest);
    r.entity = 1;
    r.item = 0x11;
    r.count = 1;
    r.level = 9;
    r.rarity = 2;
    r.cb = v8_put_done;
    CHECK(api->put_items_ex(ws(), &r));
    CHECK(api->take_items(ws(), &r));
    CHECK(g_requests.size() == 2);
    CHECK((g_requests[0].r.flags & KILN_ITEMS_LEVEL) != 0);
    CHECK(g_requests[0].r.level == 9);
    CHECK((g_requests[0].r.flags & KILN_ITEMS_RARITY) == 0);  // rarity is for the flag only
    g_lines.clear();
    CHECK_FALSE(api->take_items(wc(), &r));
    CHECK(logged("not the server world"));
    EmfItemsRequest tiny = r;
    tiny.size = 8;
    CHECK_FALSE(api->put_items_ex(ws(), &tiny));
    CHECK_FALSE(api->take_items(ws(), nullptr));
    EmfItemsRequest bad = r;
    bad.flags = EMF_ITEMS_RARITY;
    bad.rarity = 7;  // 0..4
    CHECK_FALSE(api->put_items_ex(ws(), &bad));
    bad = r;
    bad.count = 0;
    CHECK_FALSE(api->take_items(ws(), &bad));
    CHECK(g_requests.size() == 2);
}

TEST_CASE("api v11: flags: rarity only with EMF_ITEMS_RARITY, exact slot reaches the service, unknown flags refused") {
    Fixture f;
    const EmfApi* api = &f.table;
    EmfItemsRequest r{};  // zero-initialised: every default
    r.size = sizeof(EmfItemsRequest);
    r.entity = 1;
    r.item = 0x11;
    r.count = 1;
    REQUIRE(api->put_items_ex(ws(), &r));
    CHECK((g_requests[0].r.flags & KILN_ITEMS_RARITY) == 0);  // rarity 0 without the flag: the game's default, not Common
    r.flags = EMF_ITEMS_RARITY;
    r.rarity = 3;
    REQUIRE(api->put_items_ex(ws(), &r));
    CHECK((g_requests[1].r.flags & KILN_ITEMS_RARITY) != 0);
    CHECK(g_requests[1].r.rarity == 3);
    r.rarity = 7;
    CHECK_FALSE(api->put_items_ex(ws(), &r));
    r = EmfItemsRequest{};
    r.size = sizeof(EmfItemsRequest);
    r.entity = 1;
    r.item = 0x11;
    r.count = 1;
    r.slot = (uint64_t(2) << 32) | 500;
    r.flags = EMF_ITEMS_EXACT_SLOT;
    REQUIRE(api->take_items(ws(), &r));
    CHECK((g_requests[2].r.flags & KILN_ITEMS_EXACT_SLOT) != 0);
    CHECK(g_requests[2].r.slot == r.slot);
    r.flags = 0x80;  // a flag this core does not know
    CHECK_FALSE(api->take_items(ws(), &r));
    CHECK(g_requests.size() == 3);
}

TEST_CASE("api sizes: wheel_open (v10) and put_items_ex / take_items (v11) take their version's size; less is refused") {
    // this binary holds the put_items_ex and take_items half; the wheel half is in test_api_core_ui.cpp
    Fixture f;
    const EmfApi* api = &f.table;
    constexpr uint32_t kItemsRequestV11Size = offsetof(EmfItemsRequest, user) + sizeof(EmfItemsRequest::user);
    EmfItemsRequest r{};
    r.size = kItemsRequestV11Size;
    r.entity = 1;
    r.item = 0x11;
    r.count = 1;
    CHECK(api->put_items_ex(ws(), &r));
    CHECK(api->take_items(ws(), &r));
    r.size = kItemsRequestV11Size - 1;
    CHECK_FALSE(api->put_items_ex(ws(), &r));
    CHECK_FALSE(api->take_items(ws(), &r));
    CHECK(g_requests.size() == 2);
}

TEST_CASE("api: repeated put_items refusals are logged at most every 10 s [differs] (put_items (8): by design)") {
    // EMF logs a repeated refusal at most every 10 s (a refusal 10 s later is logged again). kiln-emf asks for "once"
    // (util.cpp's refuse keeps one line per mod, function and reason for the life of the process): there is no clock, so a
    // refusal is never logged a second time. The rule itself is util.cpp's (Win32, not linked): the case checks that
    // the adapter marks the refusal "once", and that the call is refused each time.
    Fixture f;
    const EmfApi* api = &f.table;
    CHECK_FALSE(api->put_items(wc(), 1, 0x11, 1, nullptr, nullptr));
    CHECK_FALSE(api->put_items(wc(), 1, 0x11, 1, nullptr, nullptr));
    CHECK(g_refusals_once.size() == 2);
    CHECK(g_refusals_once[0] == "put_items: not the server world (host only)");
    CHECK(g_refusals_once[1] == g_refusals_once[0]);
}
