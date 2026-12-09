// SPDX-License-Identifier: MIT
// kiln.items v5 host test: the parts of equip and unequip that need no game memory (equip_logic.h): which values are
// equipment slots and where they sit in SlotSelection.equipment, the slot types of the game's equip, request
// validation, the meaning of the game's error codes, and where an item went after a change.
#include <cstdio>
#include <cstring>

#include "../equip_logic.h"
#include "../qualified_code.h"

namespace {
int failures = 0;
uint32_t code_kind = KILN_CODE_ORIGINAL;
bool bad_original = false;
KilnResult KILN_CALL original_code(uintptr_t address, void* out, size_t size) {
    const uint8_t* code = address == 2 ? kitems::kEquipLocationKindCode : kitems::kSelectEquipmentCode;
    if (size != (address == 2 ? sizeof(kitems::kEquipLocationKindCode) : sizeof(kitems::kSelectEquipmentCode)))
        return KILN_ERR_INVALID_ARGUMENT;
    std::memcpy(out, code, size);
    if (bad_original) static_cast<uint8_t*>(out)[0] ^= 1;
    return KILN_OK;
}
KilnResult KILN_CALL live_code(uintptr_t, size_t, uint32_t* state, uint64_t* generation) {
    *state=code_kind; *generation=1; return KILN_OK;
}
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    failures += !ok;
}

KilnItemsEquipRequest equip(uint8_t slot, uint64_t from) {
    KilnItemsEquipRequest r{};
    r.size = sizeof r;
    r.player = 1;
    r.equipment_slot = slot;
    r.slot = from;
    return r;
}

kitems::Page page(uint32_t entity) {
    kitems::Page p{};
    p.entity = entity;
    for (uint32_t k = 0; k < kitems::kSlotsPerPage; ++k) p.s[k].slot = KILN_SLOT_ID(entity, k);
    return p;
}
}  // namespace

