// SPDX-License-Identifier: MIT
// gate: binder localRender (kiln.ui's own drawing and the game client's window, UI, render and upscaler memory it
// hooks or reads: the client-owned kind localRender, schema/registry/localRender.json (outlines, the overlay, Kiln's
// menu lines, backpack scrolling; nothing of it reaches another player); DESIGN 8.1 G15)
// kiln.ui: native Backpack grid scrolling and >128 slot vector growth (kiln#206, contributed by sdfox945;
// backpack_scroll.h has the portable logic, docs/kiln/ui.md and docs/re/game-ui.md the details).
// Feature ui.backpack_scroll (sigdb/symbols/client.d/backpack-scroll.json).
//
// Four mid-function hooks on the UI thread:
//  - ui/BackpackLocalModelFill: before player_ui fills the local player's fresh inventory model, equips its two
//    128-item inline vectors (generic slot indices and item views) with Kiln's bounded tagged allocator so the game's
//    own resize and frame-teardown paths can grow and free them past 128 items. Vanilla inventories (<=128) stay inline
//    and never allocate.
//  - ui/BackpackCollectSlots: before the Backpack tab filters the model's indices into its 128-item stack vector,
//    equips that stack vector with the same bounded allocator only when the model holds >128 generic indices.
//  - ui/BackpackGridDrawCall / ui/BackpackGridAfterDraw: bracket the single grid-draw call inside the Backpack builder
//    (action bars draw separately afterwards). When the slot grid exceeds the available height (leaving room for both
//    action bars), Kiln wraps it in the game's own scroll view with a fixed viewport height, native scrollbar styling,
//    global focus-follow (controller/keyboard) and wheel/thumb scrolling, with content-drag and consumeInput off so
//    native slot drag-and-drop stays with the game. Vanilla backpacks and action-bar groups are left untouched.
//
// Modular switch: on by default when ui.backpack_scroll resolves; kiln.json "ui": {"backpackScroll": false} or
// KILN_BACKPACK_SCROLL=0 turns it off (KILN_BACKPACK_SCROLL=0/1 wins over kiln.json).
// Crash guard: kiln/state/backpack-scroll.trying / .off / .gave-up (same trial/idle/world-stop/exit contract as
// menu_scroll.cpp).
#include <windows.h>
#include <malloc.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <type_traits>
#include <utility>

#include "backpack_scroll.h"
#include "chat_setting.h"
#include "kiln_game_enum.hpp"
#include "kiln_hook.hpp"
#include "services/kiln_caps.h"
#include "ui.h"

namespace kui {
namespace {

using ScrollBeginFn = void(__fastcall*)(void* layout, uint8_t kind, void* state, void* r9, void* params);
using ScrollEndFn = void(__fastcall*)(void* layout);
using ScrollSpeedFn = float(__fastcall*)(void* layout);
using ScrollSetSpeedFn = void(__fastcall*)(void* layout, float speed);
using ParamsInitFn = void*(__fastcall*)(void* params);
using BarInitFn = void*(__fastcall*)(void* bar);
using FrameStateFn = void*(__fastcall*)(void* node, uint64_t hash, uint32_t size, void* ctor, uint32_t flag);
using StateIsNewFn = bool(__fastcall*)(void* state);
using VStackFn = void*(__fastcall*)(void* builder, float spacing);
using FrameEndFn = void(__fastcall*)(void* builder);
using NodeAlignFn = void(__fastcall*)(void* node, const uint16_t* align);
using NodeSizeFn = void(__fastcall*)(void* node, uint64_t size);
using NodeRectFn = const float*(__fastcall*)(void* node);
using NodeFixedHeightFn = void(__fastcall*)(void* node, float height);

// Storage the game's scroll calls fill (UI thread only; one Backpack grid at a time), checked to fit at install.
constexpr size_t kLayoutRoom = 0x800;   // kiln-game-value: sigdb ui/scroll.layout_tail (checked to fit at install)
constexpr size_t kParamsRoom = 0x200;   // kiln-game-value: sigdb ui/params.tail (checked to fit at install)
constexpr size_t kBarRoom = 0x100;      // kiln-game-value: sigdb ui/list.bar_copy_tail (checked to fit at install)
constexpr size_t kBuilderRoom = 0x80;   // kiln-game-value: sigdb ui/frame.tail (checked to fit at install)

// Top-left ({Start=1, Start=1}) node alignment for the scroll view's inner vertical stack.
constexpr uint16_t kInnerAlign = 0x0101;  // kiln-game-value: kept: UI node alignment {Start=1, Start=1} for scroll VStack (kiln#206, verified on client 27093864)
constexpr uintptr_t kMinUserAddr = 0x10000;  // kiln-game-value: not a game value: Win64 null-guard page floor (same as ui.cpp rd())

// Process-lifetime trivially-destructible allocator runtime: remains valid across mid-session turn-off, world switches,
// and process-exit static teardown so any armed vector still grows (bounded) and frees cleanly.
struct AllocatorRuntime {
    void* table[backpack_scroll::kAllocTableSlots]{};
    struct alignas(16) Obj {
        void** table;
    } obj{table};
    std::atomic<size_t> max_bytes{0};
    std::atomic<size_t> min_align{0};
    backpack_scroll::AllocatorStats stats{};
} g_alloc;
static_assert(std::is_trivially_destructible_v<AllocatorRuntime>);

struct BackpackState {
    ScrollBeginFn begin = nullptr;
    ScrollEndFn end = nullptr;
    ScrollSpeedFn speed = nullptr;
    ScrollSetSpeedFn set_speed = nullptr;
    ParamsInitFn params_init = nullptr;
    BarInitFn bar_init = nullptr;
    uintptr_t ui_app = 0;
    int64_t ui_config = 0;
    FrameStateFn state_fn = nullptr;
    void* state_nop = nullptr;
    StateIsNewFn state_new = nullptr;
    VStackFn vstack = nullptr;
    FrameEndFn frame_end = nullptr;
    NodeAlignFn align = nullptr;
    NodeSizeFn size = nullptr;
    NodeRectFn rect = nullptr;
    NodeFixedHeightFn fixed_height = nullptr;

