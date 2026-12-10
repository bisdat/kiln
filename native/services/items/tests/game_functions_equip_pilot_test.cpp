// SPDX-License-Identifier: MIT
// Red-first host pilot test for Phase 2b Items migration onto kiln.gate.functions:
//   1. client_items.cpp (ui.commandLoop + ui.dispatchCommand): resolves via kiln.gate.functions, installs
//      ui.commandLoop::before on first submit, pumps moves + equips through ui.dispatchCommand::call into
//      ScopedFake (zero #ifdef hacks in production code), and latches moves / equips off on KILN_GF_ERR_FAULTED.
//   2. setexec.cpp (set_run -> items.equipItem): calls items.equipItem::call into ScopedFake, completes set cleanly,
//      and aborts cleanly with engine_fault on KILN_GF_ERR_FAULTED.
//   3. engine.cpp (run_give_equip -> items.equipItem): plain-over-plain ammo route calls items.equipItem::call into
//      ScopedFake, completes cleanly, and rolls back + frees arrays + sets KILN_ITEMS_UNAVAILABLE on KILN_GF_ERR_FAULTED.
//   4. GameFunctionsCore contracts on items.equipItem + ui.dispatchCommand + ui.commandLoop:
//      ScopedFake offline testing, before + cancel cancellation (priority, arg mutation, original skipped, after/observe
//      see cancelled() + result()), and override conflict reporting (mode denial on shipped schema + override_count=2,
//      conflict_count=1, later-wins, report_json conflict on override-enabled descriptor).
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>
#include <string_view>
#include <type_traits>
#include <vector>

#include "../client_items.h"
#include "../engine.h"
#include "../equip.h"
#include "../equip_logic.h"
#include "../pide.h"
#include "../setexec.h"
#include "../setsvc.h"
#include "../xfer.h"
#include "game_functions/content.g.h"
#include "game_functions/items.g.h"
#include "game_functions/ui.g.h"
#include "game_functions/world.g.h"
#include "nlohmann/json.hpp"
#include "services/game_functions_core.h"
#include "services/kiln_caps.h"
#include "services/kiln_client.h"
#include "services/kiln_items_client.h"
#include "services/kiln_types.h"

static_assert(std::is_trivially_destructible_v<kiln::gate::functions::CallResult<void*>>,
              "CallResult<void*> must stay trivially destructible for Win64 /EHa __try frames");
static_assert(std::is_trivially_destructible_v<kiln::gate::functions::CallResult<void>>,
              "CallResult<void> must stay trivially destructible for Win64 /EHa __try frames");

namespace {

namespace gf = kiln::gate::functions;
using kiln::gate::GameFunctionsCore;
using kiln::gate::GameFunctionsEnv;
using json = nlohmann::json;

int g_checks = 0;
int g_failed = 0;

void check(bool ok, const char* what) {
    ++g_checks;
    if (!ok) {
        ++g_failed;
        std::printf("FAIL: %s\n", what);
    }
}

// ---- Mock GameFunctionsCore host ------------------------------------------------------------------------------------

struct MockHost {
    uint32_t side = KILN_SIDE_CLIENT;
    uintptr_t image_base = 0x140000000ull;
    size_t image_size = 0x10000000u;

    std::mutex mu;
    std::map<std::string, uintptr_t> symbols;
    std::map<KilnOwner, std::string> owner_names;
    int entry_hook_installs = 0;
    KilnHandle next_handle = 100;

