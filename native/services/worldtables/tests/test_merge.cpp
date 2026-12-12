// SPDX-License-Identifier: MIT
// kiln.worldtables' portable part on the host: see run.sh.
#include <algorithm>
#include <bit>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <tuple>

#include "merge.h"
#include "preview.h"
#include "terrain.h"
#include "reflect.h"
#include "pool_registration.h"
#include "../../../core/abi/services/kiln_worldtables.h"
static_assert(offsetof(KilnWorldTablesApi,material_budget)==144);
static_assert(offsetof(KilnWorldTablesApi,pool_budget)==152);
static_assert(offsetof(KilnWorldTablesApi,define_pool_result)==160);
static_assert(offsetof(KilnWorldTablesApi,pool_registration)==168);
static_assert(offsetof(KilnWorldTablesApi,defined_count)==176);
static_assert(sizeof(KilnWorldTablesApi)==184);

using namespace kwt;

namespace {

int g_failed = 0, g_passed = 0;
void check(const char* name, bool ok, const std::string& detail = "") {
    (ok ? g_passed : g_failed)++;
    std::printf("%s %s%s%s\n", ok ? "PASS" : "FAIL", name, detail.empty() ? "" : ": ", detail.c_str());
}

template <class T>
void wr(Bytes& b, size_t at, T v) {
    std::memcpy(b.data() + at, &v, sizeof v);
}
template <class T>
T rd(const Bytes& b, size_t at) {
    T v;
    std::memcpy(&v, b.data() + at, sizeof v);
    return v;
}

// The game's layouts on the current builds (the service reads them from reflection).
Layouts layouts() {
    Layouts L;
    L.reg_terrain = 0, L.reg_building = 8, L.reg_size = 16;
    L.building = {180, 0, 4, 0x14, 0x18, 0x1c, 0x50, 0x64, 0x6c};
    L.terrain = {184, 0, 4, 0x14, 0x18, 0x1c, 0x54, 0x68, UINT32_MAX};
    L.world_guids = 0x1c, L.world_size = 4360;
    L.pools = 0, L.pool_stride = 24, L.pool_materials = 8, L.pool_name = 16;
    L.blueprints = 0, L.bp_stride = 28, L.bp_item = 0, L.bp_data = 16;
    L.hardness_names = {"Soft", "SlightlyHard", "ModeratelyHard", "Hard", "VeryHard", "Unbreakable"};
    L.class_names = {"None", "Wood", "Stone", "Metal"};
    return L;
}

// A registry with building configs for the given cell ids (each with an item but `no_item`), one terrain config, and a conditional list on the first building
// config that points at real bytes past the arrays, as the game's do.
Bytes registry(const std::vector<int>& cells, int no_item) {
    const Layouts L = layouts();
    Bytes b(16 + 184 + cells.size() * 180 + 20, 0);
    wr<int32_t>(b, 0, 16), wr<uint32_t>(b, 4, 1);
    b[16] = 2;                                 // terrain id 2
    wr<int32_t>(b, 16 + 0x1c, 5);              // health
    const size_t at = 16 + 184;
    wr<int32_t>(b, 8, static_cast<int32_t>(at - 8)), wr<uint32_t>(b, 12, static_cast<uint32_t>(cells.size()));
    for (size_t i = 0; i < cells.size(); ++i) {
        const size_t c = at + i * 180;
        b[c] = static_cast<uint8_t>(cells[i] - 128);
        if (cells[i] != no_item) b[c + 4] = 0xAB;
        b[c + L.building.hardness] = 2;
        wr<int32_t>(b, c + L.building.health, 250);
        b[c + L.building.klass] = 2;
    }
    const size_t list = at + cells.size() * 180;
    wr<int32_t>(b, at + L.building.conditional, static_cast<int32_t>(list - (at + L.building.conditional)));
    wr<uint32_t>(b, at + L.building.conditional + 4, 1);
    wr<float>(b, list, 0.5f);
    return b;
}

Material material(const std::string& mod, const std::string& block) {
    Material m;
    m.mod = mod;
    m.block = block;
    m.guid = derive_guid(mod, "material", block);
    m.item = true;
    m.item_id = item_id_of(derive_guid(mod, "item", block));
    return m;
}

Bytes read(const char* path) {
    std::ifstream f(path, std::ios::binary);
    return Bytes(std::istreambuf_iterator<char>(f), {});
}

// A pool registry as the game's: each pool {slot, id, materials BlobArray<ItemId>, debugName BlobString}, the lists and names after the records.
Bytes pool_registry(const std::vector<std::pair<std::string, uint32_t>>& pools) {
    Bytes b(8 + pools.size() * 24, 0);
    wr<int32_t>(b, 0, 8), wr<uint32_t>(b, 4, static_cast<uint32_t>(pools.size()));
    for (size_t i = 0; i < pools.size(); ++i) {
        const size_t rec = 8 + i * 24;
        const size_t list = b.size();
        b.resize(list + size_t{pools[i].second} * 4);
        for (uint32_t k = 0; k < pools[i].second; ++k) wr<uint32_t>(b, list + k * 4, 0x1000u * static_cast<uint32_t>(i + 1) + k);
        wr<int32_t>(b, rec + 8, static_cast<int32_t>(list - (rec + 8))), wr<uint32_t>(b, rec + 12, pools[i].second);
        const size_t name = b.size();
        b.insert(b.end(), pools[i].first.begin(), pools[i].first.end());
        while (b.size() % 4) b.push_back(0);
        wr<int32_t>(b, rec + 16, static_cast<int32_t>(name - (rec + 16))), wr<uint32_t>(b, rec + 20, static_cast<uint32_t>(pools[i].first.size()));
    }
    return b;
}

uint32_t pool_size(const Bytes& b, const std::string& name) {
    std::map<std::string, uint32_t> n;
    std::string why;
    return pool_counts(b, layouts(), &n, &why) && n.count(name) ? n[name] : UINT32_MAX;
}

}  // namespace

// ---- crafting props: WorkshopRegistryResource.craftingProps -----------------------------------------------------------
// The layout on the current builds (the service reads it from reflection): BlobArray at 16 of 48-byte entries {guid 0, id 16, index 20, name 24, item 28, itemRef 32}.
CraftingPropLayout craft_layout() {
    CraftingPropLayout C;
    C.ok = true, C.array = 16, C.stride = 48, C.guid = 0, C.id = 16, C.index = 20, C.name = 24, C.item = 28, C.item_ref = 32;
    return C;
}

// A registry resource whose crafting props take the places 0..n-1, as the game's 51 do, followed by 5 bytes of something else (the blobs after the array).
Bytes craft_registry(uint32_t n) {
    Bytes b(24 + 8 + size_t{n} * 48 + 5, 0xEE);
    for (size_t i = 0; i < 24; ++i) b[i] = 0;
    wr<int32_t>(b, 16, 16), wr<uint32_t>(b, 20, n);
    for (uint32_t i = 0; i < n; ++i) {
        uint8_t* e = b.data() + 32 + size_t{i} * 48;
        std::memset(e, 0, 48);
        e[0] = static_cast<uint8_t>(i + 1), e[16] = static_cast<uint8_t>(0x40 + i), e[20] = static_cast<uint8_t>(i), e[24] = 7;
    }
    return b;
}

ojson craft_doc(const std::string& section, const std::string& block, const ojson& body) {
    ojson d = ojson::object();
    d[section] = ojson::object();
    d[section][block] = body;
    return d;
}

void jsonc_test() {
    const auto mixed = parse_relaxed(R"({
        // A mixed block file has the same JSONC syntax as the managed loader.
        "props": {"table": {"name": "Table /* literal } */", "provides": true,},},
        "quests": {"q": {"name": "Q", "steps": ["x", /* } ] , */],},},
    })");
    check("jsonc.mixed-trailing-and-comments", mixed.is_object() && mixed.contains("quests") && mixed["props"]["table"]["name"] == "Table /* literal } */");
    ModFile mf;
    mf.mod = "jsonc", mf.file = "mixed.json", mf.clients = "mod";
    if (!mixed.is_discarded()) read_crafting_props(mixed, &mf);
    check("jsonc.mixed-provides-still-merged", mf.errors.empty() && mf.craft_props.size() == 1);
    check("jsonc.escaped-strings", parse_relaxed(R"(["quote: \" , ]", "slash: \\",])").is_array());
    for (const char* bad : {"[,]", "[1,,]", "{,}", "{\"a\":,}", "{\"a\":1,,}", "[1,/* unterminated", "[1,] true"})
        check("jsonc.malformed-remains-invalid", parse_relaxed(bad).is_discarded(), bad);
    check("jsonc.depth-64", parse_relaxed(std::string(64, '[') + "0" + std::string(64, ']')).is_array());
    check("jsonc.depth-65-refused", parse_relaxed(std::string(65, '[') + "0" + std::string(65, ']')).is_discarded());
    check("jsonc.comment-braces-do-not-affect-depth", parse_relaxed("[/*" + std::string(100, '[') + "*/1,]").is_array());
}

