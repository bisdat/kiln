// SPDX-License-Identifier: MIT
// Pure logic of kiln.ui.damagenumbers (abi/services/kiln_ui_damagenumbers.h; ui_native_damagenumbers.cpp gives it the
// game): sigdb/type layout validation, UTF-8 / FNV-1a 64 text helpers, instance-key synthesis, RGBA->ABGR conversion,
// coordinate/timing math, bounded per-number decision cache, and double-buffered live snapshot storage. Zero Windows
// APIs or game globals so native/core/tests/ui_damagenumbers_test.cpp runs it under ASan/UBSan.
#ifndef KILN_UI_DAMAGENUMBERS_CORE_H
#define KILN_UI_DAMAGENUMBERS_CORE_H

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <vector>

#include "services/kiln_ui_damagenumbers.h"

namespace kiln::uivalues::damagenumbers {

// kiln-game-value: not a game value: Kiln cache and text-validation bounds (not game offsets)
inline constexpr size_t kMaxCachedDecisions = 512;
// kiln-game-value: not a game value: frames to retain unseen decisions in case a number leaves/re-enters view
inline constexpr uint64_t kDecisionStaleFrames = 240;
// kiln-game-value: not a game value: FNV-1a 64-bit standard offset basis and prime
inline constexpr uint64_t kFnvBasis = 0xcbf29ce484222325ull;
// kiln-game-value: not a game value: FNV-1a 64-bit standard prime
inline constexpr uint64_t kFnvPrime = 0x100000001b3ull;
// kiln-game-value: not a game value: upper bound sanity check on resolved NativeTextLine / UiSystem offsets
inline constexpr int64_t kMaxObjSpan = 0x1ff;
// kiln-game-value: not a game value: upper bound sanity check on UiSystem offsets
inline constexpr int64_t kMaxSysSpan = 0x200;
// kiln-game-value: not a game value: upper bound sanity check on stack displacement offsets
inline constexpr int64_t kMaxStackSpan = 0x400;

struct Layout {
    // sigdb ui/dmg.* and ui/dmgval.*
    int64_t setting_show = 0;
    int64_t entry_id = 0;
    int64_t parent_pos = 0;
    int64_t anim_state = 0;
    int64_t spread_x = 0;
    int64_t anim_x = 0;
    int64_t anim_y = 0;
    int64_t anim_immune = 0;
    int64_t anim_scale = 0;
    int64_t anim_alpha = 0;
    int64_t anim_alpha_imm_rbp = 0;
    int64_t draw_params = 0;
    int64_t text_buf = 0;
    int64_t text_obj = 0;
    int64_t imm_view = 0;
    int64_t imm_text_obj = 0;

    // sigdb NativeTextLine object offsets relative to ui/footer.text + bit/flag masks
    int64_t obj_color = 0;
    int64_t obj_color2 = 0;
    int64_t obj_flags = 0;
    int64_t obj_flags2 = 0;
    int64_t obj_bits = 0;
    uint8_t color_bit = 0;
    uint16_t color_flag = 0;

    // sigdb UiSystem offsets
    int64_t sys_frame_arg = 0;
    int64_t sys_viewport = 0;
    int64_t sys_ppu = 0;
    int64_t sys_canvas_w = 0;
    int64_t sys_canvas_h = 0;

    // sigdb DmgAnimEval phase sums (nanoseconds)
    int64_t norm_duration_ns = 0;
    int64_t imm_duration_ns = 0;

    // sigdb DrawDamageNumber / DrawDamageLabels label offsets
    int64_t target_labels = 0;
    int64_t inst_healthbar = 0;
    int64_t inst_labels_stride = 0;
    int64_t lbl_text_obj = 0;
    int64_t lbl_view = 0;
    int64_t lbl_fnv = 0;

