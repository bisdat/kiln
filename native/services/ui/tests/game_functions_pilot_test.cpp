// SPDX-License-Identifier: MIT
// Red-first end-to-end host test for Phase 2a (UI pilot migration onto kiln.gate.functions):
//   1. All 4 ui.gameUiFrame consumers (ui_values_gemforge@110, ui_values_slots@100, ui_map@90, ui/game.cpp@0)
//      share ONE underlying physical entry hook in GameFunctionsCore, with zero legacy raw hooks on ui/GameUiFrame.
//   2. Exact execution sequence on one frame:
//      before(110) -> before(100) -> before(90) -> before(0) -> original -> after(0) -> after(90) -> after(100) -> after(110).
//   3. ui.gameUiFrame::tap_slotLoaded (character preview) and ui.gameUiFrame::tap_confirmInsert
//      (multiplexed across real ui_native_confirm + real ui_map) each install ONE underlying physical tap hook
//      with read-only register isolation.
//   4. ui.recordFrame::tap_entry and ui.recordFrame::tap_recordHook deliver application, optionsSlot (r14),
//      and frameBase (rbp) with read-only register isolation.
//   5. Independent owner revocation (and kui::game_unload()) removes one consumer without breaking the others.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <deque>
#include <map>
#include <set>
#include <string>
#include <string_view>
#include <vector>

#include "game_functions/ui.g.h"
#include "kiln_hook.hpp"
#include "services/game_functions_core.h"

// Include real kiln.ui/game.cpp (namespace kui) using host window/hook stand-ins.
#include "../game.cpp"

// Include real in-core UI services (namespace kiln::uivalues).
#include "../../../core/src/services/ui_values.cpp"
#include "../../../core/src/services/ui_values_text.cpp"
#include "../../../core/src/services/ui_values_bars.cpp"
#include "../../../core/src/services/ui_values_update.cpp"
#include "../../../core/src/services/ui_values_changes.cpp"
#include "../../../core/src/services/ui_values_slots.cpp"
#include "../../../core/src/services/ui_values_gemforge.cpp"
#include "../../../core/src/services/ui_values_sockets.cpp"
#include "../../../core/src/services/ui_values_sources.cpp"
#include "../../../core/src/services/ui_values_lines.cpp"
#include "../../../core/src/services/ui_values_tooltip.cpp"
#include "../../../core/src/services/ui_values_inventory.cpp"
#include "../../../core/src/services/ui_item_detail.cpp"
#include "../../../core/src/services/ui_native_tints.cpp"
#include "../../../core/src/services/ui_native_chest.cpp"
#include "../../../core/src/services/ui_native_confirm.cpp"
#include "../../../core/src/services/ui_map.cpp"
#include "../../../core/src/services/ui_map_native.cpp"
#include "../../../core/src/services/ui_map_layers_core.cpp"
#include "../../../core/src/services/ui_map_layers.cpp"

// Unused sibling owner_retired hooks (those services are not part of this pilot test).
namespace kiln::uivalues {
void entity_screens_owner_retired(KilnOwner) {}
void entity_nav_owner_retired(KilnOwner) {}
void screenrows_owner_retired(KilnOwner) {}
void damagenumbers_owner_retired(KilnOwner) {}
void enemybars_owner_retired(KilnOwner) {}
}  // namespace kiln::uivalues

// Trace log for observing exact execution order across all 4 real consumers.
namespace pilot_trace {
std::vector<std::string> events;
bool record_real_order = false;
int popups_begins = 0;
int popups_afters = 0;
int native_image_frames = 0;
}  // namespace pilot_trace

// Minimal host stand-ins for kiln.ui symbols referenced by game.cpp.
namespace kui {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 10;
std::atomic<bool> g_menu_open{false};
std::atomic<bool> g_overlay_failed{false};
std::atomic<bool> g_menu_fell_back{false};
static std::atomic<KilnHandle> g_next_h{1};
KilnHandle next_handle() { return g_next_h.fetch_add(1); }
void logf(int, const char*, ...) {}
void set_error(const char*, ...) {}
void start_drawn(const char*) {}
const std::string& overlay_off_reason() {
    static const std::string empty;
    return empty;
}
bool overlay_menu_ask() noexcept { return false; }
bool page_install(bool) { return false; }
bool page_active() { return false; }
void page_leave() {}
bool page_open_from_entry(void*) { return false; }
void page_main_menu_drawn(void*) {}
void page_after_frame(uintptr_t, uint64_t) {}
void page_status_line(char* out, size_t cap) {
    if (out && cap) out[0] = '\0';
}
bool popups_install() { return false; }
void popups_frame_begin() {
    ++pilot_trace::popups_begins;
    if (pilot_trace::record_real_order) pilot_trace::events.push_back("before:screens@0");
}
void popups_after_frame(uintptr_t, uint64_t) { ++pilot_trace::popups_afters; }
bool scroll_install(bool) { return false; }
bool scroll_on() { return false; }
void scroll_entry_next() {}
void scroll_entry_drawn(bool) {}
void scroll_rows_drawn(uint32_t) {}
void scroll_after_frame(uint64_t) {}
bool backpack_scroll_install() { return false; }
void backpack_scroll_ready() {}
void backpack_scroll_after_frame() {}
bool chat_input_probe_install() { return false; }
void chat_input_frame_end(uintptr_t) {}
bool chat_offline_install() { return false; }
bool chat_rich_install() { return false; }
void chat_rich_after_frame() {}
bool chat_log_install() { return false; }
bool chat_click_install() { return false; }
void chat_click_after_frame(uintptr_t) {}
bool footer_install() { return false; }
void footer_after_frame(uintptr_t) {}
void scale_after_frame(uintptr_t, uint64_t) {}
void input_poll_window() {}
void input_set_ui_state(uint8_t) {}
void own_world_poll() {}
void gate_game_ui(const char*) {}
void native_images::ui_frame() {
    ++pilot_trace::native_image_frames;
    if (pilot_trace::record_real_order) pilot_trace::events.push_back("after:screens@0");
}
}  // namespace kui

namespace {

int g_pass = 0;
int g_fail = 0;

#define CHECK(cond, ...)                                        \
    do {                                                        \
        if (cond) {                                             \
            ++g_pass;                                           \
        } else {                                                \
            ++g_fail;                                           \
            std::printf("FAIL line %d: ", __LINE__);            \
            std::printf(__VA_ARGS__);                           \
            std::printf("\n");                                  \
        }                                                       \
    } while (0)

namespace gf = kiln::gate::functions;
using namespace kiln::uivalues;

// ---- Shared fake GameFunctionsCore harness ----
struct HookInstallLog {
    struct EntryInstall {
        uint32_t func_idx = 0;
        uintptr_t target = 0;
        KilnTypedFn trampoline = nullptr;
        void* user = nullptr;
        KilnHandle handle = 0;
    };
    struct TapInstall {
        uint32_t func_idx = 0;
        uint32_t tap_idx = 0;
        uintptr_t target = 0;
        KilnMidFn trampoline = nullptr;
        void* user = nullptr;
        KilnHandle handle = 0;
    };
    std::map<std::string, uintptr_t> symbols;
    std::set<std::string> features;
    std::set<KilnOwner> dead_owners;
    std::vector<EntryInstall> entry_installs;
    std::vector<TapInstall> tap_installs;
    KilnHandle next_hook = 500;
    KilnResult (*original_handler)(KilnCallFrame* frame) = nullptr;

