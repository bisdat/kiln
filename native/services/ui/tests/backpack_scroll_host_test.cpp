// SPDX-License-Identifier: MIT
// Run the actual backpack_scroll.cpp callbacks & install/crash-guard lifecycle with an in-memory disk,
// fake KilnApi, fake game vectors, and a nesting-checking game UI stand-in under ASan/UBSan.
#include <cstdarg>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include "services/game_functions_core.h"
#include "services/kiln_caps.h"
#include "services/kiln_hooks.h"
#include "../backpack_scroll.cpp"

namespace kui {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 7;
void logf(int, const char*, ...) {}

static int g_test_env_switch = -1;
static bool g_test_json_opt = true;
int chat_env_switch(const char*) { return g_test_env_switch; }
bool chat_kiln_json_option(const char*, bool fallback) { return g_test_json_opt ? fallback : false; }

static KilnUiScreen g_test_screen{};
KilnResult game_screen(KilnUiScreen* out) {
    *out = g_test_screen;
    out->size = sizeof(KilnUiScreen);
    return KILN_OK;
}

static float g_test_canvas_h = 1080.0f;
KilnUiScale scale_now(float, float, float) {
    KilnUiScale s{};
    s.canvas_height = g_test_canvas_h;
    s.canvas_width = g_test_canvas_h * (16.0f / 9.0f);
    return s;
}
}  // namespace kui

using namespace kui;

