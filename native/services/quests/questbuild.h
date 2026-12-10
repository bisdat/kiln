// SPDX-License-Identifier: MIT
// Resource builders for mods' native quests and NPCs (docs/kiln/services/npcs.md, evidence docs/re/quests.md and
// docs/re/creatures.md section 7): the game's GameKnowledgeResource, JournalRegistryResource, NpcCollection and
// ecs::TemplateResource (NpcDialog, clones), rebuilt from the game's own bytes plus a mod's definitions.
//
// Portable on purpose: no Windows, no game memory, no Kiln API. kiln-quests.dll runs it at boot on the bytes the
// resource service holds; tools/kfc/tests/test_questbuild.py compiles the same code on Linux and runs it on the bytes
// tools/kfc reads from the client's files, then decodes the result with the game's reflection.
//
// A resource is one struct followed by its out-of-line data; every offset in it is self-relative, so a copy is valid
// anywhere, and growing an array needs no re-encoding: the new array goes behind the old data and the BlobArray field
// is pointed at it. The old array stays as unused bytes. The private boot publisher can compact its own known
// knowledge-map tails between packs, retaining the original prefix and all unrelated data.
#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <vector>

namespace kiln::qb {

using Bytes = std::vector<uint8_t>;

// ---- The game's layouts (since 0.2.0-dev.32.15) ---------------------------------------------------------------------
// Every offset, size and enum number of the game's quest, journal, NPC and dialogue types that the builders below and
// kiln.knowledge's readers (catalog.cpp, knowledge.cpp, questpack.cpp) use, read by name from the running build: its
// reflection (kiln.types) and one sigdb capture (quests/blob.count, from StaticWorldFind). Nothing is compiled in
// (docs/kiln/sigport.md "Game values come from the build"). The layout is in parts; a part with a name the build does not
// have is off with that name as its reason, and every builder or reader that needs it refuses with the reason.
enum LayoutPart : uint32_t {
    kPartKnowledge = 1u << 0,  // GameKnowledgeResource: the two static maps and their objects
    kPartJournal = 1u << 1,    // JournalRegistryResource: quests, steps, rewards
    kPartNpcs = 1u << 2,       // NpcCollection: the roster's entries
    kPartTemplates = 1u << 3,  // ecs::TemplateResource: its components Kiln edits (NpcDialog and the NPC's own)
    kPartLines = 1u << 4,      // the dialogue lines (NpcDialogOptionResourceBase and its four kinds)
    kPartQueries = 1u << 5,    // GameKnowledgeQueryResourceDb: the named queries
    kPartEvents = 1u << 6,     // ecs::ServerSelectDialogOptionEvent: the dialogue events kiln.knowledge reads
    kPartItems = 1u << 7,      // ItemKnowledgeResource: the item knowledge map and its rows (since 0.2.0-dev.32.36)
};
constexpr int kLayoutParts = 8;
// What the build answers. native_pack.cpp: kiln.types and api->constant; tests: a fixture of the builds' reflection.
struct LayoutSource {
    // An own field of the struct `type`: its offset and its type's size.
    std::function<bool(std::string_view type, std::string_view field, uint64_t* offset, uint32_t* size)> field;
    std::function<uint32_t(std::string_view type)> size;                          // 0: missing
    std::function<std::string(std::string_view type)> base;                       // the struct's base ("" none)
    std::function<int64_t(std::string_view type, std::string_view name)> value;   // an enum name's number, -1: missing
    std::function<bool(std::string_view name, int64_t* value)> constant;         // a sigdb constant
};
struct Layout {
    uint32_t ok = 0;          // the LayoutPart bits that resolved
    std::string why[kLayoutParts];  // by part bit index: what is missing
    bool has(uint32_t parts) const { return (ok & parts) == parts; }
    // keen::KnowledgeQueryData and its two enums read (every part that holds one is off when they do not)
    bool query_ok() const { return (ok & (kPartJournal | kPartNpcs | kPartTemplates | kPartLines)) != 0; }
    // The first missing part's reason, as a sentence for a refusal.
    std::string refusal(uint32_t parts) const;