    GameFunctionsEnv make_env(bool wire_hooks = true) {
        GameFunctionsEnv e{};
        e.side = side;
        e.image_base = image_base;
        e.image_size = image_size;
        e.resolve_symbol = [](void* c, std::string_view name, uintptr_t* out) -> bool {
            auto* h = static_cast<MockHost*>(c);
            std::lock_guard l(h->mu);
            auto it = h->symbols.find(std::string(name));
            if (it == h->symbols.end() || it->second == 0) return false;
            *out = it->second;
            return true;
        };
        e.feature_on = [](void*, std::string_view) -> bool { return true; };
        e.on_thread = [](void*, uint32_t) -> bool { return true; };
        e.owner_name = [](void* c, KilnOwner o) -> std::string {
            auto* h = static_cast<MockHost*>(c);
            std::lock_guard l(h->mu);
            auto it = h->owner_names.find(o);
            return it != h->owner_names.end() ? it->second : ("owner:" + std::to_string(o));
        };
        e.owner_alive = [](void*, KilnOwner) -> bool { return true; };
        e.owner_is_advanced_mod = [](void*, KilnOwner) -> bool { return false; };
        if (wire_hooks) {
            e.install_entry_hook = [](void* c, uint32_t, uintptr_t, uint32_t, uint32_t, bool, KilnTypedFn, void*,
                                      KilnHandle* out) -> KilnResult {
                auto* h = static_cast<MockHost*>(c);
                std::lock_guard l(h->mu);
                ++h->entry_hook_installs;
                if (out) *out = h->next_handle++;
                return KILN_OK;
            };
        }
        e.ctx = this;
        return e;
    }
};

// ---- Shared fake KilnApi for client_items / engine / setexec --------------------------------------------------------

const KilnGateFunctionsApi* g_gf_table = nullptr;
const KilnItemsClientApi* g_client_items_api = nullptr;
uint32_t g_api_side = KILN_SIDE_CLIENT;
KilnOwner g_items_owner_val = 42;
uintptr_t g_client_world_addr = 0x55550000ull;
uint64_t g_client_steps = 10;

struct CapReport {
    std::string row;
    uint32_t state = 0;
    uint32_t reason = 0;
    std::string detail;
};
std::vector<CapReport> g_cap_reports;

// Synthetic PE image buffer so client_items.cpp::find_command() runs unmodified.
alignas(64) uint8_t g_fake_pe[0x1000] = {};
constexpr uint32_t kPeIndexRva = 0x200;
constexpr uint32_t kPeCasesRva = 0x240;
constexpr uint32_t kTransferCaseRva = 0x300;
constexpr uint32_t kEquipCaseRva = 0x340;
constexpr uint32_t kEquipHashRva = 0x380;
constexpr uint32_t kEquipEventHashVal = 0x11223344u;
constexpr uint8_t kExpectedTransferCmdId = 2;
constexpr uint8_t kExpectedEquipCmdId = 3;

void init_fake_pe() {
    std::memset(g_fake_pe, 0, sizeof(g_fake_pe));
    IMAGE_DOS_HEADER dos{};
    dos.e_magic = IMAGE_DOS_SIGNATURE;
    dos.e_lfanew = 0x80;
    std::memcpy(g_fake_pe, &dos, sizeof(dos));
    IMAGE_NT_HEADERS64 nt{};
    nt.Signature = IMAGE_NT_SIGNATURE;
    nt.OptionalHeader.SizeOfImage = sizeof(g_fake_pe);
    std::memcpy(g_fake_pe + 0x80, &nt, sizeof(nt));

    // index_table[cmd_id - 1] -> case index; cases[case_index] -> case RVA.
    // cmd_id 1 -> case 0 (unused), cmd_id 2 -> case 1 (transfer), cmd_id 3 -> case 2 (equip).
    const uint8_t idx_tbl[4] = {0, 1, 2, 0};
    const uint32_t cases_tbl[3] = {0x280, kTransferCaseRva, kEquipCaseRva};
    std::memcpy(g_fake_pe + kPeIndexRva, idx_tbl, sizeof(idx_tbl));
    std::memcpy(g_fake_pe + kPeCasesRva, cases_tbl, sizeof(cases_tbl));
    std::memcpy(g_fake_pe + kEquipHashRva, &kEquipEventHashVal, sizeof(kEquipEventHashVal));
    g_pilot_module_base = g_fake_pe;
}

// Synthetic reflection types for client_items.cpp ensure_moves_checked() and ensure_equips_checked().
enum class FakeTypeId : uintptr_t {
    TransferEvent = 1,
    EquipEvent = 2,
    ActionEnum = 3,
    FlagEnum = 4,
    EquipActionEnum = 5,
    EquipSlotEnum = 6,
    Scalar1 = 10,
    Scalar2 = 11,
    Scalar4 = 12,
    Scalar8 = 13,
};

struct FieldDef {
    const char* name;
    uint64_t offset;
    FakeTypeId scalar;
};
constexpr FieldDef kTransferFields[] = {
    {"playerEntityId", 0, FakeTypeId::Scalar4},
    {"targetInventoryId", 4, FakeTypeId::Scalar4},
    {"targetSlotId", 8, FakeTypeId::Scalar8},
    {"sourceInventoryId", 16, FakeTypeId::Scalar4},
    {"sourceSlotId", 20, FakeTypeId::Scalar8},
    {"type", 28, FakeTypeId::Scalar1},
    {"flags", 29, FakeTypeId::Scalar1},
    {"amount", 30, FakeTypeId::Scalar2},
};
constexpr FieldDef kEquipFields[] = {
    {"playerEntityId", 0, FakeTypeId::Scalar4},
    {"inventorySlotId", 4, FakeTypeId::Scalar8},
    {"equipmentSlot", 12, FakeTypeId::Scalar1},
    {"type", 13, FakeTypeId::Scalar1},
};

struct EnumDef {
    const char* name;
    int64_t value;
};
constexpr EnumDef kActionVals[] = {{"One", 0}, {"Half", 1}, {"All", 2}, {"CustomAmount", 3}, {"Destroy", 4}};
constexpr EnumDef kFlagVals[] = {{"Gifting", 0}, {"RefillStacks", 1}, {"MoveAllStacks", 2}, {"ToActionbar", 3}, {"ToBackpack", 4}};
constexpr EnumDef kEquipActVals[] = {{"Equip", 0}};
constexpr EnumDef kEquipSlotVals[] = {{"Ring0", 10}, {"Ring1", 11}, {"Arrow", 14}, {"Spell", 15}, {"Glider", 22}};

const KilnType* as_kt(FakeTypeId id) { return reinterpret_cast<const KilnType*>(static_cast<uintptr_t>(id)); }

const KilnType* KILN_CALL ft_by_name(KilnStr name) {
    const std::string_view sv(name.ptr ? name.ptr : "", name.len);
    if (sv == "keen::ecs::TransferItemToInventoryEvent") return as_kt(FakeTypeId::TransferEvent);
    if (sv == "keen::ecs::ChangeEquipmentEvent") return as_kt(FakeTypeId::EquipEvent);
    if (sv == "keen::InventoryActionType") return as_kt(FakeTypeId::ActionEnum);
    if (sv == "keen::ecs::TransferItemToInventoryFlag") return as_kt(FakeTypeId::FlagEnum);
    if (sv == "keen::ecs::ChangeEquipment") return as_kt(FakeTypeId::EquipActionEnum);
    if (sv == "keen::EquipmentSlot") return as_kt(FakeTypeId::EquipSlotEnum);
    return nullptr;
}
KilnResult KILN_CALL ft_info(const KilnType* t, KilnTypeInfo* out) {
    if (!t || !out) return KILN_ERR_INVALID_ARGUMENT;
    const auto id = static_cast<FakeTypeId>(reinterpret_cast<uintptr_t>(t));
    switch (id) {
        case FakeTypeId::TransferEvent:
            out->kind = KILN_TYPE_STRUCT;
            out->type_size = 40;
            out->field_count = static_cast<uint32_t>(sizeof(kTransferFields) / sizeof(kTransferFields[0]));
            return KILN_OK;
        case FakeTypeId::EquipEvent:
            out->kind = KILN_TYPE_STRUCT;
            out->type_size = 16;
            out->hash = kEquipEventHashVal;
            out->field_count = static_cast<uint32_t>(sizeof(kEquipFields) / sizeof(kEquipFields[0]));
            return KILN_OK;
        case FakeTypeId::ActionEnum:
            out->kind = KILN_TYPE_ENUM;
            out->field_count = static_cast<uint32_t>(sizeof(kActionVals) / sizeof(kActionVals[0]));
            return KILN_OK;
        case FakeTypeId::FlagEnum:
            out->kind = KILN_TYPE_ENUM;
            out->field_count = static_cast<uint32_t>(sizeof(kFlagVals) / sizeof(kFlagVals[0]));
            return KILN_OK;
        case FakeTypeId::EquipActionEnum:
            out->kind = KILN_TYPE_ENUM;
            out->field_count = static_cast<uint32_t>(sizeof(kEquipActVals) / sizeof(kEquipActVals[0]));
            return KILN_OK;
        case FakeTypeId::EquipSlotEnum:
            out->kind = KILN_TYPE_ENUM;
            out->field_count = static_cast<uint32_t>(sizeof(kEquipSlotVals) / sizeof(kEquipSlotVals[0]));
            return KILN_OK;
        case FakeTypeId::Scalar1:
            out->kind = KILN_TYPE_U8;
            out->type_size = 1;
            return KILN_OK;
        case FakeTypeId::Scalar2:
            out->kind = KILN_TYPE_U16;
            out->type_size = 2;
            return KILN_OK;
        case FakeTypeId::Scalar4:
            out->kind = KILN_TYPE_U32;
            out->type_size = 4;
            return KILN_OK;
        case FakeTypeId::Scalar8:
            out->kind = KILN_TYPE_U64;
            out->type_size = 8;
            return KILN_OK;
    }
    return KILN_ERR_NOT_FOUND;
}
KilnResult KILN_CALL ft_field(const KilnType* t, uint32_t idx, KilnTypeField* out) {
    if (!t || !out) return KILN_ERR_INVALID_ARGUMENT;
    const auto id = static_cast<FakeTypeId>(reinterpret_cast<uintptr_t>(t));
    const FieldDef* arr = nullptr;
    uint32_t n = 0;
    if (id == FakeTypeId::TransferEvent) {
        arr = kTransferFields;
        n = static_cast<uint32_t>(sizeof(kTransferFields) / sizeof(kTransferFields[0]));
    } else if (id == FakeTypeId::EquipEvent) {
        arr = kEquipFields;
        n = static_cast<uint32_t>(sizeof(kEquipFields) / sizeof(kEquipFields[0]));
    } else {
        return KILN_ERR_NOT_FOUND;
    }
    if (idx >= n) return KILN_ERR_NOT_FOUND;
    out->name = KilnStr{arr[idx].name, std::strlen(arr[idx].name)};
    out->offset = arr[idx].offset;
    out->type = as_kt(arr[idx].scalar);
    return KILN_OK;
}
KilnResult KILN_CALL ft_enum(const KilnType* t, uint32_t idx, KilnStr* name, int64_t* val) {
    if (!t || !name || !val) return KILN_ERR_INVALID_ARGUMENT;
    const auto id = static_cast<FakeTypeId>(reinterpret_cast<uintptr_t>(t));
    const EnumDef* arr = nullptr;
    uint32_t n = 0;
    if (id == FakeTypeId::ActionEnum) {
        arr = kActionVals;
        n = static_cast<uint32_t>(sizeof(kActionVals) / sizeof(kActionVals[0]));
    } else if (id == FakeTypeId::FlagEnum) {
        arr = kFlagVals;
        n = static_cast<uint32_t>(sizeof(kFlagVals) / sizeof(kFlagVals[0]));
    } else if (id == FakeTypeId::EquipActionEnum) {
        arr = kEquipActVals;
        n = static_cast<uint32_t>(sizeof(kEquipActVals) / sizeof(kEquipActVals[0]));
    } else if (id == FakeTypeId::EquipSlotEnum) {
        arr = kEquipSlotVals;
        n = static_cast<uint32_t>(sizeof(kEquipSlotVals) / sizeof(kEquipSlotVals[0]));
    } else {
        return KILN_ERR_NOT_FOUND;
    }
    if (idx >= n) return KILN_ERR_NOT_FOUND;
    *name = KilnStr{arr[idx].name, std::strlen(arr[idx].name)};
    *val = arr[idx].value;
    return KILN_OK;
}
const KilnTypesApi kFakeTypes = [] {
    KilnTypesApi t{};
    t.header = {sizeof(KilnTypesApi), KILN_TYPES_VERSION};
    t.type_by_name = &ft_by_name;
    t.type_info = &ft_info;
    t.type_field = &ft_field;
    t.type_enum = &ft_enum;
    return t;
}();

KilnResult KILN_CALL fc_state(KilnClientState* cs) {
    if (!cs) return KILN_ERR_INVALID_ARGUMENT;
    cs->client_session = 42;
    cs->local_player = 9;
    cs->client_steps = g_client_steps;
    return KILN_OK;
}
const KilnClientApi kFakeClient = [] {
    KilnClientApi c{};
    c.header = {sizeof(KilnClientApi), KILN_CLIENT_VERSION};
    c.state = &fc_state;
    return c;
}();

KilnResult KILN_CALL fcap_report(KilnOwner, KilnStr row, uint32_t state, uint32_t reason, KilnStr why) {
    g_cap_reports.push_back(CapReport{std::string(row.ptr ? row.ptr : "", row.len), state, reason,
                                      std::string(why.ptr ? why.ptr : "", why.len)});
    return KILN_OK;
}
const KilnCapsApi kFakeCaps = [] {
    KilnCapsApi c{};
    c.header = {sizeof(KilnCapsApi), KILN_CAPS_VERSION};
    c.report = &fcap_report;
    return c;
}();

const void* KILN_CALL fake_service(KilnStr name, uint32_t) {
    const std::string_view sv(name.ptr ? name.ptr : "", name.len);
    if (sv == KILN_GATE_FUNCTIONS_SERVICE) return g_gf_table;
    if (sv == KILN_TYPES_SERVICE) return &kFakeTypes;
    if (sv == KILN_CLIENT_SERVICE) return &kFakeClient;
    if (sv == KILN_CAPS_SERVICE) return &kFakeCaps;
    // Deliberately return nullptr for kiln.hooks so legacy kiln::RawHook cannot succeed.
    return nullptr;
}
KilnResult KILN_CALL fake_register_service(KilnOwner, KilnStr name, const void* table) {
    const std::string_view sv(name.ptr ? name.ptr : "", name.len);
    if (sv == KILN_ITEMS_CLIENT_SERVICE) g_client_items_api = static_cast<const KilnItemsClientApi*>(table);
    return KILN_OK;
}
void KILN_CALL fake_log(KilnOwner, int32_t, KilnStr) {}
uint32_t KILN_CALL fake_side(void) { return g_api_side; }
bool KILN_CALL fake_feature(KilnStr name) {
    const std::string_view sv(name.ptr ? name.ptr : "", name.len);
    return sv == "items.client_moves" || sv == "items.client_equip";
}
bool KILN_CALL fake_on_world_thread(uint32_t kind) { return kind == KILN_WORLD_CLIENT; }
uintptr_t KILN_CALL fake_world(uint32_t kind) { return kind == KILN_WORLD_CLIENT ? g_client_world_addr : 0; }
KilnResult KILN_CALL fake_symbol(KilnStr name, uintptr_t* out) {
    const std::string_view sv(name.ptr ? name.ptr : "", name.len);
    const auto base = reinterpret_cast<uintptr_t>(g_fake_pe);
    if (sv == "clientitems/UiTransferCase") {
        *out = base + kTransferCaseRva;
        return KILN_OK;
    }
    if (sv == "clientitems/UiEquipCase") {
        *out = base + kEquipCaseRva;
        return KILN_OK;
    }
    if (sv == "clientitems/ChangeEquipEventHash") {
        *out = base + kEquipHashRva;
        return KILN_OK;
    }
    // Deliberately fail clientitems/UiCommandLoop and clientitems/UiDispatch so client_items.cpp MUST use gameFunctions!
    *out = 0;
    return KILN_ERR_NOT_FOUND;
}
KilnResult KILN_CALL fake_constant(KilnStr name, int64_t* out) {
    static const std::map<std::string_view, int64_t> kConsts = {
        {"clientitems/app.client_host", 0x10},
        {"clientitems/host.client", 0x18},
        {"clientitems/client.world", 0x20},
        {"clientitems/client.input", 0x28},
        {"clientitems/input.world", 0x10},
        {"clientitems/command.last", 3},
        {"clientitems/command.index_table", kPeIndexRva},
        {"clientitems/command.case_table", kPeCasesRva},
        {"clientitems/event.size", 40},
        {"clientitems/cmd.flag_index", 0x04},
        {"clientitems/cmd.flag_on", 0x08},
        {"clientitems/cmd.target", 0x0c},
        {"clientitems/cmd.target_slot", 0x10},
        {"clientitems/cmd.source", 0x18},
        {"clientitems/cmd.source_slot", 0x1c},
        {"clientitems/cmd.type", 0x24},
        {"clientitems/cmd.amount", 0x26},
        {"clientitems/event.player", 0},
        {"clientitems/event.target", 4},
        {"clientitems/event.target_slot", 8},
        {"clientitems/event.source", 16},
        {"clientitems/event.source_slot", 20},
        {"clientitems/event.type", 28},
        {"clientitems/event.flags", 29},
        {"clientitems/event.amount", 30},
        {"clientitems/equip_event.size", 16},
        {"clientitems/equip_cmd.slot", 0x04},
        {"clientitems/equip_cmd.eq_slot", 0x0c},
        {"clientitems/equip_event.player", 0},
        {"clientitems/equip_event.slot", 4},
        {"clientitems/equip_event.eq_slot", 12},
        {"clientitems/equip_event.type", 13},
    };
    const std::string_view sv(name.ptr ? name.ptr : "", name.len);
    auto it = kConsts.find(sv);
    if (it == kConsts.end()) return KILN_ERR_NOT_FOUND;
    *out = it->second;
    return KILN_OK;
}
KilnResult KILN_CALL fake_subscribe_world(KilnOwner, KilnWorldEventFn, void*, KilnHandle* out) {
    if (out) *out = 1;
    return KILN_OK;
}

const KilnApi kFakeApi = [] {
    KilnApi a{};
    a.size = sizeof(KilnApi);
    a.abi_version = KILN_ABI_VERSION;
    a.log = &fake_log;
    a.side = &fake_side;
    a.service = &fake_service;
    a.register_service = &fake_register_service;
    a.feature = &fake_feature;
    a.symbol = &fake_symbol;
    a.constant = &fake_constant;
    a.on_world_thread = &fake_on_world_thread;
    a.world = &fake_world;
    a.subscribe_world = &fake_subscribe_world;
    return a;
}();

// ---- Test 1: client_items.cpp dispatches moves & equips via kiln.gate.functions -------------------------------------

void test_client_items_through_game_functions() {
    init_fake_pe();
    g_pilot_tick_ms = 5000;
    g_api_side = KILN_SIDE_CLIENT;
    g_cap_reports.clear();
    kitems::E.read_ok = true;

    MockHost host;
    host.side = KILN_SIDE_CLIENT;
    host.symbols["clientitems/UiCommandLoop"] = host.image_base + 0x11000;
    host.symbols["clientitems/UiDispatch"] = host.image_base + 0x12000;
    host.owner_names[g_items_owner_val] = "kiln.items";

    GameFunctionsCore core(host.make_env(true));
    g_gf_table = core.table();

    check(kitems::client_items_publish(&kFakeApi, g_items_owner_val) == KILN_OK && g_client_items_api != nullptr,
          "client_items: published service table");
    kitems::client_items_resolve();
    kitems::client_items_register();

    KilnItemsClientStatus st{};
    st.size = sizeof(st);
    check(g_client_items_api->status(&st) == KILN_OK && st.moves == 1 && st.command == kExpectedTransferCmdId &&
              st.hooked == 0,
          "client_items: moves resolved via gameFunctions, not hooked yet");
    KilnItemsClientStatus2 st2{};
    st2.size = sizeof(st2);
    check(g_client_items_api->status2(&st2) == KILN_OK && st2.equips == 1 && st2.equip_command == kExpectedEquipCmdId,
          "client_items: equips resolved via gameFunctions");

    // Synthetic app -> host -> client -> (world, input -> world) chain.
    alignas(16) uint8_t fake_app[0x40] = {};
    alignas(16) uint8_t fake_host[0x40] = {};
    alignas(16) uint8_t fake_client[0x40] = {};
    alignas(16) uint8_t fake_input[0x40] = {};
    const uintptr_t host_ptr = reinterpret_cast<uintptr_t>(fake_host);
    const uintptr_t client_ptr = reinterpret_cast<uintptr_t>(fake_client);
    const uintptr_t input_ptr = reinterpret_cast<uintptr_t>(fake_input);
    std::memcpy(fake_app + 0x10, &host_ptr, sizeof(host_ptr));
    std::memcpy(fake_host + 0x18, &client_ptr, sizeof(client_ptr));
    std::memcpy(fake_client + 0x20, &g_client_world_addr, sizeof(g_client_world_addr));
    std::memcpy(fake_client + 0x28, &input_ptr, sizeof(input_ptr));
    std::memcpy(fake_input + 0x10, &g_client_world_addr, sizeof(g_client_world_addr));

    // Install ScopedFake on ui.dispatchCommand!
    struct CapturedDispatch {
        void* client = nullptr;
        std::array<uint8_t, 0x30> bytes{};
    };
    std::vector<CapturedDispatch> dispatches;
    KilnResult next_dispatch_rc = KILN_OK;
    auto fake_dispatch = gf::ui::dispatchCommand::set_fake([&](void* client, void* cmd) -> KilnResult {
        CapturedDispatch c{};
        c.client = client;
        if (cmd) std::memcpy(c.bytes.data(), cmd, c.bytes.size());
        dispatches.push_back(c);
        return next_dispatch_rc;
    });
    check(fake_dispatch.ok(), "client_items: ScopedFake installed on ui.dispatchCommand");

    // Submit a move: triggers ensure_moves_checked() -> subscribes ui.commandLoop::before.
    KilnItemsClientMove mv{};
    mv.size = sizeof(mv);
    mv.source = 9;
    mv.target = 4242;
    mv.flag = KILN_ITEMS_CLIENT_FLAG_REFILL_STACKS;
    mv.amount = KILN_ITEMS_CLIENT_AMOUNT_ALL;
    uint32_t move_id = 0;
    check(g_client_items_api->submit(777, 42, &mv, &move_id) == KILN_OK && move_id != 0,
          "client_items: move submit installs ui.commandLoop::before via gameFunctions");
    check(host.entry_hook_installs == 1, "client_items: ui.commandLoop hooked once through GameFunctionsCore");

    // Pump via ui.commandLoop::invoke_for_test -> calls ui.dispatchCommand::call -> hits our ScopedFake!
    check(gf::ui::commandLoop::invoke_for_test(fake_app).ok(), "client_items: ui.commandLoop::invoke_for_test ok");
    check(dispatches.size() == 1, "client_items: move dispatched through ui.dispatchCommand ScopedFake");
    if (dispatches.size() == 1) {
        check(dispatches[0].client == fake_client, "client_items: move passed exact client pointer");
        check(dispatches[0].bytes[0] == kExpectedTransferCmdId && dispatches[0].bytes[0x04] == 1 &&
                  dispatches[0].bytes[0x08] == 1 && dispatches[0].bytes[0x18] == 9 && dispatches[0].bytes[0x24] == 2,
              "client_items: move encoded exact command bytes");
    }
    KilnItemsClientMoveStatus mstat{};
    mstat.size = sizeof(mstat);
    check(g_client_items_api->move_status(777, move_id, &mstat) == KILN_OK && mstat.state == KILN_ITEMS_CLIENT_MOVE_SENT,
          "client_items: move_status reports SENT");

    // Advance pace and submit an equip request.
    g_pilot_tick_ms += KILN_ITEMS_CLIENT_GAP_MS + 10;
    g_client_steps += KILN_ITEMS_CLIENT_GAP_STEPS + 1;
    KilnItemsClientEquip eq{};
    eq.size = sizeof(eq);
    eq.from = KILN_SLOT_ID(501, 2);
    eq.slot = KILN_ITEMS_CLIENT_EQUIP_SPELL;
    uint32_t equip_id = 0;
    check(g_client_items_api->submit_equip(777, 42, &eq, &equip_id) == KILN_OK && equip_id != 0,
          "client_items: equip submit succeeds reusing ui.commandLoop subscription");
    check(host.entry_hook_installs == 1, "client_items: ui.commandLoop still hooked only once");
    check(gf::ui::commandLoop::invoke_for_test(fake_app).ok(), "client_items: ui.commandLoop pump for equip ok");
    check(dispatches.size() == 2, "client_items: equip dispatched through ui.dispatchCommand ScopedFake");
    if (dispatches.size() == 2) {
        uint32_t inv = 0;
        std::memcpy(&inv, dispatches[1].bytes.data() + 0x04, 4);
        check(dispatches[1].client == fake_client && dispatches[1].bytes[0] == kExpectedEquipCmdId && inv == 501 &&
                  dispatches[1].bytes[0x08] == 2 && dispatches[1].bytes[0x0c] == 15,
              "client_items: equip encoded exact command bytes (slot 501:2 -> Spell 15)");
    }

    // Fault injection: ui.dispatchCommand returns KILN_GF_ERR_FAULTED -> latches moves OFF, keeps equips ON!
    g_pilot_tick_ms += KILN_ITEMS_CLIENT_GAP_MS + 10;
    g_client_steps += KILN_ITEMS_CLIENT_GAP_STEPS + 1;
    next_dispatch_rc = KILN_GF_ERR_FAULTED;
    uint32_t move_id2 = 0;
    check(g_client_items_api->submit(777, 42, &mv, &move_id2) == KILN_OK, "client_items: submit move before fault");
    check(gf::ui::commandLoop::invoke_for_test(fake_app).ok(), "client_items: pump faulted move");
    st = KilnItemsClientStatus{};
    st.size = sizeof(st);
    check(g_client_items_api->status(&st) == KILN_OK && st.moves == 0,
          "client_items: KILN_GF_ERR_FAULTED latched items.client_moves OFF for session");
    uint32_t move_id3 = 0;
    check(g_client_items_api->submit(777, 42, &mv, &move_id3) == KILN_ERR_UNAVAILABLE,
          "client_items: subsequent move submit returns KILN_ERR_UNAVAILABLE");

    // Fault on equip latches items.client_equip OFF too!
    g_pilot_tick_ms += KILN_ITEMS_CLIENT_GAP_MS + 10;
    g_client_steps += KILN_ITEMS_CLIENT_GAP_STEPS + 1;
    uint32_t equip_id2 = 0;
    check(g_client_items_api->submit_equip(777, 42, &eq, &equip_id2) == KILN_OK,
          "client_items: equips still on before equip fault");
    check(gf::ui::commandLoop::invoke_for_test(fake_app).ok(), "client_items: pump faulted equip");
    st2 = KilnItemsClientStatus2{};
    st2.size = sizeof(st2);
    check(g_client_items_api->status2(&st2) == KILN_OK && st2.equips == 0,
          "client_items: KILN_GF_ERR_FAULTED latched items.client_equip OFF for session");

    fake_dispatch.reset();
    g_gf_table = nullptr;
    gf::bind(nullptr);
}

// ---- Test 2 & 3: setexec.cpp (set_run) and engine.cpp (run_give_equip) through items.equipItem ScopedFake -----------

namespace sim {

constexpr uint32_t kPlayer = 1;
constexpr uint32_t kBpInv = 101;
constexpr uint32_t kEqInv = 100;
constexpr uint32_t kRingItem = 0x5555;
constexpr uint32_t kRingPide = 801;
constexpr uint32_t kArrowItem = 0x6666;
constexpr uint32_t kOldArrowItem = 0x6667;

struct World {
    uint8_t setup[kitems::kSetupSize] = {};
    uint8_t bp[kitems::kInventorySize] = {};
    uint8_t eq[kitems::kInventorySize] = {};
    uint8_t sel[216] = {};
    uint8_t state[kitems::kItemStateSize] = {};
    uint8_t owner_comp[4] = {};
    uint8_t ring_info[512] = {};
    uint8_t arrow_info[512] = {};
    uint8_t old_arrow_info[512] = {};

