// SPDX-License-Identifier: MIT
// kiln-set: SET's Admin.* on Kiln's services, included by lua_api.cpp in place of SET's admin-command injector.
// SET writes the game's own admin commands into the host's input; Kiln has typed services for the same jobs, which
// also work on a dedicated server: kiln.time (setTime), kiln.world (teleport), kiln.spawn (spawn), kiln.items (give),
// kiln.settings (settings, changeSettings). Calls queue and run at the next server tick, as in SET.
// setLevel runs on kiln.progression (SET_LEVEL, as kiln-emf's player_level_set). setFlameLevel runs on kiln.knowledge's
// flame (the world's Level attribute, written as the game's own command does). send has no native Kiln service and raises
// an error saying so.
// English names (Admin.give, Res.text) come from the item catalog Kiln ships (Kiln.Items' Data/items.tsv, generated
// at build time into kiln_set_items.inc) and kiln.spawn's template display names. Tables are built on the first call
// that needs them, never per frame.
// Standard and Kiln service headers are included at the top of lua_api.cpp: this file is part of its anonymous namespace.

const KilnApi* gKApi = nullptr;
KilnOwner gKOwner = 0;
const KilnTimeApi* gKTime = nullptr;
const KilnWorldApi* gKWorld = nullptr;
const KilnSpawnApi* gKSpawn = nullptr;
const KilnItemsApi* gKItems = nullptr;
const KilnSettingsApi* gKSettings = nullptr;
const KilnProgressionApi* gKProgression = nullptr;
const KilnKnowledgeApi* gKKnowledge = nullptr;  // kiln.knowledge: the Mother Flame's level

#include "texts.inl"

// ---- English names ----
struct SetItemName { uint32_t id; const char* debug; const char* display; };
#if __has_include("kiln_set_items.inc")
const SetItemName kSetItemNames[] = {
#include "kiln_set_items.inc"
};
const SetItemName* gItemNames = kSetItemNames;
size_t gItemNameCount = sizeof kSetItemNames / sizeof kSetItemNames[0];
#else
const SetItemName* gItemNames = nullptr;  // host tests set their own
size_t gItemNameCount = 0;
#endif

std::mutex gNamesMx;
bool gNamesBuilt = false, gLocaBuilt = false;
std::unordered_map<uint32_t, const char*> gDisplayById;        // item id -> English name
std::unordered_map<std::string, uint32_t> gIdByDisplay;        // lowercase English name -> item id
std::unordered_map<std::string, uint32_t> gIdByNameTag;        // the item's name LocaTag (16 raw bytes) -> item id

void resetNames() {
    std::lock_guard lock(gNamesMx);
    gNamesBuilt = gLocaBuilt = false;
    gDisplayById.clear(), gIdByDisplay.clear(), gIdByNameTag.clear();
}

// The display -> id table waits for kiln.items' catalog (it loads a few steps after the world starts): without it the
// blueprint flags are unknown, so a name shared by an item and its blueprint could pick the blueprint for good.
void buildDisplayLocked() {
    if (!gDisplayById.empty()) return;
    for (size_t i = 0; i < gItemNameCount; ++i)
        if (gItemNames[i].display && *gItemNames[i].display) gDisplayById.emplace(gItemNames[i].id, gItemNames[i].display);
}

void buildNamesLocked() {
    if (gNamesBuilt) return;
    buildDisplayLocked();
    const bool catalog = gKItems && gKItems->item_info && (!gKItems->item_count || gKItems->item_count() > 0);
    gNamesBuilt = catalog || !gKItems;  // no catalog yet: retry on the next call that needs names (never per frame)
    gIdByDisplay.clear();
    std::unordered_map<std::string, int> rank;  // the chosen id's rank, per name: 0 item, 1 blueprint, 2 not in game
    for (size_t i = 0; i < gItemNameCount; ++i) {
        const SetItemName& n = gItemNames[i];
        if (!n.display || !*n.display) continue;
        int r = 0;
        if (catalog) {
            KilnItemInfo info{};
            info.size = sizeof info;
            r = gKItems->item_info(n.id, &info) != KILN_OK ? 2 : (info.item_flags & 0x8u) ? 1 : 0;
        }
        const std::string key = lower(n.display);
        auto it = gIdByDisplay.find(key);
        // as Kiln.Items: a non-blueprint first, then the lowest id
        if (it == gIdByDisplay.end() || r < rank[key] || (r == rank[key] && n.id < it->second)) {
            gIdByDisplay[key] = n.id;
            rank[key] = r;
        }
    }
}