    menu_scroll::ParamsLayout params_layout{};
    menu_scroll::FrameLayout frame{};
    backpack_scroll::Layout layout{};
    backpack_scroll::BackpackScreens screens{};
    std::atomic<bool> screens_read{false};

    kiln::MidHook2 open_hook, close_hook, model_hook, collect_hook;
    std::atomic<bool> on{false};
    bool broken = false;
    menu_scroll::Pair pair{};
    menu_scroll::Nest nest{};

    // Tagged allocator pointer handed to fresh vectors (points into trivially-destructible g_alloc).
    uintptr_t tagged_allocator = 0;

    // Scroll layout scratch storage (UI thread only).
    alignas(16) uint8_t scroll_layout[kLayoutRoom]{};
    alignas(16) uint8_t scroll_params[kParamsRoom]{};
    alignas(16) uint8_t scroll_inner[kBuilderRoom]{};
    alignas(16) uint8_t scroll_bar[kBarRoom]{};
    float* state = nullptr;
    float last_offset = 0.0f;
    unsigned offset_lines = 0;
    bool begin_logged = false;
    bool inventory_logged = false;

    // Crash guard (UI thread, world-destroying thread and exit call share under guard_mu).
    std::mutex guard_mu;
    menu_scroll::Guard guard{};
    std::atomic<bool> clear_marker{false};
    uint32_t clear_retry = 0;
    std::wstring trying, off, gave_up;
    std::string trying_u8, off_u8;
} g_bp;

// ---- bounded allocator vtable (process lifetime, same tagged interface as worldtables/preview.cpp) ----
void* __fastcall alloc_fn(void*, size_t bytes, size_t alignment, uintptr_t, uint8_t) {
    return backpack_scroll::bounded_alloc(bytes, alignment, g_alloc.max_bytes.load(std::memory_order_acquire),
                                          g_alloc.min_align.load(std::memory_order_acquire), &g_alloc.stats,
                                          [](size_t n, size_t a) { return _aligned_malloc(n, a); });
}
void __fastcall free_fn(void*, void* data, uintptr_t) {
    backpack_scroll::bounded_free(data, &g_alloc.stats, [](void* p) { _aligned_free(p); });
}
void* __fastcall none_fn(void*) { return nullptr; }

// ---- helpers ----
std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(static_cast<size_t>(n), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), w.data(), n);
    return w;
}

menu_scroll::File read_file(const std::wstring& path, std::string& out) {
    out.clear();
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        const DWORD e = GetLastError();
        return e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND ? menu_scroll::File::absent
                                                                      : menu_scroll::File::unreadable;
    }
    char buf[512];
    DWORD n = 0;
    const bool ok = ReadFile(h, buf, sizeof buf, &n, nullptr);
    if (ok) out.assign(buf, n);
    CloseHandle(h);
    return ok ? menu_scroll::File::read : menu_scroll::File::unreadable;
}

bool write_file(const std::wstring& path, const std::string& text) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_WRITE_THROUGH, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    DWORD n = 0;
    const bool ok = WriteFile(h, text.data(), static_cast<DWORD>(text.size()), &n, nullptr) && n == text.size() &&
                    FlushFileBuffers(h);
    CloseHandle(h);
    return ok;
}