    // BlobArray / BlobString: {i32 offset from the field, u32 count at blob_count}
    uint32_t blob_count = 0;
    // keen::KnowledgeQueryData, keen::CompareOperator, keen::KnowledgeQueryDataType
    uint32_t query_size = 0, q_id = 0, q_value = 0, q_cmp = 0, q_type = 0, q_explicit = 0;
    uint8_t cmp_greater = 0, cmp_less = 0, cmp_equals = 0, qt_extern = 0, qt_bool = 0, qt_count = 0, qt_flag = 0;
    // keen::GameKnowledgeResource, its two maps (World/PlayerKnowledgeMap: one layout) and their objects
    uint32_t know_size = 0, know_world = 0, know_player = 0;
    uint32_t map_entries = 0, map_keys = 0, map_values = 0, pmap_entries = 0, pmap_keys = 0, pmap_values = 0;
    uint32_t bucket_size = 0, bucket_start = 0, bucket_count = 0, key_size = 0;
    uint32_t world_obj = 0, player_obj = 0;
    uint32_t obj_id = 0, obj_analytics = 0, obj_twin = 0, obj_is_player = 0, obj_type = 0, obj_flags = 0;
    uint32_t obj_per_flag = 0, obj_xp = 0, obj_skill_points = 0;
    uint8_t kt_bool = 0, kt_counter = 0, kt_flags = 0;  // keen::KnowledgeType
    // keen::JournalRegistryResource, JournalQuestResource : JournalCollectionResource, JournalEntryResource, QuestRewardResource
    uint32_t journal_size = 0, journal_quests = 0;
    uint32_t quest_size = 0, quest_entry_id = 0, quest_lore = 0, quest_name = 0, quest_document = 0, quest_priority = 0,
             quest_tutorial = 0, quest_entries = 0, quest_source = 0, quest_type = 0, quest_main = 0, quest_all_players = 0,
             quest_rewards = 0;
    uint32_t step_size = 0, step_entry_id = 0, step_name = 0, step_text = 0, step_marker = 0, step_visible = 0, step_done = 0,
             step_progress = 0, step_voiceover = 0, step_icon = 0, step_level = 0;
    uint32_t reward_size = 0, reward_item = 0, reward_xp = 0;
    // keen::NpcCollection, keen::NpcResource
    uint32_t npcs_array = 0, npc_size = 0, npc_id = 0, npc_name = 0, npc_assistant = 0, npc_roaming = 0, npc_unlock = 0,
             npc_workshop = 0, npc_workshop_label = 0, npc_item = 0, npc_item_ref = 0, npc_debug_name = 0;
    // keen::ecs::TemplateResource and the components Kiln edits
    uint32_t tpl_size = 0, tpl_name = 0, tpl_components = 0;
    uint32_t active_npc_id = 0, loca_tag = 0, craft_workshop = 0, craft_workshop_id = 0, marker_id = 0, req_hint = 0,
             req_visible = 0, req_completed = 0;
    uint32_t dialog_size = 0, dialog_resource = 0;  // keen::ecs::NpcDialog
    uint32_t dlg_headline = 0, dlg_init = 0, dlg_transition = 0, dlg_farewell = 0, dlg_options = 0;  // keen::NpcDialogResource
    // the dialogue lines: keen::NpcDialogOptionResourceBase, its four kinds, keen::KnowledgeUnlockOperation
    uint32_t line_id = 0, line_override = 0, line_sequence = 0, line_ops = 0, line_requirement = 0, line_bodies = 0,
             line_voiceovers = 0, line_hint = 0, line_start = 0, line_end = 0;
    uint32_t init_size = 0, transition_size = 0, farewell_size = 0, option_size = 0, init_wakeup = 0, option_text = 0;
    uint32_t op_size = 0, op_id = 0, op_type = 0, op_value = 0, body_size = 0, voiceover_size = 0;
    // keen::GameKnowledgeQueryResourceDb, GameKnowledgeQueryResource : GameKnowledgeQueryResourceBase
    uint32_t qdb_queries = 0, qres_size = 0, qres_name = 0, qres_id = 0, qres_index = 0, qres_type = 0, qres_player = 0,
             qres_knowledge = 0;
    // keen::ecs::ServerSelectDialogOptionEvent
    uint32_t ev_size = 0, ev_npc = 0, ev_player = 0, ev_option = 0, ev_type = 0;
    // keen::ItemKnowledgeResource (a StaticHashMap ItemId -> ItemKnowledge, buckets as keen::StaticHashMapEntry above),
    // keen::ItemKnowledge, and keen::ItemKnowledgeFlag::Inspected (a bit number of ItemKnowledge.lockedKnowledgeMask)
    uint32_t items_size = 0, items_entries = 0, items_keys = 0, items_values = 0, item_key_size = 0;
    uint32_t item_row = 0, item_id = 0, item_locked = 0;
    uint8_t item_inspected = 0;
};
// Reads every part from `src`. Returns true when all of them resolved; a part that did not is off, with its reason.
bool resolve_layout(const LayoutSource& src, Layout* out);
// The layout the builders and the readers use, one per process: set once the build's answers are there (native_pack.cpp
// ensure_layout; tests: their fixture). Before that every part is off ("not read yet").
void set_layout(const Layout& layout);
bool layout_set();
const Layout& layout();

// A GUID in the game's byte order (.NET Guid.ToByteArray(): the bytes of ItemInfo.objectId).
struct Guid {
    uint8_t b[16] = {};
    bool zero() const;
    bool operator==(const Guid& o) const;
};
uint32_t fnv1a(const void* p, size_t n);
inline uint32_t fnv(const Guid& g) { return fnv1a(g.b, 16); }
bool parse_guid(const std::string& text, Guid* out);
std::string guid_text(const Guid& g);
// RFC 4122 version 5 (Python's uuid.uuid5(ns, name)): what tools/soundcook uses for cues and voice-overs.
Guid uuid5(const Guid& ns, const std::string& name);

// The type hashes (FNV-1a of the qualified names) the resources are filed under; the layouts come from the build (above).
constexpr uint32_t kTypeKnowledge = 0xbc47511cu;   // keen::GameKnowledgeResource
constexpr uint32_t kTypeJournal = 0x60b5ed8au;     // keen::JournalRegistryResource
constexpr uint32_t kTypeNpcs = 0x43ae2af5u;        // keen::NpcCollection
constexpr uint32_t kTypeTemplate = 0x39768775u;    // keen::ecs::TemplateResource
constexpr uint32_t kTypeItemKnowledge = 0xca6d44a7u;  // keen::ItemKnowledgeResource
constexpr uint32_t kCompNpcDialog = 0xa9ad90e6u;   // keen::ecs::NpcDialog
constexpr uint32_t kCompActiveNpc = 0x1a8b5909u;   // keen::ecs::ActiveNpcState
constexpr uint32_t kCompLocaTag = 0x59dc15fdu;     // keen::ecs::LocaTagComponent
constexpr uint32_t kCompCrafting = 0xad776575u;    // keen::ecs::Crafting
constexpr uint32_t kCompMapMarker = 0x8af070c5u;   // keen::ecs::MapMarker
constexpr uint32_t kCompMarkerReq = 0x3f65cd0bu;   // keen::ecs::RuntimeMapMarkerUnlockRequirements

// Kiln's own kinds (since 0.2.0-dev.32.15 not the game's numbers: put_query and the knowledge builders write the build's
// keen::KnowledgeType, KnowledgeQueryDataType and CompareOperator numbers for them, by name, through the layout).
enum : uint8_t { kBool, kCounter, kFlags };
enum : uint8_t { kQueryExtern, kQueryBool, kQueryCount, kQueryFlag };
enum : uint8_t { kCmpGreater, kCmpLess, kCmpEquals };

// A keen::KnowledgeQueryData in Kiln's kinds (put_query writes the game's)
struct Query {
    uint32_t id = 0, value = 0;
    uint8_t cmp = kCmpGreater, type = kQueryExtern, explicit_player = 0;
};
inline Query query_bool(uint32_t id) { return Query{id, 1, kCmpEquals, kQueryBool, 0}; }
inline Query query_unset(uint32_t id) { return Query{id, 0, kCmpEquals, kQueryCount, 0}; }
// The journal's counter of a step: value / target. target >= 1.
inline Query query_progress(uint32_t id, uint32_t target) { return Query{id, target - 1, kCmpGreater, kQueryCount, 0}; }
// A keen::KnowledgeQueryData of the game's data (query_size bytes at `p`) in Kiln's kinds: the game's numbers mapped back
// by name. False when the layout's query does not read or a number is none of the names Kiln knows.
bool decode_query(const Layout& L, const uint8_t* p, Query* out);
// `q` (Kiln's kinds) as the game's keen::KnowledgeQueryData into `out` (query_size bytes, at most `cap`). False when the
// layout's query does not read or a kind is none of Kiln's.
bool encode_query(const Layout& L, const Query& q, uint8_t* out, size_t cap);
// Of `count` resources of one type (kiln.assets lists the game's and the mods' new ones alike), the game's own: the index
// of the one `is_new` does not call a mod's new resource; -1 when the game has none or more than one (`games`: how many).
// A mod's new resource of the type is never taken for the game's (catalog.cpp: the query db, the GameKnowledgeResource).
int game_resource(size_t count, const std::function<bool(size_t)>& is_new, size_t* games);

// ---- GameKnowledgeResource -----------------------------------------------------------------------------------------
struct KnowledgeDef {
    uint32_t id = 0;
    uint8_t type = kBool;
    bool world = false, player = false;
    uint32_t expected_flags = 0;  // Flags: the mask of flags that exist
    uint32_t experience_id = 0;   // player objects: a BalancingRegistry XP id paid on unlock
    uint8_t skill_points = 0;     // player objects
    std::string name;             // for messages
    // A tracked item or recipe (since 0.2.0-dev.30.5, "track"): the world and the player object are separate, as the game's own are (no
    // hasOptionalPlayerProgression twin), and the player object has flags of its own and, for an item, one knowledge per flag.
    bool separate = false;
    uint32_t player_flags = 0;
    uint8_t per_flag = 0;  // isAdditionalPlayerKnowledgePerFlag
    bool item = false;     // a tracked item ("track": "pickup"): with a player object it also gets an ItemKnowledge row (below)
};
// A copy of `res` with `defs` added to the world and player static maps (bucket count kept, or doubled when the map
// would hold more than the bucket count). An id the game already has in that map is an error: nothing is built.
bool rebuild_knowledge(const uint8_t* res, size_t len, const std::vector<KnowledgeDef>& defs, Bytes* out, std::string* err);
// Keep the original input prefix and only the latest two maps. The caller must prove everything after the prefix
// consists of this publisher's appended maps: a foreign writer's resource starts a new prefix instead.
bool compact_knowledge(Bytes* resource, size_t prefix, std::string* err);
// The objects in the two static maps. The game reserves its run-time maps and change lists for 6,050 world and 11,000 player
// entries (0x99ead0).
constexpr uint32_t kReservedWorld = 6050, kReservedPlayer = 11000;
bool knowledge_counts(const uint8_t* res, size_t len, uint32_t* world, uint32_t* player);
// What the game's lookups do (0x99fee0 / 0x99fdb0): the object, or nullptr. For tests and self-checks.
const uint8_t* knowledge_find(const uint8_t* res, size_t len, bool player, uint32_t id);

// ---- ItemKnowledgeResource (since 0.2.0-dev.32.36; docs/re/content.md 8.4b) ---------------------------------------------
// The game's item knowledge rows, a StaticHashMap ItemId -> ItemKnowledge like the knowledge maps above. The client builds
// its ItemKnowledgeDatabase from these rows only, and the backpack's "new" mark reads the item's Inspected state there: an
// item without a row keeps the mark. Every row of the game locks Inspected; 3,809 of its 4,607 (27234833) lock nothing
// else, and that is the row a tracked item of a mod gets: {itemId, lockedKnowledgeMask = Inspected, no locks}.
bool item_knowledge_count(const uint8_t* res, size_t len, uint32_t* rows);
// The row of `id`, or nullptr (the game's lookup: bucket id & (buckets - 1)).
const uint8_t* item_knowledge_find(const uint8_t* res, size_t len, uint32_t id);
// A copy of `res` with that row added for each of `ids` it does not have yet (an id it has is skipped: the game's row, or
// an earlier layer's; 0 and repeats too). `added` (optional): how many rows were added; none: `out` is left empty.
bool rebuild_item_knowledge(const uint8_t* res, size_t len, const std::vector<uint32_t>& ids, Bytes* out, size_t* added,
                            std::string* err);

// ---- JournalRegistryResource ---------------------------------------------------------------------------------------
struct JournalStepDef {
    uint32_t entry_id = 0, name = 0, text = 0, marker = 0;
    Query visible, done;
    // progressStepsRequirement: one SimpleCount query shows "value / compareValue + 1" in the journal (journal_ui, client 0x30e470)
    bool has_progress = false;
    Query progress;
    Guid voiceover;
    uint32_t item_icon = 0, level = 0;
};
struct JournalQuestDef {
    uint32_t entry_id = 0, name = 0;
    uint32_t lore_category = 0;
    uint32_t document = 0;     // referencedDocumentName: every quest of the game has one
    uint32_t priority = 50;
    uint8_t source = 0, type = 2, main = 0, unlock_all = 0;
    std::vector<JournalStepDef> steps;
};
bool rebuild_journal(const uint8_t* res, size_t len, const std::vector<JournalQuestDef>& quests, Bytes* out, std::string* err);

// ---- NpcCollection -------------------------------------------------------------------------------------------------
// The game keeps the roster's unlock states in one u64, a bit per entry, and both its evaluator and its query take an
// entry's index modulo 64 (docs/re/npc-roster.md): 64 entries, the game's included. kiln.knowledge keeps a second
// page beside each NpcRegistry where its three hooks are installed (roster_core.h): then 128. The caller passes the
// runtime maximum; nothing here decides it.
constexpr uint32_t kMaxNpcs = 64;
constexpr uint32_t kMaxNpcsPaged = 128;
struct NpcDef {
    uint32_t id = 0, name = 0;
    uint32_t copy_from = 0;       // the NpcId of the game's entry to start from (preset, portrait, roaming, ...)
    bool has_roaming = false;
    float roaming = 0;
    bool assistant = false;
    Query unlock;
    uint32_t workshop_id = 0, workshop_label = 0;
    bool has_workshop = false;
    uint32_t item_id = 0;
    Guid item_ref;
    std::string debug_name;
};
// `max_npcs`: the roster's maximum on this side (kMaxNpcs, or kMaxNpcsPaged once the second page is installed); more
// entries than that, the game's included, is an error and nothing is built.
bool rebuild_npcs(const uint8_t* res, size_t len, const std::vector<NpcDef>& npcs, Bytes* out, std::string* err,
                  uint32_t max_npcs = kMaxNpcs);
// The entries of a collection (0 when it cannot be read).
uint32_t npc_count(const uint8_t* res, size_t len);
// The NpcIds of a collection, in its order (empty when it cannot be read).
std::vector<uint32_t> npc_ids(const uint8_t* res, size_t len);
// The game's roster entry by NpcId: nullptr if none.
const uint8_t* npc_find(const uint8_t* res, size_t len, uint32_t id);
// The unlock knowledge (unlockRequirement's id) of the entry whose debugName is `debug_name`: false if none, or 0.
bool npc_unlock_by_name(const uint8_t* res, size_t len, const std::string& debug_name, uint32_t* out);

// ---- ecs::TemplateResource: NpcDialog lines, clones ----------------------------------------------------------------
struct OpDef {
    uint32_t id = 0;
    uint8_t type = kBool;
    uint32_t value = 1;
};
struct LineDef {
    uint32_t id = 0;
    bool override_seq = false;
    Guid sequence;
    std::vector<OpDef> ops;
    Query requirement;
    std::vector<uint32_t> bodies;  // LocaTagIds; the client keeps at most 32 and stops the game beyond (0x460b40)
    std::vector<Guid> voiceovers;  // parallel to bodies; zero GUID = silent
    uint8_t hint = 0, start_action = 0, end_action = 0;
    uint32_t extra = 0;            // options: optionText; init lines: isWakeup (bool)
};
struct DialogEdit {
    bool any = false;
    bool replace_init = false, replace_options = false, replace_transition = false, replace_farewell = false;
    uint32_t headline = 0;
    std::vector<LineDef> init, transition, farewell, options;
};
struct TemplateEdit {
    // A clone: the base's bytes under a new name. Empty: an override of the base itself.
    std::string new_name;
    bool has_npc_id = false;
    uint32_t npc_id = 0;           // ActiveNpcState.npcId
    bool has_loca = false;
    Guid loca_tag;                 // LocaTagComponent.locaTag
    bool has_workshop = false;
    uint32_t workshop_id = 0;      // Crafting.workshopId (Crafting.workshop follows)
    Guid workshop_ref;
    bool has_marker = false;
    Guid marker_tag;               // MapMarker.markerId
    bool has_marker_req = false;
    Query marker_hint, marker_visible, marker_completed;  // RuntimeMapMarkerUnlockRequirements
    DialogEdit dialog;
};
bool edit_template(const uint8_t* res, size_t len, const TemplateEdit& edit, Bytes* out, std::string* err);
// The template's name (BlobString at +0), for name lookups.
std::string template_name(const uint8_t* res, size_t len);
// The offset of the first component of that type, 0 if none.
size_t template_component(const uint8_t* res, size_t len, uint32_t type_hash, uint32_t* size = nullptr);

}  // namespace kiln::qb