// The materials registries (the Gate, round 3): a registry edit of a game material sits above a MaterialTweakBlock of the same
// field. kiln.content's boot back-end wrote the edit into the bytes this merge reads; the tweak leaves that field out.
void registry_yield_test() {
    const std::string report = R"({"format": 1, "fields": [
      {"registry": "materials", "id": "game:building_0000001b", "field": "hardness", "applies": "restart", "base": {"value": "moderatelyHard", "origin": "archive"},
       "writers": [{"kind": "registry", "mod": "rocks", "op": "hard", "value": "hard", "stage": "alter", "source": "content/registry.json", "n": 1, "certainty": "certain"}],
       "result": "hard", "winner": "rocks"},
      {"registry": "materials", "id": "game:building_0000001b", "field": "cell", "applies": "restart", "base": {"value": 155, "origin": "archive"},
       "writers": [{"kind": "resourcePatch", "mod": "old", "value": 155}], "result": 155, "winner": "old"},
      {"registry": "terrainMaterials", "id": "game:terrain_00000002", "field": "health", "applies": "restart", "base": {"value": 5, "origin": "archive"},
       "writers": [{"kind": "registry", "mod": "dig", "op": {"mul": 2}, "value": 10}], "result": 10, "winner": "dig"},
      {"registry": "items", "id": "game:wood", "field": "maxStack", "applies": "worldLoad", "base": {"value": 50, "origin": "archive"},
       "writers": [{"kind": "registry", "mod": "x", "value": 99}], "result": 99, "winner": "x"}]})";
    std::string why;
    const std::vector<RegistryWrite> w = registry_material_writes(report, &why);
    check("yield.reads-the-registrys-material-writes",
          w.size() == 2 && w[0].registry == "materials" && w[0].id == "game:building_0000001b" && w[0].field == "hardness" && w[0].mod == "rocks" &&
              w[1].registry == "terrainMaterials" && w[1].field == "health" && w[1].mod == "dig",
          std::to_string(w.size()) + " " + why);
    check("yield.a-report-that-does-not-read", registry_material_writes("{not json", &why).empty() && !why.empty(), why);
    check("yield.no-fields-no-writes", registry_material_writes(R"({"format": 1})", &why).empty());
    why.clear();
    const auto cut = registry_material_writes(R"({"fields": [{"registry": "materials", "id": "game:building_0000000f", "field": "health",
        "writers": [{"kind": "registry", "mod": "m"}], "winner": "m"}], "truncated": {"fields": 3, "conflicts": 0, "refused": 0, "added": 0, "removed": 0}})", &why);
    check("yield.a-cut-report-says-so", cut.size() == 1 && why.find("3 field row(s) out") != std::string::npos, why);
    // review of G11: a replayed package's stand-in (a registry writer with "standIn") lies below Kiln's older paths, as the
    // package's own archive value did (registries README, effect replay): a tweak never yields to it, only to a mod's edit
    why.clear();
    const auto replayed = registry_material_writes(R"({"fields": [
      {"registry": "materials", "id": "game:building_0000000f", "field": "health",
       "writers": [{"kind": "registry", "mod": "replay.sf.digfast", "stage": "alter", "standIn": true, "op": 50}], "winner": "replay.sf.digfast"},
      {"registry": "materials", "id": "game:building_0000001b", "field": "health",
       "writers": [{"kind": "registry", "mod": "replay.sf.digfast", "standIn": true, "op": 50}, {"kind": "registry", "mod": "rocks", "op": 900}],
       "winner": "rocks"}]})", &why);
    check("yield.never-to-a-replayed-stand-in", replayed.size() == 1 && replayed[0].id == "game:building_0000001b" && replayed[0].mod == "rocks",
          std::to_string(replayed.size()) + " " + why);

    Tweak a;  // a tweak of the same material: hardness is the registry's, health stays the tweak's
    a.mod = "old", a.block = "harder", a.material = "StoneRough", a.cell = 155;
    a.strength.hardness = 5, a.strength.health = 900;
    Tweak b;  // terrain: its only field is the registry's, so nothing is left of it
    b.mod = "old", b.block = "soil", b.material = "TerrainStone", b.cell = 2;
    b.strength.health = 7;
    Tweak c;  // another material: untouched
    c.mod = "old", c.block = "wood", c.material = "WoodRough", c.cell = 143;
    c.strength.hardness = 1;
    // gen 0: with no registry edit of a material every tweak stays as written (old mods keep their numbers)
    std::vector<Tweak> same{a, b, c};
    std::vector<std::string> none_notes;
    check("yield.no-registry-edit-changes-nothing",
          yield_to_registry(&same, {}, [](const RegistryWrite& r) { return material_cell(r.registry, r.id); }, &none_notes) == 0 && same.size() == 3 &&
              same[0].strength.hardness == 5 && same[0].strength.health == 900 && same[1].strength.health == 7 && same[2].strength.hardness == 1 && none_notes.empty());
    std::vector<Tweak> tweaks{a, b, c};
    const auto cell_of = [](const RegistryWrite& r) { return material_cell(r.registry, r.id); };
    std::vector<std::string> notes;
    const size_t n = yield_to_registry(&tweaks, w, cell_of, &notes);
    check("yield.counts-the-fields-left-out", n == 2, std::to_string(n));
    check("yield.keeps-the-tweaks-other-fields", tweaks.size() == 3 && tweaks[0].block == "harder" && !tweaks[0].strength.hardness && tweaks[0].strength.health == 900);
    check("yield.keeps-a-tweak-with-no-strength-left", tweaks.size() == 3 && tweaks[1].block == "soil" && !tweaks[1].strength.any() && tweaks[2].block == "wood" &&
                                                          tweaks[2].strength.hardness == 1);
    check("yield.names-the-registry-edit", notes.size() == 2 && notes[0].find("harder") != std::string::npos && notes[0].find("materials[game:building_0000001b].hardness") != std::string::npos &&
                                               notes[0].find("rocks") != std::string::npos,
          notes.empty() ? "" : notes[0]);
    // a write of the building registry never reaches a terrain cell (and back): the cell decides the registry
    std::vector<Tweak> crossed{b};
    const auto wrong = [](const RegistryWrite& r) { return r.registry == "materials" ? 2 : -1; };
    std::vector<RegistryWrite> one{w.empty() ? RegistryWrite{"materials", "game:building_0000001b", "hardness", "rocks"} : w[0]};
    one[0].field = "health";
    check("yield.a-building-write-is-not-a-terrain-cells", yield_to_registry(&crossed, one, wrong, &notes) == 0 && crossed.size() == 1);
    // review of G11: a tweak's surface (its look, which kiln.surfaces reads through tweak_at on a client) is no strength field: a
    // surface-only tweak of a material the registry never names, and one whose every strength field the registry has, stay with
    // their surface (old mods keep their looks)
    Tweak d;  // a look only
    d.mod = "old", d.block = "look", d.material = "WoodRough", d.cell = 143;
    d.definition = R"({"material":"WoodRough","surface":{"albedo":"wood.png"}})";
    Tweak e;  // the registry's hardness and a look
    e.mod = "old", e.block = "harder-look", e.material = "StoneRough", e.cell = 155;
    e.strength.hardness = 5;
    e.definition = R"({"material":"StoneRough","strength":{"hardness":"Hard"},"surface":{"albedo":"stone.png"}})";
    std::vector<Tweak> looks{d, e};
    std::vector<std::string> look_notes;
    const size_t left = yield_to_registry(&looks, w, cell_of, &look_notes);
    check("yield.a-tweaks-surface-stays",
          left == 1 && looks.size() == 2 && looks[0].block == "look" && looks[1].block == "harder-look" && !looks[1].strength.any() &&
              looks[1].definition.find("surface") != std::string::npos,
          std::to_string(left) + " left out, " + std::to_string(looks.size()) + " tweak(s) kept");
    // the merge then writes only what is left: the registry's bytes stay
    const Layouts L = layouts();
    Bytes reg = registry({143, 155}, -1);
    RegistryInfo info;
    read_registry(reg, L, &info, &why);
    reg[info.building_at[155] + L.building.hardness] = 3;  // the registry's edit, written before this merge
    Bytes out;
    std::vector<RegistryChange> changes;
    check("yield.merge-keeps-the-registrys-value", merge_registry(reg, L, tweaks, {}, &out, &changes, &why) && out[info.building_at[155] + L.building.hardness] == 3 &&
                                                       rd<int32_t>(out, info.building_at[155] + L.building.health) == 900 && out[info.building_at[143] + L.building.hardness] == 1,
          why);
    // the id rule the registries share (regmap/common/materials.json, terrainMaterials.json), and back
    check("yield.kiln-ids", material_kiln_id(143) == "game:building_0000000f" && material_kiln_id(2) == "game:terrain_00000002" &&
                                material_kiln_id(255) == "game:building_0000007f" && material_kiln_id(0).empty() &&
                                material_cell("materials", "game:building_0000000f") == 143 && material_cell("terrainMaterials", "game:terrain_00000002") == 2 &&
                                material_cell("terrainMaterials", "game:building_0000000f") == -1 && material_cell("materials", "game:building_00000080") == -1 &&
                                material_cell("materials", "game:building_0000000F") == -1 && material_cell("items", "game:building_0000000f") == -1);

    // G11b, decision 5: a relative edit (mul, add) of a mod built for the Gate stacks on the value beneath it, the tweak's, not
    // the game's; an older mod's registry edit keeps computing on the game's value (the tweak yields, as above), and so does a
    // Gate mod's absolute value or its "base": "game"
    why.clear();
    const auto g1 = registry_material_writes(R"({"fields": [
      {"registry": "materials", "id": "game:building_0000001b", "field": "health",
       "writers": [{"kind": "registry", "mod": "newdig", "generation": 1, "op": {"mul": 2}}, {"kind": "registry", "mod": "newdig2", "generation": 1, "op": {"add": 10}}],
       "winner": "newdig2"},
      {"registry": "materials", "id": "game:building_0000001b", "field": "blocksPerLoot",
       "writers": [{"kind": "registry", "mod": "olddig", "op": {"mul": 2}}, {"kind": "registry", "mod": "newdig", "generation": 1, "op": {"mul": 3}}],
       "winner": "newdig"},
      {"registry": "materials", "id": "game:building_0000000f", "field": "health",
       "writers": [{"kind": "registry", "mod": "newdig", "generation": 1, "op": 400}], "winner": "newdig"},
      {"registry": "terrainMaterials", "id": "game:terrain_00000002", "field": "health",
       "writers": [{"kind": "registry", "mod": "newdig", "generation": 1, "op": {"mul": 2, "base": "game"}}], "winner": "newdig"},
      {"registry": "terrainMaterials", "id": "game:terrain_00000003", "field": "health",
       "writers": [{"kind": "registry", "mod": "newdig", "generation": 1, "op": {"mul": 1000000}}], "winner": "newdig"}]})", &why);
    check("stack.reads-the-gate-rows", g1.size() == 5 && g1[0].stacks.size() == 2 && g1[1].stacks.empty() && g1[2].stacks.empty() && g1[3].stacks.empty(),
          std::to_string(g1.size()) + " " + why);
    Tweak s1;  // health 500 and 4 items per blocks on the stone, a look of the wood, health 9 on two terrains
    s1.mod = "old", s1.block = "sturdy", s1.material = "StoneRough", s1.cell = 155;
    s1.strength.health = 500, s1.strength.items_per_blocks = 4;
    Tweak s2;
    s2.mod = "old", s2.block = "wood", s2.material = "WoodRough", s2.cell = 143;
    s2.strength.health = 600;
    Tweak s3;
    s3.mod = "old", s3.block = "soil", s3.material = "TerrainStone", s3.cell = 2;
    s3.strength.health = 9;
    Tweak s4 = s3;
    s4.block = "loam", s4.cell = 3;
    std::vector<Tweak> st{s1, s2, s3, s4};
    std::vector<std::string> st_notes;
    yield_to_registry(&st, g1, cell_of, &st_notes);
    check("stack.a-gate-mul-and-add-on-the-tweaks-value", st[0].strength.health && *st[0].strength.health == 1010,
          st[0].strength.health ? std::to_string(*st[0].strength.health) : "left out");
    check("stack.an-older-mods-edit-keeps-the-game-value", !st[0].strength.items_per_blocks, "blocksPerLoot: an older mod's x2 below the Gate row");
    check("stack.a-gate-set-is-no-stack", !st[1].strength.health && !st[2].strength.health, "an absolute value and a game base: the tweak yields");
    check("stack.out-of-range-yields", !st[3].strength.health, "9 x 1000000 is past the field's range: the registry's value stays");
    check("stack.names-it", std::any_of(st_notes.begin(), st_notes.end(), [](const std::string& n) {
              return n.find("sturdy") != std::string::npos && n.find("health") != std::string::npos && n.find("stacks on") != std::string::npos;
          }), st_notes.empty() ? "" : st_notes[0]);

    // review-gate-g11b: registry.json's result for a stacked field is computed on the game's value (kiln.content writes it before this
    // merge stacks), so the tweak keeps what the registries decided for each field, for status.json: the value in effect when stacked
    const auto decided = [](const Tweak& t, const char* field) -> const RegistryDecision* {
        for (const RegistryDecision& d : t.registry)
            if (d.field == field) return &d;
        return nullptr;
    };
    const RegistryDecision* hp = decided(st[0], "health");
    const RegistryDecision* bpl = decided(st[0], "blocksPerLoot");
    check("stack.status-has-the-value-in-effect", hp && hp->stacked && hp->value == 1010 && hp->by.find("newdig2") != std::string::npos &&
                                                      bpl && !bpl->stacked && st[0].registry.size() == 2 && st[1].registry.size() == 1 && !st[1].registry[0].stacked,
          hp ? hp->by : "no health decision");

    // review-gate-g11b: a field row whose earlier writers the report left out ("writersLeftOut": more than 64 on the field) cannot
    // say every registry row is a Gate mod's relative op (an older mod's edit among the cut ones keeps the game's value as its base),
    // so it does not stack: the tweak yields, the registry's value stands, as before the Gate
    why.clear();
    const auto partial = registry_material_writes(R"({"fields": [
      {"registry": "materials", "id": "game:building_0000001b", "field": "health", "writersLeftOut": 3,
       "writers": [{"kind": "registry", "mod": "newdig", "generation": 1, "op": {"mul": 2}}], "winner": "newdig"}]})", &why);
    check("stack.a-cut-chain-does-not-stack", partial.size() == 1 && partial[0].stacks.empty(), std::to_string(partial.size()) + " " + why);
}

void crafting_props_test() {
    const CraftingPropLayout C = craft_layout();
    std::string why;

    // read from a data file: the "provides" of a prop block, the block's name is what players read, "was" keeps the id through a rename
    ModFile mf;
    mf.mod = "cp-mod", mf.file = "cp-mod: blocks/a.json", mf.clients = "mod";
    ojson doc = ojson::object();
    doc["stations"] = ojson::object();
    doc["stations"]["cold-forge"] = {{"name", "Cold Forge"}, {"provides", true}};
    doc["stations"]["plain-bench"] = {{"name", "Plain Bench"}};
    doc["props"] = ojson::object();
    doc["props"]["lamp"] = {{"name", "Lamp"}, {"provides", true}, {"was", "old-lamp"}};
    doc["containers"] = ojson::object();
    doc["containers"]["off"] = {{"name", "Off"}, {"provides", false}};
    read_crafting_props(doc, &mf);
    check("craft.read-provides", mf.errors.empty() && mf.craft_props.size() == 2, std::to_string(mf.craft_props.size()) + " " + (mf.errors.empty() ? "" : mf.errors[0]));
    const CraftingProp* forge = nullptr;
    const CraftingProp* lamp = nullptr;
    for (const CraftingProp& p : mf.craft_props) (p.block == "cold-forge" ? forge : lamp) = &p;
    check("craft.guid-follows-the-block", forge && forge->guid == derive_guid("cp-mod", "craftingprop", "cold-forge") && forge->name == "Cold Forge");
    check("craft.was-keeps-the-id", lamp && lamp->guid == derive_guid("cp-mod", "craftingprop", "old-lamp") && lamp->item == derive_guid("cp-mod", "item", "old-lamp"));
    check("craft.id-is-the-guids-fnv", forge && forge->prop_id == item_id_of(forge->guid) && forge->item_id == item_id_of(derive_guid("cp-mod", "item", "cold-forge")));
    check("craft.name-is-the-items-tag", forge && forge->name_tag == name_tag_of_item(forge->item) && forge->name_tag != name_tag_of_item(lamp->item));

    // a mod that says clients none or kiln can't have one: each game merges its table from the mod's files
    ModFile kiln;
    kiln.mod = "cp-kiln", kiln.file = "cp-kiln: blocks/a.json", kiln.clients = "kiln";
    read_crafting_props(doc, &kiln);
    check("craft.needs-clients-mod", kiln.craft_props.empty() && kiln.errors.size() == 2 && kiln.errors[0].find("clients") != std::string::npos &&
                                         std::any_of(kiln.errors.begin(), kiln.errors.end(), [](const std::string& e) { return e.find("block station cold-forge") != std::string::npos; }),
          kiln.errors.empty() ? "" : kiln.errors[0]);

    // wrong values are refused by block and field
    for (const auto& [name, body, word] : std::vector<std::tuple<std::string, ojson, std::string>>{
             {"no-name", {{"provides", true}}, "name"}, {"not-a-bool", {{"name", "x"}, {"provides", "yes"}}, "provides"}}) {
        ModFile bad;
        bad.mod = "cp-bad", bad.file = "f", bad.clients = "mod";
        read_crafting_props(craft_doc("props", name, body), &bad);
        check(("craft.refuses-" + name).c_str(), bad.craft_props.empty() && bad.errors.size() == 1 && bad.errors[0].find("block prop " + name) != std::string::npos && bad.errors[0].find(word) != std::string::npos,
              bad.errors.empty() ? "" : bad.errors[0]);
    }

    // from code: {"craftingProps": {"<block>": {key, item, name}}}
    const Guid item = derive_guid("cp-code", "item", "kept");
    ModFile code;
    code.mod = "cp-code", code.file = "code", code.clients = "mod";
    read_crafting_props(craft_doc("craftingProps", "anvil", {{"key", "kept"}, {"item", item.text()}, {"name", "Anvil"}}), &code);
    check("craft.read-from-code", code.errors.empty() && code.craft_props.size() == 1 && code.craft_props[0].guid == derive_guid("cp-code", "craftingprop", "kept") && code.craft_props[0].item == item,
          code.errors.empty() ? "" : code.errors[0]);
    ModFile code_bad;
    code_bad.mod = "cp-code", code_bad.file = "code", code_bad.clients = "mod";
    read_crafting_props(craft_doc("craftingProps", "anvil", {{"item", "nope"}, {"name", "Anvil"}, {"colour", 1}}), &code_bad);
    check("craft.code-refuses", code_bad.craft_props.empty() && code_bad.errors.size() == 2, std::to_string(code_bad.errors.size()));

    // the game's table: 51 places used, the first free place is 51
    Bytes game = craft_registry(51);
    uint64_t used = 0;
    std::set<uint32_t> ids;
    check("craft.table-reads", read_crafting_prop_table(game, C, &used, &ids, &why) && used == (uint64_t{1} << 51) - 1 && ids.size() == 51 && ids.count(0x40), why);
    Bytes broken = game;
    broken[32 + 20] = 64;
    check("craft.table-refuses-a-place-past-the-mask", !read_crafting_prop_table(broken, C, &used, &ids, &why) && why.find("place 64") != std::string::npos, why);
    check("craft.table-refuses-a-wrong-layout", !read_crafting_prop_table(Bytes(8, 0), C, &used, &ids, &why));

    // places: the next free ones, in the order of the GUIDs, whatever order the mods came in
    check("craft.table-reads-again", read_crafting_prop_table(game, C, &used, &ids, &why) && used == (uint64_t{1} << 51) - 1, why);
    std::vector<CraftingProp> props = mf.craft_props;
    props.insert(props.end(), code.craft_props.begin(), code.craft_props.end());
    std::vector<CraftingProp> reversed(props.rbegin(), props.rend());
    std::vector<std::string> refused;
    allocate_crafting_props(&props, used, &refused);
    allocate_crafting_props(&reversed, used, &refused);
    bool same = props.size() == 3 && reversed.size() == 3;
    for (size_t i = 0; same && i < 3; ++i) same = props[i].guid == reversed[i].guid && props[i].index == 51 + static_cast<int>(i) && (i == 0 || props[i - 1].guid.text() < props[i].guid.text());
    check("craft.places-follow-the-guids", same && refused.empty());

    // 13 fit; the 14th is refused by name
    std::vector<CraftingProp> many;
    for (int i = 0; i < 14; ++i) {
        CraftingProp p;
        p.mod = "cp-many", p.block = "p" + std::to_string(i), p.guid = derive_guid("cp-many", "craftingprop", p.block);
        many.push_back(p);
    }
    refused.clear();
    allocate_crafting_props(&many, used, &refused);
    check("craft.room-is-13", many.size() == 13 && refused.size() == 1 && refused[0].find("room for 13 new crafting props") != std::string::npos && many.back().index == 63, refused.empty() ? "" : refused[0]);

    // the table with them appended: the game's entries untouched, the new ones where the layout says
    Bytes merged;
    check("craft.merge-none-is-identical", merge_crafting_props(game, C, {}, &merged, &why) && merged == game, why);
    check("craft.merge", merge_crafting_props(game, C, props, &merged, &why), why);
    ArrayView v;
    check("craft.merge-reads-back", array_at(merged, C.array, C.stride, &v) && v.count == 54, std::to_string(v.count));
    bool first_same = true;
    for (uint32_t i = 0; i < 51; ++i) first_same = first_same && std::memcmp(v.base + size_t{i} * 48, game.data() + 32 + size_t{i} * 48, 48) == 0;
    check("craft.merge-keeps-the-games-entries", first_same);
    bool written = true;
    for (size_t i = 0; i < props.size(); ++i) {
        const uint8_t* e = v.base + (51 + i) * 48;
        written = written && std::memcmp(e + C.guid, props[i].guid.b.data(), 16) == 0 && rd<uint32_t>(merged, e + C.id - merged.data()) == props[i].prop_id && e[C.index] == 51 + i &&
                  rd<uint32_t>(merged, e + C.name - merged.data()) == props[i].name_tag && rd<uint32_t>(merged, e + C.item - merged.data()) == props[i].item_id &&
                  std::memcmp(e + C.item_ref, props[i].item.b.data(), 16) == 0;
    }
    check("craft.merge-writes-each-field", written);
    check("craft.merge-leaves-the-rest-of-the-resource", merged.size() > game.size() && std::equal(game.begin(), game.begin() + 16, merged.begin()) &&
                                                             std::equal(game.begin() + 24, game.end(), merged.begin() + 24));
    uint64_t used2 = 0;
    std::set<uint32_t> ids2;
    check("craft.merged-table-reads", read_crafting_prop_table(merged, C, &used2, &ids2, &why) && used2 == (uint64_t{1} << 54) - 1 && ids2.size() == 54, why);
    check("craft.merge-refuses-a-wrong-layout", !merge_crafting_props(Bytes(8, 0), C, props, &merged, &why) && why.find("doesn't read") != std::string::npos, why);

    // the handshake hash: unchanged without props; with them it follows the places and GUIDs
    check("craft.hash-unchanged-without-props", handshake_hash({}, {}) == kEmptyHash);
    const std::string h1 = handshake_hash({}, props);
    std::vector<CraftingProp> moved = props;
    moved[0].index += 1;
    std::vector<CraftingProp> other = props;
    other[1].guid = derive_guid("cp-other", "craftingprop", "x");
    check("craft.hash-follows-places-and-guids", h1 != kEmptyHash && h1 == handshake_hash({}, props) && h1 != handshake_hash({}, moved) && h1 != handshake_hash({}, other));

    // the game's own WorkshopRegistryResource, when given (KILN_WORKSHOP_RES=<file>, local data never in the repo): 51 props on places 0..50, ids the GUIDs' FNV-1a, and a merge reads back
    if (const char* path = std::getenv("KILN_WORKSHOP_RES")) {
        std::ifstream f(path, std::ios::binary);
        const Bytes real((std::istreambuf_iterator<char>(f)), {});
        uint64_t u = 0;
        std::set<uint32_t> gids;
        std::string w;
        check("game.craft-table-reads", read_crafting_prop_table(real, C, &u, &gids, &w) && u == (uint64_t{1} << 51) - 1 && gids.size() == 51, w);
        ArrayView rv;
        bool ids_ok = array_at(real, C.array, C.stride, &rv) && rv.count == 51;
        for (uint32_t i = 0; ids_ok && i < rv.count; ++i) ids_ok = fnv1a(rv.base + size_t{i} * C.stride + C.guid, 16) == rd<uint32_t>(real, rv.base + size_t{i} * C.stride + C.id - real.data());
        check("game.craft-ids-are-the-guids-fnv", ids_ok);
        Bytes same, grown;
        check("game.craft-merge-none-identical", merge_crafting_props(real, C, {}, &same, &w) && same == real, w);
        std::vector<CraftingProp> two = {props[0], props[1]};
        two[0].index = 51, two[1].index = 52;
        check("game.craft-merge-reads-back", merge_crafting_props(real, C, two, &grown, &w) && read_crafting_prop_table(grown, C, &u, &gids, &w) && u == (uint64_t{1} << 53) - 1 && gids.size() == 53 && gids.count(two[1].prop_id), w);
    }
}