    // kiln.types keen::ecs::BaseHitEvent + keen::ecs::HitEvent field offsets
    uint32_t hit_size = 0;
    uint64_t hit_position = 0;
    uint64_t hit_root_source = 0;
    uint64_t hit_target = 0;
    uint64_t hit_flags = 0;
    uint64_t hit_root_target = 0;
    uint64_t hit_source = 0;
    uint64_t hit_health_change = 0;
    uint64_t hit_impact = 0;
    uint64_t hit_weapon_cat = 0;
    uint64_t hit_damage_types = 0;
    uint64_t hit_attack_cat = 0;
    uint64_t hit_reaction = 0;
};

inline bool layout_fits(const Layout& l) {
    if (l.setting_show <= 0 || l.entry_id <= 0 || l.hit_size != static_cast<uint32_t>(l.entry_id)) return false;
    if (l.parent_pos < 0 || l.parent_pos + 8 > kMaxStackSpan) return false;
    if (l.anim_state < -kMaxStackSpan || l.anim_state >= kMaxStackSpan) return false;
    if (l.anim_x < -kMaxStackSpan || l.anim_x >= kMaxStackSpan) return false;
    if (l.anim_y < -kMaxStackSpan || l.anim_y >= kMaxStackSpan) return false;
    if (l.anim_immune < -kMaxStackSpan || l.anim_immune >= kMaxStackSpan) return false;
    if (l.anim_x - l.anim_state < 0 || l.anim_x - l.anim_state + 4 > 0x40) return false;
    if (l.anim_y - l.anim_state < 0 || l.anim_y - l.anim_state + 4 > 0x40) return false;
    if (l.anim_immune - l.anim_state < 0 || l.anim_immune - l.anim_state >= 0x40) return false;
    if (l.anim_scale < 0 || l.anim_scale + 4 > 0x40) return false;
    if (l.anim_alpha < 0 || l.anim_alpha + 4 > 0x40) return false;
    if (l.anim_alpha_imm_rbp - l.anim_state < 0 || l.anim_alpha_imm_rbp - l.anim_state + 4 > 0x40) return false;
    if (l.draw_params < -kMaxStackSpan || l.draw_params >= kMaxStackSpan) return false;
    if (l.text_buf < -kMaxStackSpan || l.text_buf >= kMaxStackSpan) return false;
    if (l.text_obj < 0 || l.text_obj >= kMaxStackSpan) return false;
    if (l.imm_view < 0 || l.imm_view + 24 > kMaxStackSpan) return false;
    if (l.imm_text_obj < 0 || l.imm_text_obj >= kMaxStackSpan) return false;
    if (l.obj_color < 0 || l.obj_color + 4 > kMaxObjSpan) return false;
    if (l.obj_color2 < 0 || l.obj_color2 + 4 > kMaxObjSpan) return false;
    if (l.obj_color2 < l.obj_color + 4 && l.obj_color < l.obj_color2 + 4) return false;
    if (l.obj_flags < 0 || l.obj_flags + 2 > kMaxObjSpan) return false;
    if (l.obj_flags2 < 0 || l.obj_flags2 + 2 > kMaxObjSpan) return false;
    if (l.obj_bits < 0 || l.obj_bits >= kMaxObjSpan) return false;
    if (l.color_bit == 0 || l.color_flag == 0) return false;
    if (l.sys_frame_arg <= 0 || l.sys_viewport < 0 || l.sys_viewport + 16 > kMaxSysSpan) return false;
    if (l.sys_ppu < 0 || l.sys_ppu + 4 > kMaxSysSpan || l.sys_canvas_w < 0 || l.sys_canvas_w + 4 > kMaxSysSpan ||
        l.sys_canvas_h < 0 || l.sys_canvas_h + 4 > kMaxSysSpan)
        return false;
    if (l.norm_duration_ns <= 0 || l.imm_duration_ns <= 0) return false;
    if (l.target_labels <= 0 || l.inst_healthbar <= 0) return false;
    if (l.inst_labels_stride != static_cast<int64_t>(sizeof(int64_t))) return false;
    if (l.lbl_text_obj < 0 || l.lbl_text_obj >= kMaxStackSpan) return false;
    if (l.lbl_view < 0 || l.lbl_view + static_cast<int64_t>(sizeof(uint64_t) * 3) > kMaxStackSpan) return false;
    if (l.lbl_fnv < -kMaxStackSpan || l.lbl_fnv + static_cast<int64_t>(sizeof(uint64_t)) > kMaxStackSpan) return false;
    const uint64_t sz = l.hit_size;
    if (l.hit_position + 12 > sz || l.hit_root_source + 4 > sz || l.hit_target + 4 > sz || l.hit_flags + 4 > sz)
        return false;
    if (l.hit_root_target + 4 > sz || l.hit_source + 4 > sz || l.hit_health_change + 4 > sz || l.hit_impact + 4 > sz)
        return false;
    if (l.hit_weapon_cat + 4 > sz || l.hit_damage_types + 2 > sz || l.hit_attack_cat + 1 > sz ||
        l.hit_reaction + 2 > sz)
        return false;
    return true;
}

struct GameText {
    const char* ptr = nullptr;
    uint64_t len = 0;
    uint64_t fnv64 = 0;
};

// Game's signed-byte FNV-1a 64 hash (matches ui_gamehud_core.h and ui_values_text.cpp).
inline uint64_t fnv64(const char* p, size_t n) {
    uint64_t h = kFnvBasis;
    for (size_t i = 0; i < n; ++i) {
        h ^= static_cast<uint64_t>(static_cast<int64_t>(static_cast<int8_t>(p[i])));
        h *= kFnvPrime;
    }
    return h;
}

// Strict UTF-8 validation that also rejects embedded NUL bytes.
inline bool valid_utf8(const char* p, size_t n) {
    if (!p && n != 0) return false;
    size_t i = 0;
    while (i < n) {
        const uint8_t b0 = static_cast<uint8_t>(p[i]);
        if (b0 == 0) return false;
        if (b0 < 0x80u) {
            ++i;
            continue;
        }
        uint32_t cp = 0;
        size_t need = 0;
        uint32_t min_cp = 0;
        if ((b0 & 0xE0u) == 0xC0u) {
            cp = b0 & 0x1Fu;
            need = 1;
            min_cp = 0x80u;
        } else if ((b0 & 0xF0u) == 0xE0u) {
            cp = b0 & 0x0Fu;
            need = 2;
            min_cp = 0x800u;
        } else if ((b0 & 0xF8u) == 0xF0u) {
            cp = b0 & 0x07u;
            need = 3;
            min_cp = 0x10000u;
        } else {
            return false;
        }
        if (i + 1 + need > n) return false;
        for (size_t k = 1; k <= need; ++k) {
            const uint8_t bk = static_cast<uint8_t>(p[i + k]);
            if ((bk & 0xC0u) != 0x80u) return false;
            cp = (cp << 6) | (bk & 0x3Fu);
        }
        if (cp < min_cp || cp > 0x10FFFFu || (cp >= 0xD800u && cp <= 0xDFFFu)) return false;
        i += 1 + need;
    }
    return true;
}

inline uint64_t synthesize_id(uint64_t game_instance_id, int64_t show_at_ns, uint32_t target, int32_t health_change,
                              uint32_t hit_flags) {
    if (game_instance_id != 0) {
        const uint64_t even = game_instance_id << 1;
        return even != 0 ? even : 2ull;
    }
    uint64_t h = kFnvBasis;
    const auto mix = [&](const void* data, size_t bytes) {
        const auto* p = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < bytes; ++i) {
            h ^= p[i];
            h *= kFnvPrime;
        }
    };
    mix(&show_at_ns, sizeof show_at_ns);
    mix(&target, sizeof target);
    mix(&health_change, sizeof health_change);
    mix(&hit_flags, sizeof hit_flags);
    return (h << 1) | 1ull;
}