int main() {
    using namespace kitems;
    static_assert(sizeof(KilnItemsEquipRequest) == 32 && sizeof(KilnItemsEquipResult) == 256 &&
                      sizeof(KilnItemsEquipStatus) == 192,
                  "the v5 records keep their sizes (the managed mirror depends on them)");

    KilnHooksApi hooks{}; hooks.header.size=sizeof hooks;
    hooks.read_original=&original_code; hooks.code_state=&live_code;
    check(qualified_code(&hooks, 1, kSelectEquipmentCode), "GiveEquip: the verified original helper entry is callable");
    check(qualified_code(&hooks, 2, kEquipLocationKindCode), "#139 GiveEquip: the original EquipLocationKind entry is callable");
    bad_original=true;
    check(!qualified_code(&hooks, 2, kEquipLocationKindCode), "#139 GiveEquip: an EquipLocationKind whose bytes differ is refused");
    bad_original=false; code_kind=KILN_CODE_FOREIGN;
    check(!qualified_code(&hooks, 2, kEquipLocationKindCode), "#139 GiveEquip: a foreign-patched EquipLocationKind is refused");
    code_kind=KILN_CODE_ORIGINAL;
    code_kind=KILN_CODE_MANAGED;
    check(qualified_code(&hooks, 1, kSelectEquipmentCode), "GiveEquip: a registry-owned helper detour is callable");
    code_kind=KILN_CODE_FOREIGN;
    check(!qualified_code(&hooks, 1, kSelectEquipmentCode), "GiveEquip: a foreign-patched helper is refused");
    code_kind=KILN_CODE_UNKNOWN;
    check(!qualified_code(&hooks, 1, kSelectEquipmentCode), "GiveEquip: unknown helper code is refused");
    code_kind=KILN_CODE_ORIGINAL; bad_original=true;
    check(!qualified_code(&hooks, 1, kSelectEquipmentCode), "GiveEquip: a helper whose file bytes differ is refused");
    bad_original=false;
    hooks.header.size=offsetof(KilnHooksApi,code_state);
    check(!qualified_code(&hooks, 1, kSelectEquipmentCode), "GiveEquip: a short hooks table cannot qualify a helper");
    hooks.header.size=sizeof hooks; hooks.read_original=nullptr;
    check(!qualified_code(&hooks, 1, kSelectEquipmentCode), "GiveEquip: absent original-code reads refuse the helper");
    hooks.read_original=&original_code; hooks.code_state=nullptr;
    check(!qualified_code(&hooks, 1, kSelectEquipmentCode), "GiveEquip: absent live-code qualification refuses the helper");
    hooks.code_state=&live_code;
    check(!qualified_code(nullptr,1,kSelectEquipmentCode) && !qualified_code(&hooks,0,kSelectEquipmentCode),
          "GiveEquip: no hooks service or helper address is never callable");

    // SlotSelection.equipment: 0-16 in order, then HookShot 21, Glider 22, Backpack 23 at 17-19
    bool round = true;
    for (int i = 0; i < 20; ++i) round = round && selection_index(game_slot_of(i)) == i;
    check(round, "every SlotSelection.equipment index maps to a game slot and back");
    check(selection_index(11) == 11 && selection_index(21) == 17 && selection_index(22) == 18 && selection_index(23) == 19,
          "Ring1 is entry 11, HookShot 17, Glider 18, Backpack 19");
    check(selection_index(17) < 0 && selection_index(20) < 0 && selection_index(24) < 0 && selection_index(25) < 0,
          "the building materials, Invalid and MainHand are no equipment slots");
    check(game_slot_of(-1) == 0xFF && game_slot_of(20) == 0xFF, "no game slot outside 0-19");

    // the game's slot types (0x936c30)
    check(slot_type_of(0) == 13 && slot_type_of(5) == 13 && slot_type_of(9) == 17, "vanity and armour slots take armour of their part");
    check(slot_type_of(10) == 37 && slot_type_of(11) == 37, "both ring slots take Armour_Ring");
    check(slot_type_of(12) == 5 && slot_type_of(13) == 18 && slot_type_of(14) == 6 && slot_type_of(15) == 7 && slot_type_of(16) == 8,
          "ranged weapon, shield, arrow, spell, bait");
    check(slot_type_of(21) == 34 && slot_type_of(22) == 35 && slot_type_of(23) == 38, "hook shot, glider, backpack");
    check(slot_type_of(24) == 0 && slot_type_of(0xFF) == 0, "no type outside the table");

    // request validation
    static_assert(KILN_ITEMS_EQUIP_IN_PLACE == 0x04u && KILN_ITEMS_HAS_EQUIP_IN_PLACE == 0x80u, "kiln_items.h: in-place equip ABI");
    const uint64_t s = KILN_SLOT_ID(2000, 3);
    check(equip_request_valid(equip(11, s)), "an equip of a slot into Ring1");
    check(equip_request_valid(equip(KILN_ITEMS_EQUIP_ANY, s)), "an equip into the item's own slot");
    {
        auto r = equip(14, s);
        r.flags = KILN_ITEMS_EQUIP_IN_PLACE;
        check(equip_request_valid(r), "an in-place equip of a slot is valid");
        r.flags = KILN_ITEMS_EQUIP_IN_PLACE | KILN_ITEMS_EQUIP_DRY_RUN;
        r.equipment_slot = KILN_ITEMS_EQUIP_ANY;
        check(equip_request_valid(r), "an in-place dry-run equip into the item's own slot is valid");
        r.slot = 0;
        r.flags = KILN_ITEMS_EQUIP_UNEQUIP | KILN_ITEMS_EQUIP_IN_PLACE;
        r.equipment_slot = 14;
        check(!equip_request_valid(r), "UNEQUIP and IN_PLACE are mutually exclusive");
    }
    check(in_place_slot_of(KILN_ITEMS_EQUIP_ANY, 5) == 12 && in_place_slot_of(KILN_ITEMS_EQUIP_ANY, 6) == 14 &&
              in_place_slot_of(KILN_ITEMS_EQUIP_ANY, 7) == 15 && in_place_slot_of(KILN_ITEMS_EQUIP_ANY, 8) == 16,
          "in_place_slot_of maps RangedWeapon, Arrow, Spell and Bait for ANY");
    check(in_place_slot_of(KILN_ITEMS_EQUIP_ANY, 1) == 0xFF && in_place_slot_of(KILN_ITEMS_EQUIP_ANY, 13) == 0xFF &&
              in_place_slot_of(14, 7) == 0xFF && in_place_slot_of(14, 6) == 14,
          "in_place_slot_of refuses mismatched slots and non-slotted types");
    check(!equip_request_valid(equip(11, 0)), "an equip needs a slot");
    check(!equip_request_valid(equip(18, s)), "a building material is refused");
    check(!equip_request_valid(equip(11, KILN_SLOT_ID(2000, 8))), "a slot index past 7 is refused");
    {
        auto r = equip(11, s);
        r.player = 0;
        check(!equip_request_valid(r), "player 0 is refused");
        r = equip(11, s);
        r.flags = 0x80;
        check(!equip_request_valid(r), "unknown flags are refused");
        r = equip(11, s);
        r.reserved2 = 1;
        check(!equip_request_valid(r), "non-zero reserved fields are refused");
        r = equip(11, 0);
        r.flags = KILN_ITEMS_EQUIP_UNEQUIP;
        check(equip_request_valid(r), "an unequip names the equipment slot only");
        r.equipment_slot = KILN_ITEMS_EQUIP_ANY;
        check(!equip_request_valid(r), "an unequip of ANY is refused");
        r = equip(11, s);
        r.flags = KILN_ITEMS_EQUIP_UNEQUIP;
        check(!equip_request_valid(r), "an unequip with a slot is refused");
        r = equip(11, 0);
        r.flags = KILN_ITEMS_EQUIP_UNEQUIP | KILN_ITEMS_EQUIP_DRY_RUN;
        r.pide = 7;
        check(!equip_request_valid(r), "an unequip with an item entity is refused");
    }

    // the game's error codes
    check(equip_status_of(0, false, true) == KILN_ITEMS_DONE, "0 is done");
    check(equip_status_of(0x15, false, true) == KILN_ITEMS_SLOT_CHANGED, "0x15: no item where the game looked");
    check(equip_status_of(0x11, true, false) == KILN_ITEMS_NO_ROOM, "an unequip refused with no free Generic slot is no room");
    check(equip_status_of(0x11, true, true) == KILN_ITEMS_REFUSED, "an unequip refused with room is refused");
    check(equip_status_of(0x11, false, false) == KILN_ITEMS_REFUSED && equip_status_of(0x1f, false, true) == KILN_ITEMS_REFUSED,
          "an equip refusal is refused");
    check(std::strstr(equip_error_text(0x11, false, false, true), "does not fit") != nullptr, "a wrong slot type says so");
    check(std::strstr(equip_error_text(0x11, true, true, false), "no free slot") != nullptr, "no room says so");
    check(equip_error_text(0, false, true, true)[0] == 0, "no text for success");

    // where an item went
    Page before[2] = {page(100), page(101)}, after[2] = {page(100), page(101)};
    before[0].s[2] = {KILN_SLOT_ID(100, 2), 0x55, 1, 7000};  // the ring, item entity 7000, in the backpack
    after[1].s[0] = {KILN_SLOT_ID(101, 0), 0x55, 1, 7000};   // now in the equipment page
    check(where_now(before, 2, after, 2, 0x55, 7000, 0) == KILN_SLOT_ID(101, 0), "an item entity is found where it is now");
    check(where_now(before, 2, after, 2, 0x55, 7000, KILN_SLOT_ID(101, 0)) == 0, "the excluded slot is never returned");
    before[0].s[5] = {KILN_SLOT_ID(100, 5), 0x66, 10, 0};    // arrows
    after[0].s[5] = {KILN_SLOT_ID(100, 5), 0x66, 10, 0};
    after[0].s[6] = {KILN_SLOT_ID(100, 6), 0x66, 20, 0};     // 20 arrows arrived in slot 6
    check(where_now(before, 2, after, 2, 0x66, 0, 0) == KILN_SLOT_ID(100, 6), "a plain stack is found where its count grew");
    after[0].s[6] = {};
    after[0].s[5].count = 30;                                // ... or merged into the stack it had
    check(where_now(before, 2, after, 2, 0x66, 0, 0) == KILN_SLOT_ID(100, 5), "a merged plain stack is found");
    check(where_now(before, 2, after, 2, 0x77, 0, 0) == 0 && where_now(before, 2, after, 2, 0, 0, 0) == 0,
          "nothing found: 0");

    // the session, read from the game's record in the Pre of the step a request runs in
    KilnPlayerSlotRaw now{};
    now.size = sizeof now;
    now.handle = 5u | (7u << 6);  // slot 5, generation 7
    now.state = 3;
    now.entity = 6;
    check(slot_of_handle(now.handle) == 5, "the slot is the handle's low 6 bits");
    check(session_holds(now, 5u | (7u << 6), 6), "the same handle, in game, the same entity: the session holds");
    check(!session_holds(now, 5u | (6u << 6), 6), "the slot reused by a new connection (another generation): refused");
    check(!session_holds(now, 0, 6), "no handle captured at the call: refused");
    check(!session_holds(now, now.handle, 7), "another entity in the record: refused");
    now.state = 4;
    check(!session_holds(now, now.handle, 6), "a player whose entity is being removed: refused");
    now.state = 2;
    check(!session_holds(now, now.handle, 6), "a connection still logging in: refused");

    // where equip can run: the core's session query, fail closed
    check(equip_here(KILN_OK, KILN_SESSION_DEDICATED) == EquipHere::Yes && equip_here(KILN_OK, KILN_SESSION_HOST) == EquipHere::Yes,
          "a dedicated server's or a host's live world runs requests");
    check(equip_here(KILN_OK, KILN_SESSION_REMOTE) == EquipHere::NoServerWorld && equip_here(KILN_OK, KILN_SESSION_NONE) == EquipHere::NoServerWorld,
          "a client joined elsewhere, a menu, a stopped world: no server world");
    check(equip_here(KILN_ERR_UNAVAILABLE, KILN_SESSION_DEDICATED) == EquipHere::Unknown,
          "a session query that does not answer is not a yes, whatever the state field holds");

    std::printf("equip-test: %s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}