// Custom rows preserve the original payload and rebase both self-relative fields.
void custom_pools_test() {
    Layouts L = layouts();
    L.pool_id = 4; L.pool_slot = 0;
    Bytes game = pool_registry({{kWallPool, 61}, {kRoofPool, 14}, {"TerrainMaterials", 56}, {"OvergrowthMaterials", 5}});
    for (size_t i = 0; i < 4; ++i) {
        wr<uint32_t>(game, 8 + i * 24, 100 + i);
        wr<uint32_t>(game, 12 + i * 24, 200 + i);
    }
    MaterialPool a{derive_guid("test", "materialpool", "a"), "test:a", false, {10, 11, 12, 13}};
    MaterialPool b{derive_guid("test", "materialpool", "b"), "test:b", true, {13, 14}};
    Bytes out, reverse; std::string why;
    check("custom.empty-identical", merge_pools(game, L, {}, {}, &out, &why) && out == game, why);
    check("custom.two-rows", merge_pools(game, L, {}, {a,b}, &out, &why) && pool_size(out, "test:a") == 4 && pool_size(out, "test:b") == 2, why);
    check("custom.canonical-guid-order", merge_pools(game, L, {}, {b,a}, &reverse, &why) && out == reverse, why);
    check("custom.original-payload-unchanged", out.size() > game.size() && std::equal(game.begin()+8, game.end(), out.begin()+8));
    ArrayView rows; bool valid = array_at(out, 0, 24, &rows) && rows.count == 6;
    bool preserved = valid, appended = valid;
    if (valid) {
        for (size_t i = 0; i < 4; ++i) {
            size_t rec = size_t(rows.base-out.data()) + i*24;
            ArrayView items;
            preserved &= array_at(out, uint32_t(rec+8), 4, &items) && items.count == (i==0?61:i==1?14:i==2?56:5);
            preserved &= rd<uint32_t>(out, rec) == 100+i && rd<uint32_t>(out, rec+4) == 200+i;
            preserved &= items.count && rd<uint32_t>(out, size_t(items.base-out.data())) == 0x1000u*(i+1);
        }
        std::vector<MaterialPool> sorted{a,b};
        std::sort(sorted.begin(), sorted.end(), [](const auto& x,const auto& y){ return x.guid.text()<y.guid.text(); });
        for (size_t i=0;i<2;++i) {
            const auto& p=sorted[i]; size_t rec=size_t(rows.base-out.data())+(4+i)*24; ArrayView items;
            appended &= rd<uint32_t>(out,rec)==(p.roof?101u:100u) && rd<uint32_t>(out,rec+4)==item_id_of(p.guid);
            appended &= array_at(out,uint32_t(rec+8),4,&items) && items.count==p.items.size();
            if (items.count==p.items.size()) appended &= std::memcmp(items.base,p.items.data(),p.items.size()*4)==0;
        }
    }
    check("custom.vanilla-references-rebased", preserved);
    check("custom.slot-id-member-order", appended);
    auto extra=material("test","vanilla");
    auto placed_extra=allocate({extra},{},{213},{}).placed;
    check("custom.rebases-updated-vanilla-list",merge_pools(game,L,placed_extra,{a},&out,&why) && pool_size(out,kWallPool)==62,why);
    ArrayView updated_rows, updated_items;
    bool updated=array_at(out,0,24,&updated_rows) && updated_rows.count==5;
    if(updated) updated=array_at(out,uint32_t(updated_rows.base-out.data()+8),4,&updated_items) && updated_items.count==62;
    if(updated) updated=rd<uint32_t>(out,size_t(updated_items.base-out.data())+61*4)==extra.item_id;
    check("custom.updated-vanilla-item-survives-rebase",updated);
    a.items.clear(); for(uint32_t i=1;i<=64;++i) a.items.push_back(i);
    check("custom.accept-64", merge_pools(game,L,{}, {a}, &out,&why) && pool_size(out,"test:a")==64,why);
    a.items.push_back(65); out={99};
    check("custom.refuse-65-atomic", !merge_pools(game,L,{}, {a}, &out,&why) && out==Bytes{99},why);
    a.items={1,1};
    check("custom.refuse-duplicate-item", !merge_pools(game,L,{}, {a}, &out,&why),why);
    a.items={0};
    check("custom.refuse-null-item", !merge_pools(game,L,{}, {a}, &out,&why),why);
    a.items={};
    check("custom.refuse-empty", !merge_pools(game,L,{}, {a}, &out,&why),why);
    a.items={1}; b.guid=a.guid;
    check("custom.refuse-id-collision", !merge_pools(game,L,{}, {a,b}, &out,&why),why);
    wr<uint32_t>(game,12,item_id_of(a.guid));
    check("custom.refuse-foreign-id", !merge_pools(game,L,{}, {a}, &out,&why),why);
    wr<uint32_t>(game,12,200); a.guid={};
    check("custom.refuse-null-guid", !merge_pools(game,L,{}, {a}, &out,&why),why);
    a.guid=derive_guid("test","materialpool","a");
    Layouts missing=L; missing.pool_id=UINT32_MAX;
    check("custom.refuse-missing-layout", !merge_pools(game,missing,{}, {a}, &out,&why),why);
    Bytes malformed=game; wr<uint32_t>(malformed,20,65);
    check("custom.refuse-existing-65", !merge_pools(malformed,L,{}, {a}, &out,&why),why);
    malformed=game; wr<int32_t>(malformed,24,INT32_MAX);
    check("custom.refuse-broken-name", !merge_pools(malformed,L,{}, {a}, &out,&why),why);
    std::vector<Material> live; for(int i=0;i<4;++i) live.push_back(material("test", "m"+std::to_string(i)));
    std::set<Guid> grouped; for(const auto& m:live) grouped.insert(m.guid);
    std::vector<Material> held; std::vector<std::string> refused;
    fit_pools(&live,{{kWallPool,61}}, {}, &held,&refused,grouped);
    check("custom.grouped-materials-skip-default-fit",live.size()==4 && refused.empty());
    auto placed=allocate(live,{}, {213,214,215,216},{}).placed;
    check("custom.grouped-materials-skip-default-writer",merge_pools(game,L,placed,{},&out,&why,grouped) && out==game,why);
}