inline uint32_t rgba_to_abgr(uint32_t rgba) {
    const uint32_t r = (rgba >> 24) & 0xFFu;
    const uint32_t g = (rgba >> 16) & 0xFFu;
    const uint32_t b = (rgba >> 8) & 0xFFu;
    const uint32_t a = rgba & 0xFFu;
    return (a << 24) | (b << 16) | (g << 8) | r;
}

inline void apply_text_color_to_object(uint8_t* obj, const Layout& l, uint32_t abgr) {
    if (!obj) return;
    obj[l.obj_bits] |= l.color_bit;
    uint16_t flags = 0;
    std::memcpy(&flags, obj + l.obj_flags, 2);
    flags |= l.color_flag;
    std::memcpy(obj + l.obj_flags, &flags, 2);
    const uint16_t zero = 0;
    std::memcpy(obj + l.obj_flags2, &zero, 2);
    std::memcpy(obj + l.obj_color, &abgr, 4);
    const uint32_t alpha = (abgr >> 24) & 0xFFu;
    if (alpha < 255u) {
        uint32_t c2 = 0;
        std::memcpy(&c2, obj + l.obj_color2, 4);
        const uint32_t c2_a = (c2 >> 24) & 0xFFu;
        const uint32_t scaled_a = (c2_a * alpha + 127u) / 255u;
        c2 = (c2 & 0x00FFFFFFu) | (scaled_a << 24);
        std::memcpy(obj + l.obj_color2, &c2, 4);
        obj[l.obj_bits] |= 2u;
    }
}