    // Backup for rollback verification
    uint8_t bp_saved[kitems::kInventorySize] = {};
    uint8_t eq_saved[kitems::kInventorySize] = {};
    uint8_t state_saved[kitems::kItemStateSize] = {};
    uint8_t owner_saved[4] = {};
    bool pending_ring_sel = false;
    uint64_t pending_ring_cell = 0;

    // Give-equip op log
    std::vector<uint8_t> ops;
    int commits = 0, rollbacks = 0, frees = 0;
} W;

void put32(uint8_t* p, size_t off, uint32_t v) { std::memcpy(p + off, &v, 4); }
void put64(uint8_t* p, size_t off, uint64_t v) { std::memcpy(p + off, &v, 8); }
uint32_t get32(const uint8_t* p, size_t off) {
    uint32_t v = 0;
    std::memcpy(&v, p + off, 4);
    return v;
}
void write_slot(uint8_t* pg, uint32_t idx, uint32_t item, uint32_t count, uint32_t pide) {
    put32(pg, idx * 12, item);
    put32(pg, idx * 12 + 4, count);
    put32(pg, idx * 12 + 8, pide);
}

kitems::PtrSize* __fastcall read_other(kitems::PtrSize* out, void*, uint64_t acc, uint32_t e) {
    out->ptr = nullptr;
    out->size = 0;
    if (acc == 1 && e == kPlayer) out->ptr = W.setup, out->size = sizeof(W.setup);
    else if (acc == 2 && e == kBpInv) out->ptr = W.bp, out->size = sizeof(W.bp);
    else if (acc == 2 && e == kEqInv) out->ptr = W.eq, out->size = sizeof(W.eq);
    else if (acc == 3 && e == kPlayer) out->ptr = W.sel, out->size = sizeof(W.sel);
    else if (acc == 4 && e == kRingPide) out->ptr = W.state, out->size = sizeof(W.state);
    else if (acc == 5 && e == kRingPide) out->ptr = W.owner_comp, out->size = sizeof(W.owner_comp);
    return out;
}
void* __fastcall item_find(uint32_t id, void*) {
    if (id == kRingItem) return W.ring_info;
    if (id == kArrowItem) return W.arrow_info;
    if (id == kOldArrowItem) return W.old_arrow_info;
    return nullptr;
}
void* __fastcall tx_ctor(void* tx) {
    std::memset(tx, 0, 512);
    W.ops.clear();
    W.pending_ring_sel = false;
    W.pending_ring_cell = 0;
    return tx;
}
void __fastcall tx_init(void* tx, const void*) {
    std::memcpy(W.bp_saved, W.bp, sizeof(W.bp));
    std::memcpy(W.eq_saved, W.eq, sizeof(W.eq));
    std::memcpy(W.state_saved, W.state, sizeof(W.state));
    std::memcpy(W.owner_saved, W.owner_comp, sizeof(W.owner_comp));
    // tx_empty_state != 0 so commit_rolls_back is false
    const uint64_t non_zero = 1;
    std::memcpy(static_cast<uint8_t*>(tx) + kitems::E.tx_empty_state, &non_zero, 8);
}
void __fastcall commit(void*) {
    ++W.commits;
    if (W.pending_ring_sel) {
        put64(W.sel, 10 * 8, W.pending_ring_cell);
        W.pending_ring_sel = false;
    }
}
void __fastcall rollback(void*) {
    ++W.rollbacks;
    std::memcpy(W.bp, W.bp_saved, sizeof(W.bp));
    std::memcpy(W.eq, W.eq_saved, sizeof(W.eq));
    std::memcpy(W.state, W.state_saved, sizeof(W.state));
    std::memcpy(W.owner_comp, W.owner_saved, sizeof(W.owner_comp));
    W.pending_ring_sel = false;
}
void __fastcall free_arrays(void*) { ++W.frees; }

void sync_ops_ptr(void* tx) {
    const uint8_t* ptr = W.ops.data();
    const uint64_t count = W.ops.size() / 0x34;
    std::memcpy(static_cast<uint8_t*>(tx) + kitems::E.tx_ops, &ptr, sizeof(ptr));
    std::memcpy(static_cast<uint8_t*>(tx) + kitems::E.tx_ops + 8, &count, sizeof(count));
}
kitems::Result12* __fastcall slot_transfer(kitems::Result12* out, void*, uint64_t dst, uint64_t src, int32_t) {
    *out = {};
    uint8_t* sp = KILN_SLOT_INVENTORY(src) == kBpInv ? W.bp : W.eq;
    uint8_t* dp = KILN_SLOT_INVENTORY(dst) == kBpInv ? W.bp : W.eq;
    const uint32_t si = KILN_SLOT_INDEX(src), di = KILN_SLOT_INDEX(dst);
    const uint32_t item = get32(sp, si * 12), cnt = get32(sp, si * 12 + 4), pide = get32(sp, si * 12 + 8);
    write_slot(dp, di, item, cnt, pide);
    write_slot(sp, si, 0, 0, 0);
    out->value = cnt;
    return out;
}
kitems::Result12* __fastcall add_items(kitems::Result12* out, void* tx, uint32_t, uint64_t slot, uint32_t item,
                                       uint32_t count, kitems::OptU32*, kitems::OptU8*, kitems::OptF32*) {
    *out = {};
    uint8_t* pg = KILN_SLOT_INVENTORY(slot) == kBpInv ? W.bp : W.eq;
    write_slot(pg, KILN_SLOT_INDEX(slot), item, count, 0);
    const size_t base = W.ops.size();
    W.ops.resize(base + 0x34, 0);
    std::memcpy(W.ops.data() + base, &slot, 8);
    W.ops[base + kitems::E.op_type] = 0;  // op 0 = create
    std::memcpy(W.ops.data() + base + kitems::E.op_item, &item, 4);
    const uint16_t amt = static_cast<uint16_t>(count);
    std::memcpy(W.ops.data() + base + kitems::E.op_amount, &amt, 2);
    sync_ops_ptr(tx);
    return out;
}

void reset_for_setexec() {
    W = World{};
    // Setup: link 0 = kEqInv (Equipment=2), link 1 = kBpInv (Generic=4), initialized = 1
    put32(W.setup, 0, kEqInv);
    put32(W.setup, 4, kBpInv);
    W.setup[0x40 + 0] = 2;
    W.setup[0x40 + 1] = 4;
    W.setup[0x50] = 1;  // player
    W.setup[0x51] = 8;
    W.setup[0x52] = 7;
    W.setup[0x53] = 1;  // initialized
    put32(W.sel, 160, 3001);  // SlotSelection.actionbar[0] non-zero: marks player character
    write_slot(W.bp, 0, kRingItem, 1, kRingPide);
    const uint64_t cell = KILN_SLOT_ID(kBpInv, 0);
    put64(W.state, 0, cell);
    put32(W.state, 8, kRingItem);
    put32(W.owner_comp, 0, kBpInv);
    W.ring_info[0x104] = kitems::slot_type_of(10);  // Ring0

    kitems::E = kitems::Engine{};
    kitems::E.setup_initialized = 0x53;
    kitems::E.item_flags = 0x10;
    kitems::E.item_max_stack = 0x20;
    kitems::E.tx_ops = 0x100;
    kitems::E.tx_guard_flags = 0x170;
    kitems::E.tx_empty_state = 0xa0;
    kitems::E.tx_touched_count = 0x178;
    kitems::E.tx_size = 512;
    kitems::E.op_type = 0x26;
    kitems::E.op_item = 0x08;
    kitems::E.op_amount = 0x10;
    kitems::E.op_stride = 0x34;
    kitems::E.op_layout_ok = true;
}

std::vector<gf::ScopedFake> install_sim_fakes() {
    std::vector<gf::ScopedFake> fakes;
    fakes.push_back(gf::world::readOther::set_fake(
        [](void* out, void* st, uint64_t acc, uint32_t e) -> void* {
            return read_other(static_cast<kitems::PtrSize*>(out), st, acc, e);
        }));
    fakes.push_back(gf::content::itemRegistryFind::set_fake(
        [](uint32_t id, void* reg) -> void* { return item_find(id, reg); }));
    fakes.push_back(gf::items::inventoryTxCtor::set_fake([](void* tx) -> void* { return tx_ctor(tx); }));
    fakes.push_back(gf::items::inventoryTxInit::set_fake([](void* tx, const void* s) { tx_init(tx, s); }));
    fakes.push_back(gf::items::inventoryCommit::set_fake([](void* tx) { commit(tx); }));
    fakes.push_back(gf::items::inventoryRollback::set_fake([](void* tx) { rollback(tx); }));
    fakes.push_back(gf::items::inventoryFreeArrays::set_fake([](void* tx) { free_arrays(tx); }));
    fakes.push_back(gf::items::slotTransfer::set_fake(
        [](void* out, void* tx, uint64_t dst, uint64_t src, int32_t max_amt) -> void* {
            return slot_transfer(static_cast<kitems::Result12*>(out), tx, dst, src, max_amt);
        }));
    fakes.push_back(gf::items::inventoryAddItems::set_fake(
        [](void* out, void* tx, uint32_t owner, uint64_t slot, uint32_t item, uint32_t count, void* opt_u32,
           void* opt_u8, void* opt_f32) -> void* {
            return add_items(static_cast<kitems::Result12*>(out), tx, owner, slot, item, count,
                             static_cast<kitems::OptU32*>(opt_u32), static_cast<kitems::OptU8*>(opt_u8),
                             static_cast<kitems::OptF32*>(opt_f32));
        }));
    return fakes;
}

kitems::Access make_access() {
    static uint8_t dummy_ctx = 1, dummy_items = 2, dummy_bal = 3;
    kitems::Access a{};
    a.ctx = &dummy_ctx;
    a.storage = &dummy_ctx;
    a.items = &dummy_items;
    a.balancing = &dummy_bal;
    a.acc[kitems::A_SETUP] = 1;
    a.acc[kitems::A_INVENTORY] = 2;
    a.acc[kitems::A_SLOTSEL] = 3;
    a.acc[kitems::A_ITEMSTATE] = 4;
    a.acc[kitems::A_OWNER] = 5;
    return a;
}

}  // namespace sim

void test_setexec_through_game_functions() {
    MockHost host;
    host.side = KILN_SIDE_SERVER;
    host.symbols["items/EquipItem"] = host.image_base + 0x30000;
    host.owner_names[g_items_owner_val] = "kiln.items";
    GameFunctionsCore core(host.make_env(false));
    gf::bind(core.table());
    auto sim_fakes = sim::install_sim_fakes();

    sim::reset_for_setexec();
    const auto a = sim::make_access();
    const kitems::sets::SetLayout layout{};

    // Build snapshot model matching sim::W so set_run sees a fresh snapshot.
    struct SimReader final : kitems::sets::SnapReader {
        const uint8_t* get(kitems::sets::Part part, uint32_t e) override {
            kitems::PtrSize ps{};
            uint64_t acc = 0;
            switch (part) {
                case kitems::sets::Part::Setup: acc = 1; break;
                case kitems::sets::Part::Inventory: acc = 2; break;
                case kitems::sets::Part::Selection: acc = 3; break;
                case kitems::sets::Part::ItemState: acc = 4; break;
                case kitems::sets::Part::Owner: acc = 5; break;
            }
            sim::read_other(&ps, nullptr, acc, e);
            return static_cast<const uint8_t*>(ps.ptr);
        }
        uint32_t stamp(uint32_t pide, uint32_t item) override { return (pide ^ item) | 1u; }
    } reader;

    kitems::sets::SetModel snap{};
    check(kitems::sets::read_model(reader, layout, sim::kPlayer, &snap) == kitems::sets::SnapStatus::Ok,
          "setexec: captured initial snapshot");

    kitems::sets::SetJob job{};
    job.ticket = 1;
    job.player = sim::kPlayer;
    job.prefix.world_epoch = 7;
    job.prefix.player = sim::kPlayer;
    kitems::sets::encode(job.prefix, snap, &job.baseline);
    job.count = 1;
    KilnSetOpV1 op{};
    op.size = sizeof(op);
    op.equipment_slot = 10;  // Ring0
    op.kind = 1;             // equip item entity (pide)
    op.item_entity = sim::kRingPide;
    op.item_id = sim::kRingItem;
    op.expected_count = 1;
    op.instance_stamp = (sim::kRingPide ^ sim::kRingItem) | 1u;
    job.entries[0] = op;

    int fake_calls = 0;
    uint64_t seen_from = 0;
    uint8_t seen_slot = 0xFF;
    KilnResult inject_rc = KILN_OK;

    auto fake_eq = gf::items::equipItem::set_fake(
        [&](void* out_ptr, void*, uint64_t from, uint8_t slot) -> gf::CallResult<void*> {
            ++fake_calls;
            seen_from = from;
            seen_slot = slot;
            if (inject_rc != KILN_OK) return {inject_rc, nullptr};
            auto* out = static_cast<kitems::Result12*>(out_ptr);
            *out = {};
            // Move Ring from bp[0] to eq[0], update ItemState/Owner, queue selection for commit.
            const uint64_t dst = KILN_SLOT_ID(sim::kEqInv, 0);
            sim::write_slot(sim::W.eq, 0, sim::kRingItem, 1, sim::kRingPide);
            sim::write_slot(sim::W.bp, 0, 0, 0, 0);
            sim::put64(sim::W.state, 0, dst);
            sim::put32(sim::W.owner_comp, 0, sim::kEqInv);
            sim::W.pending_ring_sel = true;
            sim::W.pending_ring_cell = dst;
            return {KILN_OK, out_ptr};
        });
    check(fake_eq.ok(), "setexec: ScopedFake installed on items.equipItem");

    alignas(16) uint8_t tx[512] = {};
    kitems::sets::SetOutcome out{};
    kitems::set_run(a, sim::kPlayer, tx, job, &out);
    check(out.status == kitems::sets::SetStatus::Done && !out.engine_fault,
          "setexec: set_run completed Done through items.equipItem ScopedFake");
    check(fake_calls == 1 && seen_from == KILN_SLOT_ID(sim::kBpInv, 0) && seen_slot == 10,
          "setexec: items.equipItem received exact fromSlot and equipSlot (Ring0=10)");
    check(sim::W.commits == 1 && sim::W.rollbacks == 0 && sim::W.frees == 1,
          "setexec: committed once and freed arrays once");

    // Non-fault gate refusal (KILN_ERR_UNAVAILABLE) must roll back + free cleanly without marking engine_fault/seh!
    sim::reset_for_setexec();
    fake_calls = 0;
    inject_rc = KILN_ERR_UNAVAILABLE;
    out = kitems::sets::SetOutcome{};
    kitems::set_run(a, sim::kPlayer, tx, job, &out);
    check(fake_calls == 1 && out.status == kitems::sets::SetStatus::Unavailable && !out.engine_fault && !out.seh &&
              sim::W.commits == 0 && sim::W.rollbacks == 1 && sim::W.frees == 1,
          "setexec: non-fault KILN_ERR_UNAVAILABLE rolls back and frees cleanly with SetStatus::Unavailable");

    // Fault case: KILN_GF_ERR_FAULTED stops set_run without rollback (engine_fault=true, seh=true).
    sim::reset_for_setexec();
    fake_calls = 0;
    inject_rc = KILN_GF_ERR_FAULTED;
    out = kitems::sets::SetOutcome{};
    kitems::set_run(a, sim::kPlayer, tx, job, &out);
    check(fake_calls == 1 && out.status == kitems::sets::SetStatus::InvariantFailure && out.engine_fault && out.seh &&
              sim::W.commits == 0 && sim::W.rollbacks == 0 && sim::W.frees == 0,
          "setexec: KILN_GF_ERR_FAULTED stops set_run with engine_fault=true, seh=true, zero commits/rollbacks");

    // Layout path (execute_layout via set_run): verify non-fault KILN_ERR_WRONG_THREAD rolls back cleanly,
    // while KILN_GF_ERR_FAULTED aborts with engine_fault=true, seh=true.
    kitems::sets::SetJob layout_job = job;
    KilnLayoutSlotV1 lslot{};
    lslot.size = sizeof(lslot);
    lslot.equipment_slot = 10;
    lslot.worn_kind = KILN_LAYOUT_NOTHING;
    lslot.incoming_kind = KILN_LAYOUT_ITEM;
    lslot.incoming_entity = sim::kRingPide;
    lslot.incoming_item = sim::kRingItem;
    lslot.incoming_stamp = (sim::kRingPide ^ sim::kRingItem) | 1u;
    lslot.source_cell = KILN_SLOT_ID(sim::kBpInv, 0);
    layout_job.layout.push_back(lslot);

    sim::reset_for_setexec();
    fake_calls = 0;
    inject_rc = KILN_ERR_WRONG_THREAD;
    out = kitems::sets::SetOutcome{};
    kitems::set_run(a, sim::kPlayer, tx, layout_job, &out);
    check(fake_calls == 1 && out.status == kitems::sets::SetStatus::Unavailable && !out.engine_fault && !out.seh &&
              sim::W.commits == 0 && sim::W.rollbacks == 1 && sim::W.frees == 1,
          "setexec layout: non-fault KILN_ERR_WRONG_THREAD rolls back and frees cleanly with SetStatus::Unavailable");

    sim::reset_for_setexec();
    fake_calls = 0;
    inject_rc = KILN_GF_ERR_FAULTED;
    out = kitems::sets::SetOutcome{};
    kitems::set_run(a, sim::kPlayer, tx, layout_job, &out);
    check(fake_calls == 1 && out.status == kitems::sets::SetStatus::InvariantFailure && out.engine_fault && out.seh &&
              sim::W.commits == 0 && sim::W.rollbacks == 0 && sim::W.frees == 0,
          "setexec layout: KILN_GF_ERR_FAULTED stops with engine_fault=true, seh=true, zero commits/rollbacks");

    // Regression: unequip non-fault KILN_ERR_UNAVAILABLE must roll back cleanly with SetStatus::Unavailable (not Done!).
    {
        sim::reset_for_setexec();
        const uint64_t eq_cell = KILN_SLOT_ID(sim::kEqInv, 0);
        sim::write_slot(sim::W.eq, 0, sim::kRingItem, 1, sim::kRingPide);
        sim::write_slot(sim::W.bp, 0, 0, 0, 0);
        sim::put64(sim::W.state, 0, eq_cell);
        sim::put32(sim::W.owner_comp, 0, sim::kEqInv);
        sim::put64(sim::W.sel, 10 * 8, eq_cell);
        kitems::sets::SetModel worn_snap{};
        check(kitems::sets::read_model(reader, layout, sim::kPlayer, &worn_snap) == kitems::sets::SnapStatus::Ok,
              "setexec unequip: captured worn snapshot");
        kitems::sets::SetJob unequip_job{};
        unequip_job.ticket = 2;
        unequip_job.player = sim::kPlayer;
        unequip_job.prefix.world_epoch = 7;
        unequip_job.prefix.player = sim::kPlayer;
        kitems::sets::encode(unequip_job.prefix, worn_snap, &unequip_job.baseline);
        unequip_job.count = 1;
        KilnSetOpV1 uop{};
        uop.size = sizeof(uop);
        uop.equipment_slot = 10;
        uop.kind = 0;  // unequip
        unequip_job.entries[0] = uop;
        int unequip_calls = 0;
        auto fake_un = gf::items::unequipItem::set_fake(
            [&](void*, void*, uint64_t, uint8_t) -> gf::CallResult<void*> {
                ++unequip_calls;
                return {KILN_ERR_UNAVAILABLE, nullptr};
            });
        out = kitems::sets::SetOutcome{};
        kitems::set_run(a, sim::kPlayer, tx, unequip_job, &out);
        check(unequip_calls == 1 && out.status == kitems::sets::SetStatus::Unavailable && !out.engine_fault && !out.seh &&
                  sim::W.commits == 0 && sim::W.rollbacks == 1 && sim::W.frees == 1,
              "setexec: non-fault unequip KILN_ERR_UNAVAILABLE rolls back cleanly with SetStatus::Unavailable");
    }

    // Regression: non-fault inventoryTxInit unavailability returns SetStatus::Unavailable without engine_fault/seh or rollback.
    {
        sim::reset_for_setexec();
        inject_rc = KILN_OK;
        fake_calls = 0;
        sim_fakes[3] = gf::items::inventoryTxInit::set_fake(
            [](void*, const void*) -> KilnResult { return KILN_ERR_UNAVAILABLE; });
        out = kitems::sets::SetOutcome{};
        kitems::set_run(a, sim::kPlayer, tx, job, &out);
        check(fake_calls == 0 && out.status == kitems::sets::SetStatus::Unavailable && !out.engine_fault && !out.seh &&
                  sim::W.commits == 0 && sim::W.rollbacks == 0 && sim::W.frees == 0,
              "setexec: non-fault tx_open KILN_ERR_UNAVAILABLE returns Unavailable without engine_fault/seh");
        sim_fakes[3] = gf::items::inventoryTxInit::set_fake([](void* t, const void* s) { sim::tx_init(t, s); });
    }

    // Regression: non-fault inventoryCommit unavailability rolls back, verifies restoration, and returns SetStatus::Unavailable.
    {
        sim::reset_for_setexec();
        inject_rc = KILN_OK;
        fake_calls = 0;
        sim_fakes[4] = gf::items::inventoryCommit::set_fake(
            [](void*) -> KilnResult { return KILN_ERR_UNAVAILABLE; });
        out = kitems::sets::SetOutcome{};
        kitems::set_run(a, sim::kPlayer, tx, job, &out);
        check(fake_calls == 1 && out.status == kitems::sets::SetStatus::Unavailable && !out.engine_fault && !out.seh &&
                  sim::W.commits == 0 && sim::W.rollbacks == 1 && sim::W.frees == 1,
              "setexec: non-fault commit KILN_ERR_UNAVAILABLE rolls back cleanly with SetStatus::Unavailable");
        sim_fakes[4] = gf::items::inventoryCommit::set_fake([](void* t) { sim::commit(t); });
    }

    fake_eq.reset();
    sim_fakes.clear();
    gf::bind(nullptr);
}

void test_engine_give_equip_through_game_functions() {
    MockHost host;
    host.side = KILN_SIDE_SERVER;
    host.symbols["items/EquipItem"] = host.image_base + 0x30000;
    host.owner_names[g_items_owner_val] = "kiln.items";
    GameFunctionsCore core(host.make_env(false));
    gf::bind(core.table());
    auto sim_fakes = sim::install_sim_fakes();

    auto setup_plain_ammo = [] {
        sim::reset_for_setexec();
        // Plain arrows in selected cell bp[0], spare empty cell bp[3] for evacuated old stack.
        sim::write_slot(sim::W.bp, 0, sim::kOldArrowItem, 20, 0);
        const uint64_t cell = KILN_SLOT_ID(sim::kBpInv, 0);
        sim::put64(sim::W.sel, 15 * 8, cell);  // slot 15 selected -> engine.cpp:2223 hits EquipItem!
        // Fill arrow ItemInfo: slot_type for slot 15, category=8 (Ammunition), max_stack=250, flags=0 (plain)
        auto fill_ammo = [](uint8_t* info) {
            std::memset(info, 0, 512);
            info[0x104] = kitems::slot_type_of(15);
            info[0xCC] = 8;
            const uint16_t max_stack = 250;
            std::memcpy(info + kitems::E.item_max_stack, &max_stack, 2);
        };
        fill_ammo(sim::W.arrow_info);
        fill_ammo(sim::W.old_arrow_info);
    };

    setup_plain_ammo();
    int eq_calls = 0;
    uint64_t seen_target = 0;
    uint8_t seen_slot = 0xFF;
    KilnResult eq_rc = KILN_OK;

    auto fake_eq = gf::items::equipItem::set_fake(
        [&](void* out_ptr, void*, uint64_t target, uint8_t slot) -> gf::CallResult<void*> {
            ++eq_calls;
            seen_target = target;
            seen_slot = slot;
            if (eq_rc != KILN_OK) return {eq_rc, nullptr};
            auto* out = static_cast<kitems::Result12*>(out_ptr);
            *out = {};
            return {KILN_OK, out_ptr};
        });
    check(fake_eq.ok(), "engine: ScopedFake installed on items.equipItem");

    const auto a = sim::make_access();
    alignas(16) uint8_t tx[512] = {};
    KilnItemsGiveEquipRequest req{};
    req.size = sizeof(req);
    req.player = sim::kPlayer;
    req.item = sim::kArrowItem;
    req.count = 50;
    req.equipment_slot = 15;
    KilnItemsEquipResult res{};
    res.size = sizeof(res);
    unsigned long code = 0;

    check(kitems::run_give_equip(a, req, tx, &res, &code) && res.status == KILN_ITEMS_DONE,
          "engine: run_give_equip plain-over-plain ammo succeeded through items.equipItem ScopedFake");
    check(eq_calls == 1 && seen_target == KILN_SLOT_ID(sim::kBpInv, 0) && seen_slot == 15,
          "engine: items.equipItem received exact target slot and equipment_slot=15");
    check(sim::W.commits == 1 && sim::W.rollbacks == 0 && sim::W.frees == 1,
          "engine: committed once and freed once");

    // Fault case: KILN_GF_ERR_FAULTED must roll back tx, free arrays, return false, set code=KILN_GF_ERR_FAULTED!
    setup_plain_ammo();
    eq_calls = 0;
    eq_rc = KILN_GF_ERR_FAULTED;
    res = KilnItemsEquipResult{};
    res.size = sizeof(res);
    code = 0;
    check(!kitems::run_give_equip(a, req, tx, &res, &code),
          "engine: KILN_GF_ERR_FAULTED makes run_give_equip return false");
    check(eq_calls == 1 && code == static_cast<unsigned long>(KILN_GF_ERR_FAULTED) &&
              res.status == KILN_ITEMS_UNAVAILABLE && sim::W.commits == 0 && sim::W.rollbacks == 1 && sim::W.frees == 1,
          "engine: KILN_GF_ERR_FAULTED rolled back tx, freed arrays, never committed, set UNAVAILABLE");

    // Non-fault unavailability: rolls back cleanly, returns true with KILN_ITEMS_REFUSED (does not break equip permanently).
    setup_plain_ammo();
    eq_calls = 0;
    eq_rc = KILN_ERR_UNAVAILABLE;
    res = KilnItemsEquipResult{};
    res.size = sizeof(res);
    code = 0;
    check(kitems::run_give_equip(a, req, tx, &res, &code) && res.status == KILN_ITEMS_REFUSED &&
              sim::W.commits == 0 && sim::W.rollbacks == 1 && sim::W.frees == 1,
          "engine: non-fault KILN_ERR_UNAVAILABLE rolls back cleanly with KILN_ITEMS_REFUSED");

    // Regression: KILN_GF_ERR_FAULTED from readOther inside give_equip_run (via stack_at/other_sized)
    // must propagate to run_give_equip (return false, code=KILN_GF_ERR_FAULTED) and must not leak t_gf_faulted.
    {
        setup_plain_ammo();
        eq_calls = 0;
        eq_rc = KILN_OK;
        int inv_reads = 0;
        sim_fakes[0] = gf::world::readOther::set_fake(
            [&](void* out_p, void* st, uint64_t acc, uint32_t e) -> gf::CallResult<void*> {
                // Let preflight succeed, then fault the post-transfer stack_at read while tx is open.
                if (acc == 2 && ++inv_reads == 5) return {KILN_GF_ERR_FAULTED, nullptr};
                return {KILN_OK, sim::read_other(static_cast<kitems::PtrSize*>(out_p), st, acc, e)};
            });
        res = KilnItemsEquipResult{};
        res.size = sizeof(res);
        code = 0;
        check(!kitems::run_give_equip(a, req, tx, &res, &code),
              "engine: readOther KILN_GF_ERR_FAULTED inside give_equip_run makes run_give_equip return false");
        check(code == static_cast<unsigned long>(KILN_GF_ERR_FAULTED) &&
                  res.status == KILN_ITEMS_UNAVAILABLE && sim::W.commits == 0 && sim::W.rollbacks == 1 && sim::W.frees == 1,
              "engine: readOther KILN_GF_ERR_FAULTED rolled back tx without committing and set code=KILN_GF_ERR_FAULTED");
        // Verify t_gf_faulted was restored and a subsequent call succeeds cleanly.
        sim_fakes[0] = gf::world::readOther::set_fake(
            [](void* out_p, void* st, uint64_t acc, uint32_t e) -> void* {
                return sim::read_other(static_cast<kitems::PtrSize*>(out_p), st, acc, e);
            });
        setup_plain_ammo();
        res = KilnItemsEquipResult{};
        res.size = sizeof(res);
        code = 0;
        check(kitems::run_give_equip(a, req, tx, &res, &code) && res.status == KILN_ITEMS_DONE,
              "engine: run_give_equip recovers cleanly after prior readOther fault (no t_gf_faulted leak)");
    }

    fake_eq.reset();
    sim_fakes.clear();
    gf::bind(nullptr);
}

// ---- Test 4: GameFunctionsCore ScopedFake, before+cancel, and override conflict reporting ---------------------------

void test_game_functions_contracts() {
    MockHost host;
    host.side = KILN_SIDE_SERVER;
    host.symbols["items/EquipItem"] = host.image_base + 0x40000;
    host.owner_names[10] = "mod.alpha";
    host.owner_names[20] = "mod.beta";
    host.owner_names[30] = "mod.gamma";

    GameFunctionsCore core(host.make_env(true));
    const KilnGateFunctionsApi* api = core.table();
    gf::bind(api);

    // 4a. ScopedFake offline testing: active inside scope, automatically cleared on scope exit.
    kitems::Result12 out{};
    int tx_buf = 0;
    {
        int calls = 0;
        auto fake = gf::items::equipItem::set_fake([&](void* o, void* t, uint64_t f, uint8_t s) -> void* {
            ++calls;
            check(o == &out && t == &tx_buf && f == KILN_SLOT_ID(101, 2) && s == 10,
                  "ScopedFake: received exact typed arguments");
            return o;
        });
        check(fake.ok(), "ScopedFake: set_fake succeeded");
        auto r = gf::items::equipItem::call(10, &out, &tx_buf, KILN_SLOT_ID(101, 2), 10);
        check(r.ok() && r.value == &out && calls == 1, "ScopedFake: call routed through fake and returned &out");
    }
    // After ScopedFake destruction, call_with_frame is null on MockHost -> KILN_ERR_UNAVAILABLE (proving fake cleared!).
    auto after_clear = gf::items::equipItem::call(10, &out, &tx_buf, KILN_SLOT_ID(101, 2), 10);
    check(after_clear.status == KILN_ERR_UNAVAILABLE, "ScopedFake: cleared on scope exit");

    // 4b. before + cancel cancellation on items.equipItem!
    int fake_runs = 0;
    auto fake = gf::items::equipItem::set_fake([&](void* o, void*, uint64_t, uint8_t) -> void* {
        ++fake_runs;
        return o;
    });
    std::vector<std::string> order;
    uint8_t low_saw_slot = 0xFF;
    bool after_saw_cancelled = false;
    uint8_t after_saw_slot = 0xFF;
    void* after_saw_result = nullptr;
    bool observe_saw_cancelled = false;
    void* observe_saw_result = nullptr;

    auto sub_before_hi = gf::items::equipItem::before(
        10,
        [&](gf::items::equipItem::BeforeEvent& ev) {
            order.push_back("before_hi");
            ev.equipSlot = 11;  // mutate Ring0 (10) -> Ring1 (11)
        },
        100);
    auto sub_before_lo = gf::items::equipItem::before(
        20,
        [&](gf::items::equipItem::BeforeEvent& ev) {
            order.push_back("before_lo");
            low_saw_slot = ev.equipSlot;
            static_cast<kitems::Result12*>(ev.resultOut)->error = 0x11;
            ev.cancel(ev.resultOut);
        },
        50);
    auto sub_before_skipped = gf::items::equipItem::before(
        30,
        [&](gf::items::equipItem::BeforeEvent&) {
            order.push_back("before_skipped");  // must not run after cancel!
        },
        10);
    auto sub_after = gf::items::equipItem::after(
        10,
        [&](gf::items::equipItem::AfterEvent& ev) {
            order.push_back("after");
            after_saw_cancelled = ev.cancelled();
            after_saw_slot = ev.equipSlot;
            after_saw_result = ev.result();
        },
        0);
    auto sub_obs = gf::items::equipItem::observe(
        20,
        [&](const gf::items::equipItem::Event& ev) {
            order.push_back("observe");
            observe_saw_cancelled = ev.cancelled();
            observe_saw_result = ev.result();
        },
        0);
    check(sub_before_hi && sub_before_lo && sub_before_skipped && sub_after && sub_obs,
          "before+cancel: all subscribers installed");

    out = {};
    auto inv_res = gf::items::equipItem::invoke_for_test(&out, &tx_buf, KILN_SLOT_ID(101, 0), 10);
    check(inv_res.ok() && inv_res.value == &out && out.error == 0x11,
          "before+cancel: invoke_for_test returned cancelled result &out with error 0x11");
    check(fake_runs == 0, "before+cancel: active fake/original was skipped");
    check(low_saw_slot == 11 && after_saw_cancelled && after_saw_slot == 11 && after_saw_result == &out &&
              observe_saw_cancelled && observe_saw_result == &out,
          "before+cancel: arg mutation, cancelled() flag, and custom return value propagated to after & observe");
    check(order.size() == 4 && order[0] == "before_hi" && order[1] == "before_lo" && order[2] == "after" &&
              order[3] == "observe",
          "before+cancel: lower-priority before skipped after cancel; after + observe ran in order");

    // 4c. Override mode denial on shipped items.equipItem (modes do not include OVERRIDE).
    KilnGameFuncSubDesc ov_desc{};
    ov_desc.size = sizeof(ov_desc);
    ov_desc.func_id = gf::items::equipItem::kStableId;
    ov_desc.phase = KILN_GF_PHASE_OVERRIDE;
    KilnHandle h_denied = 0;
    auto dummy_ov = [](KilnGameFuncCall*, void*) {};
    check(api->subscribe(10, &ov_desc, +dummy_ov, nullptr, &h_denied) == KILN_GF_ERR_MODE_DENIED,
          "override: shipped items.equipItem denies KILN_GF_PHASE_OVERRIDE with KILN_GF_ERR_MODE_DENIED");

    sub_before_hi.reset();
    sub_before_lo.reset();
    sub_before_skipped.reset();
    sub_after.reset();
    sub_obs.reset();
    fake.reset();
    gf::bind(nullptr);

    // 4d. Override conflict reporting on an override-enabled items.equipItem descriptor!
    size_t equip_idx = kiln::gate::functions_schema::kFunctionCount;
    for (size_t i = 0; i < kiln::gate::functions_schema::kFunctionCount; ++i) {
        if (kiln::gate::functions_schema::kFunctions[i].stable_id == gf::items::equipItem::kStableId) {
            equip_idx = i;
            break;
        }
    }
    check(equip_idx < kiln::gate::functions_schema::kFunctionCount,
          "override conflict: located items.equipItem descriptor by stable_id");
    kiln::gate::functions_schema::FuncDesc ov_func = kiln::gate::functions_schema::kFunctions[equip_idx];
    ov_func.modes |= KILN_GF_MODE_OVERRIDE;
    const KilnSig ov_sig = kiln::gate::functions_schema::kSigs[equip_idx];

    MockHost ov_host;
    ov_host.side = KILN_SIDE_SERVER;
    ov_host.symbols["items/EquipItem"] = ov_host.image_base + 0x50000;
    ov_host.owner_names[10] = "mod.alpha";
    ov_host.owner_names[20] = "mod.beta";

    GameFunctionsCore ov_core(ov_host.make_env(true), &ov_func, 1, &ov_sig);
    const KilnGateFunctionsApi* ov_api = ov_core.table();

    struct OvCtx {
        const KilnGateFunctionsApi* api;
        int runs = 0;
        bool call_orig = false;
    };
    OvCtx ov_a{ov_api, 0, false};
    OvCtx ov_b{ov_api, 0, true};
    auto ov_cb = [](KilnGameFuncCall* c, void* u) {
        auto* ctx = static_cast<OvCtx*>(u);
        ++ctx->runs;
        if (ctx->call_orig) ctx->api->call_original(c);
    };
    int base_runs = 0;
    auto ov_fake = gf::items::equipItem::set_fake(ov_api, [&](void* o, void*, uint64_t, uint8_t) -> void* {
        ++base_runs;
        return o;
    });

    KilnGameFuncSubDesc d1{};
    d1.size = sizeof(d1);
    d1.func_id = gf::items::equipItem::kStableId;
    d1.phase = KILN_GF_PHASE_OVERRIDE;
    d1.label = KilnStr{"alpha.equipOverride", 19};
    KilnHandle h1 = 0, h2 = 0;
    check(ov_api->subscribe(10, &d1, +ov_cb, &ov_a, &h1) == KILN_OK, "override conflict: first override subscribed");
    KilnGameFuncSubDesc d2 = d1;
    d2.label = KilnStr{"beta.equipOverride", 18};
    check(ov_api->subscribe(20, &d2, +ov_cb, &ov_b, &h2) == KILN_OK, "override conflict: second override subscribed");

    KilnGameFuncInfo info{};
    info.size = sizeof(info);
    check(ov_api->info(gf::items::equipItem::kStableId, &info) == KILN_OK && info.override_count == 2 &&
              info.conflict_count == 1,
          "override conflict: info reports override_count == 2 and conflict_count == 1");

    auto ov_inv = gf::items::equipItem::invoke_for_test(ov_api, &out, &tx_buf, KILN_SLOT_ID(101, 0), 10);
    check(ov_inv.ok() && ov_a.runs == 0 && ov_b.runs == 1 && base_runs == 1,
          "override conflict: later override (mod.beta) wins and calls original once");

    const std::string report_text = ov_core.report_json_string();
    const auto report = json::parse(report_text, nullptr, false);
    check(report.is_object() && report.contains("conflicts") && report["conflicts"].is_array() &&
              report["conflicts"].size() == 1 &&
              report["conflicts"][0].value("function", "") == "items.equipItem" &&
              report["conflicts"][0].value("winner", "") == "mod.beta",
          "override conflict: report_json records items.equipItem override conflict with winner mod.beta");

    ov_api->unsubscribe(h1);
    ov_api->unsubscribe(h2);
    ov_fake.reset();
}

}  // namespace