void pool_admission_test() {
    ModFile mf; mf.mod="pools"; mf.clients="mod";
    auto doc=parse_relaxed(R"({"buildingMaterialPools":{"walls":{"name":"Walls","materials":[{"material":"ice"},{"gameMaterial":"WoodRough"}]}},"blueprints":{"shape":{"name":"Shape","cells":[["#"]],"materialPool":"walls"}}})");
    read_blocks(doc,&mf);
    check("pool-admission.read",mf.errors.empty() && mf.pools.size()==1 && mf.shapes.size()==1);
    auto ice=material("pools","ice");
    std::map<std::string,PoolGameMaterial> game{{"WoodRough",{900,false}}};
    auto r=resolve_pools(mf.pools,{ice},game);
    check("pool-admission.resolve",r.pools.size()==1 && r.pools[0].items==std::vector<uint32_t>{ice.item_id,900} && r.grouped.count(ice.guid));
    check("pool-admission.late-vanilla-room-excludes-grouped",pool_of(ice,r.grouped).empty() && pool_of(material("another","new"),r.grouped)==kWallPool);
    std::vector<std::string> errors; auto shapes=mf.shapes;
    bind_shape_pools(&shapes,mf.pools,r.pools,&errors);
    check("pool-admission.bind",shapes.size()==1 && shapes[0].pool==mf.pools[0].guid && errors.empty());
    auto bad=mf.pools; bad[0].entries.push_back({"ice",""});
    r=resolve_pools(bad,{ice},game);
    check("pool-admission.duplicate-refused-groups-nothing",r.pools.empty() && !r.grouped.count(ice.guid) && !r.errors.empty());
    shapes=mf.shapes; bind_shape_pools(&shapes,bad,r.pools,&errors);
    check("pool-admission.dependent-shape-refused",shapes.empty());
    bad=mf.pools; bad[0].roof=true; r=resolve_pools(bad,{ice},game);
    check("pool-admission.roof-refused",r.pools.empty() && !r.errors.empty());
    bad=mf.pools; bad[0].entries={{"other:ice",""}};
    auto foreign=ice; foreign.mod="other";
    r=resolve_pools(bad,{foreign},game);
    check("pool-admission.dependency-required",r.pools.empty());
    bad[0].dependencies.insert("other"); r=resolve_pools(bad,{foreign},game);
    check("pool-admission.dependency-enabled",r.pools.size()==1 && r.grouped.count(foreign.guid));
    r=resolve_pools(bad,{},game);
    check("pool-admission.absent-mod-refused",r.pools.empty());
    bad=mf.pools; bad[0].entries={{"","Unknown"}}; r=resolve_pools(bad,{ice},game);
    check("pool-admission.unknown-game-refused",r.pools.empty());
    bad[0].entries={{"","WoodRough"}}; r=resolve_pools(bad,{ice},{{"WoodRough",{0,false}}});
    check("pool-admission.missing-item-refused",r.pools.empty());
    ModFile invalid; invalid.mod="pools"; invalid.clients="mod";
    read_blocks(parse_relaxed(R"({"buildingMaterialPools":{"bad":{"name":"Bad","materials":[{"material":"ice","gameMaterial":"WoodRough"}]}}})"),&invalid);
    r=resolve_pools(invalid.pools,{ice},game);
    check("pool-admission.invalid-entry-groups-nothing",!invalid.errors.empty() && r.pools.empty() && !r.grouped.count(ice.guid));
}

// A pool's "gameMaterial" is the block item the build menu lists for that material, not its registry config's
// materialItem: that field is the material's loot (Rough Wood's is Wood Logs, Rough Stone's the Stone terrain item),
// which several materials share. On the 26430253 server the old catalog put Wood Logs and the Stone terrain item in
// the lab's pools and refused the 64-entry pool for a duplicate. Every building config of this registry has the same
// materialItem, as the game's sharing ones do.
void pool_game_catalog_test() {
    const Layouts L = layouts();
    Bytes reg = registry({129, 130, 131}, -1);
    RegistryInfo info;
    std::string why;
    check("pool-catalog.registry-reads", read_registry(reg, L, &info, &why) && info.building_at.size() == 3, why);
    reg[info.building_at.at(131) + L.building.roof] = 1;
    Guid loot;
    std::memcpy(loot.b.data(), reg.data() + info.building_at.at(129) + L.building.item, 16);
    const std::vector<GameBlockItem> items{{"Block_T1_Alpha_CRAFTING", 1001, 129}, {"Block_T2_Beta_REWARD", 1002, 130},
                                           {"Block_Roof_T1_Gamma", 1003, 131}, {"Material_T1_Logs", 1004, -1},
                                           {"Build_TerrainMaterial_T1_Stone", 1005, 2}};
    auto game = pool_game_materials(items, reg, info, L);
    const auto item = [&](const char* n) { return game.count(n) ? game[n].item : 0u; };
    check("pool-catalog.own-block-item", item("Alpha") == 1001 && item("Beta") == 1002 && item("RoofGamma") == 1003,
          std::to_string(item("Alpha")) + " " + std::to_string(item("Beta")) + " " + std::to_string(item("RoofGamma")));
    check("pool-catalog.not-the-loot-item", item("Alpha") != item_id_of(loot) && item("Beta") != item_id_of(loot));
    check("pool-catalog.roof-from-registry", game.count("RoofGamma") && game["RoofGamma"].roof && game.count("Alpha") && !game["Alpha"].roof);
    check("pool-catalog.only-building-materials", !game.count("TerrainStone") && !game.count("Logs") && game.size() == 3);
    ModFile mf;
    mf.mod = "catalog";
    mf.clients = "mod";
    read_blocks(parse_relaxed(R"({"buildingMaterialPools":{"two":{"name":"Two","materials":[{"gameMaterial":"Alpha"},{"gameMaterial":"Beta"}]}}})"), &mf);
    auto r = resolve_pools(mf.pools, {}, game);
    check("pool-catalog.sharing-loot-is-no-duplicate", r.pools.size() == 1 && r.pools[0].items == std::vector<uint32_t>{1001, 1002},
          r.errors.empty() ? "" : r.errors[0]);
    // a duplicate is the author's: the reason names both entries, not "malformed"
    ModFile dup;
    dup.mod = "catalog";
    dup.clients = "mod";
    read_blocks(parse_relaxed(R"({"buildingMaterialPools":{"dup":{"name":"Dup","materials":[{"gameMaterial":"Beta"},{"gameMaterial":"Alpha"},{"gameMaterial":"Alpha"}]}}})"), &dup);
    r = resolve_pools(dup.pools, {}, game);
    const std::string named = "materials[1] (gameMaterial Alpha) and materials[2] (gameMaterial Alpha) are the same building item 1001";
    check("pool-catalog.duplicate-names-both-entries", r.pools.empty() && r.arguments_invalid && r.argument_reason.find(named) != std::string::npos &&
                                                           r.errors.size() == 1 && r.errors[0].find(named) != std::string::npos,
          r.argument_reason);
    dup.pools[0].entries = {{"", "Alpha"}, {"", "RoofGamma"}};
    r = resolve_pools(dup.pools, {}, game);
    check("pool-catalog.roof-names-the-entry", r.pools.empty() && r.arguments_invalid &&
                                                   r.argument_reason.find("materials[1] (gameMaterial RoofGamma) is a roof material") != std::string::npos,
          r.argument_reason);
    auto twice = items;
    twice.push_back({"Block_T3_Alpha_REWARD", 1006, 129});
    game = pool_game_materials(twice, reg, info, L);
    dup.pools[0].entries = {{"", "Alpha"}};
    r = resolve_pools(dup.pools, {}, game);
    check("pool-catalog.two-block-items-of-one-name-refused", r.pools.empty() && !r.arguments_invalid && r.errors.size() == 1 &&
                                                                  r.errors[0].find("materials[0] (gameMaterial Alpha): the game has more than one block item for that material") != std::string::npos,
          r.errors.empty() ? "" : r.errors[0]);
}

// The lab's pending-inactive case (server 26430253): a disabled mod's pool envelope was named twice, a warning when the
// store was read and the same text again as an error when the merge logged its error list; and "left in place" twice.
void stored_refusal_once_test() {
    const std::string text = stored_refusal_text("pending/m/@pool-a.json", "unsafe: owning mod is not loaded in this profile; left in place");
    check("stored-refusal.left-in-place-once", text.find("left in place") == text.rfind("left in place"), text);
    check("stored-refusal.unsafe-prefix", stored_refusal_text("p", "invalid pending filename") == "stored definition p refused: unsafe: invalid pending filename (left in place)",
          stored_refusal_text("p", "invalid pending filename"));
    const std::vector<std::string> errors{"block buildingMaterialPool x (mod m): refused: unknown", text};
    const auto lines = merge_error_lines(errors, {text});
    check("stored-refusal.named-once", lines == std::vector<std::string>{errors[0]}, std::to_string(lines.size()) + " line(s)");
    check("stored-refusal.others-logged", merge_error_lines(errors, {}) == errors);
}


// ---- repair round after the independent read (dev.29) ----
// Item 3: a pool takes materials out of the game's lists only when it is accepted, and only its own mod's or a
// declared dependency's.
void pool_grouping_test() {
    ModFile mf; mf.mod="pools"; mf.clients="mod";
    read_blocks(parse_relaxed(R"({"buildingMaterialPools":{"walls":{"name":"Walls","materials":[{"material":"ice"},{"gameMaterial":"WoodRough"}]}}})"),&mf);
    auto ice=material("pools","ice"); std::map<std::string,PoolGameMaterial> game{{"WoodRough",{900,false}}};
    auto bad=mf.pools; bad[0].entries.push_back({"ice",""});
    auto r=resolve_pools(bad,{ice},game);
    check("pool-group.refused-pool-groups-nothing",r.pools.empty() && r.grouped.empty());
    auto foreign=material("other","ice"); bad=mf.pools; bad[0].entries={{"other:ice",""}};
    r=resolve_pools(bad,{foreign},game);
    check("pool-group.foreign-without-dependency-not-grouped",r.pools.empty() && !r.grouped.count(foreign.guid));
    bad[0].dependencies.insert("other"); r=resolve_pools(bad,{foreign},game);
    check("pool-group.dependency-accepted-groups",r.pools.size()==1 && r.grouped.count(foreign.guid));
    bad[0].roof=true; r=resolve_pools(bad,{foreign},game);
    check("pool-group.dependency-refused-groups-nothing",r.pools.empty() && r.grouped.empty());

    r=resolve_pools(mf.pools,{ice},game);
    refuse_custom_pools(&r,"unsupported reflected pool layout");
    check("pool-group.unsupported-layout-groups-nothing",r.pools.empty() && r.grouped.empty() && r.errors.size()==1);

    // Both mod members resolve, but the material namespace fits only one. Rejecting the pool must restore the
    // ordinary selector fitting before its members are served, including any member shared with a surviving pool.
    auto snow=material("pools","snow");
    bad=mf.pools;bad[0].entries={{"ice",""},{"snow",""}};
    r=resolve_pools(bad,{ice,snow},game);
    auto allocation=allocate({ice,snow},{},{213},{});
    check("pool-group.id-exhaustion-refuses-pool",retain_allocated_pools(&r,{ice,snow},allocation.placed,game) && r.pools.empty() && r.grouped.empty());
    std::vector<Material> fallback{ice,snow}, held;std::vector<std::string> refused;
    fit_pools(&fallback,{{kWallPool,63}},{},&held,&refused,r.grouped);
    check("pool-group.id-exhaustion-refits-defaults",fallback.size()==1 && refused.size()==1);
    auto shared=mf.pools[0];shared.block="shared";shared.guid=derive_guid("pools","materialpool","shared");shared.entries={{allocation.placed[0].m.block,""}};
    r=resolve_pools({bad[0],shared},{ice,snow},game);
    check("pool-group.id-exhaustion-keeps-shared-grouping",retain_allocated_pools(&r,{ice,snow},allocation.placed,game) && r.pools.size()==1 && r.grouped==std::set<Guid>{allocation.placed[0].m.guid});

    // A grouped material can outgrow the shared cell namespace on a later start. A live declaration that no longer
    // fits must still retain a world's cells, just as a selector-refused or absent material does.
    auto remembered=allocation.placed[0].m.guid==ice.guid?snow:ice;
    remembered.live=false;remembered.item=false;
    allocation=allocate({ice,snow},{},{213},{},{remembered});
    check("pool-group.id-exhaustion-preserves-world-material",allocation.placed.size()==1 && allocation.placed[0].m.guid==remembered.guid && !allocation.placed[0].m.live && !allocation.placed[0].m.item);
}

// Item 8: one cause, one sentence, the entry or reference named; every problem kept.
void pool_messages_test() {
    const auto has=[](const std::vector<std::string>& v,const std::string& text){return v.size()==1 && v[0].find(text)!=std::string::npos;};
    ModFile mf; mf.mod="msg"; mf.clients="mod";
    read_blocks(parse_relaxed(R"({"buildingMaterialPools":{"empty":{"name":"E","materials":[]}}})"),&mf);
    auto r=resolve_pools(mf.pools,{},{});
    check("pool-message.no-entries",has(r.errors,"refused: it has no entries; a pool lists 1 to 64 materials"),r.errors.empty()?"":r.errors[0]);
    ojson many=ojson::array();for(int i=0;i<65;++i)many.push_back({{"gameMaterial","WoodRough"}});
    mf=ModFile{};mf.mod="msg";mf.clients="mod";
    read_blocks(ojson{{"buildingMaterialPools",{{"big",{{"name","B"},{"materials",many}}}}}},&mf);
    r=resolve_pools(mf.pools,{},{{"WoodRough",{900,false}}});
    check("pool-message.65-entries",has(r.errors,"refused: it has 65 entries; a pool lists 1 to 64 materials"),r.errors.empty()?"":r.errors[0]);
    ojson six=ojson::array();for(int i=0;i<6;++i)six.push_back({{"gameMaterial","Nothing"+std::to_string(i)}});
    mf=ModFile{};mf.mod="msg";mf.clients="mod";
    read_blocks(ojson{{"buildingMaterialPools",{{"six",{{"name","S"},{"materials",six}}}}}},&mf);
    r=resolve_pools(mf.pools,{},{});
    size_t named=0;for(size_t at=0;!r.errors.empty() && (at=r.errors[0].find("materials[",at))!=std::string::npos;++at)++named;
    check("pool-message.every-problem-kept",named==6 && has(r.errors,"materials[5] (gameMaterial Nothing5): the game has no building material of that name"),r.errors.empty()?"":r.errors[0]);
    mf=ModFile{};mf.mod="msg";mf.clients="mod";
    read_blocks(parse_relaxed(R"({"buildingMaterialPools":{"own":{"name":"O","materials":[{"material":"nothere"},{"material":"dirt"},{"material":"gone"}]}}})"),&mf);
    auto dirt=material("msg","dirt");dirt.terrain=true;auto gone=material("msg","gone");gone.live=false;
    r=resolve_pools(mf.pools,{dirt,gone},{});
    check("pool-message.own-material-named",has(r.errors,"materials[0] (material nothere): it names no building material of this mod or of a declared dependency"),r.errors.empty()?"":r.errors[0]);
    check("pool-message.terrain-named",has(r.errors,"materials[1] (material dirt): it is a terrain material; a pool lists building materials"));
    check("pool-message.absent-named",has(r.errors,"materials[2] (material gone): the material is not live this session (its mod is absent, or the material was refused)"));
    // a blueprint's materialPool: four causes, four sentences, the reference named
    mf=ModFile{};mf.mod="msg";mf.clients="mod";
    read_blocks(parse_relaxed(R"({"buildingMaterialPools":{"walls":{"name":"W","materials":[{"gameMaterial":"WoodRough"}]}}})"),&mf);
    ModFile other;other.mod="other";other.clients="mod";
    read_blocks(parse_relaxed(R"({"buildingMaterialPools":{"walls":{"name":"W","materials":[{"gameMaterial":"WoodRough"}]}}})"),&other);
    std::vector<PoolDefinition> defs{mf.pools[0],other.pools[0]};
    const auto bind=[&](const std::string& ref,bool roof,const std::vector<MaterialPool>& served){
        Shape sh;sh.mod="msg";sh.block="s";sh.material_pool=ref;sh.roof=roof;std::vector<Shape> v{sh};std::vector<std::string> e;
        bind_shape_pools(&v,defs,served,&e);return e;
    };
    const std::vector<MaterialPool> served{{mf.pools[0].guid,"msg:walls",false,{900}},{other.pools[0].guid,"other:walls",false,{900}}};
    check("bind-message.unknown",has(bind("msg:nopool",false,served),"block blueprint s (mod msg): refused: its materialPool \"msg:nopool\" names no pool of this mod or of a declared dependency"));
    check("bind-message.not-a-dependency",has(bind("other:walls",false,served),"its materialPool \"other:walls\" belongs to mod other, which mod msg does not declare as a dependency"));
    check("bind-message.roof",has(bind("msg:walls",true,served),"its materialPool \"msg:walls\": the shape is a roof shape and the pool a wall pool; Roof must agree"));
    check("bind-message.refused-pool",has(bind("msg:walls",false,{}),"its materialPool \"msg:walls\" was refused (its own line says why)"));
}

// Item 7: budgets from the game's own bytes.
void budget_counts_test() {
    const auto b=material_budget_counts(0,80,3,1);
    check("budget.material-from-bytes",b.ready && b.capacity==128 && b.game==80 && b.kiln==3 && b.reserved==1);
    const auto t=material_budget_counts(1,117,0,0);
    check("budget.terrain-from-bytes",t.ready && t.capacity==127 && t.game==117);
    check("budget.material-overflow-not-ready",!material_budget_counts(0,127,3,0).ready);
    const auto p=pool_budget_counts(kWallPool,62,63);
    check("budget.pool-from-bytes",p.ready && p.capacity==64 && p.game==62 && p.kiln==1 && p.reserved==0);
    const auto n=pool_budget_counts("SomeNewPool",7,7);
    check("budget.new-game-pool",n.ready && n.game==7 && n.kiln==0 && n.reserved==0);
}

// Item 1 and 12: the automatic prune, the note for a mod that is not loaded, an owner's liveness.
void stored_files_test() {
    check("prune.pool-not-defined-again-goes",stored_file_goes("@pool-x","late",true,{}));
    check("prune.pool-defined-again-stays",!stored_file_goes("@pool-x","late",true,{"@pool/late"}));
    check("prune.another-block-kind-does-not-keep-pool",stored_file_goes("@pool-x","late",true,{"late"}));
    check("prune.kept-block-not-defined-goes",stored_file_goes("tough","tough",true,{}));
    check("prune.mod-not-loaded-keeps-every-file",!stored_file_goes("@pool-x","late",false,{}) && !stored_file_goes("tough","tough",false,{}));
    const auto kept=kept_file_text("pending/m/@pool-a.json");
    check("kept.not-unsafe",kept.find("unsafe")==std::string::npos && kept.find("kept: its mod is not loaded in this profile")!=std::string::npos,kept);
    PoolOwnerLease lease;lease.owner=7;lease.seen=true;lease.step=5;
    check("lease.missed-pre-with-live-owner-stays",!pool_lease_gone(lease,6,[]{return KilnResult(KILN_OK);}));
    check("lease.revoked-owner-gone",pool_lease_gone(lease,7,[]{return KilnResult(KILN_ERR_REVOKED);}));
    check("lease.pre-this-step-stays",!pool_lease_gone(lease,5,[]{return KilnResult(KILN_ERR_REVOKED);}));
}

void pool_reflection_test() {
    for (bool client:{false,true}) {
        Bytes image(16384,0); image[0]='M';image[1]='Z';wr<uint32_t>(image,0x3c,0x100);
        wr<uint16_t>(image,0x106,1);wr<uint16_t>(image,0x114,0);
        std::memcpy(image.data()+0x118,".rdata",6);wr<uint32_t>(image,0x120,12000);wr<uint32_t>(image,0x124,0x400);
        size_t strings=0x2000,fields=0x1000;
        auto text=[&](size_t at,const std::string& value) {wr<uint64_t>(image,at,reinterpret_cast<uint64_t>(image.data()+strings));wr<uint64_t>(image,at+8,value.size());std::memcpy(image.data()+strings,value.data(),value.size());strings+=value.size()+1;};
        auto record=[&](size_t at,const std::string& name,uint32_t size,std::vector<std::tuple<std::string,uint32_t,size_t>> fs) {
            text(at+0x20,name);wr<uint32_t>(image,at+0x40,size);wr<uint32_t>(image,at+0x50,fnv1a(name.data(),name.size()));
            wr<uint32_t>(image,at+0x48,fs.size());wr<uint64_t>(image,at+0x58,reinterpret_cast<uint64_t>(image.data()+fields));
            for(auto [key,offset,type]:fs) {text(fields,key);wr<uint64_t>(image,fields+0x18,offset);if(type)wr<uint64_t>(image,fields+0x10,reinterpret_cast<uint64_t>(image.data()+type));fields+=0x30;}
        };
        record(0x800,"keen::VoxelBlueprintMaterialPool",24,{{"equipmentSlot",0,0},{"poolId",4,0},{"materials",8,0},{"debugName",16,0}});
        record(0x880,"keen::VoxelBlueprintMaterialPoolRegistryResource",8,{{"materialPools",0,0}});
        const uint32_t equipment=client?256:192,ref=client?120:88;
        record(0x900,"keen::ItemInfo",1536,{{"equipment",equipment,0x980}});
        record(0x980,"keen::Equipment",1024,{{"voxelBlueprintMaterialPool",ref,0xa00}});
        record(0xa00,"keen::PoolReference",16,{});
        Layouts layout;uint32_t item_ref=0;std::string why;
        check(client?"pool-reflection.client-own-offset":"pool-reflection.server-own-offset",read_pool_layout(image.data(),image.size(),"",&layout,&item_ref,&why) && item_ref==equipment+ref && layout.pool_id==4 && layout.pool_slot==0,why);
        check(client?"pool-reflection.client-missing-ref":"pool-reflection.server-missing-id",!read_pool_layout(image.data(),image.size(),client?"voxelBlueprintMaterialPool":"poolId",&layout,&item_ref,&why) && item_ref==UINT32_MAX && layout.pool_id==UINT32_MAX && why.find(client?"voxelBlueprintMaterialPool":"poolId")!=std::string::npos,why);
    }
}

void custom_pool_hash_test() {
    auto placed=allocate({material("m","c"),material("m","a"),material("m","b")},{},{213,214,215},{129,131}).placed;
    check("pool-hash.no-pool-fixed-golden",handshake_hash(placed,{}, {}, {})=="78445d0c05b1c25e");
    MaterialPool a{derive_guid("p","materialpool","a"),"p:a",false,{1,2,3}};
    MaterialPool b{derive_guid("p","materialpool","b"),"p:b",false,{3,4}};
    Shape sh;sh.item=derive_guid("p","item","shape");sh.pool=a.guid;
    auto hash=handshake_hash(placed,{}, {a,b}, {sh});
    check("pool-hash.extends-table",hash!="78445d0c05b1c25e");
    check("pool-hash.group-order-canonical",hash==handshake_hash(placed,{}, {b,a}, {sh}));
    auto reordered=a;std::swap(reordered.items[0],reordered.items[1]);
    check("pool-hash.member-order",hash!=handshake_hash(placed,{}, {reordered,b}, {sh}));
    auto bound=sh;bound.pool=b.guid;
    check("pool-hash.binding",hash!=handshake_hash(placed,{}, {a,b}, {bound}));
    check("pool-hash.added-group",hash!=handshake_hash(placed,{}, {a}, {sh}));
    auto id=a;id.guid=derive_guid("p","materialpool","other");
    check("pool-hash.guid-and-id",hash!=handshake_hash(placed,{}, {id,b}, {sh}));
}

void pool_registration_test() {
    auto digest=pool_sha256("abc");
    check("pool-receipt.sha256",pool_hex(digest.data(),digest.size())=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    ModFile mf;mf.mod="p";mf.clients="mod";
    read_blocks(parse_relaxed(R"({"buildingMaterialPools":{"walls":{"name":"Walls","materials":[{"gameMaterial":"WoodRough"},{"gameMaterial":"StoneRough"}]}}})"),&mf);
    auto def=mf.pools[0];PoolRegistrations ledger;int writes=0;
    auto persist=[&](const PoolReceipt&){++writes;return true;};
    auto preview=ledger.prepare(def,KILN_DEFINE_ALLOW_NEXT_START,false);
    check("pool-receipt.probe-no-mutation",ledger.receipts.empty() && ledger.revision==1 && writes==0);
    const auto served_preview=ledger.prepare(def,KILN_DEFINE_REQUIRE_REGISTERED,true);
    check("pool-receipt.probe-owner-race-size",pool_define_report_size(served_preview)>=ledger.prepare(def,KILN_DEFINE_REQUIRE_REGISTERED,true,KILN_DEFINE_OWNER_INACTIVE,"owner is no longer active").report().size());
    auto refused=ledger.commit(ledger.prepare(def,KILN_DEFINE_REQUIRE_REGISTERED,false),persist);
    check("pool-receipt.require-no-write",!refused.reply.ok && refused.reply.reason_code==KILN_DEFINE_REGISTRY_CLOSED && writes==0);
    auto pending=ledger.commit(preview,persist);
    check("pool-receipt.accepted-zero-slots",pending.reply.ok && pending.reply.disposition==KILN_DEFINITION_ACCEPTED_NEXT_START && pending.reply.slots_consumed==0 && writes==1);
    auto repeat=ledger.commit(ledger.prepare(def,KILN_DEFINE_ALLOW_NEXT_START,false),persist);
    check("pool-receipt.idempotent",repeat.id==pending.id && repeat.reply.snapshot_revision==pending.reply.snapshot_revision && writes==1);
    PoolDefinition replay;std::string why;
    check("pool-receipt.envelope-replay",pool_envelope(parse_relaxed(pending.envelope()),"p",&replay,&why) && replay.guid==def.guid && replay.definition==def.definition,why);
    auto torn=parse_relaxed(pending.envelope());torn["canonical"]["materials"][0]["gameMaterial"]="Changed";
    check("pool-receipt.torn-envelope-refused",!pool_envelope(torn,"p",&replay,&why),why);
    check("pool-receipt.owner-envelope-refused",!pool_envelope(parse_relaxed(pending.envelope()),"other",&replay,&why),why);
    const auto strict=ledger.commit(ledger.prepare(def,KILN_DEFINE_REQUIRE_REGISTERED,false),persist);
    check("pool-receipt.strict-preserves-pending",!strict.reply.ok && ledger.query(pending.id).reply.disposition==KILN_DEFINITION_ACCEPTED_NEXT_START && writes==1);
    auto next=def;next.definition+=" ";
    auto replaced=ledger.commit(ledger.prepare(next,KILN_DEFINE_ALLOW_NEXT_START,false),persist);
    check("pool-receipt.superseded",ledger.query(pending.id).reply.reason_code==KILN_DEFINE_SUPERSEDED && replaced.reply.ok && writes==2);
    ledger.remove_pending(next.guid);
    check("pool-receipt.pruned",ledger.query(replaced.id).reply.reason_code==KILN_DEFINE_REMOVED && ledger.query(replaced.id).reply.slots_consumed==0);
    auto retained=ledger.prepare(def,KILN_DEFINE_REQUIRE_REGISTERED,true,KILN_DEFINE_OWNER_INACTIVE,"owner inactive");
    check("pool-receipt.retained",retained.reply.disposition==KILN_DEFINITION_RETAINED && retained.reply.slots_consumed==2);
    auto registered=ledger.commit(ledger.prepare(def,KILN_DEFINE_REQUIRE_REGISTERED,true),persist);
    check("pool-receipt.served-slots",registered.reply.ok && registered.reply.slots_consumed==2 && registered.reply.disposition==KILN_DEFINITION_REGISTERED && writes==2);
    std::map<Guid,std::string> pruned{{def.guid,def.mod}};
    int restored_writes=0;const auto restore=[&](const PoolReceipt&){++restored_writes;return true;};
    check("pool-receipt.restore-failure-keeps-retry",!restore_pruned_pool(pruned,registered,[](const PoolReceipt&){return false;}) && pruned.count(def.guid));
    check("pool-receipt.restore-defined-again",restore_pruned_pool(pruned,registered,restore) && pruned.empty() && restored_writes==1);
    check("pool-receipt.restore-idempotent",restore_pruned_pool(pruned,registered,restore) && restored_writes==1);
    check("pool-receipt.query",ledger.query(registered.id).reply.snapshot_revision==registered.reply.snapshot_revision);
    ledger.owner_inactive(def.guid);
    check("pool-receipt.owner-retained",ledger.query(registered.id).reply.disposition==KILN_DEFINITION_RETAINED && ledger.query(registered.id).reply.slots_consumed==2 && ledger.query(registered.id).reply.reason_code==KILN_DEFINE_OWNER_INACTIVE);

    std::array<uint8_t,16> absent{};absent[0]=4;
    check("pool-receipt.unknown",ledger.query(absent).reply.reason_code==KILN_DEFINE_NOT_FOUND);
    auto changed=def;changed.definition+=" ";
    auto fail=ledger.commit(ledger.prepare(changed,KILN_DEFINE_ALLOW_NEXT_START,false),[](const PoolReceipt&){return false;});
    check("pool-receipt.storage-failure",!fail.reply.ok && fail.reply.reason_code==KILN_DEFINE_STORAGE_FAILURE && fail.reply.slots_consumed==0);
    auto capacity=ledger.commit(ledger.prepare(def,KILN_DEFINE_ALLOW_NEXT_START,false,KILN_DEFINE_CAPACITY_EXCEEDED,"full"),persist);
    check("pool-receipt.capacity-never-deferred",!capacity.reply.ok && capacity.reply.reason_code==KILN_DEFINE_CAPACITY_EXCEEDED && writes==2);
}

// Scaled game shapes (K11, ScaledShapeBlock): the section, the scaling of a shape's cells and its preview, the bounds and the refusals.
void scaled_shapes_test() {
    const Layouts L = layouts();
    // a blueprint-items table: a block item (1x1x1), the game's 4 m door wall (8x8x1, bits) and a terrain ramp (2x1x2, fill bytes)
    auto table_of = [&](const std::vector<ShapeEntry>& es) {
        Bytes t(8, 0);
        wr<int32_t>(t, 0, 8), wr<uint32_t>(t, 4, static_cast<uint32_t>(es.size()));
        t.resize(8 + es.size() * 28, 0);
        for (size_t i = 0; i < es.size(); ++i) {
            const size_t e = 8 + i * 28;
            while (t.size() % 4) t.push_back(0);
            const size_t at = t.size();
            t.insert(t.end(), es[i].data.begin(), es[i].data.end());
            wr<uint32_t>(t, e, es[i].item_id);
            wr<uint32_t>(t, e + 4, es[i].x), wr<uint32_t>(t, e + 8, es[i].y), wr<uint32_t>(t, e + 12, es[i].z);
            wr<int32_t>(t, e + 16, static_cast<int32_t>(int64_t(at) - int64_t(e + 16))), wr<uint32_t>(t, e + 20, static_cast<uint32_t>(es[i].data.size()));
            t[e + 24] = es[i].compressed ? 1 : 0;
        }
        return t;
    };
    const ShapeEntry block{0x100, 1, 1, 1, true, {0x01}};
    const ShapeEntry door{0xa0d02cc7, 8, 8, 1, true, {0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xff, 0xff, 0xff}};
    const ShapeEntry ramp{0x6e501ffd, 2, 1, 2, false, {0xff, 0x40, 0xbf, 0x00}};
    const Bytes table = table_of({block, door, ramp});
    std::string why;
    std::vector<ShapeEntry> found;
    check("scaled.reads-the-tables-shapes", read_shape_entries(table, L, {0x100}, &found, &why) && found.size() == 2 && found[0].item_id == door.item_id &&
                                                found[0].x == 8 && found[0].data == door.data && found[0].compressed && found[1].item_id == ramp.item_id && !found[1].compressed &&
                                                found[1].data == ramp.data, why);
    check("scaled.a-table-that-does-not-read", !read_shape_entries(Bytes(4, 0), L, {}, &found, &why) && !why.empty(), why);

    // cells: x2 of a 2x1x1 bit shape "#." is a 4x2x2 shape whose left half is full
    Bytes out;
    check("scaled.cells-x2", scale_cells(2, 1, 1, true, Bytes{0x01}, 2, &out) && out == Bytes{0x33, 0x33}, out.empty() ? "" : std::to_string(out[0]));
    // the door wall x2: 16x16x2, 2 * (2 * 44) * 2 cells... every cell of the original becomes 8
    check("scaled.door-x2-counts", scale_cells(8, 8, 1, true, door.data, 2, &out) && out.size() == 16 * 16 * 2 / 8, std::to_string(out.size()));
    size_t full = 0;
    for (uint8_t b : out) full += static_cast<size_t>(std::popcount(b));
    check("scaled.door-x2-cells", full == 44 * 8, std::to_string(full));
    // cell (x, y, z) of the result is cell (x/2, y/2, z/2): the door's opening (bottom rows, x 2..5) stays open, scaled
    auto bit = [&](uint32_t X, uint32_t Y, uint32_t x, uint32_t y, uint32_t z) { const uint32_t i = x + X * (y + Y * z); return (out[i / 8] >> (i % 8)) & 1; };
    check("scaled.door-x2-opening", bit(16, 16, 4, 0, 0) == 0 && bit(16, 16, 11, 9, 1) == 0 && bit(16, 16, 3, 0, 1) == 1 && bit(16, 16, 12, 15, 0) == 1 && bit(16, 16, 4, 10, 0) == 1);
    // fill bytes (terrain) scale the same way, each byte k^3 times
    check("scaled.fill-x2", scale_cells(2, 1, 2, false, ramp.data, 2, &out) && out.size() == 4 * 2 * 4 && out[0] == 0xff && out[1] == 0xff && out[2] == 0x40 &&
                                out[4 * 2 * 4 - 1] == 0x00 && out[4 * 2 * 2] == 0xbf,
          std::to_string(out.size()));
    check("scaled.cells-refuse-short-data", !scale_cells(8, 8, 1, true, Bytes{0xff}, 2, &out) && !scale_cells(2, 1, 2, false, Bytes{1, 2, 3}, 2, &out) &&
                                                !scale_cells(1, 1, 1, true, Bytes{1}, 0, &out));

    // the bounds: 2..4, 32 cells a side, a ghost of at most 4096 cells (Kiln's, not the game's)
    check("scaled.bounds-ok", scale_refusal(8, 8, 1, 4).empty() && scale_refusal(8, 8, 8, 2).empty() && scale_refusal(1, 1, 1, 2).empty());
    check("scaled.bounds-factor", scale_refusal(8, 8, 1, 1).find("2, 3 or 4") != std::string::npos && scale_refusal(8, 8, 1, 5).find("2, 3 or 4") != std::string::npos,
          scale_refusal(8, 8, 1, 5));
    check("scaled.bounds-side", scale_refusal(10, 8, 8, 4).find("40 cells") != std::string::npos, scale_refusal(10, 8, 8, 4));
    check("scaled.bounds-ghost", scale_refusal(9, 9, 8, 2).find("5184") != std::string::npos && scale_refusal(9, 9, 8, 2).find("4096") != std::string::npos,
          scale_refusal(9, 9, 8, 2));

    // ids: a Kiln id names a game item by its debug name in lower case
    check("scaled.game-item-key", game_item_key("game:Blueprint_Voxel_Block_Wall_Door_4m") == "blueprint_voxel_block_wall_door_4m" &&
                                      game_item_key("game:blueprint_voxel_block_wall_door_4m") == "blueprint_voxel_block_wall_door_4m" &&
                                      game_item_key("mymod:wall").empty() && game_item_key("Blueprint_Voxel_Block_Wall_Door_4m").empty() && game_item_key("game:").empty() &&
                                      game_item_key("game:Wall Door~0A1B2C3D") == "wall_door~0a1b2c3d");
    check("scaled.stable-name", stable_item_name("Blueprint_Voxel_Roof_Corner_Out_4m") == "blueprint_voxel_roof_corner_out_4m" && stable_item_name("A b+C.d-e") == "a_b_c.d-e");
    Guid g1, g2;
    Guid::parse("88da13e8-af1b-4c7b-b718-c39d7f0a0a36", &g1), Guid::parse("6b3ab8a5-b3e4-4b94-a99c-42022c2c5b95", &g2);
    check("scaled.game-item-id", game_item_id("Blueprint_Voxel_Roof_Corner_Out_4m", g1, false) == "game:blueprint_voxel_roof_corner_out_4m" &&
                                     game_item_id("Blueprint_Twin", g1, true) == "game:blueprint_twin~88da13e8");
    // a Kiln id finds its game shape; a name two items share needs its ~ suffix; an id that is no shape is refused with where to look
    const std::vector<GameShape> game_shapes = {{"game:blueprint_voxel_block_wall_door_4m", "Blueprint_Voxel_Block_Wall_Door_4m", g1, g2, door},
                                                {"game:blueprint_twin~88da13e8", "Blueprint_Twin", g1, Guid{}, ramp},
                                                {"game:blueprint_twin~6b3ab8a5", "Blueprint_Twin", g2, Guid{}, ramp}};
    const GameShape* hit = find_game_shape(game_shapes, "game:Blueprint_Voxel_Block_Wall_Door_4m", &why);
    check("scaled.find-game-shape", hit == &game_shapes[0] && find_game_shape(game_shapes, "game:blueprint_twin~6B3AB8A5", &why) == &game_shapes[2]);
    check("scaled.find-shared-name", !find_game_shape(game_shapes, "game:blueprint_twin", &why) &&
                                         why.find("game:blueprint_twin~88da13e8 or game:blueprint_twin~6b3ab8a5") != std::string::npos,
          why);
    check("scaled.find-no-shape", !find_game_shape(game_shapes, "game:wood_logs", &why) && why.find("WorldTables.GameShapes") != std::string::npos, why);

    // the section: "of" + "scale", every player needs the mod; the item follows the block's name (or was)
    ModFile mf;
    mf.mod = "big", mf.file = "blocks/s.json", mf.clients = "mod";
    read_blocks(parse_relaxed(R"({"scaledShapes": {
        "door-x2": {"of": "game:blueprint_voxel_block_wall_door_4m", "scale": 2, "name": "Big Door Wall"},
        "ramp-x3": {"of": "game:blueprint_terrain_whitebox_2x2_ramp_22", "scale": 3, "was": "old-ramp"},
        "bad-scale": {"of": "game:blueprint_voxel_block_wall_door_4m", "scale": 5},
        "bad-of": {"of": "mymod:wall", "scale": 2},
        "bad-field": {"of": "game:blueprint_voxel_block_wall_door_4m", "scale": 2, "cells": [["#"]]}}})"),
                &mf);
    const Shape* d2 = nullptr;
    const Shape* r3 = nullptr;
    for (const Shape& s : mf.shapes) (s.block == "door-x2" ? d2 : r3) = &s;
    check("scaled.section-reads", mf.shapes.size() == 2 && d2 && r3 && d2->scaled() && d2->scale == 2 && d2->scale_of == "game:blueprint_voxel_block_wall_door_4m" &&
                                      d2->item == derive_guid("big", "item", "door-x2") && r3->item == derive_guid("big", "item", "old-ramp") && d2->bits.empty(),
          std::to_string(mf.shapes.size()));
    auto has_error = [&](const ModFile& m, const std::string& a, const std::string& b) {
        return std::any_of(m.errors.begin(), m.errors.end(), [&](const std::string& e) { return e.find(a) != std::string::npos && e.find(b) != std::string::npos; });
    };
    check("scaled.section-refuses-a-factor", has_error(mf, "block scaledShape bad-scale", "2, 3 or 4"));
    check("scaled.section-refuses-a-mod-id", has_error(mf, "block scaledShape bad-of", "a game shape's Kiln id"));
    check("scaled.section-refuses-cells", has_error(mf, "block scaledShape bad-field", "cells"));
    ModFile kiln;
    kiln.mod = "k", kiln.file = "x", kiln.clients = "kiln";
    read_blocks(parse_relaxed(R"({"scaledShapes": {"w": {"of": "game:blueprint_voxel_block_wall_door_4m", "scale": 2}}})"), &kiln);
    check("scaled.needs-clients-mod", kiln.shapes.empty() && has_error(kiln, "block scaledShape w", "clients"));
    // the code form (Kiln.Blocks sends the item's GUID) has the same normal form
    ModFile code;
    code.mod = "big", code.file = "code", code.clients = "mod";
    read_blocks(parse_relaxed(R"({"scaledShapes": {"door-x2": {"item": ")" + derive_guid("big", "item", "door-x2").text() +
                              R"(", "of": "game:blueprint_voxel_block_wall_door_4m", "scale": 2}}})"),
                &code);
    check("scaled.code-form-same", code.shapes.size() == 1 && d2 && code.shapes[0].definition == d2->definition, code.errors.empty() ? "" : code.errors[0]);
    check("scaled.label", d2 && shape_label(*d2) == "block scaledShape door-x2 (mod big)");

    // resolved against the game's door wall and its model: 16x16x2 cells, the ghost the game's model at twice its size
    const ModelLayout M{24, 0, 12, 20};
    Shape door_shape;
    door_shape.bits = door.data, door_shape.x = 8, door_shape.y = 8, door_shape.z = 1;
    const Bytes game_model = voxel_model(door_shape, M);
    Shape s2 = d2 ? *d2 : Shape{};
    check("scaled.resolves", resolve_scaled(&s2, door, "Blueprint_Voxel_Block_Wall_Door_4m", &game_model, &M).empty() && s2.x == 16 && s2.y == 16 && s2.z == 2 &&
                                 s2.bits.size() == 64 && !s2.terrain_brush && s2.base_name == "Blueprint_Voxel_Block_Wall_Door_4m" && s2.base_item_id == door.item_id);
    Bytes direct;
    check("scaled.model-is-the-games-scaled", scale_model(game_model, M, 2, &direct, &why) && s2.model == direct && direct.size() == 24 + 16 * 16 * 2 &&
                                                  rd<uint32_t>(direct, 0) == 16 && rd<uint32_t>(direct, 8) == 2 && direct[20] == 0,
          why);
    // the scaled model is what the cells would draw: the same picture as the game's at twice the size
    check("scaled.model-matches-cells", s2.model == voxel_model(s2, M));
    Shape r = r3 ? *r3 : Shape{};
    check("scaled.terrain-resolves", resolve_scaled(&r, ramp, "Blueprint_Terrain_Whitebox_2x2_Ramp_22", nullptr, &M).empty() && r.terrain_brush && r.x == 6 && r.y == 3 &&
                                         r.z == 6 && r.bits.size() == 6 * 3 * 6 && r.model.empty());
    Shape too_big = d2 ? *d2 : Shape{};
    too_big.scale = 4;
    const ShapeEntry roof{0x408d7a6a, 9, 9, 8, true, Bytes((9 * 9 * 8 + 7) / 8, 0xff)};
    const std::string refusal = resolve_scaled(&too_big, roof, "Blueprint_Voxel_Roof_Straight_4m", nullptr, &M);
    check("scaled.refuses-past-the-bounds", refusal.find("36 cells") != std::string::npos && too_big.bits.empty(), refusal);
    // what a placement fills: the door wall's 44 cells, x2 352; the ramp's fill bytes over 255 (0xff + 0x40 + 0xbf: 2 cells)
    check("scaled.filled-cells", filled_cells(true, door.data) == 44 && filled_cells(true, s2.bits) == 352 && filled_cells(false, ramp.data) == 2,
          std::to_string(filled_cells(false, ramp.data)));
    check("scaled.model-refuses-a-wrong-model", !scale_model(Bytes(8, 0), M, 2, &direct, &why) && !why.empty(), why);
}