inline void compute_screen_pos(float canvas_x, float canvas_y, float vx, float vy, float ppu, bool metrics_valid,
                               float* sx, float* sy) {
    if (!metrics_valid || !(ppu > 0.0f)) {
        *sx = 0.0f;
        *sy = 0.0f;
        return;
    }
    *sx = vx + canvas_x * ppu;
    *sy = vy + canvas_y * ppu;
}

inline void compute_timing(int64_t now_ns, int64_t show_at_ns, int64_t dur_ns, float* age_s, float* dur_s) {
    if (dur_ns <= 0) {
        *age_s = 0.0f;
        *dur_s = 0.0f;
        return;
    }
    int64_t delta = now_ns - show_at_ns;
    if (delta < 0) delta = 0;
    if (delta > dur_ns) delta = dur_ns;
    constexpr double kNsToSec = 1e-9;
    *age_s = static_cast<float>(static_cast<double>(delta) * kNsToSec);
    *dur_s = static_cast<float>(static_cast<double>(dur_ns) * kNsToSec);
}

struct LabelOverride {
    bool hide = false;
    bool has_text = false;
    bool has_color = false;
    uint32_t rgba = 0;
    uint32_t abgr = 0xFFFFFFFFu;
    uint8_t color_alpha = 255;
    uint32_t text_len = 0;
    uint64_t text_fnv = 0;
    char text[KILN_UI_DMG_LABEL_TEXT_MAX + 1]{};
};

struct Decision {
    uint64_t id = 0;
    uint64_t last_seen_frame = 0;
    uint64_t epoch = 0;
    uint32_t edit_flags = 0;
    uint32_t rgba = 0;
    uint32_t abgr = 0xFFFFFFFFu;
    uint8_t color_alpha = 255;
    bool hide = false;
    bool hide_labels = false;
    uint32_t label_hide_mask = 0;
    uint32_t label_text_mask = 0;
    uint32_t label_color_mask = 0;
    uint32_t text_len = 0;
    uint64_t text_fnv = 0;
    char text[KILN_UI_DAMAGENUMBERS_TEXT_MAX + 1]{};
    LabelOverride labels[KILN_UI_DMG_LABEL_COUNT]{};
};

