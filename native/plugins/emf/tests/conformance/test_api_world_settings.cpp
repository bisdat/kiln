// SPDX-License-Identifier: MIT
// EMF's v21 world setting cases as conformance checks of kiln-emf (kiln#215).
//
// The cases and their names are EMF's (matenm and the EMF contributors, MIT; EMF 0.6.24 tests/test_api_world_settings.cpp).
// There they run through EMF's WorldSettings service over a GameSettings struct in memory (its 37 settings, the game's
// defaults). Here the production api_game.cpp (the world settings part of it) and v26_model.cpp are linked and the calls
// go through the slots fill_game() wires. What stands in for EMF's GameSettings struct is a fake kiln.settings with the
// members the adapter calls (status, count, info, set, reset, last_error), holding a short list of settings: the ones
// the cases read (loot, xp_combat, day_minutes) and a few of other kinds, plus one that kiln.settings marks as unknown
// to it (the adapter leaves those out). A change is what the server's Pre does: step() runs game_server_pre(), which
// refreshes the cache, writes what the mods asked, and calls the watchers. The kept values (persist) go to a temporary
// folder, written by a fake of the disk thread that runs its jobs at the end of step(); a kiln.saves fake gives the
// "world save loaded" event that sets the slot.
//
// A case tagged [differs] asserts what kiln-emf does where that is not what EMF does; the tag's text names the row in
// docs/kiln/emf-parity.md. [differs?] is a difference the parity table does not say is deliberate (the case asserts
// what kiln-emf does today). `conformance_test_api_world_settings --test-case="*[differs*" --list-test-cases` lists both.
//
// Re-seated (6 of EMF's 7).
// Left out (1):
//  - "api v21: the table has the world settings functions after v20's teleport": only the table's layout and the
//    size of EmfWorldSettingInfo (tests/abi_test.cpp has the slots); every case here fails if fill_game() leaves a slot
//    empty.
//
// What is not the same as in EMF's cases, all by the way the code is built, not a behaviour:
//  - The number of settings is the fake's (7 here), not EMF's 37: kiln-emf lists what kiln.settings lists. The
//    names, aliases, groups and units (minutes for a duration) are the adapter's own table.
//  - The module statics of api_game.cpp (the settings cache, the queue of changes, the slot of the kept values, the
//    watchers) have no reset. Every case starts with two steps that make them the fake's: one with an empty, ready
//    kiln.settings and a "world loaded, slot 0" event (cache and queue empty, nothing kept), one with this case's
//    settings and a "loaded, slot 1" event. A watcher stays for good, so each case's callback takes a number as its user
//    value and ignores a call with another one.
//  - EMF's "persisted()" is the file the adapter writes for the slot (config/emf/world_settings/0001.txt).
#include <doctest.h>

#include <unistd.h>

#include <cmath>
#include <cstdarg>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "emf/emf.hpp"
#include "emf_internal.h"
#include "services/kiln_saves.h"
#include "services/kiln_settings.h"
#include "slow_parts.h"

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
static uint64_t g_now = 1000;
Mod* caller_mod(const void*) { return &mod; }
Mod* mod_of_address(const void*) { return &mod; }
Mod* find_mod(std::string_view) { return nullptr; }
const char* mod_name(const Mod*) { return "mod"; }
bool valid_mod_id(std::string_view) { return true; }
void unsupported(const Mod*, const char* fn, const char* why) { g_lines.push_back(std::string(fn) + " unsupported: " + (why ? why : "")); }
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
uint64_t now_ms() { return g_now; }
uint64_t qpc_ns() { return 0; }
uint32_t server_session() { return 1; }
bool windows_want_frame() { return false; }
EmfWorld* world_of_kind(uint32_t kind) { return reinterpret_cast<EmfWorld*>(g_api->world(kind)); }
bool on_thread_of(EmfWorld* w) { return g_api->on_tick_thread() && w == world_of_kind(KILN_WORLD_SERVER); }
bool guarded(Mod*, const char*, ThunkFn fn, void* ctx) { return fn(ctx), true; }
uint32_t type_size(uint32_t) { return 0; }
std::wstring to_wide(std::string_view s) { return std::wstring(s.begin(), s.end()); }
std::string path_utf8(const std::filesystem::path& p) { return p.string(); }
// the disk thread: a job runs at the end of the next step (the adapter posts while it holds its own lock)
static std::vector<std::function<void()>> g_io;
void io_post(const char*, std::function<void()> job) { g_io.push_back(std::move(job)); }
bool write_file_atomic(const std::filesystem::path& file, std::string_view text) {
    std::filesystem::create_directories(file.parent_path());
    std::ofstream(file, std::ios::binary | std::ios::trunc) << text;
    return true;
}
void players_world_loaded() {}
uint32_t spawn_pickup_for(Mod*, uint32_t, uint32_t, KilnVec3) { return 0; }
std::string settings_summary(const Mod*) { return {}; }
bool settings_set_text(const char*, const char*, const char*, std::string*) { return false; }
void fill_spawn(EmfApi*) {}
}  // namespace kemf
using namespace kemf;