    size_t entry_count_for(uintptr_t target) const {
        size_t n = 0;
        for (const auto& e : entry_installs)
            if (e.target == target) ++n;
        return n;
    }
    const EntryInstall* entry_for(uintptr_t target) const {
        for (const auto& e : entry_installs)
            if (e.target == target) return &e;
        return nullptr;
    }
    size_t tap_count_for(uintptr_t target) const {
        size_t n = 0;
        for (const auto& t : tap_installs)
            if (t.target == target) ++n;
        return n;
    }
    const TapInstall* tap_for(uintptr_t target) const {
        for (const auto& t : tap_installs)
            if (t.target == target) return &t;
        return nullptr;
    }
};

struct TestSubFault {};
struct TestOriginalThrow {};

kiln::gate::GameFunctionsEnv make_gf_env(HookInstallLog* log) {
    kiln::gate::GameFunctionsEnv e{};
    e.side = KILN_SIDE_CLIENT;
    e.image_base = 0x140000000ull;
    e.image_size = 0x10000000ull;
    e.ctx = log;
    e.resolve_symbol = [](void* ctx, std::string_view name, uintptr_t* out) -> bool {
        auto* l = static_cast<HookInstallLog*>(ctx);
        const auto it = l->symbols.find(std::string(name));
        if (it == l->symbols.end() || !it->second) return false;
        *out = it->second;
        return true;
    };
    e.feature_on = [](void* ctx, std::string_view cap) -> bool {
        auto* l = static_cast<HookInstallLog*>(ctx);
        return l->features.count(std::string(cap)) != 0;
    };
    e.owner_alive = [](void* ctx, KilnOwner o) -> bool {
        auto* l = static_cast<HookInstallLog*>(ctx);
        return o == 0 || l->dead_owners.count(o) == 0;
    };
    e.owner_name = [](void*, KilnOwner o) -> std::string {
        return o == 0 ? "kiln.core" : ("owner:" + std::to_string(o));
    };
    e.owner_is_advanced_mod = [](void*, KilnOwner) -> bool { return false; };
    e.install_entry_hook = [](void* ctx, uint32_t func_idx, uintptr_t target, uint32_t, uint32_t, bool,
                              KilnTypedFn trampoline, void* user, KilnHandle* out) -> KilnResult {
        auto* l = static_cast<HookInstallLog*>(ctx);
        const KilnHandle h = l->next_hook++;
        l->entry_installs.push_back({func_idx, target, trampoline, user, h});
        if (out) *out = h;
        return KILN_OK;
    };
    e.install_tap_hook = [](void* ctx, uint32_t func_idx, uint32_t tap_idx, uintptr_t target, bool,
                            KilnMidFn trampoline, void* user, KilnHandle* out) -> KilnResult {
        auto* l = static_cast<HookInstallLog*>(ctx);
        const KilnHandle h = l->next_hook++;
        l->tap_installs.push_back({func_idx, tap_idx, target, trampoline, user, h});
        if (out) *out = h;
        return KILN_OK;
    };
    e.call_original_frame = [](void* ctx, KilnCallFrame* frame) -> KilnResult {
        auto* l = static_cast<HookInstallLog*>(ctx);
        return l->original_handler ? l->original_handler(frame) : KILN_OK;
    };
    e.guarded_invoke_sub = [](void*, KilnGameFuncFn fn, KilnGameFuncCall* call, void* user,
                              volatile const bool* in_original) -> bool {
        try {
            fn(call, user);
            return true;
        } catch (const TestSubFault&) {
            if (in_original && *in_original) throw;
            return false;
        }
    };
    return e;
}

// =====================================================================================================================
// Test 1: Pure 4-consumer priority ordering & owner revocation on a real GameFunctionsCore
// =====================================================================================================================
void test_exact_4_consumer_order_and_revocation() {
    HookInstallLog log;
    constexpr uintptr_t kFrameAddr = 0x140bd0f90ull;
    log.symbols["ui/GameUiFrame"] = kFrameAddr;
    log.features.insert("ui.screens");

    static std::vector<std::string> seq;
    seq.clear();
    log.original_handler = [](KilnCallFrame* f) -> KilnResult {
        seq.push_back("original");
        CHECK(f->gpr[0] == 0x11112222ull && f->gpr[1] == 0x33334444ull, "original receives exact uiSystem + arg2");
        return KILN_OK;
    };

    kiln::gate::GameFunctionsCore core(make_gf_env(&log));
    const KilnGateFunctionsApi* api = core.table();

    constexpr KilnOwner kGemOwner = 101;
    constexpr KilnOwner kSlotsOwner = 102;
    constexpr KilnOwner kMapOwner = 103;
    constexpr KilnOwner kScreensOwner = 104;

    // Subscribe in scrambled order (screens, map, gemforge, slots) to prove priority drives ordering, not registration order.
    auto screens_b = gf::ui::gameUiFrame::before(api, kScreensOwner, [](const auto&) { seq.push_back("before:0"); }, 0);
    auto screens_a = gf::ui::gameUiFrame::after(api, kScreensOwner, [](const auto&) { seq.push_back("after:0"); }, 0);
    auto map_b = gf::ui::gameUiFrame::before(api, kMapOwner, [](const auto&) { seq.push_back("before:90"); }, 90);
    auto map_a = gf::ui::gameUiFrame::after(api, kMapOwner, [](const auto&) { seq.push_back("after:90"); }, 90);
    auto gem_b = gf::ui::gameUiFrame::before(api, kGemOwner, [](const auto&) { seq.push_back("before:110"); }, 110);
    auto gem_a = gf::ui::gameUiFrame::after(api, kGemOwner, [](const auto&) { seq.push_back("after:110"); }, 110);
    auto slots_b = gf::ui::gameUiFrame::before(api, kSlotsOwner, [](const auto&) { seq.push_back("before:100"); }, 100);
    auto slots_a = gf::ui::gameUiFrame::after(api, kSlotsOwner, [](const auto&) { seq.push_back("after:100"); }, 100);

    CHECK(screens_b && screens_a && map_b && map_a && gem_b && gem_a && slots_b && slots_a,
          "all 4 gameUiFrame consumers subscribe cleanly");
    CHECK(log.entry_count_for(kFrameAddr) == 1,
          "all 4 gameUiFrame consumers share exactly 1 physical entry hook (got %zu)", log.entry_count_for(kFrameAddr));

    KilnGameFuncInfo info{};
    info.size = sizeof(info);
    CHECK(api->info(gf::ui::gameUiFrame::kStableId, &info) == KILN_OK && info.state == KILN_GF_STATE_HOOKED &&
              info.subscriber_count == 8,
          "ui.gameUiFrame reports HOOKED with 8 active subscribers (4 before + 4 after)");

    // Drive through the single physical trampoline.
    const auto* entry = log.entry_for(kFrameAddr);
    CHECK(entry && entry->trampoline, "physical entry trampoline installed");
    KilnCallFrame frame{};
    frame.gpr[0] = 0x11112222ull;
    frame.gpr[1] = 0x33334444ull;
    entry->trampoline(&frame, entry->user);

    const std::vector<std::string> expected = {
        "before:110", "before:100", "before:90", "before:0", "original", "after:0", "after:90", "after:100", "after:110"};
    CHECK(seq == expected, "exact LIFO execution sequence across 4 consumers");

    // Independent owner revocation: revoke slots (102); the other 3 keep working in exact order under the same hook.
    log.dead_owners.insert(kSlotsOwner);
    const uint32_t removed = core.revoke_owner(kSlotsOwner);
    CHECK(removed == 2, "revoking slots owner removes its 2 subscriptions (got %u)", removed);
    seq.clear();
    entry->trampoline(&frame, entry->user);
    const std::vector<std::string> after_revoke = {
        "before:110", "before:90", "before:0", "original", "after:0", "after:90", "after:110"};
    CHECK(seq == after_revoke, "remaining 3 consumers run unaffected after revoking slots owner");
    CHECK(log.entry_count_for(kFrameAddr) == 1, "physical entry hook stays single after owner revocation");

    // Cleanly reset all remaining subscriptions before core leaves scope.
    screens_b.reset();
    screens_a.reset();
    map_b.reset();
    map_a.reset();
    gem_b.reset();
    gem_a.reset();
    slots_b.reset();
    slots_a.reset();
}

// =====================================================================================================================
// Test 2: Real migrated UI services end-to-end (game.cpp + ui_values_gemforge + ui_values_slots + ui_map + ui_native_confirm)
// =====================================================================================================================
namespace real_e2e {

constexpr uintptr_t kFrameAddr = 0x140bd0f90ull;
constexpr uintptr_t kConfirmInsertAddr = 0x140bd162bull;
constexpr uintptr_t kSlotLoadedAddr = 0x140bd0fd7ull;
constexpr uintptr_t kConfirmRendererAddr = 0x140b8e960ull;
constexpr uintptr_t kItemSlotAddr = 0x140c046c0ull;
constexpr uintptr_t kSlotGeometryAddr = 0x140c05433ull;
constexpr uintptr_t kGemGridAddr = 0x140caefc0ull;
constexpr uintptr_t kGemEndAddr = 0x140caf500ull;
constexpr uintptr_t kMapDrawAddr = 0x140d7c690ull;
constexpr uintptr_t kMapCenteringAddr = 0x140c2ecadull;
constexpr uintptr_t kToggleAddr = 0x140c50000ull;

struct RawRec {
    uintptr_t target;
    std::string label;
    int32_t priority;
    void* fn;
    void** original;
};
struct MidRec {
    uintptr_t target;
    std::string label;
    KilnMidFn fn;
};

std::vector<RawRec> legacy_raws;
std::vector<MidRec> legacy_mids;
std::map<std::string, uintptr_t> sym_map;
std::map<std::string, int64_t> cst_map;
std::set<std::string> cap_rows;
std::vector<void (*)(uint64_t, void*)> tick_fns;
std::vector<void*> tick_users;
const KilnGateFunctionsApi* active_gf = nullptr;

// Fake game memory shared across all 4 consumers in one UI frame.
alignas(16) uint8_t g_sys[0x100]{};
alignas(16) uint8_t g_ui_app_obj[0x40]{};
alignas(16) uint8_t g_data_obj[0x40]{};
alignas(16) uint8_t g_state_obj[0x80]{};
std::vector<uint8_t> g_play_obj;
std::vector<uint8_t> g_models_obj;
std::vector<uint8_t> g_gem_rows_obj;
std::vector<uint8_t> g_gem_sockets_obj;
alignas(16) uint8_t g_gem_selector[0x80]{};
struct GemHeader {
    uintptr_t data;
    uint64_t count;
    uint64_t capacity;
    uintptr_t grow;
} g_gem_header{};
uintptr_t g_ui_app_ptr = 0;

alignas(16) uint8_t g_map_scope[0x30]{};
alignas(16) uint8_t g_map_node[0x200]{};
alignas(16) uint8_t g_map_view[0x270]{};

struct FakeSlotDesc {
    uintptr_t view = 0;
    alignas(8) uint8_t view_bytes[0x48]{};
} g_slot_desc{};

uint32_t g_hud_screen_value = 45;  // Gem Forge (45) on frame 1; InGame (1) on confirm+map-open frame
uint64_t g_ticks = 10000;
ClientNow g_client{77, 5, 100};

// Track calls produced by real services.
int confirm_draws = 0;
int map_toggles = 0;
uint8_t last_toggle_type = 0;
int gem_sub_calls = 0;
int slots_sub_calls = 0;
bool gem_sub_saw_ok = false;
uint32_t slots_sub_count = 0;

using GemGridFn = void (*)(void*, void*, void*, void*, float, uint8_t);
using ItemSlotFn = void* (*)(void*, void*, const void*, void*);
using MapDrawFn = void (*)(void*, const void*);
using ConfirmRendererFn = bool (*)(uint8_t*, const text::GameText*, const text::GameText*, const text::GameText*,
                                   const text::GameText*);

GemGridFn g_gem_grid_fn = nullptr;
KilnMidFn g_gem_end_mid = nullptr;
ItemSlotFn g_item_slot_fn = nullptr;
KilnMidFn g_slot_geom_mid = nullptr;
MapDrawFn g_map_draw_fn = nullptr;
ConfirmRendererFn g_confirm_entry_fn = nullptr;

HookInstallLog* g_log = nullptr;
bool g_run_gem_and_slots = true;
bool g_run_map_draw = true;
bool g_fire_confirm_insert = false;
enum class OrigMode { Normal, ThrowOnce, RecurseNormal, RecurseThrowCaught };
OrigMode g_orig_mode = OrigMode::Normal;
int g_orig_depth = 0;
bool g_depth2_saw_outer_tls = false;
bool g_depth2_skipped_publish = false;
KilnCallFrame* g_active_call_frame = nullptr;

template <typename T>
void put(uint8_t* base, size_t off, T v) {
    std::memcpy(base + off, &v, sizeof(v));
}

void fill_item_view(uint8_t* raw, uint32_t page, uint8_t slot, uint32_t item, uint32_t count, uint32_t pide) {
    std::memset(raw, 0, 0x48);
    put<uint32_t>(raw, 0x00, page);
    raw[0x04] = slot;
    put<uint32_t>(raw, 0x08, item);
    put<uint32_t>(raw, 0x10, count);
    put<uint32_t>(raw, 0x18, pide);
    put<uint32_t>(raw, 0x40, 3u);  // level
    raw[0x44] = 2;                 // rarity
}

void orig_gem_grid(void*, void*, void*, void*, float, uint8_t) {}
void* orig_item_slot(void* out, void* descriptor, const void*, void*) {
    if (g_slot_geom_mid) {
        float inner[4] = {12.0f, 14.0f, 64.0f, 64.0f};
        KilnRegisters r{};
        r.rax = reinterpret_cast<uintptr_t>(inner);
        r.r15 = reinterpret_cast<uintptr_t>(descriptor);
        g_slot_geom_mid(&r, nullptr);
    }
    const float outer[4] = {10.0f, 10.0f, 80.0f, 80.0f};
    std::memcpy(out, outer, 16);
    std::memset(static_cast<uint8_t*>(out) + 16, 1, 16);
    return out;
}
void orig_map_draw(void*, const void*) {}
bool orig_confirm_renderer(uint8_t*, const text::GameText*, const text::GameText*, const text::GameText*,
                           const text::GameText*) {
    ++confirm_draws;
    return true;
}

KilnResult fake_game_ui_frame(KilnCallFrame* f) {
    ++g_orig_depth;
    struct DepthPop {
        ~DepthPop() { --g_orig_depth; }
    } dpop;

    if (g_orig_mode == OrigMode::ThrowOnce && g_orig_depth == 1) {
        g_orig_mode = OrigMode::Normal;
        throw TestOriginalThrow{};
    }
    if (g_orig_mode == OrigMode::RecurseThrowCaught && g_orig_depth == 2) {
        throw TestOriginalThrow{};
    }

    if (pilot_trace::record_real_order) pilot_trace::events.push_back("original");

    // Set current HUD byte in play state so game.cpp after_frame reads it cleanly.
    g_play_obj[0x1cd8] = static_cast<uint8_t>(g_hud_screen_value);

    if (g_orig_depth == 1) {
        if (g_run_gem_and_slots) {
            if (g_item_slot_fn) {
                uint8_t out[0x20]{};
                g_item_slot_fn(out, &g_slot_desc, nullptr, nullptr);
            }
            if (g_gem_grid_fn) {
                g_gem_grid_fn(g_gem_selector, &g_gem_header, nullptr, nullptr, 12.5f, 0);
            }
            if (g_gem_end_mid) {
                KilnRegisters regs{};
                regs.rdi = reinterpret_cast<uintptr_t>(g_gem_selector);
                g_gem_end_mid(&regs, nullptr);
            }
        }
        if (g_run_map_draw && g_map_draw_fn) {
            g_map_draw_fn(g_map_scope, g_map_view);
        }
        if (g_fire_confirm_insert && g_log) {
            if (const auto* tap = g_log->tap_for(kConfirmInsertAddr)) {
                KilnRegisters r{};
                r.rax = 0x1111;
                r.rcx = 0x2222;
                r.r14 = 0x3333;
                r.rbp = 0x4444;
                const KilnRegisters before = r;
                tap->trampoline(&r, tap->user);
                CHECK(std::memcmp(&r, &before, sizeof(r)) == 0,
                      "confirmInsert tap leaves all registers untouched (read-only isolation)");
            }
        }

        if ((g_orig_mode == OrigMode::RecurseNormal || g_orig_mode == OrigMode::RecurseThrowCaught) && g_log &&
            g_active_call_frame) {
            const auto* entry = g_log->entry_for(kFrameAddr);
            const int gem_before = gem_sub_calls;
            const int slots_before = slots_sub_calls;
            if (g_orig_mode == OrigMode::RecurseNormal) {
                entry->trampoline(g_active_call_frame, entry->user);
            } else {
                try {
                    entry->trampoline(g_active_call_frame, entry->user);
                } catch (const TestOriginalThrow&) {
                }
            }
            g_depth2_saw_outer_tls = (t_gem != nullptr) && (t_frame != nullptr) && (t_map != nullptr);
            g_depth2_skipped_publish = (gem_sub_calls == gem_before) && (slots_sub_calls == slots_before);
        }
    }
    (void)f;
    return KILN_OK;
}

void KILN_CALL on_gem_sub(const KilnUiGemForgeFrame* m, const KilnUiGemForgeCandidate*, uint32_t, void*) {
    ++gem_sub_calls;
    gem_sub_saw_ok = m && m->ok != 0;
    if (pilot_trace::record_real_order) pilot_trace::events.push_back("after:gemforge@110");
}

void KILN_CALL on_slots_sub(const KilnUiSlotsFrame* f, const KilnUiVisibleSlotV2*, uint32_t n, void*) {
    ++slots_sub_calls;
    slots_sub_count = f && f->ok ? n : 0;
    if (pilot_trace::record_real_order) pilot_trace::events.push_back("after:slots@100");
}

void KILN_CALL on_ui_tick_bridge(const KilnUiScreen* s, void*) {
    if (!s) return;
    for (size_t i = 0; i < tick_fns.size(); ++i) tick_fns[i](s->frame, tick_users[i]);
}

void setup_memory_and_env() {
    g_play_obj.assign(0x3100, 0);
    g_models_obj.assign(0x8f70 * 2, 0);
    g_gem_rows_obj.assign(0x48 * 2, 0);
    g_gem_sockets_obj.assign(0x48, 0);
    std::memset(g_sys, 0, sizeof(g_sys));
    std::memset(g_ui_app_obj, 0, sizeof(g_ui_app_obj));
    std::memset(g_data_obj, 0, sizeof(g_data_obj));
    std::memset(g_state_obj, 0, sizeof(g_state_obj));
    std::memset(g_gem_selector, 0, sizeof(g_gem_selector));
    std::memset(g_map_scope, 0, sizeof(g_map_scope));
    std::memset(g_map_node, 0, sizeof(g_map_node));
    std::memset(g_map_view, 0, sizeof(g_map_view));

    // UI system: sys10 = g_sys + 0x10; sys10 + ui/sys.data (0x70) -> g_data_obj
    put<uintptr_t>(g_sys, 0x10 + 0x70, reinterpret_cast<uintptr_t>(g_data_obj));
    const float vp[4] = {0.0f, 0.0f, 2560.0f, 1440.0f};
    std::memcpy(g_sys + 0x38, vp, sizeof(vp));
    put<float>(g_sys, 0x30, 1920.0f);
    put<float>(g_sys, 0x34, 1080.0f);
    put<float>(g_sys, 0x48, 2560.0f / 1920.0f);

    // UiApp -> data -> state -> play
    g_ui_app_ptr = reinterpret_cast<uintptr_t>(g_ui_app_obj);
    put<uintptr_t>(g_ui_app_obj, 0x18, reinterpret_cast<uintptr_t>(g_data_obj));
    put<uintptr_t>(g_data_obj, 0x00, reinterpret_cast<uintptr_t>(g_state_obj));
    g_state_obj[0x0c] = KILN_UI_STATE_PLAY;
    put<uintptr_t>(g_state_obj, 0x38, reinterpret_cast<uintptr_t>(g_play_obj.data()));

    // Play data: localEntity 77, hud_screen 45, models[2]
    put<uint32_t>(g_play_obj.data(), 0x18, 77u);
    g_play_obj[0x1cd8] = 45;
    put<uintptr_t>(g_play_obj.data(), 0x3060, reinterpret_cast<uintptr_t>(g_models_obj.data()));
    put<uint64_t>(g_play_obj.data(), 0x3068, 2ull);
    put<uint32_t>(g_models_obj.data(), 0, 99u);
    put<uint32_t>(g_models_obj.data(), 0x8f70, 77u);
    put<uintptr_t>(g_models_obj.data(), 0x8f70 + 0x6b40, reinterpret_cast<uintptr_t>(g_gem_sockets_obj.data()));
    put<uint64_t>(g_models_obj.data(), 0x8f70 + 0x6b48, 1ull);
    put<uintptr_t>(g_models_obj.data(), 0x8f70 + 0x2d8, reinterpret_cast<uintptr_t>(g_gem_rows_obj.data()));
    put<uint64_t>(g_models_obj.data(), 0x8f70 + 0x2e0, 1ull);

    // GemForge rows + sockets + selector + header
    fill_item_view(g_gem_rows_obj.data(), 0x5000, 2, 220, 1, 700);
    fill_item_view(g_gem_rows_obj.data() + 0x48, 0x5001, 3, 110, 5, 901);
    fill_item_view(g_gem_sockets_obj.data(), 700, 0, 111, 1, 800);
    put<uint32_t>(g_gem_selector, 0x10, 0x5000u);
    g_gem_selector[0x14] = 2;
    std::memcpy(g_gem_selector + 0x18, g_gem_rows_obj.data(), 0x48);
    g_gem_header = {reinterpret_cast<uintptr_t>(g_gem_rows_obj.data()), 2, 2, 0};

    // Visible slot descriptor
    fill_item_view(g_slot_desc.view_bytes, 0x5000, 0, 220, 1, 700);
    g_slot_desc.view = reinterpret_cast<uintptr_t>(g_slot_desc.view_bytes);

    // Map scope, node, view
    put<uintptr_t>(g_map_scope, 8, reinterpret_cast<uintptr_t>(g_map_node));
    const float mr[4] = {-400.0f, -1200.0f, 2560.0f, 2560.0f};
    std::memcpy(g_map_node + 0x114, mr, sizeof(mr));
    put<float>(g_map_view, 0x10, 0.25f);
    put<float>(g_map_view, 0x38, 10240.0f);
    put<float>(g_map_view, 0x3c, 10240.0f);
    put<float>(g_map_view, 0x28, 3000.0f);
    put<float>(g_map_view, 0x2c, 7000.0f);

    sym_map = {
        {"ui/GameUiFrame", kFrameAddr},
        {"ui/ConfirmFrameInsert", kConfirmInsertAddr},
        {"ui/ConfirmRenderer", kConfirmRendererAddr},
        {"ui/ConfirmUiApp", reinterpret_cast<uintptr_t>(&g_ui_app_ptr)},
        {"ui/UiApp", reinterpret_cast<uintptr_t>(&g_ui_app_ptr)},
        {"ui/ItemSlot", kItemSlotAddr},
        {"ui/SlotGeometry", kSlotGeometryAddr},
        {"ui/GemForgeGrid", kGemGridAddr},
        {"ui/GemForgeEnd", kGemEndAddr},
        {"ui/GemForgeMenu", 0x140000010ull},
        {"ui/GemForgeLists", 0x140000020ull},
        {"ui/GemForgeCandidates", 0x140000030ull},
        {"ui/GemForgeSourceRet", 0x140000040ull},
        {"ui/GemForgeSlotRet", 0x140000050ull},
        {"ui/GemForgeScreenCall", 0x140000060ull},
        {"ui/GemForgeListsCall", 0x140000070ull},
        {"ui/GemForgeGemsCall", 0x140000080ull},
        {"ui/GemForgeWeaponsCall", 0x140000090ull},
        {"ui/GemForgeSwitch", 0x1400000a0ull},
        {"ui/GemForgeLowerBoundary", 0x1400000b0ull},
        {"ui/PlayStateUi", 0x1400000c0ull},
        {"ui/MapCanvasDraw", kMapDrawAddr},
        {"ui/MapCenteringOpen", kMapCenteringAddr},
        {"ui/EntityScreenToggle", kToggleAddr},
    };

    cst_map = {
        {"ui/sys.data", 0x70},
        {"ui/state.ui_state", 0x0c},
        {"ui/state.play", 0x38},
        {"ui/play.hud_screen", 0x1cd8},
        {"ui/play.interaction", 0x1ce0},
        {"ui/play.localEntity", 0x18},
        {"ui/play.models", 0x3060},
        {"ui/play.modelsCount", 0x3068},
        {"ui/model.owner", 0},
        {"ui/model.stride", 0x8f70},
        {"ui/model.views", 0x2d8},
        {"ui/model.viewsCount", 0x2e0},
        {"ui/ui.data", 0x18},
        {"ui/view.stride", 0x48},
        {"ui/view.inventoryPage", 0x00},
        {"ui/view.slotIndex", 0x04},
        {"ui/view.item", 0x08},
        {"ui/view.count", 0x10},
        {"ui/view.pide", 0x18},
        {"ui/view.durability", 0x20},
        {"ui/view.durabilityMax", 0x24},
        {"ui/view.fuel", 0x28},
        {"ui/view.fuelMax", 0x2c},
        {"ui/view.level", 0x40},
        {"ui/view.rarity", 0x44},
        {"ui/slot.resultBytes", 0x20},
        {"ui/slot.hoverCandidate", 0x10},
        {"ui/sys.frame_arg", 0x10},
        {"ui/sys.canvas_w", 0x30},
        {"ui/sys.canvas_h", 0x34},
        {"ui/sys.viewport", 0x38},
        {"ui/sys.px_per_unit", 0x48},
        {"ui/gemforge.sockets", 0x6b40},
        {"ui/gemforge.socketCount", 0x6b48},
        {"ui/gemforge.mode", 0x00},
        {"ui/gemforge.selected", 0x10},
        {"ui/gemforge.weapon", 0x18},
        {"ui/gemforge.arrayData", 0x00},
        {"ui/gemforge.arrayCount", 0x08},
        {"ui/gemforge.arrayCapacity", 0x10},
        {"ui/scope.node", 8},
        {"ui/node.rect", 0x114},
        {"map/view.zoom", 0x10},
        {"map/view.size", 0x38},
        {"map/view.cursor", 0x28},
        {"map/centering.scope", 0x58},
    };

    cap_rows = {"ui.screens", "ui.slots.inspect", "ui.gemforge.inspect", "map.view", "map.open", "ui.confirm"};

    Env& e = env();
    e = Env{};
    e.owner_name = [](KilnOwner o) { return "mod:" + std::to_string(o); };
    e.owner_alive = [](KilnOwner) { return true; };
    e.registry_version = [] { return uint64_t{1}; };
    e.now_ms = [] { return 1000.0; };
    e.tick_ms = [] { return g_ticks; };
    e.client_side = [] { return true; };
    e.layout_supported = [] { return true; };
    e.build_verified = [] { return true; };
    e.row_available = [](const char* n) { return cap_rows.count(n) != 0; };
    e.feature_open = [](const char* n) { return cap_rows.count(n) != 0; };
    e.qualified = [](const char*, std::string*) { return true; };
    e.client = [](ClientNow* out) {
        *out = g_client;
        return true;
    };
    e.screen = [](KilnUiScreen* out) {
        if (!out) return false;
        out->size = sizeof(*out);
        return kui::game_screen(out) == KILN_OK;
    };
    e.read = [](void* dst, uintptr_t src, size_t n) {
        if (!src) return false;
        std::memcpy(dst, reinterpret_cast<const void*>(src), n);
        return true;
    };
    e.write = [](uintptr_t dst, const void* src, size_t n) {
        if (!dst) return false;
        std::memcpy(reinterpret_cast<void*>(dst), src, n);
        return true;
    };
    e.symbol = [](const char* n, uintptr_t* out) {
        const auto it = sym_map.find(n);
        if (it == sym_map.end()) return false;
        *out = it->second;
        return true;
    };
    e.constant = [](const char* n, int64_t* out) {
        const auto it = cst_map.find(n);
        if (it == cst_map.end()) return false;
        *out = it->second;
        return true;
    };
    e.hook_raw = [](uintptr_t t, const char* label, int32_t priority, void* fn, void** original) -> KilnResult {
        legacy_raws.push_back({t, label ? label : "", priority, fn, original});
        if (t == kGemGridAddr) {
            g_gem_grid_fn = reinterpret_cast<GemGridFn>(fn);
            *original = reinterpret_cast<void*>(&orig_gem_grid);
        } else if (t == kItemSlotAddr) {
            g_item_slot_fn = reinterpret_cast<ItemSlotFn>(fn);
            *original = reinterpret_cast<void*>(&orig_item_slot);
        } else if (t == kMapDrawAddr) {
            g_map_draw_fn = reinterpret_cast<MapDrawFn>(fn);
            *original = reinterpret_cast<void*>(&orig_map_draw);
        } else if (t == kConfirmRendererAddr) {
            g_confirm_entry_fn = reinterpret_cast<ConfirmRendererFn>(fn);
            *original = reinterpret_cast<void*>(&orig_confirm_renderer);
        } else {
            *original = reinterpret_cast<void*>(&orig_map_draw);
        }
        return KILN_OK;
    };
    e.hook_mid = [](uintptr_t t, const char* label, KilnMidFn fn) -> KilnResult {
        legacy_mids.push_back({t, label ? label : "", fn});
        if (t == kGemEndAddr) g_gem_end_mid = fn;
        if (t == kSlotGeometryAddr) g_slot_geom_mid = fn;
        return KILN_OK;
    };
    e.gemforge_abi = [] { return true; };
    e.item_category = [](uint32_t id, uint8_t* cat) {
        if (id == 220) {
            *cat = 2;
            return 1;
        }
        if (id == 110 || id == 111) {
            *cat = 15;
            return 1;
        }
        return 0;
    };
    e.call_gemforge = [](KilnUiGemForgeFn fn, const KilnUiGemForgeFrame* m, const KilnUiGemForgeCandidate* r, uint32_t n,
                         void* u) {
        fn(m, r, n, u);
        return true;
    };
    e.call_slots_v2 = [](KilnUiSlotsFnV2 fn, const KilnUiSlotsFrame* f, const KilnUiVisibleSlotV2* s, uint32_t n,
                         void* u) {
        fn(f, s, n, u);
        return true;
    };
    e.subscribe_ui_tick = [](void (*fn)(uint64_t, void*), void* user) {
        tick_fns.push_back(fn);
        tick_users.push_back(user);
        return true;
    };
    e.hud_value = [](const char* n) -> int64_t {
        if (std::strcmp(n, "InGame") == 0) return 1;
        if (std::strcmp(n, "InGameMenu") == 0) return 4;
        if (std::strcmp(n, "Map") == 0) return 5;
        return -1;
    };
    e.thread_id = []() -> uint32_t { return 1; };
    e.call_map_toggle = [](uintptr_t, uintptr_t, uint8_t type) {
        ++map_toggles;
        last_toggle_type = type;
        return true;
    };
    e.call_map_done = [](KilnMapDoneFn fn, const KilnMapResult* r, void* u) {
        fn(r, u);
        return true;
    };
    e.call_confirm = [](uintptr_t, uint8_t* a, const text::GameText* t, const text::GameText* b, const text::GameText* y,
                        const text::GameText* n, bool* keep) {
        *keep = g_confirm_entry_fn ? g_confirm_entry_fn(a, t, b, y, n) : orig_confirm_renderer(a, t, b, y, n);
        return true;
    };
    e.call_confirm_done = [](KilnUiConfirmDoneFn fn, const KilnUiConfirmResult* r, void* u) {
        fn(r, u);
        return true;
    };
}

void run() {
    map_reset_for_tests();
    slots_reset_for_tests();
    gemforge_reset_for_tests();
    confirm_reset_for_tests();
    legacy_raws.clear();
    legacy_mids.clear();
    tick_fns.clear();
    tick_users.clear();
    confirm_draws = 0;
    map_toggles = 0;
    gem_sub_calls = 0;
    slots_sub_calls = 0;
    pilot_trace::events.clear();
    pilot_trace::popups_begins = 0;
    pilot_trace::native_image_frames = 0;

    setup_memory_and_env();

    HookInstallLog log;
    g_log = &log;
    log.symbols["ui/GameUiFrame"] = kFrameAddr;
    log.symbols["ui/ConfirmFrameInsert"] = kConfirmInsertAddr;
    log.symbols["preview/UiSlotHook"] = kSlotLoadedAddr;
    log.features = {"ui.screens", "ui.confirm", "ui.character_preview_backend"};
    log.original_handler = &fake_game_ui_frame;

    kiln::gate::GameFunctionsCore core(make_gf_env(&log));
    active_gf = core.table();
    gf::bind(active_gf);

    // Wire KilnApi for real game.cpp (kui::game_install).
    static KilnApi host_api{};
    host_api.size = sizeof(host_api);
    host_api.feature = [](KilnStr s) -> bool {
        return std::string_view(s.ptr, s.len) == "ui.screens";
    };
    host_api.symbol = [](KilnStr s, uintptr_t* out) -> KilnResult {
        const auto it = sym_map.find(std::string(s.ptr, s.len));
        if (it == sym_map.end()) return KILN_ERR_NOT_FOUND;
        *out = it->second;
        return KILN_OK;
    };
    host_api.constant = [](KilnStr s, int64_t* out) -> KilnResult {
        const auto it = cst_map.find(std::string(s.ptr, s.len));
        if (it == cst_map.end()) return KILN_ERR_NOT_FOUND;
        *out = it->second;
        return KILN_OK;
    };
    host_api.service = [](KilnStr name, uint32_t) -> const void* {
        if (std::string_view(name.ptr, name.len) == KILN_GATE_FUNCTIONS_SERVICE) return active_gf;
        return nullptr;
    };
    kui::g_api = &host_api;
    kui::g_owner = 10;

    // 1) Install ALL 4 real ui.gameUiFrame consumers + BOTH real confirmInsert consumers:
    //    - screens@0 via kui::game_install()
    CHECK(kui::game_install(), "real game.cpp game_install() succeeds via kiln.gate.functions");
    CHECK(kiln::test::installs == 0, "game.cpp did not install a legacy RawHook for ui/GameUiFrame (got %d)",
          kiln::test::installs);

    // Bridge game.cpp's UI ticks into ui_values/ui_map/ui_native_confirm's tick subscribers.
    KilnHandle tick_h = 0;
    CHECK(kui::game_subscribe_tick(kui::g_owner, &on_ui_tick_bridge, nullptr, &tick_h) == KILN_OK,
          "subscribe to game.cpp UI tick");

    //    - gemforge@110 via subscribe_gemforge_candidates
    KilnUiRegistration reg{};
    reg.size = sizeof(reg);
    CHECK(table()->subscribe_gemforge_candidates(20, &on_gem_sub, nullptr, &reg) == KILN_OK && reg.ok,
          "real ui_values_gemforge installs cleanly");

    //    - slots@100 via subscribe_slots_v2
    reg = {};
    reg.size = sizeof(reg);
    CHECK(slots_table()->subscribe(21, sizeof(KilnUiVisibleSlotV2), &on_slots_sub, nullptr, &reg) == KILN_OK && reg.ok,
          "real ui_values_slots installs cleanly");

    //    - map@90 + map.open#confirmInsert (scheduled on first view/state, installed on first UI tick)
    KilnMapState ms{};
    ms.size = sizeof(ms);
    CHECK(map_table()->state(&ms) == KILN_OK, "real ui_map plans cleanly");

    //    - ui.confirm#confirmInsert (scheduled on first status, installed on first UI tick)
    KilnUiConfirmStatus cs{};
    cs.size = sizeof(cs);
    CHECK(confirm_table()->status(&cs) == KILN_OK && cs.available == 1, "real ui_native_confirm plans cleanly");

    // Drive one frame through the single GameFunctionsCore entry trampoline so game.cpp's post-frame UI tick
    // runs install_tick() for ui_map and install_on_tick() for ui_native_confirm.
    const auto* entry = log.entry_for(kFrameAddr);
    CHECK(entry && entry->trampoline, "single GameFunctionsCore physical entry hook installed for ui.gameUiFrame");
    KilnCallFrame call_frame{};
    call_frame.gpr[0] = reinterpret_cast<uintptr_t>(g_sys + 0x10);
    call_frame.gpr[1] = 0;
    if (entry && entry->trampoline) entry->trampoline(&call_frame, entry->user);

    // Verify ZERO legacy raw hooks on ui/GameUiFrame and ZERO legacy mid hooks on ui/ConfirmFrameInsert!
    size_t legacy_frame_hooks = 0;
    for (const auto& r : legacy_raws)
        if (r.target == kFrameAddr) ++legacy_frame_hooks;
    size_t legacy_confirm_insert_hooks = 0;
    for (const auto& m : legacy_mids)
        if (m.target == kConfirmInsertAddr) ++legacy_confirm_insert_hooks;
    CHECK(legacy_frame_hooks == 0,
          "zero legacy env().hook_raw calls on ui/GameUiFrame (got %zu)", legacy_frame_hooks);
    CHECK(legacy_confirm_insert_hooks == 0,
          "zero legacy env().hook_mid calls on ui/ConfirmFrameInsert (got %zu)", legacy_confirm_insert_hooks);

    // Verify EXACTLY ONE physical entry hook on ui.gameUiFrame (shared by all 4 consumers = 8 subs)!
    CHECK(log.entry_count_for(kFrameAddr) == 1,
          "all 4 real consumers share 1 physical ui.gameUiFrame entry hook (got %zu)",
          log.entry_count_for(kFrameAddr));
    KilnGameFuncInfo gf_info{};
    gf_info.size = sizeof(gf_info);
    CHECK(active_gf->info(gf::ui::gameUiFrame::kStableId, &gf_info) == KILN_OK &&
              gf_info.state == KILN_GF_STATE_HOOKED && gf_info.subscriber_count == 8,
          "ui.gameUiFrame has 8 subscribers (4 before + 4 after; got %u)", gf_info.subscriber_count);

    // Verify EXACTLY ONE physical tap hook on ui.gameUiFrame#confirmInsert (shared by ui.confirm + ui.map = 2 subs)!
    CHECK(log.tap_count_for(kConfirmInsertAddr) == 1,
          "ui.confirm and ui.map share 1 physical confirmInsert tap hook (got %zu)",
          log.tap_count_for(kConfirmInsertAddr));
    KilnGameFuncTapInfo tap_info{};
    tap_info.size = sizeof(tap_info);
    CHECK(active_gf->tap_info(gf::ui::gameUiFrame::kStableId, gf::ui::gameUiFrame::tap_confirmInsert::kTapIndex,
                              &tap_info) == KILN_OK &&
              tap_info.state == KILN_GF_STATE_HOOKED && tap_info.subscriber_count == 2,
          "confirmInsert tap has 2 multiplexed subscribers (ui.confirm + ui.map; got %u)", tap_info.subscriber_count);

    // 2) Drive a full captured frame with all 4 real consumers active and verify exact execution order + real data!
    pilot_trace::events.clear();
    pilot_trace::record_real_order = true;
    g_hud_screen_value = 45;  // Gem Forge screen
    g_run_gem_and_slots = true;
    g_run_map_draw = true;
    g_fire_confirm_insert = true;  // first observed frame clears g_vanilla_before in ui_native_confirm
    if (entry && entry->trampoline) entry->trampoline(&call_frame, entry->user);
    pilot_trace::record_real_order = false;

    const std::vector<std::string> real_seq = {
        "before:screens@0", "original", "after:screens@0", "after:slots@100", "after:gemforge@110"};
    CHECK(pilot_trace::events == real_seq,
          "real consumers execute in exact LIFO priority order (before:screens@0 -> original -> after:screens@0 -> after:slots@100 -> after:gemforge@110)");
    CHECK(gem_sub_calls >= 1 && gem_sub_saw_ok, "real ui_values_gemforge published coherent GemFrame after screens@0");
    CHECK(slots_sub_calls >= 1 && slots_sub_count == 1, "real ui_values_slots published 1 visible slot after screens@0");

    KilnMapView mv{};
    mv.size = sizeof(mv);
    CHECK(map_table()->view(&mv) == KILN_OK && (mv.flags & KILN_MAP_VIEW_OPEN) && mv.world_width == 10240.0f,
          "real ui_map published OPEN KilnMapView after screens@0");

    // 3) Multiplexed confirmInsert tap: queue BOTH a ui.confirm dialog AND a ui_map OPEN request on an InGame frame!
    g_hud_screen_value = 1;  // InGame
    g_run_gem_and_slots = false;
    g_run_map_draw = false;
    g_fire_confirm_insert = true;
    // Frame to move game.cpp's published screen to InGame (hud 1)
    if (entry && entry->trampoline) entry->trampoline(&call_frame, entry->user);

    uint64_t q_id = 0;
    CHECK(confirm_table()->request(30, KilnStr{"Confirm?", 8}, KilnStr{"Body", 4}, KilnStr{"Yes", 3}, KilnStr{"No", 2},
                                   [](const KilnUiConfirmResult*, void*) {}, nullptr, &q_id) == KILN_OK &&
              q_id != 0,
          "queue real confirmation question");
    uint64_t map_req_id = 0;
    KilnMapRequest mreq{};
    mreq.size = sizeof(mreq);
    mreq.op = KILN_MAP_OP_OPEN;
    mreq.screen = KILN_MAP_SCREEN_STANDALONE;
    mreq.zoom_step = -1;
    CHECK(map_table()->request(31, &mreq, [](const KilnMapResult*, void*) {}, nullptr, &map_req_id) == KILN_OK &&
              map_req_id != 0,
          "queue real map OPEN request");

    confirm_draws = 0;
    map_toggles = 0;
    if (entry && entry->trampoline) entry->trampoline(&call_frame, entry->user);
    CHECK(confirm_draws == 1 && map_toggles == 1 && last_toggle_type == 5,
          "ONE confirmInsert physical tap hook dispatches BOTH ui.confirm (draws=%d) AND ui.map (toggles=%d, type=%u)",
          confirm_draws, map_toggles, static_cast<unsigned>(last_toggle_type));

    // 4) Recursive GameUiFrame (depth 1 -> depth 2 -> depth 2 returns -> depth 1 returns):
    //    depth 2 must not clear outer TLS collectors or prematurely publish; depth 1 must publish once and reset TLS.
    g_hud_screen_value = 45;
    g_run_gem_and_slots = true;
    g_run_map_draw = true;
    g_fire_confirm_insert = false;
    g_active_call_frame = &call_frame;
    {
        // One sync frame so game.cpp publishes hud 45 before the recursive capture frame.
        if (entry && entry->trampoline) entry->trampoline(&call_frame, entry->user);
        const int gem_before = gem_sub_calls;
        const int slots_before = slots_sub_calls;
        gem_sub_saw_ok = false;
        slots_sub_count = 0;
        g_depth2_saw_outer_tls = false;
        g_depth2_skipped_publish = false;
        g_orig_mode = OrigMode::RecurseNormal;
        if (entry && entry->trampoline) entry->trampoline(&call_frame, entry->user);
        g_orig_mode = OrigMode::Normal;
        CHECK(g_depth2_saw_outer_tls && g_depth2_skipped_publish,
              "recursive depth-2 frame preserves outer TLS collectors and does not prematurely publish");
        CHECK(t_gem == nullptr && t_frame == nullptr && t_map == nullptr,
              "after recursive frame returns to depth 0, all TLS frame pointers are reset to null");
        CHECK(gem_sub_calls == gem_before + 1 && !gem_sub_saw_ok && slots_sub_calls == slots_before + 1 &&
                  slots_sub_count == 1,
              "outer depth-1 frame publishes once at depth 0 (slots ok; gemforge sees frame+2 and refuses stale frame)");
        KilnMapView mv_rec{};
        mv_rec.size = sizeof(mv_rec);
        CHECK(map_table()->view(&mv_rec) == KILN_OK && (mv_rec.flags & KILN_MAP_VIEW_OPEN),
              "outer depth-1 frame preserves and publishes OPEN map view after depth-2 returns");
    }

    // 5) Original GameUiFrame unwinds/throws at depth 1 (skipping after): next frame must recover cleanly,
    //    never leaving t_gem/t_frame/t_map wedged or gem_ring().drawing stuck true.
    {
        bool threw = false;
        g_orig_mode = OrigMode::ThrowOnce;
        try {
            if (entry && entry->trampoline) entry->trampoline(&call_frame, entry->user);
        } catch (const TestOriginalThrow&) {
            threw = true;
        }
        g_orig_mode = OrigMode::Normal;
        CHECK(threw, "simulated depth-1 original throw unwinds past dispatch");

        const int gem_before = gem_sub_calls;
        const int slots_before = slots_sub_calls;
        gem_sub_saw_ok = false;
        slots_sub_count = 0;
        if (entry && entry->trampoline) entry->trampoline(&call_frame, entry->user);
        CHECK(t_gem == nullptr && t_frame == nullptr && t_map == nullptr,
              "next frame after depth-1 original unwind resets all TLS pointers to null");
        CHECK(gem_sub_calls == gem_before + 1 && gem_sub_saw_ok && slots_sub_calls == slots_before + 1 &&
                  slots_sub_count == 1,
              "next frame after depth-1 original unwind recovers and publishes gemforge + slots cleanly");
        KilnUiGemForgeFrame gf_copy{};
        gf_copy.size = sizeof(gf_copy);
        KilnUiGemForgeCandidate gf_rows[4]{};
        for (auto& row : gf_rows) row.size = sizeof(row);
        uint32_t req = 0;
        CHECK(gemforge_copy(20, 0, 0, &gf_copy, gf_rows, 4, &req) == KILN_OK && gf_copy.ok == 1 && req == 2,
              "gemforge_copy succeeds after depth-1 unwind recovery (r.drawing not stuck true)");
        KilnMapView mv_after{};
        mv_after.size = sizeof(mv_after);
        CHECK(map_table()->view(&mv_after) == KILN_OK && (mv_after.flags & KILN_MAP_VIEW_OPEN),
              "ui_map recovers and publishes OPEN view after depth-1 unwind");
    }

    // 6) Recursive depth-2 throws/unwinds and is caught inside depth-1 original: AfterGuard runs depth-2's
    //    after hooks during unwind (so depth-2 pops its own nesting cleanly and screens@0's after_frame()
    //    advances screen.frame to frame + 2, matching OrigMode::RecurseNormal). Depth-1 then closes cleanly
    //    with zero leaked TLS depth, and a subsequent normal frame still publishes gemforge + slots cleanly.
    {
        const int gem_before = gem_sub_calls;
        const int slots_before = slots_sub_calls;
        gem_sub_saw_ok = false;
        slots_sub_count = 0;
        g_depth2_saw_outer_tls = false;
        g_depth2_skipped_publish = false;
        g_orig_mode = OrigMode::RecurseThrowCaught;
        if (entry && entry->trampoline) entry->trampoline(&call_frame, entry->user);
        g_orig_mode = OrigMode::Normal;
        CHECK(g_depth2_saw_outer_tls && g_depth2_skipped_publish,
              "caught depth-2 unwind leaves outer TLS intact until depth-1 closes");
        CHECK(t_gem == nullptr && t_frame == nullptr && t_map == nullptr,
              "depth-1 after closes cleanly and clears all TLS pointers with zero leaked depth");
        CHECK(gem_sub_calls == gem_before + 1 && !gem_sub_saw_ok && slots_sub_calls == slots_before + 1 &&
                  slots_sub_count == 1,
              "depth-1 publishes once after caught depth-2 unwind (slots ok; gemforge sees frame+2 via AfterGuard and refuses stale frame)");

        const int gem_next = gem_sub_calls;
        const int slots_next = slots_sub_calls;
        gem_sub_saw_ok = false;
        slots_sub_count = 0;
        if (entry && entry->trampoline) entry->trampoline(&call_frame, entry->user);
        CHECK(t_gem == nullptr && t_frame == nullptr && t_map == nullptr,
              "subsequent normal frame after caught depth-2 unwind clears all TLS pointers");
        CHECK(gem_sub_calls == gem_next + 1 && gem_sub_saw_ok && slots_sub_calls == slots_next + 1 &&
                  slots_sub_count == 1,
              "subsequent normal frame after caught depth-2 unwind publishes gemforge + slots cleanly");
    }

    // 7) Earlier before subscriber faults (priority 120): GameFunctionsCore removes only the faulting subscriber,
    //    and all downstream before + after subscribers (gemforge@110, slots@100, map@90, screens@0) still run.
    {
        int fault_hits = 0;
        auto bad_before = gf::ui::gameUiFrame::before(
            active_gf, 99,
            [&](const auto&) {
                ++fault_hits;
                throw TestSubFault{};
            },
            /*priority=*/120);
        CHECK(static_cast<bool>(bad_before), "attach faulting before subscriber at priority 120");
        const int gem_before = gem_sub_calls;
        const int slots_before = slots_sub_calls;
        gem_sub_saw_ok = false;
        slots_sub_count = 0;
        if (entry && entry->trampoline) entry->trampoline(&call_frame, entry->user);
        CHECK(fault_hits == 1 && gem_sub_calls == gem_before + 1 && gem_sub_saw_ok &&
                  slots_sub_calls == slots_before + 1 && slots_sub_count == 1 &&
                  t_gem == nullptr && t_frame == nullptr && t_map == nullptr,
              "fault in earlier before subscriber does not prevent downstream before/after from running and publishing");
        // Next frame: faulting subscriber stays removed and does not run again.
        if (entry && entry->trampoline) entry->trampoline(&call_frame, entry->user);
        CHECK(fault_hits == 1, "faulted before subscriber is removed and never fires again");
        bad_before.reset();
    }
    g_active_call_frame = nullptr;

    // 8) Verify hooks.json / report_json includes KilnOwner{0} subscriptions with non-empty owner name.
    {
        const std::string report = core.report_json_string();
        CHECK(report.find("\"ui.gameUiFrame\"") != std::string::npos &&
                  report.find("\"kiln.core\"") != std::string::npos,
              "report_json reports KilnOwner{0} subscriptions with non-empty owner name");
    }

    // 9) Unload game.cpp (screens@0) independently (twice: idempotent) -> game.cpp stops firing while
    //    gemforge/slots/map still run both before and after cleanly even with game.cpp unloaded!
    const int popups_before_unload = pilot_trace::popups_begins;
    const int slots_before_unload = slots_sub_calls;
    const int gem_before_unload = gem_sub_calls;
    kui::game_unload();
    kui::game_unload();  // idempotent: no double-unsubscribe or crash
    CHECK(active_gf->info(gf::ui::gameUiFrame::kStableId, &gf_info) == KILN_OK && gf_info.subscriber_count == 6,
          "game_unload() removes only game.cpp's 2 subscriptions, leaving 6 (got %u)", gf_info.subscriber_count);
    if (entry && entry->trampoline) entry->trampoline(&call_frame, entry->user);
    CHECK(pilot_trace::popups_begins == popups_before_unload && slots_sub_calls == slots_before_unload + 1 &&
              gem_sub_calls == gem_before_unload + 1 && t_gem == nullptr && t_frame == nullptr && t_map == nullptr,
          "after game_unload(), screens@0 stops while slots@100, gemforge@110, and map@90 continue and clear TLS cleanly");
    {
        auto& r = gem_ring();
        std::lock_guard lk(r.mu);
        CHECK(!r.drawing, "gem_ring().drawing is cleared after standalone frame with game.cpp unloaded");
    }

    // 10) Partial failure rollback in kui::game_install(): if the 2nd subscribe (before) fails after the 1st
    //     subscribe (after) succeeds, game_install() returns false and rolls back the 1st subscription cleanly!
    {
        static const KilnGateFunctionsApi* real_api = nullptr;
        static int sub_calls = 0;
        real_api = active_gf;
        sub_calls = 0;
        KilnGateFunctionsApi failing_api = *active_gf;
        failing_api.subscribe = [](KilnOwner owner, const KilnGameFuncSubDesc* desc, KilnGameFuncFn fn, void* user,
                                   KilnHandle* out) -> KilnResult {
            if (++sub_calls == 2) return KILN_ERR_INTERNAL;
            return real_api->subscribe(owner, desc, fn, user, out);
        };
        const KilnGateFunctionsApi* saved_gf = active_gf;
        active_gf = &failing_api;
        CHECK(!kui::game_install(), "game_install() fails when 2nd subscribe fails after 1st succeeds");
        active_gf = saved_gf;
        gf::bind(active_gf);
        CHECK(active_gf->info(gf::ui::gameUiFrame::kStableId, &gf_info) == KILN_OK && gf_info.subscriber_count == 6,
              "failed game_install() rolled back its 1st subscription cleanly (subscriber_count=%u)",
              gf_info.subscriber_count);
    }

    // Clean up all static subscriptions before core leaves scope.
    kui::game_unload();
    map_reset_for_tests();
    slots_reset_for_tests();
    gemforge_reset_for_tests();
    confirm_reset_for_tests();
    gf::bind(nullptr);
    active_gf = nullptr;
    g_log = nullptr;
}

}  // namespace real_e2e

// =====================================================================================================================
// Test 3: ui.gameUiFrame::tap_slotLoaded and ui.recordFrame::{tap_entry, tap_recordHook} + register isolation
// =====================================================================================================================
void test_preview_taps_and_isolation() {
    HookInstallLog log;
    constexpr uintptr_t kSlotLoadedAddr = 0x140bd0fd7ull;
    constexpr uintptr_t kRecordEntryAddr = 0x140861990ull;
    constexpr uintptr_t kRecordHookAddr = 0x140861f7full;
    log.symbols["preview/UiSlotHook"] = kSlotLoadedAddr;
    log.symbols["preview/RecordFrame"] = kRecordEntryAddr;
    log.symbols["preview/RecordHook"] = kRecordHookAddr;
    log.features.insert("ui.character_preview_backend");

    kiln::gate::GameFunctionsCore core(make_gf_env(&log));
    const KilnGateFunctionsApi* api = core.table();

    uintptr_t got_slot_a = 0, got_slot_b = 0;
    uintptr_t got_app = 0, got_r14 = 0, got_rbp = 0;

    // Two owners subscribe to tap_slotLoaded -> ONE physical tap hook.
    auto slot_a = gf::ui::gameUiFrame::tap_slotLoaded::observe(
        api, 201, [&](const auto& ev) { got_slot_a = reinterpret_cast<uintptr_t>(ev.uiSlot); });
    auto slot_b = gf::ui::gameUiFrame::tap_slotLoaded::observe(
        api, 202, [&](const auto& ev) { got_slot_b = reinterpret_cast<uintptr_t>(ev.uiSlot); });

    // Also attach a raw observe tap callback that tries to clobber registers, proving Core enforces read-only isolation.
    KilnGameFuncTapDesc rogue{};
    rogue.size = sizeof(rogue);
    rogue.func_id = gf::ui::gameUiFrame::kStableId;
    rogue.tap_index = gf::ui::gameUiFrame::tap_slotLoaded::kTapIndex;
    rogue.mode = KILN_GF_TAP_OBSERVE;
    rogue.priority = 50;
    KilnHandle rogue_h = 0;
    CHECK(api->subscribe_tap(
              203, &rogue,
              [](KilnRegisters* r, uintptr_t, void*) {
                  r->rcx = 0xDEADBEEFull;
                  r->rax = 0xBADCAFEull;
                  r->r14 = 0x1337ull;
              },
              nullptr, &rogue_h) == KILN_OK,
          "attach raw observe tap subscriber for isolation check");

    auto rec_entry = gf::ui::recordFrame::tap_entry::observe(
        api, 201, [&](const auto& ev) { got_app = reinterpret_cast<uintptr_t>(ev.application); });
    auto rec_hook = gf::ui::recordFrame::tap_recordHook::observe(api, 201, [&](const auto& ev) {
        got_r14 = reinterpret_cast<uintptr_t>(ev.optionsSlot);
        got_rbp = reinterpret_cast<uintptr_t>(ev.frameBase);
    });

    CHECK(slot_a && slot_b && rec_entry && rec_hook, "all preview tap subscriptions succeed");
    CHECK(log.tap_count_for(kSlotLoadedAddr) == 1, "tap_slotLoaded installs 1 physical tap hook");
    CHECK(log.tap_count_for(kRecordEntryAddr) == 1, "recordFrame#entry installs 1 physical tap hook");
    CHECK(log.tap_count_for(kRecordHookAddr) == 1, "recordFrame#recordHook installs 1 physical tap hook");

    // Fire tap_slotLoaded through physical trampoline and verify BOTH typed subscribers see exact rcx AND registers stay untouched.
    {
        KilnRegisters regs{};
        regs.rax = 0xAAAAAAAAull;
        regs.rcx = 0x140ABCDEF0ull;
        regs.r14 = 0xBBBBBBBBull;
        const KilnRegisters before = regs;
        const auto* tap = log.tap_for(kSlotLoadedAddr);
        CHECK(tap && tap->trampoline, "slotLoaded trampoline installed");
        tap->trampoline(&regs, tap->user);
        CHECK(got_slot_a == 0x140ABCDEF0ull && got_slot_b == 0x140ABCDEF0ull,
              "slotLoaded delivers uiSlot to all subscribers even after rogue observe callback mutated snapshot");
        CHECK(std::memcmp(&regs, &before, sizeof(regs)) == 0,
              "slotLoaded enforces read-only register isolation across all subscribers");
    }

    // Fire ui.recordFrame::tap_entry and tap_recordHook.
    {
        KilnRegisters entry_regs{};
        entry_regs.rcx = 0x200000100ull;
        const KilnRegisters entry_before = entry_regs;
        const auto* tap = log.tap_for(kRecordEntryAddr);
        CHECK(tap && tap->trampoline, "recordFrame#entry trampoline installed");
        tap->trampoline(&entry_regs, tap->user);
        CHECK(got_app == 0x200000100ull && std::memcmp(&entry_regs, &entry_before, sizeof(entry_regs)) == 0,
              "recordFrame#entry delivers application (rcx) with register isolation");
    }
    {
        KilnRegisters hook_regs{};
        hook_regs.r14 = 0x200034528ull;
        hook_regs.rbp = 0x7FFF00001200ull;
        const KilnRegisters hook_before = hook_regs;
        const auto* tap = log.tap_for(kRecordHookAddr);
        CHECK(tap && tap->trampoline, "recordFrame#recordHook trampoline installed");
        tap->trampoline(&hook_regs, tap->user);
        CHECK(got_r14 == 0x200034528ull && got_rbp == 0x7FFF00001200ull &&
                  std::memcmp(&hook_regs, &hook_before, sizeof(hook_regs)) == 0,
              "recordFrame#recordHook delivers optionsSlot (r14) and frameBase (rbp) with register isolation");
    }

    // Revoke owner 201 -> owner 202 on tap_slotLoaded still receives updates!
    log.dead_owners.insert(201);
    const uint32_t revoked = core.revoke_owner(201);
    CHECK(revoked == 3, "revoking owner 201 removes its 3 tap subscriptions (got %u)", revoked);
    got_slot_a = 0;
    got_slot_b = 0;
    got_app = 0;
    got_r14 = 0;
    got_rbp = 0;
    {
        KilnRegisters regs{};
        regs.rcx = 0x1409999999ull;
        const auto* tap = log.tap_for(kSlotLoadedAddr);
        tap->trampoline(&regs, tap->user);
        CHECK(got_slot_a == 0 && got_slot_b == 0x1409999999ull,
              "owner 202 still receives tap_slotLoaded after owner 201 is revoked");
    }

    api->unsubscribe(rogue_h);
    slot_a.reset();
    slot_b.reset();
    rec_entry.reset();
    rec_hook.reset();
}

}  // namespace

int main() {
    test_exact_4_consumer_order_and_revocation();
    real_e2e::run();
    test_preview_taps_and_isolation();
    std::printf("game_functions_pilot_test: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
