// SPDX-License-Identifier: MIT
// Pure logic of kiln.ui.enemybars v1 (host-testable, no Windows or game headers):
// per-owner hide tracking (global + per-entity refcounting), world-reset cleanup, layout bounds,
// alpha/screen math, and double-buffered live snapshot storage.
#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "../../abi/services/kiln_ui_enemybars.h"

namespace kiln::ui::enemybars {

constexpr float kMinPpu = 0.05f;
constexpr float kMaxPpu = 50.0f;
constexpr float kMinAlpha = 1e-20f;
constexpr int64_t kFadeHoldNs = 1500000000LL;
constexpr float kFadeOutSec = 0.7f;

struct Layout {
    int64_t sys_frame_arg = -1;
    int64_t sys_viewport = -1;
    int64_t sys_ppu = -1;
    int64_t sys_canvas_w = -1;
    int64_t sys_canvas_h = -1;

    int64_t cache_count = -1;
    int64_t setting_friendly = -1;
    int64_t setting_hostile = -1;
    int64_t draw_bias = 0;  // signed displacement added to rbx at EnemyBarGate (e.g. -0x200)

    int64_t w_entity = -1;
    int64_t w_kind = -1;
    int64_t w_health = -1;
    int64_t w_max_health = -1;
    int64_t w_smooth_hp = -1;
    int64_t w_level = -1;
    int64_t w_vis_mode = -1;
    int64_t w_has_status = -1;
    int64_t w_fade_ts = -1;
    int64_t w_fade = -1;
    int64_t w_scale = -1;
    int64_t w_canvas_primary = -1;
    int64_t w_canvas_clamped = -1;
    int64_t w_use_clamped = -1;
    int64_t w_keep_vis = -1;
    int64_t w_expired = -1;
    int64_t w_keep_alive = -1;

