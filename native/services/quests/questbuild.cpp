// SPDX-License-Identifier: MIT
// gate: exempt offline cook (resource builders over byte copies: knowledge maps, journal, roster, template edits; no game memory)
// Resource builders (questbuild.h): knowledge maps, item knowledge rows, journal, NPC roster, template edits. Evidence:
// docs/re/quests.md sections 1 and 2, docs/re/creatures.md section 7, docs/re/content.md 8.4b. Since 0.2.0-dev.32.15 every offset, size and enum number comes from
// the build (the layout below: kiln.types by name and sigdb quests/blob.count), none from svn 1287369's reflection.
#include "questbuild.h"

#include <algorithm>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <initializer_list>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <tuple>

namespace kiln::qb {

namespace {

constexpr uint32_t kLineMaxBodies = 32;

uint32_t rd32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}
void wr32(uint8_t* p, uint32_t v) { std::memcpy(p, &v, 4); }
void wrf(uint8_t* p, float v) { std::memcpy(p, &v, 4); }

// A BlobArray / BlobString header {i32 offset from the field, u32 count at the layout's blob_count} at `f`: the element
// position.
bool arr(const Layout& L, const uint8_t* b, size_t len, size_t f, size_t* at, uint32_t* n) {
    if (f + L.blob_count + sizeof(uint32_t) > len) return false;
    const int32_t rel = static_cast<int32_t>(rd32(b + f));
    *n = rd32(b + f + L.blob_count);
    if (*n == 0) {
        *at = 0;
        return true;
    }
    const int64_t a = static_cast<int64_t>(f) + rel;
    if (a < 0 || static_cast<size_t>(a) > len) return false;
    *at = static_cast<size_t>(a);
    return true;
}
bool arr(const Layout& L, const Bytes& b, size_t f, size_t* at, uint32_t* n) { return arr(L, b.data(), b.size(), f, at, n); }
void set_arr(const Layout& L, Bytes& b, size_t f, size_t at, uint32_t n) {
    wr32(b.data() + f, n ? static_cast<uint32_t>(static_cast<int64_t>(at) - static_cast<int64_t>(f)) : 0u);
    wr32(b.data() + f + L.blob_count, n);
}
// Reserves `size` zero bytes at the end, aligned; returns where.
size_t reserve(Bytes& b, size_t size, size_t align) {
    size_t o = b.size();
    o = (o + align - 1) / align * align;
    b.resize(o + size);
    return o;
}
// Kiln's kinds -> the build's numbers (keen::KnowledgeType, KnowledgeQueryDataType, CompareOperator, by name)
uint8_t knowledge_type(const Layout& L, uint8_t kind) {
    return kind == kCounter ? L.kt_counter : kind == kFlags ? L.kt_flags : L.kt_bool;
}
uint8_t query_type(const Layout& L, uint8_t kind) {
    return kind == kQueryBool ? L.qt_bool : kind == kQueryCount ? L.qt_count : kind == kQueryFlag ? L.qt_flag : L.qt_extern;
}
uint8_t compare_op(const Layout& L, uint8_t kind) {
    return kind == kCmpLess ? L.cmp_less : kind == kCmpEquals ? L.cmp_equals : L.cmp_greater;
}
// the build's numbers -> Kiln's kinds (put_query's inverse); false for a number with none of the names
bool kind_of(uint8_t v, std::initializer_list<std::pair<uint8_t, uint8_t>> names, uint8_t* kind) {
    for (const auto& [game, kiln] : names)
        if (v == game) {
            *kind = kiln;
            return true;
        }
    return false;
}
void put_query(const Layout& L, uint8_t* p, const Query& q) {
    std::memset(p, 0, L.query_size);
    wr32(p + L.q_id, q.id);
    wr32(p + L.q_value, q.value);
    p[L.q_cmp] = compare_op(L, q.cmp);
    p[L.q_type] = query_type(L, q.type);
    p[L.q_explicit] = q.explicit_player;
}

// Points the array field `f` at a copy with room for `extra` more elements (zeroed at the end of the copy). Inner
// BlobArrays / BlobStrings of the moved elements (`inner`: their offsets in the element) keep their targets.
bool grow_array(const Layout& L, Bytes& b, size_t f, uint32_t extra, size_t stride, const std::vector<size_t>& inner,
                size_t* new_at, uint32_t* old_n, std::string* err) {
    size_t at = 0;
    uint32_t n = 0;
    if (!arr(L, b, f, &at, &n) || at + static_cast<uint64_t>(n) * stride > b.size()) {
        *err = "an array of the resource does not read";
        return false;
    }
    const size_t to = reserve(b, (n + static_cast<size_t>(extra)) * stride, 4);
    if (n) std::memcpy(b.data() + to, b.data() + at, n * stride);
    for (uint32_t i = 0; i < n; ++i)
        for (size_t o : inner) {
            uint8_t* field = b.data() + to + i * stride + o;
            const int32_t rel = static_cast<int32_t>(rd32(field));
            if (rel) wr32(field, static_cast<uint32_t>(rel + static_cast<int64_t>(at) - static_cast<int64_t>(to)));
        }
    set_arr(L, b, f, to, n + extra);
    *new_at = to;
    *old_n = n;
    return true;
}

char hexd(unsigned v) { return "0123456789abcdef"[v & 15]; }

// ---- SHA-1 (uuid5 only) ---------------------------------------------------------------------------------------------
void sha1(const uint8_t* data, size_t len, uint8_t out[20]) {
    uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
    Bytes m(data, data + len);
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    const uint64_t bits = static_cast<uint64_t>(len) * 8;
    for (int i = 7; i >= 0; --i) m.push_back(static_cast<uint8_t>(bits >> (i * 8)));
    auto rol = [](uint32_t v, int s) { return (v << s) | (v >> (32 - s)); };
    for (size_t o = 0; o < m.size(); o += 64) {
        uint32_t w[80];
        for (int i = 0; i < 16; ++i)
            w[i] = (uint32_t{m[o + i * 4]} << 24) | (uint32_t{m[o + i * 4 + 1]} << 16) | (uint32_t{m[o + i * 4 + 2]} << 8) |
                   m[o + i * 4 + 3];
        for (int i = 16; i < 80; ++i) w[i] = rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
        uint32_t a = h[0], c1 = h[1], c = h[2], d = h[3], e = h[4];
        for (int i = 0; i < 80; ++i) {
            uint32_t f, k;
            if (i < 20) f = (c1 & c) | (~c1 & d), k = 0x5A827999u;
            else if (i < 40) f = c1 ^ c ^ d, k = 0x6ED9EBA1u;
            else if (i < 60) f = (c1 & c) | (c1 & d) | (c & d), k = 0x8F1BBCDCu;
            else f = c1 ^ c ^ d, k = 0xCA62C1D6u;
            const uint32_t t = rol(a, 5) + f + e + k + w[i];
            e = d, d = c, c = rol(c1, 30), c1 = a, a = t;
        }
        h[0] += a, h[1] += c1, h[2] += c, h[3] += d, h[4] += e;
    }
    for (int i = 0; i < 5; ++i)
        for (int j = 0; j < 4; ++j) out[i * 4 + j] = static_cast<uint8_t>(h[i] >> (24 - j * 8));
}

void swap_order(const uint8_t in[16], uint8_t out[16]) {  // network order <-> .NET order
    static constexpr int map[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
    for (int i = 0; i < 16; ++i) out[i] = in[map[i]];
}

}  // namespace

bool Guid::zero() const {
    for (uint8_t x : b)
        if (x) return false;
    return true;
}
bool Guid::operator==(const Guid& o) const { return std::memcmp(b, o.b, 16) == 0; }

uint32_t fnv1a(const void* p, size_t n) {
    uint32_t h = 0x811c9dc5u;
    const auto* c = static_cast<const uint8_t*>(p);
    for (size_t i = 0; i < n; ++i) h = (h ^ c[i]) * 0x01000193u;
    return h;
}

bool parse_guid(const std::string& t, Guid* out) {
    if (t.size() != 36 || t[8] != '-' || t[13] != '-' || t[18] != '-' || t[23] != '-') return false;
    uint8_t net[16];
    int k = 0;
    for (size_t i = 0; i < 36 && k < 16;) {
        if (t[i] == '-') {
            ++i;
            continue;
        }
        auto dig = [](char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
        const int a = dig(t[i]), b = dig(t[i + 1]);
        if (a < 0 || b < 0) return false;
        net[k++] = static_cast<uint8_t>(a * 16 + b);
        i += 2;
    }
    if (k != 16) return false;
    swap_order(net, out->b);
    return true;
}

std::string guid_text(const Guid& g) {
    uint8_t net[16];
    swap_order(g.b, net);
    std::string s;
    for (int i = 0; i < 16; ++i) {
        if (i == 4 || i == 6 || i == 8 || i == 10) s.push_back('-');
        s.push_back(hexd(net[i] >> 4));
        s.push_back(hexd(net[i]));
    }
    return s;
}

Guid uuid5(const Guid& ns, const std::string& name) {
    Bytes in(16 + name.size());
    swap_order(ns.b, in.data());
    if (!name.empty()) std::memcpy(in.data() + 16, name.data(), name.size());
    uint8_t d[20];
    sha1(in.data(), in.size(), d);
    d[6] = static_cast<uint8_t>((d[6] & 0x0f) | 0x50);
    d[8] = static_cast<uint8_t>((d[8] & 0x3f) | 0x80);
    Guid g;
    swap_order(d, g.b);
    return g;
}

// ---- the layout (questbuild.h) -------------------------------------------------------------------------------------
namespace {
constexpr uint32_t kQueryUsers = kPartJournal | kPartNpcs | kPartTemplates | kPartLines;
constexpr uint32_t kAllParts =
    kPartKnowledge | kPartJournal | kPartNpcs | kPartTemplates | kPartLines | kPartQueries | kPartEvents | kPartItems;
constexpr const char* kPartNames[kLayoutParts] = {"knowledge", "journal", "NPC roster", "template", "dialogue line", "knowledge query",
                                                  "dialogue event", "item knowledge"};

// What Kiln reads or writes at a field, checked against the size the build gives it: a byte (the low byte of a
// little-endian field; the objects Kiln writes are zero-filled), a u32 or f32, a BlobArray / BlobString header, a
// KnowledgeQueryData, a 16-byte GUID or object reference, or nothing (a struct Kiln only offsets into).
enum Width : uint8_t { kAny, kByte, kWord, kBlob, kQueryData, kRef };
struct ConstRow { uint32_t parts; const char* name; uint32_t Layout::* out; };
struct SizeRow { uint32_t parts; const char* type; uint32_t Layout::* out; };
struct FieldRow { uint32_t parts; const char* type; const char* field; Width width; uint32_t Layout::* out; };
struct BaseRow { uint32_t parts; const char* type; const char* base; };
struct EnumRow { uint32_t parts; const char* type; const char* name; uint8_t Layout::* out; };

// tests/quest_layout_types_test.py reads these five tables and proves every name on each supported build's static exe.
const ConstRow kConstRows[] = {
    // every part with a BlobArray or BlobString; the dialogue events (flat records in the event queue) have none
    {kAllParts & ~kPartEvents, "quests/blob.count", &Layout::blob_count},
};
const SizeRow kSizeRows[] = {
    {kQueryUsers, "keen::KnowledgeQueryData", &Layout::query_size},
    {kPartKnowledge, "keen::GameKnowledgeResource", &Layout::know_size},
    {kPartKnowledge | kPartItems, "keen::StaticHashMapEntry", &Layout::bucket_size},
    {kPartKnowledge, "keen::KnowledgeId", &Layout::key_size},
    {kPartKnowledge, "keen::WorldKnowledgeObjectResource", &Layout::world_obj},
    {kPartKnowledge, "keen::PlayerKnowledgeObjectResource", &Layout::player_obj},
    {kPartJournal, "keen::JournalRegistryResource", &Layout::journal_size},
    {kPartJournal, "keen::JournalQuestResource", &Layout::quest_size},
    {kPartJournal, "keen::JournalEntryResource", &Layout::step_size},
    {kPartJournal, "keen::QuestRewardResource", &Layout::reward_size},
    {kPartNpcs, "keen::NpcResource", &Layout::npc_size},
    {kPartTemplates, "keen::ecs::TemplateResource", &Layout::tpl_size},
    {kPartTemplates, "keen::ecs::NpcDialog", &Layout::dialog_size},
    {kPartLines, "keen::NpcDialogInitLineResource", &Layout::init_size},
    {kPartLines, "keen::NpcDialogTransitionLineResource", &Layout::transition_size},
    {kPartLines, "keen::NpcDialogFarewellResource", &Layout::farewell_size},
    {kPartLines, "keen::NpcDialogOptionResource", &Layout::option_size},
    {kPartLines, "keen::KnowledgeUnlockOperation", &Layout::op_size},
    {kPartLines, "keen::LocaTagId", &Layout::body_size},
    {kPartLines, "keen::ObjectReference<keen::VoiceoverResource>", &Layout::voiceover_size},
    {kPartQueries, "keen::GameKnowledgeQueryResource", &Layout::qres_size},
    {kPartEvents, "keen::ecs::ServerSelectDialogOptionEvent", &Layout::ev_size},
    {kPartItems, "keen::ItemKnowledgeResource", &Layout::items_size},
    {kPartItems, "keen::ItemId", &Layout::item_key_size},
    {kPartItems, "keen::ItemKnowledge", &Layout::item_row},
};
const FieldRow kFieldRows[] = {
    {kQueryUsers, "keen::KnowledgeQueryData", "knowledgeOrQueryId", kWord, &Layout::q_id},
    {kQueryUsers, "keen::KnowledgeQueryData", "compareValue", kWord, &Layout::q_value},
    {kQueryUsers, "keen::KnowledgeQueryData", "compareOperator", kByte, &Layout::q_cmp},
    {kQueryUsers, "keen::KnowledgeQueryData", "type", kByte, &Layout::q_type},
    {kQueryUsers, "keen::KnowledgeQueryData", "isExplicitPlayerKnowledgeQuery", kByte, &Layout::q_explicit},
    {kPartKnowledge, "keen::GameKnowledgeResource", "worldKnowledge", kAny, &Layout::know_world},
    {kPartKnowledge, "keen::GameKnowledgeResource", "playerKnowledge", kAny, &Layout::know_player},
    {kPartKnowledge, "keen::WorldKnowledgeMap", "entries", kBlob, &Layout::map_entries},
    {kPartKnowledge, "keen::WorldKnowledgeMap", "keys", kBlob, &Layout::map_keys},
    {kPartKnowledge, "keen::WorldKnowledgeMap", "values", kBlob, &Layout::map_values},
    {kPartKnowledge, "keen::PlayerKnowledgeMap", "entries", kBlob, &Layout::pmap_entries},
    {kPartKnowledge, "keen::PlayerKnowledgeMap", "keys", kBlob, &Layout::pmap_keys},
    {kPartKnowledge, "keen::PlayerKnowledgeMap", "values", kBlob, &Layout::pmap_values},
    {kPartKnowledge | kPartItems, "keen::StaticHashMapEntry", "start", kWord, &Layout::bucket_start},
    {kPartKnowledge | kPartItems, "keen::StaticHashMapEntry", "count", kWord, &Layout::bucket_count},
    {kPartKnowledge, "keen::KnowledgeObjectResource", "id", kWord, &Layout::obj_id},
    {kPartKnowledge, "keen::KnowledgeObjectResource", "sendToAnalytics", kByte, &Layout::obj_analytics},
    {kPartKnowledge, "keen::KnowledgeObjectResource", "hasOptionalPlayerProgression", kByte, &Layout::obj_twin},
    {kPartKnowledge, "keen::KnowledgeObjectResource", "isPlayerKnowledge", kByte, &Layout::obj_is_player},
    {kPartKnowledge, "keen::KnowledgeObjectResource", "type", kByte, &Layout::obj_type},
    {kPartKnowledge, "keen::KnowledgeObjectResource", "expectedFlags", kWord, &Layout::obj_flags},
    {kPartKnowledge, "keen::PlayerKnowledgeObjectResource", "isAdditionalPlayerKnowledgePerFlag", kByte, &Layout::obj_per_flag},
    {kPartKnowledge, "keen::PlayerKnowledgeObjectResource", "experienceGainId", kWord, &Layout::obj_xp},
    {kPartKnowledge, "keen::PlayerKnowledgeObjectResource", "unlockedSkillPoints", kByte, &Layout::obj_skill_points},
    {kPartJournal, "keen::JournalRegistryResource", "quests", kBlob, &Layout::journal_quests},
    {kPartJournal, "keen::JournalCollectionResource", "entryId", kWord, &Layout::quest_entry_id},
    {kPartJournal, "keen::JournalCollectionResource", "loreCategory", kWord, &Layout::quest_lore},
    {kPartJournal, "keen::JournalCollectionResource", "name", kWord, &Layout::quest_name},
    {kPartJournal, "keen::JournalCollectionResource", "referencedDocumentName", kWord, &Layout::quest_document},
    {kPartJournal, "keen::JournalCollectionResource", "priority", kWord, &Layout::quest_priority},
    {kPartJournal, "keen::JournalCollectionResource", "isTutorial", kByte, &Layout::quest_tutorial},
    {kPartJournal, "keen::JournalCollectionResource", "entries", kBlob, &Layout::quest_entries},
    {kPartJournal, "keen::JournalQuestResource", "source", kByte, &Layout::quest_source},
    {kPartJournal, "keen::JournalQuestResource", "type", kByte, &Layout::quest_type},
    {kPartJournal, "keen::JournalQuestResource", "isMainQuest", kByte, &Layout::quest_main},
    {kPartJournal, "keen::JournalQuestResource", "unlockForAllPlayers", kByte, &Layout::quest_all_players},
    {kPartJournal, "keen::JournalQuestResource", "rewards", kBlob, &Layout::quest_rewards},
    {kPartJournal, "keen::JournalEntryResource", "entryId", kWord, &Layout::step_entry_id},
    {kPartJournal, "keen::JournalEntryResource", "name", kWord, &Layout::step_name},
    {kPartJournal, "keen::JournalEntryResource", "text", kWord, &Layout::step_text},
    {kPartJournal, "keen::JournalEntryResource", "mapMarkerReference", kWord, &Layout::step_marker},
    {kPartJournal, "keen::JournalEntryResource", "knowledgeRequirement", kQueryData, &Layout::step_visible},
    {kPartJournal, "keen::JournalEntryResource", "completionRequirement", kQueryData, &Layout::step_done},
    {kPartJournal, "keen::JournalEntryResource", "progressStepsRequirement", kBlob, &Layout::step_progress},
    {kPartJournal, "keen::JournalEntryResource", "voiceover", kRef, &Layout::step_voiceover},
    {kPartJournal, "keen::JournalEntryResource", "itemIconId", kWord, &Layout::step_icon},
    {kPartJournal, "keen::JournalEntryResource", "recommendedLevel", kByte, &Layout::step_level},
    {kPartJournal, "keen::QuestRewardResource", "itemId", kWord, &Layout::reward_item},
    {kPartJournal, "keen::QuestRewardResource", "experienceValueId", kWord, &Layout::reward_xp},
    {kPartNpcs, "keen::NpcCollection", "npcs", kBlob, &Layout::npcs_array},
    {kPartNpcs, "keen::NpcResource", "id", kWord, &Layout::npc_id},
    {kPartNpcs, "keen::NpcResource", "name", kWord, &Layout::npc_name},
    {kPartNpcs, "keen::NpcResource", "isCraftingAssistant", kByte, &Layout::npc_assistant},
    {kPartNpcs, "keen::NpcResource", "npcRoamingRange", kWord, &Layout::npc_roaming},
    {kPartNpcs, "keen::NpcResource", "unlockRequirement", kQueryData, &Layout::npc_unlock},
    {kPartNpcs, "keen::NpcResource", "workshopId", kWord, &Layout::npc_workshop},
    {kPartNpcs, "keen::NpcResource", "workshopLabel", kWord, &Layout::npc_workshop_label},
    {kPartNpcs, "keen::NpcResource", "itemId", kWord, &Layout::npc_item},
    {kPartNpcs, "keen::NpcResource", "itemRef", kRef, &Layout::npc_item_ref},
    {kPartNpcs, "keen::NpcResource", "debugName", kBlob, &Layout::npc_debug_name},
    {kPartTemplates, "keen::ecs::TemplateResource", "name", kBlob, &Layout::tpl_name},
    {kPartTemplates, "keen::ecs::TemplateResource", "components", kBlob, &Layout::tpl_components},
    {kPartTemplates, "keen::ecs::ActiveNpcState", "npcId", kWord, &Layout::active_npc_id},
    {kPartTemplates, "keen::ecs::LocaTagComponent", "locaTag", kRef, &Layout::loca_tag},
    {kPartTemplates, "keen::ecs::Crafting", "workshop", kRef, &Layout::craft_workshop},
    {kPartTemplates, "keen::ecs::Crafting", "workshopId", kWord, &Layout::craft_workshop_id},
    {kPartTemplates, "keen::ecs::MapMarker", "markerId", kRef, &Layout::marker_id},
    {kPartTemplates, "keen::ecs::RuntimeMapMarkerUnlockRequirements", "hintStateQuery", kQueryData, &Layout::req_hint},
    {kPartTemplates, "keen::ecs::RuntimeMapMarkerUnlockRequirements", "visibleStateQuery", kQueryData, &Layout::req_visible},
    {kPartTemplates, "keen::ecs::RuntimeMapMarkerUnlockRequirements", "completedStateQuery", kQueryData, &Layout::req_completed},
    {kPartTemplates, "keen::ecs::NpcDialog", "dialogResource", kAny, &Layout::dialog_resource},
    {kPartTemplates, "keen::NpcDialogResource", "headline", kWord, &Layout::dlg_headline},
    {kPartTemplates, "keen::NpcDialogResource", "initLines", kBlob, &Layout::dlg_init},
    {kPartTemplates, "keen::NpcDialogResource", "transitionLines", kBlob, &Layout::dlg_transition},
    {kPartTemplates, "keen::NpcDialogResource", "farewellLines", kBlob, &Layout::dlg_farewell},
    {kPartTemplates, "keen::NpcDialogResource", "dialogOptions", kBlob, &Layout::dlg_options},
    {kPartLines, "keen::NpcDialogOptionResourceBase", "optionId", kWord, &Layout::line_id},
    {kPartLines, "keen::NpcDialogOptionResourceBase", "overrideSequence", kByte, &Layout::line_override},
    {kPartLines, "keen::NpcDialogOptionResourceBase", "sequence", kRef, &Layout::line_sequence},
    {kPartLines, "keen::NpcDialogOptionResourceBase", "knowledgeUnlockOperations", kBlob, &Layout::line_ops},
    {kPartLines, "keen::NpcDialogOptionResourceBase", "knowledgeRequirement", kQueryData, &Layout::line_requirement},
    {kPartLines, "keen::NpcDialogOptionResourceBase", "bodyTexts", kBlob, &Layout::line_bodies},
    {kPartLines, "keen::NpcDialogOptionResourceBase", "voiceovers", kBlob, &Layout::line_voiceovers},
    {kPartLines, "keen::NpcDialogOptionResourceBase", "uiHintType", kByte, &Layout::line_hint},
    {kPartLines, "keen::NpcDialogOptionResourceBase", "dialogStartAction", kByte, &Layout::line_start},
    {kPartLines, "keen::NpcDialogOptionResourceBase", "dialogEndAction", kByte, &Layout::line_end},
    {kPartLines, "keen::NpcDialogInitLineResource", "isWakeup", kByte, &Layout::init_wakeup},
    {kPartLines, "keen::NpcDialogOptionResource", "optionText", kWord, &Layout::option_text},
    {kPartLines, "keen::KnowledgeUnlockOperation", "knowledgeId", kWord, &Layout::op_id},
    {kPartLines, "keen::KnowledgeUnlockOperation", "type", kByte, &Layout::op_type},
    {kPartLines, "keen::KnowledgeUnlockOperation", "value", kWord, &Layout::op_value},
    {kPartQueries, "keen::GameKnowledgeQueryResourceDb", "queries", kBlob, &Layout::qdb_queries},
    {kPartQueries, "keen::GameKnowledgeQueryResourceBase", "name", kBlob, &Layout::qres_name},
    {kPartQueries, "keen::GameKnowledgeQueryResourceBase", "queryId", kWord, &Layout::qres_id},
    {kPartQueries, "keen::GameKnowledgeQueryResourceBase", "queryIndex", kWord, &Layout::qres_index},
    {kPartQueries, "keen::GameKnowledgeQueryResourceBase", "type", kByte, &Layout::qres_type},
    {kPartQueries, "keen::GameKnowledgeQueryResourceBase", "isPlayerQuery", kByte, &Layout::qres_player},
    {kPartQueries, "keen::GameKnowledgeQueryResource", "knowledgeId", kWord, &Layout::qres_knowledge},
    {kPartEvents, "keen::ecs::ServerSelectDialogOptionEvent", "npcEntity", kWord, &Layout::ev_npc},
    {kPartEvents, "keen::ecs::ServerSelectDialogOptionEvent", "playerEntity", kWord, &Layout::ev_player},
    {kPartEvents, "keen::ecs::ServerSelectDialogOptionEvent", "selectedOptionId", kWord, &Layout::ev_option},
    {kPartEvents, "keen::ecs::ServerSelectDialogOptionEvent", "type", kByte, &Layout::ev_type},
    {kPartItems, "keen::ItemKnowledgeResource", "entries", kBlob, &Layout::items_entries},
    {kPartItems, "keen::ItemKnowledgeResource", "keys", kBlob, &Layout::items_keys},
    {kPartItems, "keen::ItemKnowledgeResource", "values", kBlob, &Layout::items_values},
    {kPartItems, "keen::ItemKnowledge", "itemId", kWord, &Layout::item_id},
    {kPartItems, "keen::ItemKnowledge", "lockedKnowledgeMask", kByte, &Layout::item_locked},
};
// The derived types whose base fields Kiln reads by the base's name: the base must still be theirs.
const BaseRow kBaseRows[] = {
    {kPartKnowledge, "keen::WorldKnowledgeObjectResource", "keen::KnowledgeObjectResource"},
    {kPartKnowledge, "keen::PlayerKnowledgeObjectResource", "keen::KnowledgeObjectResource"},
    {kPartJournal, "keen::JournalQuestResource", "keen::JournalCollectionResource"},
    {kPartLines, "keen::NpcDialogInitLineResource", "keen::NpcDialogOptionResourceBase"},
    {kPartLines, "keen::NpcDialogTransitionLineResource", "keen::NpcDialogOptionResourceBase"},
    {kPartLines, "keen::NpcDialogFarewellResource", "keen::NpcDialogOptionResourceBase"},
    {kPartLines, "keen::NpcDialogOptionResource", "keen::NpcDialogOptionResourceBase"},
    {kPartQueries, "keen::GameKnowledgeQueryResource", "keen::GameKnowledgeQueryResourceBase"},
};
const EnumRow kEnumRows[] = {
    {kPartKnowledge | kPartLines, "keen::KnowledgeType", "Bool", &Layout::kt_bool},
    {kPartKnowledge | kPartLines, "keen::KnowledgeType", "Counter", &Layout::kt_counter},
    {kPartKnowledge | kPartLines, "keen::KnowledgeType", "Flags", &Layout::kt_flags},
    {kQueryUsers, "keen::KnowledgeQueryDataType", "Extern", &Layout::qt_extern},
    {kQueryUsers, "keen::KnowledgeQueryDataType", "SimpleBool", &Layout::qt_bool},
    {kQueryUsers, "keen::KnowledgeQueryDataType", "SimpleCount", &Layout::qt_count},
    {kQueryUsers, "keen::KnowledgeQueryDataType", "SimpleFlag", &Layout::qt_flag},
    {kQueryUsers, "keen::CompareOperator", "GreaterThan", &Layout::cmp_greater},
    {kQueryUsers, "keen::CompareOperator", "LessThan", &Layout::cmp_less},
    {kQueryUsers, "keen::CompareOperator", "Equals", &Layout::cmp_equals},
    {kPartItems, "keen::ItemKnowledgeFlag", "Inspected", &Layout::item_inspected},
};

void miss(Layout* l, uint32_t parts, const std::string& why) {
    for (int i = 0; i < kLayoutParts; ++i)
        if ((parts & (1u << i)) && (l->ok & (1u << i))) {
            l->ok &= ~(1u << i);
            l->why[i] = why;
        }
}
bool width_ok(Width w, uint32_t size, const Layout& l) {
    switch (w) {
    case kByte: return size >= sizeof(uint8_t);
    case kWord: return size == sizeof(uint32_t);
    case kBlob: return size >= l.blob_count + sizeof(uint32_t);
    case kQueryData: return l.query_size && size == l.query_size;
    case kRef: return size == sizeof(Guid);
    default: return true;
    }
}

std::mutex g_layout_mu;
std::vector<std::unique_ptr<const Layout>> g_layouts;  // kept: readers hold references to the one they were given
std::atomic<const Layout*> g_layout{nullptr};
}  // namespace

std::string Layout::refusal(uint32_t parts) const {
    for (int i = 0; i < kLayoutParts; ++i)
        if ((parts & (1u << i)) && !(ok & (1u << i)))
            return std::string("the game's ") + kPartNames[i] + " layout does not read on this build (" + why[i] + ")";
    return {};
}

bool resolve_layout(const LayoutSource& src, Layout* out) {
    Layout l;
    l.ok = kAllParts;
    if (!src.field || !src.size || !src.base || !src.value || !src.constant) {
        miss(&l, kAllParts, "the game's type registry is not available");
        *out = l;
        return false;
    }
    for (const ConstRow& r : kConstRows) {
        int64_t v = -1;
        // a BlobArray header's count: after its offset (a u32), at most a u64 further
        if (!src.constant(r.name, &v) || v < static_cast<int64_t>(sizeof(uint32_t)) || v > static_cast<int64_t>(sizeof(uint64_t)))
            miss(&l, r.parts, std::string("sigdb ") + r.name + " is not resolved");
        else
            l.*r.out = static_cast<uint32_t>(v);
    }
    for (const SizeRow& r : kSizeRows) {
        const uint32_t s = src.size(r.type);
        if (!s) miss(&l, r.parts, std::string(r.type) + " is missing");
        l.*r.out = s;
    }
    for (const FieldRow& r : kFieldRows) {
        uint64_t at = 0;
        uint32_t size = 0;
        if (!src.field(r.type, r.field, &at, &size)) {
            miss(&l, r.parts, std::string(r.type) + "." + r.field + " is missing");
            continue;
        }
        if (!width_ok(r.width, size, l) || at > (1u << 20)) {
            miss(&l, r.parts, std::string(r.type) + "." + r.field + " is " + std::to_string(size) + " bytes, not what Kiln reads there");
            continue;
        }
        l.*r.out = static_cast<uint32_t>(at);
    }
    for (const BaseRow& r : kBaseRows)
        if (src.base(r.type) != r.base) miss(&l, r.parts, std::string(r.type) + " no longer derives from " + r.base);
    for (const EnumRow& r : kEnumRows) {
        const int64_t v = src.value(r.type, r.name);
        if (v < 0 || v > UINT8_MAX) miss(&l, r.parts, std::string(r.type) + "::" + r.name + " is missing");
        else l.*r.out = static_cast<uint8_t>(v);
    }
    // the shapes Kiln reads as one: both maps alike, the u32 keys, the bodies' LocaTagIds, the voice-overs' references
    if (l.map_entries != l.pmap_entries || l.map_keys != l.pmap_keys || l.map_values != l.pmap_values)
        miss(&l, kPartKnowledge, "keen::WorldKnowledgeMap and keen::PlayerKnowledgeMap differ");
    if (l.key_size != sizeof(uint32_t)) miss(&l, kPartKnowledge, "keen::KnowledgeId is not a u32");
    if (l.body_size != sizeof(uint32_t)) miss(&l, kPartLines, "keen::LocaTagId is not a u32");
    if (l.voiceover_size != sizeof(Guid)) miss(&l, kPartLines, "a voice-over reference is not a 16-byte GUID");
    // the item knowledge rows Kiln writes: a u32 key, the id and the lock mask inside the row, Inspected a bit of that byte
    if (l.item_key_size != sizeof(uint32_t)) miss(&l, kPartItems, "keen::ItemId is not a u32");
    if (l.item_id + sizeof(uint32_t) > l.item_row || l.item_locked >= l.item_row)
        miss(&l, kPartItems, "keen::ItemKnowledge does not hold its itemId and lockedKnowledgeMask");
    if (l.item_inspected >= 8) miss(&l, kPartItems, "keen::ItemKnowledgeFlag::Inspected is not a bit of an 8-bit mask");
    *out = l;
    return l.ok == kAllParts;
}

void set_layout(const Layout& layout) {
    std::lock_guard lock(g_layout_mu);
    g_layouts.push_back(std::make_unique<const Layout>(layout));
    g_layout.store(g_layouts.back().get(), std::memory_order_release);
}
bool layout_set() { return g_layout.load(std::memory_order_acquire) != nullptr; }
const Layout& layout() {
    static const Layout none = [] {
        Layout l;
        for (std::string& w : l.why) w = "not read yet";
        return l;
    }();
    const Layout* l = g_layout.load(std::memory_order_acquire);
    return l ? *l : none;
}

bool decode_query(const Layout& L, const uint8_t* p, Query* out) {
    if (!L.query_ok() || !p) return false;
    Query q;
    q.id = rd32(p + L.q_id);
    q.value = rd32(p + L.q_value);
    q.explicit_player = p[L.q_explicit];
    if (!kind_of(p[L.q_cmp], {{L.cmp_greater, kCmpGreater}, {L.cmp_less, kCmpLess}, {L.cmp_equals, kCmpEquals}}, &q.cmp) ||
        !kind_of(p[L.q_type], {{L.qt_extern, kQueryExtern}, {L.qt_bool, kQueryBool}, {L.qt_count, kQueryCount}, {L.qt_flag, kQueryFlag}},
                 &q.type))
        return false;
    *out = q;
    return true;
}

bool encode_query(const Layout& L, const Query& q, uint8_t* out, size_t cap) {
    if (!L.query_ok() || !out || L.query_size > cap || q.cmp > kCmpEquals || q.type > kQueryFlag) return false;
    put_query(L, out, q);
    return true;
}

int game_resource(size_t count, const std::function<bool(size_t)>& is_new, size_t* games) {
    int at = -1;
    size_t n = 0;
    for (size_t i = 0; i < count; ++i)
        if (!is_new(i)) {
            ++n;
            at = static_cast<int>(i);
        }
    if (games) *games = n;
    return n == 1 ? at : -1;
}

// ---- knowledge -----------------------------------------------------------------------------------------------------
namespace {
struct MapView {
    size_t buckets = 0, keys = 0, values = 0;
    uint32_t nb = 0, nk = 0, nv = 0;
};
// One StaticHashMap of the game's (buckets keen::StaticHashMapEntry, u32 keys, values of `stride` bytes that hold their
// key at `key_at`): its three BlobArray fields from the map's base. The knowledge maps and the item knowledge map.
struct Shape {
    uint32_t entries = 0, keys = 0, values = 0, key_size = 0, key_at = 0;
    size_t stride = 0;
    const char* name = "a knowledge map";  // for messages
};
Shape knowledge_shape(const Layout& L, size_t stride) {
    return {L.map_entries, L.map_keys, L.map_values, L.key_size, L.obj_id, stride, "a knowledge map"};
}
Shape items_shape(const Layout& L) {
    return {L.items_entries, L.items_keys, L.items_values, L.item_key_size, L.item_id, L.item_row, "the item knowledge map"};
}
bool map_view(const Layout& L, const uint8_t* b, size_t len, size_t base, const Shape& s, MapView* m) {
    if (!arr(L, b, len, base + s.entries, &m->buckets, &m->nb) || !arr(L, b, len, base + s.keys, &m->keys, &m->nk) ||
        !arr(L, b, len, base + s.values, &m->values, &m->nv))
        return false;
    if (m->nk != m->nv || !m->nb || (m->nb & (m->nb - 1))) return false;
    return m->buckets + uint64_t{m->nb} * L.bucket_size <= len && m->keys + uint64_t{m->nk} * s.key_size <= len &&
           m->values + uint64_t{m->nv} * s.stride <= len;
}
uint32_t bucket_first(const Layout& L, const uint8_t* b, const MapView& m, uint32_t i) {
    return rd32(b + m.buckets + uint64_t{i} * L.bucket_size + L.bucket_start);
}
uint32_t bucket_size(const Layout& L, const uint8_t* b, const MapView& m, uint32_t i) {
    return rd32(b + m.buckets + uint64_t{i} * L.bucket_size + L.bucket_count);
}

// Rebuilds one map: the objects in the game's order per bucket, the new ones behind them in their buckets.
bool rebuild_map(const Layout& L, Bytes& b, size_t base, const Shape& s, const std::vector<std::vector<uint8_t>>& add, std::string* err) {
    const size_t stride = s.stride;
    MapView m;
    if (!map_view(L, b.data(), b.size(), base, s, &m)) {
        *err = std::string(s.name) + " does not read";
        return false;
    }
    uint32_t nb = m.nb;
    const uint64_t total = uint64_t{m.nk} + add.size();
    while (total > nb) nb *= 2;
    struct Obj {
        uint32_t key;
        const uint8_t* value;
    };
    std::vector<std::vector<Obj>> buckets(nb);
    // the game's order: bucket by bucket; a doubled table splits buckets stably
    for (uint32_t i = 0; i < m.nb; ++i) {
        const uint32_t first = bucket_first(L, b.data(), m, i), count = bucket_size(L, b.data(), m, i);
        if (uint64_t{first} + count > m.nk) {
            *err = std::string("a bucket of ") + s.name + " points outside it";
            return false;
        }
        for (uint32_t k = first; k < first + count; ++k) {
            const uint32_t key = rd32(b.data() + m.keys + uint64_t{k} * s.key_size);
            buckets[key & (nb - 1)].push_back(Obj{key, b.data() + m.values + uint64_t{k} * stride});
        }
    }
    for (const auto& a : add) {
        const uint32_t key = rd32(a.data() + s.key_at);
        buckets[key & (nb - 1)].push_back(Obj{key, a.data()});
    }
    Bytes e(uint64_t{nb} * L.bucket_size), k(total * s.key_size), v(total * stride);
    uint32_t pos = 0;
    for (uint32_t i = 0; i < nb; ++i) {
        wr32(e.data() + uint64_t{i} * L.bucket_size + L.bucket_start, buckets[i].empty() ? 0u : pos);
        wr32(e.data() + uint64_t{i} * L.bucket_size + L.bucket_count, static_cast<uint32_t>(buckets[i].size()));
        for (const Obj& o : buckets[i]) {
            wr32(k.data() + uint64_t{pos} * s.key_size, o.key);
            std::memcpy(v.data() + uint64_t{pos} * stride, o.value, stride);
            ++pos;
        }
    }
    const size_t at_e = reserve(b, e.size(), 4);
    std::memcpy(b.data() + at_e, e.data(), e.size());
    set_arr(L, b, base + s.entries, at_e, nb);
    const size_t at_k = reserve(b, k.size(), 4);
    std::memcpy(b.data() + at_k, k.data(), k.size());
    set_arr(L, b, base + s.keys, at_k, static_cast<uint32_t>(total));
    const size_t at_v = reserve(b, v.size(), 4);
    std::memcpy(b.data() + at_v, v.data(), v.size());
    set_arr(L, b, base + s.values, at_v, static_cast<uint32_t>(total));
    return true;
}

const uint8_t* map_find(const Layout& L, const uint8_t* b, size_t len, size_t base, const Shape& s, uint32_t id) {
    MapView m;
    if (!map_view(L, b, len, base, s, &m)) return nullptr;
    const uint32_t i = id & (m.nb - 1);
    const uint32_t first = bucket_first(L, b, m, i), count = bucket_size(L, b, m, i);
    for (uint32_t k = first; k < first + count && k < m.nk; ++k)
        if (rd32(b + m.keys + uint64_t{k} * s.key_size) == id) return b + m.values + uint64_t{k} * s.stride;
    return nullptr;
}
}  // namespace

bool knowledge_counts(const uint8_t* res, size_t len, uint32_t* world, uint32_t* player) {
    const Layout& L = layout();
    if (!L.has(kPartKnowledge)) return false;
    MapView w, p;
    if (!map_view(L, res, len, L.know_world, knowledge_shape(L, L.world_obj), &w) ||
        !map_view(L, res, len, L.know_player, knowledge_shape(L, L.player_obj), &p))
        return false;
    *world = w.nk;
    *player = p.nk;
    return true;
}

const uint8_t* knowledge_find(const uint8_t* res, size_t len, bool player, uint32_t id) {
    const Layout& L = layout();
    if (!L.has(kPartKnowledge)) return nullptr;
    return map_find(L, res, len, player ? L.know_player : L.know_world, knowledge_shape(L, player ? L.player_obj : L.world_obj), id);
}

bool rebuild_knowledge(const uint8_t* res, size_t len, const std::vector<KnowledgeDef>& defs, Bytes* out, std::string* err) {
    const Layout& L = layout();
    if (!L.has(kPartKnowledge)) {
        *err = L.refusal(kPartKnowledge);
        return false;
    }
    if (len < L.know_size) {
        *err = "GameKnowledgeResource is too small";
        return false;
    }
    std::vector<std::vector<uint8_t>> world, player;
    std::map<uint32_t, const KnowledgeDef*> seen;
    for (const KnowledgeDef& d : defs) {
        if (!d.id) {
            *err = "knowledge " + d.name + ": id 0";
            return false;
        }
        auto [it, fresh] = seen.emplace(d.id, &d);
        if (!fresh) {
            char t[160];
            std::snprintf(t, sizeof t, "knowledge ids collide: %s and %s are both 0x%08x", d.name.c_str(), it->second->name.c_str(), d.id);
            *err = t;
            return false;
        }
        if ((d.world && knowledge_find(res, len, false, d.id)) || (d.player && knowledge_find(res, len, true, d.id))) {
            char t[160];
            std::snprintf(t, sizeof t, "knowledge %s: id 0x%08x is one of the game's", d.name.c_str(), d.id);
            *err = t;
            return false;
        }
        const bool twin = d.world && d.player && !d.separate;
        if (d.world) {
            std::vector<uint8_t> o(L.world_obj);
            wr32(o.data() + L.obj_id, d.id);
            o[L.obj_twin] = twin ? 1 : 0;
            o[L.obj_is_player] = 0;
            o[L.obj_type] = knowledge_type(L, d.type);
            wr32(o.data() + L.obj_flags, d.expected_flags);
            world.push_back(std::move(o));
        }
        if (d.player) {
            std::vector<uint8_t> o(L.player_obj);
            wr32(o.data() + L.obj_id, d.id);
            o[L.obj_twin] = twin ? 1 : 0;
            o[L.obj_is_player] = 1;
            o[L.obj_type] = knowledge_type(L, d.type);
            wr32(o.data() + L.obj_flags, d.separate ? d.player_flags : d.expected_flags);
            o[L.obj_per_flag] = d.per_flag;
            wr32(o.data() + L.obj_xp, d.experience_id);
            o[L.obj_skill_points] = d.skill_points;
            player.push_back(std::move(o));
        }
    }
    out->assign(res, res + len);
    return rebuild_map(L, *out, L.know_world, knowledge_shape(L, L.world_obj), world, err) &&
           rebuild_map(L, *out, L.know_player, knowledge_shape(L, L.player_obj), player, err);
}

bool compact_knowledge(Bytes* resource, size_t prefix, std::string* err) {
    const Layout& L = layout();
    if (!L.has(kPartKnowledge)) {
        *err = L.refusal(kPartKnowledge);
        return false;
    }
    Bytes& b = *resource;
    if (prefix < L.know_size || prefix > b.size()) {
        *err = "knowledge compaction prefix is outside the resource";
        return false;
    }
    struct Part { size_t field; uint32_t count; Bytes bytes; };
    std::vector<Part> parts;
    for (const auto& [base, stride] : {std::pair<size_t, size_t>{L.know_world, L.world_obj}, std::pair<size_t, size_t>{L.know_player, L.player_obj}}) {
        MapView m;
        if (!map_view(L, b.data(), b.size(), base, knowledge_shape(L, stride), &m)) {
            *err = "a knowledge map does not read for compaction";
            return false;
        }
        for (const auto& [field, at, count, width] : {
                 std::tuple{base + L.map_entries, m.buckets, m.nb, size_t{L.bucket_size}},
                 std::tuple{base + L.map_keys, m.keys, m.nk, size_t{L.key_size}},
                 std::tuple{base + L.map_values, m.values, m.nv, stride}})
            parts.push_back({field, count, Bytes(b.begin() + at, b.begin() + at + static_cast<size_t>(count) * width)});
    }
    // Other root fields and their out-of-line targets stay at their original positions in the retained prefix.
    // Stage all six arrays before trimming: neither map may still refer into a discarded previous generation.
    b.resize(prefix);
    for (const auto& part : parts) {
        const size_t at = reserve(b, part.bytes.size(), 4);
        if (!part.bytes.empty()) std::memcpy(b.data() + at, part.bytes.data(), part.bytes.size());
        set_arr(L, b, part.field, at, part.count);
    }
    return true;
}

// ---- item knowledge ------------------------------------------------------------------------------------------------
bool item_knowledge_count(const uint8_t* res, size_t len, uint32_t* rows) {
    const Layout& L = layout();
    MapView m;
    if (!L.has(kPartItems) || len < L.items_size || !map_view(L, res, len, 0, items_shape(L), &m)) return false;
    *rows = m.nk;
    return true;
}

const uint8_t* item_knowledge_find(const uint8_t* res, size_t len, uint32_t id) {
    const Layout& L = layout();
    if (!L.has(kPartItems) || len < L.items_size) return nullptr;
    return map_find(L, res, len, 0, items_shape(L), id);
}

bool rebuild_item_knowledge(const uint8_t* res, size_t len, const std::vector<uint32_t>& ids, Bytes* out, size_t* added,
                            std::string* err) {
    const Layout& L = layout();
    out->clear();
    if (added) *added = 0;
    if (!L.has(kPartItems)) {
        *err = L.refusal(kPartItems);
        return false;
    }
    MapView m;
    if (len < L.items_size || !map_view(L, res, len, 0, items_shape(L), &m)) {
        *err = "ItemKnowledgeResource does not read";
        return false;
    }
    std::set<uint32_t> seen;
    std::vector<std::vector<uint8_t>> rows;
    for (const uint32_t id : ids) {
        if (!id || !seen.insert(id).second || item_knowledge_find(res, len, id)) continue;
        // the game's most common row: Inspected locked (the backpack's "new" mark until the player looks at the item), no
        // other lock, no texts behind a lock
        std::vector<uint8_t> row(L.item_row);
        wr32(row.data() + L.item_id, id);
        row[L.item_locked] = static_cast<uint8_t>(1u << L.item_inspected);
        rows.push_back(std::move(row));
    }
    if (rows.empty()) return true;
    Bytes b(res, res + len);
    if (!rebuild_map(L, b, 0, items_shape(L), rows, err)) return false;
    *out = std::move(b);
    if (added) *added = rows.size();
    return true;
}

// ---- journal -------------------------------------------------------------------------------------------------------
bool rebuild_journal(const uint8_t* res, size_t len, const std::vector<JournalQuestDef>& quests, Bytes* out, std::string* err) {
    const Layout& L = layout();
    if (!L.has(kPartJournal)) {
        *err = L.refusal(kPartJournal);
        return false;
    }
    if (len < L.journal_size) {
        *err = "JournalRegistryResource is too small";
        return false;
    }
    out->assign(res, res + len);
    Bytes& b = *out;
    size_t at = 0;
    uint32_t n = 0;
    if (!grow_array(L, b, L.journal_quests, static_cast<uint32_t>(quests.size()), L.quest_size, {L.quest_entries, L.quest_rewards}, &at,
                    &n, err))
        return false;
    for (size_t q = 0; q < quests.size(); ++q) {
        const JournalQuestDef& d = quests[q];
        const size_t entries = d.steps.empty() ? 0 : reserve(b, d.steps.size() * L.step_size, 4);
        for (size_t s = 0; s < d.steps.size(); ++s) {
            const JournalStepDef& st = d.steps[s];
            uint8_t* e = b.data() + entries + s * L.step_size;
            wr32(e + L.step_entry_id, st.entry_id);
            wr32(e + L.step_name, st.name);
            wr32(e + L.step_text, st.text);
            wr32(e + L.step_marker, st.marker);
            put_query(L, e + L.step_visible, st.visible);
            put_query(L, e + L.step_done, st.done);
            std::memcpy(e + L.step_voiceover, st.voiceover.b, sizeof st.voiceover.b);
            wr32(e + L.step_icon, st.item_icon);
            e[L.step_level] = static_cast<uint8_t>(st.level);
            if (st.has_progress) {  // `e` is not used past this: the buffer may move
                const size_t pr = reserve(b, L.query_size, 4);
                put_query(L, b.data() + pr, st.progress);
                set_arr(L, b, entries + s * L.step_size + L.step_progress, pr, 1);
            }
        }
        const size_t f = at + (n + q) * L.quest_size;
        uint8_t* q0 = b.data() + f;
        wr32(q0 + L.quest_entry_id, d.entry_id);
        wr32(q0 + L.quest_lore, d.lore_category);
        wr32(q0 + L.quest_name, d.name);
        wr32(q0 + L.quest_document, d.document);
        wr32(q0 + L.quest_priority, d.priority);
        set_arr(L, b, f + L.quest_entries, entries, static_cast<uint32_t>(d.steps.size()));
        q0 = b.data() + f;
        q0[L.quest_source] = d.source;
        q0[L.quest_type] = d.type;
        q0[L.quest_main] = d.main;
        q0[L.quest_all_players] = d.unlock_all;
    }
    return true;
}

// ---- NPC roster ----------------------------------------------------------------------------------------------------
namespace {
// The collection's entries: false when the layout or the array does not read.
bool npc_array(const Layout& L, const uint8_t* res, size_t len, size_t* at, uint32_t* n) {
    return L.has(kPartNpcs) && arr(L, res, len, L.npcs_array, at, n) && *at + uint64_t{*n} * L.npc_size <= len;
}
}  // namespace

const uint8_t* npc_find(const uint8_t* res, size_t len, uint32_t id) {
    const Layout& L = layout();
    size_t at = 0;
    uint32_t n = 0;
    if (!npc_array(L, res, len, &at, &n)) return nullptr;
    for (uint32_t i = 0; i < n; ++i)
        if (rd32(res + at + uint64_t{i} * L.npc_size + L.npc_id) == id) return res + at + uint64_t{i} * L.npc_size;
    return nullptr;
}

uint32_t npc_count(const uint8_t* res, size_t len) {
    const Layout& L = layout();
    size_t at = 0;
    uint32_t n = 0;
    return npc_array(L, res, len, &at, &n) ? n : 0;
}

bool npc_unlock_by_name(const uint8_t* res, size_t len, const std::string& debug_name, uint32_t* out) {
    const Layout& L = layout();
    size_t at = 0;
    uint32_t n = 0;
    if (!npc_array(L, res, len, &at, &n)) return false;
    for (uint32_t i = 0; i < n; ++i) {
        const size_t e = at + size_t{i} * L.npc_size;
        size_t name = 0;
        uint32_t chars = 0;
        if (!arr(L, res, len, e + L.npc_debug_name, &name, &chars) || name + uint64_t{chars} > len) continue;
        if (chars && debug_name == std::string(reinterpret_cast<const char*>(res + name), chars)) {
            *out = rd32(res + e + L.npc_unlock + L.q_id);
            return *out != 0;
        }
    }
    return false;
}

std::vector<uint32_t> npc_ids(const uint8_t* res, size_t len) {
    const Layout& L = layout();
    std::vector<uint32_t> ids;
    size_t at = 0;
    uint32_t n = 0;
    if (!npc_array(L, res, len, &at, &n)) return ids;
    for (uint32_t i = 0; i < n; ++i) ids.push_back(rd32(res + at + uint64_t{i} * L.npc_size + L.npc_id));
    return ids;
}

bool rebuild_npcs(const uint8_t* res, size_t len, const std::vector<NpcDef>& npcs, Bytes* out, std::string* err, uint32_t max_npcs) {
    const Layout& L = layout();
    if (!L.has(kPartNpcs)) {
        *err = L.refusal(kPartNpcs);
        return false;
    }
    out->assign(res, res + len);
    Bytes& b = *out;
    size_t at = 0;
    uint32_t n = 0;
    if (!grow_array(L, b, L.npcs_array, static_cast<uint32_t>(npcs.size()), L.npc_size, {L.npc_debug_name}, &at, &n, err)) return false;
    if (max_npcs != kMaxNpcsPaged) max_npcs = kMaxNpcs;  // the two maxima there are
    if (n + npcs.size() > max_npcs) {
        char t[160];
        if (max_npcs == kMaxNpcs)
            std::snprintf(t, sizeof t, "the roster holds at most %u NPCs (a 64-bit unlock mask): %u of the game's + %zu new", max_npcs, n, npcs.size());
        else
            std::snprintf(t, sizeof t, "the roster holds at most %u NPCs (two 64-bit unlock pages): %u of the game's + %zu new", max_npcs, n,
                          npcs.size());
        *err = t;
        return false;
    }
    for (size_t i = 0; i < npcs.size(); ++i) {
        const NpcDef& d = npcs[i];
        if (npc_find(res, len, d.id)) {
            char t[160];
            std::snprintf(t, sizeof t, "NPC %s: NpcId 0x%08x is one of the game's", d.debug_name.c_str(), d.id);
            *err = t;
            return false;
        }
        const size_t f = at + (n + i) * L.npc_size;
        if (d.copy_from) {
            const uint8_t* base = npc_find(res, len, d.copy_from);
            if (!base) {
                char t[160];
                std::snprintf(t, sizeof t, "NPC %s: the base 0x%08x is not in the roster", d.debug_name.c_str(), d.copy_from);
                *err = t;
                return false;
            }
            std::memcpy(b.data() + f, base, L.npc_size);
            set_arr(L, b, f + L.npc_debug_name, 0, 0);
        }
        uint8_t* e = b.data() + f;
        wr32(e + L.npc_id, d.id);
        wr32(e + L.npc_name, d.name);
        e[L.npc_assistant] = d.assistant ? 1 : 0;
        if (d.has_roaming) wrf(e + L.npc_roaming, d.roaming);
        put_query(L, e + L.npc_unlock, d.unlock);
        if (d.has_workshop) {
            wr32(e + L.npc_workshop, d.workshop_id);
            if (d.workshop_label) wr32(e + L.npc_workshop_label, d.workshop_label);
        }
        wr32(e + L.npc_item, d.item_id);
        std::memcpy(e + L.npc_item_ref, d.item_ref.b, sizeof d.item_ref.b);
        if (!d.debug_name.empty()) {
            const size_t s = reserve(b, d.debug_name.size(), 1);
            std::memcpy(b.data() + s, d.debug_name.data(), d.debug_name.size());
            set_arr(L, b, f + L.npc_debug_name, s, static_cast<uint32_t>(d.debug_name.size()));
        }
    }
    return true;
}

// ---- templates -----------------------------------------------------------------------------------------------------
std::string template_name(const uint8_t* res, size_t len) {
    const Layout& L = layout();
    size_t at = 0;
    uint32_t n = 0;
    if (!L.has(kPartTemplates) || !arr(L, res, len, L.tpl_name, &at, &n) || !n || at + n > len) return {};
    return std::string(reinterpret_cast<const char*>(res + at), n);
}

size_t template_component(const uint8_t* res, size_t len, uint32_t type_hash, uint32_t* size) {
    const Layout& L = layout();
    size_t at = 0;
    uint32_t n = 0;
    if (!L.has(kPartTemplates) || !arr(L, res, len, L.tpl_components, &at, &n) || at + uint64_t{n} * 12 > len) return 0;
    for (uint32_t i = 0; i < n; ++i) {
        const size_t v = at + uint64_t{i} * 12;  // BlobVariant {u32 type, i32 rel (from +4), u32 size}
        if (rd32(res + v) != type_hash) continue;
        const int32_t rel = static_cast<int32_t>(rd32(res + v + 4));
        const int64_t c = static_cast<int64_t>(v) + 4 + rel;
        if (c <= 0 || static_cast<size_t>(c) >= len) return 0;
        if (size) *size = rd32(res + v + 8);
        return static_cast<size_t>(c);
    }
    return 0;
}

namespace {
// A kind of dialogue line: its element size and the field after the shared base Kiln writes `extra` into (none: 0).
struct LineKind {
    size_t stride;
    size_t extra;
    bool extra_word;  // a u32 (optionText), else a bool (isWakeup)
};
// Writes `lines` as a new array of `kind.stride` bytes per line at field `f`, behind the existing lines unless `replace`.
bool write_lines(const Layout& L, Bytes& b, size_t f, const std::vector<LineDef>& lines, const LineKind& kind, bool replace,
                 std::string* err) {
    if (lines.empty() && !replace) return true;
    size_t at = 0;
    uint32_t n = 0;
    if (replace) {
        set_arr(L, b, f, 0, 0);
    }
    const size_t stride = kind.stride;
    if (!grow_array(L, b, f, static_cast<uint32_t>(lines.size()), stride, {L.line_ops, L.line_bodies, L.line_voiceovers}, &at, &n, err))
        return false;
    for (size_t i = 0; i < lines.size(); ++i) {
        const LineDef& l = lines[i];
        if (l.bodies.empty() || l.bodies.size() > kLineMaxBodies) {
            char t[120];
            std::snprintf(t, sizeof t, "a dialogue line has %zu texts (the client needs 1 to %u)", l.bodies.size(), kLineMaxBodies);
            *err = t;
            return false;
        }
        if (l.ops.size() > 8) {
            *err = "a dialogue line has more than 8 knowledge operations (the server runs at most 8 plus \"heard\")";
            return false;
        }
        const size_t pos = at + (n + i) * stride;
        // out-of-line data first: the buffer may move
        size_t ops_at = 0, bod_at = reserve(b, l.bodies.size() * L.body_size, 4), voi_at = 0;
        std::memcpy(b.data() + bod_at, l.bodies.data(), l.bodies.size() * L.body_size);
        if (!l.ops.empty()) {
            ops_at = reserve(b, l.ops.size() * L.op_size, 4);
            for (size_t k = 0; k < l.ops.size(); ++k) {
                uint8_t* o = b.data() + ops_at + k * L.op_size;
                wr32(o + L.op_id, l.ops[k].id);
                o[L.op_type] = knowledge_type(L, l.ops[k].type);
                wr32(o + L.op_value, l.ops[k].value);
            }
        }
        voi_at = reserve(b, l.bodies.size() * L.voiceover_size, 4);
        for (size_t k = 0; k < l.bodies.size(); ++k)
            if (k < l.voiceovers.size()) std::memcpy(b.data() + voi_at + k * L.voiceover_size, l.voiceovers[k].b, sizeof l.voiceovers[k].b);
        uint8_t* e = b.data() + pos;
        wr32(e + L.line_id, l.id);
        e[L.line_override] = l.override_seq ? 1 : 0;
        std::memcpy(e + L.line_sequence, l.sequence.b, sizeof l.sequence.b);
        set_arr(L, b, pos + L.line_ops, ops_at, static_cast<uint32_t>(l.ops.size()));
        put_query(L, b.data() + pos + L.line_requirement, l.requirement);
        set_arr(L, b, pos + L.line_bodies, bod_at, static_cast<uint32_t>(l.bodies.size()));
        set_arr(L, b, pos + L.line_voiceovers, voi_at, static_cast<uint32_t>(l.bodies.size()));
        e = b.data() + pos;
        e[L.line_hint] = l.hint;
        e[L.line_start] = l.start_action;
        e[L.line_end] = l.end_action;
        if (kind.extra && kind.extra_word) wr32(e + kind.extra, l.extra);
        else if (kind.extra) e[kind.extra] = static_cast<uint8_t>(l.extra);
    }
    return true;
}
}  // namespace

bool edit_template(const uint8_t* res, size_t len, const TemplateEdit& t, Bytes* out, std::string* err) {
    const Layout& L = layout();
    const uint32_t parts = kPartTemplates | (t.dialog.any ? kPartLines : 0u);
    if (!L.has(parts)) {
        *err = L.refusal(parts);
        return false;
    }
    if (len < L.tpl_size) {
        *err = "the template is too small";
        return false;
    }
    out->assign(res, res + len);
    Bytes& b = *out;
    // a component of the template, holding at least `need` bytes (the end of the last field Kiln writes)
    auto comp = [&](uint32_t type, const char* name, size_t need) -> size_t {
        uint32_t size = 0;
        const size_t c = template_component(b.data(), b.size(), type, &size);
        if (!c || size < need || c + need > b.size()) {
            *err = std::string("the template has no ") + name + " component";
            return 0;
        }
        return c;
    };
    if (!t.new_name.empty()) {
        const size_t s = reserve(b, t.new_name.size(), 1);
        std::memcpy(b.data() + s, t.new_name.data(), t.new_name.size());
        set_arr(L, b, L.tpl_name, s, static_cast<uint32_t>(t.new_name.size()));
    }
    if (t.has_npc_id) {
        const size_t c = comp(kCompActiveNpc, "ActiveNpcState", L.active_npc_id + sizeof(uint32_t));
        if (!c) return false;
        wr32(b.data() + c + L.active_npc_id, t.npc_id);
    }
    if (t.has_loca) {
        const size_t c = comp(kCompLocaTag, "LocaTagComponent", L.loca_tag + sizeof(Guid));
        if (!c) return false;
        std::memcpy(b.data() + c + L.loca_tag, t.loca_tag.b, sizeof t.loca_tag.b);
    }
    if (t.has_workshop) {
        const size_t c = comp(kCompCrafting, "Crafting", std::max<size_t>(L.craft_workshop + sizeof(Guid), L.craft_workshop_id + sizeof(uint32_t)));
        if (!c) return false;
        if (!t.workshop_ref.zero()) std::memcpy(b.data() + c + L.craft_workshop, t.workshop_ref.b, sizeof t.workshop_ref.b);
        wr32(b.data() + c + L.craft_workshop_id, t.workshop_id);
    }
    if (t.has_marker) {
        const size_t c = comp(kCompMapMarker, "MapMarker", L.marker_id + sizeof(Guid));
        if (!c) return false;
        std::memcpy(b.data() + c + L.marker_id, t.marker_tag.b, sizeof t.marker_tag.b);
    }
    if (t.has_marker_req) {
        const size_t need = std::max({L.req_hint, L.req_visible, L.req_completed}) + size_t{L.query_size};
        const size_t c = comp(kCompMarkerReq, "RuntimeMapMarkerUnlockRequirements", need);
        if (!c) return false;
        put_query(L, b.data() + c + L.req_hint, t.marker_hint);
        put_query(L, b.data() + c + L.req_visible, t.marker_visible);
        put_query(L, b.data() + c + L.req_completed, t.marker_completed);
    }
    if (t.dialog.any) {
        const size_t c = comp(kCompNpcDialog, "NpcDialog", L.dialog_size);
        if (!c) return false;
        const size_t r = c + L.dialog_resource;
        if (t.dialog.headline) wr32(b.data() + r + L.dlg_headline, t.dialog.headline);
        if (!write_lines(L, b, r + L.dlg_init, t.dialog.init, {L.init_size, L.init_wakeup, false}, t.dialog.replace_init, err) ||
            !write_lines(L, b, r + L.dlg_transition, t.dialog.transition, {L.transition_size, 0, false}, t.dialog.replace_transition, err) ||
            !write_lines(L, b, r + L.dlg_farewell, t.dialog.farewell, {L.farewell_size, 0, false}, t.dialog.replace_farewell, err) ||
            !write_lines(L, b, r + L.dlg_options, t.dialog.options, {L.option_size, L.option_text, true}, t.dialog.replace_options, err))
            return false;
    }
    return true;
}

}  // namespace kiln::qb