void report(uint32_t state, uint32_t reason, const char* text) {
    const auto* caps = static_cast<const KilnCapsApi*>(
        g_api->service(KilnStr{KILN_CAPS_SERVICE, sizeof(KILN_CAPS_SERVICE) - 1}, 1));
    if (!caps || !caps->report) return;
    static const char kRow[] = "ui.backpack_scroll";
    caps->report(g_owner, KilnStr{kRow, sizeof(kRow) - 1}, state, reason, KilnStr{text, std::strlen(text)});
}

void turn_off(const char* why) {
    if (!g_bp.on.exchange(false, std::memory_order_acq_rel)) return;
    logf(KILN_LOG_WARN, "ui: native backpack scrolling turned off in this game: %s", why);
    report(KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, why);
}

void say_on_disk(const char* what) noexcept {
    try {
        if (g_bp.gave_up.empty()) return;
        HANDLE h = CreateFileW(g_bp.gave_up.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_FLAG_WRITE_THROUGH, nullptr);
        if (h == INVALID_HANDLE_VALUE) return;
        static const char kHead[] = "Kiln ended the game on purpose: native backpack scrolling ";
        static const char kTail[] = " and the game's UI layout could not be put back in order. Backpack scrolling stays off "
                                    "from the next start (backpack-scroll.off).\r\n";
        DWORD n = 0;
        WriteFile(h, kHead, sizeof kHead - 1, &n, nullptr);
        WriteFile(h, what, static_cast<DWORD>(std::strlen(what)), &n, nullptr);
        WriteFile(h, kTail, sizeof kTail - 1, &n, nullptr);
        FlushFileBuffers(h);
        CloseHandle(h);
    } catch (...) {
    }
}

void say_in_log(const char* what) noexcept {
    try {
        logf(KILN_LOG_ERROR, "ui: native backpack scrolling %s and the game's UI layout cannot be put back in order: "
                             "the game ends now; backpack scrolling stays off on the next start (kiln/state/backpack-scroll.off)",
             what);
        Sleep(250);
    } catch (...) {
    }
}

[[noreturn]] void give_up(const char* what) noexcept {
    say_on_disk(what);
    say_in_log(what);
    __fastfail(7);
}

bool write_marker() {
    KilnBuildInfo bi{};
    bi.size = sizeof bi;
    std::string kiln = "?", build = "?";
    if (g_api->build_info(&bi) == KILN_OK) {
        build = bi.exe_sha256;
        if (bi.kiln_version.ptr) kiln.assign(bi.kiln_version.ptr, bi.kiln_version.len);
    }
    return write_file(g_bp.trying, menu_scroll::marker_text(kiln, build));
}

bool arm_guard() {
    std::lock_guard lk(g_bp.guard_mu);
    if (!menu_scroll::guard_begin(g_bp.guard, menu_scroll::Try::wrap)) return true;
    g_bp.clear_marker = false;
    g_bp.clear_retry = 0;
    if (write_marker()) return true;
    g_bp.guard.on_disk = false;
    g_bp.guard.busy = false;
    return false;
}

void clear_marker(const char* why) {
    const bool deleted = DeleteFileW(g_bp.trying.c_str());
    const DWORD error = deleted ? 0 : GetLastError();
    const bool gone = deleted || error == ERROR_FILE_NOT_FOUND || error == ERROR_PATH_NOT_FOUND;
    g_bp.clear_marker = !gone;
    g_bp.clear_retry = gone ? 0 : menu_scroll::kIdleFrames;
    if (gone) logf(KILN_LOG_INFO, "ui: backpack scrolling's crash guard is cleared: %s", why);
}

void* node_of(const uint8_t* builder) {
    void* p = nullptr;
    std::memcpy(&p, builder + g_bp.frame.node, sizeof p);
    return p;
}

uint64_t pack_f32(float a, float b) {
    uint64_t v = 0;
    std::memcpy(&v, &a, 4);
    std::memcpy(reinterpret_cast<uint8_t*>(&v) + 4, &b, 4);
    return v;
}