// The client's room for a shape's ghost (preview.h): the captures of client 27063612 (sigdb/symbols/client.d/shape-preview.json), what
// Kiln makes of them, and the captures it refuses.
void shape_preview_test() {
    preview::Layout l;
    l.data = 0x20, l.count = 0x28, l.capacity = 0x30, l.allocator = 0x40, l.inline_data = 0x48, l.inline_cap = 0x400, l.inline_bytes = 0x800;
    l.bits = 0x848, l.bits_capacity = 0x850, l.bits_allocator = 0x858, l.bits_inline = 0x860, l.bits_inline_cap = 0x400;
    l.rotate_allocator = 0x40, l.alloc_slot = 8, l.free_slot = 0x10, l.tag = 1;
    check("preview.layout-checks", preview::check(l).empty(), preview::check(l));
    check("preview.cell-bytes", l.cell_bytes() == 2);
    // the game's own room holds 1024 cells: nothing to give; past it (a 16 x 16 x 8 ghost) the whole 4096, as 16-bit cells and 64-bit words of bits
    check("preview.room-none-in-the-games-room", preview::room_for(l, 0).cells == 0 && preview::room_for(l, 1024).cells == 0);
    const preview::Room r = preview::room_for(l, 16 * 16 * 8);
    check("preview.room-past-it", r.cells == 4096 && r.data_bytes == 8192 && r.bits_bytes == 512, std::to_string(r.data_bytes));
    check("preview.room-none-past-4096", preview::room_for(l, 4097).cells == 0 && preview::room_for(l, uint64_t{1} << 40).cells == 0);
    // refused: a field that is no word, an array whose words aren't in a row, inline cells over the bitset, a bitset room of part words,
    // a game room already 4096, one allocator slot for both functions, a tag no low bit
    auto refused = [&](const char* name, auto edit, const char* says) {
        preview::Layout b = l;
        edit(b);
        const std::string why = preview::check(b);
        check(name, why.find(says) != std::string::npos, why);
    };
    refused("preview.refuses-odd-offset", [](preview::Layout& b) { b.capacity = 0x31; }, "not a word");
    refused("preview.refuses-split-array", [](preview::Layout& b) { b.allocator = 0x38; }, "not one small array");
    refused("preview.refuses-overlap", [](preview::Layout& b) { b.inline_bytes = 0x1000, b.inline_cap = 0x800; }, "overlap");
    refused("preview.refuses-part-cells", [](preview::Layout& b) { b.inline_bytes = 0x801; }, "whole cells");
    refused("preview.refuses-bitset", [](preview::Layout& b) { b.bits_inline_cap = 0x3f0; }, "whole words");
    refused("preview.refuses-big-room", [](preview::Layout& b) { b.inline_cap = 4096, b.inline_bytes = 8192, b.bits = 0x2048, b.bits_capacity = 0x2050, b.bits_allocator = 0x2058, b.bits_inline = 0x2060; },
            "already holds");
    refused("preview.refuses-one-slot", [](preview::Layout& b) { b.free_slot = 8; }, "two slots");
    refused("preview.refuses-tag", [](preview::Layout& b) { b.tag = 3; }, "low bit");
}

