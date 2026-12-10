// SPDX-License-Identifier: MIT
// Pure unit tests for kiln.ui.damagenumbers rules without the game (src/services/ui_damagenumbers_core.h).
#include "ui_damagenumbers_core.h"

#include <cmath>
#include <cstdio>
#include <cstring>

namespace dn = kiln::uivalues::damagenumbers;

static int g_failed = 0;

#define CHECK(cond, msg)                                                           \
    do {                                                                           \
        if (!(cond)) {                                                             \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, (msg));   \
            ++g_failed;                                                            \
        }                                                                          \
    } while (0)

static bool near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

static dn::Layout sample_layout() {
    dn::Layout l;
    l.setting_show = 0x2b8;
    l.entry_id = 0xf8;
    l.parent_pos = 0x38;
    l.anim_state = -0x50;
    l.spread_x = 0x28;
    l.anim_x = -0x38;
    l.anim_y = -0x34;
    l.anim_immune = -0x30;
    l.anim_scale = 0x4;
    l.anim_alpha = 0xc;
    l.anim_alpha_imm_rbp = -0x40;
    l.draw_params = -0x70;
    l.text_buf = -0x70;
    l.text_obj = 0x80;
    l.imm_view = 0x70;
    l.imm_text_obj = 0xe0;
    l.obj_color = 0xb0;
    l.obj_color2 = 0xb8;
    l.obj_flags = 0x90;
    l.obj_flags2 = 0x92;
    l.obj_bits = 0xd4;
    l.color_bit = 1;
    l.color_flag = 0x40;
    l.sys_frame_arg = 0x10;
    l.sys_viewport = 0x40;
    l.sys_ppu = 0x50;
    l.sys_canvas_w = 0x54;
    l.sys_canvas_h = 0x58;
    l.norm_duration_ns = 1100000000LL;
    l.imm_duration_ns = 650000000LL;
    l.target_labels = 0x228;
    l.inst_healthbar = 0x54;
    l.inst_labels_stride = 8;
    l.lbl_text_obj = 0x10;
    l.lbl_view = 0x70;
    l.lbl_fnv = -0x80;
    l.hit_size = 0xf8;
    l.hit_position = 108;
    l.hit_root_source = 144;
    l.hit_target = 148;
    l.hit_flags = 152;
    l.hit_root_target = 160;
    l.hit_source = 164;
    l.hit_health_change = 188;
    l.hit_impact = 212;
    l.hit_weapon_cat = 216;
    l.hit_damage_types = 220;
    l.hit_attack_cat = 223;
    l.hit_reaction = 224;
    return l;
}

