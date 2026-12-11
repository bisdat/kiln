// SPDX-License-Identifier: MIT
// kiln.content, host test (spells-registry-builder, 32.37): the items registry's links a spell item needs, written live on the real
// store, IR and composition and the repository's regmap rows (every build row ok):
//   - items.placedTemplate (conv ref, bind_ref): another template's GUID, a game one or a mod's own (an impacts entry: no templates
//     id), written into the item's 16-byte reference; read back as the id it was given; null clears it; revert puts the game's back;
//   - items.ability (conv ref of two members, bind_ref_pair): the item's first sequence entry {sequenceId, sequence}, the id the
//     FNV-1a of the reference, both reverted; an item without a sequence entry refuses it;
//   - items.debuff / items.debuffDuration (conv impactConfig): a reference config written in place where the item has it, added
//     (the attr-gear R1 path) where it has none, and both put back on revert.
#define main registry_live_baseline_main
#include "registry_live_test.cpp"
#undef main
#include "services/kiln_registry_live.h"

namespace {
constexpr size_t PLACED = 0x18;  // the made-up items' equipment.placedEntity (16 bytes, free in both items' layout)
constexpr size_t SEQ_AT = 0x58000, DEBUFF_AT = 0x58100;  // the sword's sequence entry {id +0, reference +0x10}, its debuff config's value
const uint8_t TA[16] = {0xa1, 0xa1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1}, TB[16] = {0xb2, 0xb2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2};
const uint8_t TMOD[16] = {0x4d, 0x4d, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3, 3};
const uint8_t SA[16] = {0x5a, 0x5a, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4}, SB[16] = {0x5b, 0x5b, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5, 5};
const uint8_t BA[16] = {0xba, 0xba, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 6}, BB[16] = {0xbb, 0xbb, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7, 7};

uint32_t fnv(const uint8_t* g) {
    uint32_t h = 0x811c9dc5u;
    for (int i = 0; i < 16; ++i) h = (h ^ g[i]) * 0x01000193u;
    return h;
}
bool bytes_are(size_t addr, const uint8_t* g) {
    for (int i = 0; i < 16; ++i)
        if (::at<uint8_t>(addr + i) != g[i]) return false;
    return true;
}
bool zero16(size_t addr) {
    for (int i = 0; i < 16; ++i)
        if (::at<uint8_t>(addr + i) != 0) return false;
    return true;
}

GdValueSlot item_slot(const Entry& e, size_t at, uint32_t bytes, uint8_t vt, bool ref, int32_t field) {
    GdValueSlot s;
    s.addr = A(at), s.kind = 1000, s.id = e.id, s.field = field;
    s.f.bytes = bytes, s.f.vt = vt, s.f.ref = ref, s.f.writable = true, s.f.is_signed = false;
    return s;
}
void spells_world() {
    world();
    Field placed = fld("equipment.placedEntity", PLACED, 16, KILN_CV_GUID);
    placed.ref = true, placed.type_name = "keen::ecs::TemplateReference";
    add_field(g_regs[KILN_CONTENT_ITEMS].schema, placed);
    std::memcpy(g_arena + SWORD_AT + PLACED, TA, 16);
    mem<uint32_t>(SEQ_AT, fnv(SA));
    std::memcpy(g_arena + SEQ_AT + 0x10, SA, 16);
    std::memcpy(g_arena + DEBUFF_AT, BA, 16);
    // the world's buffs section: Poisoned, a record with its id and no GUID (as kiln.gamedata reads every game buff)
    Entry poisoned;
    poisoned.id = 0x5f425fafu, poisoned.name = "buff_5f425faf";
    g_gd_sections[KILN_GD_BUFFS].entries["buff_5f425faf"] = poisoned;
    // the sword has a sequence entry and a debuff config; the wood has neither (no use, no hit config)
    g_item_slot_hook = [](const Entry& e, const std::string& path, GdValueSlot* out, std::string* why, bool* mine) {
        const bool seq_id = path == "sequences[0].sequenceId", seq = path == "sequences[0].sequence";
        const bool debuff = path == "impactValues.0x5adb2644";
        if (!seq_id && !seq && !debuff) return false;
        *mine = true;
        if (e.id != SWORD) return out->absent = true, *why = "the item has no such " + std::string(debuff ? "configuration" : "list element"), false;
        if (seq_id) return *out = item_slot(e, SEQ_AT, 4, KILN_CV_INT, false, 50), true;
        if (seq) return *out = item_slot(e, SEQ_AT + 0x10, 16, KILN_CV_GUID, true, 51), true;
        return *out = item_slot(e, DEBUFF_AT, 16, KILN_CV_GUID, true, 52), true;
    };
    g_stage_extra = [](RegistryLive& in) {
        for (auto& e : in.base.registries["items"])
            if (e.id == "game:sword_t2") {
                e.fields["placedTemplate"] = registry::Value::text("game:projectile_a");
                e.fields["ability"] = registry::Value::text("game:cast_a");
                e.fields["debuff"] = registry::Value::text("game:buff_a");
            }
        // the registries' entries the references name: a game projectile and, standing in for a mod's GameStart adds (live
        // batches cannot add), a mod's own projectile and cast
        for (const auto& [reg, id] : std::vector<std::pair<const char*, const char*>>{{"impacts", "game:projectile_a"}, {"impacts", "more:bolt"},
                                                                                       {"abilities", "game:cast_a"}, {"abilities", "more:cast_b"}}) {
            registry::BaseModel::Entry x;
            x.id = id;
            in.base.registries[reg].push_back(x);
        }
        in.ids["templates|game:projectile_a"] = guid_text(TA), in.ids["templates|game:projectile_b"] = guid_text(TB);
        in.ids["impacts|game:projectile_a"] = guid_text(TA);
        in.ids["impacts|more:bolt"] = guid_text(TMOD);  // a mod's own template: an impacts entry, no templates id
        in.ids["abilities|game:cast_a"] = guid_text(SA), in.ids["abilities|more:cast_b"] = guid_text(SB);
        in.ids["buffs|game:buff_a"] = guid_text(BA), in.ids["buffs|game:buff_b"] = guid_text(BB);
        // debuff-perkhits (32.37): a game buff as the world names it, by its 32-bit id alone (a BuffType record holds no GUID; nothing in
        // the game data references this one), and a number of no buff of this world
        in.nums["buffs|game:buff_5f425faf"] = 0x5f425fafu;
        in.nums["buffs|game:buff_0badf00d"] = 0x0badf00du;
        for (const char* f : {"items.placedTemplate", "items.ability", "items.debuff", "items.debuffDuration"}) in.decoded.insert(f);
    };
}
void fresh() {
    spells_world();
    stage({});
    registry_live_world_begin();
}
std::string doc_of(const std::string& mod, const std::string& edits) { return "{\"ir\":1,\"mod\":\"" + mod + "\",\"stage\":\"alter\",\"edits\":" + edits + "}"; }
uint64_t change(KilnOwner owner, const std::string& mod, const std::string& edits, RegistryLiveReply* reply) {
    uint64_t h = 0;
    check(registry_live_begin(owner, mod, 4, &h) == KILN_OK, "begin");
    check(registry_live_submit(owner, h, doc_of(mod, edits), reply, nullptr) == KILN_OK, "submit");
    registry_live_commit(owner, h, reply);
    return h;
}
std::string read(const std::string& id, const std::string& field) {
    std::string v;
    return registry_live_read("items", id, field, &v) == KILN_OK ? v : "ERR";
}
const std::string sword = R"("registry":"items","select":"game:sword_t2",)";
const std::string wood = R"("registry":"items","select":"game:material_t1_wood_logs",)";

void placed_template() {
    fresh();
    RegistryLiveReply reply;
    check(read("game:sword_t2", "placedTemplate") == "\"game:projectile_a\"", "placedTemplate reads the sword's template: " + read("game:sword_t2", "placedTemplate"));
    const auto h = change(71, "a", "[{" + sword + R"("field":"placedTemplate","op":"game:projectile_b"}])", &reply);
    check(reply.outcome == RegistryLiveOutcome::Applied && bytes_are(SWORD_AT + PLACED, TB), "another game template's GUID is written at once: " + reply.reason);
    check(read("game:sword_t2", "placedTemplate") == "\"game:projectile_b\"", "read back the other template");
    registry_live_revert(71, h, &reply);
    check(bytes_are(SWORD_AT + PLACED, TA), "revert puts the game's template back");
    RegistryLiveReply r2;
    const auto h2 = change(72, "b", "[{" + sword + R"("field":"placedTemplate","op":"more:bolt"}])", &r2);
    check(r2.outcome == RegistryLiveOutcome::Applied && bytes_are(SWORD_AT + PLACED, TMOD),
          "a mod's own template (an impacts entry, no templates id) is written: " + r2.reason);
    check(read("game:sword_t2", "placedTemplate") == "\"more:bolt\"", "it reads back as the impacts entry's id: " + read("game:sword_t2", "placedTemplate"));
    registry_live_revert(72, h2, &r2);
    check(bytes_are(SWORD_AT + PLACED, TA), "revert after a mod's template");
    RegistryLiveReply r3;
    change(73, "c", "[{" + sword + R"("field":"placedTemplate","op":"more:nope"}])", &r3);
    check(bytes_are(SWORD_AT + PLACED, TA) && !r3.reason.empty(), "an id no template registry has is refused, never a dangling reference (" + r3.reason + ")");
    RegistryLiveReply r4;
    const auto h4 = change(74, "d", "[{" + sword + R"("field":"placedTemplate","op":null}])", &r4);
    check(r4.outcome == RegistryLiveOutcome::Applied && zero16(SWORD_AT + PLACED), "null clears it (the item launches nothing of its own): " + r4.reason);
    registry_live_revert(74, h4, &r4);
    check(bytes_are(SWORD_AT + PLACED, TA), "revert after null");
}

void ability_pair() {
    fresh();
    RegistryLiveReply reply;
    check(read("game:sword_t2", "ability") == "\"game:cast_a\"", "ability reads the sword's sequence: " + read("game:sword_t2", "ability"));
    const auto h = change(71, "a", "[{" + sword + R"("field":"ability","op":"more:cast_b"}])", &reply);
    check(reply.outcome == RegistryLiveOutcome::Applied && bytes_are(SEQ_AT + 0x10, SB) && ::at<uint32_t>(SEQ_AT) == fnv(SB),
          "a mod's ability: the reference and its id (the FNV-1a of it) in step: " + reply.reason);
    check(read("game:sword_t2", "ability") == "\"more:cast_b\"", "read back the mod's ability");
    registry_live_revert(71, h, &reply);
    check(bytes_are(SEQ_AT + 0x10, SA) && ::at<uint32_t>(SEQ_AT) == fnv(SA), "revert puts both back");
    RegistryLiveReply r2;
    change(72, "b", "[{" + wood + R"("field":"ability","op":"more:cast_b"}])", &r2);
    check(r2.outcome != RegistryLiveOutcome::Applied && !r2.reason.empty(), "an item without a use entry refuses it (" + r2.reason + ")");
    RegistryLiveReply r3;
    change(73, "c", "[{" + sword + R"("field":"ability","op":"more:no_cast"}])", &r3);
    check(bytes_are(SEQ_AT + 0x10, SA) && ::at<uint32_t>(SEQ_AT) == fnv(SA) && !r3.reason.empty(), "an id that is no ability is refused (" + r3.reason + ")");
}

void debuff_config() {
    fresh();
    RegistryLiveReply reply;
    check(read("game:sword_t2", "debuff") == "\"game:buff_a\"", "debuff reads the sword's config: " + read("game:sword_t2", "debuff"));
    const auto h = change(71, "a", "[{" + sword + R"("field":"debuff","op":"game:buff_b"}])", &reply);
    check(reply.outcome == RegistryLiveOutcome::Applied && bytes_are(DEBUFF_AT, BB), "a buff's GUID written into the item's config: " + reply.reason);
    registry_live_revert(71, h, &reply);
    check(bytes_are(DEBUFF_AT, BA), "revert puts the config's buff back");
    // the wood has none: added with its value (attr-gear's add path), a reference this time
    const uint64_t simple0 = ::at<uint64_t>(WOOD_AT + kCfgSimple);
    RegistryLiveReply r2;
    const auto h2 = change(72, "b", "[{" + wood + R"("field":"debuff","op":"game:buff_b"},{)" + wood + R"("field":"debuffDuration","op":4}])", &r2);
    check(r2.outcome == RegistryLiveOutcome::Applied && g_fake_added.size() == 2, "both configs added to the wood: " + r2.reason);
    const auto added = g_fake_added.find({A(WOOD_AT + kCfgSimple), 0x5adb2644u});
    check(added != g_fake_added.end() && std::memcmp(reinterpret_cast<const void*>(added->second + 0x10), BB, 16) == 0, "the added config holds the buff's GUID");
    const auto dur = g_fake_added.find({A(WOOD_AT + kCfgSimple), 0x130a0ef2u});
    int64_t ns = 0;
    if (dur != g_fake_added.end()) std::memcpy(&ns, reinterpret_cast<const void*>(dur->second + 0x10), 8);
    check(ns == 4'000'000'000ll, "the added duration holds 4 s: " + std::to_string(ns));
    check(read("game:material_t1_wood_logs", "debuff") == "\"game:buff_b\"", "read back the added debuff: " + read("game:material_t1_wood_logs", "debuff"));
    registry_live_revert(72, h2, &r2);
    check(::at<uint64_t>(WOOD_AT + kCfgSimple) == simple0, "revert puts the wood's configs list back");
    RegistryLiveReply r3;
    change(73, "c", "[{" + sword + R"("field":"debuff","op":"game:no_buff"}])", &r3);
    check(bytes_are(DEBUFF_AT, BA) && !r3.reason.empty(), "an id that is no buff is refused (" + r3.reason + ")");
}

// debuff-perkhits (32.37): a game buff the world knows by its 32-bit id alone (every game buff: the lab's Poisoned was refused as "no
// entry of buffs in this world") is written as 16 bytes whose FNV-1a is that id, the reference the game hashes to find the buff; it
// reads back as the buff, the same bytes every time (a server and its clients write one reference), and a number no buff of this
// world has stays refused.
void debuff_by_number() {
    fresh();
    RegistryLiveReply reply;
    const auto h = change(74, "d", "[{" + sword + R"("field":"debuff","op":"game:buff_5f425faf"}])", &reply);
    uint8_t now[16];
    for (int i = 0; i < 16; ++i) now[i] = ::at<uint8_t>(DEBUFF_AT + i);
    check(reply.outcome == RegistryLiveOutcome::Applied && fnv(now) == 0x5f425fafu,
          "a buff known by its id alone is written as a reference the game hashes to it: " + reply.reason + " (FNV-1a " + std::to_string(fnv(now)) + ")");
    check(read("game:sword_t2", "debuff") == "\"game:buff_5f425faf\"", "and reads back as the buff: " + read("game:sword_t2", "debuff"));
    uint8_t again[16];
    check(registry::buffref::bytes_with_fnv(0x5f425fafu, again) && std::memcmp(again, now, 16) == 0 &&
              registry::buffref::bytes_with_fnv_uncached(0x5f425fafu, again) && std::memcmp(again, now, 16) == 0,
          "the bytes for one id are the same every time (cached or made again)");
    // the bytes Kiln.Abilities' managed Buffs.GuidWithId makes for the id (Kiln.Blocks.Tests RemoveBuffTests pins the same 16 bytes)
    const uint8_t managed[16] = {0x4b, 0x52, 0x59, 0x60, 0x67, 0x6e, 0x75, 0x7c, 0x83, 0x8a, 0x91, 0x98, 0x1b, 0x8f, 0x20, 0xf4};
    check(std::memcmp(now, managed, 16) == 0, "they are the managed helper's bytes for the id");
    registry_live_revert(74, h, &reply);
    check(bytes_are(DEBUFF_AT, BA), "revert puts the config's buff back");
    RegistryLiveReply r2;
    change(75, "e", "[{" + sword + R"("field":"debuff","op":"game:buff_0badf00d"}])", &r2);
    check(bytes_are(DEBUFF_AT, BA) && r2.reason.find("is no entry of buffs") != std::string::npos,
          "a number no buff of this world has is refused (" + r2.reason + ")");
    for (uint32_t id : {0u, 1u, 0xffffffffu, 0x25e2886au, 0x81456618u}) {
        uint8_t b[16];
        check(registry::buffref::bytes_with_fnv_uncached(id, b) && fnv(b) == id, "16 bytes found for id " + std::to_string(id));
    }
}

// More Spells (work-df, 12-11): a start whose packs edit no items has a partial base whose ids name no item, so a block's item
// clone of a game spell was adopted as "no items entry on this build" and every alter of it refused. An adoption that cannot
// name a base there now prepares the whole base (which adopts again).
void adoption_prepares_a_partial_base() {
    spells_world();
    int prepares = 0, adoptions = 0;
    bool named = false;
    const auto inner = g_stage_extra;
    g_stage_extra = [&, inner](RegistryLive& in) {
        inner(in);
        const registry::stage::LiveData whole{in.base, in.old, in.result, in.ids, in.nums, in.decoded};
        std::erase_if(in.ids, [](const auto& kv) { return kv.first.rfind("items|", 0) == 0; });  // a partial base: no item ids
        in.partial_base = true;
        in.prepare = [whole, &prepares](registry::stage::LiveData* out, std::string*) {
            ++prepares;
            *out = whole;
            return true;
        };
        // registry_entries_adopt's rule, as the native wiring sees it: the like item's id is unknown in a partial base
        in.adopt = [&](RegistryLive* t) -> size_t {
            ++adoptions;
            named = t->ids.count("items|game:sword_t2") != 0;
            t->adopt_unresolved = !named && t->partial_base ? 1 : 0;
            return named ? 1 : 0;
        };
    };
    stage({});
    registry_live_world_begin();
    check(prepares == 1 && adoptions == 2 && named, "an adoption that cannot name a base in a partial base reads the whole base and adopts again (" +
                                                       std::to_string(prepares) + " prepare(s), " + std::to_string(adoptions) + " adoption(s))");
    // a start whose base names everything prepares nothing more
    spells_world();
    prepares = 0, adoptions = 0;
    const auto whole_start = g_stage_extra;
    g_stage_extra = [&, whole_start](RegistryLive& in) {
        whole_start(in);
        in.adopt = [&](RegistryLive* t) -> size_t { ++adoptions; t->adopt_unresolved = 0; return 0; };
    };
    stage({});
    registry_live_world_begin();
    check(prepares == 0 && adoptions == 1, "a whole base: one adoption, no prepare");
}

}  // namespace

int main() {
    std::vector<std::string> errs;
    g_regmap = std::make_shared<registry::map::RegMap>();
    if (!registry::map::load_dir(KILN_REGMAP_DIR, "server", "f0d824be7fcd48ebfe2458ff5c28da26060c2074e3ec1fcac587e5a1d508aeb2", g_regmap.get(), &errs)) return 2;
    int failed = 0;
    const std::pair<const char*, void (*)()> tests[] = {{"placed_template", placed_template}, {"ability_pair", ability_pair}, {"debuff_config", debuff_config},
                                                         {"debuff_by_number", debuff_by_number},
                                                         {"adoption_prepares_a_partial_base", adoption_prepares_a_partial_base}};
    for (const auto& [name, fn] : tests) {
        try {
            fn();
        } catch (const std::exception& e) {
            ++failed;
            std::printf("registry-live-spells-test: FAIL %s: %s\n", name, e.what());
        }
    }
    std::printf("registry-live-spells-test: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