    int64_t ui_game_data = -1;
    int64_t hud_valid = -1;
    int64_t hud_settings = -1;
    int64_t hud_scale = -1;
};

inline bool layout_fits(const Layout& l) {
    auto non_neg = [](int64_t v, int64_t max) { return v >= 0 && v <= max; };
    auto pos = [](int64_t v, int64_t max) { return v > 0 && v <= max; };
    return pos(l.sys_frame_arg, 4096) && non_neg(l.sys_viewport, 4096) && non_neg(l.sys_ppu, 4096) &&
           non_neg(l.sys_canvas_w, 4096) && non_neg(l.sys_canvas_h, 4096) &&
           pos(l.cache_count, 0x20000) && pos(l.setting_friendly, 0x80000) && pos(l.setting_hostile, 0x80000) &&
           l.draw_bias < 0 && l.draw_bias >= -4096 &&
           non_neg(l.w_entity, 0x300) && pos(l.w_kind, 0x300) && pos(l.w_health, 0x300) &&
           pos(l.w_max_health, 0x300) && pos(l.w_smooth_hp, 0x300) && pos(l.w_level, 0x300) &&
           pos(l.w_vis_mode, 0x300) && pos(l.w_has_status, 0x300) && pos(l.w_fade_ts, 0x300) &&
           pos(l.w_fade, 0x300) && pos(l.w_scale, 0x300) && pos(l.w_canvas_primary, 0x300) &&
           pos(l.w_canvas_clamped, 0x300) && pos(l.w_use_clamped, 0x300) && pos(l.w_keep_vis, 0x300) &&
           pos(l.w_expired, 0x300) && pos(l.w_keep_alive, 0x300) &&
           non_neg(l.ui_game_data, 0x1000) && pos(l.hud_valid, 0x80000) && pos(l.hud_settings, 0x80000) &&
           non_neg(l.hud_scale, 4096);
}

inline bool is_hostile_kind(uint32_t kind) {
    return kind == KILN_UI_ENEMYBAR_KIND_HOSTILE || kind == KILN_UI_ENEMYBAR_KIND_NEUTRAL ||
           kind == KILN_UI_ENEMYBAR_KIND_WILDLIFE;
}

struct FrameMetrics {
    bool valid = false;
    float vx = 0.0f;
    float vy = 0.0f;
    float ppu = 0.0f;
};

inline bool compute_screen_pos(const FrameMetrics& m, float canvas_x, float canvas_y, float* out_sx, float* out_sy) {
    if (!out_sx || !out_sy) return false;
    if (!m.valid || !std::isfinite(m.vx) || !std::isfinite(m.vy) || !std::isfinite(m.ppu) ||
        m.ppu < kMinPpu || m.ppu > kMaxPpu || !std::isfinite(canvas_x) || !std::isfinite(canvas_y)) {
        *out_sx = 0.0f;
        *out_sy = 0.0f;
        return false;
    }
    *out_sx = m.vx + canvas_x * m.ppu;
    *out_sy = m.vy + canvas_y * m.ppu;
    return true;
}

inline float compute_widget_alpha(uint32_t vis_mode, uint8_t has_status, uint8_t keep_vis, uint8_t expired,
                                  int64_t fade_ts_ns, int64_t now_ns, float fade_mul) {
    const float safe_mul = std::isfinite(fade_mul) && fade_mul > 0.0f ? fade_mul : 0.0f;
    if (safe_mul <= kMinAlpha) return 0.0f;
    if (vis_mode == 1) return 0.0f;
    if (vis_mode == 2 && has_status == 0) return std::min(1.0f, safe_mul);

    float t = 0.0f;
    constexpr int64_t kI64Max = (std::numeric_limits<int64_t>::max)();
    constexpr int64_t kI64Min = (std::numeric_limits<int64_t>::min)();
    if (now_ns > 0 && fade_ts_ns != kI64Max && fade_ts_ns != kI64Min) {
        if (fade_ts_ns <= kI64Max - kFadeHoldNs) {
            const int64_t fade_start = fade_ts_ns + kFadeHoldNs;
            if (now_ns > fade_start) {
                const float dt_s = static_cast<float>(static_cast<double>(now_ns - fade_start) * 1e-9);
                t = std::clamp(dt_s / kFadeOutSec, 0.0f, 1.0f);
            }
        }
    } else if (expired != 0) {
        return 0.0f;
    }

    float base_alpha = 1.0f;
    if (vis_mode == 0 || vis_mode == 3 || vis_mode == 4) {
        if (keep_vis != 0) {
            base_alpha = 0.0f;
        } else {
            const float t2 = t * t;
            base_alpha = 1.0f - (t2 * t2);
        }
    }
    return std::clamp(base_alpha * safe_mul, 0.0f, 1.0f);
}

struct FrameHideFilter {
    bool global_hidden = false;
    std::vector<KilnEntity> hidden_entities;  // sorted for binary_search

    bool is_entity_hidden(KilnEntity entity) const {
        return entity != 0 && std::binary_search(hidden_entities.begin(), hidden_entities.end(), entity);
    }

    bool should_hide(uint32_t kind, KilnEntity entity) const {
        if (is_entity_hidden(entity)) return true;
        return global_hidden && is_hostile_kind(kind);
    }
};

class HideRegistry {
public:
    void set_global(KilnOwner owner, bool hidden) {
        std::lock_guard lk(mu_);
        if (hidden) global_owners_.insert(owner);
        else global_owners_.erase(owner);
    }

    bool is_global_hidden() const {
        std::lock_guard lk(mu_);
        return !global_owners_.empty();
    }

    void hide_entity(KilnOwner owner, KilnEntity entity) {
        if (entity == 0) return;
        std::lock_guard lk(mu_);
        auto& set = per_owner_[owner];
        if (set.insert(entity).second) {
            refcounts_[entity] += 1;
        }
    }

    void show_entity(KilnOwner owner, KilnEntity entity) {
        if (entity == 0) return;
        std::lock_guard lk(mu_);
        auto it = per_owner_.find(owner);
        if (it == per_owner_.end()) return;
        if (it->second.erase(entity) > 0) {
            auto rc = refcounts_.find(entity);
            if (rc != refcounts_.end()) {
                if (rc->second <= 1) refcounts_.erase(rc);
                else rc->second -= 1;
            }
            if (it->second.empty()) per_owner_.erase(it);
        }
    }

    void clear_entities(KilnOwner owner) {
        std::lock_guard lk(mu_);
        clear_owner_entities_locked(owner);
    }