namespace {

// ------------------------------------------------------------------------------------------ kiln.settings -------
struct FakeSetting {
    std::string name, group;
    uint32_t kind, flags;
    double min, max;
    KilnSettingValue value, initial;
};
std::vector<FakeSetting> g_sets;
bool g_ready = true;
uint64_t g_revision = 1;
std::map<KilnOwner, int> g_sets_by;  // calls of set(), by owner

constexpr int64_t kMinute = 60'000'000'000;
KilnSettingValue num(double v) {
    KilnSettingValue s{};
    s.kind = KILN_SETTING_FLOAT;
    s.number = v;
    s.integer = static_cast<int64_t>(v);
    return s;
}
KilnSettingValue whole(uint32_t kind, int64_t v) {
    KilnSettingValue s{};
    s.kind = kind;
    s.integer = v;
    s.number = static_cast<double>(v);
    return s;
}
std::vector<FakeSetting> defaults() {
    return {
        {"playerHealthFactor", "Player", KILN_SETTING_FLOAT, 0, 0.25, 4, num(1), num(1)},
        {"enableDurability", "Survival", KILN_SETTING_BOOL, 0, 0, 1, whole(KILN_SETTING_BOOL, 1), whole(KILN_SETTING_BOOL, 1)},
        {"resourceDropStackAmountFactor", "Rates", KILN_SETTING_FLOAT, 0, 0.25, 2, num(1), num(1)},
        {"experienceCombatFactor", "Rates", KILN_SETTING_FLOAT, KILN_SETTING_F_CLIENT, 0.25, 2, num(1), num(1)},
        {"dayTimeDuration", "Time", KILN_SETTING_DURATION, 0, 2.0 * kMinute, 60.0 * kMinute, whole(KILN_SETTING_DURATION, 30 * kMinute),
         whole(KILN_SETTING_DURATION, 30 * kMinute)},
        {"flameLevelFogRemoval", "World", KILN_SETTING_INT, 0, 1, 11, whole(KILN_SETTING_INT, 11), whole(KILN_SETTING_INT, 11)},
        {"somethingNewInThisBuild", "Other", KILN_SETTING_FLOAT, KILN_SETTING_F_UNKNOWN, 0, 0, num(0), num(0)},
        {"weatherFrequency", "World", KILN_SETTING_ENUM, 0, 0, 4, whole(KILN_SETTING_ENUM, 2), whole(KILN_SETTING_ENUM, 2)},
    };
}
KilnStr ks(const std::string& s) { return KilnStr{s.data(), s.size()}; }

KilnResult KILN_CALL s_status(KilnSettingsStatus* out) {
    out->ready = g_ready;
    out->count = static_cast<uint32_t>(g_sets.size());
    out->revision = g_revision;
    return KILN_OK;
}
uint32_t KILN_CALL s_count() { return g_ready ? static_cast<uint32_t>(g_sets.size()) : 0u; }
KilnResult KILN_CALL s_info(uint32_t i, KilnSettingInfo* out) {
    if (i >= g_sets.size()) return KILN_ERR_NOT_FOUND;
    const FakeSetting& s = g_sets[i];
    const uint32_t size = out->size;
    *out = {};
    out->size = size;
    out->index = i;
    out->name = ks(s.name);
    out->group = ks(s.group);
    out->kind = s.kind;
    out->flags = s.flags;
    out->min = s.min;
    out->max = s.max;
    out->value = s.value;
    out->initial = s.initial;
    return KILN_OK;
}
KilnResult KILN_CALL s_set(KilnOwner owner, uint32_t i, const KilnSettingValue* v, uint32_t, KilnSettingValue*) {
    if (i >= g_sets.size()) return KILN_ERR_NOT_FOUND;
    FakeSetting& s = g_sets[i];
    // no range, as kiln.settings since 0.2.0-dev.32: whatever the kind can store
    if (s.kind == KILN_SETTING_FLOAT) s.value = num(v->number);
    else s.value = whole(s.kind, v->integer);
    ++g_revision;
    ++g_sets_by[owner];
    return KILN_OK;
}
KilnResult KILN_CALL s_reset(KilnOwner owner, uint32_t i, uint32_t) {
    for (uint32_t k = 0; k < g_sets.size(); ++k)
        if (i == UINT32_MAX || i == k) g_sets[k].value = g_sets[k].initial;
    ++g_revision;
    ++g_sets_by[owner];
    return KILN_OK;
}
KilnResult KILN_CALL s_last_error(char* buffer, size_t capacity, size_t* len) {
    if (capacity) buffer[0] = 0;
    if (len) *len = 0;
    return KILN_OK;
}
KilnSettingsApi g_settings{};

// ------------------------------------------------------------------------------------------ kiln.saves ----------
std::vector<KilnSaveEvent> g_save_events;
uint64_t g_save_seq = 0;  // for good: the adapter remembers the last one it saw
KilnResult KILN_CALL v_next_event(uint64_t after, KilnSaveEvent* out) {
    for (const auto& e : g_save_events)
        if (e.seq > after) {
            const uint32_t size = out->size;
            *out = e;
            out->size = size;
            return KILN_OK;
        }
    return KILN_ERR_NOT_FOUND;
}
KilnSavesApi g_saves{};
void world_loaded(uint16_t slot) {
    KilnSaveEvent e{};
    e.size = sizeof e;
    e.kind = KILN_SAVE_EVENT_LOADED;
    e.seq = ++g_save_seq;
    e.slot = slot;
    g_save_events.push_back(e);
}

// ----------------------------------------------------------------------------------------------- the core ------
bool g_on_tick = false;
std::filesystem::path g_root;

std::vector<std::string> g_changes;
uintptr_t g_case = 0;  // this case's number: the user value its callback answers to
void on_change(const char* key, double value, void* user) {
    if (reinterpret_cast<uintptr_t>(user) != g_case) return;  // a watcher of an earlier case
    g_changes.push_back(std::string(key) + "=" + std::to_string(static_cast<int>(value)) + (user ? "+u" : ""));
}
bool logged(const std::string& needle) {
    for (const auto& l : g_lines)
        if (l.find(needle) != std::string::npos) return true;
    return false;
}

struct Fixture {
    KilnApi api{};
    EmfApi table{};
    Fixture(bool found = true) {
        static uintptr_t cases = 0;
        g_case = ++cases;
        g_lines.clear(), g_changes.clear(), g_save_events.clear(), g_io.clear(), g_sets_by.clear();
        g_now = 1000;
        g_on_tick = false;
        g_root = std::filesystem::temp_directory_path() / ("kemf-ws-" + std::to_string(getpid()));
        std::filesystem::remove_all(g_root);
        P.config = g_root / "config";
        P.emf = g_root / "game" / "emf";
        api.world = [](uint32_t kind) { return kind == KILN_WORLD_SERVER ? uintptr_t{0x1000} : kind == KILN_WORLD_CLIENT ? uintptr_t{0x2000} : uintptr_t{0}; };
        api.on_tick_thread = [] { return g_on_tick; };
        g_api = &api;
        g_side = KILN_SIDE_SERVER;
        g_settings = {};
        g_settings.header = {sizeof g_settings, KILN_SETTINGS_VERSION};
        g_settings.status = &s_status;
        g_settings.count = &s_count;
        g_settings.info = &s_info;
        g_settings.set = &s_set;
        g_settings.reset = &s_reset;
        g_settings.last_error = &s_last_error;
        g_saves = {};
        g_saves.header = {sizeof g_saves, KILN_SAVES_VERSION};
        g_saves.next_event = &v_next_event;
        S.settings = &g_settings;
        S.saves = &g_saves;
        table.size = sizeof table;
        table.version = EMF_API_VERSION;
        fill_game(&table);
        REQUIRE(table.world_setting_get);
        REQUIRE(table.world_setting_set);
        REQUIRE(table.world_setting_reset);
        REQUIRE(table.world_setting_info);
        REQUIRE(table.on_world_setting_changed);
        // 1. empty and ready, a world loaded in slot 0: the statics of the adapter forget the earlier case
        g_sets.clear();
        g_ready = true;
        ++g_revision;
        world_loaded(0);
        step();
        if (!found) {  // kiln.settings has not found the game's settings block yet
            g_ready = false;
            ++g_revision;
            step();
            g_lines.clear();
            return;
        }
        // 2. this case's settings, the world loaded in slot 1: the session's base
        g_sets = defaults();
        ++g_revision;
        world_loaded(1);
        step();
        g_sets_by.clear();
        g_lines.clear();
    }
    ~Fixture() {
        S.settings = nullptr, S.saves = nullptr;
        g_api = nullptr;
        emf::api_ref() = nullptr;
        std::error_code ec;
        std::filesystem::remove_all(g_root, ec);
    }
    // the server world's next step: what mods asked is written, watchers are called, the disk thread's jobs run
    void step() {
        g_on_tick = true;
        SlowParts parts;
        game_server_pre(&parts);
        g_on_tick = false;
        auto jobs = std::move(g_io);
        g_io.clear();
        for (auto& j : jobs) j();
    }
    FakeSetting& setting(const std::string& name) {
        for (auto& s : g_sets)
            if (s.name == name) return s;
        FAIL("no such fake setting " << name);
        return g_sets[0];
    }
    // the keys in the slot's file of kept values
    std::vector<std::string> kept() const {
        std::ifstream in(P.config / "emf" / "world_settings" / "0001.txt");
        std::vector<std::string> keys;
        for (std::string line; std::getline(in, line);)
            if (!line.empty() && line[0] != ';' && line.find('=') != std::string::npos) keys.push_back(line.substr(0, line.find('=')) + line.substr(line.find('=')));
        return keys;
    }
};

}  // namespace