// The item an English name names (case-insensitive), 0 if none.
uint32_t itemIdByDisplay(const std::string& name) {
    std::lock_guard lock(gNamesMx);
    buildNamesLocked();
    auto it = gIdByDisplay.find(lower(name));
    return it == gIdByDisplay.end() ? 0 : it->second;
}

const char* itemDisplay(uint32_t id) {
    std::lock_guard lock(gNamesMx);
    buildDisplayLocked();
    auto it = gDisplayById.find(id);
    return it == gDisplayById.end() ? nullptr : it->second;
}

// The item whose name field is this LocaTag reference (Res.text(item.name)), 0 if none or resources are not ready.
uint32_t itemIdByNameTag(const uint8_t g[16]) {
    std::lock_guard lock(gNamesMx);
    // resource memory is read on the tick thread only (res::data); elsewhere this answers from the index, if built
    if (!gLocaBuilt && kset::tickThread() && gKItems && res::ready()) {
        gLocaBuilt = true;
        refl::Type t = refl::byName("keen::ItemInfo");
        refl::Field f;
        if (t && refl::field(t, "name", f) && res::isText(f.type)) {
            for (const res::Entry* e : res::ofType(t.hash())) {
                const uint8_t* p = res::data(*e);
                if (!p || !res::inside(*e, p + f.offset, 16)) continue;
                gIdByNameTag.emplace(std::string(reinterpret_cast<const char*>(p + f.offset), 16), gKItems->item_id_of_guid(e->guid));
            }
        }
    }
    auto it = gIdByNameTag.find(std::string(reinterpret_cast<const char*>(g), 16));
    return it == gIdByNameTag.end() ? 0 : it->second;
}

// Res.text for any other loca tag: the English table of the client catalog (texts.inl); empty when there is none.
std::string setLocaText(const uint8_t g[16]) { return settexts::textOf(g); }

// Res.text for items and templates: the English name of an item (its GUID or its name LocaTag) or a template (its
// GUID). Empty when Kiln has none (setLocaText answers other tags).
std::string setDisplayText(const uint8_t g[16]) {
    if (gKItems && gKItems->item_id_of_guid)
        if (const char* d = itemDisplay(gKItems->item_id_of_guid(g))) return d;
    if (gKSpawn && gKSpawn->template_get) {  // by GUID: a hash lookup (template_find with GUID text scans names first)
        KilnGuid guid;
        std::memcpy(guid.b, g, sizeof guid.b);
        KilnTemplateInfo info{};
        info.size = sizeof info;
        if (gKSpawn->template_get(&guid, &info) == KILN_OK && info.display[0])
            return std::string(info.display, strnlen(info.display, sizeof info.display));
    }
    if (gKItems && gKItems->item_id_of_guid)  // last: the first call indexes the ItemInfo resources once
        if (const uint32_t id = itemIdByNameTag(g)) if (const char* d = itemDisplay(id)) return d;
    return {};
}

// Queued admin work: run on the next server tick (armAdmin), one closure per call.
std::mutex gAdminMx;
struct AdminWork { std::string mod; std::function<void()> fn; };
std::vector<AdminWork> gAdminQueue;
void discardAdmin(const std::string& mod) {
    std::lock_guard lock(gAdminMx);
    std::erase_if(gAdminQueue, [&](const AdminWork& work) { return work.mod == mod; });
}

void queueAdmin(lua_State* L, std::function<void()> fn) {
    needGame(L);
    needWorld(L);
    std::lock_guard lock(gAdminMx);
    if (gAdminQueue.size() >= 1024) luaL_error(L, "admin command queue is full");
    gAdminQueue.push_back({gCurrentMod, std::move(fn)});
}

void adminLog(const std::string& s) { gSink(s.c_str()); }

