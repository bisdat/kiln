// SPDX-License-Identifier: MIT
// S8 (included by ui_values_test.cpp): the server entity of a detail view's item (kiln#249). A tooltip lines provider, a
// tooltip value provider, a detail bar provider and Kiln's details window see the item's server entity (and flag 2) when
// the item sits in a slot of a holder #121 proves (the local player, the open container) in the last completed UI frame,
// and nothing otherwise. Scripted against the real slot capture (GameUiFrame / ItemSlot) and the real ItemDetail links.

constexpr uint32_t kClientView = KUI_DETAIL_COPY | KUI_INVENTORY_SLOT | KUI_CLIENT_ENTITY;
constexpr uint32_t kProvenView = kClientView | KUI_SERVER_ENTITY;

struct ViewSeen {  // what a value provider was handed
    KilnUiItemView view{};
    int calls = 0;
};
KilnResult KILN_CALL scale_view_provider(const KilnUiProviderContext*, const KilnUiItemView* v, float*, void* user) {
    auto* s = static_cast<ViewSeen*>(user);
    s->view = *v;
    ++s->calls;
    return KILN_OK;
}

uint64_t g_detail_frame = 1000;
void publish_frame(std::vector<FakeSlotDesc*> script) {
    g_frame_script = std::move(script);
    ui_frame(++g_detail_frame);
}
// ItemDetail's record for one item, shown through the game's detail view as the tooltip tests do (compact 0, mode 0).
void show_detail(uint32_t page, uint8_t index, uint32_t item, uint32_t count, uint32_t pide) {
    fill_view_bytes(g_tm->record, page, index, item, count, pide, 0, 0);
    put(g_tm->record, 0x2d, uint8_t{3});
    put(g_tm->record, 0x2e, uint8_t{1});
    g_detail_hook(g_tm->record, 0);
}
// What the lines provider saw for one detail occurrence (zeroed, with calls 0, when it was not called).
KilnUiItemView lines_saw(LinesScript& s, uint32_t page, uint8_t index, uint32_t item, uint32_t count, uint32_t pide) {
    s.view = KilnUiItemView{};
    s.calls = 0;
    show_detail(page, index, item, count, pide);
    return s.view;
}

// The tooltip's environment (lines, values, bars) with the slot capture primed on top: the tooltip's UiApp reaches the
// play data of the slot tests, whose models name each page's holder.
void prime_detail_server() {
    prime_api();
    prime_slot_layout();
    put(g_tm->app, 0xd0, addr(g_mem.data));
    g_slots_play.set_models({{77, {{0x5000, 0, 0xAA, 1, 900}, {0x5001, 0, 0xAC, 5, 0}}},  // the local player
                             {99, {{0x6000, 0, 0xBB, 1, 950}}},                           // a chest
                             {55, {{0x7000, 0, 0xCC, 1, 960}}}});                         // another holder
    fake::screen.ui_state = KILN_UI_STATE_PLAY;
    fake::screen.hud_screen = 9;  // the backpack
    fake::target = 0;
    g_frame_script.clear();
    g_detail_frame = 1000;
}

// The slot hooks, which a detail-view provider's registration installs by itself; if it did not, install them here so
// the checks after the first still say what they mean.
bool slot_capture_armed() {
    g_slot_hook = nullptr;  // arm_slots keeps the last test's hooks when this one installed none
    g_frame_hook = nullptr;
    const bool by_registration = arm_slots();
    if (!by_registration) {
        ensure_installed(kListSlots);
        arm_slots();
    }
    return by_registration;
}

