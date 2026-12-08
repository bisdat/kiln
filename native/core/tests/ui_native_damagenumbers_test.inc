// SPDX-License-Identifier: MIT
// Integration tests for kiln.ui.damagenumbers (ui_native_damagenumbers.cpp) against fake game memory and hooks.
// (included inside ui_values_test.cpp's anonymous namespace)
namespace dntest {

constexpr uintptr_t kSymDoAll = 0x9100;
constexpr uintptr_t kSymAfterAnim = 0x9110;
constexpr uintptr_t kSymValAfterFmt = 0x9120;
constexpr uintptr_t kSymValAfterLine = 0x9130;
constexpr uintptr_t kSymImmTextCall = 0x9140;
constexpr uintptr_t kSymImmDrawCall = 0x9150;
constexpr uintptr_t kSymUiApp = 0x9200;

alignas(16) uint8_t g_ui_sys[0x120]{};
uintptr_t g_sys10_ptr = 0;
uintptr_t g_ui_app_val = 0;

struct FakeEnv {
    alignas(16) uint8_t hit[0x100]{};
    alignas(16) uint8_t stack[0x400]{};
    alignas(16) uint8_t val_stack[0x400]{};
    alignas(16) uint8_t obj[0x140]{};
    alignas(16) uint8_t imm_obj[0x140]{};
    const char* imm_str = "Immune";
};

std::set<std::string> g_open_features;

void install_sigdb() {
    g_open_features.insert("ui.damage_numbers");
    env().feature_open = [](const char* n) { return n && g_open_features.count(n) != 0; };
    fake::rows.insert("ui.damage_numbers");

    fake::symbols["ui/DoAllDamagePoints"] = kSymDoAll;
    fake::symbols["ui/DmgNumberAfterAnim"] = kSymAfterAnim;
    fake::symbols["ui/DmgValAfterFormat"] = kSymValAfterFmt;
    fake::symbols["ui/DmgValAfterTextLine"] = kSymValAfterLine;
    fake::symbols["ui/DmgImmuneTextCall"] = kSymImmTextCall;
    fake::symbols["ui/DmgImmuneDrawCall"] = kSymImmDrawCall;
    fake::symbols["ui/UiApp"] = kSymUiApp;

    fake::constants["ui/dmg.setting_show"] = 0x2b8;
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
    g_ui_app_val = g_sys10_ptr;
    fake::symbols["ui/UiApp"] = reinterpret_cast<uintptr_t>(&g_ui_app_val);
}

void set_now_ns(int64_t now_ns) { std::memcpy(g_ui_sys + 0x10 + 8, &now_ns, 8); }

KilnMidFn find_mid(uintptr_t site) {
    for (const auto& m : fake::mids)
        if (m.target == site) return m.fn;
    return nullptr;
}

using DoAllHook = void (*)(void*);
DoAllHook find_do_all_hook() {
    for (const auto& r : fake::raws)
        if (r.target == kSymDoAll) return reinterpret_cast<DoAllHook>(r.fn);
    return nullptr;
}

void (*g_ui_tick_fn)(uint64_t, void*) = nullptr;
void* g_ui_tick_user = nullptr;
void (*g_saved_subscribe_ui_tick)(void) = nullptr;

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
};

static std::vector<DrawSpec> g_frame_draws;
static std::vector<FrameRunResult> g_frame_results;

void KILN_CALL fake_game_do_all(void*) {
    g_frame_results.clear();
    const auto after_anim = find_mid(kSymAfterAnim);
    const auto val_fmt = find_mid(kSymValAfterFmt);
    const auto val_line = find_mid(kSymValAfterLine);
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
        const uint32_t abs_amt = static_cast<uint32_t>(d.health_change < 0 ? -d.health_change : d.health_change);
        std::memcpy(rbp - 0x70, &abs_amt, 4);

        KilnRegisters regs{};
        regs.rax = 1;
        regs.r14 = reinterpret_cast<uintptr_t>(env.hit);
        regs.rbp = reinterpret_cast<uintptr_t>(rbp);
        regs.rsp = reinterpret_cast<uintptr_t>(rsp);
        if (d.is_immune && d.immune_text) {
            struct {
                uint64_t ptr, len;
            } v{reinterpret_cast<uintptr_t>(d.immune_text), std::strlen(d.immune_text)};
            std::memcpy(&regs.xmm7, &v, 16);
        }

        if (after_anim) after_anim(&regs, nullptr);

        FrameRunResult res{};
        std::memcpy(&res.anim_alpha_after, anim + 0x0c, 4);
        std::memcpy(&res.imm_alpha_after, rbp - 0x40, 4);
        if ((regs.rax & 0xFFu) != 0) {
            res.drew = true;
            if (!d.is_immune) {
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
            } else {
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
    }
}

void run_one_frame() {
    auto hk = find_do_all_hook();
    // fake::hook_raw sets *original = &no_original; make it invoke our frame generator instead!
    for (auto& r : fake::raws)
        if (r.target == kSymDoAll && r.original) *r.original = reinterpret_cast<void*>(&fake_game_do_all);
    if (hk) hk(nullptr);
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
    CHECK(fake::raws.size() == 1 && fake::mids.size() == 5, "1 raw + 5 mid hooks installed\n");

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
}

}  // namespace dntest
