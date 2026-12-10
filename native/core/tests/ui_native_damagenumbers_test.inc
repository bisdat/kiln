// SPDX-License-Identifier: MIT
// Integration tests for kiln.ui.damagenumbers (ui_native_damagenumbers.cpp) against fake game memory and hooks.
// (included inside ui_values_test.cpp's anonymous namespace)
namespace dntest {

constexpr uintptr_t kSymGameUiFrame = 0x90f0;
constexpr uintptr_t kSymDoAll = 0x9100;
constexpr uintptr_t kSymDrawValue = 0x9108;
constexpr uintptr_t kSymAfterAnim = 0x9110;
constexpr uintptr_t kSymValAfterFmt = 0x9120;
constexpr uintptr_t kSymValAfterLine = 0x9130;
constexpr uintptr_t kSymImmTextCall = 0x9140;
constexpr uintptr_t kSymImmDrawCall = 0x9150;
constexpr uintptr_t kSymDrawLabels = 0x9160;
constexpr uintptr_t kSymBeforeLabelStamps = 0x9170;
constexpr uintptr_t kSymLblTextCall = 0x9180;
constexpr uintptr_t kSymLblDrawCall = 0x9190;

alignas(16) uint8_t g_ui_sys[0x120]{};
uintptr_t g_sys10_ptr = 0;
// Bogus stack ctx mimicking what *(ui/UiApp) holds in game (ctx+8 == 0, not UiSystem+0x10!)
alignas(16) uint64_t g_bogus_ui_app_ctx[4]{};
uintptr_t g_bogus_ui_app_ptr = reinterpret_cast<uintptr_t>(g_bogus_ui_app_ctx);

struct FakeEnv {
    alignas(16) uint8_t hit[0x100]{};
    alignas(16) uint8_t inst[0x80]{};
    alignas(16) uint8_t stack[0x400]{};
    alignas(16) uint8_t val_stack[0x400]{};
    alignas(16) uint8_t lbl_stack[0x400]{};
    alignas(16) uint8_t obj[0x140]{};
    alignas(16) uint8_t imm_obj[0x140]{};
    const char* imm_str = "Immune";
};

std::set<std::string> g_open_features;

void install_sigdb() {
    g_open_features.insert("ui.damage_numbers");
    env().feature_open = [](const char* n) { return n && g_open_features.count(n) != 0; };
    fake::rows.insert("ui.damage_numbers");

    fake::symbols["ui/GameUiFrame"] = kSymGameUiFrame;
    fake::symbols["ui/DoAllDamagePoints"] = kSymDoAll;
    fake::symbols["ui/DrawDamageNumberValue"] = kSymDrawValue;
    fake::symbols["ui/DmgNumberAfterAnim"] = kSymAfterAnim;
    fake::symbols["ui/DmgValAfterFormat"] = kSymValAfterFmt;
    fake::symbols["ui/DmgValAfterTextLine"] = kSymValAfterLine;
    fake::symbols["ui/DmgImmuneTextCall"] = kSymImmTextCall;
    fake::symbols["ui/DmgImmuneDrawCall"] = kSymImmDrawCall;
    fake::symbols["ui/DrawDamageLabels"] = kSymDrawLabels;
    fake::symbols["ui/DmgBeforeLabelStamps"] = kSymBeforeLabelStamps;
    fake::symbols["ui/DmgLabelTextCall"] = kSymLblTextCall;
    fake::symbols["ui/DmgLabelDrawCall"] = kSymLblDrawCall;
    fake::symbols["ui/UiApp"] = reinterpret_cast<uintptr_t>(&g_bogus_ui_app_ptr);

    fake::constants["ui/dmg.setting_show"] = 0x2b8;
    fake::constants["ui/dmg.setting_labels"] = 0x2bc;
    fake::constants["ui/dmg.entry_id"] = 0xf8;
    fake::constants["ui/dmg.parent_pos"] = 0x38;
    fake::constants["ui/dmg.anim_state"] = 0xb0;  // signed int8_t = -0x50
    fake::constants["ui/dmg.spread_x"] = 0x28;
    fake::constants["ui/dmg.anim_x"] = 0xc8;      // signed int8_t = -0x38
    fake::constants["ui/dmg.anim_y"] = 0xcc;      // signed int8_t = -0x34
    fake::constants["ui/dmg.anim_immune"] = 0xd0; // signed int8_t = -0x30
    fake::constants["ui/dmg.anim_scale"] = 0x04;
    fake::constants["ui/dmg.anim_alpha"] = 0x0c;
    fake::constants["ui/dmg.anim_alpha_imm_rbp"] = 0xc0;  // signed int8_t = -0x40
    fake::constants["ui/dmg.draw_params"] = 0x90;         // signed int8_t = -0x70
    fake::constants["ui/dmgval.text_buf"] = 0x90;         // signed int8_t = -0x70
    fake::constants["ui/dmgval.text_obj"] = 0x80;
    fake::constants["ui/dmg.imm_view"] = 0x70;
    fake::constants["ui/dmg.imm_text_obj"] = 0xe0;
    fake::constants["ui/dmg.target_labels"] = 0x228;
    fake::constants["ui/dmg.inst_healthbar"] = 0x54;
    fake::constants["ui/dmg.inst_labels_slot1"] = 0x08;
    fake::constants["ui/dmg.lbl_text_obj"] = 0x10;
    fake::constants["ui/dmg.lbl_view"] = 0x70;
    fake::constants["ui/dmg.lbl_fnv"] = 0x80;  // signed int8_t = -0x80

    fake::constants["ui/dmg.imm_p1_ns"] = 150000000LL;
    fake::constants["ui/dmg.imm_p2_ns"] = 350000000LL;
    fake::constants["ui/dmg.norm_p1_ns"] = 300000000LL;
    fake::constants["ui/dmg.norm_p2_ns"] = 550000000LL;
    fake::constants["ui/dmg.norm_p3_ns"] = 250000000LL;

    fake::constants["ui/footer.text"] = 0x10;
    fake::constants["ui/footer.text_color"] = 0xc0;
    fake::constants["ui/footer.text_color2"] = 0xc8;
    fake::constants["ui/footer.text_flags"] = 0xa0;
    fake::constants["ui/footer.text_flags2"] = 0xa2;
    fake::constants["ui/footer.text_bits"] = 0xe4;
    fake::constants["chatui/textobj.color_bit"] = 1;
    fake::constants["chatui/textobj.color_flag"] = 0x40;

    fake::constants["ui/sys.frame_arg"] = 0x10;
    fake::constants["ui/sys.viewport"] = 0x40;
    fake::constants["ui/sys.px_per_unit"] = 0x50;
    fake::constants["ui/sys.canvas_w"] = 0x54;
    fake::constants["ui/sys.canvas_h"] = 0x58;

    fake::type_fields["keen::ecs::BaseHitEvent.position"] = {108, 12};
    fake::type_fields["keen::ecs::BaseHitEvent.rootSourceId"] = {144, 4};
    fake::type_fields["keen::ecs::BaseHitEvent.targetId"] = {148, 4};
    fake::type_fields["keen::ecs::BaseHitEvent.flags"] = {152, 4};
    fake::type_fields["keen::ecs::HitEvent.rootTargetId"] = {160, 4};
    fake::type_fields["keen::ecs::HitEvent.sourceId"] = {164, 4};
    fake::type_fields["keen::ecs::HitEvent.healthChange"] = {188, 4};
    fake::type_fields["keen::ecs::HitEvent.impactId"] = {212, 4};
    fake::type_fields["keen::ecs::HitEvent.weaponCategory"] = {216, 4};
    fake::type_fields["keen::ecs::HitEvent.damageTypes"] = {220, 2};
    fake::type_fields["keen::ecs::HitEvent.attackCategory"] = {223, 1};
    fake::type_fields["keen::ecs::HitEvent.hitReaction"] = {224, 2};

    std::memset(g_ui_sys, 0, sizeof g_ui_sys);
    g_sys10_ptr = reinterpret_cast<uintptr_t>(g_ui_sys + 0x10);
    std::memcpy(reinterpret_cast<void*>(g_sys10_ptr), &g_sys10_ptr, 0);  // dummy
    const int64_t now_ns = 2000000000LL;
    std::memcpy(g_ui_sys + 0x10 + 8, &now_ns, 8);
    const float vp[4] = {20.0f, 10.0f, 1920.0f, 1080.0f};
    std::memcpy(g_ui_sys + 0x40, vp, sizeof vp);
    const float ppu = 1.5f, cw = 1280.0f, ch = 720.0f;
    std::memcpy(g_ui_sys + 0x50, &ppu, 4);
    std::memcpy(g_ui_sys + 0x54, &cw, 4);
    std::memcpy(g_ui_sys + 0x58, &ch, 4);
    std::memset(g_bogus_ui_app_ctx, 0, sizeof g_bogus_ui_app_ctx);
}

int64_t get_now_ns() {
    int64_t v = 0;
    std::memcpy(&v, g_ui_sys + 0x10 + 8, 8);
    return v;
}

void set_now_ns(int64_t now_ns) { std::memcpy(g_ui_sys + 0x10 + 8, &now_ns, 8); }

KilnMidFn find_mid(uintptr_t site) {
    for (const auto& m : fake::mids)
        if (m.target == site) return m.fn;
    return nullptr;
}

using FrameHook = void (*)(void*, void*);
using DoAllHook = void (*)(void*);
using DrawValueHook = void (*)(void*, void*);
using DrawLabelsHook = void (*)(const int64_t*, uint16_t);
FrameHook find_frame_hook() {
    for (const auto& r : fake::raws)
        if (r.target == kSymGameUiFrame) return reinterpret_cast<FrameHook>(r.fn);
    return nullptr;
}
DoAllHook find_do_all_hook() {
    for (const auto& r : fake::raws)
        if (r.target == kSymDoAll) return reinterpret_cast<DoAllHook>(r.fn);
    return nullptr;
}
DrawValueHook find_draw_value_hook() {
    for (const auto& r : fake::raws)
        if (r.target == kSymDrawValue) return reinterpret_cast<DrawValueHook>(r.fn);
    return nullptr;
}
DrawLabelsHook find_draw_labels_hook() {
    for (const auto& r : fake::raws)
        if (r.target == kSymDrawLabels) return reinterpret_cast<DrawLabelsHook>(r.fn);
    return nullptr;
}

void (*g_ui_tick_fn)(uint64_t, void*) = nullptr;
void* g_ui_tick_user = nullptr;

bool fake_subscribe_ui_tick(void (*fn)(uint64_t, void*), void* user) {
    g_ui_tick_fn = fn;
    g_ui_tick_user = user;
    return true;
}

void trigger_ui_tick(uint64_t frame = 1) {
    if (g_ui_tick_fn) g_ui_tick_fn(frame, g_ui_tick_user);
}

void reset_dn() {
    fake::reset();
    g_ui_tick_fn = nullptr;
    g_ui_tick_user = nullptr;
    damagenumbers_reset_for_tests();
    g_open_features.clear();
    env().feature_open = [](const char* n) { return n && g_open_features.count(n) != 0; };
    env().subscribe_ui_tick = &fake_subscribe_ui_tick;
}

struct DrawSpec {
    uint64_t game_instance_id = 100;
    int64_t show_at_ns = 1500000000LL;
    uint32_t raw_target = 11;
    uint32_t root_target = 10;
    uint32_t root_source = 20;
    uint32_t source = 21;
    uint32_t impact = 333;
    int32_t health_change = -142;
    uint32_t hit_flags = 8;  // Critical
    uint32_t weapon_cat = 7;
    uint16_t damage_types = 0x09;  // Cut | Fire
    uint8_t attack_cat = 2;
    uint16_t hit_reaction = 3;
    float pos[3] = {100.0f, 50.0f, 200.0f};
    float parent_pos[2] = {400.0f, 300.0f};
    float anim_x = 12.0f, anim_y = -24.0f, anim_scale = 1.25f, anim_alpha = 0.8f;
    bool is_immune = false;
    const char* immune_text = "Immune";
    bool has_healthbar = false;
    uint8_t* target_ui = nullptr;  // if non-null, targetUiInfo buffer (>= 0x260 bytes)
    bool stamp_labels = true;      // simulates game setting & UiStateIsNew label stamp
    uint32_t draw_amount = 0;      // the display amount the game keeps on the stack (draw_params); 0: |health_change|
};

struct DrawnLabelResult {
    bool drawn = false;
    std::string text;
    uint64_t fnv = 0;
    uint32_t obj_color = 0;
    float obj_color_scale = 0.0f;
    uint32_t obj_color2 = 0;
    uint16_t obj_flags = 0;
    uint8_t obj_bits = 0;
};

struct FrameRunResult {
    bool drew = false;
    std::string text_drawn;
    uint64_t text_len = 0;
    uint64_t text_fnv = 0;
    uint32_t obj_color = 0;
    float obj_color_scale = 0.0f;
    uint32_t obj_color2 = 0;
    float obj_color2_scale = 0.0f;
    uint16_t obj_flags = 0;
    uint16_t obj_flags2 = 0;
    uint8_t obj_bits = 0;
    float anim_alpha_after = 0.0f;
    float imm_alpha_after = 0.0f;
    DrawnLabelResult labels[5]{};
};

static std::vector<DrawSpec> g_frame_draws;
static std::vector<FrameRunResult> g_frame_results;
static uint32_t g_fake_label_init_color2 = 0xFF000000u;

struct FakeDrawValueArgs {
    FakeEnv* env = nullptr;
    FrameRunResult* res = nullptr;
};

void KILN_CALL fake_game_draw_value(void* a, void*) {
    auto* args = static_cast<FakeDrawValueArgs*>(a);
    if (!args || !args->env || !args->res) return;
    FakeEnv& env = *args->env;
    FrameRunResult& res = *args->res;
    const auto val_fmt = find_mid(kSymValAfterFmt);
    const auto val_line = find_mid(kSymValAfterLine);

    res.drew = true;
    uint8_t* vrsp = env.val_stack + 0x80;
    uint8_t* vrbp = vrsp + 0x100;
    const char* default_txt = "142";
    struct {
        uintptr_t p;
        uint64_t n;
        uint64_t f;
    } gt{reinterpret_cast<uintptr_t>(default_txt), 3, 0};
    std::memcpy(vrbp - 0x70, &gt, sizeof gt);

    KilnRegisters vregs{};
    vregs.rbp = reinterpret_cast<uintptr_t>(vrbp);
    vregs.rsp = reinterpret_cast<uintptr_t>(vrsp);
    if (val_fmt) val_fmt(&vregs, nullptr);
    std::memcpy(&gt, vrbp - 0x70, sizeof gt);
    if (gt.p && gt.n) res.text_drawn.assign(reinterpret_cast<const char*>(gt.p), gt.n);
    res.text_len = gt.n;
    res.text_fnv = gt.f;

    uint8_t* tobj = vrbp + 0x80;
    const uint16_t init_fl2 = 0x7;
    const uint32_t init_c1 = 0xFFFFFFFFu, init_c2 = 0xFF000000u;
    const float init_one = 1.0f;
    std::memcpy(tobj + 0x92, &init_fl2, 2);
    std::memcpy(tobj + 0xb0, &init_c1, 4);
    std::memcpy(tobj + 0xb4, &init_one, 4);
    std::memcpy(tobj + 0xb8, &init_c2, 4);
    std::memcpy(tobj + 0xbc, &init_one, 4);
    if (val_line) val_line(&vregs, nullptr);
    std::memcpy(&res.obj_color, tobj + 0xb0, 4);
    std::memcpy(&res.obj_color_scale, tobj + 0xb4, 4);
    std::memcpy(&res.obj_color2, tobj + 0xb8, 4);
    std::memcpy(&res.obj_color2_scale, tobj + 0xbc, 4);
    std::memcpy(&res.obj_flags, tobj + 0x90, 2);
    std::memcpy(&res.obj_flags2, tobj + 0x92, 2);
    res.obj_bits = tobj[0xd4];
}

void run_draw_value_hooked(FakeDrawValueArgs* args) {
    auto hk = find_draw_value_hook();
    for (auto& r : fake::raws)
        if (r.target == kSymDrawValue && r.original) *r.original = reinterpret_cast<void*>(&fake_game_draw_value);
    if (hk) hk(args, nullptr);
    else fake_game_draw_value(args, nullptr);
}

void KILN_CALL fake_game_draw_labels(const int64_t* timestamps, uint16_t) {
    static const char* kDefaultLabelTexts[5] = {"Critical", "Effective", "Backstab Damage", "Skillshot", "Resisted"};
    const auto lbl_txt = find_mid(kSymLblTextCall);
    const auto lbl_draw = find_mid(kSymLblDrawCall);
    DrawnLabelResult out[5]{};
    if (timestamps) {
        alignas(16) uint8_t lbl_stack[0x400]{};
        for (uint64_t s = 0; s < 5; ++s) {
            if (timestamps[s] == 0) continue;
            uint8_t* rsp = lbl_stack + 0x80;
            uint8_t* rbp = rsp + 0x100;
            struct {
                uintptr_t p;
                uint64_t n;
            } pl{reinterpret_cast<uintptr_t>(kDefaultLabelTexts[s]), std::strlen(kDefaultLabelTexts[s])};
            uint64_t fnv = 0x123456789abcdef0ull + s;
            std::memcpy(rsp + 0x70, &pl, sizeof pl);
            std::memcpy(rbp - 0x80, &fnv, 8);

            KilnRegisters lregs{};
            lregs.rsi = s;
            lregs.rsp = reinterpret_cast<uintptr_t>(rsp);
            lregs.rbp = reinterpret_cast<uintptr_t>(rbp);
            if (lbl_txt) lbl_txt(&lregs, nullptr);
            std::memcpy(&pl, rsp + 0x70, sizeof pl);
            std::memcpy(&fnv, rbp - 0x80, 8);

            uint8_t* tobj = rbp + 0x10;
            const uint16_t init_fl2 = 0x3;
            const uint32_t init_c1 = 0xFF22AA44u, init_c2 = g_fake_label_init_color2;
            const float init_one = 1.0f;
            std::memcpy(tobj + 0x92, &init_fl2, 2);
            std::memcpy(tobj + 0xb0, &init_c1, 4);
            std::memcpy(tobj + 0xb4, &init_one, 4);
            std::memcpy(tobj + 0xb8, &init_c2, 4);
            std::memcpy(tobj + 0xbc, &init_one, 4);
            if (lbl_draw) lbl_draw(&lregs, nullptr);

            out[s].drawn = true;
            if (pl.p && pl.n) out[s].text.assign(reinterpret_cast<const char*>(pl.p), pl.n);
            out[s].fnv = fnv;
            std::memcpy(&out[s].obj_color, tobj + 0xb0, 4);
            std::memcpy(&out[s].obj_color_scale, tobj + 0xb4, 4);
            std::memcpy(&out[s].obj_color2, tobj + 0xb8, 4);
            std::memcpy(&out[s].obj_flags, tobj + 0x90, 2);
            out[s].obj_bits = tobj[0xd4];
        }
    }
    if (!g_frame_results.empty()) {
        for (uint32_t s = 0; s < 5; ++s) g_frame_results.back().labels[s] = out[s];
    }
}

void run_draw_labels_hooked(const int64_t* timestamps, uint16_t align) {
    auto hk = find_draw_labels_hook();
    for (auto& r : fake::raws)
        if (r.target == kSymDrawLabels && r.original) *r.original = reinterpret_cast<void*>(&fake_game_draw_labels);
    if (hk) hk(timestamps, align);
}

void KILN_CALL fake_game_do_all(void*) {
    g_frame_results.clear();
    const auto before_stamps = find_mid(kSymBeforeLabelStamps);
    const auto after_anim = find_mid(kSymAfterAnim);
    const auto imm_txt = find_mid(kSymImmTextCall);
    const auto imm_draw = find_mid(kSymImmDrawCall);

    for (const auto& d : g_frame_draws) {
        FakeEnv env{};
        std::memcpy(env.hit + 0, &d.show_at_ns, 8);
        std::memcpy(env.hit + 108, d.pos, 12);
        std::memcpy(env.hit + 144, &d.root_source, 4);
        std::memcpy(env.hit + 148, &d.raw_target, 4);
        std::memcpy(env.hit + 152, &d.hit_flags, 4);
        std::memcpy(env.hit + 160, &d.root_target, 4);
        std::memcpy(env.hit + 164, &d.source, 4);
        std::memcpy(env.hit + 188, &d.health_change, 4);
        std::memcpy(env.hit + 212, &d.impact, 4);
        std::memcpy(env.hit + 216, &d.weapon_cat, 4);
        std::memcpy(env.hit + 220, &d.damage_types, 2);
        std::memcpy(env.hit + 223, &d.attack_cat, 1);
        std::memcpy(env.hit + 224, &d.hit_reaction, 2);
        std::memcpy(env.hit + 0xf8, &d.game_instance_id, 8);

        env.inst[0x54] = d.has_healthbar ? 1 : 0;

        uint8_t* rsp = env.stack + 0x80;
        uint8_t* rbp = rsp + 0x100;  // rbp - 0x80 fits cleanly inside env.stack
        std::memcpy(rsp + 0x38, d.parent_pos, 8);
        uint8_t* anim = rbp - 0x50;
        std::memcpy(anim + 0x04, &d.anim_scale, 4);
        std::memcpy(anim + 0x0c, &d.anim_alpha, 4);
        const float imm_one = 1.0f;
        std::memcpy(rbp - 0x40, &imm_one, 4);
        std::memcpy(rbp - 0x38, &d.anim_x, 4);
        std::memcpy(rbp - 0x34, &d.anim_y, 4);
        *(rbp - 0x30) = d.is_immune ? 1 : 0;
        const uint32_t abs_amt = d.draw_amount ? d.draw_amount
                                               : static_cast<uint32_t>(d.health_change < 0 ? -d.health_change : d.health_change);
        std::memcpy(rbp - 0x70, &abs_amt, 4);

        KilnRegisters regs{};
        regs.rax = 1;
        regs.rbx = reinterpret_cast<uintptr_t>(env.inst);
        regs.r14 = reinterpret_cast<uintptr_t>(env.hit);
        regs.r15 = reinterpret_cast<uintptr_t>(d.target_ui);
        regs.rbp = reinterpret_cast<uintptr_t>(rbp);
        regs.rsp = reinterpret_cast<uintptr_t>(rsp);
        if (d.is_immune && d.immune_text) {
            struct {
                uint64_t ptr, len;
            } v{reinterpret_cast<uintptr_t>(d.immune_text), std::strlen(d.immune_text)};
            std::memcpy(&regs.xmm7, &v, 16);
        }

        if (before_stamps) before_stamps(&regs, nullptr);
        if (d.stamp_labels) {
            const int64_t now = get_now_ns();
            const bool active[5] = {
                (d.hit_flags & 0x8u) != 0,   // Crit -> slot 0
                (d.hit_flags & 0x40u) != 0,  // Weakspot -> slot 1
                (d.hit_flags & 0x20u) != 0,  // Backstab -> slot 2
                (d.hit_flags & 0x80u) != 0,  // SkillShot -> slot 3
                (d.hit_flags & 0x100u) != 0  // Resistance -> slot 4
            };
            int64_t* inst_ts = reinterpret_cast<int64_t*>(env.inst);
            int64_t* target_ts =
                (d.has_healthbar && d.target_ui) ? reinterpret_cast<int64_t*>(d.target_ui + 0x228) : nullptr;
            for (int s = 0; s < 5; ++s) {
                if (active[s]) {
                    inst_ts[s] = now;
                    if (target_ts) target_ts[s] = now;
                }
            }
        }

        if (after_anim) after_anim(&regs, nullptr);

        FrameRunResult res{};
        std::memcpy(&res.anim_alpha_after, anim + 0x0c, 4);
        std::memcpy(&res.imm_alpha_after, rbp - 0x40, 4);
        const bool entered_frame = (regs.rax & 0xFFu) != 0;
        if (entered_frame) {
            if (!d.is_immune) {
                FakeDrawValueArgs vargs{&env, &res};
                run_draw_value_hooked(&vargs);
            } else {
                res.drew = true;
                struct {
                    uintptr_t p;
                    uint64_t n;
                    uint64_t f;
                } gt{reinterpret_cast<uintptr_t>(d.immune_text), d.immune_text ? std::strlen(d.immune_text) : 0, 0};
                std::memcpy(rsp + 0x70, &gt, sizeof gt);
                const uint16_t init_fl2 = 0x7;
                const uint32_t init_c1 = 0xFFFFFFFFu, init_c2 = 0xFF000000u;
                const float init_one = 1.0f;
                std::memcpy(rbp + 0xe0 + 0x92, &init_fl2, 2);
                std::memcpy(rbp + 0xe0 + 0xb0, &init_c1, 4);
                std::memcpy(rbp + 0xe0 + 0xb4, &init_one, 4);
                std::memcpy(rbp + 0xe0 + 0xb8, &init_c2, 4);
                std::memcpy(rbp + 0xe0 + 0xbc, &init_one, 4);
                if (imm_txt) imm_txt(&regs, nullptr);
                std::memcpy(&gt, rsp + 0x70, sizeof gt);
                if (gt.p && gt.n) res.text_drawn.assign(reinterpret_cast<const char*>(gt.p), gt.n);
                res.text_len = gt.n;
                res.text_fnv = gt.f;
                if (imm_draw) imm_draw(&regs, nullptr);
                std::memcpy(&res.obj_color, rbp + 0xe0 + 0xb0, 4);
                std::memcpy(&res.obj_color_scale, rbp + 0xe0 + 0xb4, 4);
                std::memcpy(&res.obj_color2, rbp + 0xe0 + 0xb8, 4);
                std::memcpy(&res.obj_color2_scale, rbp + 0xe0 + 0xbc, 4);
                std::memcpy(&res.obj_flags, rbp + 0xe0 + 0x90, 2);
                std::memcpy(&res.obj_flags2, rbp + 0xe0 + 0x92, 2);
                res.obj_bits = *(rbp + 0xe0 + 0xd4);
            }
        }
        g_frame_results.push_back(res);
        if (entered_frame && !d.is_immune && !d.has_healthbar) {
            run_draw_labels_hooked(reinterpret_cast<const int64_t*>(env.inst), 0x202);
        }
    }
}

void KILN_CALL fake_game_ui_frame(void*, void*) {
    auto hk_da = find_do_all_hook();
    for (auto& r : fake::raws)
        if (r.target == kSymDoAll && r.original) *r.original = reinterpret_cast<void*>(&fake_game_do_all);
    if (hk_da) hk_da(nullptr);
}

void run_one_frame() {
    auto hk_frame = find_frame_hook();
    for (auto& r : fake::raws)
        if (r.target == kSymGameUiFrame && r.original) *r.original = reinterpret_cast<void*>(&fake_game_ui_frame);
    if (hk_frame) hk_frame(reinterpret_cast<void*>(g_sys10_ptr), nullptr);
}

void native_damagenumbers_tests() {
    const auto* T = damagenumbers_table();
    CHECK(T && T->header.size == sizeof(KilnUiDamageNumbersApi) && T->header.version == KILN_UI_DAMAGENUMBERS_VERSION,
          "damagenumbers table header valid\n");

    // 1. Gating: unverified build refuses cleanly; revoked owner gets KILN_ERR_REVOKED
    reset_dn();
    install_sigdb();
    fake::layout_supported = false;
    const KilnOwner o_unver = fake::owner("unverified.mod");
    KilnUiDamageNumbersStatus st{};
    st.size = sizeof st;
    CHECK(T->prepare(&st) == KILN_OK && st.ready == 0 && st.reason[0] != '\0', "unverified build prepare -> not ready\n");
    KilnHandle h = 0;
    CHECK(T->subscribe(o_unver, 0, [](const KilnUiDamageNumberEvent*, KilnUiDamageNumberEdit*, void*) {}, nullptr, &h) ==
              KILN_ERR_UNAVAILABLE,
          "subscribe refused when unverified\n");
    CHECK(T->set_hidden(o_unver, 1) == KILN_ERR_UNAVAILABLE, "set_hidden refused when unverified\n");
    fake::revoke(o_unver);
    CHECK(T->subscribe(o_unver, 0, [](const KilnUiDamageNumberEvent*, KilnUiDamageNumberEdit*, void*) {}, nullptr, &h) ==
              KILN_ERR_REVOKED,
          "subscribe refused when owner revoked\n");
    CHECK(T->set_hidden(o_unver, 1) == KILN_ERR_REVOKED, "set_hidden refused when owner revoked\n");

    // 2. Gating: hook failure marks row off and returns UNAVAILABLE
    reset_dn();
    install_sigdb();
    fake::hook_result = KILN_ERR_INTERNAL;
    CHECK(T->prepare(&st) == KILN_OK && st.ready == 0, "hook refusal -> ready 0\n");
    CHECK(std::count(fake::rows_off.begin(), fake::rows_off.end(), "ui.damage_numbers") == 1,
          "hook refusal lowers ui.damage_numbers row\n");

    // 3. Normal HitEvent: multi-handler order, text+color edit, cache across frames, alpha scaling, Live snapshots
    reset_dn();
    install_sigdb();
    CHECK(T->prepare(&st) == KILN_OK && st.ready == 1, "verified prepare installs all hooks\n");
    CHECK(fake::raws.size() == 4 && fake::mids.size() == 8, "4 raw + 8 mid hooks installed\n");

    struct CaptureLog {
        int calls = 0;
        std::vector<std::string> order;
        KilnUiDamageNumberEvent last{};
    } cap;

    KilnOwner o1 = fake::owner("mod.one");
    KilnOwner o2 = fake::owner("mod.two");

    KilnHandle h_late = 0, h_early = 0;
    CHECK(T->subscribe(
              o2, 10,
              [](const KilnUiDamageNumberEvent* ev, KilnUiDamageNumberEdit* ed, void* u) {
                  auto* c = static_cast<CaptureLog*>(u);
                  c->order.push_back("late");
                  c->calls++;
                  c->last = *ev;
                  std::string cur(ed->text, (ed->edit_flags & KILN_UI_DMG_EDIT_TEXT) ? ed->text_len : 0);
                  cur += "!";
                  ed->edit_flags |= KILN_UI_DMG_EDIT_TEXT;
                  ed->text_len = static_cast<uint32_t>(cur.size());
                  std::memcpy(ed->text, cur.data(), cur.size());
              },
              &cap, &h_late) == KILN_OK,
          "subscribe order=10\n");
    CHECK(T->subscribe(
              o1, -5,
              [](const KilnUiDamageNumberEvent* ev, KilnUiDamageNumberEdit* ed, void* u) {
                  auto* c = static_cast<CaptureLog*>(u);
                  c->order.push_back("early");
                  std::string s = std::string(ev->original_text, ev->original_text_len) + " CRIT";
                  ed->edit_flags |= KILN_UI_DMG_EDIT_TEXT | KILN_UI_DMG_EDIT_COLOR;
                  ed->rgba = 0x10203080u;  // R=0x10, G=0x20, B=0x30, A=0x80 (~0.5)
                  ed->text_len = static_cast<uint32_t>(s.size());
                  std::memcpy(ed->text, s.data(), s.size());
              },
              &cap, &h_early) == KILN_OK,
          "subscribe order=-5\n");

    DrawSpec hit{};
    g_frame_draws = {hit};
    set_now_ns(2000000000LL);
    run_one_frame();
    CHECK(cap.calls == 1 && cap.order.size() == 2 && cap.order[0] == "early" && cap.order[1] == "late",
          "handlers ran in ascending order\n");
    CHECK(cap.last.target == 10 && cap.last.part == 11 && cap.last.attacker == 20 && cap.last.source == 21 &&
              cap.last.impact_id == 333 && cap.last.amount == 142 && cap.last.health_change == -142 &&
              cap.last.hit_flags == 8 && cap.last.damage_types == 9 &&
              std::string(cap.last.original_text, cap.last.original_text_len) == "142",
          "event exposes all hit metadata and formatted original_text\n");
    CHECK(g_frame_results.size() == 1 && g_frame_results[0].drew &&
              g_frame_results[0].text_drawn == "142 CRIT!",
          "normal path swaps GameText to combined custom string\n");
    CHECK(g_frame_results[0].obj_color == 0x80302010u && std::fabs(g_frame_results[0].obj_color_scale - 1.0f) < 1e-4f &&
              g_frame_results[0].obj_color2 == 0x80000000u && std::fabs(g_frame_results[0].obj_color2_scale - 1.0f) < 1e-4f &&
              (g_frame_results[0].obj_flags & 0x40) && g_frame_results[0].obj_flags2 == 0 &&
              (g_frame_results[0].obj_bits & 3u) == 3u,
          "normal path applies ABGR+alpha to color1 & outline color2 without clobbering float 1.0f multipliers\n");
    CHECK(std::fabs(g_frame_results[0].anim_alpha_after - 0.8f) < 1e-3f,
          "normal path keeps AnimState.alpha untouched\n");

    // Frame 2 for the same hit instance: handler is NOT re-run, custom text/color remain cached, live snapshot tracks movement & age
    hit.anim_y = -40.0f;
    g_frame_draws = {hit};
    set_now_ns(2300000000LL);
    run_one_frame();
    CHECK(cap.calls == 1, "handler cached per hit (did not re-run on frame 2)\n");
    CHECK(g_frame_results[0].text_drawn == "142 CRIT!",
          "cached edit still applied on frame 2\n");

    KilnUiDamageNumberSnapshot snaps[8]{};
    uint32_t cnt = 0;
    uint64_t frame_num = 0;
    CHECK(T->copy_live(snaps, 8, &cnt, &frame_num) == KILN_OK && cnt == 1 && frame_num == 2,
          "copy_live returns 1 snapshot from frame 2\n");
    CHECK(std::fabs(snaps[0].canvas_x - 412.0f) < 1e-3f && std::fabs(snaps[0].canvas_y - 260.0f) < 1e-3f &&
              std::fabs(snaps[0].screen_x - (20.0f + 412.0f * 1.5f)) < 1e-2f &&
              std::fabs(snaps[0].screen_y - (10.0f + 260.0f * 1.5f)) < 1e-2f &&
              std::fabs(snaps[0].age_seconds - 0.8f) < 1e-3f && std::fabs(snaps[0].duration_seconds - 1.1f) < 1e-3f &&
              std::fabs(snaps[0].alpha - 0.8f) < 1e-3f && std::fabs(snaps[0].scale - 1.25f) < 1e-3f &&
              std::string(snaps[0].text, snaps[0].text_len) == "142 CRIT!" && snaps[0].rgba == 0x10203080u &&
              (snaps[0].snapshot_flags & (KILN_UI_DMG_SNAP_CUSTOM_TEXT | KILN_UI_DMG_SNAP_CUSTOM_COLOR)) ==
                  (KILN_UI_DMG_SNAP_CUSTOM_TEXT | KILN_UI_DMG_SNAP_CUSTOM_COLOR),
          "live snapshot coordinates, age, duration, unscaled alpha, text and color flags match\n");

    // 4. Immune path + ResourceChangeEvent
    DrawSpec imm{};
    imm.game_instance_id = 101;
    imm.is_immune = true;
    imm.immune_text = "Immune";
    imm.health_change = 0;
    imm.hit_flags = 0x200;
    DrawSpec res_ev{};
    res_ev.game_instance_id = 0;
    res_ev.health_change = 25;
    res_ev.hit_flags = 0x4000;
    res_ev.raw_target = 99;
    res_ev.root_target = 0;
    g_frame_draws = {imm, res_ev};
    run_one_frame();
    CHECK(cap.calls == 3, "immune + resource change each triggered handler once\n");
    CHECK(g_frame_results.size() == 2 && g_frame_results[0].drew &&
              g_frame_results[0].text_drawn == "Immune CRIT!" &&
              g_frame_results[0].obj_color == 0x80302010u &&
              std::fabs(g_frame_results[0].obj_color_scale - 1.0f) < 1e-4f &&
              g_frame_results[0].obj_color2 == 0x80000000u &&
              std::fabs(g_frame_results[0].imm_alpha_after - 1.0f) < 1e-3f,
          "immune path swaps text, colors text_obj+outline with alpha, and preserves float scales\n");
    CHECK(T->copy_live(snaps, 8, &cnt, &frame_num) == KILN_OK && cnt == 2 && snaps[0].is_immune == 1 &&
              std::fabs(snaps[0].duration_seconds - 0.65f) < 1e-3f && snaps[1].is_resource_change == 1 &&
              snaps[1].target == 99 && (snaps[1].id & 1u) == 1 &&
              std::string(snaps[1].text, snaps[1].text_len) == "25 CRIT!",
          "snapshot distinguishes immune duration (0.65s) and resource change (odd id, target fallback)\n");

    // 5. Global hide + owner retirement clears hide and handlers; empty frame clears Live
    CHECK(T->set_hidden(o1, 1) == KILN_OK, "set_hidden(o1, 1) ok\n");
    uint32_t hid = 0;
    CHECK(T->get_hidden(&hid) == KILN_OK && hid == 1, "get_hidden == 1\n");
    g_frame_draws = {imm};
    run_one_frame();
    CHECK(g_frame_results.size() == 1 && !g_frame_results[0].drew, "global hidden sets AL=0 so game skips draw\n");
    CHECK(T->copy_live(snaps, 8, &cnt, &frame_num) == KILN_OK && cnt == 1 &&
              (snaps[0].snapshot_flags & KILN_UI_DMG_SNAP_HIDDEN),
          "Live snapshot still reported with HIDDEN flag while globally hidden\n");

    damagenumbers_owner_retired(o1);
    CHECK(T->get_hidden(&hid) == KILN_OK && hid == 0, "retiring o1 reverts global hidden set by o1\n");

    // Empty frame -> Live clears cleanly
    g_frame_draws.clear();
    run_one_frame();
    CHECK(T->copy_live(snaps, 8, &cnt, &frame_num) == KILN_OK && cnt == 0, "empty frame clears Live snapshots\n");

    // 6. Per-hit Hide and 5-fault handler isolation
    KilnHandle h_hide = 0, h_fault = 0;
    CHECK(T->unsubscribe(h_late) == KILN_OK, "unsubscribe h_late\n");
    CHECK(T->subscribe(
              o2, 0,
              [](const KilnUiDamageNumberEvent* ev, KilnUiDamageNumberEdit* ed, void*) {
                  if (ev->amount == 999) ed->edit_flags |= KILN_UI_DMG_EDIT_HIDE;
              },
              nullptr, &h_hide) == KILN_OK,
          "subscribe per-hit hide\n");
    int fault_calls = 0;
    CHECK(T->subscribe(
              o2, 1,
              [](const KilnUiDamageNumberEvent*, KilnUiDamageNumberEdit*, void* u) {
                  (*static_cast<int*>(u))++;
                  throw std::runtime_error("boom");
              },
              &fault_calls, &h_fault) == KILN_OK,
          "subscribe faulting handler\n");
    for (uint64_t k = 200; k < 208; ++k) {
        DrawSpec fhit{};
        fhit.game_instance_id = k;
        fhit.health_change = (k == 200) ? -999 : -10;
        g_frame_draws = {fhit};
        run_one_frame();
        if (k == 200) CHECK(!g_frame_results[0].drew, "per-hit Hide suppresses draw for matching hit\n");
        else CHECK(g_frame_results[0].drew, "non-hidden hit still draws cleanly\n");
    }
    CHECK(fault_calls == 5, "faulting handler isolated after exactly 5 consecutive faults\n");

    // World change event resets Live snapshots
    g_frame_draws = {imm};
    run_one_frame();
    CHECK(T->copy_live(snaps, 8, &cnt, &frame_num) == KILN_OK && cnt == 1, "1 live before world event\n");
    KilnWorldEvent we{};
    we.size = sizeof we;
    we.kind = KILN_WORLD_CLIENT;
    we.event = KILN_WORLD_STOPPING;
    damagenumbers_world_event(&we, nullptr);
    CHECK(T->copy_live(snaps, 8, &cnt, &frame_num) == KILN_OK && cnt == 0, "world change clears Live snapshots\n");

    // 7. UI tick without DoAllDamagePoints clears stale Live snapshots (e.g. pause menu / HUD hidden)
    g_frame_draws = {imm};
    run_one_frame();
    trigger_ui_tick(1);
    CHECK(T->copy_live(snaps, 8, &cnt, &frame_num) == KILN_OK && cnt == 1,
          "Live persists when DoAllDamagePoints ran during this UI tick\n");
    trigger_ui_tick(2);
    CHECK(T->copy_live(snaps, 8, &cnt, &frame_num) == KILN_OK && cnt == 0,
          "Live clears immediately when UI tick finishes without DoAllDamagePoints\n");

    // 8. Mid-combat Subscribe/Unsubscribe, re-entrant Unsubscribe, 5-fault retirement do NOT re-fire already drawn hits
    reset_dn();
    install_sigdb();
    o1 = fake::owner("mod.one");
    o2 = fake::owner("mod.two");
    CHECK(T->prepare(&st) == KILN_OK && st.ready == 1, "re-prepare ok\n");
    int keep_calls = 0;
    KilnHandle h_keep = 0, h_temp = 0;
    CHECK(T->subscribe(
              o1, 0,
              [](const KilnUiDamageNumberEvent* ev, KilnUiDamageNumberEdit* ed, void* u) {
                  if (ev->game_instance_id == 500) (*static_cast<int*>(u))++;
                  ed->edit_flags |= KILN_UI_DMG_EDIT_TEXT;
                  std::memcpy(ed->text, "KEPT", 4);
                  ed->text_len = 4;
              },
              &keep_calls, &h_keep) == KILN_OK,
          "subscribe keeper\n");
    DrawSpec d_mid{};
    d_mid.game_instance_id = 500;
    d_mid.health_change = -50;
    g_frame_draws = {d_mid};
    run_one_frame();
    CHECK(keep_calls == 1 && g_frame_results[0].text_drawn == "KEPT", "initial hit handled once\n");

    // Subscribing and unsubscribing another handler mid-combat must not cause live hit 500 to re-run
    CHECK(T->subscribe(o2, 5, [](const KilnUiDamageNumberEvent*, KilnUiDamageNumberEdit*, void*) {}, nullptr, &h_temp) ==
              KILN_OK,
          "subscribe mid-combat temp\n");
    CHECK(T->unsubscribe(h_temp) == KILN_OK, "unsubscribe mid-combat temp\n");
    run_one_frame();
    CHECK(keep_calls == 1 && g_frame_results[0].text_drawn == "KEPT",
          "live hit does not re-fire after unrelated subscribe/unsubscribe\n");

    // Triggering 5 faults on a separate handler during hit 501 must not invalidate cached hit 500
    struct ReEntrant {
        const KilnUiDamageNumbersApi* api = nullptr;
        KilnHandle target = 0;
        int target_calls = 0;
    } re{T, 0, 0};
    KilnHandle h_boom = 0;
    CHECK(T->subscribe(
              o2, 10,
              [](const KilnUiDamageNumberEvent* ev, KilnUiDamageNumberEdit*, void*) {
                  if (ev->game_instance_id >= 501) throw std::runtime_error("mid-combat fault");
              },
              nullptr, &h_boom) == KILN_OK,
          "subscribe mid-combat faulting handler\n");
    for (uint64_t k = 501; k <= 505; ++k) {
        DrawSpec fk{};
        fk.game_instance_id = k;
        g_frame_draws = {d_mid, fk};
        run_one_frame();
    }
    g_frame_draws = {d_mid};
    run_one_frame();
    CHECK(keep_calls == 1 && g_frame_results[0].text_drawn == "KEPT",
          "5-fault handler retirement does not wipe DecisionCache for concurrent hits\n");

    // Re-entrant unsubscribe of a later handler inside an earlier handler stops it before invocation
    KilnHandle h_disposer = 0;
    CHECK(T->subscribe(
              o1, -10,
              [](const KilnUiDamageNumberEvent*, KilnUiDamageNumberEdit*, void* u) {
                  auto* s = static_cast<ReEntrant*>(u);
                  if (s->target) s->api->unsubscribe(s->target);
              },
              &re, &h_disposer) == KILN_OK,
          "subscribe disposer\n");
    CHECK(T->subscribe(
              o2, 20,
              [](const KilnUiDamageNumberEvent*, KilnUiDamageNumberEdit*, void* u) {
                  static_cast<ReEntrant*>(u)->target_calls++;
              },
              &re, &re.target) == KILN_OK,
          "subscribe disposable target\n");
    DrawSpec d_re{};
    d_re.game_instance_id = 600;
    g_frame_draws = {d_re};
    run_one_frame();
    CHECK(re.target_calls == 0, "later handler unsubscribed by earlier handler is not invoked\n");

    // 9. Multi-mod global Hidden ownership
    CHECK(T->set_hidden(o1, 1) == KILN_OK, "o1 hides\n");
    CHECK(T->set_hidden(o2, 1) == KILN_OK, "o2 also hides\n");
    damagenumbers_owner_retired(o2);
    CHECK(T->get_hidden(&hid) == KILN_OK && hid == 1, "retiring o2 keeps global hidden on for live o1\n");
    damagenumbers_owner_retired(o1);
    CHECK(T->get_hidden(&hid) == KILN_OK && hid == 0, "retiring last hiding owner o1 clears global hidden\n");

    // 10. Global LabelsHidden + owner retirement + non-destructive enemy target timestamps
    reset_dn();
    install_sigdb();
    o1 = fake::owner("lbl.one");
    o2 = fake::owner("lbl.two");
    CHECK(T->prepare(&st) == KILN_OK && st.ready == 1 && st.labels_hidden == 0, "prepare labels_hidden initially 0\n");
    alignas(16) uint8_t target_ui[0x280]{};
    DrawSpec d_nohb{};
    d_nohb.game_instance_id = 700;
    d_nohb.hit_flags = 0x8u | 0x40u;  // Critical + Effective
    d_nohb.has_healthbar = false;
    g_frame_draws = {d_nohb};
    set_now_ns(3000000000LL);
    run_one_frame();
    CHECK(g_frame_results[0].labels[0].drawn && g_frame_results[0].labels[0].text == "Critical" &&
              g_frame_results[0].labels[1].drawn && g_frame_results[0].labels[1].text == "Effective",
          "vanilla Critical and Effective labels draw when not hidden\n");

    CHECK(T->set_labels_hidden(o1, 1) == KILN_OK, "o1 hides labels globally\n");
    uint32_t lhid = 0;
    CHECK(T->get_labels_hidden(&lhid) == KILN_OK && lhid == 1, "get_labels_hidden == 1\n");
    CHECK(T->prepare(&st) == KILN_OK && st.labels_hidden == 1, "status.labels_hidden == 1\n");
    d_nohb.game_instance_id = 701;
    g_frame_draws = {d_nohb};
    run_one_frame();
    CHECK(!g_frame_results[0].labels[0].drawn && !g_frame_results[0].labels[1].drawn,
          "global labels hidden suppresses DrawDamageLabels on number\n");
    DrawSpec d_hb{};
    d_hb.game_instance_id = 702;
    d_hb.hit_flags = 0x8u;
    d_hb.has_healthbar = true;
    d_hb.target_ui = target_ui;
    g_frame_draws = {d_hb};
    run_one_frame();
    run_draw_labels_hooked(reinterpret_cast<const int64_t*>(target_ui + 0x228), 0);
    CHECK(!g_frame_results[0].labels[0].drawn, "global labels hidden suppresses enemy healthbar labels\n");
    CHECK(*reinterpret_cast<const int64_t*>(target_ui + 0x228) == 3000000000LL,
          "global labels hidden preserves stamped target timestamp for when unhidden\n");

    CHECK(T->set_labels_hidden(o2, 1) == KILN_OK, "o2 also hides labels\n");
    damagenumbers_owner_retired(o1);
    CHECK(T->get_labels_hidden(&lhid) == KILN_OK && lhid == 1, "retiring o1 keeps labels hidden for o2\n");
    damagenumbers_owner_retired(o2);
    CHECK(T->get_labels_hidden(&lhid) == KILN_OK && lhid == 0, "retiring last owner clears labels hidden\n");
    run_draw_labels_hooked(reinterpret_cast<const int64_t*>(target_ui + 0x228), 0);
    CHECK(g_frame_results[0].labels[0].drawn && g_frame_results[0].labels[0].text == "Critical",
          "clearing global labels hidden restores active healthbar label\n");

    // 11. Per-hit Hide vs HideLabels, HideLabel, SetLabelText, SetLabelColor, and target timestamp preservation
    std::memset(target_ui, 0, sizeof target_ui);
    KilnHandle h_lbl = 0;
    CHECK(T->subscribe(
              o1, 0,
              [](const KilnUiDamageNumberEvent* ev, KilnUiDamageNumberEdit* ed, void*) {
                  if (ev->game_instance_id == 800) {
                      ed->edit_flags |= KILN_UI_DMG_EDIT_HIDE;  // v1 Hide only: leaves healthbar labels visible
                  } else if (ev->game_instance_id == 801) {
                      ed->edit_flags |= KILN_UI_DMG_EDIT_HIDE_LABELS;  // hides all labels of this hit
                  } else if (ev->game_instance_id == 802 || ev->game_instance_id == 8020) {
                      ed->label_hide_mask |= (1u << KILN_UI_DMG_LABEL_EFFECTIVE);
                      ed->label_text_mask |= (1u << KILN_UI_DMG_LABEL_CRITICAL) | (1u << KILN_UI_DMG_LABEL_RESISTED);
                      ed->label_color_mask |= (1u << KILN_UI_DMG_LABEL_CRITICAL);
                      ed->label_rgba[KILN_UI_DMG_LABEL_CRITICAL] = 0xAA4488CCu;
                      ed->label_text_len[KILN_UI_DMG_LABEL_CRITICAL] = 5;
                      std::memcpy(ed->label_text[KILN_UI_DMG_LABEL_CRITICAL], "CRIT!", 5);
                      ed->label_text_len[KILN_UI_DMG_LABEL_RESISTED] = 4;
                      std::memcpy(ed->label_text[KILN_UI_DMG_LABEL_RESISTED], "TANK", 4);
                  } else if (ev->game_instance_id == 803) {
                      ed->label_hide_mask |= (1u << KILN_UI_DMG_LABEL_CRITICAL);
                  }
              },
              nullptr, &h_lbl) == KILN_OK,
          "subscribe label modifier\n");

    // Hit 800: v1 Hide = true ONLY on target with healthbar -> number hidden, healthbar label remains visible
    set_now_ns(4000000000LL);
    DrawSpec d800{};
    d800.game_instance_id = 800;
    d800.hit_flags = 0x8u;
    d800.has_healthbar = true;
    d800.target_ui = target_ui;
    g_frame_draws = {d800};
    run_one_frame();
    run_draw_labels_hooked(reinterpret_cast<const int64_t*>(target_ui + 0x228), 0);
    CHECK(!g_frame_results[0].drew && g_frame_results[0].labels[0].drawn &&
              g_frame_results[0].labels[0].text == "Critical",
          "ev.Hide alone preserves healthbar labels (v1 compat)\n");

    // Hit 801 on different enemy with HideLabels = true -> hides all labels on target
    alignas(16) uint8_t target_ui2[0x280]{};
    DrawSpec d801{};
    d801.game_instance_id = 801;
    d801.hit_flags = 0x8u | 0x20u;
    d801.has_healthbar = true;
    d801.target_ui = target_ui2;
    g_frame_draws = {d801};
    run_one_frame();
    run_draw_labels_hooked(reinterpret_cast<const int64_t*>(target_ui2 + 0x228), 0);
    CHECK(!g_frame_results[0].labels[0].drawn && !g_frame_results[0].labels[2].drawn,
          "ev.HideLabels suppresses all healthbar labels for this hit\n");

    // Hit 802 on !has_hb and has_hb: hides Effective, replaces Critical text/color and Resisted text
    DrawSpec d802{};
    d802.game_instance_id = 802;
    d802.hit_flags = 0x8u | 0x40u | 0x100u;
    d802.has_healthbar = false;
    g_frame_draws = {d802};
    run_one_frame();
    CHECK(g_frame_results[0].labels[0].drawn && g_frame_results[0].labels[0].text == "CRIT!" &&
              g_frame_results[0].labels[0].fnv == damagenumbers::fnv64("CRIT!", 5) &&
              g_frame_results[0].labels[0].obj_color == 0xCC8844AAu &&
              !g_frame_results[0].labels[1].drawn &&
              g_frame_results[0].labels[4].drawn && g_frame_results[0].labels[4].text == "TANK",
          "no-healthbar per-label hide/retext/recolor works cleanly\n");

    set_now_ns(5000000000LL);
    std::memset(target_ui2, 0, sizeof target_ui2);
    DrawSpec d802_hb = d802;
    d802_hb.has_healthbar = true;
    d802_hb.target_ui = target_ui2;
    d802_hb.game_instance_id = 8020;
    d802_hb.show_at_ns = 4900000000LL;
    g_frame_draws = {d802_hb};
    run_one_frame();
    run_draw_labels_hooked(reinterpret_cast<const int64_t*>(target_ui2 + 0x228), 0);
    CHECK(g_frame_results[0].labels[0].drawn && g_frame_results[0].labels[0].text == "CRIT!" &&
              g_frame_results[0].labels[0].obj_color == 0xCC8844AAu &&
              !g_frame_results[0].labels[1].drawn &&
              g_frame_results[0].labels[4].drawn && g_frame_results[0].labels[4].text == "TANK",
          "healthbar per-label hide/retext/recolor works cleanly\n");

    // Hit 803 on same enemy hides Critical -> preserves Hit 802's 5000ms Critical timestamp rather than wiping it!
    set_now_ns(5100000000LL);
    DrawSpec d803{};
    d803.game_instance_id = 803;
    d803.hit_flags = 0x8u;
    d803.has_healthbar = true;
    d803.target_ui = target_ui2;
    g_frame_draws = {d803};
    run_one_frame();
    CHECK(*reinterpret_cast<const int64_t*>(target_ui2 + 0x228) == 5000000000LL,
          "hiding a later hit's label restores previous active label's timestamp\n");

    // Vanilla Hit 804 on same enemy overrides previous custom "CRIT!" back to default "Critical"
    set_now_ns(5200000000LL);
    DrawSpec d804{};
    d804.game_instance_id = 804;
    d804.hit_flags = 0x8u;
    d804.has_healthbar = true;
    d804.target_ui = target_ui2;
    g_frame_draws = {d804};
    run_one_frame();
    run_draw_labels_hooked(reinterpret_cast<const int64_t*>(target_ui2 + 0x228), 0);
    CHECK(g_frame_results[0].labels[0].drawn && g_frame_results[0].labels[0].text == "Critical",
          "subsequent vanilla crit clears prior custom override cleanly\n");

    // 12. Idle UI ticks prune label overrides even when DoAllDamagePoints stops running
    T->unsubscribe(h_lbl);
    KilnHandle h_idle = 0;
    CHECK(T->subscribe(
              o1, 0,
              [](const KilnUiDamageNumberEvent* ev, KilnUiDamageNumberEdit* ed, void*) {
                  if (ev->game_instance_id != 805 && ev->game_instance_id != 806) return;
                  ed->label_text_mask |= (1u << KILN_UI_DMG_LABEL_CRITICAL);
                  ed->label_text_len[KILN_UI_DMG_LABEL_CRITICAL] = 5;
                  std::memcpy(ed->label_text[KILN_UI_DMG_LABEL_CRITICAL], "IDLE!", 5);
              },
              nullptr, &h_idle) == KILN_OK,
          "subscribe idle-prune + unwind test handler\n");
    set_now_ns(5300000000LL);
    DrawSpec d805{};
    d805.game_instance_id = 805;
    d805.hit_flags = 0x8u | 0x40u | 0x100u;
    d805.has_healthbar = true;
    d805.target_ui = target_ui2;
    g_frame_draws = {d805};
    run_one_frame();
    run_draw_labels_hooked(reinterpret_cast<const int64_t*>(target_ui2 + 0x228), 0);
    CHECK(g_frame_results[0].labels[0].drawn && g_frame_results[0].labels[0].text == "IDLE!",
          "pre-idle label override active before DoAllDamagePoints pauses\n");
    // Advance > kDecisionStaleFrames (240) UI ticks without DoAllDamagePoints
    for (uint64_t tick = 1; tick <= damagenumbers::kDecisionStaleFrames + 5; ++tick) trigger_ui_tick(tick);
    run_draw_labels_hooked(reinterpret_cast<const int64_t*>(target_ui2 + 0x228), 0);
    CHECK(g_frame_results[0].labels[0].drawn && g_frame_results[0].labels[0].text == "Critical",
          "idle UI ticks expire g_label_overrides cleanly without DoAllDamagePoints\n");

    // 13. Unwind safety: exceptions inside GameUiFrame / DoAllDamagePoints restore t_sys10 and thread-local guards
    {
        auto throwing_frame = +[](void*, void*) {
            auto hk_da = find_do_all_hook();
            auto throwing_do_all = +[](void*) { throw std::runtime_error("do_all unwind"); };
            for (auto& r : fake::raws)
                if (r.target == kSymDoAll && r.original) *r.original = reinterpret_cast<void*>(throwing_do_all);
            if (hk_da) hk_da(nullptr);
        };
        auto hk_frame = find_frame_hook();
        for (auto& r : fake::raws)
            if (r.target == kSymGameUiFrame && r.original) *r.original = reinterpret_cast<void*>(+throwing_frame);
        bool caught = false;
        try {
            if (hk_frame) hk_frame(reinterpret_cast<void*>(g_sys10_ptr), nullptr);
        } catch (const std::runtime_error&) {
            caught = true;
        }
        CHECK(caught, "unwind test caught exception out of GameUiFrame/DoAllDamagePoints\n");

        // Running hk_do_all directly outside GameUiFrame must see cleared t_sys10 (screen pos 0,0) and intact hooks
        auto hk_da = find_do_all_hook();
        for (auto& r : fake::raws)
            if (r.target == kSymDoAll && r.original) *r.original = reinterpret_cast<void*>(&fake_game_do_all);
        set_now_ns(5400000000LL);
        DrawSpec d_after_unwind{};
        d_after_unwind.game_instance_id = 806;
        d_after_unwind.hit_flags = 0x8u | 0x40u | 0x100u;
        d_after_unwind.has_healthbar = false;
        g_frame_draws = {d_after_unwind};
        if (hk_da) hk_da(nullptr);
        KilnUiDamageNumberSnapshot snap_after[4]{};
        for (auto& s : snap_after) s.size = sizeof s;
        uint32_t snap_cnt = 0;
        uint64_t snap_frame = 0;
        CHECK(T->copy_live(snap_after, 4, &snap_cnt, &snap_frame) == KILN_OK && snap_cnt == 1,
              "live snapshot works after DoAllDamagePoints unwind\n");
        CHECK(snap_after[0].screen_x == 0.0f && snap_after[0].screen_y == 0.0f,
              "GameUiFrame unwind clears stale t_sys10 so outside DoAll yields (0,0) screen pos\n");

        // Normal frame afterward restores full screen projection and per-label styling
        run_one_frame();
        CHECK(T->copy_live(snap_after, 4, &snap_cnt, &snap_frame) == KILN_OK && snap_cnt == 1 &&
                  snap_after[0].screen_x > 1.0f && g_frame_results[0].labels[0].text == "IDLE!",
              "subsequent GameUiFrame works normally after unwind recovery\n");
    }

    // 14. Independent Hide + label override (number hidden, custom label text/color still applied)
    T->unsubscribe(h_idle);
    KilnHandle h_combo = 0;
    CHECK(T->subscribe(
              o1, 0,
              [](const KilnUiDamageNumberEvent* ev, KilnUiDamageNumberEdit* ed, void*) {
                  if (ev->game_instance_id == 807 || ev->game_instance_id == 808) {
                      ed->edit_flags |= KILN_UI_DMG_EDIT_HIDE;
                      ed->label_text_mask |= (1u << KILN_UI_DMG_LABEL_CRITICAL);
                      ed->label_color_mask |= (1u << KILN_UI_DMG_LABEL_CRITICAL);
                      ed->label_text_len[KILN_UI_DMG_LABEL_CRITICAL] = 6;
                      std::memcpy(ed->label_text[KILN_UI_DMG_LABEL_CRITICAL], "HIDDEN", 6);
                      ed->label_rgba[KILN_UI_DMG_LABEL_CRITICAL] =
                          (ev->game_instance_id == 808) ? 0x33221180u : 0x332211FFu;
                  } else if (ev->game_instance_id == 809) {
                      ed->edit_flags |= KILN_UI_DMG_EDIT_HIDE | KILN_UI_DMG_EDIT_HIDE_LABELS;
                  }
              },
              nullptr, &h_combo) == KILN_OK,
          "subscribe hide + retext/recolor label combo\n");
    set_now_ns(5500000000LL);
    DrawSpec d807{};
    d807.game_instance_id = 807;
    d807.hit_flags = 0x8u;
    d807.has_healthbar = true;
    d807.target_ui = target_ui2;
    g_frame_draws = {d807};
    run_one_frame();
    run_draw_labels_hooked(reinterpret_cast<const int64_t*>(target_ui2 + 0x228), 0);
    CHECK(!g_frame_results[0].drew && g_frame_results[0].labels[0].drawn &&
              g_frame_results[0].labels[0].text == "HIDDEN" &&
              g_frame_results[0].labels[0].obj_color == 0xFF112233u,
          "number Hide = true does not suppress healthbar custom label text/color\n");

    // Non-healthbar target (!has_healthbar): Hide = true suppresses DrawDamageNumberValue while keeping inline label!
    // Also verify faded-out label outline (alpha 0x00) stays transparent when custom label color has alpha < 255.
    g_fake_label_init_color2 = 0x00AABBCCu;
    DrawSpec d808{};
    d808.game_instance_id = 808;
    d808.hit_flags = 0x8u;
    d808.has_healthbar = false;
    g_frame_draws = {d808};
    run_one_frame();
    CHECK(!g_frame_results[0].drew && g_frame_results[0].labels[0].drawn &&
              g_frame_results[0].labels[0].text == "HIDDEN" &&
              g_frame_results[0].labels[0].obj_color == 0x80112233u &&
              g_frame_results[0].labels[0].obj_color2 == 0x00AABBCCu,
          "no-healthbar Hide = true keeps inline custom label drawn and preserves faded outline alpha\n");
    g_fake_label_init_color2 = 0xFF000000u;

    // Non-healthbar target: Hide = true AND HideLabels = true suppresses both number and label
    DrawSpec d809{};
    d809.game_instance_id = 809;
    d809.hit_flags = 0x8u;
    d809.has_healthbar = false;
    g_frame_draws = {d809};
    run_one_frame();
    CHECK(!g_frame_results[0].drew && !g_frame_results[0].labels[0].drawn,
          "no-healthbar Hide + HideLabels suppresses both number and inline label\n");

    // Non-healthbar target: global Hidden = true with LabelsHidden = false keeps inline label visible
    CHECK(T->set_hidden(o1, 1) == KILN_OK, "set global hidden for no-healthbar label independence\n");
    DrawSpec d810{};
    d810.game_instance_id = 810;
    d810.hit_flags = 0x8u;
    d810.has_healthbar = false;
    g_frame_draws = {d810};
    run_one_frame();
    CHECK(!g_frame_results[0].drew && g_frame_results[0].labels[0].drawn &&
              g_frame_results[0].labels[0].text == "Critical",
          "global Hidden = true with LabelsHidden = false keeps no-healthbar inline label visible\n");
    CHECK(T->set_labels_hidden(o1, 1) == KILN_OK, "set global labels hidden alongside global hidden\n");
    run_one_frame();
    CHECK(!g_frame_results[0].drew && !g_frame_results[0].labels[0].drawn,
          "global Hidden + LabelsHidden suppresses both number and no-healthbar inline label\n");
    CHECK(T->set_labels_hidden(o1, 0) == KILN_OK && T->set_hidden(o1, 0) == KILN_OK,
          "clear global hidden flags\n");
    T->unsubscribe(h_combo);
}

}  // namespace dntest
