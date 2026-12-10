// SPDX-License-Identifier: MIT
// Since 0.2.0-dev.32.3: the mods' recipes get the player knowledge object every recipe of the game has (Flags, expectedFlags
// 3: flag 0 seen, flag 1 crafted; no knowledge per flag, no XP, no world object), so the crafting menu's "new" mark clears on
// them (docs/re/quests.md "The crafting menu's new mark"). The real compiler and publisher over the synthetic resources of
// bootpack_memory_test.cpp: the one-pass build and the per-mod build's last layer, an id a mod or the game has, the cap.
#define main memory_regression_main
#include "quest_layout_fixture.h"
#include "bootpack_memory_test.cpp"
#undef main

#include <set>

namespace {
constexpr uint32_t kVanillaPlayer = 2;  // base(): the game's one player object
std::vector<uint32_t> ids_from(uint32_t first, size_t n) {
    std::vector<uint32_t> v;
    for (size_t i = 0; i < n; ++i) v.push_back(first + static_cast<uint32_t>(i));
    return v;
}
ModInput recipes_mod(const char* id, std::vector<uint32_t> recipes) {
    ModInput mod;
    mod.id = id;
    mod.recipes = std::move(recipes);
    return mod;
}
// The object the game has for each of its recipes (game data 5d9ef2f1: all 2,542 recipes alike).
bool recipe_shaped(const Bytes& b, uint32_t id) {
    const uint8_t* p = knowledge_find(b.data(), b.size(), true, id);
    if (!p || knowledge_find(b.data(), b.size(), false, id)) return false;
    uint32_t expected = 0, xp = 0;
    std::memcpy(&expected, p + 8, 4);
    std::memcpy(&xp, p + 0x10, 4);
    return p[5] == 0 && p[6] == 1 && p[7] == kFlags && expected == 3 && p[0xc] == 0 && xp == 0 && p[0x14] == 0;
}
size_t player_objects(const Bytes& b) {
    uint32_t w = 0, p = 0;
    return knowledge_counts(b.data(), b.size(), &w, &p) ? p : 0;
}

void one_pass_build() {
    Store store;
    const auto backend = store.backend();
    // a recipe of a mod, the game's own id, and the mod's recipe twice: one object, the game's left as it is
    const auto pack = compile_pack({recipes_mod("lumen", {0x00c0ffee, kVanillaPlayer, 0x00c0ffee})}, backend.game);
    CHECK(pack.ok && pack.any && pack.errors.empty() && pack.shared_failure.empty());
    CHECK(pack.knowledge.size() == 1);
    CHECK(recipe_shaped(pack.res_knowledge, 0x00c0ffee));
    CHECK(player_objects(pack.res_knowledge) == 2);
    CHECK(pack.manifest.contains("autoKnowledge") && pack.manifest["autoKnowledge"].value("objects", 0) == 1);
    CHECK(pack.manifest["mods"].empty());  // no mod's own content: no manifest entry, nothing that could fail a mod
    // the same id tracked by a mod (a KnowledgeBlock Craft): that mod's, with no error, once
    ModInput tracker;
    tracker.id = "tracker";
    tracker.documents = {ojson{{"knowledge", {{"track.r", {{"id", "0x00c0ffee"}, {"track", "craft"}}}}}}};
    const auto both = compile_pack({tracker, recipes_mod("lumen", {0x00c0ffee, 0x00c0ffef})}, backend.game);
    CHECK(both.ok && both.errors.empty());
    CHECK(both.knowledge.size() == 2);
    CHECK(both.manifest["autoKnowledge"].value("objects", 0) == 1);
    CHECK(recipe_shaped(both.res_knowledge, 0x00c0ffee) && recipe_shaped(both.res_knowledge, 0x00c0ffef));
    // no recipes: nothing is built (a game without mods' recipes keeps its own table)
    const auto none = compile_pack({recipes_mod("empty", {})}, backend.game);
    CHECK(!none.any && none.res_knowledge.empty());
    // the per-mod build's own compile leaves them to its last layer
    const auto per_mod = compile_pack({recipes_mod("lumen", {0x00c0ffee})}, backend.game, false);
    CHECK(!per_mod.any && per_mod.knowledge.empty());
}

void last_layer_of_the_per_mod_build() {
    Store store;
    const auto backend = store.backend();
    ModInput quests;  // a mod with its own knowledge, and recipes
    quests.id = "b-quests";
    quests.documents = {ojson{{"knowledge", {{"seen", {{"scope", "both"}}}}}}};
    quests.recipes = {0x0000b001};
    ModInput tracker;  // a later mod tracks the first mod's recipe itself
    tracker.id = "c-tracker";
    tracker.documents = {ojson{{"knowledge", {{"track.r", {{"id", "0x0000a001"}, {"track", "craft"}}}}}}};
    const auto result = bootpack::build({recipes_mod("a-recipes", {0x0000a001, 0x0000a002}), quests, tracker}, backend);
    CHECK(!result.stopped && result.errors.empty());
    std::vector<std::string> committed;
    for (const auto& applied : result.applied) committed.push_back(applied.mod);
    // a mod with only recipes has no layer of its own; the recipes' layer is last
    CHECK(committed == (std::vector<std::string>{"b-quests", "c-tracker", kAutoLayer}));
    CHECK(result.manifest.contains("autoKnowledge") && result.manifest["autoKnowledge"].value("objects", 0) == 2);
    CHECK(result.manifest["autoKnowledge"]["mods"] == (ojson{{"a-recipes", 1}, {"b-quests", 1}}));
    std::set<std::string> ids;
    for (const auto& m : result.manifest["mods"]) ids.insert(m.value("id", ""));
    CHECK(!ids.count(kAutoLayer));  // not a mod: never in the mods' list
    if (!store.layers.empty()) {
        const auto& b = store.layers.back().bytes;
        for (const uint32_t id : {0x0000a001u, 0x0000a002u, 0x0000b001u}) CHECK(recipe_shaped(b, id));
        CHECK(knowledge_find(b.data(), b.size(), false, derive_id("b-quests", "know", "seen")) != nullptr);
        CHECK(player_objects(b) == 1 + 1 + 3);  // the game's, b's own, and three recipes (a001 once: the tracker's)
    }
    for (auto it = result.applied.rbegin(); it != result.applied.rend(); ++it) {
        std::string why;
        CHECK(bootpack::withdraw(*it, backend, &why));
    }
    CHECK(store.layers.empty() && store.original == base());
}

void the_layer_never_stops_a_start() {
    // kiln.assets refuses the recipes' layer: a warning, the mods' layers stay, nothing stops
    Store store;
    auto backend = store.backend();
    const auto put = backend.put;
    uint64_t auto_owner = 0;
    const auto owner = backend.owner;
    backend.owner = [&](const std::string& mod) {
        const uint64_t o = owner(mod);
        if (mod == kAutoLayer) auto_owner = o;
        return o;
    };
    backend.put = [&](uint64_t o, const bootpack::Resource& r, std::string* why) {
        if (o == auto_owner) { *why = "refused here"; return false; }
        return put(o, r, why);
    };
    ModInput quests;
    quests.id = "quests";
    quests.documents = {ojson{{"knowledge", {{"seen", ojson::object()}}}}};
    quests.recipes = {0x00000d01};
    const auto result = bootpack::build({quests}, backend);
    CHECK(!result.stopped && result.errors.empty());
    CHECK(result.applied.size() == 1 && store.layers.size() == 1);
    bool warned = false;
    for (const auto& w : result.warnings) warned |= w.find(kAutoLayer) != std::string::npos && w.find("refused here") != std::string::npos;
    CHECK(warned);
    if (!store.layers.empty()) CHECK(!knowledge_find(store.layers.back().bytes.data(), store.layers.back().bytes.size(), true, 0x00000d01));

    // the game's table cannot be read: with only recipes, a warning in either build, never a shared failure or a stop
    Store bare;
    auto none = bare.backend();
    none.game.read = [](const Guid&, uint32_t, const uint8_t**, size_t*) { return false; };
    const auto stopped = bootpack::build({recipes_mod("only", {0x00000e01})}, none);
    CHECK(!stopped.stopped && stopped.errors.empty() && stopped.applied.empty());
    const auto one = compile_pack({recipes_mod("only", {0x00000e01})}, none.game);
    CHECK(one.shared_failure.empty() && !one.any && one.errors.empty() && !one.warnings.empty());
}

void table_size() {
    Store store;
    const auto backend = store.backend();
    // a large mod set fits: 2,000 recipes
    const auto big = compile_pack({recipes_mod("big", ids_from(0x00100000, 2000))}, backend.game);
    CHECK(big.ok && big.any && big.knowledge.size() == 2000 && big.warnings.empty());
    CHECK(player_objects(big.res_knowledge) == 2001);
    // over the cap: the player table stays at kAutoPlayerCap, one warning names who is left out and how many
    const size_t want = kAutoPlayerCap + 500;
    const auto over = compile_pack({recipes_mod("huge-a", ids_from(0x00200000, want - 600)), recipes_mod("huge-b", ids_from(0x00300000, 600))},
                                   backend.game);
    CHECK(over.ok && over.any);
    CHECK(player_objects(over.res_knowledge) == kAutoPlayerCap);
    const size_t left = want - (kAutoPlayerCap - 1);
    bool told = false;
    for (const auto& w : over.warnings)
        told |= w.find(std::to_string(left) + " recipe(s)") != std::string::npos && w.find("huge-b (" + std::to_string(left) + ")") != std::string::npos;
    CHECK(told);
    // the game's reservation warning does not count the recipes' objects (they hold a state only for recipes a player looked at)
    for (const auto& w : over.warnings) CHECK(w.find("reserves") == std::string::npos);
    // review: the one-pass build counts the mods' own player objects (not in the game's table yet) under the same cap
    ModInput own;
    own.id = "own";
    ojson known = ojson::object();
    for (int i = 0; i < 300; ++i) known["k" + std::to_string(i)] = ojson::object();
    own.documents = {ojson{{"knowledge", known}}};
    const auto capped = compile_pack({own, recipes_mod("many", ids_from(0x00400000, kAutoPlayerCap))}, backend.game);
    CHECK(capped.ok && capped.any && capped.errors.empty());
    CHECK(player_objects(capped.res_knowledge) == kAutoPlayerCap);
    CHECK(capped.manifest["autoKnowledge"].value("objects", 0) == static_cast<int>(kAutoPlayerCap) - 301);
    // the helper itself: an id taken by a mod, an id of the game's other map, 0
    std::vector<std::string> warnings;
    const Bytes b = base();
    const auto defs = auto_recipe_knowledge(b.data(), b.size(), {{"m", {0, 1, kVanillaPlayer, 7, 8}}}, {8}, &warnings);
    CHECK(defs.size() == 1 && defs.front().id == 7 && warnings.empty());  // 1 is the game's world object, 2 its player one
}
// ---- the tracked items' ItemKnowledge rows (since 0.2.0-dev.32.36, kiln#254) ----------------------------------------
// The game's ItemKnowledgeResource in small: two buckets, the rows of items 4 and 3 (the game's shape: Inspected locked).
Bytes items_base() {
    Bytes b(24);
    array(b, 0, 16, 2); put32(b, b.size() - 16, 0); put32(b, b.size() - 12, 1); put32(b, b.size() - 8, 1); put32(b, b.size() - 4, 1);
    array(b, 8, 8, 2); put32(b, b.size() - 8, 4); put32(b, b.size() - 4, 3);
    array(b, 16, 112, 2);
    const size_t rows = b.size() - 112;
    put32(b, rows, 4); b[rows + 4] = 0x10;
    put32(b, rows + 56, 3); b[rows + 56 + 4] = 0x18;
    return b;
}
// A mod that tracks items: (id, scope) pairs, "" for the default scope (both).
ModInput tracker_mod(const char* id, std::vector<std::pair<uint32_t, std::string>> items) {
    ModInput mod;
    mod.id = id;
    ojson knowledge = ojson::object();
    for (const auto& [item, scope] : items) {
        char text[16];
        std::snprintf(text, sizeof text, "0x%08x", item);
        ojson entry = {{"id", text}, {"track", "pickup"}};
        if (!scope.empty()) entry["scope"] = scope;
        knowledge[std::string("track.") + text] = entry;
    }
    mod.documents = {ojson{{"knowledge", knowledge}}};
    return mod;
}
// The game's common row: the item's id, Inspected (bit 4) locked, nothing else.
bool common_row(const Bytes& b, uint32_t id) {
    const uint8_t* row = item_knowledge_find(b.data(), b.size(), id);
    if (!row) return false;
    uint32_t key = 0;
    std::memcpy(&key, row, 4);
    return key == id && row[4] == 0x10 && std::all_of(row + 5, row + 56, [](uint8_t c) { return c == 0; });
}
const Bytes* last_items(const Store& store) {
    Guid items;
    parse_guid(kGuidItemKnowledge, &items);
    for (auto it = store.layers.rbegin(); it != store.layers.rend(); ++it)
        if (it->guid == items && it->type == kTypeItemKnowledge) return &it->bytes;
    return nullptr;
}

void item_rows_one_pass() {
    Store store;
    store.items_original = items_base();
    const auto backend = store.backend();
    // tracked in both scopes and per player: a row each; in the world only: none (no player object keeps the state); a row
    // the game has already (item 3): as it is
    const auto pack = compile_pack({tracker_mod("lantern", {{0x00be1700, ""}, {0x00be1701, "player"}, {0x00be1702, "world"}, {3, ""}})},
                                   backend.game);
    CHECK(pack.ok && pack.any && pack.errors.empty());
    CHECK(!pack.res_items.empty());
    CHECK(common_row(pack.res_items, 0x00be1700) && common_row(pack.res_items, 0x00be1701));
    CHECK(!item_knowledge_find(pack.res_items.data(), pack.res_items.size(), 0x00be1702));
    const uint8_t* game = item_knowledge_find(pack.res_items.data(), pack.res_items.size(), 3);
    CHECK(game && game[4] == 0x18);
    uint32_t rows = 0;
    CHECK(item_knowledge_count(pack.res_items.data(), pack.res_items.size(), &rows) && rows == 4);
    CHECK(pack.manifest.contains("autoItemKnowledge") && pack.manifest["autoItemKnowledge"] == (ojson{{"rows", 2}, {"mods", {{"lantern", 2}}}}));
    // the player objects the rows go with: the mod's own tracking, as before
    CHECK(knowledge_find(pack.res_knowledge.data(), pack.res_knowledge.size(), true, 0x00be1700));
    CHECK(knowledge_find(pack.res_knowledge.data(), pack.res_knowledge.size(), false, 0x00be1702));
    // a recipe tracked, recipes recorded, nothing tracked: no rows
    ModInput craft;
    craft.id = "craft";
    craft.documents = {ojson{{"knowledge", {{"track.r", {{"id", "0x00c0ffee"}, {"track", "craft"}}}}}}};
    const auto none = compile_pack({craft, recipes_mod("lumen", {0x00c0ffef})}, backend.game);
    CHECK(none.ok && none.any && none.res_items.empty() && !none.manifest.contains("autoItemKnowledge"));
    // a refused mod's items: no object, no row (the other mod's are built)
    ModInput broken = tracker_mod("broken", {{0x00be1800, ""}});
    broken.documents.push_back(ojson{{"knowledge", {{"bad", {{"type", "nonsense"}}}}}});
    const auto mixed = compile_pack({broken, tracker_mod("lantern", {{0x00be1700, ""}})}, backend.game);
    CHECK(!mixed.errors.empty() && mixed.any);
    CHECK(common_row(mixed.res_items, 0x00be1700) && !item_knowledge_find(mixed.res_items.data(), mixed.res_items.size(), 0x00be1800));
    // without the game's ItemKnowledgeResource: the knowledge as before, the rows a warning
    Store bare;
    const auto without = compile_pack({tracker_mod("lantern", {{0x00be1700, ""}})}, bare.backend().game);
    CHECK(without.ok && without.any && without.errors.empty() && without.shared_failure.empty() && without.res_items.empty());
    CHECK(knowledge_find(without.res_knowledge.data(), without.res_knowledge.size(), true, 0x00be1700));
    bool warned = false;
    for (const auto& w : without.warnings) warned |= w.find("auto item knowledge") != std::string::npos && w.find("backpack") != std::string::npos;
    CHECK(warned);
    // the per-mod build's own compile leaves the rows to its last layer
    const auto per_mod = compile_pack({tracker_mod("lantern", {{0x00be1700, ""}})}, backend.game, false);
    CHECK(per_mod.ok && per_mod.any && per_mod.res_items.empty());
    // the helper: the ids a mod's documents track with a player object
    CHECK(tracked_items(tracker_mod("t", {{9, ""}, {10, "world"}, {11, "player"}})) == (std::vector<uint32_t>{9, 11}));
}

// The client's item knowledge holds kItemRowCap items: a game table near it takes the first of the mods' rows, the rest keep
// the mark with one warning naming the mod. `rows` game rows in one bucket (ids 0x10000..), the common shape.
Bytes items_of(uint32_t rows) {
    Bytes b(24);
    array(b, 0, 8, 1); put32(b, b.size() - 8, 0); put32(b, b.size() - 4, rows);
    array(b, 8, size_t{4} * rows, rows);
    for (uint32_t i = 0; i < rows; ++i) put32(b, b.size() - size_t{4} * (rows - i), 0x10000 + i);
    array(b, 16, size_t{56} * rows, rows);
    for (uint32_t i = 0; i < rows; ++i) {
        const size_t row = b.size() - size_t{56} * (rows - i);
        put32(b, row, 0x10000 + i);
        b[row + 4] = 0x10;
    }
    return b;
}
void item_rows_cap() {
    Store store;
    store.items_original = items_of(kItemRowCap - 2);
    uint32_t rows = 0;
    CHECK(item_knowledge_count(store.items_original.data(), store.items_original.size(), &rows) && rows == kItemRowCap - 2);
    const auto pack = compile_pack({tracker_mod("lantern", {{0x00be1700, ""}, {0x00be1701, ""}, {0x00be1702, ""}})}, store.backend().game);
    CHECK(pack.ok && pack.errors.empty());
    CHECK(item_knowledge_count(pack.res_items.data(), pack.res_items.size(), &rows) && rows == kItemRowCap);
    CHECK(common_row(pack.res_items, 0x00be1700) && common_row(pack.res_items, 0x00be1701));
    CHECK(!item_knowledge_find(pack.res_items.data(), pack.res_items.size(), 0x00be1702));
    CHECK(pack.manifest["autoItemKnowledge"] == (ojson{{"rows", 2}, {"mods", {{"lantern", 2}}}}));
    size_t warned = 0;
    for (const auto& w : pack.warnings) warned += w.find("1 tracked item(s) keep the backpack's") != std::string::npos && w.find("lantern (1)") != std::string::npos;
    CHECK(warned == 1);
    // a full table: no rows, the warning, the mod's knowledge as before
    Store full;
    full.items_original = items_of(kItemRowCap);
    const auto none = compile_pack({tracker_mod("lantern", {{0x00be1700, ""}})}, full.backend().game);
    CHECK(none.ok && none.any && none.errors.empty() && none.res_items.empty() && !none.manifest.contains("autoItemKnowledge"));
    CHECK(knowledge_find(none.res_knowledge.data(), none.res_knowledge.size(), true, 0x00be1700));
    warned = 0;
    for (const auto& w : none.warnings) warned += w.find("lantern (1)") != std::string::npos;
    CHECK(warned == 1);
}

void item_rows_last_layer() {
    Store store;
    store.items_original = items_base();
    const auto backend = store.backend();
    ModInput broken = tracker_mod("c-broken", {{0x00be1800, ""}});
    broken.documents.push_back(ojson{{"knowledge", {{"bad", {{"type", "nonsense"}}}}}});
    const auto result = bootpack::build({tracker_mod("a-lantern", {{0x00be1700, ""}, {0x00be1702, "world"}}), recipes_mod("b-recipes", {0x0000b001}),
                                         broken},
                                        backend);
    CHECK(!result.stopped);
    std::vector<std::string> committed;
    for (const auto& applied : result.applied) committed.push_back(applied.mod);
    CHECK(committed == (std::vector<std::string>{"a-lantern", kAutoLayer}));  // c-broken refused
    CHECK(result.item_rows == 1);
    CHECK(result.manifest.contains("autoItemKnowledge") && result.manifest["autoItemKnowledge"] == (ojson{{"rows", 1}, {"mods", {{"a-lantern", 1}}}}));
    const Bytes* items = last_items(store);
    CHECK(items != nullptr);
    if (items) {
        CHECK(common_row(*items, 0x00be1700));
        CHECK(!item_knowledge_find(items->data(), items->size(), 0x00be1702));  // world only
        CHECK(!item_knowledge_find(items->data(), items->size(), 0x00be1800));  // its mod was refused
        CHECK(item_knowledge_find(items->data(), items->size(), 3) && item_knowledge_find(items->data(), items->size(), 4));
    }
    // the recipes' objects are in the same layer
    if (!store.layers.empty()) {
        Guid knowledge;
        parse_guid(kGuidKnowledge, &knowledge);
        for (auto it = store.layers.rbegin(); it != store.layers.rend(); ++it)
            if (it->guid == knowledge) { CHECK(recipe_shaped(it->bytes, 0x0000b001)); break; }
    }
    for (auto it = result.applied.rbegin(); it != result.applied.rend(); ++it) {
        std::string why;
        CHECK(bootpack::withdraw(*it, backend, &why));
    }
    CHECK(store.layers.empty() && store.original == base() && store.items_original == items_base());

    // only tracked items (no recipe anywhere): the last layer runs for the rows alone
    Store alone;
    alone.items_original = items_base();
    const auto only = bootpack::build({tracker_mod("lantern", {{0x00be1700, ""}})}, alone.backend());
    CHECK(!only.stopped && only.errors.empty() && only.item_rows == 1);
    CHECK(only.applied.size() == 2 && only.applied.back().mod == kAutoLayer);
    CHECK(last_items(alone) && common_row(*last_items(alone), 0x00be1700));
    // without the game's ItemKnowledgeResource: the mod's own layer as before, the rows a warning, no stop
    Store bare;
    const auto without = bootpack::build({tracker_mod("lantern", {{0x00be1700, ""}})}, bare.backend());
    CHECK(!without.stopped && without.errors.empty() && without.item_rows == 0);
    CHECK(without.applied.size() == 1 && without.applied.front().mod == "lantern" && !last_items(bare));
    bool warned = false;
    for (const auto& w : without.warnings) warned |= w.find("auto item knowledge") != std::string::npos;
    CHECK(warned);
    // kiln.assets refuses the rows: a warning, the mod's layer stays
    Store refusing;
    refusing.items_original = items_base();
    auto rb = refusing.backend();
    const auto put = rb.put;
    rb.put = [&](uint64_t o, const bootpack::Resource& r, std::string* why) {
        if (r.type == kTypeItemKnowledge) { *why = "refused here"; return false; }
        return put(o, r, why);
    };
    const auto refused = bootpack::build({tracker_mod("lantern", {{0x00be1700, ""}})}, rb);
    CHECK(!refused.stopped && refused.errors.empty() && refused.item_rows == 0 && !last_items(refusing));
    CHECK(refused.applied.size() == 1 && refused.applied.front().mod == "lantern");
}
}  // namespace

int main() {
    quest_fixture::use();  // the game's quest layouts, as every supported build has them
    one_pass_build();
    last_layer_of_the_per_mod_build();
    the_layer_never_stops_a_start();
    table_size();
    item_rows_one_pass();
    item_rows_last_layer();
    item_rows_cap();
    std::printf("auto knowledge: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
