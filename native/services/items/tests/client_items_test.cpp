// SPDX-License-Identifier: MIT
// kiln.items.client's moves (kiln_items_client.h, since 0.2.0-dev.32.13), the pure part (client_items_logic.h) on the
// host, no game: the ABI layout the managed side mirrors, the UI command layout check, the command id found in jump
// tables, the move rules, the command a move becomes (Quick Deposit's deposit and split, byte for byte), and the queue's
// pacing, timeout, cancel and drops.
//   tests/client_items_logic_test.sh
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <vector>

#include "../client_items_logic.h"

static int g_checks = 0, g_failed = 0;
#define CHECK(c)                                                              \
    do {                                                                      \
        ++g_checks;                                                           \
        if (!(c)) {                                                           \
            ++g_failed;                                                       \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c);          \
        }                                                                     \
    } while (0)

using namespace kitems::client_moves;

// The layout client 26430625, 27054636 and 27063612 capture (Quick Deposit's kCmd* for 26430625).
static CommandLayout qd_layout() {
    CommandLayout l;
    l.flag_index = 0x04;
    l.flag_on = 0x08;
    l.target = 0x0c;
    l.target_slot = 0x10;
    l.source = 0x18;
    l.source_slot = 0x1c;
    l.type = 0x24;
    l.amount = 0x26;
    return l;
}

// The values the three builds' reflection names (One 0, Half 1, All 2, CustomAmount 3, Destroy 4; RefillStacks 1,
// MoveAllStacks 2, ToActionbar 3, ToBackpack 4, Gifting 0).
static GameValues reflected() {
    GameValues g;
    for (int i = 0; i < 5; ++i) g.amount[i] = i;
    for (int i = 1; i < 5; ++i) g.flag[i] = i;
    g.flag[KILN_ITEMS_CLIENT_FLAG_GIFTING] = 0;
    return g;
}

static KilnItemsClientMove move() {
    KilnItemsClientMove m{};
    m.size = sizeof m;
    return m;
}

static KilnItemsClientEquip equip_req() {
    KilnItemsClientEquip e{};
    e.size = sizeof e;
    e.from = KILN_SLOT_ID(501, 2);
    e.slot = KILN_ITEMS_CLIENT_EQUIP_SPELL;
    return e;
}

static EquipCommandLayout eq_layout() {
    EquipCommandLayout l;
    l.slot = 0x04;
    l.eq_slot = 0x0c;
    return l;
}

static EquipGameValues reflected_equip() {
    EquipGameValues g;
    // kiln-game-value: sigdb/types keen::EquipmentSlot test fixture (0..16 direct, HookShot 21, Glider 22, Backpack 23)
    for (int i = 0; i < 17; ++i) g.slots[i] = i;
    g.slots[KILN_ITEMS_CLIENT_EQUIP_HOOK_SHOT] = 21;
    g.slots[KILN_ITEMS_CLIENT_EQUIP_GLIDER] = 22;
    g.slots[KILN_ITEMS_CLIENT_EQUIP_BACKPACK] = 23;
    return g;
}

static void abi() {
    CHECK(offsetof(KilnItemsClientMove, source_slot) == 8);
    CHECK(offsetof(KilnItemsClientMove, target_slot) == 16);
    CHECK(offsetof(KilnItemsClientMove, source) == 24);
    CHECK(offsetof(KilnItemsClientMove, target) == 28);
    CHECK(offsetof(KilnItemsClientMove, flag) == 36);
    CHECK(offsetof(KilnItemsClientStatus, queued) == 8);
    CHECK(offsetof(KilnItemsClientStatus, sent) == 16);
    CHECK(offsetof(KilnItemsClientStatus, detail) == 24);
    CHECK(offsetof(KilnItemsClientMoveStatus, move) == 24);
    CHECK(offsetof(KilnItemsClientApi, submit) == 48);
    CHECK(offsetof(KilnItemsClientEquip, from) == 8);
    CHECK(offsetof(KilnItemsClientEquip, slot) == 16);
    CHECK(offsetof(KilnItemsClientEquipStatus, equip) == 24);
    CHECK(offsetof(KilnItemsClientStatus2, equip_command) == 8);
    CHECK(offsetof(KilnItemsClientStatus2, equip_queued) == 12);
    CHECK(offsetof(KilnItemsClientStatus2, equips_sent) == 16);
    CHECK(offsetof(KilnItemsClientStatus2, detail) == 24);
    CHECK(offsetof(KilnItemsClientApi, status2) == 72);
    CHECK(offsetof(KilnItemsClientApi, submit_equip) == 80);
    CHECK(offsetof(KilnItemsClientApi, equip_status) == 88);
}