    void retire_owner(KilnOwner owner) {
        std::lock_guard lk(mu_);
        global_owners_.erase(owner);
        clear_owner_entities_locked(owner);
    }

    void clear_world_entities() {
        std::lock_guard lk(mu_);
        per_owner_.clear();
        refcounts_.clear();
    }

    void reset_all() {
        std::lock_guard lk(mu_);
        global_owners_.clear();
        per_owner_.clear();
        refcounts_.clear();
    }

    bool is_entity_hidden(KilnEntity entity) const {
        if (entity == 0) return false;
        std::lock_guard lk(mu_);
        return refcounts_.find(entity) != refcounts_.end();
    }

    uint32_t hidden_entity_count() const {
        std::lock_guard lk(mu_);
        return static_cast<uint32_t>(refcounts_.size());
    }

    void snapshot_for_frame(FrameHideFilter* out) const {
        if (!out) return;
        std::lock_guard lk(mu_);
        out->global_hidden = !global_owners_.empty();
        out->hidden_entities.clear();
        if (!refcounts_.empty()) {
            out->hidden_entities.reserve(refcounts_.size());
            for (const auto& [e, _] : refcounts_) out->hidden_entities.push_back(e);
            std::sort(out->hidden_entities.begin(), out->hidden_entities.end());
        }
    }

private:
    void clear_owner_entities_locked(KilnOwner owner) {
        auto it = per_owner_.find(owner);
        if (it == per_owner_.end()) return;
        for (KilnEntity e : it->second) {
            auto rc = refcounts_.find(e);
            if (rc != refcounts_.end()) {
                if (rc->second <= 1) refcounts_.erase(rc);
                else rc->second -= 1;
            }
        }
        per_owner_.erase(it);
    }

    mutable std::mutex mu_;
    std::unordered_set<KilnOwner> global_owners_;
    std::unordered_map<KilnOwner, std::unordered_set<KilnEntity>> per_owner_;
    std::unordered_map<KilnEntity, uint32_t> refcounts_;
};

class LiveBuffer {
public:
    LiveBuffer() {
        front_.reserve(KILN_UI_ENEMYBARS_LIVE_MAX);
        back_.reserve(KILN_UI_ENEMYBARS_LIVE_MAX);
    }

    void commit(std::vector<KilnUiEnemyBarSnapshot>& staged) {
        if (staged.size() > KILN_UI_ENEMYBARS_LIVE_MAX) {
            staged.resize(KILN_UI_ENEMYBARS_LIVE_MAX);
        }
        std::lock_guard lk(mu_);
        back_.swap(staged);
        front_ = back_;
        frame_ += 1;
    }

    void copy_to(KilnUiEnemyBarSnapshot* out, uint32_t cap, uint32_t* out_count, uint64_t* out_frame) const {
        std::lock_guard lk(mu_);
        if (out_frame) *out_frame = frame_;
        const uint32_t n = static_cast<uint32_t>(front_.size());
        const uint32_t take = (std::min)(n, cap);
        if (out && take > 0) std::memcpy(out, front_.data(), static_cast<size_t>(take) * sizeof(KilnUiEnemyBarSnapshot));
        if (out_count) *out_count = n;
    }

    uint32_t count() const {
        std::lock_guard lk(mu_);
        return static_cast<uint32_t>(front_.size());
    }

    uint64_t frame() const {
        std::lock_guard lk(mu_);
        return frame_;
    }

    void snapshot_stats(uint32_t* out_count, uint64_t* out_frame) const {
        std::lock_guard lk(mu_);
        if (out_count) *out_count = static_cast<uint32_t>(front_.size());
        if (out_frame) *out_frame = frame_;
    }

    void clear() {
        std::lock_guard lk(mu_);
        front_.clear();
        back_.clear();
    }

    void reset() {
        std::lock_guard lk(mu_);
        front_.clear();
        back_.clear();
        frame_ = 0;
    }

private:
    mutable std::mutex mu_;
    std::vector<KilnUiEnemyBarSnapshot> front_;
    std::vector<KilnUiEnemyBarSnapshot> back_;
    uint64_t frame_ = 0;
};

}  // namespace kiln::ui::enemybars