int main(int argc, char** argv) {
    // ids follow Kiln.Blocks' BlockIds.Derive (the same GUID on every machine)
    check("guid.derive", derive_guid("wt-mat-a", "material", "brick-a").text() == "0bc0dd61-53c2-5d22-926f-005393ba84b7", derive_guid("wt-mat-a", "material", "brick-a").text());
    Guid parsed;
    check("guid.round-trip", Guid::parse("0bc0dd61-53c2-5d22-926f-005393ba84b7", &parsed) && parsed.text() == "0bc0dd61-53c2-5d22-926f-005393ba84b7");

    // names
    check("name.block", material_name("Block_T1_Wood_Rough_CRAFTING") == "WoodRough");
    check("name.roof", material_name("Block_Roof_T1_PlantFibre") == "RoofPlantFibre");
    check("name.terrain", material_name("Build_TerrainMaterial_T1_Stone") == "TerrainStone");
    check("name.underscore", material_name("_Block_T7_Stone_Ancient_Moonstone_CRAFTING") == "StoneAncientMoonstone");
    check("name.other", material_name("Material_T1_Twigs").empty());

    // ids: free ones first, then the deprecated, live before kept, each in GUID order; past the room, live ones are refused by name
    std::vector<int> free_ids, deprecated = {129, 131};
    for (int i = 213; i < 216; ++i) free_ids.push_back(i);
    std::vector<Material> live = {material("m", "c"), material("m", "a"), material("m", "b")};
    Material kept = material("gone", "old");
    kept.live = false;
    Allocation a = allocate(live, {kept}, free_ids, deprecated);
    bool sorted = true;
    for (size_t i = 1; i + 1 < a.placed.size(); ++i) sorted = sorted && a.placed[i - 1].m.guid.text() < a.placed[i].m.guid.text();
    check("ids.room", a.room == 5 && a.placed.size() == 4 && a.refused.empty());
    check("ids.live-in-guid-order", sorted && a.placed[0].cell == 213 && a.placed[2].cell == 215);
    check("ids.kept-after-live", !a.placed[3].m.live && a.placed[3].cell == 129 && a.placed[3].reused);
    std::vector<Material> many;
    for (int i = 0; i < 6; ++i) many.push_back(material("m", "x" + std::to_string(i)));
    a = allocate(many, {kept}, free_ids, deprecated);
    check("ids.refused-by-name", a.refused.size() == 2 && a.refused[0].find("block buildingMaterial ") == 0 && a.refused[0].find("kept for absent mods") != std::string::npos,
          a.refused.empty() ? "" : a.refused[0]);
    check("ids.kept-never-dropped", !a.placed.back().m.live);

    // the hash: live materials only, and the same text for none
    a = allocate(live, {kept}, free_ids, deprecated);
    const std::string h = handshake_hash(a.placed);
    check("hash.pre-pool-golden", h == "78445d0c05b1c25e", h);
    Allocation without = allocate(live, {}, free_ids, deprecated);
    check("hash.kept-not-in-it", h == handshake_hash(without.placed) && h != kEmptyHash);
    check("hash.empty", handshake_hash({}) == kEmptyHash);
    Allocation moved = allocate({live[0], live[1]}, {}, free_ids, deprecated);
    check("hash.moves-with-ids", handshake_hash(moved.placed) != h);

    // a file's blocks: errors name the block and the field, the rest stay
    ModFile mf;
    mf.mod = "m", mf.file = "blocks/x.json", mf.clients = "none";
    read_blocks(parse_relaxed(R"({"materialTweaks": {"a": {"material": "StoneRough", "strength": {"hardness": "steely"}}, "b": {"material": "WoodRough", "strength": {"health": 7}}},
                                  "buildingMaterials": {"c": {"name": "C"}}})"),
                &mf);
    check("blocks.good-stays", mf.tweaks.size() == 1 && mf.tweaks[0].block == "b" && *mf.tweaks[0].strength.health == 7);
    bool named = false, clients = false;
    for (const auto& e : mf.errors) {
        named = named || e.find("block materialTweak a, strength.hardness: \"steely\" is not a hardness") != std::string::npos;
        clients = clients || e.find("\"clients\": \"none\"") != std::string::npos;
    }
    check("blocks.error-names-field", named);
    check("blocks.material-needs-clients-mod", clients && mf.materials.empty());

    // a surface is checked here, so a wrong one refuses its block on every side; a recipe's main input is what digging gives back
    ModFile sf;
    sf.mod = "m", sf.file = "blocks/s.json", sf.clients = "mod";
    read_blocks(parse_relaxed(R"({"buildingMaterials": {
                                    "good": {"name": "G", "surface": {"side": {"albedo": "t/a.png"}}, "recipe": {"makes": 100, "needs": {"Build_TerrainMaterial_T1_Stone": 2, "Material_T1_Twigs": 1}}},
                                    "bad": {"name": "B", "surface": {"side": {"albedo": "t/a.png", "tint": "#12"}}}},
                                  "materialTweaks": {"skin": {"material": "WoodRough", "surface": {"top": {"albedo": "t/b.png"}}},
                                                     "nothing": {"material": "WoodRough", "surface": {"bevel": 0.1}}}})"),
                &sf);
    bool tint = false, nothing = false;
    for (const auto& e : sf.errors) {
        tint = tint || e.find("block buildingMaterial bad, surface.side.tint: \"#12\" is not a colour") != std::string::npos;
        nothing = nothing || e.find("block materialTweak nothing, surface: changes no layer") != std::string::npos;
    }
    check("surface.refuses-by-field", tint && nothing && sf.materials.size() == 1 && sf.tweaks.size() == 1 && sf.tweaks[0].block == "skin");
    check("surface.loot-from-recipe", sf.materials.size() == 1 && sf.materials[0].loot_from == "Build_TerrainMaterial_T1_Stone" && sf.materials[0].loot_count == 2 &&
                                          sf.materials[0].loot_makes == 100 && sf.materials[0].item_guid == derive_guid("m", "item", "good"));
    // a surface by name: the mod's "surfaces" sections; a writer reads it written out
    ModFile nf;
    nf.mod = "m", nf.file = "blocks/n.json", nf.clients = "mod";
    nf.surfaces["moss"] = parse_relaxed(R"({"side": {"albedo": "t/moss.png"}})");
    read_blocks(parse_relaxed(R"({"buildingMaterials": {"named": {"name": "N", "surface": "moss"}, "missing": {"name": "M", "surface": "nope"},
                                                         "theirs": {"name": "T", "surface": "other:moss"}},
                                  "materialTweaks": {"re": {"material": "WoodRough", "surface": "moss"}}})"),
                &nf);
    bool nope = false, theirs = false;
    for (const auto& e : nf.errors) {
        nope = nope || e.find("block buildingMaterial missing, surface: no surface \"nope\" in this mod's \"surfaces\" sections") != std::string::npos;
        theirs = theirs || e.find("block buildingMaterial theirs, surface: \"other:moss\" is another mod's") != std::string::npos;
    }
    const auto inlined = [](const std::string& def) { const ojson j = parse_relaxed(def); return j.contains("surface") && j["surface"].is_object() && j["surface"]["side"]["albedo"] == "t/moss.png"; };
    check("surface.by-name", nf.materials.size() == 1 && inlined(nf.materials[0].definition) && nf.tweaks.size() == 1 && inlined(nf.tweaks[0].definition));
    check("surface.unknown-name-by-field", nope && theirs);
    check("surface.loot-rate", loot_rate(100, 2) == 50 && loot_rate(20, 10) == 2 && loot_rate(100, 3) == 33 && loot_rate(1, 3) == 1 && loot_rate(10, 0) == 1);

    // writers on a synthetic registry
    const Layouts L = layouts();
    const Bytes reg = registry({143, 155, 129}, 129);
    Tweak t;
    t.mod = "m", t.block = "vault", t.material = "StoneRough", t.cell = 155;
    t.strength.hardness = 5;
    Material nm = material("m", "brick");
    nm.strength.health = 2;
    a = allocate({nm}, {}, {213}, {129});
    Bytes out;
    std::vector<RegistryChange> changes;
    std::string why;
    const bool ok = merge_registry(reg, L, {t}, a.placed, &out, &changes, &why);
    RegistryInfo info;
    check("registry.merges", ok && read_registry(out, L, &info, &why), why);
    check("registry.tweak", out[info.building_at[155] + L.building.hardness] == 5);
    check("registry.new-config", info.building_at.count(213) && rd<int32_t>(out, info.building_at[213] + L.building.health) == 2 && out[info.building_at[213] + L.building.hardness] == 2);
    check("registry.new-has-no-conditionals", rd<uint32_t>(out, info.building_at[213] + L.building.conditional + 4) == 0);
    const size_t first = info.building_at[143];
    const int32_t off = rd<int32_t>(out, first + L.building.conditional);
    check("registry.inner-offsets-follow", rd<float>(out, first + L.building.conditional + off) == 0.5f);
    check("registry.nothing-to-do-is-identical", merge_registry(reg, L, {}, {}, &out, &changes, &why) && out == reg);

    // the reused slot is replaced where it is
    Allocation r = allocate({material("m", "a"), material("m", "b")}, {}, {213}, {129});
    merge_registry(reg, L, {}, r.placed, &out, &changes, &why);
    read_registry(out, L, &info, &why);
    check("registry.reuse-in-place", out.size() > reg.size() && info.building_at.size() == 4 && out[info.building_at[129] + 4] == 0xAB);

    // the world's GUID table
    Bytes world(4360, 0);
    std::memset(world.data() + L.world_guids + 155 * 16, 0x11, 16);
    check("world.free-ids", free_building_ids(world, L).size() == 127 && world_has_table(world, L));
    merge_world(world, L, a.placed, &out, &why);
    check("world.guid-at-id", std::memcmp(out.data() + L.world_guids + 213 * 16, nm.guid.b.data(), 16) == 0 && out.size() == world.size());

    // shapes: the authoring form gives the bits of the game's 4 m door wall, and the form code sends reads back the same
    {
        ModFile sm;
        sm.mod = "m", sm.file = "blocks/s.json", sm.clients = "mod";
        read_blocks(parse_relaxed(R"({"blueprints": {"door-wall": {"name": "Door Wall", "cells": [
            ["##....##"], ["##....##"], ["##....##"], ["##....##"], ["##....##"], ["########"], ["########"], ["########"]]},
            "bad": {"name": "Bad", "cells": [["#x"]]}}})"),
                    &sm);
        check("shape.door-wall-bits", sm.shapes.size() == 1 && sm.shapes[0].x == 8 && sm.shapes[0].y == 8 && sm.shapes[0].z == 1 &&
                                          sm.shapes[0].bits == Bytes{0xc3, 0xc3, 0xc3, 0xc3, 0xc3, 0xff, 0xff, 0xff});
        check("shape.item-follows-name", !sm.shapes.empty() && sm.shapes[0].item == derive_guid("m", "item", "door-wall"));
        check("shape.bad-cell-named", !sm.errors.empty() && sm.errors[0].find("block blueprint bad, cells[0][0]: 'x' at 1") != std::string::npos, sm.errors.empty() ? "" : sm.errors[0]);
        ModFile code;
        code.mod = "m", code.file = "code", code.clients = "mod";
        read_blocks(parse_relaxed(R"({"blueprints": {"door-wall": {"name": "Door Wall", "item": ")" + derive_guid("m", "item", "door-wall").text() +
                                  R"(", "size": [8, 8, 1], "cells": "w8PDw8P///8=", "roof": false}}})"),
                    &code);
        check("shape.code-form-same", code.shapes.size() == 1 && !sm.shapes.empty() && code.shapes[0].definition == sm.shapes[0].definition, code.errors.empty() ? "" : code.errors[0]);
        ModFile low;
        low.mod = "m", low.file = "x", low.clients = "kiln";
        read_blocks(parse_relaxed(R"({"blueprints": {"w": {"name": "W", "cells": [["#"]]}}})"), &low);
        check("shape.needs-clients-mod", low.shapes.empty() && !low.errors.empty());

        // the table takes it with its own size and cells; an id it has is refused by name
        Bytes table(8, 0);
        wr<int32_t>(table, 0, 8), wr<uint32_t>(table, 4, 1);
        table.resize(8 + 28 + 1, 0);
        wr<uint32_t>(table, 8, 0x1234);
        wr<uint32_t>(table, 8 + 4, 1), wr<uint32_t>(table, 8 + 8, 1), wr<uint32_t>(table, 8 + 12, 1);
        wr<int32_t>(table, 8 + 16, 28 - 16), wr<uint32_t>(table, 8 + 20, 1);
        table[8 + 24] = 1;
        table[8 + 28] = 0xff;
        Bytes merged;
        std::vector<std::string> refused;
        Shape twin = sm.shapes[0];
        twin.block = "twin";
        const bool ok2 = merge_shapes(table, L, {sm.shapes[0], twin}, &merged, &refused, &why);
        ArrayView entries;
        array_at(merged, L.blueprints, L.bp_stride, &entries);
        const size_t e = entries.base ? static_cast<size_t>(entries.base - merged.data()) + 28 : 0;
        ArrayView cells;
        const bool read2 = e && array_at(merged, static_cast<uint32_t>(e + L.bp_data), 1, &cells);
        check("shape.table-entry", ok2 && entries.count == 2 && rd<uint32_t>(merged, e) == sm.shapes[0].item_id && rd<uint32_t>(merged, e + 4) == 8 && merged[e + 24] == 1 && read2 &&
                                       Bytes(cells.base, cells.base + cells.count) == sm.shapes[0].bits, why);
        ArrayView first;
        array_at(merged, static_cast<uint32_t>(e - 28 + L.bp_data), 1, &first);
        check("shape.table-keeps-the-old", first.count == 1 && first.base[0] == 0xff);
        check("shape.duplicate-id-refused", refused.size() == 1 && refused[0].find("block blueprint twin (mod m)") == 0);

        // the preview: the game's door wall model, byte for byte, when given
        const ModelLayout M{24, 0, 12, 20};
        const Bytes model = voxel_model(sm.shapes[0], M);
        check("shape.model-cells", model.size() == 24 + 64 && model[24] == 0x12 && model[26] == 0 && model[24 + 63] == 0x12);
        if (argc >= 6) check("game.door-model-identical", model == read(argv[5]), std::to_string(model.size()) + " against " + std::to_string(read(argv[5]).size()) + " bytes");

        // A roof shape's cells are the roof pool's default (0x08), as in every roof-pool shape of the game; a wall material's 0x12 there is not the game's.
        // The game's 2 m flat roof drawn as cells gives its own model byte for byte.
        ModFile rm;
        rm.mod = "m", rm.file = "blocks/r.json", rm.clients = "mod";
        read_blocks(parse_relaxed(R"({"blueprints": {
            "flat-roof": {"name": "Flat Roof", "roof": true, "cells": [["####", "####", "####", "####"]]},
            "ridge": {"name": "Ridge", "roof": true, "cells": [["####", "####"], [".##.", ".##."]]}}})"),
                    &rm);
        const Shape* flat = nullptr;
        const Shape* ridge = nullptr;
        for (const Shape& sh : rm.shapes) (sh.block == "flat-roof" ? flat : ridge) = &sh;
        check("shape.roof-read", rm.errors.empty() && flat && ridge && flat->roof && flat->x == 4 && flat->y == 1 && flat->z == 4 && flat->bits == Bytes{0xff, 0xff},
              rm.errors.empty() ? "" : rm.errors[0]);
        if (flat && ridge) {
            const Bytes fm = voxel_model(*flat, M), rmodel = voxel_model(*ridge, M);
            check("shape.roof-model-cells", fm.size() == 24 + 16 && std::all_of(fm.begin() + 24, fm.end(), [](uint8_t c) { return c == 0x08; }));
            const auto roof_cells = std::count(rmodel.begin() + 24, rmodel.end(), uint8_t{0x08});
            const auto other = std::count_if(rmodel.begin() + 24, rmodel.end(), [](uint8_t c) { return c != 0 && c != 0x08; });
            check("shape.ridge-model-cells", ridge->x == 4 && ridge->y == 2 && ridge->z == 2 && rmodel.size() == 24 + 16 && roof_cells == 12 && other == 0,
                  std::to_string(roof_cells) + " roof cells, " + std::to_string(other) + " others");
            if (argc >= 7) check("game.roof-flat-model-identical", fm == read(argv[6]), std::to_string(fm.size()) + " against " + std::to_string(read(argv[6]).size()) + " bytes");
        }
    }

    // The build menu's pools. A player's game copies a pool into 64 items and stops at the 65th, so a pool never lists more: the game's 61 walls leave room
    // for 3, its 14 roofs for 50, its 56 terrain items for 8, and a material past that is refused by name before it takes an id.
    {
        const Bytes gp = pool_registry({{"BuildingDefaultMaterials", 61}, {"BuildingRoofMaterials", 14}, {"TerrainMaterials", 56}, {"OvergrowthMaterials", 5}});
        std::map<std::string, uint32_t> counts;
        check("pools.counts", pool_counts(gp, L, &counts, &why) && counts["BuildingDefaultMaterials"] == 61 && counts["BuildingRoofMaterials"] == 14 && counts["TerrainMaterials"] == 56,
              why);
        Material roof = material("m", "slate"), ore = material("m", "ore"), snow = material("m", "snow"), plain = material("m", "plain");
        roof.roof = true;
        ore.terrain = true, ore.item = false;
        snow.terrain = true;
        plain.item = false;
        check("pools.of", pool_of(material("m", "w")) == kWallPool && pool_of(roof) == kRoofPool && pool_of(snow) == "TerrainMaterials" && pool_of(ore).empty() && pool_of(plain).empty());

        // four walls: the first three in GUID order fit, the fourth is refused by name; roofs, terrain without an item and plain ones are untouched
        std::vector<Material> walls;
        for (int i = 0; i < 4; ++i) walls.push_back(material("m", "w" + std::to_string(i)));
        std::vector<Material> by_guid = walls;
        std::sort(by_guid.begin(), by_guid.end(), [](const Material& x, const Material& y) { return x.guid.text() < y.guid.text(); });
        const Material last = by_guid.back();
        std::vector<Material> fit = walls;
        fit.push_back(roof), fit.push_back(ore), fit.push_back(plain);
        std::vector<Material> held;
        std::vector<std::string> refused;
        fit_pools(&fit, counts, {}, &held, &refused);
        const bool last_out = std::none_of(fit.begin(), fit.end(), [&](const Material& m) { return m.guid == last.guid; });
        check("pools.walls-fit-three", fit.size() == 6 && last_out && held.empty(), std::to_string(fit.size()) + " stay");
        const std::string want = "block buildingMaterial " + last.block + " (mod m): refused: the game's build menu lists at most 64 wall materials and has 61 of its own: 3 new ones fit across all mods";
        check("pools.refused-by-name", refused.size() == 1 && refused[0] == want, refused.empty() ? "" : refused[0]);

        // a refused one a world remembers is held: no item, not live, its cells kept
        fit = walls, held.clear(), refused.clear();
        fit_pools(&fit, counts, {last.guid}, &held, &refused);
        check("pools.remembered-is-held", fit.size() == 3 && held.size() == 1 && held[0].guid == last.guid && !held[0].live && !held[0].item && refused.size() == 1 &&
                                              refused[0].find("they stay") != std::string::npos,
              refused.empty() ? "" : refused[0]);
        // and allocate() places it after the live ones, as an absent mod's
        Allocation ha = allocate(fit, held, {213, 214, 215, 216, 217}, {});
        check("pools.held-is-kept", ha.placed.size() == 4 && !ha.placed.back().m.live && ha.placed.back().m.guid == last.guid && handshake_hash(ha.placed) == handshake_hash(allocate(fit, {}, {213, 214, 215, 216, 217}, {}).placed));

        // nine placeable terrain materials: eight fit
        std::vector<Material> terrain;
        for (int i = 0; i < 9; ++i) {
            Material t2 = material("m", "t" + std::to_string(i));
            t2.terrain = true;
            terrain.push_back(t2);
        }
        held.clear(), refused.clear();
        fit_pools(&terrain, counts, {}, &held, &refused);
        check("pools.terrain-fits-eight", terrain.size() == 8 && refused.size() == 1 && refused[0].find("block terrainMaterial t") == 0 &&
                                              refused[0].find("list at most 64 placeable terrain materials and have 56 of their own: 8 new ones fit") != std::string::npos,
              refused.empty() ? "" : refused[0]);

        // 50 roofs fit their pool, so the ids are the limit there
        std::vector<Material> roofs;
        for (int i = 0; i < 51; ++i) {
            Material r2 = material("m", "r" + std::to_string(i));
            r2.roof = true;
            roofs.push_back(r2);
        }
        held.clear(), refused.clear();
        fit_pools(&roofs, counts, {}, &held, &refused);
        check("pools.roofs-fit-fifty", roofs.size() == 50 && refused.size() == 1 && refused[0].find("64 roof materials and has 14 of its own: 50 new ones fit") != std::string::npos,
              refused.empty() ? "" : refused[0]);

        // the writers never serve a pool past 64: three walls make it exactly 64, a fourth is refused rather than written
        std::vector<Material> three(by_guid.begin(), by_guid.begin() + 3);
        Allocation wa = allocate(three, {}, {213, 214, 215, 216}, {});
        Bytes np;
        check("pools.writer-fills-to-64", merge_pools(gp, L, wa.placed, &np, &why) && pool_size(np, "BuildingDefaultMaterials") == 64 && pool_size(np, "BuildingRoofMaterials") == 14, why);
        why.clear();
        Allocation over = allocate(by_guid, {}, {213, 214, 215, 216}, {});
        check("pools.writer-refuses-65", !merge_pools(gp, L, over.placed, &np, &why) && why.find("would list 65 items, past the 64") != std::string::npos, why);
        std::vector<Material> nine;
        for (int i = 0; i < 9; ++i) {
            Material t2 = material("m", "t" + std::to_string(i));
            t2.terrain = true;
            nine.push_back(t2);
        }
        why.clear();
        Allocation ta = allocate(nine, {}, {117, 118, 119, 120, 121, 122, 123, 124, 125}, {});
        check("pools.terrain-writer-refuses-65", !merge_terrain_pool(gp, L, ta.placed, &np, &why) && why.find("TerrainMaterials would list 65 items") != std::string::npos, why);
    }

    // the game's own resources, when given
    why.clear();
    if (argc >= 5) {
        const Bytes greg = read(argv[1]), gpools = read(argv[2]), gbp = read(argv[3]), gworld = read(argv[4]);
        check("game.registry-identical", merge_registry(greg, L, {}, {}, &out, &changes, &why) && out == greg, why);
        check("game.pools-identical", merge_pools(gpools, L, {}, &out, &why) && out == gpools, why);
        check("game.blueprints-identical", merge_blueprints(gbp, L, {}, first_pool_item(gpools, L), &out, &why) && out == gbp, why);
        std::map<std::string, uint32_t> gcounts;
        const bool gread = pool_counts(gpools, L, &gcounts, &why);
        check("game.pool-room", gread && gcounts[kWallPool] == 61 && gcounts[kRoofPool] == 14 && gcounts[kTerrainPool] == 56 &&
                                    pool_room_text(kWallPool, gcounts[kWallPool]).find(": 3 new ones fit") != std::string::npos,
              std::to_string(gcounts[kWallPool]) + " walls, " + std::to_string(gcounts[kRoofPool]) + " roofs, " + std::to_string(gcounts[kTerrainPool]) + " terrain items");
        RegistryInfo gi;
        read_registry(greg, L, &gi, &why);
        std::vector<int> f;
        for (int id : free_building_ids(gworld, L))
            if (!gi.building_at.count(id)) f.push_back(id);
        const std::vector<int> d = deprecated_ids(greg, gi, L);
        check("game.room", f.size() == 43 && d.size() == 6, std::to_string(f.size()) + " free, " + std::to_string(d.size()) + " deprecated");
        Allocation ga = allocate({nm}, {}, f, d);
        Bytes np, nb;
        check("game.new-material", merge_registry(greg, L, {}, ga.placed, &out, &changes, &why) && merge_pools(gpools, L, ga.placed, &np, &why) &&
                                       merge_blueprints(gbp, L, ga.placed, first_pool_item(gpools, L), &nb, &why), why);
        read_registry(out, L, &gi, &why);
        ArrayView pools, items;
        array_at(np, L.pools, L.pool_stride, &pools);
        array_at(np, static_cast<uint32_t>(pools.base - np.data()) + L.pool_materials, 4, &items);
        check("game.new-reads-back", gi.building_at.count(213) && items.count == 62 && rd<uint32_t>(np, items.base - np.data() + 61 * 4) == nm.item_id);
        // the game's own building configs share loot items (materialItem): two that do still resolve to their own block items
        RegistryInfo own;
        read_registry(greg, L, &own, &why);
        std::map<std::string, std::vector<int>> by_loot;
        for (const auto& [cell, at] : own.building_at) {
            Guid g;
            std::memcpy(g.b.data(), greg.data() + at + L.building.item, 16);
            if (!g.zero()) by_loot[g.text()].push_back(cell);
        }
        std::vector<int> pair;
        for (const auto& [loot, cells] : by_loot)
            if (cells.size() > 1 && pair.empty()) pair = {cells[0], cells[1]};
        check("game.pool-catalog-loot-shared", pair.size() == 2, std::to_string(by_loot.size()) + " distinct loot items");
        if (pair.size() == 2) {
            auto game = pool_game_materials({{"Block_T1_Left_CRAFTING", 7001, pair[0]}, {"Block_T1_Right_CRAFTING", 7002, pair[1]}}, greg, own, L);
            check("game.pool-catalog-own-items", game.count("Left") && game["Left"].item == 7001 && game.count("Right") && game["Right"].item == 7002,
                  "cells " + std::to_string(pair[0]) + " and " + std::to_string(pair[1]));
        }
    }
    if(argc>=5) {
        const Bytes game=read(argv[2]); Layouts C=layouts();C.pool_id=4;C.pool_slot=0;
        ArrayView rows,items;bool readable=array_at(game,C.pools,C.pool_stride,&rows) && rows.count && array_at(game,uint32_t(rows.base-game.data()+C.pool_materials),4,&items);
        check("game.custom-pool-source",readable && items.count==61);
        if(readable && items.count==61) {
            MaterialPool pool{derive_guid("pool-host-test","materialpool","full"),"pool-host-test:full",false,{}};
            for(uint32_t i=0;i<items.count;++i)pool.items.push_back(rd<uint32_t>(game,size_t(items.base-game.data())+i*4));
            auto live=std::vector<Material>{material("pool-host-test","a"),material("pool-host-test","b"),material("pool-host-test","c")};
            auto allocated=allocate(live,{}, {213,214,215},{});std::set<Guid> grouped;
            for(const auto& p:allocated.placed){pool.items.push_back(p.m.item_id);grouped.insert(p.m.guid);}
            Bytes merged;std::string why;
            bool ok=merge_pools(game,C,allocated.placed,{pool},&merged,&why,grouped);
            check("game.custom-pool-64",ok && pool_size(merged,pool.name)==64 && pool_size(merged,kWallPool)==61,why);
            check("game.custom-pool-keeps-vanilla-payload",ok && merged.size()>game.size() && std::equal(game.begin()+8,game.end(),merged.begin()+8));
            // Item 4: a build whose pool table fails one of the writer's checks (here row 1 takes row 0's pool id) refuses the
            // pools by name and keeps every material: nothing grouped, the ordinary merge lists the mod's blocks.
            Bytes broken=game;const size_t row0=size_t(rows.base-game.data());
            std::memcpy(broken.data()+row0+C.pool_stride+C.pool_id,broken.data()+row0+C.pool_id,4);
            check("game.custom-pool-check-trips",!check_custom_pools(broken,C,{pool}).empty(),check_custom_pools(broken,C,{pool}));
            PoolResolution res;res.pools={pool};res.grouped=grouped;admit_custom_pools(broken,C,&res);
            check("game.custom-pool-fallback-refuses-by-name",res.pools.empty() && res.grouped.empty() && res.errors.size()==1 &&
                  res.errors[0].find("block buildingMaterialPool full (mod pool-host-test): refused:")==0 && res.errors[0].find("duplicate existing pool id")!=std::string::npos,
                  res.errors.empty()?"":res.errors[0]);
            Bytes vanilla;std::string vwhy;
            check("game.custom-pool-fallback-ordinary-merge",merge_pools(broken,C,allocated.placed,{},&vanilla,&vwhy,res.grouped) && pool_size(vanilla,kWallPool)==64,vwhy);
            PoolResolution fine;fine.pools={pool};fine.grouped=grouped;admit_custom_pools(game,C,&fine);
            check("game.custom-pool-check-passes-on-the-game",fine.pools.size()==1 && fine.grouped.size()==3 && fine.errors.empty());
        }
    }
    custom_pools_test();
    pool_admission_test();
    pool_game_catalog_test();
    pool_grouping_test();
    pool_messages_test();
    budget_counts_test();
    stored_files_test();
    stored_refusal_once_test();
    pool_reflection_test();
    custom_pool_hash_test();
    pool_registration_test();
    jsonc_test();
    crafting_props_test();
    registry_yield_test();
    scaled_shapes_test();
    shape_preview_test();
    std::printf("%d passed, %d failed\n", g_passed, g_failed);
    return g_failed ? 1 : 0;
}