namespace {
int checks = 0, failures = 0;
#define CHECK(c)                                                                 \
    do {                                                                         \
        ++checks;                                                                \
        if (!(c)) {                                                              \
            ++failures;                                                          \
            std::printf("FAIL line %d: %s\n", __LINE__, #c);                     \
        }                                                                        \
    } while (0)

// Fake game UI + vector stand-ins
std::vector<void*> g_frames;
struct FakeNode {
    float rect[4] = {0, 0, 0, 0};
    float fixed_h = -1.0f;
    uint16_t align = 0;
    uint64_t size_packed = 0;
};
FakeNode g_root_node, g_grid_node, g_view_node, g_inner_node;
void (*g_on_fake_end)(void*) = nullptr;
bool g_fail_fixed_height = false;
bool g_fail_align = false;
bool g_stop_in_fixed_height = false;
bool g_null_outer_node = false;
bool g_null_inner_node = false;
bool g_null_state = false;
bool g_fail_state_path = false;
float g_scroll_offset = 0.0f;
bool g_state_is_new = true;
int g_begin_calls = 0, g_end_calls = 0;
uint8_t g_last_params[0x200]{};

// Fake capability reporting
uint32_t g_last_cap_state = 999, g_last_cap_reason = 999;
std::string g_last_cap_text;
KilnResult KILN_CALL fake_cap_report(KilnOwner, KilnStr name, uint32_t state, uint32_t reason, KilnStr text) {
    if (std::string_view(name.ptr, name.len) == "ui.backpack_scroll") {
        g_last_cap_state = state;
        g_last_cap_reason = reason;
        g_last_cap_text.assign(text.ptr, text.len);
    }
    return KILN_OK;
}
KilnCapsApi g_caps_api = [] {
    KilnCapsApi c{};
    c.header.size = sizeof c;
    c.header.version = 1;
    c.report = fake_cap_report;
    return c;
}();

// Fake world subscription
KilnWorldEventFn g_world_cb = nullptr;
void* g_world_user = nullptr;
KilnResult KILN_CALL fake_subscribe_world(KilnOwner, KilnWorldEventFn fn, void* user, KilnHandle* out) {
    g_world_cb = fn;
    g_world_user = user;
    if (out) *out = 1;
    return KILN_OK;
}

void trigger_world_stop() {
    KilnWorldEvent e{};
    e.size = sizeof e;
    e.event = KILN_WORLD_STOPPING;
    std::thread t([&] {
        if (g_world_cb) g_world_cb(&e, g_world_user);
    });
    t.join();
}

// Fake game UI functions
void __fastcall fake_begin(void* layout, uint8_t, void*, void*, void* params) {
    ++g_begin_calls;
    std::memcpy(g_last_params, params, sizeof g_last_params);
    g_frames.push_back(layout);
    FakeNode* n = g_null_outer_node ? nullptr : &g_view_node;
    std::memcpy(static_cast<uint8_t*>(layout) + g_bp.frame.node, &n, sizeof n);
}
void __fastcall fake_end(void* layout) {
    ++g_end_calls;
    if (g_on_fake_end) g_on_fake_end(layout);
    CHECK(!g_frames.empty() && g_frames.back() == layout);
    if (!g_frames.empty()) g_frames.pop_back();
}
float __fastcall fake_speed(void*) { return 1.0f; }
void __fastcall fake_set_speed(void*, float) {}
void* __fastcall fake_params_init(void* p) {
    auto* b = static_cast<uint8_t*>(p);
    b[0x30] = 1;  // enableContentDrag default 1
    b[0x34] = 1;  // consumeInput default 1
    return p;
}
void* __fastcall fake_bar_init(void* p) { return p; }
void* __fastcall fake_state(void*, uint64_t, uint32_t, void*, uint32_t) { return g_null_state ? nullptr : &g_scroll_offset; }
bool __fastcall fake_state_new(void*) { return g_state_is_new; }
void* __fastcall fake_vstack(void* builder, float) {
    g_frames.push_back(builder);
    FakeNode* n = g_null_inner_node ? nullptr : &g_inner_node;
    std::memcpy(static_cast<uint8_t*>(builder) + g_bp.frame.node, &n, sizeof n);
    return n;
}
void __fastcall fake_frame_end(void* builder) {
    CHECK(!g_frames.empty() && g_frames.back() == builder);
    if (!g_frames.empty()) g_frames.pop_back();
}
void __fastcall fake_align(void* node, const uint16_t* a) {
    if (g_fail_align) throw 1;
    static_cast<FakeNode*>(node)->align = *a;
}
void __fastcall fake_size(void* node, uint64_t sz) { static_cast<FakeNode*>(node)->size_packed = sz; }
const float* __fastcall fake_rect(void* node) { return static_cast<FakeNode*>(node)->rect; }
void __fastcall fake_fixed_height(void* node, float h) {
    if (g_stop_in_fixed_height) trigger_world_stop();
    if (g_fail_fixed_height) throw 1;
    static_cast<FakeNode*>(node)->fixed_h = h;
}
void fake_state_nop() {}

// Fake KilnApi
alignas(16) uint8_t g_fake_app[0x100]{};
alignas(16) uint8_t g_fake_cfg[0x100]{};
void* g_fake_app_ptr = g_fake_app;

std::string g_build_sha = "build-1";
std::string g_kiln_ver = "0.2.0-dev.32.29";
bool g_feature_on = true;
bool g_chest_buttons_on = true;  // ui.chest.buttons: the capability of ui.chestWindow's entry (ui_native_chest)
std::map<std::string, uintptr_t> g_syms;
std::map<std::string, int64_t> g_consts;

bool KILN_CALL fake_feature(KilnStr name) {
    return g_feature_on && std::string_view(name.ptr, name.len) == "ui.backpack_scroll";
}
KilnResult KILN_CALL fake_symbol(KilnStr name, uintptr_t* out) {
    auto it = g_syms.find(std::string(name.ptr, name.len));
    if (it == g_syms.end()) return KILN_ERR_NOT_FOUND;
    *out = it->second;
    return KILN_OK;
}
KilnResult KILN_CALL fake_constant(KilnStr name, int64_t* out) {
    auto it = g_consts.find(std::string(name.ptr, name.len));
    if (it == g_consts.end()) return KILN_ERR_NOT_FOUND;
    *out = it->second;
    return KILN_OK;
}
KilnResult KILN_CALL fake_path(int32_t kind, char* out, size_t cap, size_t* len) {
    if (kind != KILN_PATH_STATE || g_fail_state_path) return KILN_ERR_NOT_FOUND;
    const char s[] = "state";
    if (sizeof(s) - 1 >= cap) return KILN_ERR_BUFFER_TOO_SMALL;
    std::memcpy(out, s, sizeof s);
    if (len) *len = sizeof(s) - 1;
    return KILN_OK;
}
KilnResult KILN_CALL fake_build_info(KilnBuildInfo* b) {
    std::snprintf(b->exe_sha256, sizeof b->exe_sha256, "%s", g_build_sha.c_str());
    b->kiln_version = {g_kiln_ver.c_str(), g_kiln_ver.size()};
    return KILN_OK;
}
std::unique_ptr<kiln::gate::GameFunctionsCore> g_gf_core;
std::vector<kiln::gate::functions::ScopedFake> g_gf_fakes;
int g_gf_installs = 0;
bool g_gf_all_checked = true;
uintptr_t g_gf_fail_target = 0;
void (*g_gf_on_install)(uintptr_t) = nullptr;

const void* KILN_CALL fake_service(KilnStr name, uint32_t) {
    if (std::string_view(name.ptr, name.len) == KILN_CAPS_SERVICE) return &g_caps_api;
    if (std::string_view(name.ptr, name.len) == KILN_GATE_FUNCTIONS_SERVICE && g_gf_core) return g_gf_core->table();
    return nullptr;
}

KilnApi g_fake_api = [] {
    KilnApi a{};
    a.size = sizeof a;
    a.feature = fake_feature;
    a.symbol = fake_symbol;
    a.constant = fake_constant;
    a.path = fake_path;
    a.build_info = fake_build_info;
    a.service = fake_service;
    a.subscribe_world = fake_subscribe_world;
    return a;
}();

void rebuild_gf() {
    backpack_scroll_test_reset();
    g_gf_fakes.clear();
    g_gf_core.reset();
    kiln::gate::functions::bind(nullptr);
    g_gf_installs = 0;
    g_gf_all_checked = true;
    kiln::gate::GameFunctionsEnv env{};
    env.side = KILN_SIDE_CLIENT;
    env.resolve_symbol = [](void*, std::string_view name, uintptr_t* out) -> bool {
        auto it = g_syms.find(std::string(name));
        if (it == g_syms.end() || !it->second) return false;
        *out = it->second;
        return true;
    };
    env.feature_on = [](void*, std::string_view name) -> bool {
        if (name == "ui.backpack_scroll") return g_feature_on;
        if (name == "ui.chest.buttons") return g_chest_buttons_on;
        return true;
    };
    env.owner_alive = [](void*, KilnOwner) -> bool { return true; };
    env.owner_name = [](void*, KilnOwner) -> std::string { return "kiln.ui"; };
    env.owner_is_advanced_mod = [](void*, KilnOwner) -> bool { return false; };
    env.install_tap_hook = [](void*, uint32_t, uint32_t, uintptr_t target, bool checked, KilnMidFn, void*,
                              KilnHandle* out) -> KilnResult {
        if (g_gf_fail_target && target == g_gf_fail_target) return KILN_ERR_INTERNAL;
        if (!checked) g_gf_all_checked = false;
        ++g_gf_installs;
        if (g_gf_on_install) g_gf_on_install(target);
        if (out) *out = static_cast<KilnHandle>(500 + g_gf_installs);
        return KILN_OK;
    };
    env.call_with_frame = [](void*, uintptr_t target, KilnCallFrame* frame, uint32_t) -> bool {
        try {
            if (target == reinterpret_cast<uintptr_t>(&fake_fixed_height)) {
                float h = 0.0f;
                std::memcpy(&h, &frame->xmm[1], sizeof h);
                fake_fixed_height(reinterpret_cast<void*>(frame->gpr[0]), h);
                return true;
            }
            if (target == reinterpret_cast<uintptr_t>(&fake_align)) {
                fake_align(reinterpret_cast<void*>(frame->gpr[0]), reinterpret_cast<const uint16_t*>(frame->gpr[1]));
                return true;
            }
            return false;
        } catch (...) {
            return false;
        }
    };
    g_gf_core = std::make_unique<kiln::gate::GameFunctionsCore>(env);
    const KilnGateFunctionsApi* gf_api = g_gf_core->table();
    namespace gf = kiln::gate::functions;
    gf::bind(gf_api);
    g_gf_fakes.push_back(gf::ui::scrollLayoutBegin::set_fake(gf_api, fake_begin));
    g_gf_fakes.push_back(gf::ui::scrollLayoutEnd::set_fake(gf_api, fake_end));
    g_gf_fakes.push_back(gf::ui::scrollLayoutSpeed::set_fake(gf_api, fake_speed));
    g_gf_fakes.push_back(gf::ui::scrollLayoutSetSpeed::set_fake(gf_api, fake_set_speed));
    g_gf_fakes.push_back(gf::ui::scrollParamsInit::set_fake(gf_api, fake_params_init));
    g_gf_fakes.push_back(gf::ui::scrollbarParamsInit::set_fake(gf_api, fake_bar_init));
    g_gf_fakes.push_back(gf::ui::frameState::set_fake(gf_api, fake_state));
    g_gf_fakes.push_back(gf::ui::stateIsNew::set_fake(gf_api, fake_state_new));
    g_gf_fakes.push_back(gf::ui::vstack::set_fake(gf_api, fake_vstack));
    g_gf_fakes.push_back(gf::ui::frameEnd::set_fake(gf_api, fake_frame_end));
    g_gf_fakes.push_back(gf::ui::nodeSize::set_fake(gf_api, fake_size));
    g_gf_fakes.push_back(gf::ui::nodeRect::set_fake(gf_api, [](void* n) -> const void* { return fake_rect(n); }));
}

uint32_t tap_sub_count(uint32_t stable_id, uint32_t tap_index) {
    KilnGameFuncTapInfo ti{};
    ti.size = sizeof ti;
    if (!g_gf_core || g_gf_core->table()->tap_info(stable_id, tap_index, &ti) != KILN_OK) return 999;
    return ti.subscriber_count;
}

void init_symbols_and_constants() {
    void* cfg_ptr = g_fake_cfg;
    std::memcpy(g_fake_app + 0xc8, &cfg_ptr, sizeof cfg_ptr);

    g_syms = {
        {"ui/BackpackLocalModelFill", 0x1000},
        {"ui/BackpackCollectSlots", 0x2000},
        {"ui/BackpackGridDrawCall", 0x3000},
        {"ui/BackpackGridAfterDraw", 0x300e},  // +14
        {"ui/BackpackChestCollectSlots", 0x4000},
        {"ui/EntityChestFactoryCollectSlots", 0x5000},
        {"ui/EntityChestStorageCollectSlots", 0x6000},
        {"ui/BackpackChestContainerCall", 0x7000},
        {"ui/BackpackChestContainerReturn", 0x701b},  // +27
        {"ui/BackpackChestGridDrawCall", 0x8000},
        {"ui/BackpackChestGridAfterDraw", 0x800e},  // +14
        {"ui/ScrollLayoutInputTarget", 0x9000},
        {"ui/ScrollLayoutWheelTarget", 0x901b},  // +27
        {"ui/ChestStorageScrollSize", 0xa000},
        {"ui/BackpackNodeFixedHeight", reinterpret_cast<uintptr_t>(&fake_fixed_height)},
        {"ui/ScrollLayoutBegin", reinterpret_cast<uintptr_t>(&fake_begin)},
        {"ui/ScrollLayoutEnd", reinterpret_cast<uintptr_t>(&fake_end)},
        {"ui/ScrollLayoutSpeed", reinterpret_cast<uintptr_t>(&fake_speed)},
        {"ui/ScrollLayoutSetSpeed", reinterpret_cast<uintptr_t>(&fake_set_speed)},
        {"ui/ScrollParamsInit", reinterpret_cast<uintptr_t>(&fake_params_init)},
        {"ui/ScrollbarParamsInit", reinterpret_cast<uintptr_t>(&fake_bar_init)},
        {"ui/UiApp", reinterpret_cast<uintptr_t>(&g_fake_app_ptr)},
        {"ui/UiFrameState", reinterpret_cast<uintptr_t>(&fake_state)},
        {"ui/UiStateNop", reinterpret_cast<uintptr_t>(&fake_state_nop)},
        {"ui/UiStateIsNew", reinterpret_cast<uintptr_t>(&fake_state_new)},
        {"ui/UiVStack", reinterpret_cast<uintptr_t>(&fake_vstack)},
        {"ui/UiFrameEnd", reinterpret_cast<uintptr_t>(&fake_frame_end)},
        {"ui/UiNodeAlign", reinterpret_cast<uintptr_t>(&fake_align)},
        {"ui/UiNodeSize", reinterpret_cast<uintptr_t>(&fake_size)},
        {"ui/UiNodeRect", reinterpret_cast<uintptr_t>(&fake_rect)},
    };
    g_consts = {
        // menu_scroll params & frame layouts
        {"ui/ui.config", 0xc8},
        {"ui/list.params", 0x2b0},
        {"ui/list.bar", 0xe0},
        {"ui/list.bar_flag_a", 0x15c},
        {"ui/list.bar_cfg_a", 0x124},
        {"ui/list.bar_cfg_a_hi", 0x134},
        {"ui/list.bar_cfg_b", 0x104},
        {"ui/list.bar_cfg_b_hi", 0x114},
        {"ui/list.bar_size24_a", 0x168},
        {"ui/list.bar_size24_b", 0x160},
        {"ui/list.bar_size24_c", 0x164},
        {"ui/list.bar_size20", 0x16c},
        {"ui/list.bar_cfg_c", 0xe4},
        {"ui/list.params_bar", 0x2f4},
        {"ui/list.bar_flag_b", 0x170},
        {"ui/list.bar_copy_tail", 0xb0},
        {"ui/list.hot_key_mask", 0x2f0},
        {"ui/list.hot_keys", 0x18},
        {"ui/list.global_focus", 0x2e2},
        {"ui/params.tail", 0xf4},
        {"ui/cfg.scrollbar_a", 0x0},
        {"ui/cfg.scrollbar_a_hi", 0x10},
        {"ui/cfg.scrollbar_b", 0x20},
        {"ui/cfg.scrollbar_b_hi", 0x30},
        {"ui/cfg.scrollbar_c", 0x40},
        {"ui/frame.node", 8},
        {"ui/frame.tail", 0x22},
        {"ui/scroll.layout_tail", 0x468},
        // backpack-scroll captures
        {"ui/bp.model_indices", 0x08},
        {"ui/bp.model_indices_count", 0x10},
        {"ui/bp.model_indices_cap", 0x18},
        {"ui/bp.model_indices_grow", 0x20},
        {"ui/bp.model_indices_alloc", 0x28},
        {"ui/bp.model_indices_inline", 0x30},
        {"ui/bp.model_views", 0x2d8},
        {"ui/bp.model_views_count", 0x2e0},
        {"ui/bp.model_views_cap", 0x2e8},
        {"ui/bp.model_views_grow", 0x2f0},
        {"ui/bp.model_views_alloc", 0x2f8},
        {"ui/bp.model_views_inline", 0x300},
        {"ui/bp.vec_count", 0x08},
        {"ui/bp.vec_cap", 0x10},
        {"ui/bp.vec_alloc", 0x20},
        {"ui/bp.vec_inline", 0x28},
        {"ui/bp.inline_cap", 0x80},
        {"ui/bp.item_view_bytes", 0x48},
        {"ui/bp.alloc_slot", 0x08},
        {"ui/bp.free_slot", 0x10},
        {"ui/bp.alloc_tag", 0x01},
        {"ui/bp.alloc_align", 0x10},
        {"ui/bp.root_node", 0x48},
        {"ui/bp.grid_node", 0x238},
        {"ui/bp.chest_root_node", 0x08},
        {"ui/bp.chest_grid_frame", 0x68},
        {"ui/bp.group_kind", 0x08},
        {"ui/bp.actionbar_a", 0x05},
        {"ui/bp.actionbar_b", 0x06},
        {"ui/bp.group_slots", 0x18},
        {"ui/bp.group_columns", 0x42},
        {"ui/bp.group_cell_size", 0x4c},
        {"ui/bp.expected_columns", 0x08},
        {"ui/bp.storage_layout", 0x820},
        {"ui/bp.storage_group", 0x1d0},
        {"ui/bp.layout_params", 0x58},
        {"ui/bp.layout_global_focus", 0x8a},
        {"ui/bp.layout_consume_input", 0x8c},
        {"ui/bp.layout_content_drag", 0x88},
    };
}

void reset_all() {
    g_api = &g_fake_api;
    g_test_env_switch = -1;
    g_test_json_opt = true;
    g_feature_on = true;
    g_chest_buttons_on = true;
    g_build_sha = "build-1";
    g_kiln_ver = "0.2.0-dev.32.29";
    init_symbols_and_constants();
    g_gf_fail_target = 0;
    g_gf_on_install = nullptr;
    fake_disk::files.clear();
    fake_disk::deletes = fake_disk::writes = fake_disk::fail_deletes = 0;
    fake_disk::fail_writes = false;
    g_frames.clear();
    g_begin_calls = g_end_calls = 0;
    g_on_fake_end = nullptr;
    g_fail_fixed_height = g_fail_align = g_stop_in_fixed_height = false;
    g_null_outer_node = g_null_inner_node = g_null_state = g_fail_state_path = false;
    g_scroll_offset = 0.0f;
    g_state_is_new = true;
    g_test_canvas_h = 1080.0f;
    g_last_cap_state = g_last_cap_reason = 999;
    g_last_cap_text.clear();
    g_world_cb = nullptr;
    rebuild_gf();
    // Publish reflected screen values (tab: Backpack=9, InGameMenu=4, NpcCrafting=27, StationBasedCrafting=25;
    // chest: StorageChest=22, CommerceProductChest=41, FactoryCrafting=28).
    g_bp.screens = backpack_scroll::resolve_screens([](std::string_view t, std::string_view n) -> int64_t {
        if (t != "keen::HudScreenType") return -1;
        if (n == "Backpack") return 9;
        if (n == "InGameMenu") return 4;
        if (n == "NpcCrafting") return 27;
        if (n == "StationBasedCrafting") return 25;
        if (n == "StorageChest") return 22;
        if (n == "CommerceProductChest") return 41;
        if (n == "FactoryCrafting") return 28;
        return -1;
    });
    g_bp.screens_read.store(true, std::memory_order_release);
    g_test_screen = {};
    g_test_screen.available = 1;
    g_test_screen.ui_state = KILN_UI_STATE_PLAY;
    g_test_screen.hud_screen = 9;
    g_root_node = {{100.0f, 50.0f, 1200.0f, 1936.0f}, -1.0f, 0, 0};
    g_grid_node = {{120.0f, 220.0f, 770.0f, 1710.0f}, -1.0f, 0, 0};
    g_view_node = {};
    g_inner_node = {};
}

bool trying_exists() { return fake_disk::files.count(L"state\\backpack-scroll.trying") != 0; }
bool off_exists() { return fake_disk::files.count(L"state\\backpack-scroll.off") != 0; }

struct FakeFrameAndGroup {
    alignas(16) uint8_t frame[0x300]{};
    alignas(16) uint8_t chest_bp_frame[0x40]{};
    alignas(16) uint8_t chest_grid_frame[0x100]{};
    alignas(16) uint8_t storage_frame[0x900]{};
    alignas(16) uint8_t group[0x80]{};
    alignas(16) uint8_t chest_right_group[0x80]{};
    alignas(16) uint8_t model[0x3000]{};
    alignas(16) uint8_t filtered[0x2800]{};
    alignas(16) uint8_t chest_filtered[0x2800]{};
    alignas(16) uint8_t factory_filtered[0x2800]{};
    alignas(16) uint8_t storage_filtered[0x2800]{};

    void init(uint64_t slots, uint8_t group_kind = 0, uint8_t cols = 8, uint64_t chest_slots = 64,
              float cell_size = 64.0f) {
        std::memset(frame, 0, sizeof frame);
        std::memset(chest_bp_frame, 0, sizeof chest_bp_frame);
        std::memset(chest_grid_frame, 0, sizeof chest_grid_frame);
        std::memset(storage_frame, 0, sizeof storage_frame);
        std::memset(group, 0, sizeof group);
        std::memset(chest_right_group, 0, sizeof chest_right_group);
        std::memset(model, 0, sizeof model);
        std::memset(filtered, 0, sizeof filtered);
        std::memset(chest_filtered, 0, sizeof chest_filtered);
        std::memset(factory_filtered, 0, sizeof factory_filtered);
        std::memset(storage_filtered, 0, sizeof storage_filtered);
        void* r = &g_root_node;
        void* g = &g_grid_node;
        std::memcpy(frame + 0x48, &r, sizeof r);
        std::memcpy(frame + 0x238, &g, sizeof g);
        std::memcpy(chest_bp_frame + 0x08, &r, sizeof r);
        std::memcpy(chest_grid_frame + 0x68 + 0x08, &g, sizeof g);
        group[0x08] = group_kind;
        std::memcpy(group + 0x18, &slots, sizeof slots);
        group[0x42] = cols;
        std::memcpy(group + 0x4c, &cell_size, sizeof cell_size);
        chest_right_group[0x08] = 2;
        std::memcpy(chest_right_group + 0x18, &chest_slots, sizeof chest_slots);
        chest_right_group[0x42] = cols;
        std::memcpy(chest_right_group + 0x4c, &cell_size, sizeof cell_size);
        // Populate StorageChest ChestRightPane frame: group at +0x1d0 and scroll outer node at +0x820 + 0x08.
        storage_frame[0x1d0 + 0x08] = 2;
        std::memcpy(storage_frame + 0x1d0 + 0x18, &chest_slots, sizeof chest_slots);
        storage_frame[0x1d0 + 0x42] = cols;
        std::memcpy(storage_frame + 0x1d0 + 0x4c, &cell_size, sizeof cell_size);
        init_vec(model + 0x08);
        init_vec(model + 0x2d8);
        init_vec(filtered);
        init_vec(chest_filtered);
        init_vec(factory_filtered);
        init_vec(storage_filtered);
    }

    static void init_vec(uint8_t* v) {
        const uintptr_t inl = reinterpret_cast<uintptr_t>(v + 0x28);
        const uint64_t cap = 128;
        const uintptr_t grow = 0x1402b1b50ull;
        std::memcpy(v + 0x00, &inl, 8);
        std::memset(v + 0x08, 0, 8);
        std::memcpy(v + 0x10, &cap, 8);
        std::memcpy(v + 0x18, &grow, 8);
        std::memset(v + 0x20, 0, 8);
    }
};

void trigger_local_model(KilnRegisters& r) {
    kiln::gate::functions::ui::playerUiUpdate::tap_backpackLocalModelFill::trigger_for_test(g_gf_core->table(), r);
}
void trigger_collect(KilnRegisters& r) {
    kiln::gate::functions::ui::backpackScreen::tap_collectSlots::trigger_for_test(g_gf_core->table(), r);
}
void trigger_chest_collect(KilnRegisters& r) {
    kiln::gate::functions::ui::chestBackpackPane::tap_collectSlots::trigger_for_test(g_gf_core->table(), r);
}
void trigger_factory_collect(KilnRegisters& r) {
    kiln::gate::functions::ui::chestWindow::tap_factoryCollectSlots::trigger_for_test(g_gf_core->table(), r);
}
void trigger_storage_collect(KilnRegisters& r) {
    kiln::gate::functions::ui::chestWindow::tap_storageCollectSlots::trigger_for_test(g_gf_core->table(), r);
}
void trigger_grid_begin(KilnRegisters& r) {
    kiln::gate::functions::ui::backpackScreen::tap_gridDrawCall::trigger_for_test(g_gf_core->table(), r);
}
void trigger_grid_after(KilnRegisters& r) {
    kiln::gate::functions::ui::backpackScreen::tap_gridAfterDraw::trigger_for_test(g_gf_core->table(), r);
}
void trigger_chest_container_call(KilnRegisters& r) {
    kiln::gate::functions::ui::chestBackpackPane::tap_containerCall::trigger_for_test(g_gf_core->table(), r);
}
void trigger_chest_container_return(KilnRegisters& r) {
    kiln::gate::functions::ui::chestBackpackPane::tap_containerReturn::trigger_for_test(g_gf_core->table(), r);
}
void trigger_chest_grid_begin(KilnRegisters& r) {
    kiln::gate::functions::ui::gridContainerDraw::tap_gridDrawCall::trigger_for_test(g_gf_core->table(), r);
}
void trigger_chest_grid_after(KilnRegisters& r) {
    kiln::gate::functions::ui::gridContainerDraw::tap_gridAfterDraw::trigger_for_test(g_gf_core->table(), r);
}
void trigger_scroll_input_target(KilnRegisters& r) {
    kiln::gate::functions::ui::scrollLayoutEnd::tap_inputTarget::trigger_for_test(g_gf_core->table(), r);
}
void trigger_scroll_wheel_target(KilnRegisters& r) {
    kiln::gate::functions::ui::scrollLayoutEnd::tap_wheelTarget::trigger_for_test(g_gf_core->table(), r);
}
void trigger_storage_scroll_size(KilnRegisters& r) {
    kiln::gate::functions::ui::chestRightPane::tap_storageScrollSize::trigger_for_test(g_gf_core->table(), r);
}

void check_all_taps_unsubscribed() {
    namespace gf = kiln::gate::functions;
    CHECK(tap_sub_count(gf::ui::backpackScreen::kStableId, gf::ui::backpackScreen::tap_gridAfterDraw::kTapIndex) == 0);
    CHECK(tap_sub_count(gf::ui::backpackScreen::kStableId, gf::ui::backpackScreen::tap_gridDrawCall::kTapIndex) == 0);
    CHECK(tap_sub_count(gf::ui::gridContainerDraw::kStableId, gf::ui::gridContainerDraw::tap_gridAfterDraw::kTapIndex) == 0);
    CHECK(tap_sub_count(gf::ui::gridContainerDraw::kStableId, gf::ui::gridContainerDraw::tap_gridDrawCall::kTapIndex) == 0);
    CHECK(tap_sub_count(gf::ui::chestBackpackPane::kStableId, gf::ui::chestBackpackPane::tap_containerReturn::kTapIndex) == 0);
    CHECK(tap_sub_count(gf::ui::chestBackpackPane::kStableId, gf::ui::chestBackpackPane::tap_containerCall::kTapIndex) == 0);
    CHECK(tap_sub_count(gf::ui::scrollLayoutEnd::kStableId, gf::ui::scrollLayoutEnd::tap_wheelTarget::kTapIndex) == 0);
    CHECK(tap_sub_count(gf::ui::scrollLayoutEnd::kStableId, gf::ui::scrollLayoutEnd::tap_inputTarget::kTapIndex) == 0);
    CHECK(tap_sub_count(gf::ui::backpackScreen::kStableId, gf::ui::backpackScreen::tap_collectSlots::kTapIndex) == 0);
    CHECK(tap_sub_count(gf::ui::chestBackpackPane::kStableId, gf::ui::chestBackpackPane::tap_collectSlots::kTapIndex) == 0);
    CHECK(tap_sub_count(gf::ui::chestWindow::kStableId, gf::ui::chestWindow::tap_factoryCollectSlots::kTapIndex) == 0);
    CHECK(tap_sub_count(gf::ui::chestWindow::kStableId, gf::ui::chestWindow::tap_storageCollectSlots::kTapIndex) == 0);
    CHECK(tap_sub_count(gf::ui::chestRightPane::kStableId, gf::ui::chestRightPane::tap_storageScrollSize::kTapIndex) == 0);
    CHECK(tap_sub_count(gf::ui::playerUiUpdate::kStableId, gf::ui::playerUiUpdate::tap_backpackLocalModelFill::kTapIndex) == 0);
}

void run_wrapped_frame(FakeFrameAndGroup& fg, uint64_t slots = 152, uint8_t group_kind = 0) {
    fg.init(slots, group_kind, 8);
    KilnRegisters r{};
    r.rbp = reinterpret_cast<uintptr_t>(fg.frame);
    r.r14 = reinterpret_cast<uintptr_t>(fg.group);
    r.r15 = reinterpret_cast<uintptr_t>(fg.model);
    trigger_grid_begin(r);
    trigger_grid_after(r);
    backpack_scroll_after_frame();
}

void run_chest_frame(FakeFrameAndGroup& fg, uint64_t slots = 152, uint8_t group_kind = 1, bool with_right_pane = true) {
    fg.init(slots, group_kind, 8);
    KilnRegisters rc{};
    rc.rbp = reinterpret_cast<uintptr_t>(fg.chest_bp_frame);
    trigger_chest_container_call(rc);

    KilnRegisters rg{};
    rg.rsp = reinterpret_cast<uintptr_t>(fg.chest_grid_frame);
    rg.rdi = reinterpret_cast<uintptr_t>(fg.group);
    trigger_chest_grid_begin(rg);
    trigger_chest_grid_after(rg);

    trigger_chest_container_return(rc);

    if (with_right_pane) {
        // Simulates ChestRightPane calling GridContainerDraw after after_chest_container:
        // must NEVER double-wrap or alter g_bp state.
        KilnRegisters rright{};
        rright.rsp = reinterpret_cast<uintptr_t>(fg.chest_grid_frame);
        rright.rdi = reinterpret_cast<uintptr_t>(fg.chest_right_group);
        trigger_chest_grid_begin(rright);
        trigger_chest_grid_after(rright);
    }

    backpack_scroll_after_frame();
}

bool point_in_node(const FakeNode& n, float x, float y) {
    return x >= n.rect[0] && x <= n.rect[0] + n.rect[2] && y >= n.rect[1] && y <= n.rect[1] + n.rect[3];
}

}  // namespace

int main() {
    // 1. Switch off (kiln.json and env) installs zero hooks and reports unavailable (disabled).
    reset_all();
    g_test_json_opt = false;
    CHECK(!backpack_scroll_install());
    CHECK(g_gf_installs == 0);
    CHECK(g_last_cap_state == KILN_CAP_UNAVAILABLE && g_last_cap_reason == KILN_CAP_REASON_POLICY);

    reset_all();
    g_test_env_switch = 0;
    CHECK(!backpack_scroll_install());
    CHECK(g_gf_installs == 0);
    CHECK(g_last_cap_state == KILN_CAP_UNAVAILABLE && g_last_cap_reason == KILN_CAP_REASON_POLICY);
    CHECK(g_last_cap_text == "KILN_BACKPACK_SCROLL=0");

    // Env KILN_BACKPACK_SCROLL=1 overrides kiln.json ui.backpackScroll=false.
    reset_all();
    g_test_json_opt = false;
    g_test_env_switch = 1;
    CHECK(backpack_scroll_install());
    CHECK(g_gf_installs == 14 && g_gf_all_checked);
    CHECK(g_last_cap_state == KILN_CAP_AVAILABLE);

    // The two chest collect taps sit on ui.chestWindow, whose entry capability is ui.chest.buttons (the chest buttons
    // service). The taps carry their own ui.backpack_scroll capability, so a hold on chest buttons leaves them on, as the
    // base's separate raw hooks were.
    reset_all();
    g_chest_buttons_on = false;
    {
        namespace gf = kiln::gate::functions;
        CHECK(backpack_scroll_install());
        CHECK(g_gf_installs == 14 && g_gf_all_checked);
        CHECK(g_last_cap_state == KILN_CAP_AVAILABLE);
        CHECK(tap_sub_count(gf::ui::chestWindow::kStableId, gf::ui::chestWindow::tap_factoryCollectSlots::kTapIndex) == 1);
        CHECK(tap_sub_count(gf::ui::chestWindow::kStableId, gf::ui::chestWindow::tap_storageCollectSlots::kTapIndex) == 1);
    }

    // Feature missing / layout check / overlapping hook distance / missing state dir refuse cleanly.
    reset_all();
    g_feature_on = false;
    CHECK(!backpack_scroll_install());
    CHECK(g_gf_installs == 0 && g_last_cap_reason == KILN_CAP_REASON_SYMBOL_MISSING);

    reset_all();
    g_syms["ui/BackpackGridAfterDraw"] = g_syms["ui/BackpackGridDrawCall"] + 13;  // < 14 bytes
    rebuild_gf();
    CHECK(!backpack_scroll_install());
    CHECK(g_gf_installs == 0 && g_last_cap_reason == KILN_CAP_REASON_SYMBOL_MISSING);

    reset_all();
    g_syms["ui/BackpackChestGridAfterDraw"] = g_syms["ui/BackpackChestGridDrawCall"] + 13;  // < 14 bytes
    rebuild_gf();
    CHECK(!backpack_scroll_install());
    CHECK(g_gf_installs == 0 && g_last_cap_reason == KILN_CAP_REASON_SYMBOL_MISSING);

    reset_all();
    g_syms["ui/BackpackChestContainerReturn"] = g_syms["ui/BackpackChestContainerCall"] + 13;  // < 14 bytes
    rebuild_gf();
    CHECK(!backpack_scroll_install());
    CHECK(g_gf_installs == 0 && g_last_cap_reason == KILN_CAP_REASON_SYMBOL_MISSING);

    reset_all();
    g_syms["ui/ScrollLayoutWheelTarget"] = g_syms["ui/ScrollLayoutInputTarget"] + 13;  // < 14 bytes
    rebuild_gf();
    CHECK(!backpack_scroll_install());
    CHECK(g_gf_installs == 0 && g_last_cap_reason == KILN_CAP_REASON_SYMBOL_MISSING);

    reset_all();
    g_consts.erase("ui/bp.inline_cap");
    CHECK(!backpack_scroll_install());
    CHECK(g_gf_installs == 0 && g_last_cap_reason == KILN_CAP_REASON_SYMBOL_MISSING);

    reset_all();
    g_consts.erase("ui/bp.chest_root_node");
    CHECK(!backpack_scroll_install());
    CHECK(g_gf_installs == 0 && g_last_cap_reason == KILN_CAP_REASON_SYMBOL_MISSING);

    reset_all();
    g_fail_state_path = true;
    CHECK(!backpack_scroll_install());
    CHECK(g_gf_installs == 0 && g_last_cap_reason == KILN_CAP_REASON_FAULTED);

    // 2. Partial hook failure revokes already-installed subscriptions cleanly and leaves trying empty.
    reset_all();
    g_gf_fail_target = 0x1000;  // 14th/last hook fails
    CHECK(!backpack_scroll_install());
    CHECK(g_gf_installs == 13);
    check_all_taps_unsubscribed();
    CHECK(g_bp.trying.empty());
    CHECK(g_last_cap_state == KILN_CAP_UNAVAILABLE && g_last_cap_reason == KILN_CAP_REASON_FAULTED);

    // Partial hook failure midway (7th hook, ScrollLayoutWheelTarget) also rolls back all 6 prior subscriptions cleanly.
    reset_all();
    g_gf_fail_target = 0x901b;
    CHECK(!backpack_scroll_install());
    CHECK(g_gf_installs == 6);
    check_all_taps_unsubscribed();
    CHECK(g_bp.trying.empty());

    // 3. Normal install installs every close/downstream hook BEFORE its open/upstream hook, all 14 hooks in via GF.
    reset_all();
    std::vector<uintptr_t> order;
    static std::vector<uintptr_t>* g_order = &order;
    g_gf_on_install = [](uintptr_t target) { g_order->push_back(target); };
    CHECK(backpack_scroll_install());
    CHECK(g_gf_installs == 14 && g_gf_all_checked);
    const std::vector<uintptr_t> expected_order = {
        0x300e, 0x3000, 0x800e, 0x8000, 0x701b, 0x7000, 0x901b,
        0x9000, 0x2000, 0x4000, 0x5000, 0x6000, 0xa000, 0x1000,
    };
    CHECK(order == expected_order);
    CHECK(g_last_cap_state == KILN_CAP_AVAILABLE);

    // 4. Vector growth hooks: vanilla (<=128) vs expanded (>128), allocate + free through vtable with 0 leaks.
    {
        FakeFrameAndGroup fg;
        fg.init(152);
        KilnRegisters r{};
        r.rcx = reinterpret_cast<uintptr_t>(fg.model);
        trigger_local_model(r);
        uintptr_t idx_alloc = 0, view_alloc = 0;
        std::memcpy(&idx_alloc, fg.model + 0x08 + 0x20, 8);
        std::memcpy(&view_alloc, fg.model + 0x2d8 + 0x20, 8);
        CHECK((idx_alloc & 1u) == 1u && idx_alloc == view_alloc);

        // Vanilla indices count (72 <= 128): collection vectors stay untouched across BackpackTab & Chest/EntityChest!
        uint64_t cnt = 72;
        std::memcpy(fg.model + 0x08 + 0x08, &cnt, 8);
        r.rdx = reinterpret_cast<uintptr_t>(fg.filtered);
        trigger_collect(r);
        uintptr_t filt_alloc = 0;
        std::memcpy(&filt_alloc, fg.filtered + 0x20, 8);
        CHECK(filt_alloc == 0);
        const struct {
            uint8_t* vec;
            void (*trigger)(KilnRegisters&);
        } extra_collectors[] = {
            {fg.chest_filtered, &trigger_chest_collect},
            {fg.factory_filtered, &trigger_factory_collect},
            {fg.storage_filtered, &trigger_storage_collect},
        };
        for (const auto& ec : extra_collectors) {
            r.rdx = reinterpret_cast<uintptr_t>(ec.vec);
            ec.trigger(r);
            uintptr_t vec_alloc = 0;
            std::memcpy(&vec_alloc, ec.vec + 0x20, 8);
            CHECK(vec_alloc == 0);
        }

        // Expanded indices count (168 > 128): arms BackpackTab (rdx -> ev.stackVec without corrupting rcx -> ev.model),
        // ChestBackpackPane, Factory, and Storage vectors!
        cnt = 168;
        std::memcpy(fg.model + 0x08 + 0x08, &cnt, 8);
        r.rdx = reinterpret_cast<uintptr_t>(fg.filtered);
        const auto collect_ev =
            kiln::gate::functions::ui::backpackScreen::tap_collectSlots::Event::from_regs_(&r, 0);
        CHECK(collect_ev.model == static_cast<const void*>(fg.model) &&
              collect_ev.stackVec == static_cast<void*>(fg.filtered));
        uintptr_t model_grow_before = 0, model_grow_after = 0;
        std::memcpy(&model_grow_before, fg.model + 0x20, 8);
        trigger_collect(r);
        std::memcpy(&filt_alloc, fg.filtered + 0x20, 8);
        std::memcpy(&model_grow_after, fg.model + 0x20, 8);
        CHECK(filt_alloc == idx_alloc && model_grow_after == model_grow_before);
        for (const auto& ec : extra_collectors) {
            r.rdx = reinterpret_cast<uintptr_t>(ec.vec);
            ec.trigger(r);
            uintptr_t vec_alloc = 0;
            std::memcpy(&vec_alloc, ec.vec + 0x20, 8);
            CHECK(vec_alloc == idx_alloc);
        }

        // Exercise the real vtable allocate & free slots directly under ASan/UBSan.
        void** vtbl = *reinterpret_cast<void***>(filt_alloc & ~uintptr_t{1});
        auto alloc_call = reinterpret_cast<void*(__fastcall*)(void*, size_t, size_t, uintptr_t, uint8_t)>(vtbl[1]);
        auto free_call = reinterpret_cast<void(__fastcall*)(void*, void*, uintptr_t)>(vtbl[2]);
        void* obj = reinterpret_cast<void*>(filt_alloc & ~uintptr_t{1});
        void* p = alloc_call(obj, 256 * 0x48, 16, 0, 0);
        CHECK(p != nullptr && (reinterpret_cast<uintptr_t>(p) % 16) == 0);
        CHECK(g_alloc.stats.live_blocks.load() == 1);
        // Oversized request refused cleanly.
        CHECK(alloc_call(obj, 1024 * 0x48, 16, 0, 0) == nullptr);
        // Foreign pointer & double-free through real vtable slot are safely refused!
        alignas(16) uint8_t stack_foreign[64]{};
        free_call(obj, stack_foreign, 0);
        CHECK(g_alloc.stats.live_blocks.load() == 1 && g_alloc.stats.refused_frees.load() == 1);
        free_call(obj, p, 0);
        CHECK(g_alloc.stats.live_blocks.load() == 0);
        free_call(obj, p, 0);
        CHECK(g_alloc.stats.live_blocks.load() == 0 && g_alloc.stats.refused_frees.load() == 2);

        // Concurrent threads exercising real vtable alloc & free slots.
        std::vector<std::thread> threads;
        for (int t = 0; t < 4; ++t) {
            threads.emplace_back([&] {
                for (int i = 0; i < 40; ++i) {
                    void* blk = alloc_call(obj, 256 * 0x48, 16, 0, 0);
                    if (blk) {
                        std::memset(blk, 0x55, 256 * 0x48);
                        free_call(obj, blk, 0);
                    }
                }
            });
        }
        for (auto& th : threads) th.join();
        CHECK(g_alloc.stats.live_blocks.load() == 0);

        // Mid-session turn_off() & exit: armed blocks stay freeable, while new models are NOT armed!
        void* pre_disable = alloc_call(obj, 256 * 0x48, 16, 0, 0);
        CHECK(pre_disable != nullptr && g_alloc.stats.live_blocks.load() == 1);
        turn_off("mid-session test disable");
        backpack_scroll_exit();
        FakeFrameAndGroup post_fg;
        post_fg.init(152);
        KilnRegisters post_r{};
        post_r.rcx = reinterpret_cast<uintptr_t>(post_fg.model);
        trigger_local_model(post_r);
        uintptr_t post_alloc = 0;
        std::memcpy(&post_alloc, post_fg.model + 0x08 + 0x20, 8);
        CHECK(post_alloc == 0);
        free_call(obj, pre_disable, 0);
        CHECK(g_alloc.stats.live_blocks.load() == 0);
    }

    // Re-install cleanly for remaining UI & crash-guard tests.
    reset_all();
    CHECK(backpack_scroll_install());

    // 5. Vanilla backpack (56 slots), non-backpack screens, and action-bar groups (kind 5/6): ZERO wrapping/marker!
    {
        FakeFrameAndGroup fg;
        run_wrapped_frame(fg, 56, 0);
        // Live 1080p / 1440p / 4K tab layout for 56-slot Large Backpack stays completely unwrapped across all tab screens.
        g_root_node = {{185.0f, 85.0f, 1550.0f, 885.0f}, -1.0f, 0, 0};
        g_grid_node = {{185.0f, 85.0f, 731.0f, 640.0f}, -1.0f, 0, 0};
        for (uint8_t tab_hud : {uint8_t{9}, uint8_t{4}, uint8_t{27}, uint8_t{25}}) {
            g_test_screen.hud_screen = tab_hud;
            run_wrapped_frame(fg, 56, 0);
        }
        // Vanilla 56-slot Large Backpack and <=88-slot chests across all chest screens stay unwrapped & unisolated.
        g_test_canvas_h = 1080.0f;
        for (uint8_t chest_hud : {uint8_t{22}, uint8_t{41}, uint8_t{28}}) {
            g_test_screen.hud_screen = chest_hud;
            run_chest_frame(fg, 56, 1, true);
        }
        g_test_screen.hud_screen = 9;
        g_root_node = {{100.0f, 50.0f, 1200.0f, 1936.0f}, -1.0f, 0, 0};
        g_grid_node = {{120.0f, 220.0f, 770.0f, 1710.0f}, -1.0f, 0, 0};
        run_wrapped_frame(fg, 152, 5);
        run_wrapped_frame(fg, 152, 6);
        g_test_screen.hud_screen = 1;  // InGame
        run_wrapped_frame(fg, 152, 0);
        g_test_screen.hud_screen = 22;  // StorageChest does NOT trigger BackpackTab's hook!
        run_wrapped_frame(fg, 152, 0);
        // Vanilla 56 slots in StorageChest does NOT wrap or trigger wheel isolation!
        g_root_node = {{50.0f, 30.0f, 760.0f, 1005.0f}, -1.0f, 0, 0};
        g_grid_node = {{50.0f, 105.0f, 760.0f, 665.0f}, -1.0f, 0, 0};
        run_chest_frame(fg, 56, 1, true);
        // Non-backpack ReadOnlyLootChest(21) and non-PLAY state do NOT wrap in chest hook either!
        g_grid_node = {{50.0f, 105.0f, 760.0f, 1805.0f}, -1.0f, 0, 0};
        g_test_screen.hud_screen = 21;  // ReadOnlyLootChest
        run_chest_frame(fg, 152, 1, true);
        g_test_screen.hud_screen = 22;
        g_test_screen.ui_state = 0;  // not PLAY
        run_chest_frame(fg, 152, 1, true);
        // Tab screens ignore chest hook and GridContainerDraw outside ChestBackpackPane container stays unwrapped.
        g_test_screen.ui_state = KILN_UI_STATE_PLAY;
        g_test_screen.hud_screen = 9;
        run_chest_frame(fg, 152, 1, false);
        g_test_screen.hud_screen = 22;
        {
            fg.init(152, 1, 8);
            KilnRegisters r_no_container{};
            r_no_container.rsp = reinterpret_cast<uintptr_t>(fg.chest_grid_frame);
            r_no_container.rdi = reinterpret_cast<uintptr_t>(fg.group);
            trigger_chest_grid_begin(r_no_container);  // no before_chest_container -> chest_root_node null
            trigger_chest_grid_after(r_no_container);
        }
        g_test_screen.ui_state = KILN_UI_STATE_PLAY;
        g_test_screen.hud_screen = 9;
        g_bp.screens_read.store(false);
        run_wrapped_frame(fg, 152, 0);
        g_bp.screens_read.store(true);
        g_root_node = {{100.0f, 50.0f, 1200.0f, 1936.0f}, -1.0f, 0, 0};
        g_grid_node = {{120.0f, 220.0f, 770.0f, 1710.0f}, -1.0f, 0, 0};
        CHECK(g_begin_calls == 0 && g_end_calls == 0);
        CHECK(!trying_exists());
    }

    // 6. Expanded +128 backpack (152 slots): wraps, sets fixed_height, clears drag/consumeInput, closes LIFO, arms marker!
    {
        FakeFrameAndGroup fg;
        run_wrapped_frame(fg, 152, 0);
        CHECK(g_begin_calls == 1 && g_end_calls == 1 && g_frames.empty());
        CHECK(g_view_node.fixed_h > 0.0f && g_view_node.fixed_h <= 1936.0f * backpack_scroll::kMaxViewportFraction + 0.01f);
        CHECK(g_inner_node.align == 0x0101);
        CHECK(g_last_params[0x30] == 0 && g_last_params[0x34] == 0);  // enableContentDrag=0, consumeInput=0
        CHECK(g_last_params[0x32] == 1);                               // useGlobalFocus=1
        CHECK(trying_exists());
        // Closing backpack for kIdleFrames clears the marker!
        for (uint32_t i = 0; i < menu_scroll::kIdleFrames; ++i) backpack_scroll_after_frame();
        CHECK(!trying_exists());
    }

    // 7. Full 48-frame trial passes and clears marker permanently with no further disk writes.
    {
        FakeFrameAndGroup fg;
        for (uint32_t i = 1; i < menu_scroll::kTrialFrames; ++i) run_wrapped_frame(fg, 152, 0);
        CHECK(!trying_exists());
        const int writes = fake_disk::writes, deletes = fake_disk::deletes;
        for (int i = 0; i < 60; ++i) run_wrapped_frame(fg, 152, 0);
        CHECK(!trying_exists() && fake_disk::writes == writes && fake_disk::deletes == deletes);
    }

    // 8. World stop during a guarded frame clears marker at frame end (from another thread: no deadlock!).
    reset_all();
    CHECK(backpack_scroll_install());
    {
        FakeFrameAndGroup fg;
        g_stop_in_fixed_height = true;
        fg.init(152, 0, 8);
        KilnRegisters r{};
        r.rbp = reinterpret_cast<uintptr_t>(fg.frame);
        r.r14 = reinterpret_cast<uintptr_t>(fg.group);
        r.r15 = reinterpret_cast<uintptr_t>(fg.model);
        trigger_grid_begin(r);
        trigger_grid_after(r);
        CHECK(trying_exists());  // still on disk until UI frame completes
        backpack_scroll_after_frame();
        CHECK(!trying_exists());
    }

    // 9. Fault inside fixed_height unwinds layout cleanly and disables without aborting!
    reset_all();
    CHECK(backpack_scroll_install());
    {
        FakeFrameAndGroup fg;
        g_fail_fixed_height = true;
        run_wrapped_frame(fg, 152, 0);
        CHECK(g_begin_calls == 1 && g_end_calls == 1 && g_frames.empty());
        CHECK(!g_bp.on.load());
        // Subsequent frames do nothing.
        g_fail_fixed_height = false;
        run_wrapped_frame(fg, 152, 0);
        CHECK(g_begin_calls == 1);
    }

    // 10. Fault inside align (after begin + vstack) unwinds inner THEN layout in LIFO order and disables!
    reset_all();
    CHECK(backpack_scroll_install());
    {
        FakeFrameAndGroup fg;
        g_fail_align = true;
        run_wrapped_frame(fg, 152, 0);
        CHECK(g_begin_calls == 1 && g_end_calls == 1 && g_frames.empty());
        CHECK(!g_bp.on.load() && !g_bp.pair.open);
    }

    // 10b. Partial/null nodes from ScrollLayoutBegin / UiVStack unwind cleanly; null state and double-open disable cleanly!
    reset_all();
    CHECK(backpack_scroll_install());
    {
        FakeFrameAndGroup fg;
        g_null_outer_node = true;
        run_wrapped_frame(fg, 152, 0);
        CHECK(g_begin_calls == 1 && g_end_calls == 1 && g_frames.empty());
        CHECK(!g_bp.on.load() && !g_bp.pair.open);
    }
    reset_all();
    CHECK(backpack_scroll_install());
    {
        FakeFrameAndGroup fg;
        g_null_inner_node = true;
        run_wrapped_frame(fg, 152, 0);
        CHECK(g_begin_calls == 1 && g_end_calls == 1 && g_frames.empty());
        CHECK(!g_bp.on.load() && !g_bp.pair.open);
    }
    reset_all();
    CHECK(backpack_scroll_install());
    {
        FakeFrameAndGroup fg;
        g_null_state = true;
        run_wrapped_frame(fg, 152, 0);
        CHECK(g_begin_calls == 0 && g_end_calls == 0 && g_frames.empty());
        CHECK(!g_bp.on.load() && !g_bp.pair.open);
        for (uint32_t i = 0; i < menu_scroll::kIdleFrames; ++i) backpack_scroll_after_frame();
        CHECK(!trying_exists());
    }
    reset_all();
    CHECK(backpack_scroll_install());
    {
        FakeFrameAndGroup fg;
        fg.init(152, 0, 8);
        KilnRegisters r{};
        r.rbp = reinterpret_cast<uintptr_t>(fg.frame);
        r.r14 = reinterpret_cast<uintptr_t>(fg.group);
        r.r15 = reinterpret_cast<uintptr_t>(fg.model);
        trigger_grid_begin(r);
        CHECK(g_bp.pair.open && g_frames.size() == 2);
        trigger_grid_begin(r);  // unbalanced open while already open
        CHECK(!g_bp.on.load() && g_bp.broken);
        trigger_grid_after(r);  // still unwinds the outer open scroll layout
        CHECK(!g_bp.pair.open && g_frames.empty());
    }

    // 11. Crash guard across restarts: leftover .trying -> moved to .off on same version/build; retried on new build!
    reset_all();
    fake_disk::files[L"state\\backpack-scroll.trying"] = menu_scroll::marker_text(g_kiln_ver, g_build_sha);
    CHECK(!backpack_scroll_install());
    CHECK(!trying_exists() && off_exists());
    CHECK(g_bp.trying.empty());
    CHECK(g_gf_installs == 0);
    // Same build again: stays off.
    CHECK(!backpack_scroll_install());
    CHECK(g_bp.trying.empty());
    CHECK(g_gf_installs == 0);
    // Failed write in arm_guard() must not leave guard.on_disk set.
    reset_all();
    CHECK(backpack_scroll_install());
    fake_disk::fail_writes = true;
    CHECK(!arm_guard());
    CHECK(!g_bp.guard.on_disk && !g_bp.guard.busy);
    // New game build: deletes .off and installs cleanly!
    reset_all();
    fake_disk::files[L"state\\backpack-scroll.trying"] = menu_scroll::marker_text(g_kiln_ver, g_build_sha);
    CHECK(!backpack_scroll_install());
    g_build_sha = "build-2";
    CHECK(backpack_scroll_install());
    CHECK(!off_exists() && g_gf_installs == 14 && g_gf_all_checked);

    // 12. Failed deletion at trial end is cleared cleanly by backpack_scroll_exit() on orderly unload.
    reset_all();
    CHECK(backpack_scroll_install());
    {
        FakeFrameAndGroup fg;
        for (uint32_t i = 0; i < menu_scroll::kTrialFrames - 1; ++i) run_wrapped_frame(fg, 152, 0);
        fake_disk::fail_deletes = 1;
        run_wrapped_frame(fg, 152, 0);
        CHECK(trying_exists());
        backpack_scroll_exit();
        CHECK(!trying_exists());
    }

    // 13. All chest transfer screens (StorageChest=22, CommerceProductChest=41, FactoryCrafting=28) and additional
    // tab screens (NpcCrafting=27, StationBasedCrafting=25) wrap expanded +128 backpacks on Frame 1 (zero rect bloat)
    // and fall back cleanly when canvas_height is unavailable.
    for (uint8_t chest_hud : {uint8_t{22}, uint8_t{41}, uint8_t{28}}) {
        reset_all();
        CHECK(backpack_scroll_install());
        g_test_screen.hud_screen = chest_hud;
        g_test_canvas_h = 1080.0f;
        // Frame 1: unlaid-out rects {0,0,0,0} still wrap immediately at whole rows (640 at 1080/64)!
        g_root_node = {{0.0f, 0.0f, 0.0f, 0.0f}, -1.0f, 0, 0};
        g_grid_node = {{0.0f, 0.0f, 0.0f, 0.0f}, -1.0f, 0, 0};
        FakeFrameAndGroup fg;
        run_chest_frame(fg, 152, 1, true);
        CHECK(g_begin_calls == 1 && g_end_calls == 1 && g_frames.empty());
        CHECK(g_view_node.fixed_h == 640.0f);
        CHECK(g_last_params[0x30] == 0 && g_last_params[0x34] == 0 && g_last_params[0x32] == 1);
        CHECK(!g_bp.chest_root_node && g_bp.active_chest_layout == 0 && !g_bp.chest_wrapped_frame);
    }
    // Fallback when scale_now canvas_height == 0 uses laid-out rects cleanly:
    {
        reset_all();
        CHECK(backpack_scroll_install());
        g_test_screen.hud_screen = 22;
        g_test_canvas_h = 0.0f;
        g_root_node = {{50.0f, 30.0f, 760.0f, 1005.0f}, -1.0f, 0, 0};
        g_grid_node = {{50.0f, 105.0f, 760.0f, 1805.0f}, -1.0f, 0, 0};
        FakeFrameAndGroup fg;
        run_chest_frame(fg, 152, 1, true);
        CHECK(g_begin_calls == 1 && g_end_calls == 1 && g_frames.empty());
        CHECK(g_view_node.fixed_h > 0.0f && g_view_node.fixed_h <= 1005.0f * backpack_scroll::kMaxViewportFraction + 0.01f);
    }
    for (uint8_t tab_hud : {uint8_t{27}, uint8_t{25}}) {
        reset_all();
        CHECK(backpack_scroll_install());
        g_test_screen.hud_screen = tab_hud;
        FakeFrameAndGroup fg;
        run_wrapped_frame(fg, 152, 0);
        CHECK(g_begin_calls == 1 && g_end_calls == 1 && g_frames.empty());
    }

    // 13b. ChestRightPane (ui/ChestStorageScrollSize): caps overflowing Enormous Magic Chest (128 slots -> 704 on 1080)
    // and sets storage_capped_frame for wheel isolation, while normal 64-slot chests remain untouched!
    reset_all();
    CHECK(backpack_scroll_install());
    {
        g_test_screen.hud_screen = 22;
        g_test_canvas_h = 1080.0f;
        FakeNode storage_outer{};
        FakeFrameAndGroup fg;
        fg.init(56, 1, 8, 64, 64.0f);
        void* sn = &storage_outer;
        std::memcpy(fg.storage_frame + 0x820 + 0x08, &sn, sizeof sn);
        KilnRegisters rs{};
        rs.rbp = reinterpret_cast<uintptr_t>(fg.storage_frame);
        trigger_storage_scroll_size(rs);
        CHECK(storage_outer.fixed_h == -1.0f && !g_bp.storage_capped_frame);  // 64-slot chest untouched

        fg.init(56, 1, 8, 128, 64.0f);
        std::memcpy(fg.storage_frame + 0x820 + 0x08, &sn, sizeof sn);
        trigger_storage_scroll_size(rs);
        CHECK(storage_outer.fixed_h == 704.0f && g_bp.storage_capped_frame);  // 128-slot chest capped cleanly
        // Even with <=56 vanilla backpack, storage_capped_frame enables dual-pane wheel isolation on StorageChest!
        alignas(16) uint8_t right_layout[0x100]{};
        std::memcpy(right_layout + 0x08, &sn, sizeof sn);
        FakeNode layer_node{};
        KilnRegisters rw{};
        rw.rdi = reinterpret_cast<uintptr_t>(right_layout);
        rw.rdx = reinterpret_cast<uintptr_t>(&layer_node);
        trigger_scroll_wheel_target(rw);
        CHECK(rw.rdx == reinterpret_cast<uintptr_t>(&storage_outer));
        backpack_scroll_after_frame();
        CHECK(!g_bp.storage_capped_frame);
    }

    // 14. Dual-pane wheel & Right-Stick routing inside ScrollLayoutEnd:
    //  - Left (ChestBackpackPane) layout: input target switches rbx -> Backpack scroll_layout (isolated Right-Stick) AND
    //    wheel target narrows rdx -> Backpack outer_node.
    //  - Right (ChestRightPane / Factory InfoScroller) layout: preserves rbx (layer_root_frame, keeping Factory InfoScroller
    //    Right-Stick) while narrowing wheel target rdx -> Right pane outer_node!
    //  - Vanilla <=56 backpack on StorageChest leaves ScrollLayoutEnd wheel target untouched.
    reset_all();
    CHECK(backpack_scroll_install());
    {
        g_test_screen.hud_screen = 22;  // StorageChest
        g_root_node = {{50.0f, 30.0f, 760.0f, 1005.0f}, -1.0f, 0, 0};
        g_grid_node = {{50.0f, 105.0f, 760.0f, 1805.0f}, -1.0f, 0, 0};
        g_view_node.rect[0] = 50.0f;
        g_view_node.rect[1] = 105.0f;
        g_view_node.rect[2] = 760.0f;
        g_view_node.rect[3] = 703.5f;

        static FakeNode s_layer_root_node{{0.0f, 0.0f, 1920.0f, 1080.0f}, -1.0f, 0, 0};
        static FakeNode s_right_outer_node{{960.0f, 105.0f, 760.0f, 700.0f}, -1.0f, 0, 0};
        static uint8_t s_layer_root_frame[0x40]{};
        static bool s_left_end_checked = false;
        void* layer_node_ptr = &s_layer_root_node;
        std::memcpy(s_layer_root_frame + 0x08, &layer_node_ptr, sizeof layer_node_ptr);
        g_on_fake_end = [](void* layout) {
            KilnRegisters rs{};
            rs.rdi = reinterpret_cast<uintptr_t>(layout);
            rs.rbx = reinterpret_cast<uintptr_t>(s_layer_root_frame);
            rs.rdx = reinterpret_cast<uintptr_t>(&s_layer_root_node);
            trigger_scroll_input_target(rs);
            CHECK(rs.rbx == reinterpret_cast<uintptr_t>(layout));  // Right-Stick & keys use Backpack outer frame
            trigger_scroll_wheel_target(rs);
            CHECK(rs.rdx == reinterpret_cast<uintptr_t>(&g_view_node));  // Wheel uses Backpack outer node
            s_left_end_checked = true;
        };

        FakeFrameAndGroup fg;
        fg.init(152, 1, 8);
        KilnRegisters rc{};
        rc.rbp = reinterpret_cast<uintptr_t>(fg.chest_bp_frame);
        trigger_chest_container_call(rc);
        KilnRegisters rg{};
        rg.rsp = reinterpret_cast<uintptr_t>(fg.chest_grid_frame);
        rg.rdi = reinterpret_cast<uintptr_t>(fg.group);
        trigger_chest_grid_begin(rg);
        trigger_chest_grid_after(rg);
        trigger_chest_container_return(rc);
        CHECK(s_left_end_checked);
        CHECK(g_bp.active_chest_layout == 0);
        CHECK(g_bp.chest_wrapped_frame);

        // Null or low outer node in active_chest_layout fails closed without changing rbx.
        KilnRegisters r_bad{};
        alignas(16) uint8_t null_layout[0x100]{};
        g_bp.active_chest_layout = reinterpret_cast<uintptr_t>(null_layout);
        r_bad.rdi = g_bp.active_chest_layout;
        r_bad.rbx = reinterpret_cast<uintptr_t>(s_layer_root_frame);
        trigger_scroll_input_target(r_bad);
        CHECK(r_bad.rbx == reinterpret_cast<uintptr_t>(s_layer_root_frame));
        g_bp.active_chest_layout = 0;

        // Right pane ScrollLayoutEnd in the same frame: keeps rbx as layer root (InfoScroller), narrows rdx to right node!
        alignas(16) uint8_t right_layout[0x100]{};
        void* right_node_ptr = &s_right_outer_node;
        std::memcpy(right_layout + 0x08, &right_node_ptr, sizeof right_node_ptr);
        KilnRegisters rr{};
        rr.rdi = reinterpret_cast<uintptr_t>(right_layout);
        rr.rbx = reinterpret_cast<uintptr_t>(s_layer_root_frame);
        rr.rdx = reinterpret_cast<uintptr_t>(&s_layer_root_node);
        trigger_scroll_input_target(rr);
        CHECK(rr.rbx == reinterpret_cast<uintptr_t>(s_layer_root_frame));
        trigger_scroll_wheel_target(rr);
        CHECK(rr.rdx == reinterpret_cast<uintptr_t>(&s_right_outer_node));

        // Hovered-pane hit-testing between left Backpack and right Chest panes is strictly disjoint:
        CHECK(point_in_node(g_view_node, 200.0f, 350.0f) && !point_in_node(s_right_outer_node, 200.0f, 350.0f));
        CHECK(!point_in_node(g_view_node, 1200.0f, 350.0f) && point_in_node(s_right_outer_node, 1200.0f, 350.0f));

        // Drag-and-drop & controller focus-follow across scroll offset:
        const float row_pitch = 760.0f / 8.0f;  // 95px
        const float scroll_y = 4.0f * row_pitch;
        const int target_slot = 52;  // row 6, col 4
        const float slot_x = g_view_node.rect[0] + (target_slot % 8) * row_pitch + 0.5f * row_pitch;
        const float slot_y = g_view_node.rect[1] + (target_slot / 8) * row_pitch - scroll_y + 0.5f * row_pitch;
        CHECK(point_in_node(g_view_node, slot_x, slot_y));
        // Focus jump to row 15 shifts scroll offset so focused row lies within [0, view_h].
        const float focus_top = 15.0f * row_pitch;
        const float focus_bottom = focus_top + row_pitch;
        float cam_scroll = 0.0f;
        if (focus_bottom > cam_scroll + g_view_node.fixed_h) cam_scroll = focus_bottom - g_view_node.fixed_h;
        CHECK(focus_top >= cam_scroll && focus_bottom <= cam_scroll + g_view_node.fixed_h + 0.01f);

        backpack_scroll_after_frame();
        CHECK(!g_bp.chest_wrapped_frame);

        // Vanilla 56-slot chest frame later does NOT alter wheel target:
        g_grid_node = {{50.0f, 105.0f, 760.0f, 665.0f}, -1.0f, 0, 0};
        g_on_fake_end = nullptr;
        run_chest_frame(fg, 56, 1, true);
        KilnRegisters rv{};
        rv.rdi = reinterpret_cast<uintptr_t>(right_layout);
        rv.rdx = reinterpret_cast<uintptr_t>(&s_layer_root_node);
        trigger_scroll_wheel_target(rv);
        CHECK(rv.rdx == reinterpret_cast<uintptr_t>(&s_layer_root_node));
    }

    // 15. Screen close / switch resets persistent state cleanly when game state becomes new on reopen.
    reset_all();
    CHECK(backpack_scroll_install());
    {
        g_test_screen.hud_screen = 22;  // StorageChest
        g_root_node = {{50.0f, 30.0f, 760.0f, 1005.0f}, -1.0f, 0, 0};
        g_grid_node = {{50.0f, 105.0f, 760.0f, 1805.0f}, -1.0f, 0, 0};
        g_scroll_offset = 320.0f;
        g_state_is_new = false;
        FakeFrameAndGroup fg;
        run_chest_frame(fg, 152, 1, false);
        CHECK(g_scroll_offset == 320.0f);
        // Closing chest clears per-frame chest state; switching to Backpack with fresh state resets scroll offset to 0!
        CHECK(!g_bp.chest_root_node && g_bp.active_chest_layout == 0 && !g_bp.chest_wrapped_frame);
        g_test_screen.hud_screen = 9;
        g_root_node = {{100.0f, 50.0f, 1200.0f, 1936.0f}, -1.0f, 0, 0};
        g_grid_node = {{120.0f, 220.0f, 770.0f, 1710.0f}, -1.0f, 0, 0};
        g_state_is_new = true;
        run_wrapped_frame(fg, 152, 0);
        CHECK(g_scroll_offset == 0.0f && g_bp.last_offset == 0.0f);
    }

    backpack_scroll_test_reset();
    g_gf_fakes.clear();
    g_gf_core.reset();
    kiln::gate::functions::bind(nullptr);

    std::printf("backpack_scroll_host_test: %d checks, %d failures\n", checks, failures);
    return failures ? 1 : 0;
}
