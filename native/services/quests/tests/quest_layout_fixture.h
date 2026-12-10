// SPDX-License-Identifier: MIT
// quest_layout_fixture.h: the game's quest layouts as every supported build gives them, for the host tests only (the
// service reads them from the running build: native_pack.cpp ensure_layout). questbuild.cpp's layout tables by name;
// quest_layout_types_test.py proves each value on the 7 builds' static exes. use() sets it before a test builds.
#pragma once

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>

#include "questbuild.h"

namespace quest_fixture {

struct Field { const char* type; const char* field; uint64_t at; uint32_t size; };
struct Size { const char* type; uint32_t size; };
struct Base { const char* type; const char* base; };
struct Value { const char* type; const char* name; int64_t value; };
struct Constant { const char* name; int64_t value; };

inline constexpr Constant kConstants[] = {
    {"quests/blob.count", 4},
};
inline constexpr Size kSizes[] = {
    {"keen::KnowledgeQueryData", 12},
    {"keen::GameKnowledgeResource", 72},
    {"keen::StaticHashMapEntry", 8},
    {"keen::KnowledgeId", 4},
    {"keen::WorldKnowledgeObjectResource", 12},
    {"keen::PlayerKnowledgeObjectResource", 24},
    {"keen::JournalRegistryResource", 32},
    {"keen::JournalQuestResource", 44},
    {"keen::JournalEntryResource", 72},
    {"keen::QuestRewardResource", 24},
    {"keen::NpcResource", 136},
    {"keen::ecs::TemplateResource", 24},
    {"keen::ecs::NpcDialog", 120},
    {"keen::NpcDialogInitLineResource", 68},
    {"keen::NpcDialogTransitionLineResource", 64},
    {"keen::NpcDialogFarewellResource", 64},
    {"keen::NpcDialogOptionResource", 68},
    {"keen::KnowledgeUnlockOperation", 12},
    {"keen::LocaTagId", 4},
    {"keen::ObjectReference<keen::VoiceoverResource>", 16},
    {"keen::GameKnowledgeQueryResource", 48},
    {"keen::ecs::ServerSelectDialogOptionEvent", 24},
    {"keen::ItemKnowledgeResource", 24},
    {"keen::ItemId", 4},
    {"keen::ItemKnowledge", 56},
};
inline constexpr Field kFields[] = {
    {"keen::KnowledgeQueryData", "knowledgeOrQueryId", 0, 4},
    {"keen::KnowledgeQueryData", "compareValue", 4, 4},
    {"keen::KnowledgeQueryData", "compareOperator", 8, 1},
    {"keen::KnowledgeQueryData", "type", 9, 1},
    {"keen::KnowledgeQueryData", "isExplicitPlayerKnowledgeQuery", 10, 1},
    {"keen::GameKnowledgeResource", "worldKnowledge", 0, 24},
    {"keen::GameKnowledgeResource", "playerKnowledge", 24, 24},
    {"keen::WorldKnowledgeMap", "entries", 0, 8},
    {"keen::WorldKnowledgeMap", "keys", 8, 8},
    {"keen::WorldKnowledgeMap", "values", 16, 8},
    {"keen::PlayerKnowledgeMap", "entries", 0, 8},
    {"keen::PlayerKnowledgeMap", "keys", 8, 8},
    {"keen::PlayerKnowledgeMap", "values", 16, 8},
    {"keen::StaticHashMapEntry", "start", 0, 4},
    {"keen::StaticHashMapEntry", "count", 4, 4},
    {"keen::KnowledgeObjectResource", "id", 0, 4},
    {"keen::KnowledgeObjectResource", "sendToAnalytics", 4, 1},
    {"keen::KnowledgeObjectResource", "hasOptionalPlayerProgression", 5, 1},
    {"keen::KnowledgeObjectResource", "isPlayerKnowledge", 6, 1},
    {"keen::KnowledgeObjectResource", "type", 7, 1},
    {"keen::KnowledgeObjectResource", "expectedFlags", 8, 4},
    {"keen::PlayerKnowledgeObjectResource", "isAdditionalPlayerKnowledgePerFlag", 12, 4},
    {"keen::PlayerKnowledgeObjectResource", "experienceGainId", 16, 4},
    {"keen::PlayerKnowledgeObjectResource", "unlockedSkillPoints", 20, 1},
    {"keen::JournalRegistryResource", "quests", 0, 8},
    {"keen::JournalCollectionResource", "entryId", 0, 4},
    {"keen::JournalCollectionResource", "loreCategory", 4, 4},
    {"keen::JournalCollectionResource", "name", 8, 4},
    {"keen::JournalCollectionResource", "referencedDocumentName", 12, 4},
    {"keen::JournalCollectionResource", "priority", 16, 4},
    {"keen::JournalCollectionResource", "isTutorial", 20, 1},
    {"keen::JournalCollectionResource", "entries", 24, 8},
    {"keen::JournalQuestResource", "source", 32, 1},
    {"keen::JournalQuestResource", "type", 33, 1},
    {"keen::JournalQuestResource", "isMainQuest", 34, 1},
    {"keen::JournalQuestResource", "unlockForAllPlayers", 35, 1},
    {"keen::JournalQuestResource", "rewards", 36, 8},
    {"keen::JournalEntryResource", "entryId", 0, 4},
    {"keen::JournalEntryResource", "name", 4, 4},
    {"keen::JournalEntryResource", "text", 8, 4},
    {"keen::JournalEntryResource", "mapMarkerReference", 12, 4},
    {"keen::JournalEntryResource", "knowledgeRequirement", 16, 12},
    {"keen::JournalEntryResource", "completionRequirement", 28, 12},
    {"keen::JournalEntryResource", "progressStepsRequirement", 40, 8},
    {"keen::JournalEntryResource", "voiceover", 48, 16},
    {"keen::JournalEntryResource", "itemIconId", 64, 4},
    {"keen::JournalEntryResource", "recommendedLevel", 68, 1},
    {"keen::QuestRewardResource", "itemId", 16, 4},
    {"keen::QuestRewardResource", "experienceValueId", 20, 4},
    {"keen::NpcCollection", "npcs", 0, 8},
    {"keen::NpcResource", "id", 0, 4},
    {"keen::NpcResource", "name", 4, 4},
    {"keen::NpcResource", "isCraftingAssistant", 8, 1},
    {"keen::NpcResource", "npcRoamingRange", 12, 4},
    {"keen::NpcResource", "unlockRequirement", 16, 12},
    {"keen::NpcResource", "workshopId", 28, 4},
    {"keen::NpcResource", "workshopLabel", 32, 4},
    {"keen::NpcResource", "itemId", 36, 4},
    {"keen::NpcResource", "itemRef", 40, 16},
    {"keen::NpcResource", "debugName", 128, 8},
    {"keen::ecs::TemplateResource", "name", 0, 8},
    {"keen::ecs::TemplateResource", "components", 16, 8},
    {"keen::ecs::ActiveNpcState", "npcId", 0, 4},
    {"keen::ecs::LocaTagComponent", "locaTag", 0, 16},
    {"keen::ecs::Crafting", "workshop", 0, 16},
    {"keen::ecs::Crafting", "workshopId", 16, 4},
    {"keen::ecs::MapMarker", "markerId", 0, 16},
    {"keen::ecs::RuntimeMapMarkerUnlockRequirements", "hintStateQuery", 0, 12},
    {"keen::ecs::RuntimeMapMarkerUnlockRequirements", "visibleStateQuery", 12, 12},
    {"keen::ecs::RuntimeMapMarkerUnlockRequirements", "completedStateQuery", 24, 12},
    {"keen::ecs::NpcDialog", "dialogResource", 20, 84},
    {"keen::NpcDialogResource", "headline", 0, 4},
    {"keen::NpcDialogResource", "initLines", 52, 8},
    {"keen::NpcDialogResource", "transitionLines", 60, 8},
    {"keen::NpcDialogResource", "farewellLines", 68, 8},
    {"keen::NpcDialogResource", "dialogOptions", 76, 8},
    {"keen::NpcDialogOptionResourceBase", "optionId", 0, 4},
    {"keen::NpcDialogOptionResourceBase", "overrideSequence", 4, 1},
    {"keen::NpcDialogOptionResourceBase", "sequence", 8, 16},
    {"keen::NpcDialogOptionResourceBase", "knowledgeUnlockOperations", 24, 8},
    {"keen::NpcDialogOptionResourceBase", "knowledgeRequirement", 32, 12},
    {"keen::NpcDialogOptionResourceBase", "bodyTexts", 44, 8},
    {"keen::NpcDialogOptionResourceBase", "voiceovers", 52, 8},
    {"keen::NpcDialogOptionResourceBase", "uiHintType", 60, 1},
    {"keen::NpcDialogOptionResourceBase", "dialogStartAction", 61, 1},
    {"keen::NpcDialogOptionResourceBase", "dialogEndAction", 62, 1},
    {"keen::NpcDialogInitLineResource", "isWakeup", 64, 1},
    {"keen::NpcDialogOptionResource", "optionText", 64, 4},
    {"keen::KnowledgeUnlockOperation", "knowledgeId", 0, 4},
    {"keen::KnowledgeUnlockOperation", "type", 4, 1},
    {"keen::KnowledgeUnlockOperation", "value", 8, 4},
    {"keen::GameKnowledgeQueryResourceDb", "queries", 16, 8},
    {"keen::GameKnowledgeQueryResourceBase", "name", 0, 8},
    {"keen::GameKnowledgeQueryResourceBase", "queryId", 8, 4},
    {"keen::GameKnowledgeQueryResourceBase", "queryIndex", 12, 4},
    {"keen::GameKnowledgeQueryResourceBase", "type", 16, 1},
    {"keen::GameKnowledgeQueryResourceBase", "isPlayerQuery", 17, 1},
    {"keen::GameKnowledgeQueryResource", "knowledgeId", 32, 4},
    {"keen::ecs::ServerSelectDialogOptionEvent", "npcEntity", 8, 4},
    {"keen::ecs::ServerSelectDialogOptionEvent", "playerEntity", 12, 4},
    {"keen::ecs::ServerSelectDialogOptionEvent", "selectedOptionId", 16, 4},
    {"keen::ecs::ServerSelectDialogOptionEvent", "type", 20, 1},
    {"keen::ItemKnowledgeResource", "entries", 0, 8},
    {"keen::ItemKnowledgeResource", "keys", 8, 8},
    {"keen::ItemKnowledgeResource", "values", 16, 8},
    {"keen::ItemKnowledge", "itemId", 0, 4},
    {"keen::ItemKnowledge", "lockedKnowledgeMask", 4, 1},
};
inline constexpr Base kBases[] = {
    {"keen::WorldKnowledgeObjectResource", "keen::KnowledgeObjectResource"},
    {"keen::PlayerKnowledgeObjectResource", "keen::KnowledgeObjectResource"},
    {"keen::JournalQuestResource", "keen::JournalCollectionResource"},
    {"keen::NpcDialogInitLineResource", "keen::NpcDialogOptionResourceBase"},
    {"keen::NpcDialogTransitionLineResource", "keen::NpcDialogOptionResourceBase"},
    {"keen::NpcDialogFarewellResource", "keen::NpcDialogOptionResourceBase"},
    {"keen::NpcDialogOptionResource", "keen::NpcDialogOptionResourceBase"},
    {"keen::GameKnowledgeQueryResource", "keen::GameKnowledgeQueryResourceBase"},
};
inline constexpr Value kValues[] = {
    {"keen::KnowledgeType", "Bool", 0},
    {"keen::KnowledgeType", "Counter", 1},
    {"keen::KnowledgeType", "Flags", 2},
    {"keen::KnowledgeQueryDataType", "Extern", 0},
    {"keen::KnowledgeQueryDataType", "SimpleBool", 1},
    {"keen::KnowledgeQueryDataType", "SimpleCount", 2},
    {"keen::KnowledgeQueryDataType", "SimpleFlag", 3},
    {"keen::CompareOperator", "GreaterThan", 0},
    {"keen::CompareOperator", "LessThan", 1},
    {"keen::CompareOperator", "Equals", 2},
    {"keen::ItemKnowledgeFlag", "Inspected", 4},
};

// The fixture as a layout source; `drop` names one row to leave out ("type", "type.field", "type::name" or a constant).
inline kiln::qb::LayoutSource source(std::string drop = {}) {
    kiln::qb::LayoutSource s;
    s.field = [drop](std::string_view type, std::string_view field, uint64_t* at, uint32_t* size) {
        for (const Field& f : kFields)
            if (type == f.type && field == f.field) {
                if (drop == std::string(f.type) + "." + f.field) return false;
                *at = f.at, *size = f.size;
                return true;
            }
        return false;
    };
    s.size = [drop](std::string_view type) -> uint32_t {
        for (const Size& z : kSizes)
            if (type == z.type) return drop == z.type ? 0 : z.size;
        return 0;
    };
    s.base = [drop](std::string_view type) -> std::string {
        for (const Base& b : kBases)
            if (type == b.type) return drop == std::string(b.type) + ":" + b.base ? std::string() : std::string(b.base);
        return {};
    };
    s.value = [drop](std::string_view type, std::string_view name) -> int64_t {
        for (const Value& v : kValues)
            if (type == v.type && name == v.name) return drop == std::string(v.type) + "::" + v.name ? -1 : v.value;
        return -1;
    };
    s.constant = [drop](std::string_view name, int64_t* value) {
        for (const Constant& c : kConstants)
            if (name == c.name && drop != c.name) {
                *value = c.value;
                return true;
            }
        return false;
    };
    return s;
}

// Sets the fixture as the process's layout (every part on), or stops the test.
inline void use() {
    kiln::qb::Layout l;
    if (!kiln::qb::resolve_layout(source(), &l)) {
        std::fprintf(stderr, "quest_layout_fixture: %s\n", l.refusal(~0u).c_str());
        std::abort();
    }
    kiln::qb::set_layout(l);
}

}  // namespace quest_fixture