int adminSend(lua_State* L) {
    return luaL_error(L, "Admin.send is not available on Kiln: use Admin.setTime, teleport, spawn, give or changeSettings");
}

int adminSetTime(lua_State* L) {
    double h = luaL_checknumber(L, 1);
    if (!(h >= 0 && h < 24)) return luaL_error(L, "time of day is 0 to below 24 hours, not %f", h);
    if (!gKTime) return luaL_error(L, "Admin.setTime is unavailable: kiln.time is not running");
    queueAdmin(L, [h] {
        const KilnResult r = gKTime->set_time_of_day(h, KILN_TIME_SET_GAME);
        if (r != KILN_OK) adminLog(LV_WARN "admin command adminSetDaytime was not run by the game (kiln.time " + std::to_string(r) + ")");
    });
    return 0;
}

int adminTeleport(lua_State* L) {
    const double x = luaL_checknumber(L, 1), y = luaL_checknumber(L, 2), z = luaL_checknumber(L, 3);
    if (!lua_isnoneornil(L, 4)) luaL_checktype(L, 4, LUA_TBOOLEAN);
    const bool exact = lua_toboolean(L, 4);
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return luaL_error(L, "teleport coordinates must be finite");
    if (!gKWorld) return luaL_error(L, "Admin.teleport is unavailable: kiln.world is not running");
    queueAdmin(L, [x, y, z, exact] {
        const uint32_t p = ecs::player();
        if (!p) return adminLog(LV_WARN "admin command adminTeleport was not run by the game (no player)");
        KilnTeleportRequest req{};
        req.size = sizeof req;
        req.entity = p;
        req.target = KilnVec3{x, y, z};
        req.flags = exact ? 0u : KILN_TELEPORT_FIND_GROUND;
        uint64_t id = 0;
        if (gKWorld->teleport(gKOwner, &req, &id) != KILN_OK)
            adminLog(LV_WARN "admin command adminTeleport was not run by the game");
    });
    return 0;
}

// Admin.setLevel(n): the host's (on a server: the first player's) level, 1 to 255, as the game's admin "set level"
// (level, XP 0). Refused at once when no player is in game; a later refusal (level above the cap, the player left)
// is logged.
void KILN_CALL setLevelDone(const KilnProgressionResult* r, void*) {
    if (r && r->status != KILN_OK)
        adminLog(std::string(LV_WARN "admin command adminSetCharacterLevel was not run by the game: ") + r->reason);
}

int adminSetLevel(lua_State* L) {
    const lua_Integer level = luaL_checkinteger(L, 1);
    if (level < 1 || level > 255) return luaL_error(L, "level is 1 to 255, not %d", int(level));
    if (!gKProgression) return luaL_error(L, "Admin.setLevel is unavailable: kiln.progression is not running");
    needGame(L);
    needWorld(L);
    if (!ecs::player()) return luaL_error(L, "Admin.setLevel: no player in game");
    queueAdmin(L, [level] {
        const uint32_t p = ecs::player();
        if (!p) return adminLog(LV_WARN "admin command adminSetCharacterLevel was not run by the game (no player)");
        KilnProgressionRequest q{};
        q.size = sizeof q;
        q.op = KILN_PROG_OP_SET_LEVEL;
        q.entity = p;
        q.value = static_cast<uint32_t>(level);
        q.callback = &setLevelDone;
        const KilnResult rc = gKProgression->submit(gKOwner, &q, nullptr);
        if (rc != KILN_OK)
            adminLog(std::string(LV_WARN "admin command adminSetCharacterLevel was not run by the game (") +
                     (rc == KILN_ERR_NOT_FOUND ? "not a player in game" : rc == KILN_ERR_UNAVAILABLE ? "levels are off on this game build" : "the level is out of range") + ")");
    });
    return 0;
}