inline void sanitize_edit(const KilnUiDamageNumberEdit& src, Decision* dst) {
    *dst = Decision{};
    const bool has_v2 = src.size >= KILN_UI_DAMAGENUMBER_EDIT_V2_SIZE;
    uint32_t allowed = KILN_UI_DMG_EDIT_TEXT | KILN_UI_DMG_EDIT_COLOR | KILN_UI_DMG_EDIT_HIDE;
    if (has_v2) allowed |= KILN_UI_DMG_EDIT_HIDE_LABELS;
    uint32_t flags = src.edit_flags & allowed;
    if (flags & KILN_UI_DMG_EDIT_TEXT) {
        if (src.text_len <= KILN_UI_DAMAGENUMBERS_TEXT_MAX && valid_utf8(src.text, src.text_len)) {
            if (src.text_len > 0) std::memcpy(dst->text, src.text, src.text_len);
            dst->text[src.text_len] = '\0';
            dst->text_len = src.text_len;
            dst->text_fnv = fnv64(dst->text, dst->text_len);
        } else {
            flags &= ~KILN_UI_DMG_EDIT_TEXT;
        }
    }
    if (flags & KILN_UI_DMG_EDIT_COLOR) {
        dst->rgba = src.rgba;
        dst->abgr = rgba_to_abgr(src.rgba);
        dst->color_alpha = static_cast<uint8_t>(src.rgba & 0xFFu);
    }
    dst->hide = (flags & KILN_UI_DMG_EDIT_HIDE) != 0;
    dst->hide_labels = (flags & KILN_UI_DMG_EDIT_HIDE_LABELS) != 0;
    dst->edit_flags = flags;
    if (!has_v2) return;

    const uint32_t slot_mask_all = (1u << KILN_UI_DMG_LABEL_COUNT) - 1u;
    dst->label_hide_mask = src.label_hide_mask & slot_mask_all;
    uint32_t text_mask = src.label_text_mask & slot_mask_all;
    const uint32_t color_mask = src.label_color_mask & slot_mask_all;

    for (uint32_t i = 0; i < KILN_UI_DMG_LABEL_COUNT; ++i) {
        const uint32_t bit = 1u << i;
        LabelOverride& lo = dst->labels[i];
        lo.hide = (dst->label_hide_mask & bit) != 0;
        if (text_mask & bit) {
            const uint32_t len = src.label_text_len[i];
            if (len <= KILN_UI_DMG_LABEL_TEXT_MAX && valid_utf8(src.label_text[i], len)) {
                if (len > 0) std::memcpy(lo.text, src.label_text[i], len);
                lo.text[len] = '\0';
                lo.text_len = len;
                lo.text_fnv = fnv64(lo.text, len);
                lo.has_text = true;
            } else {
                text_mask &= ~bit;
            }
        }
        if (color_mask & bit) {
            lo.rgba = src.label_rgba[i];
            lo.abgr = rgba_to_abgr(src.label_rgba[i]);
            lo.color_alpha = static_cast<uint8_t>(src.label_rgba[i] & 0xFFu);
            lo.has_color = true;
        }
    }
    dst->label_text_mask = text_mask;
    dst->label_color_mask = color_mask;
}

class DecisionCache {
public:
    Decision* find(uint64_t id, uint64_t frame, uint64_t epoch) {
        if (epoch != epoch_) {
            entries_.clear();
            epoch_ = epoch;
            return nullptr;
        }
        for (auto& d : entries_) {
            if (d.id == id) {
                d.last_seen_frame = frame;
                return &d;
            }
        }
        return nullptr;
    }

    void upsert(const Decision& in, uint64_t epoch) {
        if (epoch != epoch_) {
            entries_.clear();
            epoch_ = epoch;
        }
        for (auto& d : entries_) {
            if (d.id == in.id) {
                d = in;
                d.epoch = epoch;
                return;
            }
        }
        if (entries_.size() >= kMaxCachedDecisions) {
            auto oldest = std::min_element(entries_.begin(), entries_.end(), [](const Decision& a, const Decision& b) {
                return a.last_seen_frame < b.last_seen_frame;
            });
            *oldest = in;
            oldest->epoch = epoch;
            return;
        }
        Decision copy = in;
        copy.epoch = epoch;
        entries_.push_back(copy);
    }

    void prune(uint64_t frame, uint64_t epoch) {
        if (epoch != epoch_) {
            entries_.clear();
            epoch_ = epoch;
            return;
        }
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                      [frame](const Decision& d) {
                                          return frame > d.last_seen_frame &&
                                                 frame - d.last_seen_frame > kDecisionStaleFrames;
                                      }),
                       entries_.end());
    }

    void clear() { entries_.clear(); }
    size_t size() const { return entries_.size(); }

private:
    std::vector<Decision> entries_;
    uint64_t epoch_ = 0;
};

struct LabelSlotOverride {
    uintptr_t ptr = 0;
    uint32_t slot = 0;
    int64_t stamp = 0;
    uint64_t last_seen_frame = 0;
    uint64_t epoch = 0;
    bool has_text = false;
    bool has_color = false;
    uint32_t abgr = 0xFFFFFFFFu;
    uint8_t color_alpha = 255;
    uint32_t text_len = 0;
    uint64_t text_fnv = 0;
    char text[KILN_UI_DMG_LABEL_TEXT_MAX + 1]{};
};