// ---- guarded game-memory helpers (no C++ objects with destructors inside __try) ----
__declspec(noinline) bool seh_arm_model_vectors(uintptr_t model_ptr) {
    if (model_ptr < kMinUserAddr) return false;
    __try {
        auto* base = reinterpret_cast<uint8_t*>(model_ptr);
        backpack_scroll::arm_vector(base + g_bp.layout.model_indices, g_bp.layout, g_bp.tagged_allocator);
        backpack_scroll::arm_vector(base + g_bp.layout.model_views, g_bp.layout, g_bp.tagged_allocator);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) bool seh_arm_collection_vector(uintptr_t model_ptr, uintptr_t out_vec_ptr) {
    if (model_ptr < kMinUserAddr || out_vec_ptr < kMinUserAddr) return false;
    __try {
        const auto* model = reinterpret_cast<const uint8_t*>(model_ptr);
        const uint64_t count = backpack_scroll::read_u64(model + g_bp.layout.model_indices + g_bp.layout.vec_count);
        if (backpack_scroll::wants_collection_growth(count, g_bp.layout))
            backpack_scroll::arm_vector(reinterpret_cast<uint8_t*>(out_vec_ptr), g_bp.layout, g_bp.tagged_allocator);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

struct GridInputs {
    uint8_t group_kind = 0;
    uint8_t columns = 0;
    uint64_t slots = 0;
    void* root_node = nullptr;
    void* grid_node = nullptr;
    const uint8_t* config = nullptr;
    bool have_model_counts = false;
    uint64_t model_indices = 0;
    uint64_t model_views = 0;
};

__declspec(noinline) bool seh_read_grid_inputs(uintptr_t frame_ptr, uintptr_t group_ptr, uintptr_t model_ptr,
                                               bool want_model_counts, GridInputs* out) {
    if (frame_ptr < kMinUserAddr || group_ptr < kMinUserAddr) return false;
    __try {
        const auto* frame = reinterpret_cast<const uint8_t*>(frame_ptr);
        const auto* group = reinterpret_cast<const uint8_t*>(group_ptr);
        out->group_kind = group[g_bp.layout.group_kind];
        out->columns = group[g_bp.layout.group_columns];
        std::memcpy(&out->slots, group + g_bp.layout.group_slots, sizeof out->slots);
        std::memcpy(&out->root_node, frame + g_bp.layout.root_node, sizeof out->root_node);
        std::memcpy(&out->grid_node, frame + g_bp.layout.grid_node, sizeof out->grid_node);
        const auto* app = *reinterpret_cast<const uint8_t* const*>(g_bp.ui_app);
        if (reinterpret_cast<uintptr_t>(app) >= kMinUserAddr)
            out->config = *reinterpret_cast<const uint8_t* const*>(app + g_bp.ui_config);
        if (want_model_counts && model_ptr >= kMinUserAddr) {
            const auto* model = reinterpret_cast<const uint8_t*>(model_ptr);
            out->model_indices = backpack_scroll::read_u64(model + g_bp.layout.model_indices + g_bp.layout.vec_count);
            out->model_views = backpack_scroll::read_u64(model + g_bp.layout.model_views + g_bp.layout.vec_count);
            out->have_model_counts = true;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) void rect_of(void* node, float out[4]) {
    out[0] = out[1] = out[2] = out[3] = NAN;
    if (reinterpret_cast<uintptr_t>(node) < kMinUserAddr) return;
    __try {
        const float* r = g_bp.rect(node);
        for (int i = 0; i < 4; ++i) out[i] = r[i];
    } __except (EXCEPTION_EXECUTE_HANDLER) {
    }
}

__declspec(noinline) bool seh_prepare_scroll(void* grid_node, const uint8_t* config, float** out_state) {
    __try {
        std::memset(g_bp.scroll_params, 0, sizeof g_bp.scroll_params);
        std::memset(g_bp.scroll_bar, 0, sizeof g_bp.scroll_bar);
        g_bp.params_init(g_bp.scroll_params);
        g_bp.bar_init(g_bp.scroll_bar);
        backpack_scroll::configure_params(g_bp.scroll_params, g_bp.scroll_bar, config, g_bp.params_layout, g_bp.layout);
        auto* st = static_cast<float*>(
            g_bp.state_fn(grid_node, backpack_scroll::kStateHash, sizeof(float), g_bp.state_nop, 1));
        if (st && g_bp.state_new(st)) *st = 0.0f;
        *out_state = st;
        return st != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) bool seh_begin(float* state) {
    __try {
        g_bp.begin(g_bp.scroll_layout, 1, state, nullptr, g_bp.scroll_params);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) bool seh_style_outer(float height) {
    __try {
        g_bp.set_speed(g_bp.scroll_layout, g_bp.speed(g_bp.scroll_layout));
        void* outer = node_of(g_bp.scroll_layout);
        if (!outer) return false;
        g_bp.size(outer, pack_f32(1.0f, 0.0f));
        g_bp.fixed_height(outer, height);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) bool seh_vstack() {
    __try {
        g_bp.vstack(g_bp.scroll_inner, 0.0f);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) bool seh_style_inner() {
    __try {
        void* inner = node_of(g_bp.scroll_inner);
        if (!inner) return false;
        g_bp.align(inner, &kInnerAlign);
        g_bp.size(inner, pack_f32(1.0f, 0.0f));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) bool seh_frame_end() {
    __try {
        g_bp.frame_end(g_bp.scroll_inner);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) bool seh_end() {
    __try {
        g_bp.end(g_bp.scroll_layout);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

__declspec(noinline) bool seh_read_float(const float* p, float* out) {
    if (reinterpret_cast<uintptr_t>(p) < kMinUserAddr) return false;
    __try {
        *out = *p;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool unwind() {
    menu_scroll::Close order[2];
    const int n = menu_scroll::unwind_order(g_bp.nest, order);
    bool ok = true;
    for (int i = 0; i < n && ok; ++i)
        ok = order[i] == menu_scroll::Close::inner ? seh_frame_end() : seh_end();
    g_bp.nest = {};
    return ok;
}

// ---- hooks ----
void before_local_inventory_model(KilnRegisters& r) {
    if (!g_bp.on.load(std::memory_order_acquire) || g_bp.broken || !r.rcx) return;
    seh_arm_model_vectors(r.rcx);
}

void before_backpack_collection(KilnRegisters& r) {
    if (!g_bp.on.load(std::memory_order_acquire) || g_bp.broken || !r.rcx || !r.rdx) return;
    seh_arm_collection_vector(r.rcx, r.rdx);
}

void on_backpack_grid(KilnRegisters& r) {
    if (!g_bp.on.load(std::memory_order_acquire) || g_bp.broken) return;
    if (g_bp.pair.open) {
        g_bp.broken = true;
        turn_off("a backpack grid began before the last one ended");
        return;
    }
    if (!g_bp.screens_read.load(std::memory_order_acquire)) return;
    KilnUiScreen screen{};
    screen.size = sizeof screen;
    if (game_screen(&screen) != KILN_OK || screen.ui_state != KILN_UI_STATE_PLAY ||
        !backpack_scroll::is_backpack_screen(g_bp.screens, screen.hud_screen))
        return;
    if (!r.rbp || !r.r14) return;

    GridInputs in{};
    if (!seh_read_grid_inputs(r.rbp, r.r14, r.r15, !g_bp.inventory_logged, &in)) return;
    if (in.have_model_counts && in.slots >= 88 && !g_bp.inventory_logged) {
        g_bp.inventory_logged = true;
        logf(KILN_LOG_INFO, "ui: backpack model %llu views, %llu inventory indices, %llu grid cells",
             static_cast<unsigned long long>(in.model_views), static_cast<unsigned long long>(in.model_indices),
             static_cast<unsigned long long>(in.slots));
    }
    if (!in.root_node || !in.grid_node || !in.config) return;

    float root_rect[4]{}, grid_rect[4]{};
    rect_of(in.root_node, root_rect);
    rect_of(in.grid_node, grid_rect);

    const backpack_scroll::Viewport vp =
        backpack_scroll::compute_viewport(g_bp.layout, in.group_kind, in.slots, in.columns, root_rect, grid_rect);
    if (!vp.wrap) return;

    if (!arm_guard()) {
        g_bp.broken = true;
        turn_off("its crash guard could not write kiln/state/backpack-scroll.trying");
        return;
    }

    float* state = nullptr;
    if (!seh_prepare_scroll(in.grid_node, in.config, &state)) {
        g_bp.broken = true;
        turn_off("its game-owned scroll state was unavailable");
        return;
    }
    g_bp.state = state;
    g_bp.nest = {};
    std::memset(g_bp.scroll_layout, 0, sizeof g_bp.scroll_layout);
    if (!seh_begin(state)) give_up("faulted inside the game's scroll begin");
    g_bp.nest.layout = true;
    g_bp.pair.open = true;

    if (!seh_style_outer(vp.height)) {
        if (!unwind()) give_up("faulted while sizing its scroll view, and so did closing it");
        g_bp.pair.open = false;
        g_bp.broken = true;
        turn_off("sizing its scroll view faulted (closed again in order)");
        return;
    }

    std::memset(g_bp.scroll_inner, 0, sizeof g_bp.scroll_inner);
    if (!seh_vstack()) give_up("faulted inside the game's scroll content stack");
    g_bp.nest.inner = true;

    if (!seh_style_inner()) {
        if (!unwind()) give_up("faulted while aligning its scroll content, and so did closing it");
        g_bp.pair.open = false;
        g_bp.broken = true;
        turn_off("aligning its scroll content faulted (closed again in order)");
        return;
    }

    if (!g_bp.begin_logged) {
        g_bp.begin_logged = true;
        logf(KILN_LOG_INFO, "ui: backpack scroll begins: %llu slots, %.0f rows, grid %.0fx%.0f, viewport height %.0f",
             static_cast<unsigned long long>(in.slots), vp.rows, grid_rect[2], grid_rect[3], vp.height);
    }
}

void after_backpack_grid(KilnRegisters&) {
    if (menu_scroll::at_close(g_bp.pair) != menu_scroll::At::end) return;
    if (!unwind()) give_up("faulted while closing its scroll view");
    {
        std::lock_guard lk(g_bp.guard_mu);
        if (menu_scroll::guard_step(g_bp.guard, menu_scroll::Try::wrap)) g_bp.clear_marker = true;
    }
    float offset = 0.0f;
    if (g_bp.offset_lines < 10 && g_bp.state && seh_read_float(g_bp.state, &offset) && std::isfinite(offset) &&
        std::fabs(offset - g_bp.last_offset) > 0.5f) {
        ++g_bp.offset_lines;
        logf(KILN_LOG_INFO, "ui: backpack scroll offset %.0f (was %.0f)", offset, g_bp.last_offset);
        g_bp.last_offset = offset;
    }
}

void KILN_CALL on_world(const KilnWorldEvent* e, void*) {
    if (!e || e->size < offsetof(KilnWorldEvent, event) + sizeof(e->event) || e->event != KILN_WORLD_STOPPING) return;
    std::lock_guard lk(g_bp.guard_mu);
    const bool clear = menu_scroll::guard_world_stops(g_bp.guard);
    if (clear || (g_bp.clear_marker && !g_bp.guard.on_disk && !g_bp.guard.busy))
        clear_marker("a world is being destroyed in order");
}

bool sym(const char* n, uintptr_t* out) { return g_api->symbol(KilnStr{n, std::strlen(n)}, out) == KILN_OK && *out; }
template <typename T>
bool fn(const char* n, T* out) {
    uintptr_t a = 0;
    if (!sym(n, &a)) return false;
    *out = reinterpret_cast<T>(a);
    return true;
}
bool cst(const char* n, int64_t* out) { return g_api->constant(KilnStr{n, std::strlen(n)}, out) == KILN_OK; }

std::string state_dir() {
    char b[1024];
    size_t n = 0;
    if (g_api->path(KILN_PATH_STATE, b, sizeof b, &n) != KILN_OK || n == 0 || n >= sizeof b) return {};
    return std::string(b, n);
}

#ifndef _WIN32
// Host-test helper: resets module state between isolated test cases (never compiled into Windows DLLs).
void backpack_scroll_test_reset() {
    g_bp.open_hook = {};
    g_bp.close_hook = {};
    g_bp.model_hook = {};
    g_bp.collect_hook = {};
    g_bp.on.store(false);
    g_bp.broken = false;
    g_bp.pair = {};
    g_bp.nest = {};
    g_bp.tagged_allocator = 0;
    for (void*& slot : g_alloc.table) slot = nullptr;
    g_alloc.max_bytes.store(0);
    g_alloc.min_align.store(0);
    g_alloc.stats.reset();
    g_bp.state = nullptr;
    g_bp.last_offset = 0.0f;
    g_bp.offset_lines = 0;
    g_bp.begin_logged = false;
    g_bp.inventory_logged = false;
    g_bp.screens = {};
    g_bp.screens_read.store(false);
    std::lock_guard lk(g_bp.guard_mu);
    g_bp.guard = {};
    g_bp.clear_marker.store(false);
    g_bp.clear_retry = 0;
    g_bp.trying.clear();
    g_bp.off.clear();
    g_bp.gave_up.clear();
    g_bp.trying_u8.clear();
    g_bp.off_u8.clear();
}
#endif

}  // namespace

bool backpack_scroll_install() {
    const int forced = chat_env_switch("KILN_BACKPACK_SCROLL");
    if (!setting_with_env(forced, chat_kiln_json_option("backpackScroll", true))) {
        const char* why = forced == 0 ? "KILN_BACKPACK_SCROLL=0" : "kiln.json ui.backpackScroll";
        logf(KILN_LOG_INFO, "ui: native backpack scrolling is off (%s)", why);
        report(KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_POLICY, why);
        return false;
    }

    static const char kFeature[] = "ui.backpack_scroll";
    if (!g_api->feature(KilnStr{kFeature, sizeof(kFeature) - 1})) {
        logf(KILN_LOG_INFO, "ui: native backpack scrolling unavailable on this game build (feature ui.backpack_scroll is off)");
        report(KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_SYMBOL_MISSING, "feature ui.backpack_scroll did not resolve");
        return false;
    }

    uintptr_t begin = 0, end = 0, model = 0, collect = 0;
    const bool syms_ok = sym("ui/BackpackGridDrawCall", &begin) && sym("ui/BackpackGridAfterDraw", &end) &&
                         end >= begin + 14 && end - begin <= 32 &&
                         sym("ui/BackpackLocalModelFill", &model) && sym("ui/BackpackCollectSlots", &collect) &&
                         fn("ui/BackpackNodeFixedHeight", &g_bp.fixed_height) &&
                         fn("ui/ScrollLayoutBegin", &g_bp.begin) && fn("ui/ScrollLayoutEnd", &g_bp.end) &&
                         fn("ui/ScrollLayoutSpeed", &g_bp.speed) && fn("ui/ScrollLayoutSetSpeed", &g_bp.set_speed) &&
                         fn("ui/ScrollParamsInit", &g_bp.params_init) && fn("ui/ScrollbarParamsInit", &g_bp.bar_init) &&
                         sym("ui/UiApp", &g_bp.ui_app) && cst("ui/ui.config", &g_bp.ui_config) &&
                         fn("ui/UiFrameState", &g_bp.state_fn) && fn("ui/UiStateNop", &g_bp.state_nop) &&
                         fn("ui/UiStateIsNew", &g_bp.state_new) && fn("ui/UiVStack", &g_bp.vstack) &&
                         fn("ui/UiFrameEnd", &g_bp.frame_end) && fn("ui/UiNodeAlign", &g_bp.align) &&
                         fn("ui/UiNodeSize", &g_bp.size) && fn("ui/UiNodeRect", &g_bp.rect);
    const bool laid = syms_ok &&
                      menu_scroll::resolve_frame_layout(cst, kBuilderRoom, kLayoutRoom, &g_bp.frame) &&
                      menu_scroll::resolve_params_layout(cst, kParamsRoom, kBarRoom, &g_bp.params_layout) &&
                      backpack_scroll::resolve_layout(cst, g_bp.params_layout, &g_bp.layout);
    if (!laid) {
        logf(KILN_LOG_WARN, "ui: native backpack scrolling unavailable: a symbol or captured layout did not resolve as analysed");
        report(KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_SYMBOL_MISSING, "a symbol or layout capture did not resolve as analysed");
        return false;
    }

    const std::string dir = state_dir();
    if (dir.empty()) {
        logf(KILN_LOG_WARN, "ui: native backpack scrolling is off: no kiln/state folder for its crash guard");
        report(KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, "no kiln/state folder for the crash guard");
        return false;
    }
    g_bp.trying_u8 = dir + "\\backpack-scroll.trying";
    g_bp.off_u8 = dir + "\\backpack-scroll.off";
    g_bp.trying = widen(g_bp.trying_u8);
    g_bp.off = widen(g_bp.off_u8);
    g_bp.gave_up = widen(dir + "\\backpack-scroll.gave-up");
    {
        std::string why;
        if (read_file(g_bp.gave_up, why) == menu_scroll::File::read && !why.empty()) {
            while (!why.empty() && (why.back() == '\n' || why.back() == '\r')) why.pop_back();
            logf(KILN_LOG_WARN, "ui: at an earlier start: %s (kiln/state/backpack-scroll.gave-up)", why.c_str());
        }
    }

    KilnBuildInfo bi{};
    bi.size = sizeof bi;
    std::string kiln = "?", build = "?";
    if (g_api->build_info(&bi) == KILN_OK) {
        build = bi.exe_sha256;
        if (bi.kiln_version.ptr) kiln.assign(bi.kiln_version.ptr, bi.kiln_version.len);
    }
    std::string trying_text, off_text;
    const menu_scroll::File trying = read_file(g_bp.trying, trying_text);
    const menu_scroll::File off = read_file(g_bp.off, off_text);
    switch (menu_scroll::decide(trying, off, off_text, kiln, build)) {
    case menu_scroll::Start::off_after_crash: {
        const bool moved = MoveFileExW(g_bp.trying.c_str(), g_bp.off.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        const bool written = !moved && trying == menu_scroll::File::read && write_file(g_bp.off, trying_text);
        if (menu_scroll::may_delete_trying(moved, written)) DeleteFileW(g_bp.trying.c_str());
        logf(KILN_LOG_WARN, "ui: native backpack scrolling is off: the game ended while an earlier start tried it, so it "
                            "stays off with this Kiln version and game build (delete %s to try again%s)",
             moved || written ? g_bp.off_u8.c_str() : g_bp.trying_u8.c_str(),
             moved || written ? "" : "; the off record could not be written, the marker stays");
        report(KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, "the game ended while an earlier start tried it (kiln/state/backpack-scroll.off)");
        g_bp.trying.clear();
        return false;
    }
    case menu_scroll::Start::off_recorded:
        logf(KILN_LOG_INFO, "ui: native backpack scrolling is off: it ended the game before with this Kiln version and game "
                            "build (delete %s to try again)", g_bp.off_u8.c_str());
        report(KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, "it ended the game before with this Kiln version and game build (kiln/state/backpack-scroll.off)");
        g_bp.trying.clear();
        return false;
    case menu_scroll::Start::try_it:
        if (off != menu_scroll::File::absent) DeleteFileW(g_bp.off.c_str());
        break;
    }

    // Build the bounded allocator vtable before installing any hooks.
    g_alloc.max_bytes.store(g_bp.layout.max_alloc_bytes, std::memory_order_release);
    g_alloc.min_align.store(g_bp.layout.alloc_align, std::memory_order_release);
    for (void*& slot : g_alloc.table) slot = reinterpret_cast<void*>(&none_fn);
    g_alloc.table[g_bp.layout.alloc_slot / sizeof(void*)] = reinterpret_cast<void*>(&alloc_fn);
    g_alloc.table[g_bp.layout.free_slot / sizeof(void*)] = reinterpret_cast<void*>(&free_fn);
    g_bp.tagged_allocator = reinterpret_cast<uintptr_t>(&g_alloc.obj) | g_bp.layout.alloc_tag;

    // Install close_hook before open_hook so a mid-hook at BackpackGridDrawCall never overlaps BackpackGridAfterDraw.
    if (!g_bp.close_hook.install_checked(g_api, g_owner, end, &after_backpack_grid, "ui/BackpackGridAfterDraw") ||
        !g_bp.open_hook.install_checked(g_api, g_owner, begin, &on_backpack_grid, "ui/BackpackGridDrawCall") ||
        !g_bp.collect_hook.install_checked(g_api, g_owner, collect, &before_backpack_collection, "ui/BackpackCollectSlots") ||
        !g_bp.model_hook.install_checked(g_api, g_owner, model, &before_local_inventory_model, "ui/BackpackLocalModelFill")) {
        g_bp.model_hook = {};
        g_bp.collect_hook = {};
        g_bp.open_hook = {};
        g_bp.close_hook = {};
        g_bp.trying.clear();
        logf(KILN_LOG_WARN, "ui: native backpack scrolling could not install its hooks");
        report(KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, "its hooks could not be installed");
        return false;
    }

    KilnHandle world_sub = 0;
    if (g_api->subscribe_world(g_owner, &on_world, nullptr, &world_sub) != KILN_OK)
        logf(KILN_LOG_INFO, "ui: backpack scrolling's crash guard gets no world events (it clears its marker as frames go)");

    g_bp.on.store(true, std::memory_order_release);
    report(KILN_CAP_AVAILABLE, KILN_CAP_REASON_NONE, "native backpack scrolling and >128 slot growth ready");
    logf(KILN_LOG_INFO, "ui: native backpack scrolling installed (inline cap %zu, max %zu items; crash guard %s; "
                        "kiln.json \"ui\": {\"backpackScroll\": false} or KILN_BACKPACK_SCROLL=0 turns it off)",
         g_bp.layout.inline_cap, backpack_scroll::kMaxUiItems, g_bp.trying_u8.c_str());
    return true;
}

void backpack_scroll_ready() {
    const KilnTypesApi* types = kiln::game_enum::types(g_api);
    g_bp.screens = backpack_scroll::resolve_screens(
        [types](std::string_view type, std::string_view name) { return kiln::game_enum::value(types, type, name); });
    g_bp.screens_read.store(true, std::memory_order_release);
    if (g_bp.on.load(std::memory_order_acquire) && !backpack_scroll::screens_ready(g_bp.screens))
        logf(KILN_LOG_WARN, "ui: native backpack scrolling could not read keen::HudScreenType (kiln.types %s): "
                            "the backpack grid will not wrap", types ? "loaded" : "unavailable");
}

void backpack_scroll_after_frame() {
    if (g_bp.trying.empty()) return;
    std::lock_guard lk(g_bp.guard_mu);
    if (menu_scroll::guard_frame(g_bp.guard))
        clear_marker("the backpack closed or an orderly world stop finished its UI frame");
    else if (g_bp.clear_marker && (g_bp.clear_retry == 0 || --g_bp.clear_retry == 0))
        clear_marker("the completed trial or orderly backpack frame no longer needs its marker");
}

void backpack_scroll_exit() {
    if (g_bp.trying.empty()) return;
    std::lock_guard lk(g_bp.guard_mu);
    const bool clear = menu_scroll::guard_exit(g_bp.guard);
    if (clear || g_bp.clear_marker) clear_marker("the game exits normally");
}

}  // namespace kui