// Admin.setFlameLevel(n): the world's flame level, 1 to 255 (the game's formula limits it to its maximum, 20), written the
// way the game's own admin command writes it (kiln.knowledge's flame: the Level attribute of the world's progress entity,
// marked written, the attribute formula re-run), so it is saved with the world and the altar, water-source and fog
// rules follow. Refused at once with no world; a later refusal (no Mother Flame, an unsupported build) or a level above
// the maximum is logged when the result arrives, as the other commands log what the game did not run.
struct FlameWatch { uint64_t request; uint32_t level; };
std::vector<FlameWatch> gFlameWatch;  // the tick thread only (armAdmin and the closures it runs)

bool flameApi() {
    return gKKnowledge && gKKnowledge->header.size >= sizeof(KilnKnowledgeApi) && gKKnowledge->flame_set && gKKnowledge->flame_result;
}

void flameStart(uint32_t level) {
    uint64_t request = 0;
    const KilnResult rc = gKKnowledge->flame_set(gKOwner, level, &request);
    if (rc != KILN_OK) {
        adminLog(std::string(LV_WARN "admin command adminSetFlameLevel was not run by the game (") +
                 (rc == KILN_ERR_UNAVAILABLE ? "no Mother Flame is running, or flame levels are off on this game build" :
                  rc == KILN_ERR_BUFFER_TOO_SMALL ? "too many flame changes are waiting" : "the level is out of range") + ")");
        return;
    }
    gFlameWatch.push_back({request, level});
}