TEST_CASE("api v21: get, set and reset go through the core's world settings; refusals are logged [differs] (world_setting_get/_set/_reset/_info, on_world_setting_changed (21): by design, no range limits for mods)") {
    // EMF refuses a value outside the game's range ("0.25 to 2"). kiln-emf sets it as it is (no limits for mods, since
    // 0.2.0-dev.32: docs/kiln/emf.md, docs/kiln/services/settings.md; src/ws_value.h): the only refusals are a value the
    // setting cannot store (NaN, a fraction for a whole number, past the 64-bit count). By design: emf-parity.md says so.
    Fixture fx;
    const EmfApi* api = &fx.table;
    double v = 0;
    REQUIRE(api->world_setting_get("loot", &v));
    CHECK(v == doctest::Approx(1));
    CHECK(api->world_setting_set("day_minutes", 10, 0));
    CHECK(api->world_setting_set("resourceDropStackAmountFactor", 2, EMF_WS_PERSIST));
    fx.step();
    CHECK(fx.setting("dayTimeDuration").value.integer == 600'000'000'000);
    CHECK(fx.setting("resourceDropStackAmountFactor").value.number == doctest::Approx(2));
    CHECK(fx.kept() == std::vector<std::string>{"resourceDropStackAmountFactor=2"});
    CHECK(api->world_setting_set("loot", 10, 0));  // EMF: false, logged "0.25 to 2"
    fx.step();
    CHECK(fx.setting("resourceDropStackAmountFactor").value.number == doctest::Approx(10));
    CHECK_FALSE(logged("0.25 to 2"));
    CHECK_FALSE(api->world_setting_set("loot", std::nan(""), 0));  // what the setting cannot store is refused
    CHECK(logged("not a finite number"));
    CHECK_FALSE(api->world_setting_set("nope", 1, 0));
    CHECK(logged("unknown setting nope"));
    CHECK_FALSE(api->world_setting_get("nope", &v));
    CHECK_FALSE(api->world_setting_set(nullptr, 1, 0));
    CHECK_FALSE(api->world_setting_set("loot", 2, 0x80));  // unknown flag bits
    CHECK(logged("unknown flag bits"));
    CHECK(api->world_setting_reset("day_minutes", 0));
    fx.step();
    CHECK(fx.setting("dayTimeDuration").value.integer == 1'800'000'000'000);
    CHECK(api->world_setting_reset(nullptr, EMF_WS_PERSIST));  // all, and forget the kept ones
    fx.step();
    CHECK(fx.setting("resourceDropStackAmountFactor").value.number == doctest::Approx(1));
    CHECK(fx.kept().empty());
}

TEST_CASE("api v21: a change callback gets each changed key after the server step's write") {
    Fixture fx;
    g_changes.clear();
    const EmfApi* api = &fx.table;
    REQUIRE(api->on_world_setting_changed(&on_change, reinterpret_cast<void*>(g_case)));
    CHECK_FALSE(api->on_world_setting_changed(nullptr, nullptr));
    api->world_setting_set("xp_combat", 2, 0);
    fx.step();
    REQUIRE(g_changes.size() == 1u);
    CHECK(g_changes[0] == "experienceCombatFactor=2+u");
}

TEST_CASE("api v21: without world settings (a test core, an old build) every call answers false") {
    Fixture fx(false);  // a core whose kiln.settings never found the settings: the cache is empty
    S.settings = nullptr;
    const EmfApi* api = &fx.table;
    double v = 0;
    CHECK_FALSE(api->world_setting_get("loot", &v));
    CHECK_FALSE(api->world_setting_set("loot", 2, 0));
    CHECK_FALSE(api->world_setting_reset(nullptr, 0));
    CHECK_FALSE(api->on_world_setting_changed(&on_change, nullptr));
    CHECK(logged("world_setting_set unsupported"));
}

TEST_CASE("emf.hpp v21: world_setting, set_world_setting and reset_world_setting") {
    Fixture fx;
    REQUIRE(emf::init(&fx.table));
    REQUIRE(emf::has_v21());
    REQUIRE(emf::world_setting("loot").has_value());
    CHECK(*emf::world_setting("loot") == doctest::Approx(1));
    CHECK_FALSE(emf::world_setting("nope").has_value());
    CHECK(emf::set_world_setting("loot", 1.5));
    fx.step();
    CHECK(*emf::world_setting("loot") == doctest::Approx(1.5));
    CHECK(emf::reset_world_setting("loot"));
    fx.step();
    CHECK(*emf::world_setting("loot") == doctest::Approx(1));
}

TEST_CASE("api v21: world_setting_info lists every setting with its range, now and the world's own value") {
    Fixture fx;
    const EmfApi* api = &fx.table;
    EmfWorldSettingInfo info{};
    info.size = sizeof info;
    uint32_t n = 0;
    bool saw_loot = false, saw_day = false;
    while (api->world_setting_info(n, &info)) {
        REQUIRE(info.key != nullptr);
        REQUIRE(info.alias != nullptr);
        REQUIRE(info.group != nullptr);
        if (std::string(info.alias) == "loot") {
            saw_loot = true;
            CHECK(std::string(info.key) == "resourceDropStackAmountFactor");
            CHECK(std::string(info.group) == "Rates");
            CHECK(info.type == EMF_WS_FLOAT);
            CHECK(info.min == doctest::Approx(0.25));
            CHECK(info.max == doctest::Approx(2));
            CHECK(info.value == doctest::Approx(1));
            CHECK(info.world == doctest::Approx(1));
            CHECK((info.flags & EMF_WS_CHANGED) == 0);
        }
        if (std::string(info.alias) == "day_minutes") saw_day = true;
        ++n;
    }
    CHECK(n == 7u);  // the fake's eight settings less the one kiln.settings marks unknown (EMF: its 37)
    CHECK(saw_loot);
    CHECK(saw_day);
    // after a change: now and the world's own value differ, and the setting is marked changed
    api->world_setting_set("day_minutes", 10, 0);
    fx.step();
    bool checked_day = false;
    for (uint32_t i = 0; api->world_setting_info(i, &info); ++i) {
        if (std::string(info.alias) != "day_minutes") continue;
        checked_day = true;
        CHECK(info.type == EMF_WS_MINUTES);
        CHECK(info.min == doctest::Approx(2));  // minutes, kiln.settings counts nanoseconds
        CHECK(info.max == doctest::Approx(60));
        CHECK(info.value == doctest::Approx(10));
        CHECK(info.world == doctest::Approx(30));
        CHECK((info.flags & EMF_WS_CHANGED) != 0);
    }
    CHECK(checked_day);
    // a setting players' games read too
    for (uint32_t i = 0; api->world_setting_info(i, &info); ++i)
        if (std::string(info.alias) == "xp_combat") CHECK((info.flags & EMF_WS_NEEDS_CLIENT) != 0);
    // a too small size field, no struct, or past the end: false
    EmfWorldSettingInfo tiny{};
    tiny.size = 8;
    CHECK_FALSE(api->world_setting_info(0, &tiny));
    CHECK_FALSE(api->world_setting_info(0, nullptr));
    CHECK_FALSE(api->world_setting_info(n, &info));
}

TEST_CASE("api v21: world_setting_info without a hosted world answers false") {
    // EMF: no game settings to read. kiln-emf: kiln.settings has not found them yet (not ready, no settings), or no
    // server world runs.
    EmfWorldSettingInfo info{};
    info.size = sizeof info;
    {
        Fixture fx(false);
        CHECK_FALSE(fx.table.world_setting_info(0, &info));
    }
    {
        Fixture fx;
        REQUIRE(fx.table.world_setting_info(0, &info));  // the settings are there...
        KilnApi gone{};
        gone.world = [](uint32_t) { return uintptr_t{0}; };
        gone.on_tick_thread = [] { return false; };
        g_api = &gone;  // ...and no server world runs
        CHECK_FALSE(fx.table.world_setting_info(0, &info));
    }
}