static void layouts() {
    CHECK(layout_ok(qd_layout()));
    CommandLayout l = qd_layout();
    l.amount = 0x23;  // over the type byte
    CHECK(!layout_ok(l));
    l = qd_layout();
    l.type = 0;  // the command id's byte
    CHECK(!layout_ok(l));
    l = qd_layout();
    l.source_slot = kBuffer - 4;  // runs past the buffer
    CHECK(!layout_ok(l));
    CHECK(!layout_ok(CommandLayout{}));  // nothing captured

    CHECK(equip_layout_ok(eq_layout()));
    EquipCommandLayout el = eq_layout();
    el.eq_slot = 0x08;  // inside 8-byte slot
    CHECK(!equip_layout_ok(el));
    el = eq_layout();
    el.slot = 0;
    CHECK(!equip_layout_ok(el));
    el = eq_layout();
    el.eq_slot = kBuffer;
    CHECK(!equip_layout_ok(el));
    CHECK(!equip_layout_ok(EquipCommandLayout{}));
}

static void command_ids() {
    // ids 1..6: id 3 and id 5 share case 2 (the lowest wins), id 6 leads to case 0
    const uint8_t index[] = {0, 1, 2, 1, 2, 0};
    const uint32_t cases[] = {0x1000, 0x2000, 0x3000};
    CHECK(command_of(index, 6, cases, 3, 0x3000) == 3);
    CHECK(command_of(index, 6, cases, 3, 0x2000) == 2);
    CHECK(command_of(index, 6, cases, 3, 0x4000) == 0);
    const uint8_t bad[] = {0, 7};
    CHECK(command_of(bad, 2, cases, 3, 0x4000) == 0);  // an index past the case table
    CHECK(command_of(bad, 2, cases, 3, 0x1000) == 1);  // found before the bad index
    uint8_t idx256[256] = {};
    idx256[255] = 1;
    const uint32_t cases256[] = {0x1000, 0x3000};
    CHECK(command_of(idx256, 256, cases256, 2, 0x3000) == 256);  // find_command must guard id > 0xFF
}

