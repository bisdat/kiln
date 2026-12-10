// SPDX-License-Identifier: MIT
// The ingredient rows' "available" count hook (feature stations.stock_ui) as kiln-items runs it on a Kiln client, on fake
// game functions: which call sites it raises (the production station's row widget, and since GitHub #132 the crafting
// menu's ingredient list and its row's options), the list's fixed-slot term, a fault in it, and the symbols it needs.
// Since 0.2.0-dev.32.14: the option count's second shape (clients 27054636 on inline the count there), a mid hook at the
// inlined count's join on fake registers and a fake row frame, and which shape resolve picks from the site's bytes.
// No game, no client: what the game draws is the real-client check.
#include "gf_test_shim.h"
#include "../stations.cpp"
#include "station_layout_fixture.h"
#include <map>
#include <string>
namespace fixture {
uintptr_t ret = 0;
uint32_t game = 0, fixed = 0, fixed_calls = 0, last_item = 0;
const void* last_view = nullptr;
bool fixed_fault = false;
std::map<std::string, uintptr_t> symbols;
std::map<std::string, int64_t> constants;
std::map<std::string, uint32_t> lowered;
std::map<uintptr_t, int> mid2_links;
}
namespace kitems {
Engine E{};
KilnResult KILN_CALL dyes_set_stock(KilnEntity,const KilnStationStack*,uint32_t) { return KILN_ERR_UNAVAILABLE; }
const char* const kAccNames[A_COUNT] = {};
const uint32_t kAccHashes[A_COUNT] = {};
// received.cpp supplies the real ReceivedTag. Its commit hook and delivery are not exercised by this fixture.
uint32_t stamp_for(uint32_t, uint32_t) { std::abort(); }
KilnResult gear_read(KilnEntity, uint32_t, KilnItemsGearState*) { std::abort(); }
void tx_op_list(const uint8_t*, const uint8_t**, uint64_t*) { std::abort(); }
bool commit_rolls_back(const uint8_t*) { std::abort(); }
bool access_from_tx_reads(void*, Access*, TxWhy*) { std::abort(); }
bool verify_access(const uint64_t*,const int*,const int*,const int*,void*,Access*,bool*,char*,unsigned long*) { std::abort(); }
void abandon_tx(uint8_t*) { std::abort(); }
bool note_wanted() { return false; }
NoteLease::~NoteLease() {}
void NoteLease::begin(const Access&,const uint32_t*,uint32_t) { std::abort(); }
void NoteLease::end(const Access&) { std::abort(); }
bool run_move(const Access&,const MoveJob&,uint8_t*,KilnItemsMoveResult*,unsigned long*) { std::abort(); }
void items_count_move(bool) { std::abort(); }
bool read_fuel(uintptr_t,void*,KilnEntity,int32_t*,int32_t*,bool*,unsigned long*) { std::abort(); }
uint64_t items_next_ticket() { std::abort(); }
bool read_inventory(uintptr_t,void*,KilnEntity,ReadOut*,unsigned long*) { std::abort(); }
uintptr_t items_server_world() { return 0; }
void items_log(int,const char*,...) {}
uint64_t current_step() { return 1; }
const KilnApi* items_api() { return g_api; }
KilnOwner items_owner() { return 10; }
bool access_from_tx(void*,Access*) { std::abort(); }
bool access_from_tx_reads(void*,Access*) { std::abort(); }
bool setup_flags(const Access&,KilnEntity,uint8_t*) { std::abort(); }
bool read_pages(const Access&,KilnEntity,PageSet*,bool*) { std::abort(); }
void player_guard(const Access&,KilnEntity,PlayerGuard*) { std::abort(); }
bool inventory_matches(uintptr_t,KilnEntity,uint32_t,bool*,unsigned long*) { std::abort(); }
}
namespace {
using namespace kitems;
// stand-ins for the game's UiAvailableCount(item, view, stock map) and its fixed-slot count(item, view)
uint32_t __fastcall count_fn(uint32_t, const void*, const void*) { return fixture::game; }
uint32_t __fastcall fixed_fn(uint32_t item, const void* view) {
    ++fixture::fixed_calls;
    fixture::last_item = item;
    fixture::last_view = view;
    if (fixture::fixed_fault) RaiseException(0xe1230001, 0, 0, nullptr);
    return fixture::fixed;
}
KilnResult KILN_CALL raw(KilnOwner,uintptr_t target,const KilnHookOrder*,void*,void** next,KilnHandle* h) {
    *next = reinterpret_cast<void*>(target);  // the continuation is the stand-in itself: the test calls hk_avail directly
    *h = 1;
    return KILN_OK;
}
bool refuse_mid = false;
KilnResult KILN_CALL mid2(KilnOwner,uintptr_t target,const KilnHookOrder*,KilnMidFn,void*,KilnHandle* h) {
    if (refuse_mid) return KILN_ERR_UNAVAILABLE;
    ++fixture::mid2_links[target];  // the test calls hk_avail_option directly
    *h = 2;
    return KILN_OK;
}
KilnResult KILN_CALL revoke(KilnHandle) { return KILN_OK; }
uintptr_t KILN_CALL caller(KilnHandle) { return fixture::ret; }
KilnHooksApi hooks = [] { KilnHooksApi t{}; t.header = {sizeof t, KILN_HOOKS_VERSION}; t.raw_detour = &raw; t.mid2 = &mid2;
                          t.caller = &caller; t.revoke = &revoke; return t; }();
KilnResult KILN_CALL report(KilnOwner,KilnStr feature,uint32_t,uint32_t reason,KilnStr) {
    fixture::lowered[std::string(feature.ptr, feature.len)] = reason;
    return KILN_OK;
}
KilnCapsApi caps = [] { KilnCapsApi t{}; t.header = {sizeof t, KILN_CAPS_VERSION}; t.report = &report; return t; }();
const void* KILN_CALL service(KilnStr name,uint32_t) {
    const std::string s(name.ptr, name.len);
    return s == KILN_HOOKS_SERVICE ? static_cast<const void*>(&hooks)
         : s == KILN_CAPS_SERVICE ? static_cast<const void*>(&caps)
         : s == KILN_GATE_FUNCTIONS_SERVICE ? static_cast<const void*>(gf_test_shim::api())
         : nullptr;
}
KilnResult KILN_CALL symbol(KilnStr name,uintptr_t* out) {
    const auto it = fixture::symbols.find(std::string(name.ptr, name.len));
    *out = it == fixture::symbols.end() ? 0 : it->second;
    return it == fixture::symbols.end() ? KILN_ERR_NOT_FOUND : KILN_OK;
}
KilnResult KILN_CALL constant(KilnStr name,int64_t* out) {
    const auto it = fixture::constants.find(std::string(name.ptr, name.len));
    if (it == fixture::constants.end()) return KILN_ERR_NOT_FOUND;
    *out = it->second;
    return KILN_OK;
}
uint32_t KILN_CALL side() { return KILN_SIDE_CLIENT; }
// a code page with direct calls: put_call(at, to) writes an E8 whose return is code + at + 5
alignas(16) uint8_t code[0x200] = {};
uintptr_t put_call(size_t at, uintptr_t to) {
    const auto ret = reinterpret_cast<intptr_t>(code + at + 5);
    const int32_t rel = static_cast<int32_t>(static_cast<intptr_t>(to) - ret);
    code[at] = 0xe8; std::memcpy(code + at + 1, &rel, 4);
    return static_cast<uintptr_t>(ret);
}
}
int main() {
    seed_station_layout(kitems::G);
    using namespace kitems;
    int checks=0,failed=0;
#define CHECK(x) do {++checks;if(!(x)){++failed;std::printf("FAIL %d %s\n",__LINE__,#x);}}while(0)
    KilnApi api{}; api.size=sizeof api; api.service=&service; api.symbol=&symbol; api.constant=&constant; api.side=&side;
    g_api=&api; g_owner=10;
    gf_test_shim::reset();
    gf_test_shim::state().auto_resolve_fakes = false;
    auto fk_avail = gf::stations::clientUiAvailableCount::set_fake([](uint32_t item, const void* view, const void* map) -> uint32_t {
        return count_fn(item, view, map);
    });
    auto fk_fixed = gf::stations::clientUiFixedSlotsCount::set_fake([](uint32_t item, const void* view) -> uint32_t {
        return fixed_fn(item, view);
    });
    auto sync_avail_gf = [&] {
        auto get = [&](const char* k) -> uintptr_t { auto it = fixture::symbols.find(k); return it == fixture::symbols.end() ? 0 : it->second; };
        gf_test_shim::set_addr(gf::stations::clientUiAvailableCount::kStableId, get("stations/client.UiAvailableCount"));
        gf_test_shim::set_addr(gf::stations::clientUiFixedSlotsCount::kStableId, get("stations/client.UiFixedSlotsCount"));
        gf_test_shim::set_tap_addr(gf::stations::clientCraftingMenuOption::kStableId,
                                   gf::stations::clientCraftingMenuOption::tap_availableOptionRet::kTapIndex,
                                   get("stations/client.AvailableOptionRet"));
    };
    auto resolve_avail = [&] { sync_avail_gf(); return avail_resolve(); };
    gf_test_shim::state().on_subscribe_tap = [&](uint32_t func_id, uint32_t tap_index, const char*) -> KilnResult {
        if (refuse_mid) return KILN_ERR_UNAVAILABLE;
        KilnGameFuncTapInfo ti{}; ti.size = sizeof ti;
        if (gf_test_shim::api()->tap_info(func_id, tap_index, &ti) == KILN_OK && ti.address) ++fixture::mid2_links[ti.address];
        return KILN_OK;
    };
    const auto fn = reinterpret_cast<uintptr_t>(&count_fn), fixed = reinterpret_cast<uintptr_t>(&fixed_fn);
    // the four sites: returns of calls to the count; JOIN is the inlined count's end (no call before it); OTHER another call
    const uintptr_t ROW1 = put_call(0x10, fn), ROW2 = put_call(0x30, fn), LIST = put_call(0x50, fn), OPTION = put_call(0x70, fn),
                    OTHER = put_call(0x90, fn), JOIN = reinterpret_cast<uintptr_t>(code + 0x120), NOT_COUNT = put_call(0xb0, fixed);
    constexpr int64_t SLOT = 0x58, FLAG = 0x25;
    const std::map<std::string, uintptr_t> all = {
        {"stations/client.UiAvailableCount", fn}, {"stations/client.AvailableRowRet1", ROW1},
        {"stations/client.AvailableRowRet2", ROW2}, {"stations/client.AvailableListRet", LIST},
        {"stations/client.AvailableOptionRet", OPTION}, {"stations/client.UiFixedSlotsCount", fixed}};
    const std::map<std::string, int64_t> consts = {{"stations/client.option.menu_slot", SLOT}, {"stations/client.menu.stock_flag", FLAG}};

    // the symbols: each one is required, a missing one lowers stations.stock_ui and nothing is hooked
    fixture::constants = consts;
    for (const auto& [missing, _] : all) {
        fixture::symbols = all; fixture::symbols.erase(missing); fixture::lowered.clear();
        CHECK(!resolve_avail());
        CHECK(fixture::lowered.count("stations.stock_ui") && fixture::lowered["stations.stock_ui"] == KILN_CAP_REASON_SYMBOL_MISSING);
    }
    // a station screen or list site that is not the return of a call to the count: that site alone keeps the game's count
    // (the row lowered with the reason), the other sites stay on
    for (const char* site : {"stations/client.AvailableRowRet1", "stations/client.AvailableRowRet2", "stations/client.AvailableListRet"}) {
        fixture::symbols = all; fixture::symbols[site] = NOT_COUNT; fixture::lowered.clear();
        CHECK(resolve_avail() && fixture::lowered["stations.stock_ui"] == KILN_CAP_REASON_SYMBOL_MISSING);
        const std::string name = site;
        CHECK(g_avail_sites.row1 == (name == "stations/client.AvailableRowRet1" ? 0 : ROW1) &&
              g_avail_sites.row2 == (name == "stations/client.AvailableRowRet2" ? 0 : ROW2) &&
              g_avail_sites.list == (name == "stations/client.AvailableListRet" ? 0 : LIST) && g_avail_sites.option == OPTION);
    }
    // no site calls the count: the count itself is not proven, nothing is hooked (the inlined option's join included)
    fixture::symbols = all; fixture::lowered.clear();
    for (const char* site : {"stations/client.AvailableRowRet1", "stations/client.AvailableRowRet2", "stations/client.AvailableListRet"})
        fixture::symbols[site] = NOT_COUNT;
    fixture::symbols["stations/client.AvailableOptionRet"] = JOIN;
    CHECK(!resolve_avail() && fixture::lowered["stations.stock_ui"] == KILN_CAP_REASON_SYMBOL_MISSING && !g_avail_option_at);
    // the inlined option count (27054636 on): it needs the menu's slot and flag; without them only the options keep the
    // game's count, with them the join is the mid hook's
    fixture::symbols = all; fixture::symbols["stations/client.AvailableOptionRet"] = JOIN;
    for (const char* missing : {"stations/client.option.menu_slot", "stations/client.menu.stock_flag"}) {
        fixture::constants = consts; fixture::constants.erase(missing); fixture::lowered.clear();
        CHECK(resolve_avail() && fixture::lowered["stations.stock_ui"] == KILN_CAP_REASON_SYMBOL_MISSING && !g_avail_option_at &&
              g_avail_sites.option == 0 && g_avail_sites.row1 == ROW1 && g_avail_sites.row2 == ROW2 && g_avail_sites.list == LIST);
    }
    fixture::constants = consts; fixture::constants["stations/client.menu.stock_flag"] = 0x100; fixture::lowered.clear();
    CHECK(resolve_avail() && fixture::lowered["stations.stock_ui"] == KILN_CAP_REASON_SYMBOL_MISSING && !g_avail_option_at);
    fixture::constants = consts; fixture::lowered.clear();
    CHECK(resolve_avail() && fixture::lowered.empty() && g_avail_option_at == JOIN && g_avail_sites.option == 0 &&
          g_avail_option_slot == SLOT && g_avail_option_flag == FLAG && g_avail_sites.list == LIST);
    // the call's shape (26430625): the option's return filters by caller, nothing mid-function
    fixture::symbols = all; fixture::lowered.clear();
    CHECK(resolve_avail() && fixture::lowered.empty() && g_avail_sites.option == OPTION && !g_avail_option_at);

    // hooked at the first snapshot (a server's: item 7, 20 of it in the bag, the chests and the player's sources)
    const KilnStationStack rows[1] = {{7, 20}};
    CHECK(t_set_craft_stock(rows, 1) == KILN_OK);
    avail_hook_on_demand();
    CHECK(g_avail_hooked.load() && !g_avail_option_hooked.load() && fixture::mid2_links.empty());
    if (!g_avail_hooked.load()) { std::printf("stock ui: the hook did not go in\n"); return 1; }
    uint8_t view[16] = {}, map[16] = {};
    auto at = [&](uintptr_t ret, uint32_t item, uint32_t game, uint32_t fixed_n) {
        fixture::ret = ret; fixture::game = game; fixture::fixed = fixed_n; fixture::fixed_calls = 0;
        return gf::stations::clientUiAvailableCount::invoke_for_test(item, view, map, ret).value;
    };
    // the crafting menu's list (#132): it adds the 3 in the view's fixed slots after this call, so 17 here shows 20
    CHECK(at(LIST, 7, 5, 3) == 17 && fixture::fixed_calls == 1 && fixture::last_item == 7 && fixture::last_view == view);
    CHECK(at(LIST, 7, 25, 3) == 25 && fixture::fixed_calls == 0);  // the game's own count is more: not even asked
    CHECK(at(LIST, 8, 5, 3) == 5 && fixture::fixed_calls == 0);    // an item the snapshot does not name
    // the row's options (#132) and the production station's two rows: the greater of the two counts
    CHECK(at(OPTION, 7, 5, 3) == 20 && fixture::fixed_calls == 0);
    CHECK(at(ROW1, 7, 5, 3) == 20 && at(ROW2, 7, 0, 0) == 20);
    // any other caller (building costs, a hint...) keeps the game's count
    CHECK(at(OTHER, 7, 5, 3) == 5 && at(0, 7, 5, 3) == 5);
    // a fault in the game's fixed-slot count: the game's own count, counted, and the next call still works
    fixture::fixed_fault = true;
    const uint32_t faults = g_avail_faults.load();
    CHECK(at(LIST, 7, 5, 3) == 5 && g_avail_faults.load() == faults + 1);
    fixture::fixed_fault = false;
    CHECK(at(LIST, 7, 5, 3) == 17);

    // ---- the inlined option count (clients 27054636, 27063612, 27093864) ----
    // resolve again on that shape: the next Pre adds the mid hook at the join; the count's hook stays
    fixture::symbols["stations/client.AvailableOptionRet"] = JOIN;
    CHECK(resolve_avail() && g_avail_option_at == JOIN && g_avail_sites.option == 0);
    refuse_mid = true; fixture::lowered.clear();
    avail_hook_on_demand();  // kiln.hooks refuses it: lowered, the other sites keep working, no second try
    CHECK(!g_avail_option_hooked.load() && g_avail_option_failed && fixture::lowered["stations.stock_ui"] == KILN_CAP_REASON_FAULTED &&
          at(ROW1, 7, 5, 3) == 20);
    refuse_mid = false; g_avail_option_failed = false; fixture::lowered.clear();
    avail_hook_on_demand();
    CHECK(g_avail_option_hooked.load() && fixture::mid2_links[JOIN] == 1 && fixture::lowered.empty());
    avail_hook_on_demand();
    CHECK(fixture::mid2_links[JOIN] == 1);  // once
    CHECK(at(OPTION, 7, 5, 3) == 5);        // the old call site is no site on this shape
    // the row's frame: the menu's list at [rbp + slot], its stock flag at + flag; rsi the option's record (+0 its item)
    alignas(16) uint8_t frame[0x80] = {}, menu[0x40] = {}, record[8] = {};
    const uint8_t* menu_ptr = menu;
    std::memcpy(frame + SLOT, &menu_ptr, sizeof menu_ptr);
    auto option = [&](uint32_t item, uint32_t game, bool flag) {
        menu[FLAG] = flag ? 1 : 0;
        std::memcpy(record, &item, 4);
        KilnRegisters r{};
        r.rbp = reinterpret_cast<uintptr_t>(frame); r.rsi = reinterpret_cast<uintptr_t>(record); r.rdi = game;
        r.rax = 0x1234; r.rbx = 0x5678;
        gf::stations::clientCraftingMenuOption::tap_availableOptionRet::trigger_for_test(r);
        CHECK(r.rax == 0x1234 && r.rbx == 0x5678 && r.rsi == reinterpret_cast<uintptr_t>(record));  // edi only
        return r.rdi;
    };
    const uint32_t raised = g_avail_raised.load();
    CHECK(option(7, 5, true) == 20 && g_avail_raised.load() == raised + 1);  // behind the flag: the greater count
    CHECK(option(7, 25, true) == 25);  // the game's own count is more
    CHECK(option(8, 5, true) == 5);    // an item the snapshot does not name
    CHECK(option(7, 0, true) == 20);   // no view (the inlined count leaves 0): as the call answered 0
    CHECK(option(7, 5, false) == 5);   // the bag-only branch (the call's site was never reached there)
    // a production station's screen names every item with none: nothing is raised anywhere
    const KilnStationStack none[2] = {{7, 0}, {9, 0}};
    CHECK(t_set_craft_stock(none, 2) == KILN_OK && option(7, 5, true) == 5);
    CHECK(t_set_craft_stock(rows, 1) == KILN_OK && option(7, 5, true) == 20);
    // the snapshot cleared (the menu closed): the game's counts
    CHECK(t_set_craft_stock(nullptr, 0) == KILN_OK && option(7, 5, true) == 5);
    CHECK(t_set_craft_stock(rows, 1) == KILN_OK);
#ifdef _WIN32
    // Windows SEH only: the Linux fixture does not model faults from invalid addresses.
    // a fault (an unreadable frame): this site stands down alone, the next Pre lowers the row, the other sites go on
    {KilnRegisters r{}; r.rbp = 0xdead000000000000ull; r.rdi = 5; fixture::lowered.clear();
     gf::stations::clientCraftingMenuOption::tap_availableOptionRet::trigger_for_test(r);
     CHECK(r.rdi == 5 && g_avail_option_off.load());
     avail_hook_on_demand();
     CHECK(fixture::lowered["stations.stock_ui"] == KILN_CAP_REASON_FAULTED && option(7, 5, true) == 5 && at(ROW1, 7, 5, 3) == 20);
     g_avail_option_off.store(false);}
#endif
    CHECK(option(7, 5, true) == 20);

    // ---- back on the call's shape: a production station's screen and the snapshot's end ----
    fixture::symbols["stations/client.AvailableOptionRet"] = OPTION;
    CHECK(resolve_avail() && g_avail_sites.option == OPTION);
    // a production station's screen (#132): its rows count only what their transfer buttons move, so the client names
    // every item with none there. The snapshot stays on (the "+1" / "+10" answers count only while it is), and no row of
    // any site is raised
    KilnStationFillAnswer answer{};
    answer.key.station = 1032;
    answer.key.recipe = 0x55;
    answer.crafts = 2;
    CHECK(t_set_fill_answers(&answer, 1) == KILN_OK);
    CHECK(t_set_craft_stock(none, 2) == KILN_OK && g_craft_on.load());
    {
        std::lock_guard lock(g_fill_mu);
        CHECK(g_fill_answers.size() == 1);
    }
    CHECK(at(ROW1, 7, 0, 0) == 0 && at(ROW2, 7, 4, 0) == 4 && at(OPTION, 7, 5, 3) == 5);
    CHECK(at(LIST, 7, 5, 3) == 5 && fixture::fixed_calls == 0);
    CHECK(t_set_craft_stock(rows, 1) == KILN_OK && at(ROW1, 7, 5, 3) == 20);  // a snapshot with counts raises again
    // the snapshot cleared (the menu closed): the game's counts everywhere, the answers gone
    CHECK(t_set_craft_stock(nullptr, 0) == KILN_OK && !g_craft_on.load());
    CHECK(at(LIST, 7, 5, 3) == 5 && at(OPTION, 7, 5, 3) == 5 && at(ROW1, 7, 5, 3) == 5);
    {
        std::lock_guard lock(g_fill_mu);
        CHECK(g_fill_answers.empty());
    }
    std::printf("stock ui: %d checks, %d failed\n",checks,failed);return failed?1:0;
}