// ---- External stubs required by linked production TUs (client_items.cpp, setexec.cpp, engine.cpp) -------------------

namespace kitems {

const KilnApi* items_api() { return &kFakeApi; }
KilnOwner items_owner() { return g_items_owner_val; }
void items_log(int, const char*, ...) {}
uint64_t current_step() { return 1; }
uint32_t stamp_for(uint32_t pide, uint32_t item) { return (pide ^ item) | 1u; }
void stamp_destroyed(uint32_t, uint32_t) {}
KilnResult name_of_client(uintptr_t, KilnEntity, char*, uint32_t, uint32_t*) { return KILN_ERR_NOT_FOUND; }
void names_client_world_closed() {}
void pide_commit(void* tx, void(KILN_CALL* commit_fn)(void*), const PideOptions&) { commit_fn(tx); }
void pide_commit(void* tx, void(KILN_CALL* commit_fn)(void*), uint32_t, uint8_t, uint32_t) { commit_fn(tx); }
void equip_setup_block(const Access&, KilnEntity, bool, uint8_t* s) { std::memset(s, 0, kSetupBlock); }
void sets_full_parts(uint32_t) {}
const sets::SetLayout* sets_layout(char*, size_t) {
    static const sets::SetLayout kLayout{};
    return &kLayout;
}
sets::PlanOptions sets_plan_options() { return sets::PlanOptions{}; }

}  // namespace kitems

int main() {
    test_client_items_through_game_functions();
    test_setexec_through_game_functions();
    test_engine_give_equip_through_game_functions();
    test_game_functions_contracts();
    std::printf("game_functions_equip_pilot_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