class LabelOverrideMap {
public:
    void upsert(uintptr_t ptr, uint32_t slot, int64_t stamp, uint64_t frame, uint64_t epoch, const LabelOverride& lo) {
        if (epoch != epoch_) {
            entries_.clear();
            epoch_ = epoch;
        }
        LabelSlotOverride rec{};
        rec.ptr = ptr;
        rec.slot = slot;
        rec.stamp = stamp;
        rec.last_seen_frame = frame;
        rec.epoch = epoch;
        rec.has_text = lo.has_text;
        rec.has_color = lo.has_color;
        rec.abgr = lo.abgr;
        rec.color_alpha = lo.color_alpha;
        rec.text_len = lo.text_len;
        rec.text_fnv = lo.text_fnv;
        if (lo.text_len > 0) std::memcpy(rec.text, lo.text, lo.text_len + 1);
        for (auto& e : entries_) {
            if (e.ptr == ptr && e.slot == slot) {
                e = rec;
                return;
            }
        }
        if (entries_.size() >= kMaxCachedDecisions) {
            auto oldest = std::min_element(entries_.begin(), entries_.end(),
                                           [](const LabelSlotOverride& a, const LabelSlotOverride& b) {
                                               return a.last_seen_frame < b.last_seen_frame;
                                           });
            *oldest = rec;
            return;
        }
        entries_.push_back(rec);
    }

    void clear_slot(uintptr_t ptr, uint32_t slot, uint64_t epoch) {
        if (epoch != epoch_) {
            entries_.clear();
            epoch_ = epoch;
            return;
        }
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                      [ptr, slot](const LabelSlotOverride& e) {
                                          return e.ptr == ptr && e.slot == slot;
                                      }),
                       entries_.end());
    }

    const LabelSlotOverride* find(uintptr_t ptr, uint32_t slot, int64_t stamp, uint64_t frame, uint64_t epoch) {
        if (epoch != epoch_) {
            entries_.clear();
            epoch_ = epoch;
            return nullptr;
        }
        for (auto& e : entries_) {
            if (e.ptr == ptr && e.slot == slot) {
                if (e.stamp != stamp) return nullptr;
                e.last_seen_frame = frame;
                return &e;
            }
        }
        return nullptr;
    }

    void prune(uint64_t frame, uint64_t epoch) {
        if (epoch != epoch_) {
            entries_.clear();
            epoch_ = epoch;
            return;
        }
        entries_.erase(std::remove_if(entries_.begin(), entries_.end(),
                                      [frame](const LabelSlotOverride& e) {
                                          return frame > e.last_seen_frame &&
                                                 frame - e.last_seen_frame > kDecisionStaleFrames;
                                      }),
                       entries_.end());
    }

    void clear() { entries_.clear(); }
    size_t size() const { return entries_.size(); }

private:
    std::vector<LabelSlotOverride> entries_;
    uint64_t epoch_ = 0;
};

class LiveBuffer {
public:
    void begin_frame(uint64_t) { staged_.clear(); }

    void push_staged(const KilnUiDamageNumberSnapshot& snap) {
        if (staged_.size() < KILN_UI_DAMAGENUMBERS_LIVE_MAX) staged_.push_back(snap);
    }

    void commit_frame(uint64_t frame) {
        std::lock_guard<std::mutex> lk(mu_);
        committed_ = staged_;
        frame_ = frame;
    }

    void reset() {
        std::lock_guard<std::mutex> lk(mu_);
        committed_.clear();
        frame_ = 0;
    }

    void copy(KilnUiDamageNumberSnapshot* out, uint32_t capacity, uint32_t* count, uint64_t* frame) {
        std::lock_guard<std::mutex> lk(mu_);
        const uint32_t n = static_cast<uint32_t>(committed_.size());
        *count = n;
        if (frame) *frame = frame_;
        const uint32_t take = out ? std::min(capacity, n) : 0u;
        if (take > 0) std::memcpy(out, committed_.data(), take * sizeof(KilnUiDamageNumberSnapshot));
    }

    uint32_t committed_count() {
        std::lock_guard<std::mutex> lk(mu_);
        return static_cast<uint32_t>(committed_.size());
    }

private:
    std::vector<KilnUiDamageNumberSnapshot> staged_;
    std::mutex mu_;
    std::vector<KilnUiDamageNumberSnapshot> committed_;
    uint64_t frame_ = 0;
};

}  // namespace kiln::uivalues::damagenumbers

#endif