static void rules() {
    KilnItemsClientMove m = move();
    m.source = 9;
    m.target = 77;
    m.flag = KILN_ITEMS_CLIENT_FLAG_REFILL_STACKS;
    m.amount = KILN_ITEMS_CLIENT_AMOUNT_ALL;
    CHECK(check(m) == KILN_OK);
    KilnItemsClientMove bad = m;
    bad.size = 36;
    CHECK(check(bad) == KILN_ERR_INVALID_ARGUMENT);
    bad = m;
    bad.count = 3;  // a count without AMOUNT_COUNT
    CHECK(check(bad) == KILN_ERR_INVALID_ARGUMENT);
    bad = m;
    bad.amount = KILN_ITEMS_CLIENT_AMOUNT_COUNT;  // AMOUNT_COUNT without one
    CHECK(check(bad) == KILN_ERR_INVALID_ARGUMENT);
    bad.count = 0x10000;
    CHECK(check(bad) == KILN_ERR_INVALID_ARGUMENT);
    bad.count = 0xFFFF;
    CHECK(check(bad) == KILN_OK);
    bad = m;
    bad.amount = KILN_ITEMS_CLIENT_AMOUNT_DESTROY;
    CHECK(check(bad) == KILN_OK);
    bad.amount = 5;
    CHECK(check(bad) == KILN_ERR_INVALID_ARGUMENT);
    bad = m;
    bad.flag = KILN_ITEMS_CLIENT_FLAG_GIFTING;
    CHECK(check(bad) == KILN_OK);
    bad.flag = 6;
    CHECK(check(bad) == KILN_ERR_INVALID_ARGUMENT);
    bad = m;
    bad.source = 0;  // nothing to take from
    CHECK(check(bad) == KILN_ERR_INVALID_ARGUMENT);
    bad.source_slot = KILN_SLOT_ID(40, 3);
    CHECK(check(bad) == KILN_OK);
    bad.source_slot = KILN_SLOT_ID(0, 3);  // a slot of no inventory
    CHECK(check(bad) == KILN_ERR_INVALID_ARGUMENT);
    bad.source_slot = KILN_SLOT_ID(40, 3) | (1ull << 40);  // bits past the index
    CHECK(check(bad) == KILN_ERR_INVALID_ARGUMENT);
    bad = m;
    bad.target = 0;
    CHECK(check(bad) == KILN_ERR_INVALID_ARGUMENT);

    KilnItemsClientEquip eq = equip_req();
    CHECK(check(eq) == KILN_OK);
    KilnItemsClientEquip bad_eq = eq;
    bad_eq.size = 16;
    CHECK(check(bad_eq) == KILN_ERR_INVALID_ARGUMENT);
    bad_eq = eq;
    bad_eq.reserved = 1;
    CHECK(check(bad_eq) == KILN_ERR_INVALID_ARGUMENT);
    bad_eq = eq;
    bad_eq.reserved2 = 1;
    CHECK(check(bad_eq) == KILN_ERR_INVALID_ARGUMENT);
    bad_eq = eq;
    bad_eq.slot = KILN_ITEMS_CLIENT_EQUIP_COUNT;
    CHECK(check(bad_eq) == KILN_ERR_INVALID_ARGUMENT);
    bad_eq = eq;
    bad_eq.from = 0;
    CHECK(check(bad_eq) == KILN_ERR_INVALID_ARGUMENT);
    bad_eq.from = KILN_SLOT_ID(0, 2);
    CHECK(check(bad_eq) == KILN_ERR_INVALID_ARGUMENT);
    bad_eq.from = KILN_SLOT_ID(501, 8);  // slot page index must be 0..7
    CHECK(check(bad_eq) == KILN_ERR_INVALID_ARGUMENT);
    bad_eq.from = KILN_SLOT_ID(501, 2) | (1ull << 40);
    CHECK(check(bad_eq) == KILN_ERR_INVALID_ARGUMENT);
}

