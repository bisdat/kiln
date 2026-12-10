// SPDX-License-Identifier: MIT
// Pure unit tests for kiln.ui.enemybars rules without the game (src/services/ui_enemybars_core.h).
#include "ui_enemybars_core.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <vector>

namespace eb = kiln::ui::enemybars;

static int g_failed = 0;

#define CHECK(cond, msg)                                                         \
    do {                                                                         \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg)); \
            ++g_failed;                                                          \
        }                                                                        \
    } while (0)

static bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

static eb::Layout sample_layout() {
    eb::Layout l;
    l.sys_frame_arg = 0x10;
    l.sys_viewport = 0x40;
    l.sys_ppu = 0x50;
    l.sys_canvas_w = 0x54;
    l.sys_canvas_h = 0x58;
    l.cache_count = 0x10;
    l.setting_friendly = 0x33fc9;
    l.setting_hostile = 0x33fc7;
    l.draw_bias = -0x200;
    l.w_entity = 0x00;
    l.w_kind = 0x08;
    l.w_health = 0x0c;
    l.w_max_health = 0x10;
    l.w_smooth_hp = 0x14;
    l.w_level = 0x18;
    l.w_vis_mode = 0x20;
    l.w_has_status = 0x24;
    l.w_fade_ts = 0x28;
    l.w_fade = 0x30;
    l.w_scale = 0x34;
    l.w_canvas_primary = 0x40;
    l.w_canvas_clamped = 0x48;
    l.w_use_clamped = 0x50;
    l.w_keep_vis = 0x54;
    l.w_expired = 0x58;
    l.w_keep_alive = 0x5c;
    l.ui_game_data = 0xd0;
    l.hud_valid = 0x38;
    l.hud_settings = 0x33d00;
    l.hud_scale = 0x24;
    return l;
}

