// SPDX-License-Identifier: MIT
// gate: binder localUi (the client's floating damage numbers kiln.ui.damagenumbers hooks on this client, beside
// kiln.ui.values and its siblings, under the client-owned kind localUi: read-only game hit metadata, animation state,
// and UI metrics; per-number text, colour and hide edits on the UI thread).
//
// kiln.ui.damagenumbers v2 (abi/services/kiln_ui_damagenumbers.h):
//  1. Option 1 (Text + Color): intercepts each damage number on its first draw at ui/DmgNumberAfterAnim (carrying full
//     keen::ecs::HitEvent metadata + OriginalText formatted via '%u' or read from Immune/Ineffective xmm7), runs
//     registered handlers once under SEH, caches Decision per instance key, and applies custom GameText + colour at
//     ui/DmgValAfterFormat + ui/DmgValAfterTextLine (normal path) or ui/DmgImmuneTextCall + ui/DmgImmuneDrawCall
//     (Immune/Ineffective path). Alpha < 255 scales the NativeTextLine outline alpha (obj_color2) alongside fill alpha.
//  2. Option 2 (Hide & Hit Labels): globally via Ui.DamageNumbers.Hidden / LabelsHidden or per hit via
//     KILN_UI_DMG_EDIT_HIDE / KILN_UI_DMG_EDIT_HIDE_LABELS / per-slot label masks. When hiding a number on a target
//     without a healthbar that still has visible inline labels, hk_draw_value skips ui/DrawDamageNumberValue so
//     DrawDamageLabels still renders the labels independently; otherwise clearing AL at ui/DmgNumberAfterAnim skips
//     the entire ChildFrame cleanly while still publishing Live snapshots.
//  3. Option 3 (Live read): snapshots canvas & swapchain pixel positions (using ui/GameUiFrame's sys10 header), age,
//     duration, alpha, scale, text, hidden flag, and hit metadata each DoAllDamagePoints frame and commits
//     double-buffered snapshots in hk_do_all.
#include "ui_values_internal.h"
#include "ui_damagenumbers_core.h"
#include "game_functions/ui.g.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <exception>
#include <iterator>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace kiln::uivalues {

namespace {
namespace dn {

constexpr const char* kFeature = "ui.damage_numbers";
// kiln-game-value: not a game value: consecutive SEH callback faults before isolating a handler (matches ui_values.cpp)
constexpr uint32_t kFaultLimit = 5;
// kiln-game-value: not a game value: sanity limits for game UI pixels-per-unit (matches ui_values_slots.cpp)
constexpr float kMinPpu = 0.05f, kMaxPpu = 50.0f;

struct Handler {
    KilnHandle handle = 0;
    KilnOwner owner = 0;
    int32_t order = 0;
    uint64_t seq = 0;
    KilnUiDamageNumberFn fn = nullptr;
    void* user = nullptr;
    std::atomic<uint32_t> faults{0};
    std::atomic<bool> live{true};
};
using HandlerList = std::vector<std::shared_ptr<Handler>>;

struct CurrentDraw {
    bool active = false;
    bool hide_value_only = false;
    uint32_t edit_flags = 0;
    uint32_t abgr = 0xFFFFFFFFu;
    uint32_t text_len = 0;
    uint64_t text_fnv = 0;
    char text[KILN_UI_DAMAGENUMBERS_TEXT_MAX + 1]{};
};

struct FrameMetrics {
    bool valid = false;
    float vx = 0, vy = 0, ppu = 0;
};

struct HookSites {
    uintptr_t game_ui_frame = 0;
    uintptr_t do_all = 0;
    uintptr_t draw_value = 0;
    uintptr_t after_anim = 0;
    uintptr_t val_after_fmt = 0;
    uintptr_t val_after_line = 0;
    uintptr_t imm_text_call = 0;
    uintptr_t imm_draw_call = 0;
    uintptr_t draw_labels = 0;
    uintptr_t before_label_stamps = 0;
    uintptr_t lbl_text_call = 0;
    uintptr_t lbl_draw_call = 0;
};

struct SavedTargetLabels {
    bool active = false;
    uintptr_t rbp = 0;
    uintptr_t target_ptr = 0;
    int64_t ts[KILN_UI_DMG_LABEL_COUNT]{};
};

struct ActiveLabelSlot {
    bool has_text = false;
    bool has_color = false;
    uint32_t abgr = 0xFFFFFFFFu;
    uint32_t text_len = 0;
    uint64_t text_fnv = 0;
    char text[KILN_UI_DMG_LABEL_TEXT_MAX + 1]{};
};

struct ActiveLabelCall {
    bool active = false;
    ActiveLabelSlot slots[KILN_UI_DMG_LABEL_COUNT]{};
};

struct SignedSpan {
    int64_t start = 0;
    size_t len = 0;
    bool ok = false;
};
constexpr size_t kMaxHitEntryRead = 0x400 + sizeof(uint64_t);
constexpr size_t kRbpReadBufMax = 512;
constexpr size_t kInstReadBufMax = 256;

std::mutex g_mu;
std::atomic<int> g_ready{0};  // 0 = not prepared, 1 = hooked, -1 = refused
std::string g_reason;
damagenumbers::Layout g_l;
HookSites g_sites;
SignedSpan g_rbp_span;
SignedSpan g_sys_span;
SignedSpan g_inst_span;
SignedSpan g_obj_span;

#if defined(_WIN32)
using FrameFn = void(__fastcall*)(void* sys10, void* p2);
using DoAllFn = void(__fastcall*)(void* ui_state);
using DrawValueFn = void(__fastcall*)(void* anim_ctx, void* style_params);
using DrawLabelsFn = void(__fastcall*)(const int64_t* timestamps, uint16_t align);
#else
using FrameFn = void (*)(void* sys10, void* p2);
using DoAllFn = void (*)(void* ui_state);
using DrawValueFn = void (*)(void* anim_ctx, void* style_params);
using DrawLabelsFn = void (*)(const int64_t* timestamps, uint16_t align);
#endif
FrameFn g_orig_game_ui_frame = nullptr;
DoAllFn g_orig_do_all = nullptr;
DrawValueFn g_orig_draw_value = nullptr;
DrawLabelsFn g_orig_draw_labels = nullptr;

struct DnGfSubs {
    gf::Subscription game_ui_frame_after;
    gf::Subscription game_ui_frame_before;
    gf::Subscription do_all_after;
    gf::Subscription do_all_before;
    gf::Subscription draw_value_before;
    gf::Subscription draw_labels_after;
    gf::Subscription draw_labels_before;
    gf::Subscription val_after_fmt;
    gf::Subscription val_after_line;
    gf::Subscription imm_text_call;
    gf::Subscription imm_draw_call;
    gf::Subscription before_label_stamps;
    gf::Subscription after_anim;
    gf::Subscription lbl_text_call;
    gf::Subscription lbl_draw_call;