static uint32_t u32(const uint8_t* p) {
    uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

static void commands() {
    alignas(16) uint8_t buf[kBuffer];
    const CommandLayout l = qd_layout();
    const GameValues g = reflected();
    // Quick Deposit's deposit (client.cpp 741): flag RefillStacks on, target the chest, source the player, type All
    KilnItemsClientMove deposit = move();
    deposit.source = 9;
    deposit.target = 4242;
    deposit.flag = KILN_ITEMS_CLIENT_FLAG_REFILL_STACKS;
    deposit.amount = KILN_ITEMS_CLIENT_AMOUNT_ALL;
    CHECK(encode(l, 0x30, g, deposit, buf));
    std::vector<uint8_t> want(kBuffer, 0);
    want[0] = 0x30;
    want[0x04] = 1;
    want[0x08] = 1;
    want[0x0c] = 0x92;  // 4242
    want[0x0d] = 0x10;
    want[0x18] = 9;
    want[0x24] = 2;
    CHECK(std::memcmp(buf, want.data(), kBuffer) == 0);
    // Quick Deposit's split (client.cpp 1028): slots set, entities 0, CustomAmount with the count at the amount
    KilnItemsClientMove split = move();
    split.source_slot = KILN_SLOT_ID(501, 7);
    split.target_slot = KILN_SLOT_ID(602, 0);
    split.amount = KILN_ITEMS_CLIENT_AMOUNT_COUNT;
    split.count = 300;
    CHECK(encode(l, 0x2c, g, split, buf));
    CHECK(buf[0] == 0x2c && u32(buf + 0x10) == 602 && buf[0x14] == 0 && u32(buf + 0x1c) == 501 && buf[0x20] == 7);
    CHECK(u32(buf + 0x0c) == 0 && u32(buf + 0x18) == 0 && buf[0x24] == 3 && buf[0x26] == 44 && buf[0x27] == 1);
    CHECK(buf[0x04] == 0 && buf[0x08] == 0);
    // a flag this build does not name, or no command id: nothing to send
    GameValues missing = g;
    missing.flag[KILN_ITEMS_CLIENT_FLAG_TO_BACKPACK] = -1;
    deposit.flag = KILN_ITEMS_CLIENT_FLAG_TO_BACKPACK;
    CHECK(!encode(l, 0x30, missing, deposit, buf));
    missing.flag[KILN_ITEMS_CLIENT_FLAG_TO_BACKPACK] = 8;  // not a bit of the event's byte
    CHECK(!encode(l, 0x30, missing, deposit, buf));
    CHECK(!encode(l, 0, g, split, buf));
    // Gifting is the flags' bit 0: index 0, on
    KilnItemsClientMove gift = move();
    gift.source_slot = KILN_SLOT_ID(501, 1);
    gift.target = 77;
    gift.flag = KILN_ITEMS_CLIENT_FLAG_GIFTING;
    CHECK(encode(l, 0x30, g, gift, buf) && buf[0x04] == 0 && buf[0x08] == 1);

    // Equip command: [0] command id (0x2f / 0x33), [4..12] KilnSlotId, [12] keen::EquipmentSlot
    const EquipCommandLayout el = eq_layout();
    const EquipGameValues eg = reflected_equip();
    KilnItemsClientEquip eq = equip_req();  // slot 501 index 2 -> Spell (15)
    CHECK(encode(el, 0x33, eg, eq, buf));
    std::vector<uint8_t> want_eq(kBuffer, 0);
    want_eq[0] = 0x33;
    want_eq[4] = 0xf5;  // 501 & 0xff
    want_eq[5] = 0x01;  // 501 >> 8
    want_eq[8] = 2;
    want_eq[12] = 15;   // Spell
    CHECK(std::memcmp(buf, want_eq.data(), kBuffer) == 0);
    eq.slot = KILN_ITEMS_CLIENT_EQUIP_BACKPACK;
    CHECK(encode(el, 0x2f, eg, eq, buf) && buf[0] == 0x2f && buf[12] == 23);
    CHECK(!encode(el, 0, eg, eq, buf));
    EquipGameValues missing_eq = eg;
    missing_eq.slots[KILN_ITEMS_CLIENT_EQUIP_BACKPACK] = -1;
    CHECK(!encode(el, 0x33, missing_eq, eq, buf));
    // Every KILN_ITEMS_CLIENT_EQUIP_* (0..19) encodes to the reflected keen::EquipmentSlot (0..16, 21..23)
    const int expected_eq[KILN_ITEMS_CLIENT_EQUIP_COUNT] = {
        0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16, 21, 22, 23,
    };
    for (uint32_t s = 0; s < KILN_ITEMS_CLIENT_EQUIP_COUNT; ++s) {
        eq.slot = s;
        CHECK(encode(el, 0x33, eg, eq, buf));
        CHECK(buf[12] == static_cast<uint8_t>(expected_eq[s]));
    }
    eq.slot = KILN_ITEMS_CLIENT_EQUIP_COUNT;
    CHECK(!encode(el, 0x33, eg, eq, buf));
}

static void queue() {
    Queue q;
    const KilnOwner a = 11, b = 22;
    KilnItemsClientMove m = move();
    m.source = 9;
    m.target = 77;
    uint32_t id1 = 0, id2 = 0, id3 = 0;
    CHECK(q.add(a, 1, m, 1000, &id1) == KILN_OK && id1 != 0);
    CHECK(q.add(a, 1, m, 1000, &id2) == KILN_OK && id2 != id1);
    CHECK(q.add(b, 1, m, 1000, &id3) == KILN_OK);
    CHECK(q.queued() == 3);
    Entry e;
    CHECK(q.take(1000, 50, &e) && e.id == id1);
    Entry other;
    CHECK(!q.take(1000, 50, &other));  // one in flight at a time
    Entry seen;
    CHECK(q.find(a, id1, &seen) && seen.state == KILN_ITEMS_CLIENT_MOVE_QUEUED);
    q.finish(e, KILN_ITEMS_CLIENT_MOVE_SENT, 50, 1000);
    CHECK(q.find(a, id1, &seen) && seen.state == KILN_ITEMS_CLIENT_MOVE_SENT && seen.step == 50);
    CHECK(!q.find(b, id1, &seen));  // another owner's id is UNKNOWN
    // the pacing: 100 ms and two client steps
    CHECK(!q.take(1099, 60, &e));
    CHECK(!q.take(1200, 51, &e));
    CHECK(q.take(1100, 52, &e) && e.id == id2);
    q.finish(e, KILN_ITEMS_CLIENT_MOVE_DROPPED, 52, 1100);  // not sent: the pacing does not move on
    CHECK(q.take(1100, 52, &e) && e.id == id3);
    q.finish(e, KILN_ITEMS_CLIENT_MOVE_SENT, 52, 1100);
    CHECK(q.queued() == 0);
    // cancel: only the caller's own, only while queued
    uint32_t id4 = 0, id5 = 0;
    q.add(a, 1, m, 2000, &id4);
    q.add(b, 1, m, 2000, &id5);
    CHECK(q.cancel(b, id4) == 0);
    CHECK(q.cancel(a, id4) == 1);
    CHECK(q.cancel(a, id4) == 0);
    CHECK(q.find(a, id4, &seen) && seen.state == KILN_ITEMS_CLIENT_MOVE_CANCELLED);
    // an owner going drops only its own; a stopped world drops the rest
    uint32_t id6 = 0;
    q.add(a, 1, m, 2000, &id6);
    CHECK(q.drop(KILN_ITEMS_CLIENT_MOVE_CANCELLED, a) == 1);
    CHECK(q.queued() == 1);
    CHECK(q.drop(KILN_ITEMS_CLIENT_MOVE_DROPPED) == 1);
    CHECK(q.find(b, id5, &seen) && seen.state == KILN_ITEMS_CLIENT_MOVE_DROPPED);
    // timeout
    uint32_t id7 = 0;
    q.add(a, 1, m, 3000, &id7);
    q.expire(3000 + KILN_ITEMS_CLIENT_QUEUE_MS - 1);
    CHECK(q.find(a, id7, &seen) && seen.state == KILN_ITEMS_CLIENT_MOVE_QUEUED);
    CHECK(!q.take(3000 + KILN_ITEMS_CLIENT_QUEUE_MS, 1000, &e));
    CHECK(q.find(a, id7, &seen) && seen.state == KILN_ITEMS_CLIENT_MOVE_TIMEOUT);
    // the queue's bound, and the kept moves' bound
    Queue full;
    uint32_t id = 0, first = 0;
    for (uint32_t i = 0; i < KILN_ITEMS_CLIENT_MAX_QUEUED; ++i) CHECK(full.add(a, 1, m, 5000, i ? &id : &first) == KILN_OK);
    CHECK(full.add(a, 1, m, 5000, &id) == KILN_ITEMS_CLIENT_ERR_BUSY);
    CHECK(full.take(5000, 1000, &e));
    CHECK(full.queued() == KILN_ITEMS_CLIENT_MAX_QUEUED);
    CHECK(full.add(a, 1, m, 5000, &id) == KILN_ITEMS_CLIENT_ERR_BUSY);  // the in-flight move still occupies a place
    full.finish(e, KILN_ITEMS_CLIENT_MOVE_SENT, 1000, 5000);
    for (uint32_t i = 0; i < KILN_ITEMS_CLIENT_MAX_KEPT; ++i) {
        full.drop(KILN_ITEMS_CLIENT_MOVE_DROPPED);
        full.add(a, 1, m, 5000, &id);
    }
    CHECK(!full.find(a, first, &seen));  // fell out of the kept moves

    // Mixed FIFO queue for moves + equips and independent drop_kind
    Queue mixed;
    uint32_t mid = 0, eid = 0, mid2 = 0;
    CHECK(mixed.add(a, 1, m, 1000, &mid) == KILN_OK);
    CHECK(mixed.add_equip(a, 1, equip_req(), 1000, &eid) == KILN_OK && eid != mid);
    CHECK(mixed.add(a, 1, m, 1000, &mid2) == KILN_OK);
    CHECK(mixed.queued() == 3 && mixed.queued_moves() == 2 && mixed.queued_equips() == 1);
    CHECK(mixed.take(1000, 10, &e) && e.id == mid && e.kind == EntryKind::Move);
    mixed.finish(e, KILN_ITEMS_CLIENT_MOVE_SENT, 10, 1000);
    CHECK(mixed.queued_moves() == 1 && mixed.queued_equips() == 1);
    CHECK(mixed.drop_kind(EntryKind::Equip, KILN_ITEMS_CLIENT_MOVE_DROPPED) == 1);
    CHECK(mixed.find(a, eid, &seen) && seen.kind == EntryKind::Equip && seen.state == KILN_ITEMS_CLIENT_MOVE_DROPPED);
    CHECK(mixed.queued() == 1 && mixed.queued_moves() == 1 && mixed.queued_equips() == 0);
    CHECK(mixed.take(1100, 12, &e) && e.id == mid2 && e.kind == EntryKind::Move);
    mixed.finish(e, KILN_ITEMS_CLIENT_MOVE_SENT, 12, 1100);
    uint32_t eid2 = 0;
    CHECK(mixed.add_equip(a, 1, equip_req(), 1200, &eid2) == KILN_OK);
    CHECK(mixed.cancel(a, eid2) == 1 && mixed.queued() == 0);

    // Clock earlier than entry timestamp / last sent timestamp must not underflow
    Queue skew;
    uint32_t sid1 = 0, sid2 = 0;
    CHECK(skew.add(a, 1, m, 5000, &sid1) == KILN_OK);
    skew.expire(4999);
    CHECK(skew.queued() == 1 && skew.find(a, sid1, &seen) && seen.state == KILN_ITEMS_CLIENT_MOVE_QUEUED);
    CHECK(skew.take(5000, 10, &e) && e.id == sid1);
    skew.finish(e, KILN_ITEMS_CLIENT_MOVE_SENT, 10, 5000);
    CHECK(skew.add(a, 1, m, 5050, &sid2) == KILN_OK);
    CHECK(!skew.take(4999, 20, &e));  // now < last_ms_: must stay paced
    CHECK(skew.take(5100, 12, &e) && e.id == sid2);
}

void client_world_validation() {
    constexpr uintptr_t kWorld = 0x10002000;
    constexpr uintptr_t kOtherWorld = 0x10009000;
    constexpr uintptr_t kClient = 0x20001000;
    constexpr uintptr_t kInputObj = 0x30004000;

    // Missing client/world or detached input object drops cleanly without latching off.
    for (const ClientWorldPtrs p : {
             ClientWorldPtrs{0, kWorld, kInputObj, kWorld},
             ClientWorldPtrs{kClient, 0, kInputObj, kWorld},
         }) {
        const auto m = validate_client_world(p, kWorld, false, false);
        CHECK(m.result == WorldCheck::NoClientWorld && !m.should_latch);
        const auto eq = validate_client_world(p, kWorld, true, true);
        CHECK(eq.result == WorldCheck::NoClientWorld && !eq.should_latch);
    }
    for (const ClientWorldPtrs p : {
             ClientWorldPtrs{kClient, kWorld, 0, 0},
             ClientWorldPtrs{kClient, kWorld, kInputObj, 0},
         }) {
        const auto w = validate_client_world(p, kWorld, false, true);
        CHECK(w.result == WorldCheck::NoInputWorld && !w.should_latch);
    }

    // Regression: when client.world previously pointed to InputObject* instead of World*,
    // first mismatch before verification latches off loudly with a diagnostic naming client.world.
    {
        const ClientWorldPtrs gorelash{kClient, kInputObj, kInputObj, kWorld};
        const auto w = validate_client_world(gorelash, kWorld, false, true);
        CHECK(w.result == WorldCheck::Mismatch && w.should_latch);
        CHECK(std::strstr(w.detail, "client.world") != nullptr);
    }
    {
        const ClientWorldPtrs bad_input{kClient, kWorld, kInputObj, kOtherWorld};
        const auto w = validate_client_world(bad_input, kWorld, false, false);
        CHECK(w.result == WorldCheck::Mismatch && w.should_latch);
        CHECK(std::strstr(w.detail, "input.world") != nullptr);
    }
    {
        const ClientWorldPtrs both_wrong{kClient, kOtherWorld, kInputObj, kOtherWorld};
        const auto w = validate_client_world(both_wrong, kWorld, false, true);
        CHECK(w.result == WorldCheck::Mismatch && w.should_latch);
    }

    // Valid joined client state: direct world and input world both match Kiln's client world,
    // and both Move and Equip encode cleanly for UiDispatch.
    {
        const ClientWorldPtrs ok{kClient, kWorld, kInputObj, kWorld};
        const auto w_move = validate_client_world(ok, kWorld, false, false);
        const auto w_equip = validate_client_world(ok, kWorld, true, true);
        CHECK(w_move.result == WorldCheck::Ok && !w_move.should_latch && w_move.detail[0] == '\0');
        CHECK(w_equip.result == WorldCheck::Ok && !w_equip.should_latch && w_equip.detail[0] == '\0');

        Queue q;
        KilnItemsClientMove m{};
        m.size = sizeof m;
        m.source = 100;
        m.target = 200;
        m.amount = KILN_ITEMS_CLIENT_AMOUNT_ALL;
        KilnItemsClientEquip eq = equip_req();
        uint32_t mid = 0, eid = 0;
        CHECK(q.add(1, 42, m, 1000, &mid) == KILN_OK);
        CHECK(q.add_equip(1, 42, eq, 1000, &eid) == KILN_OK);
        Entry took;
        uint8_t buf[kBuffer];
        const CommandLayout ml = qd_layout();
        GameValues mv;
        mv.amount[KILN_ITEMS_CLIENT_AMOUNT_ALL] = 2;
        CHECK(q.take(1000, 10, &took) && took.id == mid);
        CHECK(encode(ml, 0x30, mv, took.move, buf) && buf[0] == 0x30);
        q.finish(took, KILN_ITEMS_CLIENT_MOVE_SENT, 10, 1000);

        EquipCommandLayout el{0x04, 0x0C};
        EquipGameValues ev;
        ev.slots[KILN_ITEMS_CLIENT_EQUIP_SPELL] = 15;
        const uint64_t next_ms = 1000 + KILN_ITEMS_CLIENT_GAP_MS;
        const uint64_t next_step = 10 + KILN_ITEMS_CLIENT_GAP_STEPS;
        CHECK(q.take(next_ms, next_step, &took) && took.id == eid);
        CHECK(encode(el, 0x33, ev, took.equip, buf) && buf[0] == 0x33);
        q.finish(took, KILN_ITEMS_CLIENT_MOVE_SENT, next_step, next_ms);
    }

    // Transient mismatch after already verified refuses dispatch cleanly without permanently latching off.
    {
        const ClientWorldPtrs race{kClient, kOtherWorld, kInputObj, kOtherWorld};
        const auto w = validate_client_world(race, kWorld, true, true);
        CHECK(w.result == WorldCheck::Mismatch && !w.should_latch);
    }
}

int main() {
    abi();
    layouts();
    command_ids();
    rules();
    commands();
    queue();
    client_world_validation();
    std::printf("client_items_test: %d checks, %d failed\n", g_checks, g_failed);
    return g_failed ? 1 : 0;
}
