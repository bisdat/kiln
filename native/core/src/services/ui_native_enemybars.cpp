// SPDX-License-Identifier: MIT
// gate: binder localUi
// Client enemy overhead health bars & level badges (kiln.ui.enemybars v1, kiln#243).
//
// Hooks:
// - raw prio 80 on ui/GameUiFrame(sys10, p2): captures real sys10 (UiSystem + ui/sys.frame_arg) for exact canvas->screen
//   projection and frame timestamp.
// - raw prio 0 on ui/DoCachedHealthWidgets(cache): snapshots active hide filters before iteration and commits live
//   EnemyBarSnapshot rows on return (immediately clearing vanished widgets when 0 bars exist).
// - mid on ui/EnemyBarGate (`cmp byte ptr [rax], r12b; sete al`): records live bar anchor, alpha, scale, health and
//   level BEFORE the draw skip decision, and when hidden redirects ctx->rax to kForceHideByte (1) without touching the
//   player's saved GameUiData setting.
#include "ui_enemybars_core.h"

#include <atomic>
#include <cmath>
#include <cstring>
#include <exception>
#include <mutex>
#include <string>
#include <vector>

#include "../../abi/kiln_api.h"
#include "game_functions/ui.g.h"
#include "ui_values_internal.h"

namespace kiln::uivalues {

namespace eb = kiln::ui::enemybars;

namespace {
namespace eb_impl {

#ifdef _WIN32
#define KILN_EB_FASTCALL __fastcall
#else
#define KILN_EB_FASTCALL
#endif

using GameUiFrameFn = void(KILN_EB_FASTCALL*)(void* sys10, void* p2);
using DoCachedWidgetsFn = void(KILN_EB_FASTCALL*)(void* cache);

struct Sites {
    uintptr_t game_ui_frame = 0;
    uintptr_t do_cached_widgets = 0;
    uintptr_t enemy_bar_gate = 0;
    uintptr_t draw_cached_widget = 0;
    uintptr_t compute_alpha = 0;
    uintptr_t ui_app = 0;
};

constexpr const char* kReadyMsg = "ready";
constexpr uint8_t kForceHideByte = 1;

std::mutex g_init_mu;
// ready state: 0 = uninitialized, 1 = ready, -1 = unavailable
std::atomic<int> g_ready{0};
std::atomic<bool> g_compute_alpha_faulted{false};
std::string g_why;

struct EntrySpan {
    uintptr_t start = 0;
    size_t len = 0;
    bool ok = false;
};
constexpr size_t kEntryReadBufMax = 1024;

Sites g_sites{};
eb::Layout g_l{};
EntrySpan g_entry_span{};
GameUiFrameFn g_orig_game_ui_frame = nullptr;
DoCachedWidgetsFn g_orig_do_cached = nullptr;

struct EbGfSubs {
    gf::Subscription game_ui_frame_after;
    gf::Subscription game_ui_frame_before;
    gf::Subscription do_cached_after;
    gf::Subscription do_cached_before;
    gf::Subscription enemy_bar_gate;