int main() {
    {
        const auto l = sample_layout();
        CHECK(eb::layout_fits(l), "valid layout fits");
        auto bad = l;
        bad.draw_bias = 0;
        CHECK(!eb::layout_fits(bad), "layout rejects non-negative draw_bias");
        bad = l;
        bad.sys_frame_arg = 0;
        CHECK(!eb::layout_fits(bad), "layout rejects zero sys_frame_arg");
        bad = l;
        bad.w_health = 0;
        CHECK(!eb::layout_fits(bad), "layout rejects zero w_health");
        bad = l;
        bad.ui_game_data = -1;
        CHECK(!eb::layout_fits(bad), "layout rejects negative ui_game_data");
    }

    {
        CHECK(eb::is_hostile_kind(KILN_UI_ENEMYBAR_KIND_HOSTILE), "kind 1 hostile");
        CHECK(eb::is_hostile_kind(KILN_UI_ENEMYBAR_KIND_NEUTRAL), "kind 3 neutral");
        CHECK(eb::is_hostile_kind(KILN_UI_ENEMYBAR_KIND_WILDLIFE), "kind 7 wildlife");
        CHECK(!eb::is_hostile_kind(KILN_UI_ENEMYBAR_KIND_FRIENDLY), "kind 0 friendly not hostile");
        CHECK(!eb::is_hostile_kind(KILN_UI_ENEMYBAR_KIND_BOSS), "kind 2 boss not hostile");
        CHECK(!eb::is_hostile_kind(KILN_UI_ENEMYBAR_KIND_PACIFIED), "kind 4 pacified not hostile");
        CHECK(!eb::is_hostile_kind(KILN_UI_ENEMYBAR_KIND_TAMED), "kind 6 tamed not hostile");
    }

    {
        eb::FrameMetrics m{true, 20.0f, 10.0f, 1.5f};
        float sx = -1.0f, sy = -1.0f;
        CHECK(eb::compute_screen_pos(m, 400.0f, 200.0f, &sx, &sy), "screen pos valid");
        CHECK(near(sx, 620.0f) && near(sy, 310.0f), "screen pos linear transform");

        m.valid = false;
        CHECK(!eb::compute_screen_pos(m, 400.0f, 200.0f, &sx, &sy), "invalid metrics returns false");
        CHECK(near(sx, 0.0f) && near(sy, 0.0f), "invalid metrics clears to 0,0");

        m.valid = true;
        m.ppu = 0.01f;
        CHECK(!eb::compute_screen_pos(m, 400.0f, 200.0f, &sx, &sy), "out-of-bounds ppu rejected");
    }

    {
        const int64_t ts = 1000000000LL;
        CHECK(near(eb::compute_widget_alpha(1, 0, 0, 0, ts, ts, 1.0f), 0.0f), "vis_mode 1 is zero");
        CHECK(near(eb::compute_widget_alpha(2, 0, 0, 0, ts, ts, 0.6f), 0.6f), "vis_mode 2 no status uses fade_mul");
        CHECK(near(eb::compute_widget_alpha(0, 0, 1, 0, ts, ts, 1.0f), 0.0f), "keep_vis suppresses vis_mode 0");
        CHECK(near(eb::compute_widget_alpha(0, 0, 0, 0, ts, ts + 1000000000LL, 0.8f), 0.8f),
              "within 1.5s hold preserves full fade_mul");
        const float mid = eb::compute_widget_alpha(0, 0, 0, 0, ts, ts + eb::kFadeHoldNs + 350000000LL, 1.0f);
        CHECK(near(mid, 1.0f - 0.0625f), "midpoint quartic fade t=0.5 -> 1 - 0.5^4");
        const float ended = eb::compute_widget_alpha(0, 0, 0, 0, ts, ts + eb::kFadeHoldNs + 800000000LL, 1.0f);
        CHECK(near(ended, 0.0f), "after 0.7s fade alpha reaches 0");
    }

    {
        eb::HideRegistry reg;
        const KilnOwner modA = 10;
        const KilnOwner modB = 20;

        CHECK(!reg.is_global_hidden(), "initial global hidden false");
        reg.set_global(modA, true);
        reg.set_global(modB, true);
        reg.set_global(modB, false);
        CHECK(reg.is_global_hidden(), "mod A keeps global hidden after mod B clears");

        reg.hide_entity(modA, 100);
        reg.hide_entity(modA, 100);  // duplicate hold ignored
        reg.hide_entity(modA, 101);
        reg.hide_entity(modB, 101);
        reg.hide_entity(modB, 102);
        CHECK(reg.hidden_entity_count() == 3, "three distinct entities hidden");

        reg.retire_owner(modA);
        CHECK(!reg.is_global_hidden(), "retire mod A clears global hidden");
        CHECK(!reg.is_entity_hidden(100), "retire mod A clears exclusive entity 100");
        CHECK(reg.is_entity_hidden(101), "shared entity 101 remains hidden for mod B");
        CHECK(reg.is_entity_hidden(102), "mod B entity 102 remains hidden");

        reg.show_entity(modB, 101);
        CHECK(!reg.is_entity_hidden(101), "mod B show removes last refcount on 101");

        reg.set_global(modB, true);
        reg.clear_world_entities();
        CHECK(reg.is_global_hidden(), "world reset keeps global Hidden");
        CHECK(!reg.is_entity_hidden(102), "world reset clears per-entity holds");
        CHECK(reg.hidden_entity_count() == 0, "world reset leaves 0 hidden entities");

        reg.hide_entity(modB, 200);
        eb::FrameHideFilter filter;
        reg.snapshot_for_frame(&filter);
        CHECK(filter.should_hide(KILN_UI_ENEMYBAR_KIND_HOSTILE, 999), "global hides hostile");
        CHECK(filter.should_hide(KILN_UI_ENEMYBAR_KIND_NEUTRAL, 999), "global hides neutral");
        CHECK(filter.should_hide(KILN_UI_ENEMYBAR_KIND_WILDLIFE, 999), "global hides wildlife");
        CHECK(!filter.should_hide(KILN_UI_ENEMYBAR_KIND_FRIENDLY, 999), "global does not hide friendly");
        CHECK(!filter.should_hide(KILN_UI_ENEMYBAR_KIND_BOSS, 999), "global does not hide boss");
        CHECK(filter.should_hide(KILN_UI_ENEMYBAR_KIND_FRIENDLY, 200), "per-entity hides even non-hostile entity");
        CHECK(filter.should_hide(KILN_UI_ENEMYBAR_KIND_BOSS, 200), "per-entity hides matching boss entity");

        reg.clear_entities(modB);
        CHECK(reg.is_global_hidden(), "clear_entities leaves global Hidden intact");
        CHECK(!reg.is_entity_hidden(200), "clear_entities removes mod B per-entity hold");
    }

    {
        eb::LiveBuffer live;
        std::vector<KilnUiEnemyBarSnapshot> batch(KILN_UI_ENEMYBARS_LIVE_MAX + 5);
        for (size_t i = 0; i < batch.size(); ++i) {
            batch[i].size = sizeof(KilnUiEnemyBarSnapshot);
            batch[i].entity = static_cast<KilnEntity>(1000 + i);
        }
        live.commit(batch);
        CHECK(live.count() == KILN_UI_ENEMYBARS_LIVE_MAX, "live caps commit at LIVE_MAX");
        CHECK(live.frame() == 1, "first commit advances frame to 1");

        KilnUiEnemyBarSnapshot out[4]{};
        uint32_t total = 0;
        uint64_t frame = 0;
        live.copy_to(out, 4, &total, &frame);
        CHECK(total == KILN_UI_ENEMYBARS_LIVE_MAX, "copy_to reports total available");
        CHECK(frame == 1, "copy_to returns latest frame");
        CHECK(out[0].entity == 1000 && out[3].entity == 1003, "copy_to fills caller buffer in order");

        batch.clear();
        live.commit(batch);
        CHECK(live.count() == 0 && live.frame() == 2, "empty frame clears live immediately and increments frame");
    }

    if (g_failed) {
        std::fprintf(stderr, "ui_enemybars_test: %d failed\n", g_failed);
        return 1;
    }
    std::printf("ui_enemybars_test: passed\n");
    return 0;
}