void detail_server_entity() {
    prime_detail_server();
    const KilnOwner o = fake::owner("mod:detail-server");
    LinesScript ls;
    ls.lines = {"line"};
    ViewSeen vs;
    Seen bar;
    auto r = reg_record();
    CHECK(add_lines(o, 0, &ls) != 0 && T()->tooltip_values(o, 0, &scale_view_provider, &vs, &r) == KILN_OK && r.ok &&
              add_value(o, KUI_DETAIL, 0, &observe, &bar) != 0 && arm_tooltip(),
          "detail server entity: a lines, a values and a detail bar provider register");
    CHECK(slot_capture_armed(),
          "detail server entity: registering a detail-view provider installs the slot capture (the proof table)");
    FakeSlot a;
    FakeSlotDesc* own = desc(&a, 0x5000, 0, 0xAA, 900);      // the local player's item with an entity
    FakeSlotDesc* stack = desc(&a, 0x5001, 0, 0xAC, 0);      // the local player's plain stack
    FakeSlotDesc* chest = desc(&a, 0x6000, 0, 0xBB, 950);    // an item in a chest
    FakeSlotDesc* other = desc(&a, 0x7000, 0, 0xCC, 960);    // an item of another holder
    FakeSlotDesc* nowhere = desc(&a, 0x8000, 0, 0xDD, 970);  // a page the play data has no model for
    const std::vector<FakeSlotDesc*> frame = {own, stack, chest, other, nowhere};

    // 1. the local player's item: every detail-view provider sees the server entity and flag 2
    publish_frame(frame);
    auto v = lines_saw(ls, 0x5000, 0, 0xAA, 1, 900);
    CHECK(ls.calls == 1 && v.server_entity == 900 && v.client_entity == 900 && v.flags == kProvenView,
          "local player: the lines provider sees ServerEntity = the client entity and flag 2 (flags %u, entity %u)",
          v.flags, v.server_entity);
    g_stats_draw = true;
    g_stat_in = 10.0f;
    vs.view = KilnUiItemView{};
    show_detail(0x5000, 0, 0xAA, 1, 900);
    g_stats_draw = false;
    CHECK(vs.calls >= 1 && vs.view.server_entity == 900 && vs.view.flags == kProvenView,
          "local player: the tooltip value provider sees the same (flags %u)", vs.view.flags);
    fill_bar(0.0f, 0, 100);
    fill_view_bytes(g_mem.record, 0x5000, 0, 0xAA, 1, 900, 0, 0);
    bar.view = KilnUiItemView{};
    draw_detail();
    CHECK(bar.calls >= 1 && bar.view.server_entity == 900 && bar.view.flags == kProvenView,
          "local player: the detail bar provider sees the same (flags %u)", bar.view.flags);
    const auto window = read_details(o, 1);
    CHECK(window.ok == 1 && window.client_entity == 900 && window.view_flags == kProvenView &&
              lines_of(window) == std::vector<std::string>{"line"},
          "local player: Kiln's details window snapshot carries the same flags (%u) and the provider's lines",
          window.view_flags);

    // 2. an item that is not proven: another holder, a page without a model, a plain stack, one never drawn
    v = lines_saw(ls, 0x7000, 0, 0xCC, 1, 960);
    CHECK(ls.calls == 1 && v.server_entity == 0 && v.flags == kClientView,
          "another holder: ServerEntity stays None, flag 2 off, the client entity stays (flags %u)", v.flags);
    v = lines_saw(ls, 0x8000, 0, 0xDD, 1, 970);
    CHECK(ls.calls == 1 && v.server_entity == 0 && v.flags == kClientView, "no holder: ServerEntity None (flags %u)", v.flags);
    v = lines_saw(ls, 0x5001, 0, 0xAC, 5, 0);
    CHECK(ls.calls == 1 && v.server_entity == 0 && v.flags == (KUI_DETAIL_COPY | KUI_INVENTORY_SLOT),
          "plain stack: no entity of any kind (flags %u)", v.flags);
    v = lines_saw(ls, 0x5000, 3, 0xAA, 1, 977);
    CHECK(ls.calls == 1 && v.server_entity == 0 && v.flags == kClientView,
          "an entity the last frame did not draw: ServerEntity None (flags %u)", v.flags);
    v = lines_saw(ls, 0, 0, 0xAA, 0, 0);
    CHECK(ls.calls == 1 && v.server_entity == 0 && v.flags == (KUI_DETAIL_COPY | KUI_SYNTHETIC),
          "synthetic (a recipe): None, flag 16 only (flags %u)", v.flags);

    // 3. the table must be this item's: same entity on another page, or another item, is not proof
    v = lines_saw(ls, 0x6000, 0, 0xAA, 1, 900);
    CHECK(v.server_entity == 0 && v.flags == kClientView, "page mismatch: the entity drawn on another page is not proof");
    v = lines_saw(ls, 0x5000, 0, 0xAB, 1, 900);
    CHECK(v.server_entity == 0 && v.flags == kClientView, "item mismatch: the same entity with another item id is not proof");
    v = lines_saw(ls, 0, 0, 0xAA, 1, 900);  // no page in the view: the entity alone, drawn in a proven holder's slot
    CHECK(v.server_entity == 900 && v.flags == (KUI_DETAIL_COPY | KUI_CLIENT_ENTITY | KUI_SERVER_ENTITY),
          "no page in the view: the entity in a proven slot still proves it (flags %u)", v.flags);

    // 4. the open container
    fake::screen.hud_screen = 22;  // a storage chest, kiln.ui's target is its entity
    fake::target = 99;
    publish_frame(frame);
    v = lines_saw(ls, 0x6000, 0, 0xBB, 1, 950);
    CHECK(v.server_entity == 950 && v.flags == kProvenView, "open container: the chest's item has ServerEntity + flag 2 (flags %u)", v.flags);
    v = lines_saw(ls, 0x7000, 0, 0xCC, 1, 960);
    CHECK(v.server_entity == 0 && v.flags == kClientView, "open container: another holder's item is still None");
    v = lines_saw(ls, 0x5000, 0, 0xAA, 1, 900);
    CHECK(v.server_entity == 900, "open container: the local player's item stays proven beside it");
    fake::target = 123;  // kiln.ui names another container: fail closed
    publish_frame(frame);
    v = lines_saw(ls, 0x6000, 0, 0xBB, 1, 950);
    CHECK(v.server_entity == 0 && v.flags == kClientView, "container not kiln.ui's target: None");
    fake::target = 99;
    fake::screen.hud_screen = 9;  // no container screen at all
    publish_frame(frame);
    v = lines_saw(ls, 0x6000, 0, 0xBB, 1, 950);
    CHECK(v.server_entity == 0 && v.flags == kClientView, "no container screen: the chest's item is None");

    // 5. a table that is not the last completed frame's, or not this session's, proves nothing
    publish_frame(frame);
    fake::screen.frame += 5;  // frames went by without one the slot capture published
    v = lines_saw(ls, 0x5000, 0, 0xAA, 1, 900);
    CHECK(v.server_entity == 0 && v.flags == kClientView, "stale table (older than the last completed frame): None");
    publish_frame(frame);
    fake::client.session = 6;
    v = lines_saw(ls, 0x5000, 0, 0xAA, 1, 900);
    CHECK(v.server_entity == 0 && v.flags == kClientView, "another client session than the table's: None");
    fake::client.session = 5;
    publish_frame({});  // the inventory is closed: the last frame drew no slot
    v = lines_saw(ls, 0x5000, 0, 0xAA, 1, 900);
    CHECK(v.server_entity == 0 && v.flags == kClientView, "the last frame did not draw the item: None");
    publish_frame(frame);
    fake::screen.size = 0;  // kiln.ui's screen is not there: no frame to compare
    v = lines_saw(ls, 0x5000, 0, 0xAA, 1, 900);
    CHECK(v.server_entity == 0 && v.flags == kClientView, "no kiln.ui screen: None");
    fake::screen.size = sizeof fake::screen;

    // 6. one entity drawn in two places with different holders: ambiguous, the page decides or it is None
    FakeSlotDesc* twin = desc(&a, 0x7000, 1, 0xAA, 900);
    publish_frame({own, twin});
    v = lines_saw(ls, 0, 0, 0xAA, 1, 900);
    CHECK(v.server_entity == 0, "one entity under a proven and an unproven holder, no page in the view: None");
    v = lines_saw(ls, 0x5000, 0, 0xAA, 1, 900);
    CHECK(v.server_entity == 900, "the view's page picks the proven slot of that entity");
}