    // Tear down in reverse install order: inner mid-tap first, then before, then after last
    // so an in-flight DoCachedHealthWidgets / GameUiFrame call still runs its after hook to close TLS state.
    void reset() noexcept {
        enemy_bar_gate.reset();
        do_cached_before.reset();
        do_cached_after.reset();
        game_ui_frame_before.reset();
        game_ui_frame_after.reset();
    }
};
EbGfSubs* g_gf_subs = new EbGfSubs;

eb::HideRegistry g_hides;
eb::LiveBuffer g_live;

thread_local int t_frame_depth = 0;
thread_local int t_widgets_depth = 0;
thread_local bool t_loaded_fallback_metrics = false;
thread_local uintptr_t t_sys10 = 0;
thread_local int64_t t_now_ns = 0;
thread_local eb::FrameMetrics t_metrics{};
thread_local float t_hud_scale = 1.0f;
thread_local bool t_in_widgets = false;
thread_local eb::FrameHideFilter t_filter{};
thread_local std::vector<KilnUiEnemyBarSnapshot> t_staged{};

template <typename Fn>
struct ScopeGuard {
    Fn fn;
    bool active = true;
    explicit ScopeGuard(Fn f) : fn(f) {}
    ~ScopeGuard() {
        if (active) fn();
    }
    ScopeGuard(const ScopeGuard&) = delete;
    ScopeGuard& operator=(const ScopeGuard&) = delete;
};

template <typename T>
bool read_game(uintptr_t addr, T* out) {
    return addr != 0 && env().read && env().read(out, addr, sizeof(T));
}

EntrySpan compute_entry_span(const eb::Layout& l) {
    struct FieldRange {
        int64_t off;
        size_t sz;
    };
    const FieldRange fields[] = {
        {l.w_entity, sizeof(uint32_t)},
        {l.w_kind, sizeof(uint8_t)},
        {l.w_health, sizeof(int32_t)},
        {l.w_max_health, sizeof(int32_t)},
        {l.w_level, sizeof(uint16_t)},
        {l.w_vis_mode, sizeof(uint32_t)},
        {l.w_has_status, sizeof(uint8_t)},
        {l.w_fade_ts, sizeof(int64_t)},
        {l.w_fade, sizeof(float)},
        {l.w_scale, sizeof(float)},
        {l.w_use_clamped, sizeof(uint8_t)},
        {l.w_keep_vis, sizeof(uint8_t)},
        {l.w_expired, sizeof(uint8_t)},
        {l.w_canvas_primary, sizeof(float) * 2},
        {l.w_canvas_clamped, sizeof(float) * 2},
    };
    int64_t lo = fields[0].off;
    int64_t hi = fields[0].off + static_cast<int64_t>(fields[0].sz);
    for (const auto& f : fields) {
        if (f.off < 0) return {};
        if (f.off < lo) lo = f.off;
        const int64_t end = f.off + static_cast<int64_t>(f.sz);
        if (end > hi) hi = end;
    }
    const int64_t span = hi - lo;
    if (span <= 0 || static_cast<size_t>(span) > kEntryReadBufMax) return {};
    return EntrySpan{static_cast<uintptr_t>(lo), static_cast<size_t>(span), true};
}

bool read_sigdb_and_layout(std::string* why) {
    Sites s{};
    eb::Layout l{};
    if (env().client_side && !env().client_side()) {
        *why = "kiln.ui.enemybars is client-only";
        return false;
    }
    if (!env().symbol || !env().constant || !env().feature_open || !env().feature_open("ui.enemy_bars")) {
        *why = "sigdb feature ui.enemy_bars is not active on this game build";
        return false;
    }

    auto sym = [&](const char* name, uintptr_t* out) {
        if (env().symbol(name, out) && *out != 0) return true;
        *why = std::string("missing sigdb symbol: ") + name;
        return false;
    };
    auto cst = [&](const char* name, int64_t* out) {
        int64_t v = 0;
        if (env().constant(name, &v)) {
            *out = v;
            return true;
        }
        *why = std::string("missing sigdb constant: ") + name;
        return false;
    };
    auto scst = [&](const char* name, int64_t* out) {
        int64_t v = 0;
        if (env().constant(name, &v)) {
            *out = static_cast<int64_t>(static_cast<int32_t>(static_cast<uint32_t>(v)));
            return true;
        }
        *why = std::string("missing sigdb constant: ") + name;
        return false;
    };

    if (!sym("ui/GameUiFrame", &s.game_ui_frame) || !sym("ui/DoCachedHealthWidgets", &s.do_cached_widgets) ||
        !sym("ui/EnemyBarGate", &s.enemy_bar_gate) || !sym("ui/DrawCachedHealthWidget", &s.draw_cached_widget) ||
        !sym("ui/ComputeWidgetAlpha", &s.compute_alpha) || !sym("ui/UiApp", &s.ui_app)) {
        return false;
    }

    if (!cst("ui/sys.frame_arg", &l.sys_frame_arg) || !cst("ui/sys.viewport", &l.sys_viewport) ||
        !cst("ui/sys.px_per_unit", &l.sys_ppu) || !cst("ui/sys.canvas_w", &l.sys_canvas_w) ||
        !cst("ui/sys.canvas_h", &l.sys_canvas_h) || !cst("ui/eb.cache_count", &l.cache_count) ||
        !cst("ui/eb.setting_friendly", &l.setting_friendly) || !cst("ui/eb.setting_hostile", &l.setting_hostile) ||
        !scst("ui/eb.draw_bias", &l.draw_bias) || !cst("ui/eb.w_entity", &l.w_entity) ||
        !cst("ui/eb.w_kind", &l.w_kind) || !cst("ui/eb.w_health", &l.w_health) ||
        !cst("ui/eb.w_max_health", &l.w_max_health) || !cst("ui/eb.w_smooth_hp", &l.w_smooth_hp) ||
        !cst("ui/eb.w_level", &l.w_level) || !cst("ui/eb.w_vis_mode", &l.w_vis_mode) ||
        !cst("ui/eb.w_has_status", &l.w_has_status) || !cst("ui/eb.w_fade_ts", &l.w_fade_ts) ||
        !cst("ui/eb.w_fade", &l.w_fade) || !cst("ui/eb.w_scale", &l.w_scale) ||
        !cst("ui/eb.w_canvas_primary", &l.w_canvas_primary) || !cst("ui/eb.w_canvas_clamped", &l.w_canvas_clamped) ||
        !cst("ui/eb.w_use_clamped", &l.w_use_clamped) || !cst("ui/eb.w_keep_vis", &l.w_keep_vis) ||
        !cst("ui/eb.w_expired", &l.w_expired) || !cst("ui/eb.w_keep_alive", &l.w_keep_alive) ||
        !cst("ui/eb.hud_valid", &l.hud_valid) || !cst("ui/eb.ui_game_data", &l.ui_game_data) ||
        !cst("ui/eb.hud_settings", &l.hud_settings) || !cst("ui/eb.hud_scale", &l.hud_scale)) {
        return false;
    }

    if (!eb::layout_fits(l)) {
        *why = "sigdb layout values out of bounds for ui.enemy_bars";
        return false;
    }
    g_sites = s;
    g_l = l;
    g_entry_span = compute_entry_span(l);
    return true;
}

void read_frame_metrics(uintptr_t sys10) {
    t_sys10 = sys10;
    t_now_ns = 0;
    t_metrics = eb::FrameMetrics{};
    if (!sys10 || sys10 <= static_cast<uintptr_t>(g_l.sys_frame_arg)) return;

    // Sys10 + 8 holds the UI frame clock in nanoseconds (observed in GameUiFrame clock getter).
    // kiln-game-value: not a game value: small field within Sys10 frame header
    constexpr uintptr_t kFrameNowOffset = 8;
    int64_t now_ns = 0;
    if (read_game(sys10 + kFrameNowOffset, &now_ns)) t_now_ns = now_ns;

    const uintptr_t sys = sys10 - static_cast<uintptr_t>(g_l.sys_frame_arg);
    float vp[4]{};
    float ppu = 0.0f, cw = 0.0f, ch = 0.0f;
    if (env().read(vp, sys + static_cast<uintptr_t>(g_l.sys_viewport), sizeof(vp)) &&
        read_game(sys + static_cast<uintptr_t>(g_l.sys_ppu), &ppu) &&
        read_game(sys + static_cast<uintptr_t>(g_l.sys_canvas_w), &cw) &&
        read_game(sys + static_cast<uintptr_t>(g_l.sys_canvas_h), &ch) &&
        std::isfinite(vp[0]) && std::isfinite(vp[1]) && std::isfinite(vp[2]) && std::isfinite(vp[3]) &&
        vp[2] >= 1.0f && vp[3] >= 1.0f && std::isfinite(ppu) && ppu >= eb::kMinPpu && ppu <= eb::kMaxPpu &&
        std::isfinite(cw) && cw > 0.0f && std::isfinite(ch) && ch > 0.0f) {
        t_metrics.valid = true;
        t_metrics.vx = vp[0];
        t_metrics.vy = vp[1];
        t_metrics.ppu = ppu;
    }
}

float read_hud_scale() {
    if (g_l.ui_game_data < 0 || !g_sites.ui_app) return 1.0f;
    uintptr_t app = 0;
    uintptr_t game_data = 0;
    uint64_t valid = 0;
    float scale = 1.0f;
    if (!read_game(g_sites.ui_app, &app) || !app) return 1.0f;
    if (!read_game(app + static_cast<uintptr_t>(g_l.ui_game_data), &game_data) || !game_data) return 1.0f;
    if (!read_game(game_data + static_cast<uintptr_t>(g_l.hud_valid), &valid) || valid == 0) return 1.0f;
    const uintptr_t settings = game_data + static_cast<uintptr_t>(g_l.hud_settings);
    if (!read_game(settings + static_cast<uintptr_t>(g_l.hud_scale), &scale) || !std::isfinite(scale) || scale <= 0.0f) {
        return 1.0f;
    }
    return scale;
}

void game_ui_frame_before(void* sys10) {
    if (g_ready.load(std::memory_order_acquire) != 1) return;
    if (t_frame_depth > 0) {
        ++t_frame_depth;
        return;
    }
    if (t_sys10 != 0) return;
    read_frame_metrics(reinterpret_cast<uintptr_t>(sys10));
    t_frame_depth = 1;
}

void game_ui_frame_after() {
    if (t_frame_depth <= 0) return;
    --t_frame_depth;
    if (t_frame_depth == 0) {
        t_sys10 = 0;
        t_now_ns = 0;
        t_metrics = eb::FrameMetrics{};
    }
}

void KILN_EB_FASTCALL hk_game_ui_frame(void* sys10, void* p2) {
    GameUiFrameFn orig = g_orig_game_ui_frame;
    if (!orig) return;
    if (g_ready.load(std::memory_order_acquire) != 1 || t_sys10 != 0) {
        orig(sys10, p2);
        return;
    }
    ScopeGuard reset_frame([&]() {
        t_sys10 = 0;
        t_now_ns = 0;
        t_metrics = eb::FrameMetrics{};
    });
    read_frame_metrics(reinterpret_cast<uintptr_t>(sys10));
    orig(sys10, p2);
}

void do_cached_widgets_before() {
    if (g_ready.load(std::memory_order_acquire) != 1) return;
    if (t_widgets_depth > 0) {
        ++t_widgets_depth;
        return;
    }
    if (t_in_widgets) return;

    // Fallback in case UiApp holds FrameCtx and GameUiFrame hook was bypassed in a synthetic test.
    // FrameCtx+0x10 holds sys10 (verified in ui/GameUiDataGet: mov rax, [rcx+0x10]).
    // kiln-game-value: sigdb ui/GameUiDataGet (pins FrameCtx+0x10 -> sys10 via 48 8B 41 10)
    constexpr uintptr_t kFrameCtxSys10Offset = 0x10;
    t_loaded_fallback_metrics = false;
    if (t_sys10 == 0 && g_sites.ui_app) {
        uintptr_t frame_ctx = 0;
        uintptr_t sys10 = 0;
        if (read_game(g_sites.ui_app, &frame_ctx) && frame_ctx &&
            read_game(frame_ctx + kFrameCtxSys10Offset, &sys10) && sys10) {
            read_frame_metrics(sys10);
            t_loaded_fallback_metrics = true;
        }
    }

    t_hud_scale = read_hud_scale();
    t_staged.clear();
    g_hides.snapshot_for_frame(&t_filter);
    t_in_widgets = true;
    t_widgets_depth = 1;
}

void do_cached_widgets_after() {
    if (t_widgets_depth <= 0) return;
    --t_widgets_depth;
    if (t_widgets_depth > 0) return;
    if (t_in_widgets && std::uncaught_exceptions() == 0) {
        g_live.commit(t_staged);
    }
    t_in_widgets = false;
    t_hud_scale = 1.0f;
    t_staged.clear();
    if (t_loaded_fallback_metrics) {
        t_loaded_fallback_metrics = false;
        t_sys10 = 0;
        t_now_ns = 0;
        t_metrics = eb::FrameMetrics{};
    }
}

void KILN_EB_FASTCALL hk_do_cached_widgets(void* cache) {
    DoCachedWidgetsFn orig = g_orig_do_cached;
    if (!orig) return;
    if (g_ready.load(std::memory_order_acquire) != 1 || t_in_widgets) {
        orig(cache);
        return;
    }

    // Fallback in case UiApp holds FrameCtx and GameUiFrame hook was bypassed in a synthetic test.
    // FrameCtx+0x10 holds sys10 (verified in ui/GameUiDataGet: mov rax, [rcx+0x10]).
    // kiln-game-value: sigdb ui/GameUiDataGet (pins FrameCtx+0x10 -> sys10 via 48 8B 41 10)
    constexpr uintptr_t kFrameCtxSys10Offset = 0x10;
    bool loaded_fallback_metrics = false;
    if (t_sys10 == 0 && g_sites.ui_app) {
        uintptr_t frame_ctx = 0;
        uintptr_t sys10 = 0;
        if (read_game(g_sites.ui_app, &frame_ctx) && frame_ctx &&
            read_game(frame_ctx + kFrameCtxSys10Offset, &sys10) && sys10) {
            read_frame_metrics(sys10);
            loaded_fallback_metrics = true;
        }
    }

    ScopeGuard exit_widgets([&]() {
        t_in_widgets = false;
        t_hud_scale = 1.0f;
        t_staged.clear();
        if (loaded_fallback_metrics) {
            t_sys10 = 0;
            t_now_ns = 0;
            t_metrics = eb::FrameMetrics{};
        }
    });

    t_hud_scale = read_hud_scale();
    t_staged.clear();
    g_hides.snapshot_for_frame(&t_filter);
    t_in_widgets = true;
    orig(cache);
    g_live.commit(t_staged);
}

void handle_enemy_bar_gate(uintptr_t rbx, uintptr_t rax, bool* force_hide) {
    *force_hide = false;
    if (!t_in_widgets || g_ready.load(std::memory_order_acquire) != 1) return;
    if (!rbx || !rax) return;

    const int64_t entry_signed = static_cast<int64_t>(rbx) + g_l.draw_bias;
    if (entry_signed <= 0) return;
    const uintptr_t entry = static_cast<uintptr_t>(entry_signed);

    uint32_t entity = 0;
    uint8_t kind = 0;
    int32_t health = 0;
    int32_t max_health = 0;
    uint16_t level = 0;
    uint32_t vis_mode = 0;
    uint8_t has_status = 0;
    int64_t fade_ts = 0;
    float fade_mul = 1.0f;
    float entry_scale = 1.0f;
    uint8_t use_clamped = 0;
    uint8_t keep_vis = 0;
    uint8_t expired = 0;
    float pos_primary[2]{};
    float pos_clamped[2]{};

    bool have_pos_in_block = false;
    uint8_t block[kEntryReadBufMax];
    if (g_entry_span.ok && env().read && env().read(block, entry + g_entry_span.start, g_entry_span.len)) {
        auto field = [&](int64_t off, auto* out) {
            std::memcpy(out, block + (static_cast<uintptr_t>(off) - g_entry_span.start), sizeof(*out));
        };
        field(g_l.w_entity, &entity);
        if (entity == 0) return;
        field(g_l.w_kind, &kind);
        field(g_l.w_health, &health);
        field(g_l.w_max_health, &max_health);
        field(g_l.w_level, &level);
        field(g_l.w_vis_mode, &vis_mode);
        field(g_l.w_has_status, &has_status);
        field(g_l.w_fade_ts, &fade_ts);
        field(g_l.w_fade, &fade_mul);
        field(g_l.w_scale, &entry_scale);
        field(g_l.w_use_clamped, &use_clamped);
        field(g_l.w_keep_vis, &keep_vis);
        field(g_l.w_expired, &expired);
        const int64_t pos_off = use_clamped != 0 ? g_l.w_canvas_clamped : g_l.w_canvas_primary;
        std::memcpy(use_clamped != 0 ? pos_clamped : pos_primary,
                    block + (static_cast<uintptr_t>(pos_off) - g_entry_span.start), sizeof(float) * 2);
        have_pos_in_block = true;
    } else if (!read_game(entry + static_cast<uintptr_t>(g_l.w_entity), &entity) || entity == 0 ||
               !read_game(entry + static_cast<uintptr_t>(g_l.w_kind), &kind) ||
               !read_game(entry + static_cast<uintptr_t>(g_l.w_health), &health) ||
               !read_game(entry + static_cast<uintptr_t>(g_l.w_max_health), &max_health) ||
               !read_game(entry + static_cast<uintptr_t>(g_l.w_level), &level) ||
               !read_game(entry + static_cast<uintptr_t>(g_l.w_vis_mode), &vis_mode) ||
               !read_game(entry + static_cast<uintptr_t>(g_l.w_has_status), &has_status) ||
               !read_game(entry + static_cast<uintptr_t>(g_l.w_fade_ts), &fade_ts) ||
               !read_game(entry + static_cast<uintptr_t>(g_l.w_fade), &fade_mul) ||
               !read_game(entry + static_cast<uintptr_t>(g_l.w_scale), &entry_scale) ||
               !read_game(entry + static_cast<uintptr_t>(g_l.w_use_clamped), &use_clamped) ||
               !read_game(entry + static_cast<uintptr_t>(g_l.w_keep_vis), &keep_vis) ||
               !read_game(entry + static_cast<uintptr_t>(g_l.w_expired), &expired)) {
        return;
    }

    uint8_t game_flag = 0;
    if (!read_game(rax, &game_flag)) return;
    const bool game_hidden = game_flag != 0;
    const bool hostile = eb::is_hostile_kind(kind);
    const bool explicit_hide = t_filter.is_entity_hidden(entity);
    const bool mod_hides = t_filter.should_hide(kind, entity);

    // Suppress drawing without touching player settings by pointing cmp [rax], r12b at kForceHideByte (1).
    if (mod_hides && !game_hidden) {
        *force_hide = true;
    }

    // Only publish hostile enemy bars (and any entity explicitly hidden by a mod) to Live.
    if (!hostile && !explicit_hide) return;

    float alpha = 0.0f;
    if (mod_hides && !game_hidden && g_sites.compute_alpha != 0 && env().call_enemy_bar_alpha &&
        !g_compute_alpha_faulted.load(std::memory_order_acquire)) {
        float game_alpha = 0.0f;
        if (env().call_enemy_bar_alpha(g_sites.compute_alpha, entry, &game_alpha)) {
            const float safe_mul = std::isfinite(fade_mul) && fade_mul > 0.0f ? fade_mul : 0.0f;
            alpha = (std::min)(1.0f, (std::max)(0.0f, game_alpha * safe_mul));
        } else {
            g_compute_alpha_faulted.store(true, std::memory_order_release);
            alpha = eb::compute_widget_alpha(vis_mode, has_status, keep_vis, expired, fade_ts, t_now_ns, fade_mul);
        }
    } else {
        alpha = eb::compute_widget_alpha(vis_mode, has_status, keep_vis, expired, fade_ts, t_now_ns, fade_mul);
    }

    if (vis_mode == 1 || std::fabs(alpha) <= eb::kMinAlpha) return;

    if (!have_pos_in_block) {
        const uintptr_t pos_off =
            use_clamped != 0 ? static_cast<uintptr_t>(g_l.w_canvas_clamped) : static_cast<uintptr_t>(g_l.w_canvas_primary);
        if (!env().read(use_clamped != 0 ? pos_clamped : pos_primary, entry + pos_off, sizeof(float) * 2)) return;
    }
    const float cx = use_clamped != 0 ? pos_clamped[0] : pos_primary[0];
    const float cy = use_clamped != 0 ? pos_clamped[1] : pos_primary[1];
    if (!std::isfinite(cx) || !std::isfinite(cy)) return;

    float sx = 0.0f, sy = 0.0f;
    eb::compute_screen_pos(t_metrics, cx, cy, &sx, &sy);

    if (t_staged.size() >= KILN_UI_ENEMYBARS_LIVE_MAX) return;
    KilnUiEnemyBarSnapshot snap{};
    snap.size = sizeof(snap);
    if (mod_hides) snap.snapshot_flags |= KILN_UI_ENEMYBAR_SNAP_HIDDEN_BY_MOD;
    if (game_hidden) snap.snapshot_flags |= KILN_UI_ENEMYBAR_SNAP_HIDDEN_BY_GAME;
    if (!mod_hides && !game_hidden) snap.snapshot_flags |= KILN_UI_ENEMYBAR_SNAP_VISIBLE;
    if (hostile) snap.snapshot_flags |= KILN_UI_ENEMYBAR_SNAP_HOSTILE;
    if (use_clamped != 0) snap.snapshot_flags |= KILN_UI_ENEMYBAR_SNAP_CLAMPED;
    snap.entity = entity;
    snap.kind = kind;
    snap.health = health;
    snap.max_health = max_health;
    snap.level = level;
    snap.screen_x = sx;
    snap.screen_y = sy;
    snap.canvas_x = cx;
    snap.canvas_y = cy;
    snap.alpha = alpha;
    const float safe_entry_scale = std::isfinite(entry_scale) && entry_scale > 0.0f ? entry_scale : 1.0f;
    snap.scale = t_hud_scale * safe_entry_scale;
    t_staged.push_back(snap);
}

void KILN_CALL on_enemy_bar_gate(KilnRegisters* regs, void*) {
    if (!regs) return;
    bool force_hide = false;
    handle_enemy_bar_gate(static_cast<uintptr_t>(regs->rbx), static_cast<uintptr_t>(regs->rax), &force_hide);
    if (force_hide) {
        regs->rax = reinterpret_cast<uint64_t>(&kForceHideByte);
    }
}

bool ensure_ready(std::string* why) {
    const int state = g_ready.load(std::memory_order_acquire);
    if (state == 1) {
        if (why) *why = kReadyMsg;
        return true;
    }
    if (state == -1) {
        std::lock_guard lk(g_init_mu);
        if (why) *why = g_why;
        return false;
    }

    std::lock_guard lk(g_init_mu);
    const int again = g_ready.load(std::memory_order_acquire);
    if (again == 1) {
        if (why) *why = kReadyMsg;
        return true;
    }
    if (again == -1) {
        if (why) *why = g_why;
        return false;
    }

    std::string err;
    if (!read_sigdb_and_layout(&err)) {
        g_why = err;
        g_ready.store(-1, std::memory_order_release);
        if (why) *why = g_why;
        return false;
    }
    const KilnGateFunctionsApi* api = gf_api();
    const bool use_frame_gf = gf_use_or_prod(api, api && gf::ui::gameUiFrame::is_resolved(api));
    const bool use_widgets_gf = gf_use_or_prod(api, api && gf::ui::doCachedHealthWidgets::is_resolved(api));
    const bool use_gate_gf =
        gf_use_or_prod(api, api && gf::ui::doCachedHealthWidgets::tap_enemyBarGate::is_resolved(api));
    if (((!use_frame_gf || !use_widgets_gf) && !env().hook_raw) || (!use_gate_gf && !env().hook_mid)) {
        g_why = "kiln.hooks is unavailable";
        g_ready.store(-1, std::memory_order_release);
        if (why) *why = g_why;
        return false;
    }

    bool ok = true;
    if (use_frame_gf) {
        // Subscribe AFTER before BEFORE so every active frame closes cleanly.
        g_gf_subs->game_ui_frame_after = gf::ui::gameUiFrame::after(
            api, 0, [](const gf::ui::gameUiFrame::AfterEvent&) { game_ui_frame_after(); },
            80, 0, "ui.enemybars/GameUiFrame");
        if (g_gf_subs->game_ui_frame_after.ok()) {
            g_gf_subs->game_ui_frame_before = gf::ui::gameUiFrame::before(
                api, 0, [](const gf::ui::gameUiFrame::BeforeEvent& ev) { game_ui_frame_before(ev.uiSystem); },
                80, 0, "ui.enemybars/GameUiFrame");
        }
        ok = g_gf_subs->game_ui_frame_after.ok() && g_gf_subs->game_ui_frame_before.ok();
    } else {
        ok = env().hook_raw(g_sites.game_ui_frame, "ui.enemybars/GameUiFrame", 80,
                            reinterpret_cast<void*>(&hk_game_ui_frame),
                            reinterpret_cast<void**>(&g_orig_game_ui_frame)) == KILN_OK &&
             g_orig_game_ui_frame != nullptr;
    }

    if (ok) {
        if (use_widgets_gf) {
            g_gf_subs->do_cached_after = gf::ui::doCachedHealthWidgets::after(
                api, 0, [](const gf::ui::doCachedHealthWidgets::AfterEvent&) { do_cached_widgets_after(); },
                0, 0, "ui.enemybars/DoCachedHealthWidgets");
            if (g_gf_subs->do_cached_after.ok()) {
                g_gf_subs->do_cached_before = gf::ui::doCachedHealthWidgets::before(
                    api, 0, [](const gf::ui::doCachedHealthWidgets::BeforeEvent&) { do_cached_widgets_before(); },
                    0, 0, "ui.enemybars/DoCachedHealthWidgets");
            }
            ok = g_gf_subs->do_cached_after.ok() && g_gf_subs->do_cached_before.ok();
        } else {
            ok = env().hook_raw(g_sites.do_cached_widgets, "ui.enemybars/DoCachedHealthWidgets", 0,
                                reinterpret_cast<void*>(&hk_do_cached_widgets),
                                reinterpret_cast<void**>(&g_orig_do_cached)) == KILN_OK &&
                 g_orig_do_cached != nullptr;
        }
    }

    if (ok) {
        if (use_gate_gf) {
            g_gf_subs->enemy_bar_gate = gf::ui::doCachedHealthWidgets::tap_enemyBarGate::modify(
                api, 0,
                [](gf::ui::doCachedHealthWidgets::tap_enemyBarGate::ModifyEvent& ev) {
                    bool force_hide = false;
                    handle_enemy_bar_gate(reinterpret_cast<uintptr_t>(ev.entryBiased),
                                          reinterpret_cast<uintptr_t>(ev.settingPtr), &force_hide);
                    if (force_hide) {
                        ev.settingPtr = &kForceHideByte;
                    }
                },
                0, 0, "ui.enemybars/EnemyBarGate");
            ok = g_gf_subs->enemy_bar_gate.ok();
        } else {
            ok = env().hook_mid(g_sites.enemy_bar_gate, "ui.enemybars/EnemyBarGate", &on_enemy_bar_gate) == KILN_OK;
        }
    }

    if (!ok) {
        // A raw hook that went in stays in and must keep calling the game's function: g_orig_* stay as they are (the
        // hooks pass straight through while g_ready is -1).
        g_gf_subs->reset();
        g_why = "installing ui.enemy_bars hooks failed";
        g_ready.store(-1, std::memory_order_release);
        if (why) *why = g_why;
        return false;
    }

    g_why = kReadyMsg;
    g_ready.store(1, std::memory_order_release);
    if (why) *why = g_why;
    return true;
}

void write_reason(char* dst, size_t cap, const std::string& src) {
    if (!dst || cap == 0) return;
    const size_t n = (std::min)(src.size(), cap - 1);
    if (n > 0) std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

KilnResult KILN_CALL api_prepare(KilnUiEnemyBarsStatus* status) {
    if (!status || status->size < sizeof(KilnUiEnemyBarsStatus)) return KILN_ERR_INVALID_ARGUMENT;
    std::string why;
    const bool ok = ensure_ready(&why);
    status->ready = ok ? 1u : 0u;
    status->hidden = g_hides.is_global_hidden() ? 1u : 0u;
    status->hidden_entity_count = g_hides.hidden_entity_count();
    g_live.snapshot_stats(&status->live_count, &status->frame);
    status->reserved = 0;
    write_reason(status->reason, KILN_UI_ENEMYBARS_REASON_MAX, why);
    return ok ? KILN_OK : KILN_ERR_UNAVAILABLE;
}

KilnResult KILN_CALL api_set_hidden(KilnOwner owner, uint32_t hidden) {
    if (owner && env().owner_alive && !env().owner_alive(owner)) return KILN_ERR_REVOKED;
    if (hidden == 0) {
        g_hides.set_global(owner, false);
        return KILN_OK;
    }
    if (!ensure_ready(nullptr)) return KILN_ERR_UNAVAILABLE;
    g_hides.set_global(owner, true);
    return KILN_OK;
}

KilnResult KILN_CALL api_get_hidden(uint32_t* out_hidden) {
    if (!out_hidden) return KILN_ERR_INVALID_ARGUMENT;
    *out_hidden = g_hides.is_global_hidden() ? 1u : 0u;
    return KILN_OK;
}

KilnResult KILN_CALL api_hide_entity(KilnOwner owner, KilnEntity entity) {
    if (entity == 0) return KILN_ERR_INVALID_ARGUMENT;
    if (owner && env().owner_alive && !env().owner_alive(owner)) return KILN_ERR_REVOKED;
    if (!ensure_ready(nullptr)) return KILN_ERR_UNAVAILABLE;
    g_hides.hide_entity(owner, entity);
    return KILN_OK;
}

KilnResult KILN_CALL api_show_entity(KilnOwner owner, KilnEntity entity) {
    if (entity == 0) return KILN_ERR_INVALID_ARGUMENT;
    if (owner && env().owner_alive && !env().owner_alive(owner)) return KILN_ERR_REVOKED;
    g_hides.show_entity(owner, entity);
    return KILN_OK;
}

KilnResult KILN_CALL api_clear_hidden(KilnOwner owner) {
    if (owner && env().owner_alive && !env().owner_alive(owner)) return KILN_ERR_REVOKED;
    g_hides.clear_entities(owner);
    return KILN_OK;
}

KilnResult KILN_CALL api_is_entity_hidden(KilnEntity entity, uint32_t* out_hidden) {
    if (!out_hidden) return KILN_ERR_INVALID_ARGUMENT;
    *out_hidden = g_hides.is_entity_hidden(entity) ? 1u : 0u;
    return KILN_OK;
}

KilnResult KILN_CALL api_copy_live(KilnUiEnemyBarSnapshot* out_snapshots, uint32_t capacity, uint32_t* out_count,
                                   uint64_t* out_frame) {
    if (!out_count) return KILN_ERR_INVALID_ARGUMENT;
    if (capacity > 0 && !out_snapshots) return KILN_ERR_INVALID_ARGUMENT;
    g_live.copy_to(out_snapshots, capacity, out_count, out_frame);
    return KILN_OK;
}

const KilnUiEnemyBarsApi kTable = {
    {sizeof(KilnUiEnemyBarsApi), KILN_UI_ENEMYBARS_VERSION},
    &api_prepare,
    &api_set_hidden,
    &api_get_hidden,
    &api_hide_entity,
    &api_show_entity,
    &api_clear_hidden,
    &api_is_entity_hidden,
    &api_copy_live,
};

}  // namespace eb_impl
}  // namespace

const KilnUiEnemyBarsApi* enemybars_table() { return &eb_impl::kTable; }

void enemybars_owner_retired(KilnOwner owner) { eb_impl::g_hides.retire_owner(owner); }

void KILN_CALL enemybars_world_event(const KilnWorldEvent* event, void*) {
    if (!event) return;
    if (event->kind == KILN_WORLD_CLIENT &&
        (event->event == KILN_WORLD_STOPPING || event->event == KILN_WORLD_STARTED)) {
        eb_impl::g_hides.clear_world_entities();
        eb_impl::g_live.clear();
        eb_impl::t_staged.clear();
        eb_impl::t_filter = eb::FrameHideFilter{};
    }
}

void enemybars_reset_for_tests() {
    std::lock_guard lk(eb_impl::g_init_mu);
    eb_impl::g_gf_subs->reset();
    eb_impl::g_ready.store(0, std::memory_order_release);
    eb_impl::g_compute_alpha_faulted.store(false, std::memory_order_release);
    eb_impl::g_why.clear();
    eb_impl::g_sites = eb_impl::Sites{};
    eb_impl::g_l = eb::Layout{};
    eb_impl::g_entry_span = eb_impl::EntrySpan{};
    eb_impl::g_orig_game_ui_frame = nullptr;
    eb_impl::g_orig_do_cached = nullptr;
    eb_impl::g_hides.reset_all();
    eb_impl::g_live.reset();
    eb_impl::t_frame_depth = 0;
    eb_impl::t_widgets_depth = 0;
    eb_impl::t_loaded_fallback_metrics = false;
    eb_impl::t_sys10 = 0;
    eb_impl::t_now_ns = 0;
    eb_impl::t_metrics = eb::FrameMetrics{};
    eb_impl::t_hud_scale = 1.0f;
    eb_impl::t_in_widgets = false;
    eb_impl::t_filter = eb::FrameHideFilter{};
    eb_impl::t_staged.clear();
}

}  // namespace kiln::uivalues