    // Tear down in exact reverse install order: inner mid-taps first, then before, then after last
    // so an in-flight DrawDamageLabels / DoAllDamagePoints / GameUiFrame call still runs its after hook to close TLS state.
    void reset() noexcept {
        lbl_draw_call.reset();
        lbl_text_call.reset();
        after_anim.reset();
        before_label_stamps.reset();
        imm_draw_call.reset();
        imm_text_call.reset();
        val_after_line.reset();
        val_after_fmt.reset();
        draw_labels_before.reset();
        draw_labels_after.reset();
        draw_value_before.reset();
        do_all_before.reset();
        do_all_after.reset();
        game_ui_frame_before.reset();
        game_ui_frame_after.reset();
    }
};
DnGfSubs* g_gf_subs = new DnGfSubs;

std::atomic<bool> g_global_hidden{false};
std::vector<KilnOwner> g_hidden_owners;
std::atomic<bool> g_global_labels_hidden{false};
std::vector<KilnOwner> g_labels_hidden_owners;

std::mutex g_label_mu;
damagenumbers::LabelOverrideMap g_label_overrides;

std::mutex g_handlers_mu;
std::shared_ptr<const HandlerList> g_handlers = std::make_shared<HandlerList>();
std::vector<std::shared_ptr<Handler>> g_handler_storage;
uint64_t g_next_handle = 1;
uint64_t g_next_seq = 1;
std::atomic<uint64_t> g_epoch{1};
std::atomic<uint64_t> g_frame_counter{0};
uint64_t g_last_session = 0;
std::atomic<bool> g_ui_tick_subscribed{false};
std::atomic<bool> g_do_all_ran_this_tick{false};

damagenumbers::LiveBuffer g_live;

constexpr int kSys10StackMax = 8;
constexpr int kLblCallStackMax = 4;
constexpr int64_t kZeroLabelTimestamps[KILN_UI_DMG_LABEL_COUNT]{};
thread_local uintptr_t t_sys10 = 0;
thread_local uintptr_t t_sys10_prev[kSys10StackMax]{};
thread_local int t_sys10_depth = 0;
thread_local bool t_in_do_all = false;
thread_local uint64_t t_frame = 0;
thread_local int64_t t_now_ns = 0;
thread_local FrameMetrics t_metrics;
thread_local damagenumbers::DecisionCache t_decisions;
thread_local CurrentDraw t_cur;
thread_local SavedTargetLabels t_saved_target;
thread_local ActiveLabelCall t_lbl_call;
thread_local ActiveLabelCall t_lbl_call_prev[kLblCallStackMax]{};
thread_local uint8_t t_lbl_call_pushed[kLblCallStackMax]{};
thread_local int t_lbl_call_depth = 0;

void set_refused(const char* why) {
    g_ready.store(-1, std::memory_order_release);
    g_reason = why ? why : "ui.damage_numbers is unavailable";
    if (env().row_off) env().row_off(kFeature, g_reason.c_str());
    logf(KILN_LOG_WARN, "kiln.ui.damagenumbers: %s", g_reason.c_str());
}

void publish_handlers_locked() {
    auto list = std::make_shared<HandlerList>();
    list->reserve(g_handler_storage.size());
    for (const auto& h : g_handler_storage) {
        if (h->live.load(std::memory_order_acquire)) list->push_back(h);
    }
    std::stable_sort(list->begin(), list->end(), [](const auto& a, const auto& b) {
        if (a->order != b->order) return a->order < b->order;
        return a->seq < b->seq;
    });
    std::lock_guard<std::mutex> hlk(g_handlers_mu);
    g_handlers = std::move(list);
}

void on_ui_tick(uint64_t, void*) {
    if (g_ready.load(std::memory_order_acquire) != 1) return;
    if (g_do_all_ran_this_tick.exchange(false, std::memory_order_acq_rel)) return;
    t_cur = CurrentDraw{};
    const bool has_live = g_live.committed_count() > 0;
    bool has_labels = false;
    {
        std::lock_guard<std::mutex> lk(g_label_mu);
        has_labels = g_label_overrides.size() > 0;
    }
    if (!has_live && t_decisions.size() == 0 && !has_labels) return;
    const uint64_t frame = g_frame_counter.fetch_add(1, std::memory_order_relaxed) + 1;
    const uint64_t epoch = g_epoch.load(std::memory_order_acquire);
    t_decisions.prune(frame, epoch);
    if (has_labels) {
        std::lock_guard<std::mutex> lk(g_label_mu);
        g_label_overrides.prune(frame, epoch);
    }
    if (has_live) {
        g_live.begin_frame(frame);
        g_live.commit_frame(frame);
    }
}

std::shared_ptr<const HandlerList> snapshot_handlers() {
    std::lock_guard<std::mutex> hlk(g_handlers_mu);
    return g_handlers;
}

bool read_sigdb_and_types(damagenumbers::Layout* out, HookSites* sites, std::string* why) {
    if (!env().layout_supported || !env().layout_supported())
        return *why = "this game build has no verified sigdb record", false;
    if (!env().feature_open || !env().feature_open(kFeature))
        return *why = "sigdb feature ui.damage_numbers is not available on this build", false;
    if (!env().symbol || !env().constant || !env().type_field || !env().read || !env().write)
        return *why = "required core environment services are missing", false;

    auto sym = [&](const char* name, uintptr_t* p) { return env().symbol(name, p) && *p != 0; };
    if (!sym("ui/GameUiFrame", &sites->game_ui_frame) || !sym("ui/DoAllDamagePoints", &sites->do_all) ||
        !sym("ui/DrawDamageNumberValue", &sites->draw_value) ||
        !sym("ui/DmgNumberAfterAnim", &sites->after_anim) || !sym("ui/DmgValAfterFormat", &sites->val_after_fmt) ||
        !sym("ui/DmgValAfterTextLine", &sites->val_after_line) ||
        !sym("ui/DmgImmuneTextCall", &sites->imm_text_call) ||
        !sym("ui/DmgImmuneDrawCall", &sites->imm_draw_call) ||
        !sym("ui/DrawDamageLabels", &sites->draw_labels) ||
        !sym("ui/DmgBeforeLabelStamps", &sites->before_label_stamps) ||
        !sym("ui/DmgLabelTextCall", &sites->lbl_text_call) || !sym("ui/DmgLabelDrawCall", &sites->lbl_draw_call))
        return *why = "a symbol of ui.damage_numbers did not resolve", false;

    auto cst = [&](const char* name, int64_t* v) { return env().constant(name, v); };
    auto s8 = [&](const char* name, int64_t* v) {
        int64_t raw = 0;
        if (!cst(name, &raw)) return false;
        *v = static_cast<int8_t>(raw & 0xFF);
        return true;
    };

    damagenumbers::Layout l{};
    int64_t imm_p1 = 0, imm_p2 = 0, norm_p1 = 0, norm_p2 = 0, norm_p3 = 0;
    int64_t footer_text = 0, footer_color = 0, footer_color2 = 0, footer_flags = 0, footer_flags2 = 0, footer_bits = 0;
    int64_t color_bit = 0, color_flag = 0;

    if (!cst("ui/dmg.setting_show", &l.setting_show) || !cst("ui/dmg.entry_id", &l.entry_id) ||
        !cst("ui/dmg.parent_pos", &l.parent_pos) || !s8("ui/dmg.anim_state", &l.anim_state) ||
        !cst("ui/dmg.spread_x", &l.spread_x) || !s8("ui/dmg.anim_x", &l.anim_x) ||
        !s8("ui/dmg.anim_y", &l.anim_y) || !s8("ui/dmg.anim_immune", &l.anim_immune) ||
        !cst("ui/dmg.anim_scale", &l.anim_scale) || !cst("ui/dmg.anim_alpha", &l.anim_alpha) ||
        !s8("ui/dmg.anim_alpha_imm_rbp", &l.anim_alpha_imm_rbp) || !s8("ui/dmg.draw_params", &l.draw_params) ||
        !s8("ui/dmgval.text_buf", &l.text_buf) || !cst("ui/dmgval.text_obj", &l.text_obj) ||
        !cst("ui/dmg.imm_view", &l.imm_view) || !cst("ui/dmg.imm_text_obj", &l.imm_text_obj) ||
        !cst("ui/dmg.target_labels", &l.target_labels) || !cst("ui/dmg.inst_healthbar", &l.inst_healthbar) ||
        !cst("ui/dmg.inst_labels_slot1", &l.inst_labels_stride) || !cst("ui/dmg.lbl_text_obj", &l.lbl_text_obj) ||
        !cst("ui/dmg.lbl_view", &l.lbl_view) || !s8("ui/dmg.lbl_fnv", &l.lbl_fnv) ||
        !cst("ui/dmg.imm_p1_ns", &imm_p1) || !cst("ui/dmg.imm_p2_ns", &imm_p2) ||
        !cst("ui/dmg.norm_p1_ns", &norm_p1) || !cst("ui/dmg.norm_p2_ns", &norm_p2) ||
        !cst("ui/dmg.norm_p3_ns", &norm_p3) || !cst("ui/footer.text", &footer_text) ||
        !cst("ui/footer.text_color", &footer_color) || !cst("ui/footer.text_color2", &footer_color2) ||
        !cst("ui/footer.text_flags", &footer_flags) || !cst("ui/footer.text_flags2", &footer_flags2) ||
        !cst("ui/footer.text_bits", &footer_bits) || !cst("chatui/textobj.color_bit", &color_bit) ||
        !cst("chatui/textobj.color_flag", &color_flag) || !cst("ui/sys.frame_arg", &l.sys_frame_arg) ||
        !cst("ui/sys.viewport", &l.sys_viewport) || !cst("ui/sys.px_per_unit", &l.sys_ppu) ||
        !cst("ui/sys.canvas_w", &l.sys_canvas_w) || !cst("ui/sys.canvas_h", &l.sys_canvas_h))
        return *why = "a sigdb constant of ui.damage_numbers did not resolve", false;

    if (color_bit <= 0 || color_bit > 0xFF || color_flag <= 0 || color_flag > 0xFFFF)
        return *why = "NativeTextLine colour flags out of bounds", false;
    l.color_bit = static_cast<uint8_t>(color_bit);
    l.color_flag = static_cast<uint16_t>(color_flag);
    l.obj_color = footer_color - footer_text;
    l.obj_color2 = footer_color2 - footer_text;
    l.obj_flags = footer_flags - footer_text;
    l.obj_flags2 = footer_flags2 - footer_text;
    l.obj_bits = footer_bits - footer_text;

    if (imm_p1 <= 0 || imm_p2 <= 0 || norm_p1 <= 0 || norm_p2 <= 0 || norm_p3 <= 0)
        return *why = "animation phase durations out of bounds", false;
    l.imm_duration_ns = 2 * imm_p1 + imm_p2;
    l.norm_duration_ns = norm_p1 + norm_p2 + norm_p3;

    auto fld = [&](const char* type, const char* name, uint32_t expected_sz, uint64_t* off) {
        uint32_t sz = 0;
        if (!env().type_field(type, name, off, &sz)) return false;
        return sz == expected_sz;
    };
    if (!fld("keen::ecs::BaseHitEvent", "position", 12, &l.hit_position) ||
        !fld("keen::ecs::BaseHitEvent", "rootSourceId", 4, &l.hit_root_source) ||
        !fld("keen::ecs::BaseHitEvent", "targetId", 4, &l.hit_target) ||
        !fld("keen::ecs::BaseHitEvent", "flags", 4, &l.hit_flags) ||
        !fld("keen::ecs::HitEvent", "rootTargetId", 4, &l.hit_root_target) ||
        !fld("keen::ecs::HitEvent", "sourceId", 4, &l.hit_source) ||
        !fld("keen::ecs::HitEvent", "healthChange", 4, &l.hit_health_change) ||
        !fld("keen::ecs::HitEvent", "impactId", 4, &l.hit_impact) ||
        !fld("keen::ecs::HitEvent", "weaponCategory", 4, &l.hit_weapon_cat) ||
        !fld("keen::ecs::HitEvent", "damageTypes", 2, &l.hit_damage_types) ||
        !fld("keen::ecs::HitEvent", "attackCategory", 1, &l.hit_attack_cat) ||
        !fld("keen::ecs::HitEvent", "hitReaction", 2, &l.hit_reaction))
        return *why = "kiln.types keen::ecs::BaseHitEvent / HitEvent fields did not match", false;

    if (l.entry_id <= 0 || l.entry_id > 0x400)
        return *why = "HitEvent size (ui/dmg.entry_id) out of bounds", false;
    l.hit_size = static_cast<uint32_t>(l.entry_id);

    if (!damagenumbers::layout_fits(l))
        return *why = "ui.damage_numbers resolved layout invariants did not hold", false;

    *out = l;
    return true;
}

template <typename T>
bool read_at(const uint8_t* buf, size_t buf_sz, uint64_t off, T* out) {
    if (off + sizeof(T) > buf_sz) return false;
    std::memcpy(out, buf + off, sizeof(T));
    return true;
}

template <typename T>
struct ScopedValue {
    T& slot;
    T prev;
    explicit ScopedValue(T& s, T next) : slot(s), prev(s) { s = next; }
    ~ScopedValue() { slot = prev; }
    ScopedValue(const ScopedValue&) = delete;
    ScopedValue& operator=(const ScopedValue&) = delete;
};

void game_ui_frame_before(void* sys10) {
    if (g_ready.load(std::memory_order_acquire) != 1) return;
    if (t_sys10_depth < kSys10StackMax) {
        t_sys10_prev[t_sys10_depth] = t_sys10;
    }
    ++t_sys10_depth;
    t_sys10 = reinterpret_cast<uintptr_t>(sys10);
}

void game_ui_frame_after() {
    if (t_sys10_depth <= 0) return;
    --t_sys10_depth;
    if (t_sys10_depth < kSys10StackMax) {
        t_sys10 = t_sys10_prev[t_sys10_depth];
    }
}

void KILN_CALL hk_game_ui_frame(void* sys10, void* p2) {
    FrameFn orig = g_orig_game_ui_frame;
    if (!orig) return;
    if (g_ready.load(std::memory_order_acquire) != 1) {
        orig(sys10, p2);
        return;
    }
    const ScopedValue<uintptr_t> sys10_guard(t_sys10, reinterpret_cast<uintptr_t>(sys10));
    orig(sys10, p2);
}

void compute_read_spans(const damagenumbers::Layout& l) {
    auto span_of = [](const std::pair<int64_t, size_t>* ranges, size_t count, size_t max_len) -> SignedSpan {
        if (count == 0) return {};
        int64_t lo = ranges[0].first;
        int64_t hi = ranges[0].first + static_cast<int64_t>(ranges[0].second);
        for (size_t i = 1; i < count; ++i) {
            if (ranges[i].first < lo) lo = ranges[i].first;
            const int64_t end = ranges[i].first + static_cast<int64_t>(ranges[i].second);
            if (end > hi) hi = end;
        }
        const int64_t len = hi - lo;
        if (len <= 0 || static_cast<size_t>(len) > max_len) return {};
        return SignedSpan{lo, static_cast<size_t>(len), true};
    };

    const std::pair<int64_t, size_t> rbp_ranges[] = {
        {l.anim_state + l.anim_scale, sizeof(float)},
        {l.anim_state + l.anim_alpha, sizeof(float)},
        {l.anim_x, sizeof(float)},
        {l.anim_y, sizeof(float)},
        {l.anim_immune, 1},
        {l.draw_params, sizeof(uint32_t)},
    };
    g_rbp_span = span_of(rbp_ranges, std::size(rbp_ranges), kRbpReadBufMax);

    const std::pair<int64_t, size_t> sys_ranges[] = {
        {l.sys_viewport, sizeof(float) * 4},
        {l.sys_ppu, sizeof(float)},
        {l.sys_canvas_w, sizeof(float)},
        {l.sys_canvas_h, sizeof(float)},
    };
    g_sys_span = span_of(sys_ranges, std::size(sys_ranges), static_cast<size_t>(damagenumbers::kMaxSysSpan));

    const std::pair<int64_t, size_t> inst_ranges[] = {
        {0, sizeof(int64_t) * KILN_UI_DMG_LABEL_COUNT},
        {l.inst_healthbar, 1},
    };
    g_inst_span = span_of(inst_ranges, std::size(inst_ranges), kInstReadBufMax);

    const std::pair<int64_t, size_t> obj_ranges[] = {
        {l.obj_flags, sizeof(uint16_t)},
        {l.obj_bits, sizeof(uint8_t)},
        {l.obj_color2, sizeof(uint32_t)},
    };
    g_obj_span = span_of(obj_ranges, std::size(obj_ranges), static_cast<size_t>(damagenumbers::kMaxObjSpan));
}

void read_frame_context() {
    t_now_ns = 0;
    t_metrics = FrameMetrics{};
    const uintptr_t sys10 = t_sys10;
    if (!env().read || !sys10) return;
    // Sys10 + 8 holds frame timestamp in nanoseconds (UI app clock)
    // kiln-game-value: not a game value: small field within Sys10 frame header read by drawDamageNumber
    constexpr uint64_t kFrameNowOffset = 8;
    int64_t now_ns = 0;
    if (env().read(&now_ns, sys10 + kFrameNowOffset, sizeof now_ns)) t_now_ns = now_ns;
    if (sys10 <= static_cast<uintptr_t>(g_l.sys_frame_arg)) return;
    const uintptr_t sys = sys10 - static_cast<uintptr_t>(g_l.sys_frame_arg);
    float vp[4]{};
    float ppu = 0, cw = 0, ch = 0;
    bool have_sys = false;
    if (g_sys_span.ok && g_sys_span.start >= 0) {
        uint8_t sys_buf[damagenumbers::kMaxSysSpan];
        if (env().read(sys_buf, sys + static_cast<uintptr_t>(g_sys_span.start), g_sys_span.len)) {
            std::memcpy(vp, sys_buf + static_cast<size_t>(g_l.sys_viewport - g_sys_span.start), sizeof vp);
            std::memcpy(&ppu, sys_buf + static_cast<size_t>(g_l.sys_ppu - g_sys_span.start), sizeof ppu);
            std::memcpy(&cw, sys_buf + static_cast<size_t>(g_l.sys_canvas_w - g_sys_span.start), sizeof cw);
            std::memcpy(&ch, sys_buf + static_cast<size_t>(g_l.sys_canvas_h - g_sys_span.start), sizeof ch);
            have_sys = true;
        }
    }
    if (!have_sys) {
        have_sys = env().read(vp, sys + static_cast<uintptr_t>(g_l.sys_viewport), sizeof vp) &&
                   env().read(&ppu, sys + static_cast<uintptr_t>(g_l.sys_ppu), sizeof ppu) &&
                   env().read(&cw, sys + static_cast<uintptr_t>(g_l.sys_canvas_w), sizeof cw) &&
                   env().read(&ch, sys + static_cast<uintptr_t>(g_l.sys_canvas_h), sizeof ch);
    }
    if (have_sys) {
        if (std::isfinite(vp[0]) && std::isfinite(vp[1]) && std::isfinite(ppu) && ppu >= kMinPpu && ppu <= kMaxPpu &&
            std::isfinite(cw) && cw > 0.0f && std::isfinite(ch) && ch > 0.0f) {
            t_metrics.valid = true;
            t_metrics.vx = vp[0];
            t_metrics.vy = vp[1];
            t_metrics.ppu = ppu;
        }
    }
}

bool do_all_before() {
    if (g_ready.load(std::memory_order_acquire) != 1) return false;

    if (!g_ui_tick_subscribed.load(std::memory_order_acquire) && env().subscribe_ui_tick) {
        if (env().subscribe_ui_tick(&on_ui_tick, nullptr)) {
            g_ui_tick_subscribed.store(true, std::memory_order_release);
        }
    }
    g_do_all_ran_this_tick.store(true, std::memory_order_release);

    const uint64_t frame = g_frame_counter.fetch_add(1, std::memory_order_relaxed) + 1;
    t_frame = frame;

    ClientNow now{};
    if (env().client && env().client(&now)) {
        if (now.session != g_last_session) {
            g_last_session = now.session;
            t_decisions.clear();
            {
                std::lock_guard<std::mutex> lk(g_label_mu);
                g_label_overrides.clear();
            }
            g_live.reset();
        }
    }

    read_frame_context();
    t_in_do_all = true;
    t_cur = CurrentDraw{};
    t_saved_target = SavedTargetLabels{};
    g_live.begin_frame(frame);
    return true;
}

void do_all_after() {
    if (!t_in_do_all) return;
    t_in_do_all = false;
    t_cur = CurrentDraw{};
    t_saved_target = SavedTargetLabels{};
    if (std::uncaught_exceptions() != 0) return;
    const uint64_t epoch = g_epoch.load(std::memory_order_acquire);
    t_decisions.prune(t_frame, epoch);
    {
        std::lock_guard<std::mutex> lk(g_label_mu);
        g_label_overrides.prune(t_frame, epoch);
    }
    g_live.commit_frame(t_frame);
}

void KILN_CALL hk_do_all(void* ui_state) {
    DoAllFn orig = g_orig_do_all;
    if (!orig) return;
    const bool active = do_all_before();
    struct DoAllGuard {
        bool active;
        ~DoAllGuard() {
            if (!active) return;
            t_in_do_all = false;
            t_cur = CurrentDraw{};
            t_saved_target = SavedTargetLabels{};
        }
    } do_all_guard{active};
    orig(ui_state);
    if (active) {
        do_all_guard.active = false;
        do_all_after();
    }
}

uint32_t read_immune_text(const KilnXmm& xmm7, char out[KILN_UI_DAMAGENUMBERS_TEXT_MAX + 1]) {
    struct View {
        uint64_t ptr;
        uint64_t len;
    } v{};
    static_assert(sizeof(View) == sizeof(xmm7));
    std::memcpy(&v, &xmm7, sizeof v);
    if (!v.ptr || v.len == 0 || v.len > KILN_UI_DAMAGENUMBERS_TEXT_MAX) {
        out[0] = '\0';
        return 0;
    }
    if (!env().read || !env().read(out, static_cast<uintptr_t>(v.ptr), static_cast<size_t>(v.len))) {
        out[0] = '\0';
        return 0;
    }
    if (!damagenumbers::valid_utf8(out, static_cast<size_t>(v.len))) {
        out[0] = '\0';
        return 0;
    }
    out[v.len] = '\0';
    return static_cast<uint32_t>(v.len);
}

uint32_t format_orig_text(const KilnXmm& xmm7, bool is_immune, uint32_t abs_amount,
                          char out[KILN_UI_DAMAGENUMBERS_TEXT_MAX + 1], bool* has_text) {
    if (is_immune) {
        const uint32_t len = read_immune_text(xmm7, out);
        *has_text = (len > 0);
        return len;
    }
    const int n = std::snprintf(out, KILN_UI_DAMAGENUMBERS_TEXT_MAX + 1, "%u", abs_amount);
    if (n <= 0) {
        out[0] = '\0';
        *has_text = false;
        return 0;
    }
    const uint32_t len = static_cast<uint32_t>(std::min<int>(n, KILN_UI_DAMAGENUMBERS_TEXT_MAX));
    out[len] = '\0';
    *has_text = true;
    return len;
}

void handle_before_label_stamps(uintptr_t r15, uintptr_t rbp) {
    t_saved_target = SavedTargetLabels{};
    if (!t_in_do_all || !r15 || !env().read) return;
    const uintptr_t ptr = r15 + static_cast<uintptr_t>(g_l.target_labels);
    if (env().read(t_saved_target.ts, ptr, sizeof t_saved_target.ts)) {
        t_saved_target.active = true;
        t_saved_target.rbp = rbp;
        t_saved_target.target_ptr = ptr;
    }
}

void KILN_CALL on_before_label_stamps(KilnRegisters* r, void*) {
    if (!r) {
        t_saved_target = SavedTargetLabels{};
        return;
    }
    handle_before_label_stamps(r->r15, r->rbp);
}

bool apply_label_decisions(uintptr_t rbx, uintptr_t r15, const SavedTargetLabels& saved, bool first_frame,
                           const damagenumbers::Decision* dec, uint64_t frame, uint64_t epoch) {
    if (!dec || !rbx || !env().read || !env().write) return false;

    uint8_t hb_byte = 0;
    int64_t inst_ts[KILN_UI_DMG_LABEL_COUNT]{};
    bool has_hb = false;
    bool have_inst = false;
    if (g_inst_span.ok && g_inst_span.start == 0) {
        uint8_t inst_buf[kInstReadBufMax];
        if (env().read(inst_buf, rbx, g_inst_span.len)) {
            std::memcpy(inst_ts, inst_buf, sizeof inst_ts);
            hb_byte = inst_buf[static_cast<size_t>(g_l.inst_healthbar)];
            has_hb = hb_byte != 0;
            have_inst = true;
        }
    }
    if (!have_inst) {
        has_hb = env().read(&hb_byte, rbx + static_cast<uintptr_t>(g_l.inst_healthbar), 1) && hb_byte != 0;
        have_inst = env().read(inst_ts, rbx, sizeof inst_ts);
    }
    if (!have_inst) return false;

    const uintptr_t target_ptr = (has_hb && r15) ? (r15 + static_cast<uintptr_t>(g_l.target_labels)) : 0;
    const bool saved_valid = has_hb && saved.active && saved.target_ptr == target_ptr && target_ptr != 0;
    int64_t target_ts[KILN_UI_DMG_LABEL_COUNT]{};
    const bool have_target = saved_valid && env().read(target_ts, target_ptr, sizeof target_ts);

    bool inst_dirty = false;
    bool target_dirty = false;
    bool has_visible_inline_label = false;

    for (uint32_t s = 0; s < KILN_UI_DMG_LABEL_COUNT; ++s) {
        const bool hide_slot = dec->hide_labels || ((dec->label_hide_mask & (1u << s)) != 0);
        const damagenumbers::LabelOverride& lo = dec->labels[s];
        const bool has_override = lo.has_text || lo.has_color;

        if (!has_hb) {
            if (inst_ts[s] == 0) continue;
            if (hide_slot) {
                inst_ts[s] = 0;
                inst_dirty = true;
                std::lock_guard<std::mutex> lk(g_label_mu);
                g_label_overrides.clear_slot(rbx, s, epoch);
            } else {
                has_visible_inline_label = true;
                if (has_override) {
                    std::lock_guard<std::mutex> lk(g_label_mu);
                    g_label_overrides.upsert(rbx, s, inst_ts[s], frame, epoch, lo);
                } else if (first_frame) {
                    std::lock_guard<std::mutex> lk(g_label_mu);
                    g_label_overrides.clear_slot(rbx, s, epoch);
                }
            }
            continue;
        }

        if (!first_frame || !have_target || inst_ts[s] == 0 || target_ts[s] == 0) continue;
        if (hide_slot) {
            if (target_ts[s] != saved.ts[s]) {
                target_ts[s] = saved.ts[s];
                target_dirty = true;
            }
            inst_ts[s] = 0;
            inst_dirty = true;
            if (saved.ts[s] == 0) {
                std::lock_guard<std::mutex> lk(g_label_mu);
                g_label_overrides.clear_slot(target_ptr, s, epoch);
            }
        } else if (has_override) {
            std::lock_guard<std::mutex> lk(g_label_mu);
            g_label_overrides.upsert(target_ptr, s, target_ts[s], frame, epoch, lo);
        } else {
            std::lock_guard<std::mutex> lk(g_label_mu);
            g_label_overrides.clear_slot(target_ptr, s, epoch);
        }
    }

    if (inst_dirty) {
        env().write(rbx, inst_ts, sizeof inst_ts);
    }
    if (target_dirty && target_ptr) {
        env().write(target_ptr, target_ts, sizeof target_ts);
    }
    return has_visible_inline_label;
}

void handle_after_anim(uint8_t* visible, uintptr_t entry, uintptr_t rbp, uintptr_t rsp, const KilnXmm& xmm7,
                       uintptr_t rbx, uintptr_t r15) {
    t_cur = CurrentDraw{};
    SavedTargetLabels saved = t_saved_target;
    t_saved_target = SavedTargetLabels{};
    if (!t_in_do_all || !visible || *visible == 0) return;
    if (g_ready.load(std::memory_order_acquire) <= 0 || !env().read) return;

    if (!entry || !rbp || !rsp) return;
    if (saved.rbp != rbp) saved.active = false;

    uint8_t hit_buf[kMaxHitEntryRead];
    const size_t hit_sz = g_l.hit_size;
    const size_t entry_total = hit_sz + sizeof(uint64_t);
    uint64_t game_instance_id = 0;
    if (entry_total <= sizeof(hit_buf) && env().read(hit_buf, entry, entry_total)) {
        std::memcpy(&game_instance_id, hit_buf + static_cast<size_t>(g_l.entry_id), sizeof game_instance_id);
    } else {
        if (hit_sz > sizeof(hit_buf) || !env().read(hit_buf, entry, hit_sz)) return;
        if (!env().read(&game_instance_id, entry + static_cast<uintptr_t>(g_l.entry_id), sizeof game_instance_id))
            return;
    }

    int64_t show_at_ns = 0;
    if (!read_at(hit_buf, hit_sz, 0, &show_at_ns)) return;

    uint32_t raw_target = 0, root_target = 0, root_source = 0, source = 0, impact_id = 0, hit_flags = 0;
    uint32_t weapon_cat = 0;
    int32_t health_change = 0;
    uint16_t damage_types = 0, hit_reaction = 0;
    uint8_t attack_cat = 0;
    float pos[3]{};

    read_at(hit_buf, hit_sz, g_l.hit_target, &raw_target);
    read_at(hit_buf, hit_sz, g_l.hit_root_target, &root_target);
    read_at(hit_buf, hit_sz, g_l.hit_root_source, &root_source);
    read_at(hit_buf, hit_sz, g_l.hit_source, &source);
    read_at(hit_buf, hit_sz, g_l.hit_impact, &impact_id);
    read_at(hit_buf, hit_sz, g_l.hit_flags, &hit_flags);
    read_at(hit_buf, hit_sz, g_l.hit_health_change, &health_change);
    read_at(hit_buf, hit_sz, g_l.hit_weapon_cat, &weapon_cat);
    read_at(hit_buf, hit_sz, g_l.hit_damage_types, &damage_types);
    read_at(hit_buf, hit_sz, g_l.hit_attack_cat, &attack_cat);
    read_at(hit_buf, hit_sz, g_l.hit_reaction, &hit_reaction);
    read_at(hit_buf, hit_sz, g_l.hit_position, &pos);

    const uint32_t target = root_target != 0 ? root_target : raw_target;
    const uint32_t part = raw_target != 0 ? raw_target : target;

    float anim_scale = 1.0f, anim_alpha = 1.0f, anim_x = 0.0f, anim_y = 0.0f;
    uint8_t is_immune_byte = 0;
    uint32_t abs_amount = 0;
    bool have_rbp_block = false;
    if (g_rbp_span.ok) {
        const intptr_t rbp_lo = static_cast<intptr_t>(rbp) + static_cast<intptr_t>(g_rbp_span.start);
        uint8_t rbp_buf[kRbpReadBufMax];
        if (rbp_lo > 0 && env().read(rbp_buf, static_cast<uintptr_t>(rbp_lo), g_rbp_span.len)) {
            auto rbp_field = [&](int64_t rel, auto* out) {
                std::memcpy(out, rbp_buf + static_cast<size_t>(rel - g_rbp_span.start), sizeof(*out));
            };
            rbp_field(g_l.anim_state + g_l.anim_scale, &anim_scale);
            rbp_field(g_l.anim_state + g_l.anim_alpha, &anim_alpha);
            rbp_field(g_l.anim_x, &anim_x);
            rbp_field(g_l.anim_y, &anim_y);
            rbp_field(g_l.anim_immune, &is_immune_byte);
            rbp_field(g_l.draw_params, &abs_amount);
            have_rbp_block = true;
        }
    }
    if (!have_rbp_block) {
        const uintptr_t anim_base = static_cast<uintptr_t>(static_cast<intptr_t>(rbp) + g_l.anim_state);
        if (!env().read(&anim_scale, anim_base + static_cast<uintptr_t>(g_l.anim_scale), sizeof anim_scale) ||
            !env().read(&anim_alpha, anim_base + static_cast<uintptr_t>(g_l.anim_alpha), sizeof anim_alpha) ||
            !env().read(&anim_x, static_cast<uintptr_t>(static_cast<intptr_t>(rbp) + g_l.anim_x), sizeof anim_x) ||
            !env().read(&anim_y, static_cast<uintptr_t>(static_cast<intptr_t>(rbp) + g_l.anim_y), sizeof anim_y) ||
            !env().read(&is_immune_byte, static_cast<uintptr_t>(static_cast<intptr_t>(rbp) + g_l.anim_immune), 1))
            return;
        if (!env().read(&abs_amount, static_cast<uintptr_t>(static_cast<intptr_t>(rbp) + g_l.draw_params),
                        sizeof abs_amount)) {
            const int64_t hc64 = health_change;
            abs_amount = static_cast<uint32_t>(hc64 < 0 ? -hc64 : hc64);
        }
    }

    const bool is_immune = (is_immune_byte != 0);
    const bool is_resource = (game_instance_id == 0);

    float parent_pos[2]{};
    if (!env().read(parent_pos, rsp + static_cast<uintptr_t>(g_l.parent_pos), sizeof parent_pos)) return;

    const float canvas_x = parent_pos[0] + anim_x;
    const float canvas_y = parent_pos[1] + anim_y;
    float screen_x = 0.0f, screen_y = 0.0f;
    damagenumbers::compute_screen_pos(canvas_x, canvas_y, t_metrics.vx, t_metrics.vy, t_metrics.ppu, t_metrics.valid,
                                      &screen_x, &screen_y);

    float age_s = 0.0f, dur_s = 0.0f;
    const int64_t dur_ns = is_immune ? g_l.imm_duration_ns : g_l.norm_duration_ns;
    damagenumbers::compute_timing(t_now_ns, show_at_ns, dur_ns, &age_s, &dur_s);

    const uint64_t id = damagenumbers::synthesize_id(game_instance_id, show_at_ns, raw_target, health_change, hit_flags);
    const uint64_t epoch = g_epoch.load(std::memory_order_acquire);
    damagenumbers::Decision* found = t_decisions.find(id, t_frame, epoch);
    const bool first_frame = (found == nullptr);

    char orig_text[KILN_UI_DAMAGENUMBERS_TEXT_MAX + 1]{};
    bool has_orig_text = false;
    uint32_t orig_len = 0;

    damagenumbers::Decision local_dec{};
    if (!found) {
        orig_len = format_orig_text(xmm7, is_immune, abs_amount, orig_text, &has_orig_text);

        const auto list = snapshot_handlers();
        if (list && !list->empty()) {
            KilnUiDamageNumberEvent ev{};
            ev.size = sizeof ev;
            ev.event_flags = (is_immune ? KILN_UI_DMG_EVENT_IMMUNE_PATH : 0u) |
                             (is_resource ? KILN_UI_DMG_EVENT_RESOURCE_CHANGE : 0u) |
                             (has_orig_text ? KILN_UI_DMG_EVENT_HAS_TEXT : 0u);
            ev.id = id;
            ev.game_instance_id = game_instance_id;
            ev.target = target;
            ev.part = part;
            ev.attacker = root_source;
            ev.source = source;
            ev.impact_id = impact_id;
            ev.amount = abs_amount;
            ev.health_change = health_change;
            ev.hit_flags = hit_flags;
            ev.weapon_category = weapon_cat;
            ev.damage_types = damage_types;
            ev.hit_reaction = hit_reaction;
            ev.attack_category = attack_cat;
            ev.is_immune = is_immune ? 1 : 0;
            ev.is_resource_change = is_resource ? 1 : 0;
            ev.original_text_len = orig_len;
            ev.world_pos = KilnVec3{pos[0], pos[1], pos[2]};
            if (orig_len > 0) std::memcpy(ev.original_text, orig_text, orig_len);

            KilnUiDamageNumberEdit edit{};
            edit.size = sizeof edit;

            bool any_retired = false;
            for (const auto& sp : *list) {
                Handler& h = *sp;
                if (!h.live.load(std::memory_order_acquire)) continue;
                if (env().owner_alive && !env().owner_alive(h.owner)) continue;
                const bool ok =
                    env().call_damage_handler && env().call_damage_handler(h.fn, &ev, &edit, h.user);
                if (!ok) {
                    if (h.faults.fetch_add(1, std::memory_order_relaxed) + 1 >= kFaultLimit) {
                        h.live.store(false, std::memory_order_release);
                        any_retired = true;
                        logf(KILN_LOG_WARN, "kiln.ui.damagenumbers: isolated a handler after %u consecutive faults",
                             kFaultLimit);
                    }
                } else {
                    h.faults.store(0, std::memory_order_relaxed);
                }
            }
            if (any_retired) {
                std::lock_guard<std::mutex> lk(g_mu);
                publish_handlers_locked();
            }
            damagenumbers::sanitize_edit(edit, &local_dec);
        }
        local_dec.id = id;
        local_dec.last_seen_frame = t_frame;
        t_decisions.upsert(local_dec, epoch);
        found = &local_dec;
    }

    const bool effective_hide = g_global_hidden.load(std::memory_order_acquire) || found->hide;

    KilnUiDamageNumberSnapshot snap{};
    snap.size = sizeof snap;
    snap.snapshot_flags = (effective_hide ? KILN_UI_DMG_SNAP_HIDDEN : 0u) |
                          ((found->edit_flags & KILN_UI_DMG_EDIT_TEXT) ? KILN_UI_DMG_SNAP_CUSTOM_TEXT : 0u) |
                          ((found->edit_flags & KILN_UI_DMG_EDIT_COLOR) ? KILN_UI_DMG_SNAP_CUSTOM_COLOR : 0u);
    snap.id = id;
    snap.game_instance_id = game_instance_id;
    snap.target = target;
    snap.part = part;
    snap.attacker = root_source;
    snap.source = source;
    snap.impact_id = impact_id;
    snap.amount = abs_amount;
    snap.health_change = health_change;
    snap.hit_flags = hit_flags;
    snap.weapon_category = weapon_cat;
    snap.damage_types = damage_types;
    snap.hit_reaction = hit_reaction;
    snap.attack_category = attack_cat;
    snap.is_immune = is_immune ? 1 : 0;
    snap.is_resource_change = is_resource ? 1 : 0;
    snap.rgba = (found->edit_flags & KILN_UI_DMG_EDIT_COLOR) ? found->rgba : 0u;
    snap.world_pos = KilnVec3{pos[0], pos[1], pos[2]};
    snap.screen_x = screen_x;
    snap.screen_y = screen_y;
    snap.canvas_x = canvas_x;
    snap.canvas_y = canvas_y;
    snap.age_seconds = age_s;
    snap.duration_seconds = dur_s;
    snap.alpha = anim_alpha;
    snap.scale = anim_scale;

    if (found->edit_flags & KILN_UI_DMG_EDIT_TEXT) {
        snap.text_len = found->text_len;
        if (found->text_len > 0) std::memcpy(snap.text, found->text, found->text_len);
    } else {
        if (!has_orig_text) orig_len = format_orig_text(xmm7, is_immune, abs_amount, orig_text, &has_orig_text);
        snap.text_len = orig_len;
        if (orig_len > 0) std::memcpy(snap.text, orig_text, orig_len);
    }
    g_live.push_staged(snap);

    const bool has_visible_inline_label =
        apply_label_decisions(rbx, r15, saved, first_frame, found, t_frame, epoch);

    if (effective_hide) {
        if (!is_immune && has_visible_inline_label && !g_global_labels_hidden.load(std::memory_order_acquire)) {
            t_cur.active = true;
            t_cur.hide_value_only = true;
            return;
        }
        *visible = 0;  // makes `test al, al; je out` skip ChildFrame, text & Crit!/Weakspot cleanly
        t_cur = CurrentDraw{};
        return;
    }

    if (found->edit_flags & (KILN_UI_DMG_EDIT_TEXT | KILN_UI_DMG_EDIT_COLOR)) {
        t_cur.active = true;
        t_cur.hide_value_only = false;
        t_cur.edit_flags = found->edit_flags;
        t_cur.abgr = found->abgr;
        t_cur.text_len = found->text_len;
        t_cur.text_fnv = found->text_fnv;
        if (found->text_len > 0) std::memcpy(t_cur.text, found->text, found->text_len);
        t_cur.text[found->text_len] = '\0';
    }
}

void KILN_CALL on_after_anim(KilnRegisters* r, void*) {
    if (!r) {
        t_cur = CurrentDraw{};
        t_saved_target = SavedTargetLabels{};
        return;
    }
    uint8_t visible = static_cast<uint8_t>(r->rax & 0xFFu);
    KilnXmm xmm7{};
    static_assert(sizeof(r->xmm7) == sizeof(xmm7));
    std::memcpy(&xmm7, &r->xmm7, sizeof xmm7);
    handle_after_anim(&visible, r->r14, r->rbp, r->rsp, xmm7, r->rbx, r->r15);
    if (visible == 0 && (r->rax & 0xFFu) != 0) r->rax = 0;
}

bool draw_value_should_cancel() {
    if (g_ready.load(std::memory_order_acquire) == 1 && t_in_do_all && t_cur.active && t_cur.hide_value_only) {
        t_cur = CurrentDraw{};
        return true;
    }
    return false;
}

void KILN_CALL hk_draw_value(void* anim_ctx, void* style_params) {
    DrawValueFn orig = g_orig_draw_value;
    if (!orig) return;
    if (draw_value_should_cancel()) return;
    orig(anim_ctx, style_params);
}

void write_game_text_fields(uintptr_t ptr_len_addr, uintptr_t fnv_addr, const char* text, uint32_t len, uint64_t fnv) {
    if (!ptr_len_addr || !fnv_addr || !env().write) return;
    struct PtrLen {
        const char* ptr;
        uint64_t len;
    } pl{text, len};
    env().write(ptr_len_addr, &pl, sizeof pl);
    env().write(fnv_addr, &fnv, sizeof fnv);
}

void write_game_text(uintptr_t addr, const char* text, uint32_t len, uint64_t fnv) {
    write_game_text_fields(addr, addr + offsetof(damagenumbers::GameText, fnv64), text, len, fnv);
}

void write_text_color(uintptr_t obj_addr, uint32_t abgr) {
    if (!obj_addr || !env().read || !env().write) return;
    uint16_t flags = 0;
    uint8_t bits = 0;
    const bool write_c2 = ((abgr >> 24) & 0xFFu) < 255u;
    uint32_t c2 = 0;
    bool have_obj = false;
    if (g_obj_span.ok && g_obj_span.start >= 0) {
        uint8_t obj_buf[damagenumbers::kMaxObjSpan];
        if (env().read(obj_buf, obj_addr + static_cast<uintptr_t>(g_obj_span.start), g_obj_span.len)) {
            std::memcpy(&flags, obj_buf + static_cast<size_t>(g_l.obj_flags - g_obj_span.start), sizeof flags);
            bits = obj_buf[static_cast<size_t>(g_l.obj_bits - g_obj_span.start)];
            if (write_c2) {
                std::memcpy(&c2, obj_buf + static_cast<size_t>(g_l.obj_color2 - g_obj_span.start), sizeof c2);
            }
            have_obj = true;
        }
    }
    if (!have_obj) {
        if (!env().read(&flags, obj_addr + static_cast<uintptr_t>(g_l.obj_flags), sizeof flags)) return;
        if (!env().read(&bits, obj_addr + static_cast<uintptr_t>(g_l.obj_bits), sizeof bits)) return;
        if (write_c2 && !env().read(&c2, obj_addr + static_cast<uintptr_t>(g_l.obj_color2), sizeof c2)) return;
    }

    const size_t span = static_cast<size_t>(std::max({g_l.obj_color + 4, g_l.obj_color2 + 4, g_l.obj_flags + 2,
                                                      g_l.obj_flags2 + 2, g_l.obj_bits + 1}));
    if (span > damagenumbers::kMaxObjSpan) return;
    uint8_t buf[damagenumbers::kMaxObjSpan]{};
    buf[g_l.obj_bits] = bits;
    std::memcpy(buf + g_l.obj_flags, &flags, 2);
    if (write_c2) std::memcpy(buf + g_l.obj_color2, &c2, 4);
    damagenumbers::apply_text_color_to_object(buf, g_l, abgr);

    const uint16_t zero = 0;
    env().write(obj_addr + static_cast<uintptr_t>(g_l.obj_bits), buf + g_l.obj_bits, 1);
    env().write(obj_addr + static_cast<uintptr_t>(g_l.obj_flags), buf + g_l.obj_flags, 2);
    env().write(obj_addr + static_cast<uintptr_t>(g_l.obj_flags2), &zero, 2);
    env().write(obj_addr + static_cast<uintptr_t>(g_l.obj_color), buf + g_l.obj_color, 4);
    if (write_c2) {
        env().write(obj_addr + static_cast<uintptr_t>(g_l.obj_color2), buf + g_l.obj_color2, 4);
    }
}

void handle_val_after_format(uintptr_t rbp) {
    if (!t_in_do_all || !t_cur.active) return;
    if (!(t_cur.edit_flags & KILN_UI_DMG_EDIT_TEXT)) return;
    const uintptr_t buf = static_cast<uintptr_t>(static_cast<intptr_t>(rbp) + g_l.text_buf);
    write_game_text(buf, t_cur.text, t_cur.text_len, t_cur.text_fnv);
}

void KILN_CALL on_val_after_format(KilnRegisters* r, void*) {
    if (!r) return;
    handle_val_after_format(r->rbp);
}

void handle_val_after_textline(uintptr_t rbp) {
    if (!t_in_do_all || !t_cur.active) {
        t_cur = CurrentDraw{};
        return;
    }
    if (t_cur.edit_flags & KILN_UI_DMG_EDIT_COLOR) {
        write_text_color(rbp + static_cast<uintptr_t>(g_l.text_obj), t_cur.abgr);
    }
    t_cur = CurrentDraw{};
}

void KILN_CALL on_val_after_textline(KilnRegisters* r, void*) {
    if (!r) {
        t_cur = CurrentDraw{};
        return;
    }
    handle_val_after_textline(r->rbp);
}

void handle_immune_text_call(uintptr_t rsp) {
    if (!t_in_do_all || !t_cur.active) return;
    if (!(t_cur.edit_flags & KILN_UI_DMG_EDIT_TEXT)) return;
    write_game_text(rsp + static_cast<uintptr_t>(g_l.imm_view), t_cur.text, t_cur.text_len, t_cur.text_fnv);
}

void KILN_CALL on_immune_text_call(KilnRegisters* r, void*) {
    if (!r) return;
    handle_immune_text_call(r->rsp);
}

void handle_immune_draw_call(uintptr_t rbp) {
    if (!t_in_do_all || !t_cur.active) {
        t_cur = CurrentDraw{};
        return;
    }
    if (t_cur.edit_flags & KILN_UI_DMG_EDIT_COLOR) {
        write_text_color(rbp + static_cast<uintptr_t>(g_l.imm_text_obj), t_cur.abgr);
    }
    t_cur = CurrentDraw{};
}

void KILN_CALL on_immune_draw_call(KilnRegisters* r, void*) {
    if (!r) {
        t_cur = CurrentDraw{};
        return;
    }
    handle_immune_draw_call(r->rbp);
}

void draw_labels_before(const void** timestamps_io) {
    if (g_ready.load(std::memory_order_acquire) != 1) return;
    const int slot = t_lbl_call_depth;
    ++t_lbl_call_depth;
    if (slot < kLblCallStackMax) {
        t_lbl_call_prev[slot] = t_lbl_call;
        t_lbl_call_pushed[slot] = 1;
    }
    t_lbl_call = ActiveLabelCall{};

    if (!timestamps_io || !*timestamps_io) return;
    if (g_global_labels_hidden.load(std::memory_order_acquire)) {
        *timestamps_io = kZeroLabelTimestamps;
        return;
    }

    int64_t local_ts[KILN_UI_DMG_LABEL_COUNT]{};
    const uintptr_t ptr = reinterpret_cast<uintptr_t>(*timestamps_io);
    if (!env().read || !env().read(local_ts, ptr, sizeof local_ts)) return;

    const uint64_t frame = g_frame_counter.load(std::memory_order_acquire);
    const uint64_t epoch = g_epoch.load(std::memory_order_acquire);
    std::lock_guard<std::mutex> lk(g_label_mu);
    for (uint32_t s = 0; s < KILN_UI_DMG_LABEL_COUNT; ++s) {
        if (local_ts[s] == 0) continue;
        const damagenumbers::LabelSlotOverride* ov = g_label_overrides.find(ptr, s, local_ts[s], frame, epoch);
        if (!ov) continue;
        t_lbl_call.active = true;
        ActiveLabelSlot& dst = t_lbl_call.slots[s];
        dst.has_text = ov->has_text;
        dst.has_color = ov->has_color;
        dst.abgr = ov->abgr;
        dst.text_len = ov->text_len;
        dst.text_fnv = ov->text_fnv;
        if (ov->text_len > 0) std::memcpy(dst.text, ov->text, ov->text_len + 1);
    }
}

void draw_labels_after() {
    if (t_lbl_call_depth <= 0) return;
    --t_lbl_call_depth;
    if (t_lbl_call_depth < kLblCallStackMax) {
        if (t_lbl_call_pushed[t_lbl_call_depth]) {
            t_lbl_call = t_lbl_call_prev[t_lbl_call_depth];
            t_lbl_call_pushed[t_lbl_call_depth] = 0;
        }
    } else {
        t_lbl_call = ActiveLabelCall{};
    }
}

void KILN_CALL hk_draw_labels(const int64_t* timestamps, uint16_t align) {
    DrawLabelsFn orig = g_orig_draw_labels;
    if (!orig) return;
    if (g_ready.load(std::memory_order_acquire) != 1 || !timestamps) {
        orig(timestamps, align);
        return;
    }
    if (g_global_labels_hidden.load(std::memory_order_acquire)) {
        orig(kZeroLabelTimestamps, align);
        return;
    }

    int64_t local_ts[KILN_UI_DMG_LABEL_COUNT]{};
    if (!env().read || !env().read(local_ts, reinterpret_cast<uintptr_t>(timestamps), sizeof local_ts)) {
        orig(timestamps, align);
        return;
    }

    const ScopedValue<ActiveLabelCall> lbl_guard(t_lbl_call, ActiveLabelCall{});
    const uintptr_t ptr = reinterpret_cast<uintptr_t>(timestamps);
    const uint64_t frame = g_frame_counter.load(std::memory_order_acquire);
    const uint64_t epoch = g_epoch.load(std::memory_order_acquire);

    {
        std::lock_guard<std::mutex> lk(g_label_mu);
        for (uint32_t s = 0; s < KILN_UI_DMG_LABEL_COUNT; ++s) {
            if (local_ts[s] == 0) continue;
            const damagenumbers::LabelSlotOverride* ov = g_label_overrides.find(ptr, s, local_ts[s], frame, epoch);
            if (!ov) continue;
            t_lbl_call.active = true;
            ActiveLabelSlot& dst = t_lbl_call.slots[s];
            dst.has_text = ov->has_text;
            dst.has_color = ov->has_color;
            dst.abgr = ov->abgr;
            dst.text_len = ov->text_len;
            dst.text_fnv = ov->text_fnv;
            if (ov->text_len > 0) std::memcpy(dst.text, ov->text, ov->text_len + 1);
        }
    }

    orig(timestamps, align);
}

void handle_label_text_call(uint64_t slot, uintptr_t rsp, uintptr_t rbp) {
    if (!t_lbl_call.active) return;
    if (slot >= KILN_UI_DMG_LABEL_COUNT) return;
    const ActiveLabelSlot& ov = t_lbl_call.slots[slot];
    if (!ov.has_text) return;
    const uintptr_t view_addr = rsp + static_cast<uintptr_t>(g_l.lbl_view);
    const uintptr_t fnv_addr = static_cast<uintptr_t>(static_cast<intptr_t>(rbp) + g_l.lbl_fnv);
    write_game_text_fields(view_addr, fnv_addr, ov.text, ov.text_len, ov.text_fnv);
}

void KILN_CALL on_label_text_call(KilnRegisters* r, void*) {
    if (!r) return;
    handle_label_text_call(r->rsi, r->rsp, r->rbp);
}

void handle_label_draw_call(uint64_t slot, uintptr_t rbp) {
    if (!t_lbl_call.active) return;
    if (slot >= KILN_UI_DMG_LABEL_COUNT) return;
    const ActiveLabelSlot& ov = t_lbl_call.slots[slot];
    if (!ov.has_color) return;
    write_text_color(rbp + static_cast<uintptr_t>(g_l.lbl_text_obj), ov.abgr);
}

void KILN_CALL on_label_draw_call(KilnRegisters* r, void*) {
    if (!r) return;
    handle_label_draw_call(r->rsi, r->rbp);
}

bool ensure_prepared_locked() {
    const int ready = g_ready.load(std::memory_order_acquire);
    if (ready == 1) return true;
    if (ready < 0) return false;

    damagenumbers::Layout l{};
    HookSites sites{};
    std::string why;
    if (!read_sigdb_and_types(&l, &sites, &why)) {
        set_refused(why.c_str());
        return false;
    }
    const KilnGateFunctionsApi* api = gf_api();
    const bool use_frame_gf = gf_use_or_prod(api, api && gf::ui::gameUiFrame::is_resolved(api));
    const bool use_do_all_gf = gf_use_or_prod(api, api && gf::ui::doAllDamagePoints::is_resolved(api));
    const bool use_draw_value_gf = gf_use_or_prod(api, api && gf::ui::drawDamageNumberValue::is_resolved(api));
    const bool use_draw_labels_gf = gf_use_or_prod(api, api && gf::ui::drawDamageLabels::is_resolved(api));
    const bool use_val_fmt_gf =
        gf_use_or_prod(api, api && gf::ui::drawDamageNumberValue::tap_afterFormat::is_resolved(api));
    const bool use_val_line_gf =
        gf_use_or_prod(api, api && gf::ui::drawDamageNumberValue::tap_afterTextLine::is_resolved(api));
    const bool use_imm_text_gf =
        gf_use_or_prod(api, api && gf::ui::drawDamageNumber::tap_immuneTextCall::is_resolved(api));
    const bool use_imm_draw_gf =
        gf_use_or_prod(api, api && gf::ui::drawDamageNumber::tap_immuneDrawCall::is_resolved(api));
    const bool use_before_stamps_gf =
        gf_use_or_prod(api, api && gf::ui::drawDamageNumber::tap_beforeLabelStamps::is_resolved(api));
    const bool use_after_anim_gf =
        gf_use_or_prod(api, api && gf::ui::drawDamageNumber::tap_afterAnim::is_resolved(api));
    const bool use_lbl_text_gf =
        gf_use_or_prod(api, api && gf::ui::drawDamageLabels::tap_textCall::is_resolved(api));
    const bool use_lbl_draw_gf =
        gf_use_or_prod(api, api && gf::ui::drawDamageLabels::tap_drawCall::is_resolved(api));

    const bool need_raw = !use_frame_gf || !use_do_all_gf || !use_draw_value_gf || !use_draw_labels_gf;
    const bool need_mid = !use_val_fmt_gf || !use_val_line_gf || !use_imm_text_gf || !use_imm_draw_gf ||
                          !use_before_stamps_gf || !use_after_anim_gf || !use_lbl_text_gf || !use_lbl_draw_gf;
    if ((need_raw && !env().hook_raw) || (need_mid && !env().hook_mid)) {
        set_refused("kiln.hooks is not available");
        return false;
    }

    g_l = l;
    g_sites = sites;
    compute_read_spans(l);

    auto rollback = [&](const char* reason) {
        g_gf_subs->reset();
        g_orig_game_ui_frame = nullptr;
        g_orig_do_all = nullptr;
        g_orig_draw_value = nullptr;
        g_orig_draw_labels = nullptr;
        set_refused(reason);
        return false;
    };

    if (use_frame_gf) {
        // Subscribe AFTER before BEFORE so every active frame closes cleanly.
        g_gf_subs->game_ui_frame_after = gf::ui::gameUiFrame::after(
            api, 0, [](const gf::ui::gameUiFrame::AfterEvent&) { game_ui_frame_after(); },
            80, 0, "ui.damage_numbers/GameUiFrame");
        if (g_gf_subs->game_ui_frame_after.ok()) {
            g_gf_subs->game_ui_frame_before = gf::ui::gameUiFrame::before(
                api, 0, [](const gf::ui::gameUiFrame::BeforeEvent& ev) { game_ui_frame_before(ev.uiSystem); },
                80, 0, "ui.damage_numbers/GameUiFrame");
        }
        if (!g_gf_subs->game_ui_frame_after.ok() || !g_gf_subs->game_ui_frame_before.ok()) {
            return rollback("could not hook ui/GameUiFrame");
        }
    } else {
        if (env().hook_raw(sites.game_ui_frame, "ui.damage_numbers/GameUiFrame", 80,
                           reinterpret_cast<void*>(&hk_game_ui_frame),
                           reinterpret_cast<void**>(&g_orig_game_ui_frame)) != KILN_OK ||
            !g_orig_game_ui_frame) {
            return rollback("could not hook ui/GameUiFrame");
        }
    }

    if (use_do_all_gf) {
        g_gf_subs->do_all_after = gf::ui::doAllDamagePoints::after(
            api, 0, [](gf::ui::doAllDamagePoints::AfterEvent&) { do_all_after(); },
            0, 0, "ui.damage_numbers/DoAllDamagePoints");
        if (g_gf_subs->do_all_after.ok()) {
            g_gf_subs->do_all_before = gf::ui::doAllDamagePoints::before(
                api, 0, [](gf::ui::doAllDamagePoints::BeforeEvent&) { do_all_before(); },
                0, 0, "ui.damage_numbers/DoAllDamagePoints");
        }
        if (!g_gf_subs->do_all_after.ok() || !g_gf_subs->do_all_before.ok()) {
            return rollback("could not hook ui/DoAllDamagePoints");
        }
    } else {
        if (env().hook_raw(sites.do_all, "ui.damage_numbers/DoAllDamagePoints", 0, reinterpret_cast<void*>(&hk_do_all),
                           reinterpret_cast<void**>(&g_orig_do_all)) != KILN_OK ||
            !g_orig_do_all) {
            return rollback("could not hook ui/DoAllDamagePoints");
        }
    }

    if (use_draw_value_gf) {
        g_gf_subs->draw_value_before = gf::ui::drawDamageNumberValue::before(
            api, 0,
            [](gf::ui::drawDamageNumberValue::BeforeEvent& ev) {
                if (draw_value_should_cancel()) ev.cancel();
            },
            0, 0, "ui.damage_numbers/DrawDamageNumberValue");
        if (!g_gf_subs->draw_value_before.ok()) {
            return rollback("could not hook ui/DrawDamageNumberValue");
        }
    } else {
        if (env().hook_raw(sites.draw_value, "ui.damage_numbers/DrawDamageNumberValue", 0,
                           reinterpret_cast<void*>(&hk_draw_value),
                           reinterpret_cast<void**>(&g_orig_draw_value)) != KILN_OK ||
            !g_orig_draw_value) {
            return rollback("could not hook ui/DrawDamageNumberValue");
        }
    }

    if (use_draw_labels_gf) {
        // Subscribe AFTER before BEFORE so unwind-safe AfterGuard always restores t_lbl_call.
        g_gf_subs->draw_labels_after = gf::ui::drawDamageLabels::after(
            api, 0, [](const gf::ui::drawDamageLabels::AfterEvent&) { draw_labels_after(); },
            0, 0, "ui.damage_numbers/DrawDamageLabels");
        if (g_gf_subs->draw_labels_after.ok()) {
            g_gf_subs->draw_labels_before = gf::ui::drawDamageLabels::before(
                api, 0, [](gf::ui::drawDamageLabels::BeforeEvent& ev) { draw_labels_before(&ev.timestamps); },
                0, 0, "ui.damage_numbers/DrawDamageLabels");
        }
        if (!g_gf_subs->draw_labels_after.ok() || !g_gf_subs->draw_labels_before.ok()) {
            return rollback("could not hook ui/DrawDamageLabels");
        }
    } else {
        if (env().hook_raw(sites.draw_labels, "ui.damage_numbers/DrawDamageLabels", 0,
                           reinterpret_cast<void*>(&hk_draw_labels),
                           reinterpret_cast<void**>(&g_orig_draw_labels)) != KILN_OK ||
            !g_orig_draw_labels) {
            return rollback("could not hook ui/DrawDamageLabels");
        }
    }

    if (use_val_fmt_gf) {
        g_gf_subs->val_after_fmt = gf::ui::drawDamageNumberValue::tap_afterFormat::observe(
            api, 0,
            [](const gf::ui::drawDamageNumberValue::tap_afterFormat::Event& ev) {
                handle_val_after_format(reinterpret_cast<uintptr_t>(ev.frameBase));
            },
            0, 0, "ui.damage_numbers/DmgValAfterFormat");
        if (!g_gf_subs->val_after_fmt.ok()) return rollback("a damage-number mid hook was refused");
    } else if (env().hook_mid(sites.val_after_fmt, "ui.damage_numbers/DmgValAfterFormat", &on_val_after_format) !=
               KILN_OK) {
        return rollback("a damage-number mid hook was refused");
    }

    if (use_val_line_gf) {
        g_gf_subs->val_after_line = gf::ui::drawDamageNumberValue::tap_afterTextLine::observe(
            api, 0,
            [](const gf::ui::drawDamageNumberValue::tap_afterTextLine::Event& ev) {
                handle_val_after_textline(reinterpret_cast<uintptr_t>(ev.frameBase));
            },
            0, 0, "ui.damage_numbers/DmgValAfterTextLine");
        if (!g_gf_subs->val_after_line.ok()) return rollback("a damage-number mid hook was refused");
    } else if (env().hook_mid(sites.val_after_line, "ui.damage_numbers/DmgValAfterTextLine", &on_val_after_textline) !=
               KILN_OK) {
        return rollback("a damage-number mid hook was refused");
    }

    if (use_imm_text_gf) {
        g_gf_subs->imm_text_call = gf::ui::drawDamageNumber::tap_immuneTextCall::observe(
            api, 0,
            [](const gf::ui::drawDamageNumber::tap_immuneTextCall::Event& ev) {
                handle_immune_text_call(reinterpret_cast<uintptr_t>(ev.stackPtr));
            },
            0, 0, "ui.damage_numbers/DmgImmuneTextCall");
        if (!g_gf_subs->imm_text_call.ok()) return rollback("a damage-number mid hook was refused");
    } else if (env().hook_mid(sites.imm_text_call, "ui.damage_numbers/DmgImmuneTextCall", &on_immune_text_call) !=
               KILN_OK) {
        return rollback("a damage-number mid hook was refused");
    }

    if (use_imm_draw_gf) {
        g_gf_subs->imm_draw_call = gf::ui::drawDamageNumber::tap_immuneDrawCall::observe(
            api, 0,
            [](const gf::ui::drawDamageNumber::tap_immuneDrawCall::Event& ev) {
                handle_immune_draw_call(reinterpret_cast<uintptr_t>(ev.frameBase));
            },
            0, 0, "ui.damage_numbers/DmgImmuneDrawCall");
        if (!g_gf_subs->imm_draw_call.ok()) return rollback("a damage-number mid hook was refused");
    } else if (env().hook_mid(sites.imm_draw_call, "ui.damage_numbers/DmgImmuneDrawCall", &on_immune_draw_call) !=
               KILN_OK) {
        return rollback("a damage-number mid hook was refused");
    }

    if (use_before_stamps_gf) {
        g_gf_subs->before_label_stamps = gf::ui::drawDamageNumber::tap_beforeLabelStamps::observe(
            api, 0,
            [](const gf::ui::drawDamageNumber::tap_beforeLabelStamps::Event& ev) {
                handle_before_label_stamps(reinterpret_cast<uintptr_t>(ev.targetUiInfo),
                                           reinterpret_cast<uintptr_t>(ev.frameBase));
            },
            0, 0, "ui.damage_numbers/DmgBeforeLabelStamps");
        if (!g_gf_subs->before_label_stamps.ok()) return rollback("a damage-number mid hook was refused");
    } else if (env().hook_mid(sites.before_label_stamps, "ui.damage_numbers/DmgBeforeLabelStamps",
                              &on_before_label_stamps) != KILN_OK) {
        return rollback("a damage-number mid hook was refused");
    }

    if (use_after_anim_gf) {
        g_gf_subs->after_anim = gf::ui::drawDamageNumber::tap_afterAnim::modify(
            api, 0,
            [](gf::ui::drawDamageNumber::tap_afterAnim::ModifyEvent& ev) {
                handle_after_anim(&ev.visible, reinterpret_cast<uintptr_t>(ev.entry),
                                  reinterpret_cast<uintptr_t>(ev.frameBase), reinterpret_cast<uintptr_t>(ev.stackPtr),
                                  ev.immuneTextXmm, reinterpret_cast<uintptr_t>(ev.instance),
                                  reinterpret_cast<uintptr_t>(ev.targetUiInfo));
            },
            0, 0, "ui.damage_numbers/DmgNumberAfterAnim");
        if (!g_gf_subs->after_anim.ok()) return rollback("a damage-number mid hook was refused");
    } else if (env().hook_mid(sites.after_anim, "ui.damage_numbers/DmgNumberAfterAnim", &on_after_anim) != KILN_OK) {
        return rollback("a damage-number mid hook was refused");
    }

    if (use_lbl_text_gf) {
        g_gf_subs->lbl_text_call = gf::ui::drawDamageLabels::tap_textCall::observe(
            api, 0,
            [](const gf::ui::drawDamageLabels::tap_textCall::Event& ev) {
                handle_label_text_call(ev.slotIndex, reinterpret_cast<uintptr_t>(ev.stackPtr),
                                       reinterpret_cast<uintptr_t>(ev.frameBase));
            },
            0, 0, "ui.damage_numbers/DmgLabelTextCall");
        if (!g_gf_subs->lbl_text_call.ok()) return rollback("a damage-number mid hook was refused");
    } else if (env().hook_mid(sites.lbl_text_call, "ui.damage_numbers/DmgLabelTextCall", &on_label_text_call) !=
               KILN_OK) {
        return rollback("a damage-number mid hook was refused");
    }

    if (use_lbl_draw_gf) {
        g_gf_subs->lbl_draw_call = gf::ui::drawDamageLabels::tap_drawCall::observe(
            api, 0,
            [](const gf::ui::drawDamageLabels::tap_drawCall::Event& ev) {
                handle_label_draw_call(ev.slotIndex, reinterpret_cast<uintptr_t>(ev.frameBase));
            },
            0, 0, "ui.damage_numbers/DmgLabelDrawCall");
        if (!g_gf_subs->lbl_draw_call.ok()) return rollback("a damage-number mid hook was refused");
    } else if (env().hook_mid(sites.lbl_draw_call, "ui.damage_numbers/DmgLabelDrawCall", &on_label_draw_call) !=
               KILN_OK) {
        return rollback("a damage-number mid hook was refused");
    }

    if (!g_ui_tick_subscribed.load(std::memory_order_acquire) && env().subscribe_ui_tick) {
        if (env().subscribe_ui_tick(&on_ui_tick, nullptr)) {
            g_ui_tick_subscribed.store(true, std::memory_order_release);
        }
    }

    g_ready.store(1, std::memory_order_release);
    g_reason.clear();
    return true;
}

KilnResult KILN_CALL api_prepare(KilnUiDamageNumbersStatus* status) {
    if (!status || status->size < sizeof(KilnUiDamageNumbersStatus)) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lk(g_mu);
    const bool ready = ensure_prepared_locked();
    std::memset(status, 0, sizeof *status);
    status->size = sizeof *status;
    status->ready = ready ? 1u : 0u;
    status->hidden = g_global_hidden.load(std::memory_order_acquire) ? 1u : 0u;
    const auto list = snapshot_handlers();
    status->subscriber_count = list ? static_cast<uint32_t>(list->size()) : 0u;
    status->live_count = g_live.committed_count();
    status->labels_hidden = g_global_labels_hidden.load(std::memory_order_acquire) ? 1u : 0u;
    status->frame = g_frame_counter.load(std::memory_order_acquire);
    if (!ready) {
        std::snprintf(status->reason, sizeof status->reason, "%s", g_reason.c_str());
    }
    return KILN_OK;
}

KilnResult KILN_CALL api_set_hidden(KilnOwner owner, uint32_t hidden) {
    if (env().client_side && !env().client_side()) return KILN_ERR_UNAVAILABLE;
    if (owner && env().owner_alive && !env().owner_alive(owner)) return KILN_ERR_REVOKED;
    std::lock_guard<std::mutex> lk(g_mu);
    if (owner && env().owner_alive && !env().owner_alive(owner)) return KILN_ERR_REVOKED;
    if (!ensure_prepared_locked()) return KILN_ERR_UNAVAILABLE;
    if (hidden) {
        if (std::find(g_hidden_owners.begin(), g_hidden_owners.end(), owner) == g_hidden_owners.end()) {
            g_hidden_owners.push_back(owner);
        }
        g_global_hidden.store(true, std::memory_order_release);
    } else {
        g_hidden_owners.clear();
        g_global_hidden.store(false, std::memory_order_release);
    }
    return KILN_OK;
}

KilnResult KILN_CALL api_get_hidden(uint32_t* hidden) {
    if (!hidden) return KILN_ERR_INVALID_ARGUMENT;
    *hidden = g_global_hidden.load(std::memory_order_acquire) ? 1u : 0u;
    return KILN_OK;
}

KilnResult KILN_CALL api_subscribe(KilnOwner owner, int32_t order, KilnUiDamageNumberFn fn, void* user,
                                   KilnHandle* handle) {
    if (!fn || !handle) return KILN_ERR_INVALID_ARGUMENT;
    *handle = 0;
    if (env().client_side && !env().client_side()) return KILN_ERR_UNAVAILABLE;
    if (owner && env().owner_alive && !env().owner_alive(owner)) return KILN_ERR_REVOKED;
    std::lock_guard<std::mutex> lk(g_mu);
    if (owner && env().owner_alive && !env().owner_alive(owner)) return KILN_ERR_REVOKED;
    if (!ensure_prepared_locked()) return KILN_ERR_UNAVAILABLE;
    auto h = std::make_shared<Handler>();
    h->handle = g_next_handle++;
    h->owner = owner;
    h->order = order;
    h->seq = g_next_seq++;
    h->fn = fn;
    h->user = user;
    g_handler_storage.push_back(h);
    publish_handlers_locked();
    *handle = h->handle;
    return KILN_OK;
}

KilnResult KILN_CALL api_unsubscribe(KilnHandle handle) {
    if (!handle) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard<std::mutex> lk(g_mu);
    bool removed = false;
    for (auto it = g_handler_storage.begin(); it != g_handler_storage.end();) {
        if ((*it)->handle == handle) {
            (*it)->live.store(false, std::memory_order_release);
            it = g_handler_storage.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    if (!removed) return KILN_ERR_NOT_FOUND;
    publish_handlers_locked();
    return KILN_OK;
}

KilnResult KILN_CALL api_copy_live(KilnUiDamageNumberSnapshot* out, uint32_t capacity, uint32_t* count,
                                   uint64_t* frame) {
    if (!count) return KILN_ERR_INVALID_ARGUMENT;
    if (!out && capacity > 0) return KILN_ERR_INVALID_ARGUMENT;
    g_live.copy(out, capacity, count, frame);
    return KILN_OK;
}

KilnResult KILN_CALL api_set_labels_hidden(KilnOwner owner, uint32_t hidden) {
    if (env().client_side && !env().client_side()) return KILN_ERR_UNAVAILABLE;
    if (owner && env().owner_alive && !env().owner_alive(owner)) return KILN_ERR_REVOKED;
    std::lock_guard<std::mutex> lk(g_mu);
    if (owner && env().owner_alive && !env().owner_alive(owner)) return KILN_ERR_REVOKED;
    if (!ensure_prepared_locked()) return KILN_ERR_UNAVAILABLE;
    if (hidden) {
        if (std::find(g_labels_hidden_owners.begin(), g_labels_hidden_owners.end(), owner) ==
            g_labels_hidden_owners.end()) {
            g_labels_hidden_owners.push_back(owner);
        }
        g_global_labels_hidden.store(true, std::memory_order_release);
    } else {
        g_labels_hidden_owners.clear();
        g_global_labels_hidden.store(false, std::memory_order_release);
    }
    return KILN_OK;
}

KilnResult KILN_CALL api_get_labels_hidden(uint32_t* hidden) {
    if (!hidden) return KILN_ERR_INVALID_ARGUMENT;
    *hidden = g_global_labels_hidden.load(std::memory_order_acquire) ? 1u : 0u;
    return KILN_OK;
}

const KilnUiDamageNumbersApi g_api = {
    {sizeof(KilnUiDamageNumbersApi), KILN_UI_DAMAGENUMBERS_VERSION},
    &api_prepare,
    &api_set_hidden,
    &api_get_hidden,
    &api_subscribe,
    &api_unsubscribe,
    &api_copy_live,
    &api_set_labels_hidden,
    &api_get_labels_hidden,
};

}  // namespace dn
}  // namespace

const KilnUiDamageNumbersApi* damagenumbers_table() { return &dn::g_api; }

void damagenumbers_owner_retired(KilnOwner owner) {
    std::lock_guard<std::mutex> lk(dn::g_mu);
    bool removed = false;
    for (auto it = dn::g_handler_storage.begin(); it != dn::g_handler_storage.end();) {
        if ((*it)->owner == owner) {
            (*it)->live.store(false, std::memory_order_release);
            it = dn::g_handler_storage.erase(it);
            removed = true;
        } else {
            ++it;
        }
    }
    if (removed) dn::publish_handlers_locked();
    if (owner != 0) {
        dn::g_hidden_owners.erase(
            std::remove(dn::g_hidden_owners.begin(), dn::g_hidden_owners.end(), owner),
            dn::g_hidden_owners.end());
        if (dn::g_hidden_owners.empty()) {
            dn::g_global_hidden.store(false, std::memory_order_release);
        }
        dn::g_labels_hidden_owners.erase(
            std::remove(dn::g_labels_hidden_owners.begin(), dn::g_labels_hidden_owners.end(), owner),
            dn::g_labels_hidden_owners.end());
        if (dn::g_labels_hidden_owners.empty()) {
            dn::g_global_labels_hidden.store(false, std::memory_order_release);
        }
    }
}

void KILN_CALL damagenumbers_world_event(const KilnWorldEvent* event, void*) {
    if (event && event->kind == KILN_WORLD_CLIENT) {
        dn::g_live.reset();
        {
            std::lock_guard<std::mutex> lk(dn::g_label_mu);
            dn::g_label_overrides.clear();
        }
        dn::g_epoch.fetch_add(1, std::memory_order_release);
    }
}

void damagenumbers_reset_for_tests() {
    std::lock_guard<std::mutex> lk(dn::g_mu);
    dn::g_gf_subs->reset();
    dn::g_ready.store(0, std::memory_order_release);
    dn::g_reason.clear();
    dn::g_l = damagenumbers::Layout{};
    dn::g_sites = dn::HookSites{};
    dn::g_rbp_span = dn::SignedSpan{};
    dn::g_sys_span = dn::SignedSpan{};
    dn::g_inst_span = dn::SignedSpan{};
    dn::g_obj_span = dn::SignedSpan{};
    dn::g_orig_game_ui_frame = nullptr;
    dn::g_orig_do_all = nullptr;
    dn::g_orig_draw_value = nullptr;
    dn::g_orig_draw_labels = nullptr;
    dn::g_global_hidden.store(false, std::memory_order_release);
    dn::g_hidden_owners.clear();
    dn::g_global_labels_hidden.store(false, std::memory_order_release);
    dn::g_labels_hidden_owners.clear();
    {
        std::lock_guard<std::mutex> lk2(dn::g_label_mu);
        dn::g_label_overrides.clear();
    }
    dn::g_handler_storage.clear();
    dn::publish_handlers_locked();
    dn::g_epoch.store(1, std::memory_order_release);
    dn::g_frame_counter.store(0, std::memory_order_release);
    dn::g_last_session = 0;
    dn::g_ui_tick_subscribed.store(false, std::memory_order_release);
    dn::g_do_all_ran_this_tick.store(false, std::memory_order_release);
    dn::g_live.reset();
    dn::t_sys10 = 0;
    dn::t_sys10_depth = 0;
    dn::t_in_do_all = false;
    dn::t_frame = 0;
    dn::t_now_ns = 0;
    dn::t_metrics = dn::FrameMetrics{};
    dn::t_decisions.clear();
    dn::t_cur = dn::CurrentDraw{};
    dn::t_saved_target = dn::SavedTargetLabels{};
    dn::t_lbl_call = dn::ActiveLabelCall{};
    std::memset(dn::t_lbl_call_pushed, 0, sizeof dn::t_lbl_call_pushed);
    dn::t_lbl_call_depth = 0;
}

}  // namespace kiln::uivalues