int main() {
    {
        const auto l = sample_layout();
        CHECK(dn::layout_fits(l), "valid layout fits");
        auto bad = l;
        bad.hit_size = 0xf0;
        CHECK(!dn::layout_fits(bad), "layout rejects hit_size != entry_id");
        bad = l;
        bad.norm_duration_ns = 0;
        CHECK(!dn::layout_fits(bad), "layout rejects non-positive duration");
        bad = l;
        bad.obj_color = 0x200;
        CHECK(!dn::layout_fits(bad), "layout rejects out-of-range text object offset");
        bad = l;
        bad.obj_color2 = l.obj_color;
        CHECK(!dn::layout_fits(bad), "layout rejects overlapping obj_color2");
        bad = l;
        bad.obj_color2 = l.obj_color + 2;
        CHECK(!dn::layout_fits(bad), "layout rejects partially overlapping obj_color2");
        bad = l;
        bad.inst_labels_stride = 4;
        CHECK(!dn::layout_fits(bad), "layout rejects inst_labels_stride != 8");
        bad = l;
        bad.target_labels = 0;
        CHECK(!dn::layout_fits(bad), "layout rejects non-positive target_labels");
        bad = l;
        bad.lbl_view = 0x400;
        CHECK(!dn::layout_fits(bad), "layout rejects out-of-range lbl_view");
        bad = l;
        bad.sys_canvas_w = dn::kMaxSysSpan - 2;
        CHECK(!dn::layout_fits(bad), "layout rejects sys_canvas_w overflowing kMaxSysSpan");
        bad = l;
        bad.sys_canvas_h = dn::kMaxSysSpan - 2;
        CHECK(!dn::layout_fits(bad), "layout rejects sys_canvas_h overflowing kMaxSysSpan");
    }

    {
        // FNV-1a 64 matches signed-byte convention (empty and multi-byte UTF-8 negative char values)
        CHECK(dn::fnv64("", 0) == 0xcbf29ce484222325ull, "empty FNV-1a matches basis");
        const char utf8[] = "\xC3\xA4";
        const uint64_t expected = ((0xcbf29ce484222325ull ^ static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(utf8[0])))) *
                                   0x100000001b3ull ^
                                   static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(utf8[1])))) *
                                  0x100000001b3ull;
        CHECK(dn::fnv64(utf8, 2) == expected, "signed-byte FNV-1a matches for high-bit UTF-8");
        CHECK(dn::valid_utf8("123 Crit!", 9), "valid ASCII");
        CHECK(dn::valid_utf8("123 \xE2\x9A\x94", 7), "valid multi-byte UTF-8");
        CHECK(!dn::valid_utf8("ab\0cd", 5), "reject embedded NUL");
        CHECK(!dn::valid_utf8("\xFF\xFE", 2), "reject invalid UTF-8");
        CHECK(!dn::valid_utf8("\xC0\xAF", 2), "reject overlong UTF-8");
    }

    {
        // Instance keys distinguish HitEvent (even, non-zero) and ResourceChangeEvent (odd, non-zero)
        const uint64_t k1 = dn::synthesize_id(1, 1000, 42, -10, 0);
        const uint64_t k2 = dn::synthesize_id(2, 1000, 42, -10, 0);
        const uint64_t r1 = dn::synthesize_id(0, 1000, 42, 15, 0x4000);
        const uint64_t r2 = dn::synthesize_id(0, 2000, 42, 15, 0x4000);
        CHECK(k1 != 0 && (k1 & 1u) == 0 && k1 != k2, "HitEvent ids are distinct even non-zero");
        CHECK(r1 != 0 && (r1 & 1u) == 1 && r1 != r2 && r1 != k1, "ResourceChange ids are distinct odd non-zero");
    }

    {
        // Color conversion 0xRRGGBBAA -> ABGR (preserving straight alpha for fill & outline without clobbering float +4)
        const uint32_t abgr = dn::rgba_to_abgr(0x11223380u);
        CHECK(abgr == 0x80332211u, "RGBA 0x11223380 converts to ABGR 0x80332211");
        uint8_t text_obj[0x100]{};
        const auto l = sample_layout();
        const float one = 1.0f;
        const uint32_t black = 0xFF000000u;
        std::memcpy(text_obj + l.obj_color + 4, &one, 4);
        std::memcpy(text_obj + l.obj_color2, &black, 4);
        std::memcpy(text_obj + l.obj_color2 + 4, &one, 4);
        text_obj[l.obj_flags2] = 0xAA;
        text_obj[l.obj_flags2 + 1] = 0x55;
        dn::apply_text_color_to_object(text_obj, l, abgr);
        CHECK((text_obj[l.obj_bits] & (l.color_bit | 2u)) == (l.color_bit | 2u),
              "color_bit and color2 bit set when alpha < 255");
        uint16_t fl = 0, fl2 = 0;
        uint32_t c1 = 0, c2 = 0;
        float s1 = 0.0f, s2 = 0.0f;
        std::memcpy(&fl, text_obj + l.obj_flags, 2);
        std::memcpy(&fl2, text_obj + l.obj_flags2, 2);
        std::memcpy(&c1, text_obj + l.obj_color, 4);
        std::memcpy(&s1, text_obj + l.obj_color + 4, 4);
        std::memcpy(&c2, text_obj + l.obj_color2, 4);
        std::memcpy(&s2, text_obj + l.obj_color2 + 4, 4);
        CHECK((fl & l.color_flag) == l.color_flag, "color_flag set");
        CHECK(fl2 == 0, "flags2 cleared");
        CHECK(c1 == 0x80332211u && near(s1, 1.0f), "color updated without clobbering float 1.0f multiplier");
        CHECK(c2 == 0x80000000u && near(s2, 1.0f), "outline color2 alpha scaled from 0xFF without clobbering float 1.0f");

        // Partially faded outline (e.g. animated label glow) scales proportionally rather than overwriting alpha
        const uint32_t semi_outline = 0x80112233u;
        std::memcpy(text_obj + l.obj_color2, &semi_outline, 4);
        dn::apply_text_color_to_object(text_obj, l, abgr);
        std::memcpy(&c2, text_obj + l.obj_color2, 4);
        CHECK(c2 == 0x40112233u, "semi-transparent outline alpha (0x80 * 0x80 / 255 -> 0x40) scales proportionally");

        // Fully faded outline (alpha 0x00) stays transparent rather than being resurrected by semi-transparent fill
        const uint32_t faded_outline = 0x00112233u;
        std::memcpy(text_obj + l.obj_color2, &faded_outline, 4);
        dn::apply_text_color_to_object(text_obj, l, abgr);
        std::memcpy(&c2, text_obj + l.obj_color2, 4);
        CHECK(c2 == 0x00112233u, "faded-out outline (alpha 0x00) stays transparent when fill alpha < 255");
    }

    {
        // Sanitize edit: valid edit vs invalid UTF-8 vs clamp
        KilnUiDamageNumberEdit e{};
        e.size = sizeof e;
        e.edit_flags = KILN_UI_DMG_EDIT_TEXT | KILN_UI_DMG_EDIT_COLOR;
        e.rgba = 0xFF8040C0u;
        e.text_len = 4;
        std::memcpy(e.text, "CRIT", 4);
        dn::Decision d{};
        dn::sanitize_edit(e, &d);
        CHECK((d.edit_flags & KILN_UI_DMG_EDIT_TEXT) != 0 && d.text_len == 4, "valid edit text accepted");
        CHECK(std::strcmp(d.text, "CRIT") == 0, "NUL-terminated text copied");
        CHECK((d.edit_flags & KILN_UI_DMG_EDIT_COLOR) != 0 && d.rgba == 0xFF8040C0u, "color accepted");
        CHECK(d.abgr == 0xC04080FFu && d.color_alpha == 0xC0u, "abgr and alpha extracted");

        e.text[0] = static_cast<char>(0xFF);
        dn::Decision bad{};
        dn::sanitize_edit(e, &bad);
        CHECK((bad.edit_flags & KILN_UI_DMG_EDIT_TEXT) == 0, "invalid UTF-8 drops EDIT_TEXT flag safely");
        CHECK((bad.edit_flags & KILN_UI_DMG_EDIT_COLOR) != 0, "color flag preserved when text invalid");

        // v1 edit size ignores v2 label fields; v2 edit size validates label text/color/hide
        KilnUiDamageNumberEdit v1{};
        v1.size = KILN_UI_DAMAGENUMBER_EDIT_V1_SIZE;
        v1.edit_flags = KILN_UI_DMG_EDIT_HIDE | KILN_UI_DMG_EDIT_HIDE_LABELS;
        v1.label_hide_mask = 0x1Fu;
        dn::Decision d1{};
        dn::sanitize_edit(v1, &d1);
        CHECK(d1.hide && !d1.hide_labels && d1.label_hide_mask == 0,
              "v1 edit ignores HIDE_LABELS and label masks");

        KilnUiDamageNumberEdit v2{};
        v2.size = sizeof v2;
        v2.edit_flags = KILN_UI_DMG_EDIT_HIDE_LABELS;
        v2.label_hide_mask = 1u << KILN_UI_DMG_LABEL_EFFECTIVE;
        v2.label_text_mask = (1u << KILN_UI_DMG_LABEL_CRITICAL) | (1u << KILN_UI_DMG_LABEL_BACKSTAB);
        v2.label_color_mask = 1u << KILN_UI_DMG_LABEL_CRITICAL;
        v2.label_rgba[KILN_UI_DMG_LABEL_CRITICAL] = 0x11223380u;
        v2.label_text_len[KILN_UI_DMG_LABEL_CRITICAL] = 4;
        std::memcpy(v2.label_text[KILN_UI_DMG_LABEL_CRITICAL], "MEGA", 4);
        v2.label_text_len[KILN_UI_DMG_LABEL_BACKSTAB] = 2;
        v2.label_text[KILN_UI_DMG_LABEL_BACKSTAB][0] = static_cast<char>(0xFF);
        v2.label_text[KILN_UI_DMG_LABEL_BACKSTAB][1] = 'x';
        dn::Decision d2{};
        dn::sanitize_edit(v2, &d2);
        CHECK(d2.hide_labels && (d2.label_hide_mask & (1u << KILN_UI_DMG_LABEL_EFFECTIVE)) != 0,
              "v2 edit preserves HIDE_LABELS and label_hide_mask");
        CHECK(d2.labels[KILN_UI_DMG_LABEL_CRITICAL].has_text &&
                  std::strcmp(d2.labels[KILN_UI_DMG_LABEL_CRITICAL].text, "MEGA") == 0 &&
                  d2.labels[KILN_UI_DMG_LABEL_CRITICAL].abgr == 0x80332211u,
              "v2 valid label text and ABGR color accepted");
        CHECK(!d2.labels[KILN_UI_DMG_LABEL_BACKSTAB].has_text &&
                  (d2.label_text_mask & (1u << KILN_UI_DMG_LABEL_BACKSTAB)) == 0,
              "v2 invalid label UTF-8 drops only that slot");
    }

    {
        // LabelOverrideMap timestamp matching, clear_slot, bounding and epoch
        dn::LabelOverrideMap lmap;
        dn::LabelOverride lo{};
        lo.has_text = true;
        lo.text_len = 3;
        std::memcpy(lo.text, "WOW", 4);
        lo.text_fnv = dn::fnv64("WOW", 3);
        lmap.upsert(0x5000, 0, 1111, 10, 1, lo);
        CHECK(lmap.find(0x5000, 0, 1111, 12, 1) != nullptr, "label override found on matching timestamp");
        CHECK(lmap.find(0x5000, 0, 2222, 12, 1) == nullptr, "label override rejects mismatched timestamp");
        lmap.clear_slot(0x5000, 0, 1);
        CHECK(lmap.find(0x5000, 0, 1111, 12, 1) == nullptr, "clear_slot removes override");
        for (uint64_t i = 0; i < 600; ++i) {
            lmap.upsert(0x6000 + i * 8, 0, 100, i + 1, 1, lo);
        }
        CHECK(lmap.size() <= dn::kMaxCachedDecisions, "label override map stays bounded");
        lmap.prune(1000, 1);
        CHECK(lmap.size() == 0, "stale label overrides pruned");
        lmap.upsert(0x7000, 1, 555, 1001, 1, lo);
        CHECK(lmap.find(0x7000, 1, 555, 1001, 2) == nullptr && lmap.size() == 0, "epoch bump clears label overrides");
    }

    {
        // Screen position & animation timing
        float sx = 0, sy = 0;
        dn::compute_screen_pos(960.0f, 540.0f, 120.0f, 60.0f, 1.5f, true, &sx, &sy);
        CHECK(near(sx, 120.0f + 960.0f * 1.5f) && near(sy, 60.0f + 540.0f * 1.5f), "screen pixel projection");
        dn::compute_screen_pos(960.0f, 540.0f, 120.0f, 60.0f, 1.5f, false, &sx, &sy);
        CHECK(near(sx, 0.0f) && near(sy, 0.0f), "invalid metrics yields 0,0 screen pos");

        float age = -1.0f, dur = 0.0f;
        dn::compute_timing(1500000000LL, 1000000000LL, 1100000000LL, &age, &dur);
        CHECK(near(age, 0.5f) && near(dur, 1.1f), "normal timing calculation");
        dn::compute_timing(5000000000LL, 1000000000LL, 1100000000LL, &age, &dur);
        CHECK(near(age, 1.1f), "age clamped at duration");
        dn::compute_timing(900000000LL, 1000000000LL, 1100000000LL, &age, &dur);
        CHECK(near(age, 0.0f), "age clamped at 0");
    }

    {
        // Decision cache eviction & pruning
        dn::DecisionCache cache;
        for (uint64_t i = 1; i <= 600; ++i) {
            dn::Decision d{};
            d.id = i * 2;
            d.last_seen_frame = i;
            d.epoch = 1;
            cache.upsert(d, 1);
        }
        CHECK(cache.size() <= dn::kMaxCachedDecisions, "decision cache stays bounded");
        CHECK(cache.find(1200, 600, 1) != nullptr, "recent decision retained");
        cache.prune(1000, 1);
        CHECK(cache.size() == 0, "stale decisions pruned");
        dn::Decision fresh{};
        fresh.id = 88;
        fresh.last_seen_frame = 1001;
        fresh.epoch = 1;
        cache.upsert(fresh, 1);
        CHECK(cache.find(88, 1001, 2) == nullptr && cache.size() == 0, "epoch mismatch invalidates cache");
    }

    {
        // LiveBuffer staging and snapshot copy
        dn::LiveBuffer buf;
        buf.begin_frame(10);
        for (uint32_t i = 0; i < KILN_UI_DAMAGENUMBERS_LIVE_MAX + 10; ++i) {
            KilnUiDamageNumberSnapshot s{};
            s.size = sizeof s;
            s.id = (i + 1) * 2;
            buf.push_staged(s);
        }
        buf.commit_frame(10);
        KilnUiDamageNumberSnapshot out[KILN_UI_DAMAGENUMBERS_LIVE_MAX]{};
        uint32_t total = 0;
        uint64_t frame = 0;
        buf.copy(out, 4, &total, &frame);
        CHECK(total == KILN_UI_DAMAGENUMBERS_LIVE_MAX && frame == 10 && out[0].id == 2 && out[3].id == 8,
              "live buffer caps at LIVE_MAX and reports frame/count cleanly");
        buf.reset();
        buf.copy(nullptr, 0, &total, &frame);
        CHECK(total == 0, "reset clears committed live snapshots");
    }

    if (g_failed) {
        std::fprintf(stderr, "ui_damagenumbers_test: %d failed\n", g_failed);
        return 1;
    }
    std::printf("ui_damagenumbers_test: passed\n");
    return 0;
}
