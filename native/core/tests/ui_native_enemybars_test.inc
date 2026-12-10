// SPDX-License-Identifier: MIT
// Integration tests for kiln.ui.enemybars (ui_native_enemybars.cpp) against fake game memory and hooks.
// (included inside ui_values_test.cpp's anonymous namespace)
namespace ebtest {

constexpr uintptr_t kSymGameUiFrame = 0xa100;
constexpr uintptr_t kSymDoCachedWidgets = 0xa110;
constexpr uintptr_t kSymEnemyBarGate = 0xa120;
constexpr uintptr_t kSymDrawCachedWidget = 0xa130;
constexpr uintptr_t kSymComputeAlpha = 0xa140;
constexpr uintptr_t kSymUiApp = 0xa200;

alignas(16) uint8_t g_ui_sys[0x120]{};
alignas(16) uint8_t g_frame_ctx[0x200]{};
alignas(16) uint8_t g_game_data[0x400]{};
uint64_t g_frame_ctx_ptr = 0;

struct FakeWidgetBlock {
    // Allocate entry with 0x200 headroom after entry base for negative draw_bias simulation.
    alignas(16) uint8_t mem[0x400]{};
    uintptr_t entry() const { return reinterpret_cast<uintptr_t>(mem); }
    uintptr_t rbx_at_gate() const { return entry() + 0x200; }
};

void write_u8(uint8_t* base, int64_t off, uint8_t v) { std::memcpy(base + off, &v, sizeof(v)); }
void write_u16(uint8_t* base, int64_t off, uint16_t v) { std::memcpy(base + off, &v, sizeof(v)); }
void write_u32(uint8_t* base, int64_t off, uint32_t v) { std::memcpy(base + off, &v, sizeof(v)); }
void write_i32(uint8_t* base, int64_t off, int32_t v) { std::memcpy(base + off, &v, sizeof(v)); }
void write_i64(uint8_t* base, int64_t off, int64_t v) { std::memcpy(base + off, &v, sizeof(v)); }
void write_f32(uint8_t* base, int64_t off, float v) { std::memcpy(base + off, &v, sizeof(v)); }
void write_ptr(uint8_t* base, int64_t off, uintptr_t v) { std::memcpy(base + off, &v, sizeof(v)); }

bool eb_near(float a, float b) { return std::fabs(a - b) < 1e-3f; }

void (*g_reenter_frame_fn)(void*, void*) = nullptr;
void fake_orig_game_ui_frame(void* sys10, void* p2) {
    if (g_reenter_frame_fn) {
        auto fn = g_reenter_frame_fn;
        g_reenter_frame_fn = nullptr;
        fn(sys10, p2);
    }
}

std::vector<FakeWidgetBlock*> g_frame_widgets;
uint8_t g_game_hostile_hide = 0;
uint8_t g_game_friendly_hide = 0;
std::set<std::string> g_open_features;

struct FrameGateTrace {
    uint32_t entity = 0;
    bool suppressed = false;
};
std::vector<FrameGateTrace> g_gate_traces;

void fake_orig_do_cached_widgets(void*) {
    g_gate_traces.clear();
    const KilnMidFn gate_mid = []() -> KilnMidFn {
        for (const auto& m : fake::mids) {
            if (m.target == kSymEnemyBarGate) return m.fn;
        }
        return nullptr;
    }();
    if (!gate_mid) return;

    for (FakeWidgetBlock* w : g_frame_widgets) {
        uint8_t kind = 0;
        std::memcpy(&kind, w->mem + fake::constants["ui/eb.w_kind"], 1);
        uint32_t entity = 0;
        std::memcpy(&entity, w->mem + fake::constants["ui/eb.w_entity"], 4);

        // Mirrors DoCachedHealthWidgets switch: {0,4,6} friendly and {1,3,7} hostile reach ui/EnemyBarGate;
        // Boss (2), kind 5, and >7 jump directly past the gate to DrawCachedHealthWidget.
        uint8_t* flag_ptr = nullptr;
        if (kind == 0 || kind == 4 || kind == 6) {
            flag_ptr = &g_game_friendly_hide;
        } else if (kind == 1 || kind == 3 || kind == 7) {
            flag_ptr = &g_game_hostile_hide;
        } else {
            g_gate_traces.push_back(FrameGateTrace{entity, false});
            continue;
        }
        KilnRegisters regs{};
        regs.rbx = static_cast<uint64_t>(w->rbx_at_gate());
        regs.rax = reinterpret_cast<uint64_t>(flag_ptr);
        gate_mid(&regs, nullptr);
        const uint8_t effective = *reinterpret_cast<const uint8_t*>(static_cast<uintptr_t>(regs.rax));
        g_gate_traces.push_back(FrameGateTrace{entity, effective != 0});
    }
}

void setup_widget(FakeWidgetBlock& w, uint32_t entity, uint8_t kind, int32_t health, int32_t max_health, uint16_t level,
                  uint32_t vis_mode, float cx, float cy, bool clamped = false, float fade_mul = 1.0f,
                  float entry_scale = 1.0f) {
    std::memset(w.mem, 0, sizeof(w.mem));
    write_u32(w.mem, fake::constants["ui/eb.w_entity"], entity);
    write_u8(w.mem, fake::constants["ui/eb.w_kind"], kind);
    write_i32(w.mem, fake::constants["ui/eb.w_health"], health);
    write_i32(w.mem, fake::constants["ui/eb.w_max_health"], max_health);
    write_f32(w.mem, fake::constants["ui/eb.w_smooth_hp"], max_health > 0 ? static_cast<float>(health) / max_health : 0.0f);
    write_u16(w.mem, fake::constants["ui/eb.w_level"], level);
    write_u32(w.mem, fake::constants["ui/eb.w_vis_mode"], vis_mode);
    write_u8(w.mem, fake::constants["ui/eb.w_has_status"], 0);
    write_i64(w.mem, fake::constants["ui/eb.w_fade_ts"], 2000000000LL);
    write_f32(w.mem, fake::constants["ui/eb.w_fade"], fade_mul);
    write_f32(w.mem, fake::constants["ui/eb.w_scale"], entry_scale);
    write_u8(w.mem, fake::constants["ui/eb.w_use_clamped"], clamped ? 1 : 0);
    if (clamped) {
        write_f32(w.mem, fake::constants["ui/eb.w_canvas_clamped"], cx);
        write_f32(w.mem, fake::constants["ui/eb.w_canvas_clamped"] + 4, cy);
    } else {
        write_f32(w.mem, fake::constants["ui/eb.w_canvas_primary"], cx);
        write_f32(w.mem, fake::constants["ui/eb.w_canvas_primary"] + 4, cy);
    }
    write_u8(w.mem, fake::constants["ui/eb.w_keep_vis"], 0);
    write_u8(w.mem, fake::constants["ui/eb.w_expired"], 0);
    write_u8(w.mem, fake::constants["ui/eb.w_keep_alive"], 1);
}

void install_sigdb() {
    fake::rows.insert("ui.enemy_bars");

    fake::symbols["ui/GameUiFrame"] = kSymGameUiFrame;
    fake::symbols["ui/DoCachedHealthWidgets"] = kSymDoCachedWidgets;
    fake::symbols["ui/EnemyBarGate"] = kSymEnemyBarGate;
    fake::symbols["ui/DrawCachedHealthWidget"] = kSymDrawCachedWidget;
    fake::symbols["ui/ComputeWidgetAlpha"] = kSymComputeAlpha;
    fake::symbols["ui/UiApp"] = reinterpret_cast<uintptr_t>(&g_frame_ctx_ptr);

    fake::constants["ui/sys.frame_arg"] = 0x10;
    fake::constants["ui/sys.viewport"] = 0x40;
    fake::constants["ui/sys.px_per_unit"] = 0x50;
    fake::constants["ui/sys.canvas_w"] = 0x54;
    fake::constants["ui/sys.canvas_h"] = 0x58;

    fake::constants["ui/eb.cache_count"] = 0x10;
    fake::constants["ui/eb.setting_friendly"] = 0x3398b;
    fake::constants["ui/eb.setting_hostile"] = 0x33989;
    fake::constants["ui/eb.draw_bias"] = static_cast<int64_t>(static_cast<uint32_t>(static_cast<int32_t>(-0x200)));

    fake::constants["ui/eb.w_entity"] = 0x00;
    fake::constants["ui/eb.w_kind"] = 0x08;
    fake::constants["ui/eb.w_health"] = 0x0c;
    fake::constants["ui/eb.w_max_health"] = 0x10;
    fake::constants["ui/eb.w_smooth_hp"] = 0x14;
    fake::constants["ui/eb.w_level"] = 0x18;
    fake::constants["ui/eb.w_vis_mode"] = 0x20;
    fake::constants["ui/eb.w_has_status"] = 0x24;
    fake::constants["ui/eb.w_fade_ts"] = 0x28;
    fake::constants["ui/eb.w_fade"] = 0x30;
    fake::constants["ui/eb.w_scale"] = 0x34;
    fake::constants["ui/eb.w_canvas_primary"] = 0x40;
    fake::constants["ui/eb.w_canvas_clamped"] = 0x48;
    fake::constants["ui/eb.w_use_clamped"] = 0x50;
    fake::constants["ui/eb.w_keep_vis"] = 0x54;
    fake::constants["ui/eb.w_expired"] = 0x58;
    fake::constants["ui/eb.w_keep_alive"] = 0x5c;

    fake::constants["ui/eb.ui_game_data"] = 0xd0;
    fake::constants["ui/eb.hud_valid"] = 0x38;
    fake::constants["ui/eb.hud_settings"] = 0x120;
    fake::constants["ui/eb.hud_scale"] = 0x24;

    std::memset(g_ui_sys, 0, sizeof(g_ui_sys));
    std::memset(g_frame_ctx, 0, sizeof(g_frame_ctx));
    std::memset(g_game_data, 0, sizeof(g_game_data));

    const uintptr_t sys10 = reinterpret_cast<uintptr_t>(g_ui_sys + 0x10);
    const int64_t now_ns = 2500000000LL;
    std::memcpy(g_ui_sys + 0x10 + 8, &now_ns, 8);
    const float vp[4] = {20.0f, 10.0f, 1920.0f, 1080.0f};
    std::memcpy(g_ui_sys + 0x40, vp, sizeof(vp));
    write_f32(g_ui_sys, 0x50, 1.5f);
    write_f32(g_ui_sys, 0x54, 1280.0f);
    write_f32(g_ui_sys, 0x58, 720.0f);

    g_frame_ctx_ptr = reinterpret_cast<uintptr_t>(g_frame_ctx);
    write_ptr(g_frame_ctx, 0x10, sys10);
    write_ptr(g_frame_ctx, 0xd0, reinterpret_cast<uintptr_t>(g_game_data));
    write_i64(g_game_data, 0x38, 1);         // hud_valid
    write_f32(g_game_data, 0x120 + 0x24, 1.25f);  // hud_scale
}

using RawFrameFn = void (*)(void*, void*);
using RawDoCachedFn = void (*)(void*);

RawFrameFn installed_frame_hook() {
    for (const auto& r : fake::raws) {
        if (r.target == kSymGameUiFrame) {
            if (r.original) *r.original = reinterpret_cast<void*>(&fake_orig_game_ui_frame);
            return reinterpret_cast<RawFrameFn>(r.fn);
        }
    }
    return nullptr;
}

RawDoCachedFn installed_widgets_hook() {
    for (const auto& r : fake::raws) {
        if (r.target == kSymDoCachedWidgets) {
            if (r.original) *r.original = reinterpret_cast<void*>(&fake_orig_do_cached_widgets);
            return reinterpret_cast<RawDoCachedFn>(r.fn);
        }
    }
    return nullptr;
}

void native_enemybars_tests() {
    const auto* T = enemybars_table();
    CHECK(T && T->header.size == sizeof(KilnUiEnemyBarsApi) && T->header.version == KILN_UI_ENEMYBARS_VERSION,
          "enemybars table header valid");

    // 1. Unavailable sigdb feature stops prepare cleanliness
    fake::reset();
    enemybars_reset_for_tests();
    install_sigdb();
    g_open_features.erase("ui.enemy_bars");
    env().feature_open = [](const char* n) { return n && g_open_features.count(n) != 0; };
    {
        KilnUiEnemyBarsStatus st{};
        st.size = sizeof(st);
        CHECK(T->prepare(&st) == KILN_ERR_UNAVAILABLE && st.ready == 0,
              "enemybars prepare reports unavailable when ui.enemy_bars is closed");
        CHECK(std::strstr(st.reason, "ui.enemy_bars") != nullptr,
              "enemybars unavailable reason names ui.enemy_bars");
    }

    // 2. Ready path, hooks install cleanly, invalid argument checks
    fake::reset();
    enemybars_reset_for_tests();
    install_sigdb();
    g_open_features.insert("ui.enemy_bars");
    env().feature_open = [](const char* n) { return n && g_open_features.count(n) != 0; };
    const KilnOwner o1 = fake::owner("combat_rework");
    const KilnOwner o2 = fake::owner("other_ui");
    const KilnOwner dead_owner = fake::owner("gone");
    fake::revoke(dead_owner);

    {
        KilnUiEnemyBarsStatus st{};
        st.size = sizeof(st);
        CHECK(T->prepare(&st) == KILN_OK && st.ready == 1 && st.hidden == 0,
              "enemybars prepare installs hooks and reports ready");
        CHECK(T->hide_entity(o1, 0) == KILN_ERR_INVALID_ARGUMENT, "hide_entity rejects zero entity");
        CHECK(T->set_hidden(dead_owner, 1) == KILN_ERR_REVOKED, "set_hidden rejects revoked owner");
        CHECK(T->copy_live(nullptr, 1, nullptr, nullptr) == KILN_ERR_INVALID_ARGUMENT,
              "copy_live rejects null out_count");
    }

    RawFrameFn hk_frame = installed_frame_hook();
    RawDoCachedFn hk_widgets = installed_widgets_hook();
    CHECK(hk_frame != nullptr && hk_widgets != nullptr, "enemybars raw hooks installed");

    // 3. Global hide suppresses hostile kinds only (without mutating game setting), captures exact anchors while hidden,
    //    exercises call_enemy_bar_alpha + SEH fallback
    static bool alpha_should_fault = false;
    static int alpha_calls = 0;
    env().call_enemy_bar_alpha = [](uintptr_t, uintptr_t, float* out) -> bool {
        ++alpha_calls;
        if (alpha_should_fault) return false;
        *out = 0.75f;
        return true;
    };

    CHECK(T->set_hidden(o1, 1) == KILN_OK, "o1 sets global Hidden");
    CHECK(T->set_hidden(o2, 1) == KILN_OK, "o2 sets global Hidden");
    CHECK(T->set_hidden(o2, 0) == KILN_OK, "o2 clears its Hidden");
    uint32_t hidden_val = 0;
    CHECK(T->get_hidden(&hidden_val) == KILN_OK && hidden_val == 1, "global Hidden still held by o1");

    FakeWidgetBlock w_hostile, w_friendly, w_boss, w_wildlife_clamped, w_offscreen;
    setup_widget(w_hostile, 501, KILN_UI_ENEMYBAR_KIND_HOSTILE, 75, 100, 12, 0, 400.0f, 300.0f, false, 0.8f, 1.0f);
    setup_widget(w_friendly, 502, KILN_UI_ENEMYBAR_KIND_FRIENDLY, 90, 90, 5, 0, 100.0f, 120.0f);
    setup_widget(w_boss, 503, KILN_UI_ENEMYBAR_KIND_BOSS, 1200, 2000, 25, 0, 640.0f, 80.0f);
    setup_widget(w_wildlife_clamped, 504, KILN_UI_ENEMYBAR_KIND_WILDLIFE, 40, 50, 3, 2, 640.0f, 200.0f, true, 1.0f, 2.0f);
    setup_widget(w_offscreen, 505, KILN_UI_ENEMYBAR_KIND_NEUTRAL, 30, 30, 1, 1, 900.0f, 500.0f);

    g_game_hostile_hide = 0;
    g_game_friendly_hide = 0;
    g_frame_widgets = {&w_hostile, &w_friendly, &w_boss, &w_wildlife_clamped, &w_offscreen};

    void* sys10_arg = reinterpret_cast<void*>(g_ui_sys + 0x10);
    hk_frame(sys10_arg, nullptr);
    hk_widgets(nullptr);

    CHECK(g_game_hostile_hide == 0 && g_game_friendly_hide == 0,
          "enemybars never mutates the player's saved game setting byte");
    CHECK(g_gate_traces.size() == 5 &&
              g_gate_traces[0].suppressed &&   // hostile suppressed
              !g_gate_traces[1].suppressed &&  // friendly untouched
              !g_gate_traces[2].suppressed &&  // boss untouched
              g_gate_traces[3].suppressed,     // wildlife suppressed
          "global hide suppresses hostile+wildlife and preserves friendly+boss");

    KilnUiEnemyBarSnapshot snaps[8]{};
    uint32_t snap_count = 0;
    uint64_t frame_num = 0;
    CHECK(T->copy_live(snaps, 8, &snap_count, &frame_num) == KILN_OK, "copy_live succeeds");
    // Hostile (501) and Wildlife (504) appear; offscreen neutral (505, vis_mode=1) excluded; friendly/boss excluded unless hidden.
    CHECK(snap_count == 2 && frame_num == 1, "live publishes hostile+wildlife (excludes offscreen & unhidden friendly/boss)");
    CHECK(snaps[0].entity == 501 && snaps[0].health == 75 && snaps[0].max_health == 100 && snaps[0].level == 12 &&
              (snaps[0].snapshot_flags & KILN_UI_ENEMYBAR_SNAP_HIDDEN_BY_MOD) != 0 &&
              (snaps[0].snapshot_flags & KILN_UI_ENEMYBAR_SNAP_HOSTILE) != 0 &&
              (snaps[0].snapshot_flags & KILN_UI_ENEMYBAR_SNAP_VISIBLE) == 0 &&
              eb_near(snaps[0].canvas_x, 400.0f) && eb_near(snaps[0].canvas_y, 300.0f) &&
              eb_near(snaps[0].screen_x, 20.0f + 400.0f * 1.5f) &&
              eb_near(snaps[0].screen_y, 10.0f + 300.0f * 1.5f) &&
              eb_near(snaps[0].alpha, 0.75f * 0.8f) && eb_near(snaps[0].scale, 1.25f),
          "hostile bar snapshot captures screen/canvas anchor, alpha, scale, health, level while hidden");
    CHECK(snaps[1].entity == 504 && (snaps[1].snapshot_flags & KILN_UI_ENEMYBAR_SNAP_CLAMPED) != 0 &&
              eb_near(snaps[1].screen_x, 20.0f + 640.0f * 1.5f) &&
              eb_near(snaps[1].screen_y, 10.0f + 200.0f * 1.5f) &&
              eb_near(snaps[1].scale, 2.5f),
          "clamped wildlife bar captures clamped pos and hud_scale * entry_scale");

    // 4. SEH fault fallback on ComputeWidgetAlpha latches faulted bit cleanly
    alpha_should_fault = true;
    alpha_calls = 0;
    hk_frame(sys10_arg, nullptr);
    hk_widgets(nullptr);
    CHECK(alpha_calls == 1, "ComputeWidgetAlpha faulted once and isolated further SEH calls");
    CHECK(T->copy_live(snaps, 8, &snap_count, &frame_num) == KILN_OK && snap_count == 2 &&
              eb_near(snaps[0].alpha, 0.8f),
          "ComputeWidgetAlpha fallback computes curve cleanly");

    // 5. Per-entity hide/show refcounting across owners & explicit hide includes friendly in Live;
    //    Boss (kind 2) and non-gated kind 5 bypass EnemyBarGate without UB or mis-hiding.
    FakeWidgetBlock w_unlisted;
    setup_widget(w_unlisted, 506, 5, 60, 60, 4, 0, 200.0f, 220.0f);
    g_frame_widgets = {&w_hostile, &w_friendly, &w_boss, &w_wildlife_clamped, &w_offscreen, &w_unlisted};

    CHECK(T->set_hidden(o1, 0) == KILN_OK, "o1 clears global Hidden");
    CHECK(T->hide_entity(o1, 502) == KILN_OK, "o1 hides entity 502 (friendly)");
    CHECK(T->hide_entity(o1, 501) == KILN_OK, "o1 hides entity 501");
    CHECK(T->hide_entity(o2, 501) == KILN_OK, "o2 hides entity 501");
    CHECK(T->hide_entity(o1, 503) == KILN_OK, "o1 registers hide on boss 503 safely");
    CHECK(T->hide_entity(o1, 506) == KILN_OK, "o1 registers hide on non-gated kind 5 safely");

    // Re-entrant hk_frame test: outer sys10 must survive nested call.
    g_reenter_frame_fn = hk_frame;
    hk_frame(sys10_arg, nullptr);
    hk_widgets(nullptr);
    CHECK(g_gate_traces.size() == 6 && g_gate_traces[0].suppressed && g_gate_traces[1].suppressed &&
              !g_gate_traces[2].suppressed && !g_gate_traces[3].suppressed && !g_gate_traces[5].suppressed,
          "per-entity hide suppresses gated 501+502 only; boss (503) & kind 5 bypass gate safely");
    CHECK(T->copy_live(snaps, 8, &snap_count, &frame_num) == KILN_OK && snap_count == 3 &&
              snaps[0].entity == 501 && snaps[1].entity == 502 && snaps[2].entity == 504 &&
              (snaps[2].snapshot_flags & KILN_UI_ENEMYBAR_SNAP_VISIBLE) != 0,
          "explicitly hidden friendly bar 502 appears in Live and unhidden 504 has VISIBLE flag");

    // 5b. Fallback UiApp -> FrameCtx+0x10 -> sys10 metrics work once and clear on exit without leaking stale metrics.
    hk_widgets(nullptr);
    CHECK(T->copy_live(snaps, 8, &snap_count, &frame_num) == KILN_OK && snap_count == 3 &&
              eb_near(snaps[0].screen_x, 20.0f + 400.0f * 1.5f) &&
              eb_near(snaps[0].screen_y, 10.0f + 300.0f * 1.5f),
          "fallback FrameCtx+0x10 resolves ScreenPosition when GameUiFrame hook is bypassed");
    g_frame_ctx_ptr = 0;
    hk_widgets(nullptr);
    CHECK(T->copy_live(snaps, 8, &snap_count, &frame_num) == KILN_OK && snap_count == 3 &&
              eb_near(snaps[0].screen_x, 0.0f) && eb_near(snaps[0].screen_y, 0.0f),
          "fallback metrics are cleared via RAII guard after hk_widgets returns");
    g_frame_ctx_ptr = reinterpret_cast<uintptr_t>(g_frame_ctx);

    CHECK(T->show_entity(o1, 501) == KILN_OK, "o1 show_entity on 501");
    uint32_t ent_hidden = 0;
    CHECK(T->is_entity_hidden(501, &ent_hidden) == KILN_OK && ent_hidden == 1,
          "501 stays hidden while o2 holds ref");
    fake::revoke(o2);
    CHECK(T->is_entity_hidden(501, &ent_hidden) == KILN_OK && ent_hidden == 0,
          "retiring o2 un-hides 501");
    CHECK(T->is_entity_hidden(502, &ent_hidden) == KILN_OK && ent_hidden == 1,
          "o1 still holds 502");

    // 6. World event clears per-entity holds and Live buffer while preserving global Hidden
    CHECK(T->set_hidden(o1, 1) == KILN_OK, "o1 re-sets global Hidden before world stop");
    KilnWorldEvent we{};
    we.kind = KILN_WORLD_CLIENT;
    we.event = KILN_WORLD_STOPPING;
    enemybars_world_event(&we, nullptr);
    CHECK(T->get_hidden(&hidden_val) == KILN_OK && hidden_val == 1,
          "client world stop keeps global Hidden");
    CHECK(T->is_entity_hidden(502, &ent_hidden) == KILN_OK && ent_hidden == 0,
          "client world stop clears per-entity holds");
    CHECK(T->copy_live(snaps, 8, &snap_count, &frame_num) == KILN_OK && snap_count == 0,
          "client world stop clears live buffer");

    fake::revoke(o1);
    CHECK(T->get_hidden(&hidden_val) == KILN_OK && hidden_val == 0,
          "retiring o1 reverts global Hidden");

    enemybars_reset_for_tests();
    g_open_features.erase("ui.enemy_bars");

    // Clearing global Hidden succeeds without triggering hook preparation when unavailable.
    CHECK(T->set_hidden(0, 0) == KILN_OK, "set_hidden(0) succeeds cleanly when unavailable");
    CHECK(T->set_hidden(0, 1) == KILN_ERR_UNAVAILABLE, "set_hidden(1) fails closed when unavailable");
}

}  // namespace ebtest
