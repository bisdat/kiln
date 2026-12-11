// SPDX-License-Identifier: MIT
// gate: binder inventoryState (kiln.items.client: the client world's inventories read; the local player's own transfer and equip requests handed to the game client's UI dispatcher, which the server checks and performs)
// gate: raw-function (non-function switch-case and event-hash address anchors: clientitems/UiTransferCase, clientitems/UiEquipCase, clientitems/ChangeEquipEventHash)
// kiln.items.client (since 0.2.0-dev.32.13, equips since 0.2.0-dev.32.33): a game client's own view of inventories, and
// the local player's item moves and equips sent the way the game's inventory windows send them, so a joined player's
// mods work on any server. ABI: native/core/abi/services/kiln_items_client.h; pure part: client_items_logic.h (host test
// tests/client_items_test.cpp); symbols: sigdb client.d/client-item-moves.json, client.d/client-item-equip.json
// (tools/sigport/tests/test_client_item_moves.py, test_client_item_equip.py).
//
// Credit: GreeneyeDS's MIT mods Quick Deposit (enshrouded-quick-deposit src/client.cpp) and Find (find-enshrouded
// src/find.cpp) found the path: the per-frame UI command loop, the client behind the application, the UI dispatcher and
// its transfer command. Kiln reads every value of it per build (sigdb, kiln.types by name) instead of compiling them in.
//
// Reads run on the client world's thread through kiln.items' own readers (engine.h read_inventory / scan_inventories,
// names.cpp) on the client world: nothing is written. Moves and equips: the first submit checks the path against the
// build's reflection and hooks the UI loop's entry; from then on, at the start of each run of the loop (the game's main
// thread), at most one queued command is built into the game's UI command and handed to UiDispatch, exactly where the
// game's own windows' commands go. The game makes TransferItemToInventoryEvent or ChangeEquipmentEvent and sends it in
// the local player's input; the server checks and runs it. Kiln writes no inventory and no input here.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_set>
#include <vector>

#include "../world/transform_layout.h"
#include "client_items.h"
#include "client_items_logic.h"
#include "engine.h"
#include "game_functions/ui.g.h"
#include "game_functions/world.g.h"
#include "kiln_game_enum.hpp"
#include "names.h"
#include "services/kiln_caps.h"
#include "services/kiln_client.h"
#include "services/kiln_hooks.h"
#include "services/kiln_items_client.h"
#include "xfer.h"