// Polls the flame changes still waiting for a result (an empty list costs nothing).
void flamePoll() {
    for (size_t i = 0; i < gFlameWatch.size();) {
        FlameWatch& w = gFlameWatch[i];
        KilnFlameResult r{};
        r.size = sizeof r;
        const KilnResult rc = gKKnowledge && gKKnowledge->flame_result ? gKKnowledge->flame_result(w.request, &r) : KILN_ERR_UNAVAILABLE;
        // Only the native service can finish or cancel accepted work. A full serialized queue can take 1638 program
        // updates (longer if paused); dropping the watcher must not imply the queued write can no longer happen.
        if (rc == KILN_ERR_NOT_FOUND) { ++i; continue; }
        if (rc == KILN_OK && r.status != KILN_OK)
            adminLog(std::string(LV_WARN "admin command adminSetFlameLevel was not run by the game: ") + r.reason);
        else if (rc == KILN_OK && !r.mirrored)
            adminLog(std::string(LV_WARN "admin command adminSetFlameLevel: level ") + std::to_string(r.after) +
                     " stored but not mirrored: " + (r.reason[0] ? r.reason : "the native service could not confirm the replicated level"));
        else if (rc == KILN_OK && r.clamped)
            adminLog(std::string(LV_WARN "admin command adminSetFlameLevel: level ") + std::to_string(w.level) +
                     " is above the game's maximum: the flame is at " + std::to_string(r.after));
        else if (rc != KILN_OK)
            adminLog(LV_WARN "admin command adminSetFlameLevel: no result from kiln.knowledge");
        gFlameWatch.erase(gFlameWatch.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

int adminSetFlameLevel(lua_State* L) {
    const lua_Integer level = luaL_checkinteger(L, 1);
    if (level < 1 || level > 255) return luaL_error(L, "flame level is 1 to 255, not %d", int(level));
    if (!flameApi()) return luaL_error(L, "Admin.setFlameLevel is unavailable: kiln.knowledge is not running");
    needGame(L);
    needWorld(L);
    queueAdmin(L, [level] { flameStart(static_cast<uint32_t>(level)); });
    return 0;
}

// A template by GUID or name (kiln.spawn resolves names, display names and GUID text).
int adminSpawn(lua_State* L) {
    std::string tpl = luaL_checkstring(L, 1);
    const lua_Integer count = luaL_optinteger(L, 2, 1), level = luaL_optinteger(L, 3, 0);
    if (count < 1 || count > 255) return luaL_error(L, "count is 1 to 255, not %d", int(count));
    if (level < 0 || level > 65535) return luaL_error(L, "level is 1 to 65535, not %d", int(level));
    needGame(L);
    if (!gKSpawn || !gKWorld) return luaL_error(L, "Admin.spawn is unavailable: kiln.spawn is not running");
    KilnTemplateInfo info{};
    info.size = sizeof info;
    if (gKSpawn->template_find(KilnStr{tpl.data(), tpl.size()}, &info) != KILN_OK)
        return luaL_error(L, "no TemplateResource named '%s'", tpl.c_str());
    queueAdmin(L, [info, count, level] {
        const uint32_t p = ecs::player();
        KilnVec3 at{};
        if (!p || gKWorld->position(p, &at) != KILN_OK) return adminLog(LV_WARN "admin command adminSpawnCommand was not run by the game (no player)");
        for (lua_Integer i = 0; i < count; ++i) {
            KilnSpawnRequest req{};
            req.size = sizeof req;
            req.template_guid = info.guid;
            req.position = KilnVec3{at.x + 5.0, at.y, at.z};  // 5 m from the player, as SET
            req.level = static_cast<int32_t>(level);
            req.tag = KilnStr{"set", 3};
            req.origin = KilnStr{"kiln-set", 8};
            KilnEntity e = 0;
            if (gKSpawn->spawn(&req, &e) != KILN_OK) return adminLog(LV_WARN "admin command adminSpawnCommand was not run by the game");
        }
    });
    return 0;
}

int adminGive(lua_State* L) {
    std::string item = luaL_checkstring(L, 1);
    const lua_Integer count = luaL_optinteger(L, 2, 1), level = luaL_optinteger(L, 3, 0);
    if (count < 1 || count > 999) return luaL_error(L, "count is 1 to 999, not %d", int(count));
    if (level < 0 || level > 255) return luaL_error(L, "level is 1 to 255, not %d", int(level));
    int rarity = -1;
    if (!lua_isnoneornil(L, 4)) {
        static const char* kRarity[] = {"common", "uncommon", "rare", "epic", "legendary"};
        if (lua_type(L, 4) == LUA_TSTRING) {
            std::string r = lower(lua_tostring(L, 4));
            for (int i = 0; i < 5; ++i) if (r == kRarity[i]) rarity = i;
        } else {
            const auto value = luaL_checkinteger(L, 4);
            if (value < 0 || value > 4) return luaL_error(L, "rarity is Common..Legendary or 0 to 4");
            rarity = static_cast<int>(value);
        }
        if (rarity < 0 || rarity > 4) return luaL_error(L, "rarity is Common..Legendary or 0 to 4");
    }
    needGame(L);
    if (!gKItems) return luaL_error(L, "Admin.give is unavailable: kiln.items is not running");
    // By GUID, debugName or English name, as SET: GUID text and debug names through kiln.items, English names through
    // the shipped catalog, then Res.
    KilnItemId id = 0;
    uint8_t g[16];
    if (res::parseGuid(item, g)) id = gKItems->item_id_of_guid(g);
    if (!id) id = gKItems->find_item(KilnStr{item.data(), item.size()});
    if (!id) id = itemIdByDisplay(item);
    if (!id) {
        refl::Type t = refl::byName("keen::ItemInfo");
        if (t && res::ready()) {
            const std::string want = lower(item);
            for (const res::Entry* e : res::ofType(t.hash()))
                if (lower(res::label(*e)) == want) id = gKItems->item_id_of_guid(e->guid);
        }
    }
    if (!id) return luaL_error(L, "no ItemInfo named '%s'", item.c_str());
    queueAdmin(L, [id, count, level, rarity] {
        const uint32_t p = ecs::player();
        if (!p) return adminLog(LV_WARN "admin command adminInventoryCreateAction was not run by the game (no player)");
        KilnItemsRequest req{};
        req.size = sizeof req;
        req.entity = p;
        req.item = id;
        req.count = static_cast<uint32_t>(count);
        if (level) req.flags |= KILN_ITEMS_LEVEL, req.level = static_cast<uint32_t>(level);
        if (rarity >= 0) req.flags |= KILN_ITEMS_RARITY, req.rarity = static_cast<uint8_t>(rarity);
        uint64_t ticket = 0;
        if (gKItems->give(gKOwner, &req, nullptr, nullptr, &ticket) != KILN_OK)
            adminLog(LV_WARN "admin command adminInventoryCreateAction was not run by the game");
    });
    return 0;
}

// Admin.settings(): the world's settings as a table, by their enshrouded_server.json names (SET's field names).
int adminSettings(lua_State* L) {
    needGame(L);
    needWorld(L);
    if (!gKSettings) return luaL_error(L, "Admin.settings is unavailable: kiln.settings is not running");
    lua_newtable(L);
    for (uint32_t i = 0, n = gKSettings->count(); i < n; ++i) {
        KilnSettingInfo s{};
        s.size = sizeof s;
        if (gKSettings->info(i, &s) != KILN_OK) continue;
        lua_pushlstring(L, s.name.ptr, s.name.len);
        if (s.kind == KILN_SETTING_FLOAT) lua_pushnumber(L, s.value.number);
        else if (s.kind == KILN_SETTING_BOOL) lua_pushboolean(L, s.value.integer != 0);
        else lua_pushinteger(L, s.value.integer);
        lua_settable(L, -3);
    }
    return 1;
}

// Admin.changeSettings{...}: only the named settings change. Enums take the option's name or its value, as SET.
// Since 0.2.0-dev.32 (SET-NOLIMITS, owner 2026-11-27: "Yes, no limits", as for Kiln and EMF mods) a SET mod's value has no range:
// it is refused at once only where kiln.settings could not store it (bounds.h storable, the check kiln.settings' own set makes: a
// finite number a float32 holds for a factor, a whole number inside the game's 64-bit count for a whole number or a duration,
// given as an integer or a whole float; true or false for a switch), for an option not in the list, and for a setting Kiln does
// not know on this game build. The change runs under the mod's own owner (kiln-set/<mod>, pushModEnv), so kiln.settings keeps a
// value outside the game's range past a restart as that mod's layer (keepSettingsBounds submits it at the next start). Code outside
// a mod (the console) is an operator's, as the game's admin menu and the launcher: it keeps the game's own range (info min..max).
// What only kiln.settings can see (a whole number that does not fit its field: flameLevelFogRemoval is a byte) is refused when
// the queued change runs, and kiln.log says why.
int adminChangeSettings(lua_State* L) {
    luaL_checktype(L, 1, LUA_TTABLE);
    if (!gKSettings) return luaL_error(L, "Admin.changeSettings is unavailable: kiln.settings is not running");
    const bool byMod = gCurrentIsMod;
    KilnOwner owner = gKOwner;  // the console's, and a mod's that has no owner of its own
    if (byMod)
        if (const auto it = gSystemOwners.find(gCurrentMod); it != gSystemOwners.end() && it->second) owner = it->second;
    std::vector<std::pair<uint32_t, KilnSettingValue>> changes;
    lua_pushnil(L);
    while (lua_next(L, 1)) {
        if (lua_type(L, -2) != LUA_TSTRING) return luaL_error(L, "setting names are strings");
        size_t n = 0;
        const char* typed = lua_tolstring(L, -2, &n);
        uint32_t idx = 0;
        KilnSettingInfo s{};
        s.size = sizeof s;
        if (gKSettings->find(KilnStr{typed, n}, &idx) != KILN_OK || gKSettings->info(idx, &s) != KILN_OK)
            return luaL_error(L, "unknown setting '%s'", typed);
        const std::string name = s.name.ptr && s.name.len ? std::string(s.name.ptr, s.name.len) : std::string(typed, n);
        if (s.flags & KILN_SETTING_F_UNKNOWN)
            return luaL_error(L, "%s is not a setting Kiln knows on this game build", name.c_str());
        KilnSettingValue in{};  // kind 0: the setting's own (integer, or number for a factor); FLOAT: a number to check
        int whole = 0;
        if (s.kind == KILN_SETTING_BOOL) {
            if (!lua_isboolean(L, -1)) return luaL_error(L, "%s is a switch: true or false", name.c_str());
            in.integer = lua_toboolean(L, -1);
        } else if (s.kind == KILN_SETTING_ENUM && lua_type(L, -1) == LUA_TSTRING) {
            const std::string want = lower(lua_tostring(L, -1));
            bool found = false;
            for (uint32_t o = 0; o < s.option_count && !found; ++o) {
                KilnStr on{};
                int64_t ov = 0;
                if (gKSettings->option(idx, o, &on, &ov) == KILN_OK && lower(std::string(on.ptr, on.len)) == want) in.integer = ov, found = true;
            }
            if (!found) return luaL_error(L, "%s has no option '%s'", name.c_str(), want.c_str());
        } else if (const lua_Integer i = lua_tointegerx(L, -1, &whole); whole) {
            in.integer = i;  // an integer, or a float (or text) with an integer's value
        } else if (const lua_Number x = lua_tonumberx(L, -1, &whole); whole) {
            in.kind = KILN_SETTING_FLOAT;  // a fraction, or a whole number past what a Lua integer holds: storable decides
            in.number = x;
        } else {
            return luaL_error(L, "%s takes a number", name.c_str());
        }
        if (in.kind == 0) in.number = double(in.integer);
        KilnSettingValue v{};
        std::string why;
        // the field's width is kiln.settings' to know (0: any 64-bit whole number here; its own set checks the field)
        if (!kset::storable(name, s.kind, 0, true, in, &v, &why)) return luaL_error(L, "%s", why.c_str());
        if (s.kind == KILN_SETTING_ENUM) {
            bool listed = false;
            std::string all;
            for (uint32_t o = 0; o < s.option_count && !listed; ++o) {
                KilnStr on{};
                int64_t ov = 0;
                if (gKSettings->option(idx, o, &on, &ov) != KILN_OK) continue;
                listed = ov == v.integer;
                all += (all.empty() ? "" : ", ") + std::string(on.ptr, on.len) + " (" + std::to_string(ov) + ")";
            }
            if (!listed) {
                // the value given, all of it (lua_pushfstring's %d is an int: 2^40 read 0)
                const std::string why = name + " has no option " + std::to_string(v.integer) + " (one of " + all + ")";
                return luaL_error(L, "%s", why.c_str());
            }
        }
        if (!byMod && (s.flags & KILN_SETTING_F_RANGE) && kset::outside(s.kind, s.min, s.max, v)) {
            // lua_pushfstring has no %g: the text is made here (durations in minutes, as kiln.log shows them)
            const bool minutes = s.kind == KILN_SETTING_DURATION;
            char range[96];
            std::snprintf(range, sizeof range, minutes ? "%g min to %g min" : "%g to %g", minutes ? s.min / 60e9 : s.min, minutes ? s.max / 60e9 : s.max);
            const std::string why = name + " is " + range + " from the console (the game's own range; a SET mod's value has no limit)";
            return luaL_error(L, "%s", why.c_str());
        }
        changes.emplace_back(idx, v);
        lua_pop(L, 1);
    }
    queueAdmin(L, [changes, owner] {
        for (const auto& [idx, v] : changes) {
            KilnSettingValue before{};
            if (gKSettings->set(owner, idx, &v, 0, &before) == KILN_OK) continue;
            char why[512] = {};
            if (gKSettings->last_error) gKSettings->last_error(why, sizeof why, nullptr);
            adminLog(std::string(LV_WARN "admin command adminChangeGameSettingsAction was not run by the game") + (why[0] ? ": " : "") + why);
        }
    });
    return 0;
}

// rt::keepSettingsBounds (SET-NOLIMITS): at a start, before the registry's stage (kiln-set's on_ready, once it runs SET mods),
// each installed SET mod's widened settings bounds as that mod's layer in the difficulty registry, as Kiln.Host does for a Kiln
// mod's. kiln.settings keeps them in kiln/state/settings-bounds.json ("set", by folder) for the values a SET mod set outside the
// game's range (Admin.changeSettings under the mod's own owner); the layers are bounds.h set_layers' batches, each submitted
// under an owner "settings:<layer mod>" that kiln.registry binds to the mod id kiln-set.<folder>. The owners stay for the process
// (revoking one drops its queued batch). A SET mod that is not installed (no folder with an init.lua) gets none, and kiln.log names
// it. Nothing to keep (no file, no SET mod in it): no word.
void keepSetLayers(const KilnApi* api, const std::string& storeFile) {
    if (!api) return;
    std::string text;
    {
        // no file: nothing to keep, no word. A file that is there but cannot be opened (no permission; on Windows another process
        // holding it, an antivirus scan) is said, as Kiln.Host says it for the Kiln mods' rows, never taken for no file (review of
        // SET-NOLIMITS: it was silent, and the values went back into the game's range without a word)
        const std::filesystem::path path = pathOf(storeFile);
        std::error_code ec;
        const bool there = std::filesystem::exists(path, ec);
        if (!there && !ec) return;
        std::ifstream f;
        if (there) f.open(path, std::ios::binary);
        if (!f) {
            adminLog(LV_WARN "settings-bounds.json could not be read (" + (ec ? ec.message() : std::string("it cannot be opened")) +
                     "): the values SET mods set outside the game's own range are taken back into it at this start");
            return;
        }
        text.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    const auto store = kset::read_store(text);
    if (!store) {
        adminLog(LV_WARN "settings-bounds.json is not a file Kiln can read: the values SET mods set outside the game's own range are "
                         "taken back into it at this start (kiln.settings keeps the file aside before it writes a new one)");
        return;
    }
    std::vector<std::string> installed;
    for (const std::string& folder : modFolders()) {
        std::error_code ec;
        if (std::filesystem::exists(pathOf(gModsDir) / pathOf(folder) / "init.lua", ec)) installed.push_back(folder);
    }
    std::vector<std::string> absent;
    const std::vector<kset::SetLayer> layers = kset::set_layers(*store, installed, &absent);
    if (!absent.empty()) {
        std::string names;
        for (const std::string& a : absent) names += (names.empty() ? "" : ", ") + a;
        adminLog(LV_LOG "widened settings bounds of " + names + " left out: not installed at this start");
    }
    if (layers.empty()) return;
    const auto* R = static_cast<const KilnRegistryApi*>(api->service(KilnStr{KILN_REGISTRY_SERVICE, sizeof(KILN_REGISTRY_SERVICE) - 1}, KILN_REGISTRY_VERSION));
    if (!R || R->header.size < offsetof(KilnRegistryApi, submit) + sizeof(R->submit) || !R->status || !R->submit || !api->owner_create) {
        adminLog(LV_WARN "kiln.registry is not running: the values SET mods set outside the game's own range are taken back into it at this start");
        return;
    }
    KilnRegistryStatus st{};
    st.size = sizeof st;
    if (R->status(&st) != KILN_OK || st.phase != KILN_REGISTRY_PHASE_NONE) {
        adminLog(LV_WARN "the registry's stage already ran: the values SET mods set outside the game's own range are taken back into it "
                         "at this start");
        return;
    }
    for (const kset::SetLayer& layer : layers) {
        const std::string id = "settings:" + layer.mod;
        const KilnOwner owner = api->owner_create(KilnStr{id.data(), id.size()});
        KilnRegistrySubmitResult res{};
        res.size = sizeof res;
        char report[1024] = {};
        size_t len = 0;
        const KilnResult rc = owner ? R->submit(owner, KilnStr{layer.ir.data(), layer.ir.size()}, &res, report, sizeof report, &len) : KILN_ERR_INVALID_ARGUMENT;
        if (rc != KILN_OK) {
            if (owner && api->owner_revoke) api->owner_revoke(owner);
            adminLog(std::string(LV_WARN) + layer.folder + ": its widened settings bounds were not taken by kiln.registry (" + std::to_string(rc) +
                     (report[0] ? std::string(", ") + report : std::string()) + "): the values it set outside the game's own range are taken back "
                     "into it at this start");
            continue;
        }
        adminLog(std::string(LV_LOG) + layer.folder + ": the settings it set outside the game's own range keep their bounds at this start (its "
                 "layer " + layer.mod + " in the difficulty registry, source kiln.settings): " + layer.fields);
    }
}

void resetAdmin() {
    std::lock_guard lock(gAdminMx);
    gAdminQueue.clear();
    gFlameWatch.clear();
}
void checkSent(uintptr_t) {}
void armAdmin(uintptr_t) {
    std::vector<AdminWork> q;
    {
        std::lock_guard lock(gAdminMx);
        q.swap(gAdminQueue);
    }
    for (auto& work : q) work.fn();
    if (!gFlameWatch.empty()) flamePoll();
}