void detail_server_entity_without_capture() {
    // the slot row is off: the registration still works, ServerEntity stays None
    prime_detail_server();
    fake::rows.erase("ui.slots.inspect");
    const KilnOwner o = fake::owner("mod:detail-no-slots");
    LinesScript ls;
    ls.lines = {"line"};
    g_slot_hook = nullptr;
    g_frame_hook = nullptr;
    CHECK(add_lines(o, 0, &ls) != 0 && arm_tooltip() && !arm_slots(),
          "no slot row: the lines provider registers, the slot capture is not installed");
    show_detail(0x5000, 0, 0xAA, 1, 900);
    CHECK(ls.calls == 1 && ls.view.server_entity == 0 && ls.view.flags == kClientView,
          "no slot row: ServerEntity None, flag 2 off (flags %u)", ls.view.flags);
    // the slot hooks cannot be installed on this build: same
    prime_detail_server();
    fake::symbols.erase("ui/ItemSlot");
    const KilnOwner p = fake::owner("mod:detail-bad-slots");
    LinesScript lp;
    lp.lines = {"line"};
    CHECK(add_lines(p, 0, &lp) != 0 && arm_tooltip(), "unresolved slot hooks: the lines provider still registers");
    show_detail(0x5000, 0, 0xAA, 1, 900);
    CHECK(lp.calls == 1 && lp.view.server_entity == 0 && lp.view.flags == kClientView,
          "unresolved slot hooks: ServerEntity None (flags %u)", lp.view.flags);
}

void detail_server_tests() {
    detail_server_entity();
    detail_server_entity_without_capture();
}