namespace kitems {
namespace {

namespace cm = client_moves;
namespace gf = kiln::gate::functions;
#define CILOGI(...) items_log(KILN_LOG_INFO, __VA_ARGS__)
#define CILOGW(...) items_log(KILN_LOG_WARN, __VA_ARGS__)

constexpr const char* kMoves = "items.client_moves";   // the sigdb feature (client-item-moves.json)
constexpr const char* kEquips = "items.client_equip";  // the sigdb feature (client-item-equip.json)
constexpr const char* kReads = "items.client_reads";   // this service's row for the reads
constexpr const char* kEvent = "keen::ecs::TransferItemToInventoryEvent";
constexpr const char* kActions = "keen::InventoryActionType";
constexpr const char* kFlags = "keen::ecs::TransferItemToInventoryFlag";
constexpr const char* kEquipEvent = "keen::ecs::ChangeEquipmentEvent";
constexpr const char* kEquipAction = "keen::ecs::ChangeEquipment";
constexpr const char* kEquipSlots = "keen::EquipmentSlot";
// KILN_ITEMS_CLIENT_AMOUNT_* and _FLAG_* name the game's values; kiln.types gives their numbers on each build
constexpr const char* kActionNames[5] = {"One", "Half", "All", "CustomAmount", "Destroy"};
constexpr const char* kFlagNames[6] = {nullptr, "RefillStacks", "MoveAllStacks", "ToActionbar", "ToBackpack", "Gifting"};
// KILN_ITEMS_CLIENT_EQUIP_* (0..19) name keen::EquipmentSlot values by reflection name
constexpr const char* kEquipSlotNames[KILN_ITEMS_CLIENT_EQUIP_COUNT] = {
    "Vanity_Head",   "Vanity_UpperBody", "Vanity_Arms", "Vanity_LowerBody", "Vanity_Feet",
    "Armour_Head",   "Armour_UpperBody", "Armour_Arms", "Armour_LowerBody", "Armour_Feet",
    "Ring0",         "Ring1",            "RangedWeapon", "Shield",          "Arrow",
    "Spell",         "FishingBait",      "HookShot",     "Glider",          "Backpack",
};

// What the transfer and equip cases write where (sigdb captures), and the event field each must be (kiln.types).
struct EventField {
    const char* capture;
    const char* field;
    uint32_t width;  // the case's store (pinned by the sigdb pattern): the field's size must be it
};
constexpr EventField kEventFields[] = {
    {"clientitems/event.player", "playerEntityId", 4}, {"clientitems/event.target", "targetInventoryId", 4},
    {"clientitems/event.target_slot", "targetSlotId", 8}, {"clientitems/event.source", "sourceInventoryId", 4},
    {"clientitems/event.source_slot", "sourceSlotId", 8}, {"clientitems/event.type", "type", 1},
    {"clientitems/event.flags", "flags", 1}, {"clientitems/event.amount", "amount", 2},
};
constexpr int kEventFieldCount = sizeof kEventFields / sizeof kEventFields[0];

constexpr EventField kEquipEventFields[] = {
    {"clientitems/equip_event.player", "playerEntityId", 4},
    {"clientitems/equip_event.slot", "inventorySlotId", 8},
    {"clientitems/equip_event.eq_slot", "equipmentSlot", 1},
    {"clientitems/equip_event.type", "type", 1},
};
constexpr int kEquipEventFieldCount = sizeof kEquipEventFields / sizeof kEquipEventFields[0];

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
std::atomic<const KilnClientApi*> g_client{nullptr};
std::atomic<bool> g_reads{false};
std::atomic<int> g_moves{0};        // 0 off (not resolved), 1 resolved (checked at first submit), 2 checked and hooked
std::atomic<bool> g_moves_off{false};  // latched off until restart: a failed check or a fault
std::atomic<int> g_equips{0};       // 0 off (not resolved), 1 resolved (checked at first equip), 2 checked and hooked
std::atomic<bool> g_equips_off{false};
std::atomic<bool> g_world_verified{false};
std::atomic<bool> g_hooked{false};
std::atomic<uint32_t> g_pending{0};  // queued + in flight: the UI loop reads it without the lock
std::atomic<uint64_t> g_sent{0};
std::atomic<uint64_t> g_equips_sent{0};

std::mutex g_mu;  // the queue, details, retired owners, first-submit checks
cm::Queue g_queue;
std::unordered_set<KilnOwner> g_retired;
char g_detail[160] = "not resolved yet";
char g_equip_detail[160] = "not resolved yet";

// Set by resolve (before any submit) and ensure_*_checked (under g_mu, before state = 2): read after that.
cm::CommandLayout g_cmd;
cm::GameValues g_values;
cm::EquipCommandLayout g_equip_cmd;
cm::EquipGameValues g_equip_values;
bool g_shared_ok = false;
int64_t g_client_host = 0, g_host_client = 0, g_client_world = 0, g_client_input = 0, g_input_world = 0;
int64_t g_last = -1, g_index_at = 0, g_cases_at = 0;
int64_t g_event_size = 0, g_equip_event_size = 0;
int64_t g_event_at[kEventFieldCount] = {};
int64_t g_equip_event_at[kEquipEventFieldCount] = {};
uint8_t g_command = 0;
uint8_t g_equip_command = 0;
uintptr_t g_equip_hash_addr = 0;

KilnStr str(const char* s) { return KilnStr{s, std::strlen(s)}; }
uint64_t now_ms() { return GetTickCount64(); }
bool cst(const char* n, int64_t* out) { return g_api->constant(str(n), out) == KILN_OK; }
bool sym(const char* n, uintptr_t* out) { return g_api->symbol(str(n), out) == KILN_OK && *out; }

void set_detail_locked(const char* why) { std::snprintf(g_detail, sizeof g_detail, "%s", why); }
void set_equip_detail_locked(const char* why) { std::snprintf(g_equip_detail, sizeof g_equip_detail, "%s", why); }

void report(const char* row, uint32_t state, uint32_t reason, const char* why) {
    const auto* caps = static_cast<const KilnCapsApi*>(g_api ? g_api->service(str(KILN_CAPS_SERVICE), KILN_CAPS_VERSION) : nullptr);
    if (caps && caps->report) caps->report(g_owner, str(row), state, reason, str(why));
}

void drop_kind_locked(cm::EntryKind kind, const char* why, char* dst, size_t cap) {
    std::snprintf(dst, cap, "%s", why);
    g_queue.drop_kind(kind, KILN_ITEMS_CLIENT_MOVE_DROPPED);
    g_pending = g_queue.queued();
}

// Moves or equips off until the game restarts, with that row saying why. Takes g_mu unless the caller holds it.
void latch_moves_off(uint32_t reason, const char* why, bool locked) {
    g_moves_off = true;
    CILOGW("client moves are off: %s", why);
    report(kMoves, KILN_CAP_UNAVAILABLE, reason, why);
    if (locked) {
        drop_kind_locked(cm::EntryKind::Move, why, g_detail, sizeof g_detail);
        return;
    }
    std::lock_guard lock(g_mu);
    drop_kind_locked(cm::EntryKind::Move, why, g_detail, sizeof g_detail);
}

void latch_equips_off(uint32_t reason, const char* why, bool locked) {
    g_equips_off = true;
    CILOGW("client equips are off: %s", why);
    report(kEquips, KILN_CAP_UNAVAILABLE, reason, why);
    if (locked) {
        drop_kind_locked(cm::EntryKind::Equip, why, g_equip_detail, sizeof g_equip_detail);
        return;
    }
    std::lock_guard lock(g_mu);
    drop_kind_locked(cm::EntryKind::Equip, why, g_equip_detail, sizeof g_equip_detail);
}

const KilnClientApi* client_api() {
    const KilnClientApi* c = g_client.load(std::memory_order_acquire);
    if (!c && g_api) {
        c = static_cast<const KilnClientApi*>(g_api->service(str(KILN_CLIENT_SERVICE), KILN_CLIENT_VERSION));
        g_client.store(c, std::memory_order_release);
    }
    return c;
}

bool client_state(KilnClientState* cs) {
    *cs = KilnClientState{};
    cs->size = sizeof *cs;
    const KilnClientApi* c = client_api();
    return c && c->state && c->state(cs) == KILN_OK;
}

// ---- guarded game reads (no C++ objects with destructors inside __try) ----
bool copy_guarded(void* dst, uintptr_t src, size_t n) {
    __try {
        std::memcpy(dst, reinterpret_cast<const void*>(src), n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// The exe's mapped size (its PE header), 0 when unreadable.
uint64_t image_size(uintptr_t base) {
    IMAGE_DOS_HEADER dos{};
    IMAGE_NT_HEADERS64 nt{};
    if (!base || !copy_guarded(&dos, base, sizeof dos) || dos.e_magic != IMAGE_DOS_SIGNATURE) return 0;
    if (!copy_guarded(&nt, base + static_cast<uintptr_t>(dos.e_lfanew), sizeof nt) || nt.Signature != IMAGE_NT_SIGNATURE) return 0;
    return nt.OptionalHeader.SizeOfImage;
}

// The command id of a UiDispatch case: its address looked up in the dispatcher's two tables (image-relative).
uint32_t find_command(uintptr_t dispatch_case, const char* case_name, int64_t last, int64_t index_at, int64_t cases_at,
                      char* why, size_t cap) {
    const auto base = reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr));
    const uint64_t size = image_size(base);
    // command ids are a byte (the dispatcher's movzx): at most 256 of them
    if (!size || last < 0 || last > 0xFF || index_at <= 0 || cases_at <= 0 ||  // kiln-game-value: not a game value: a byte's range
        static_cast<uint64_t>(index_at) + static_cast<uint64_t>(last) + 1 > size || dispatch_case <= base ||
        dispatch_case - base >= size) {
        std::snprintf(why, cap, "UiDispatch's tables are not inside the game's image");
        return 0;
    }
    const uint32_t count = static_cast<uint32_t>(last) + 1;
    std::vector<uint8_t> index(count);
    if (!copy_guarded(index.data(), base + static_cast<uintptr_t>(index_at), count)) {
        std::snprintf(why, cap, "UiDispatch's index table could not be read");
        return 0;
    }
    const uint32_t case_count = static_cast<uint32_t>(*std::max_element(index.begin(), index.end())) + 1;
    std::vector<uint32_t> cases(case_count);
    if (static_cast<uint64_t>(cases_at) + 4ull * case_count > size ||
        !copy_guarded(cases.data(), base + static_cast<uintptr_t>(cases_at), 4ull * case_count)) {
        std::snprintf(why, cap, "UiDispatch's case table could not be read");
        return 0;
    }
    const uint32_t id = cm::command_of(index.data(), count, cases.data(), case_count, static_cast<uint32_t>(dispatch_case - base));
    if (!id) {
        std::snprintf(why, cap, "no command id of UiDispatch leads to %s", case_name);
        return 0;
    }
    if (id > 0xFF) {
        std::snprintf(why, cap, "UiDispatch command id %u for %s does not fit in a byte", id, case_name);
        return 0;
    }
    return id;
}

// [[app + app.client_host] + host.client] = the game client; [client + client.world] and
// [[client + client.input] + input.world] = its worlds. -1: a fault.
int client_of(uintptr_t app, cm::ClientWorldPtrs* out) {
    *out = cm::ClientWorldPtrs{};
    __try {
        const uintptr_t host = *reinterpret_cast<const uintptr_t*>(app + static_cast<uintptr_t>(g_client_host));
        if (!host) return 0;
        const uintptr_t client = *reinterpret_cast<const uintptr_t*>(host + static_cast<uintptr_t>(g_host_client));
        if (!client) return 0;
        out->client = client;
        out->world = *reinterpret_cast<const uintptr_t*>(client + static_cast<uintptr_t>(g_client_world));
        const uintptr_t input = *reinterpret_cast<const uintptr_t*>(client + static_cast<uintptr_t>(g_client_input));
        out->input = input;
        if (input) out->input_world = *reinterpret_cast<const uintptr_t*>(input + static_cast<uintptr_t>(g_input_world));
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return -1;
    }
}

struct TransformRead {
    uintptr_t world;
    KilnEntity entity;
    uint8_t bytes[kw::kTransformMinSize];
    bool found;
};
bool read_transform(TransformRead* r) {
    __try {
        PtrSize ps{};
        const auto res = gf::world::getComponent::call(g_owner, &ps, reinterpret_cast<void*>(r->world),
                                                       kw::kCurrentTransformHash, r->entity);
        if (!res.ok()) return false;
        r->found = ps.ptr && ps.size >= kw::kTransformMinSize;
        if (r->found) std::memcpy(r->bytes, ps.ptr, kw::kTransformMinSize);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// ---- the moves and equips ----

// Installs the shared UiCommandLoop entry hook once for whichever path (moves or equips) is requested first. Under g_mu.
void pump(uintptr_t app);
bool ensure_hook_locked(uint32_t* fail_reason, char* why, size_t cap) {
    if (g_hooked.load(std::memory_order_acquire)) return true;
    auto sub = gf::ui::commandLoop::before(
        g_owner,
        [](const gf::ui::commandLoop::BeforeEvent& ev) {
            if (g_pending.load(std::memory_order_relaxed)) pump(reinterpret_cast<uintptr_t>(ev.application));
        },
        0);
    if (!sub) {
        std::snprintf(why, cap, "hooking the UI command loop failed (status %d)", static_cast<int>(sub.status()));
        *fail_reason = KILN_CAP_REASON_FAULTED;
        return false;
    }
    // Keep live for process lifetime (revoked on owner retirement; avoids calling into kiln-core during DLL_PROCESS_DETACH).
    (void)sub.detach();
    g_hooked.store(true, std::memory_order_release);
    return true;
}

bool check_event_fields(const KilnTypesApi* t, const char* ev_name, int64_t expected_size, const EventField* fields,
                        const int64_t* offsets, int count, const char* kind_label, char* why, size_t cap) {
    if (kiln::game_enum::type_size(t, ev_name) != static_cast<uint64_t>(expected_size)) {
        std::snprintf(why, cap, "the event the %s case allocates is not %s's size", kind_label, ev_name);
        return false;
    }
    for (int i = 0; i < count; ++i) {
        uint64_t at = 0;
        uint32_t size = 0;
        if (!kiln::game_enum::field(t, ev_name, fields[i].field, &at, &size) ||
            at != static_cast<uint64_t>(offsets[i]) || size != fields[i].width) {
            std::snprintf(why, cap, "the %s case writes %s where the build's reflection does not have it", kind_label,
                          fields[i].field);
            return false;
        }
    }
    return true;
}

// The first move submit: the event's layout and the values against the build's reflection, then the UI loop's hook.
// Under g_mu. KILN_OK once checked and hooked; KILN_ERR_UNAVAILABLE otherwise (kiln.types not loaded yet is not latched).
KilnResult ensure_moves_checked() {
    if (g_moves_off.load()) return KILN_ERR_UNAVAILABLE;
    const int moves = g_moves.load(std::memory_order_acquire);
    if (moves == 2) return KILN_OK;
    if (moves != 1) return KILN_ERR_UNAVAILABLE;
    const KilnTypesApi* t = kiln::game_enum::types(g_api);
    if (!t) {
        set_detail_locked("kiln.types is not loaded: the event's layout cannot be checked yet");
        return KILN_ERR_UNAVAILABLE;
    }
    char why[160] = "";
    check_event_fields(t, kEvent, g_event_size, kEventFields, g_event_at, kEventFieldCount, "transfer", why, sizeof why);
    for (int i = 0; i < 4 && !why[0]; ++i) {  // One, Half, All, CustomAmount: the moves need every one
        const int64_t v = kiln::game_enum::value(t, kActions, kActionNames[i]);
        if (v < 0 || v > 0xFF)  // kiln-game-value: not a game value: the event's type is one byte (checked above)
            std::snprintf(why, sizeof why, "%s has no %s on this build", kActions, kActionNames[i]);
        else
            g_values.amount[i] = static_cast<int>(v);
    }
    if (why[0]) {
        latch_moves_off(KILN_CAP_REASON_SYMBOL_MISSING, why, true);
        return KILN_ERR_UNAVAILABLE;
    }
    {  // Destroy, and each flag: one this build does not name refuses only the moves that ask for it
        const int64_t v = kiln::game_enum::value(t, kActions, kActionNames[KILN_ITEMS_CLIENT_AMOUNT_DESTROY]);
        g_values.amount[KILN_ITEMS_CLIENT_AMOUNT_DESTROY] = v >= 0 && v <= 0xFF ? static_cast<int>(v) : -1;  // kiln-game-value: not a game value: one byte
    }
    for (int i = 1; i < 6; ++i) {
        const int64_t v = kiln::game_enum::value(t, kFlags, kFlagNames[i]);
        g_values.flag[i] = v >= 0 && v < 8 ? static_cast<int>(v) : -1;  // kiln-game-value: not a game value: a bit of the event's one-byte flags
    }
    uint32_t fail_reason = KILN_CAP_REASON_FAULTED;
    if (!ensure_hook_locked(&fail_reason, why, sizeof why)) {
        latch_moves_off(fail_reason, why, true);
        return KILN_ERR_UNAVAILABLE;
    }
    set_detail_locked("");
    g_moves.store(2, std::memory_order_release);
    CILOGI("client moves: the UI command loop is hooked (transfer command 0x%02x)", g_command);
    return KILN_OK;
}

// The first equip submit: ChangeEquipmentEvent's size, hash, fields, ChangeEquipment::Equip and EquipmentSlot names
// against the build's reflection, then the shared UI loop's hook. Under g_mu.
KilnResult ensure_equips_checked() {
    if (g_equips_off.load()) return KILN_ERR_UNAVAILABLE;
    const int equips = g_equips.load(std::memory_order_acquire);
    if (equips == 2) return KILN_OK;
    if (equips != 1) return KILN_ERR_UNAVAILABLE;
    const KilnTypesApi* t = kiln::game_enum::types(g_api);
    if (!t) {
        set_equip_detail_locked("kiln.types is not loaded: ChangeEquipmentEvent's layout cannot be checked yet");
        return KILN_ERR_UNAVAILABLE;
    }
    char why[160] = "";
    const KilnType* ev_ty = t->type_by_name(str(kEquipEvent));
    KilnTypeInfo ti{};
    ti.size = sizeof ti;
    uint32_t actual_hash = 0;
    if (!ev_ty || t->type_info(ev_ty, &ti) != KILN_OK) {
        std::snprintf(why, sizeof why, "%s is missing from kiln.types", kEquipEvent);
    } else if (!copy_guarded(&actual_hash, g_equip_hash_addr, sizeof actual_hash) || actual_hash != ti.hash) {
        std::snprintf(why, sizeof why, "clientitems/ChangeEquipEventHash does not match %s", kEquipEvent);
    } else {
        check_event_fields(t, kEquipEvent, g_equip_event_size, kEquipEventFields, g_equip_event_at,
                           kEquipEventFieldCount, "equip", why, sizeof why);
    }
    if (!why[0]) {
        const int64_t equip_op = kiln::game_enum::value(t, kEquipAction, "Equip");
        // kiln-game-value: sigdb clientitems/UiEquipCase pins literal 0x00 for keen::ecs::ChangeEquipment::Equip
        if (equip_op != 0)
            std::snprintf(why, sizeof why, "%s::Equip is not 0 on this build", kEquipAction);
    }
    if (!why[0]) {
        int any_slot = 0;
        for (uint32_t i = 0; i < KILN_ITEMS_CLIENT_EQUIP_COUNT; ++i) {
            const int64_t v = kiln::game_enum::value(t, kEquipSlots, kEquipSlotNames[i]);
            const int mapped = v >= 0 && v <= 0xFF ? static_cast<int>(v) : -1;  // kiln-game-value: not a game value: one byte
            g_equip_values.slots[i] = mapped;
            if (mapped >= 0) ++any_slot;
        }
        if (!any_slot) std::snprintf(why, sizeof why, "%s has no known slots on this build", kEquipSlots);
    }
    if (why[0]) {
        latch_equips_off(KILN_CAP_REASON_SYMBOL_MISSING, why, true);
        return KILN_ERR_UNAVAILABLE;
    }
    uint32_t fail_reason = KILN_CAP_REASON_FAULTED;
    if (!ensure_hook_locked(&fail_reason, why, sizeof why)) {
        latch_equips_off(fail_reason, why, true);
        return KILN_ERR_UNAVAILABLE;
    }
    set_equip_detail_locked("");
    g_equips.store(2, std::memory_order_release);
    CILOGI("client equips: the UI command loop is hooked (equip command 0x%02x)", g_equip_command);
    return KILN_OK;
}

// At the start of a run of the UI command loop (the main thread): at most one queued command goes to the game.
void pump(uintptr_t app) {
    const bool moves_ready = !g_moves_off.load() && g_moves.load(std::memory_order_acquire) == 2;
    const bool equips_ready = !g_equips_off.load() && g_equips.load(std::memory_order_acquire) == 2;
    if (!moves_ready && !equips_ready) return;
    if (!g_api->on_world_thread(KILN_WORLD_CLIENT)) return;
    KilnClientState cs;
    if (!client_state(&cs)) return;
    const uintptr_t world = g_api->world(KILN_WORLD_CLIENT);
    cm::Entry e;
    {
        std::lock_guard lock(g_mu);
        const uint64_t now = now_ms();
        const bool took = g_queue.take(now, cs.client_steps, &e);
        g_pending = g_queue.queued();
        if (!took) return;
    }
    const bool is_equip = e.kind == cm::EntryKind::Equip;
    const bool path_ready = is_equip ? (!g_equips_off.load() && g_equips.load(std::memory_order_acquire) == 2)
                                     : (!g_moves_off.load() && g_moves.load(std::memory_order_acquire) == 2);
    uint32_t state = KILN_ITEMS_CLIENT_MOVE_DROPPED;
    const char* why = nullptr;
    if (!path_ready) {
        why = is_equip ? "an equip was dropped: client equips are off" : "a move was dropped: client moves are off";
    } else if (e.session != cs.client_session) {
        why = is_equip ? "an equip was dropped: the client session changed before it was due"
                       : "a move was dropped: the client session changed before it was due";
    } else if (!world || !cs.local_player) {
        why = is_equip ? "an equip was dropped: no client world or local player when it was due"
                       : "a move was dropped: no client world or local player when it was due";
    } else {
        cm::ClientWorldPtrs ptrs;
        if (client_of(app, &ptrs) < 0) {
            const char* msg = "reading the game client from the UI command loop faulted";
            if (moves_ready) latch_moves_off(KILN_CAP_REASON_FAULTED, msg, false);
            if (equips_ready) latch_equips_off(KILN_CAP_REASON_FAULTED, msg, false);
        } else {
            const cm::WorldValidation wv =
                cm::validate_client_world(ptrs, world, g_world_verified.load(std::memory_order_acquire), is_equip);
            if (wv.result == cm::WorldCheck::NoClientWorld || wv.result == cm::WorldCheck::NoInputWorld) {
                why = wv.detail;
            } else if (wv.result == cm::WorldCheck::Mismatch) {
                if (wv.should_latch) {
                    if (moves_ready) latch_moves_off(KILN_CAP_REASON_SYMBOL_MISSING, wv.detail, false);
                    if (equips_ready) latch_equips_off(KILN_CAP_REASON_SYMBOL_MISSING, wv.detail, false);
                } else {
                    CILOGW("client items: transient world mismatch dropped queued command: %s", wv.detail);
                    why = wv.detail;
                }
            } else {
                g_world_verified.store(true, std::memory_order_release);
                alignas(16) uint8_t cmd[cm::kBuffer];
                const bool encoded = is_equip ? cm::encode(g_equip_cmd, g_equip_command, g_equip_values, e.equip, cmd)
                                              : cm::encode(g_cmd, g_command, g_values, e.move, cmd);
                if (!encoded) {
                    why = is_equip ? "an equip was dropped: a value it needs is not on this build"
                                   : "a move was dropped: a value it needs is not on this build";
                } else {
                    const auto res = gf::ui::dispatchCommand::call(g_owner, reinterpret_cast<void*>(ptrs.client), cmd);
                    if (!res.ok()) {
                        if (res.status == KILN_GF_ERR_FAULTED) {
                            if (is_equip) latch_equips_off(KILN_CAP_REASON_FAULTED, "the game's UI dispatcher faulted on an equip", false);
                            else latch_moves_off(KILN_CAP_REASON_FAULTED, "the game's UI dispatcher faulted on a move", false);
                        } else {
                            char msg[160];
                            std::snprintf(msg, sizeof msg, "the game's UI dispatcher failed on %s (status %d)",
                                          is_equip ? "an equip" : "a move", static_cast<int>(res.status));
                            if (is_equip) latch_equips_off(KILN_CAP_REASON_FAULTED, msg, false);
                            else latch_moves_off(KILN_CAP_REASON_FAULTED, msg, false);
                        }
                    } else {
                        state = KILN_ITEMS_CLIENT_MOVE_SENT;
                    }
                }
            }
        }
    }
    std::lock_guard lock(g_mu);
    const uint64_t now = now_ms();
    g_queue.finish(e, state, cs.client_steps, now);
    g_pending = g_queue.queued();
    if (why) {
        if (is_equip) set_equip_detail_locked(why);
        else set_detail_locked(why);
    }
    if (state == KILN_ITEMS_CLIENT_MOVE_SENT) {
        if (is_equip) g_equips_sent.fetch_add(1, std::memory_order_relaxed);
        else g_sent.fetch_add(1, std::memory_order_relaxed);
    }
}

void KILN_CALL on_world(const KilnWorldEvent* ev, void*) {
    if (!ev || ev->kind != KILN_WORLD_CLIENT) return;
    if (ev->event != KILN_WORLD_STARTED && ev->event != KILN_WORLD_STOPPING) return;
    names_client_world_closed();  // the next world has its own string table
    std::lock_guard lock(g_mu);
    const bool had_moves = g_queue.queued_moves() != 0;
    const bool had_equips = g_queue.queued_equips() != 0;
    if (g_queue.drop(KILN_ITEMS_CLIENT_MOVE_DROPPED)) {
        if (had_moves) set_detail_locked("queued moves were dropped: their client world stopped");
        if (had_equips) set_equip_detail_locked("queued equips were dropped: their client world stopped");
    }
    g_pending = g_queue.queued();
}

void KILN_CALL on_owner_retiring(KilnOwner retiring, void*) {
    std::lock_guard lock(g_mu);
    if (retiring == g_owner) g_hooked.store(false, std::memory_order_release);
    g_retired.insert(retiring);
    g_queue.drop(KILN_ITEMS_CLIENT_MOVE_CANCELLED, retiring);
    g_pending = g_queue.queued();
}

bool retired(KilnOwner owner) {
    std::lock_guard lock(g_mu);
    return g_retired.count(owner) != 0;
}

// ---- the table ----

KilnResult KILN_CALL t_status(KilnItemsClientStatus* out) {
    if (!out || out->size != sizeof *out) return KILN_ERR_INVALID_ARGUMENT;
    std::memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    const bool client = g_api && g_api->side() == KILN_SIDE_CLIENT;
    const int moves = g_moves.load(std::memory_order_acquire);
    const int equips = g_equips.load(std::memory_order_acquire);
    out->reads = client && g_reads.load();
    out->moves = client && moves != 0 && !g_moves_off.load();
    out->world = client && g_api->world(KILN_WORLD_CLIENT) != 0;
    out->hooked = g_hooked.load(std::memory_order_acquire) &&
                  ((moves != 0 && !g_moves_off.load()) || (equips != 0 && !g_equips_off.load()));
    out->command = out->moves ? g_command : 0;
    out->sent = g_sent.load();
    std::lock_guard lock(g_mu);
    out->queued = g_queue.queued();
    std::snprintf(out->detail, sizeof out->detail, "%s", g_detail);
    return KILN_OK;
}

KilnResult KILN_CALL t_status2(KilnItemsClientStatus2* out) {
    if (!out || out->size != sizeof *out) return KILN_ERR_INVALID_ARGUMENT;
    std::memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    const bool client = g_api && g_api->side() == KILN_SIDE_CLIENT;
    const int equips = g_equips.load(std::memory_order_acquire);
    out->equips = client && equips != 0 && !g_equips_off.load();
    out->equip_command = out->equips ? g_equip_command : 0;
    out->equips_sent = g_equips_sent.load();
    std::lock_guard lock(g_mu);
    out->equip_queued = g_queue.queued_equips();
    std::snprintf(out->detail, sizeof out->detail, "%s", g_equip_detail);
    return KILN_OK;
}

// The reads' common refusals; *world is the client world on success.
KilnResult reads_gate(uintptr_t* world) {
    *world = 0;
    if (!g_api || g_api->side() != KILN_SIDE_CLIENT || !g_reads.load()) return KILN_ERR_UNAVAILABLE;
    if (!g_api->on_world_thread(KILN_WORLD_CLIENT)) return KILN_ERR_WRONG_THREAD;
    *world = g_api->world(KILN_WORLD_CLIENT);
    return *world ? KILN_OK : KILN_ERR_UNAVAILABLE;
}

KilnResult KILN_CALL t_read(KilnEntity entity, KilnItemsInventory* info, KilnItemsSlot* slots, uint32_t capacity,
                            uint32_t* out_count) {
    if (out_count) *out_count = 0;
    if (entity == 0 || (capacity && !slots) || (info && info->size < sizeof(KilnItemsInventory))) return KILN_ERR_INVALID_ARGUMENT;
    uintptr_t world = 0;
    if (const KilnResult g = reads_gate(&world); g != KILN_OK) return g;
    ReadOut ro{};
    ro.info.size = sizeof ro.info;
    ro.slots = slots;
    ro.capacity = capacity;
    ro.no_stamp = true;  // the client world's item entities: never into the server world's stamp table
    unsigned long code = 0;
    void* const registry = reinterpret_cast<void*>(g_api->singleton(world, str("g38_items::ItemRegistry")));
    if (!read_inventory(world, registry, entity, &ro, &code)) {
        CILOGW("client items: reading entity %u's inventory in the client world faulted (0x%08lx)", entity, code);
        return KILN_ERR_INTERNAL;
    }
    if (!ro.found) return KILN_ERR_NOT_FOUND;
    if (info) *info = ro.info;
    if (out_count) *out_count = ro.written;
    return ro.written < ro.info.slot_total ? KILN_ERR_BUFFER_TOO_SMALL : KILN_OK;
}

KilnResult KILN_CALL t_find(uint32_t flags, KilnEntity* out, uint32_t capacity, uint32_t* out_count) {
    if (out_count) *out_count = 0;
    constexpr uint32_t kKnown = KILN_ITEMS_FIND_CONTAINERS | KILN_ITEMS_FIND_PLAYERS | KILN_ITEMS_FIND_NPCS | KILN_ITEMS_FIND_NONEMPTY;
    if ((capacity && !out) || (flags & ~kKnown)) return KILN_ERR_INVALID_ARGUMENT;
    uintptr_t world = 0;
    if (const KilnResult g = reads_gate(&world); g != KILN_OK) return g;
    if (!E.scan_ok) return KILN_ERR_UNAVAILABLE;
    uint32_t total = 0;
    unsigned long code = 0;
    if (!scan_inventories(world, flags, out, capacity, &total, &code)) {
        CILOGW("client items: scanning the client world's entities faulted (0x%08lx)", code);
        return KILN_ERR_INTERNAL;
    }
    if (out_count) *out_count = total;
    return total > capacity ? KILN_ERR_BUFFER_TOO_SMALL : KILN_OK;
}

KilnResult KILN_CALL t_name(KilnEntity entity, char* buf, uint32_t capacity, uint32_t* out_len) {
    if (out_len) *out_len = 0;
    if (entity == 0 || !buf || capacity == 0) return KILN_ERR_INVALID_ARGUMENT;
    buf[0] = 0;
    uintptr_t world = 0;
    if (const KilnResult g = reads_gate(&world); g != KILN_OK) return g;
    return name_of_client(world, entity, buf, capacity, out_len);
}

KilnResult KILN_CALL t_position(KilnEntity entity, KilnVec3* out) {
    if (entity == 0 || !out) return KILN_ERR_INVALID_ARGUMENT;
    uintptr_t world = 0;
    if (const KilnResult g = reads_gate(&world); g != KILN_OK) return g;
    if (!kw::g_transform_source.positions(kw::kTransformMinSize)) return KILN_ERR_UNAVAILABLE;  // not reflected on this build
    TransformRead r{world, entity, {}, false};
    if (!read_transform(&r)) {
        CILOGW("client items: reading entity %u's transform in the client world faulted", entity);
        return KILN_ERR_INTERNAL;
    }
    KilnVec3 position{};
    if (!r.found || !kw::transform_position(r.bytes, kw::kTransformMinSize, &position)) return KILN_ERR_NOT_FOUND;
    *out = position;
    return KILN_OK;
}

KilnResult KILN_CALL t_submit(KilnOwner owner, uint64_t expected_session, const KilnItemsClientMove* move, uint32_t* move_id) {
    if (move_id) *move_id = 0;
    if (!move || !move_id || !owner || move->size < sizeof(KilnItemsClientMove)) return KILN_ERR_INVALID_ARGUMENT;
    // Serialize the retirement check with enqueueing: cleanup must not drop this owner's queue and then have a
    // submit that passed an earlier check put another move back into it.
    std::lock_guard lock(g_mu);
    if (g_retired.count(owner)) return KILN_ERR_REVOKED;
    if (!g_api || g_api->side() != KILN_SIDE_CLIENT || g_moves_off.load() || g_moves.load() == 0) return KILN_ERR_UNAVAILABLE;
    if (ensure_moves_checked() != KILN_OK) return KILN_ERR_UNAVAILABLE;
    if (cm::check(*move) != KILN_OK || g_values.amount[move->amount] < 0 || (move->flag && g_values.flag[move->flag] < 0))
        return KILN_ERR_INVALID_ARGUMENT;
    KilnClientState cs;
    if (!client_state(&cs) || !g_api->world(KILN_WORLD_CLIENT) || !cs.local_player ||
        (expected_session && expected_session != cs.client_session))
        return KILN_ITEMS_CLIENT_ERR_STALE;
    const KilnResult rc = g_queue.add(owner, cs.client_session, *move, now_ms(), move_id);
    g_pending = g_queue.queued();
    return rc;
}

KilnResult KILN_CALL t_submit_equip(KilnOwner owner, uint64_t expected_session, const KilnItemsClientEquip* equip,
                                    uint32_t* equip_id) {
    if (equip_id) *equip_id = 0;
    if (!equip || !equip_id || !owner || equip->size < sizeof(KilnItemsClientEquip)) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard lock(g_mu);
    if (g_retired.count(owner)) return KILN_ERR_REVOKED;
    if (!g_api || g_api->side() != KILN_SIDE_CLIENT || g_equips_off.load() || g_equips.load() == 0)
        return KILN_ERR_UNAVAILABLE;
    if (ensure_equips_checked() != KILN_OK) return KILN_ERR_UNAVAILABLE;
    if (cm::check(*equip) != KILN_OK || g_equip_values.slots[equip->slot] < 0) return KILN_ERR_INVALID_ARGUMENT;
    KilnClientState cs;
    if (!client_state(&cs) || !g_api->world(KILN_WORLD_CLIENT) || !cs.local_player ||
        (expected_session && expected_session != cs.client_session))
        return KILN_ITEMS_CLIENT_ERR_STALE;
    const KilnResult rc = g_queue.add_equip(owner, cs.client_session, *equip, now_ms(), equip_id);
    g_pending = g_queue.queued();
    return rc;
}

KilnResult KILN_CALL t_move_status(KilnOwner owner, uint32_t move_id, KilnItemsClientMoveStatus* out) {
    if (!out || out->size != sizeof *out || !owner) return KILN_ERR_INVALID_ARGUMENT;
    std::memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    if (retired(owner)) return KILN_ERR_REVOKED;
    if (!g_api || g_api->side() != KILN_SIDE_CLIENT) return KILN_ERR_UNAVAILABLE;
    std::lock_guard lock(g_mu);
    const uint64_t now = now_ms();
    g_queue.expire(now);
    g_pending = g_queue.queued();
    cm::Entry e;
    if (!g_queue.find(owner, move_id, &e) || e.kind != cm::EntryKind::Move) return KILN_OK;  // UNKNOWN
    out->state = e.state;
    out->age_ms = now >= e.at_ms ? now - e.at_ms : 0;
    out->step = e.step;
    out->move = e.move;
    return KILN_OK;
}

KilnResult KILN_CALL t_equip_status(KilnOwner owner, uint32_t equip_id, KilnItemsClientEquipStatus* out) {
    if (!out || out->size != sizeof *out || !owner) return KILN_ERR_INVALID_ARGUMENT;
    std::memset(out, 0, sizeof *out);
    out->size = sizeof *out;
    if (retired(owner)) return KILN_ERR_REVOKED;
    if (!g_api || g_api->side() != KILN_SIDE_CLIENT) return KILN_ERR_UNAVAILABLE;
    std::lock_guard lock(g_mu);
    const uint64_t now = now_ms();
    g_queue.expire(now);
    g_pending = g_queue.queued();
    cm::Entry e;
    if (!g_queue.find(owner, equip_id, &e) || e.kind != cm::EntryKind::Equip) return KILN_OK;  // UNKNOWN
    out->state = e.state;
    out->age_ms = now >= e.at_ms ? now - e.at_ms : 0;
    out->step = e.step;
    out->equip = e.equip;
    return KILN_OK;
}

KilnResult KILN_CALL t_cancel(KilnOwner owner, uint32_t move_id, uint32_t* cancelled) {
    if (cancelled) *cancelled = 0;
    if (!cancelled || !owner) return KILN_ERR_INVALID_ARGUMENT;
    if (retired(owner)) return KILN_ERR_REVOKED;
    if (!g_api || g_api->side() != KILN_SIDE_CLIENT) return KILN_ERR_UNAVAILABLE;
    std::lock_guard lock(g_mu);
    *cancelled = g_queue.cancel(owner, move_id);
    g_pending = g_queue.queued();
    return KILN_OK;
}

const KilnItemsClientApi kTable = {{sizeof(KilnItemsClientApi), KILN_ITEMS_CLIENT_VERSION}, &t_status, &t_read, &t_find,
                                   &t_name, &t_position, &t_submit, &t_move_status, &t_cancel, &t_status2,
                                   &t_submit_equip, &t_equip_status, &storage_ammo_cells};

bool gf_func_resolved(uint32_t stable_id) {
    const KilnGateFunctionsApi* gf_api = gf::bound();
    if (!gf_api || !gf_api->info) return false;
    KilnGameFuncInfo info{};
    info.size = sizeof info;
    return gf_api->info(stable_id, &info) == KILN_OK &&
           (info.state == KILN_GF_STATE_RESOLVED || info.state == KILN_GF_STATE_HOOKED) && info.address != 0;
}

bool resolve_shared_dispatch(char* why, size_t cap) {
    if (g_shared_ok) return true;
    const bool consts = cst("clientitems/app.client_host", &g_client_host) && cst("clientitems/host.client", &g_host_client) &&
                        cst("clientitems/client.world", &g_client_world) && cst("clientitems/client.input", &g_client_input) &&
                        cst("clientitems/input.world", &g_input_world) && cst("clientitems/command.last", &g_last) &&
                        cst("clientitems/command.index_table", &g_index_at) && cst("clientitems/command.case_table", &g_cases_at);
    const bool fns = gf_func_resolved(gf::ui::commandLoop::kStableId) &&
                     gf_func_resolved(gf::ui::dispatchCommand::kStableId);
    if (!consts) {
        std::snprintf(why, cap, "a shared dispatcher constant of kiln.items.client is missing");
        return false;
    }
    if (!fns) {
        std::snprintf(why, cap, "UiCommandLoop or UiDispatch did not resolve");
        return false;
    }
    g_shared_ok = true;
    return true;
}

void resolve_moves() {
    if (!g_api->feature(str(kMoves))) {
        std::lock_guard lock(g_mu);
        set_detail_locked("items.client_moves did not resolve on this game build");
        return;
    }
    cm::CommandLayout l;
    bool consts = cst("clientitems/event.size", &g_event_size) && cst("clientitems/cmd.target", &l.target) &&
                  cst("clientitems/cmd.target_slot", &l.target_slot) && cst("clientitems/cmd.source", &l.source) &&
                  cst("clientitems/cmd.source_slot", &l.source_slot) && cst("clientitems/cmd.type", &l.type) &&
                  cst("clientitems/cmd.amount", &l.amount) && cst("clientitems/cmd.flag_index", &l.flag_index) &&
                  cst("clientitems/cmd.flag_on", &l.flag_on);
    for (int i = 0; i < kEventFieldCount; ++i) consts = consts && cst(kEventFields[i].capture, &g_event_at[i]);
    uintptr_t transfer = 0;
    const bool fns = sym("clientitems/UiTransferCase", &transfer);
    char why[160] = "";
    if (!resolve_shared_dispatch(why, sizeof why)) {}
    else if (!consts) std::snprintf(why, sizeof why, "a constant of items.client_moves is missing");
    else if (!fns) std::snprintf(why, sizeof why, "a function of items.client_moves did not resolve");
    else if (!cm::layout_ok(l)) std::snprintf(why, sizeof why, "the UI command's layout does not check out");
    if (!why[0]) {
        const uint32_t id = find_command(transfer, "its transfer case", g_last, g_index_at, g_cases_at, why, sizeof why);
        g_command = static_cast<uint8_t>(id);
    }
    if (why[0]) {
        latch_moves_off(KILN_CAP_REASON_SYMBOL_MISSING, why, false);
        return;
    }
    g_cmd = l;
    std::lock_guard lock(g_mu);
    set_detail_locked("");
    g_moves.store(1, std::memory_order_release);
}

void resolve_equips() {
    if (!g_api->feature(str(kEquips))) {
        std::lock_guard lock(g_mu);
        set_equip_detail_locked("items.client_equip did not resolve on this game build");
        return;
    }
    cm::EquipCommandLayout l;
    bool consts = cst("clientitems/equip_event.size", &g_equip_event_size) &&
                  cst("clientitems/equip_cmd.slot", &l.slot) &&
                  cst("clientitems/equip_cmd.eq_slot", &l.eq_slot);
    for (int i = 0; i < kEquipEventFieldCount; ++i)
        consts = consts && cst(kEquipEventFields[i].capture, &g_equip_event_at[i]);
    uintptr_t equip_case = 0, hash_addr = 0;
    const bool fns = sym("clientitems/UiEquipCase", &equip_case) && sym("clientitems/ChangeEquipEventHash", &hash_addr);
    char why[160] = "";
    if (!resolve_shared_dispatch(why, sizeof why)) {}
    else if (!consts) std::snprintf(why, sizeof why, "a constant of items.client_equip is missing");
    else if (!fns) std::snprintf(why, sizeof why, "a function of items.client_equip did not resolve");
    else if (!cm::equip_layout_ok(l)) std::snprintf(why, sizeof why, "the UI equip command's layout does not check out");
    if (!why[0]) {
        const uint32_t id = find_command(equip_case, "its equip case", g_last, g_index_at, g_cases_at, why, sizeof why);
        g_equip_command = static_cast<uint8_t>(id);
    }
    if (why[0]) {
        latch_equips_off(KILN_CAP_REASON_SYMBOL_MISSING, why, false);
        return;
    }
    g_equip_cmd = l;
    g_equip_hash_addr = hash_addr;
    std::lock_guard lock(g_mu);
    set_equip_detail_locked("");
    g_equips.store(1, std::memory_order_release);
}

}  // namespace

void client_items_resolve() {
    g_api = items_api();
    g_owner = items_owner();
    if (!g_api) return;
    gf::bind_from(g_api);
    if (g_api->side() != KILN_SIDE_CLIENT) {
        std::lock_guard lock(g_mu);
        set_detail_locked("a dedicated server has no client world: kiln.items reads and moves the server's inventories");
        set_equip_detail_locked("a dedicated server has no client world: kiln.items equips in the server world");
        report(kReads, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_WRONG_SIDE, "a dedicated server has no client world (kiln.items has the server's)");
        return;
    }
    g_reads = E.read_ok;
    if (E.read_ok)
        report(kReads, KILN_CAP_AVAILABLE, KILN_CAP_REASON_NONE, "");
    else
        report(kReads, KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_SYMBOL_MISSING, "kiln.items' inventory reads (items.read) are off on this game build");
    resolve_moves();
    resolve_equips();
    CILOGI("client items: reads %s, moves %s (transfer command 0x%02x), equips %s (equip command 0x%02x)",
           g_reads.load() ? "on" : "OFF",
           g_moves.load() ? "possible (checked and hooked at the first move)" : "OFF", g_command,
           g_equips.load() ? "possible (checked and hooked at the first equip)" : "OFF", g_equip_command);
}

void client_items_register() {
    if (!g_api || g_api->side() != KILN_SIDE_CLIENT) return;
    KilnHandle h = 0;
    g_api->subscribe_world(g_owner, &on_world, nullptr, &h);  // queued moves die with their client world
    client_api();
}

KilnResult client_items_publish(const KilnApi* api, KilnOwner owner) {
    const auto* hooks = static_cast<const KilnHooksApi*>(api->service(str(KILN_HOOKS_SERVICE), 2));
    if (hooks && hooks->header.size >= offsetof(KilnHooksApi, subscribe_owner_retiring) + sizeof(void*) &&
        hooks->subscribe_owner_retiring) {
        KilnHandle h = 0;
        hooks->subscribe_owner_retiring(owner, &on_owner_retiring, nullptr, &h);  // a mod's moves go with it
    }
    return api->register_service(owner, str(KILN_ITEMS_CLIENT_SERVICE), &kTable);
}

}  // namespace kitems
