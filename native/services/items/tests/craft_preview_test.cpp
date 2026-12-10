// SPDX-License-Identifier: MIT
// #132: the actual scoped client RecipeApply/InventoryPay preview bridge on fake game functions. No game is run.
// Since 0.2.0-dev.31.12 also the alternate payer (RecipePayAlt, client 26430625 0x3f9700) the real preview takes: its
// descriptor byte tx+0xb0 is 0x40 (docs/re/stations.md §10.5). alt_pay below mirrors that function's control flow.
#include "gf_test_shim.h"
#include "../stations.cpp"
#include "station_layout_fixture.h"
#include <cstdarg>
#include <string>
#include <map>
namespace fixture {
uintptr_t ret = 0;
bool initialized=true, pages_ok=true, observe_take=true, null_take=false, bad_remainder=false;
bool skip_base_fetch=false, null_fetch=false, empty_fetch_view=false, unrelated_fetch=false;
uint32_t last_outer_error=99,last_outer_left=0,base_fetches=0;
uint8_t native_error=0, base_page_error=0;
using FetchFn = void*(__fastcall*)(void*,void*,uint32_t);
FetchFn fetch_detour=nullptr;
uintptr_t fetch_ret=0x14041154b;
// the alternate payer: who called it, where its takes return, and the client stock table it consults in mode 2
uintptr_t alt_ret=0, take_ret=0, take_site_override=0;
bool pay_route_override=false, alt_skip_take=false;
uint32_t alt_calls=0, alt_takes=0;
std::map<uint32_t,uint16_t> table;
std::map<uintptr_t,uint32_t> code_states;
uintptr_t late_foreign=0;
uint32_t installs=0, eligibility=0, after_payment=0, native_payment=4, payment_calls=0;
uint8_t storage[32]={}, recipe[0xb0]={};
std::string last_warn, last_info;
uintptr_t report_conflict_at=0;
// kiln-rules.dll's kiln_rules_free_crafting_preview: the local player's FREE_CRAFTING, and the dry runs it was asked to count
int free_on=0, free_counted=0;
}
namespace kitems {
Engine E{};
KilnResult KILN_CALL dyes_set_stock(KilnEntity,const KilnStationStack*,uint32_t) { return KILN_ERR_UNAVAILABLE; }
const char* const kAccNames[A_COUNT] = {};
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
void items_log(int level,const char* f,...) {
    if(level!=KILN_LOG_WARN && level!=KILN_LOG_INFO)return;
    char b[1024];va_list a;va_start(a,f);std::vsnprintf(b,sizeof b,f,a);va_end(a);
    (level==KILN_LOG_WARN ? fixture::last_warn : fixture::last_info)=b;
}
uint64_t current_step() { return 1; }
const KilnApi* items_api() { return g_api; }
KilnOwner items_owner() { return 10; }
bool access_from_tx(void*,Access*) { std::abort(); }
bool access_from_tx_reads(void*,Access*) { std::abort(); }
bool setup_flags(const Access&,KilnEntity,uint8_t*) { std::abort(); }
bool read_pages(const Access&,KilnEntity,PageSet* p,bool* init) { *p={};p->n=1;p->p[0].entity=99;*init=fixture::initialized;return fixture::pages_ok; }
void player_guard(const Access&,KilnEntity,PlayerGuard*) { std::abort(); }
bool inventory_matches(uintptr_t,KilnEntity,uint32_t,bool*,unsigned long*) { std::abort(); }
}
namespace {
using namespace kitems;
void* __fastcall job_storage(void*) {return fixture::storage;}
uint16_t* __fastcall component_index(void*,const uint32_t*) {static uint16_t v=1;return &v;}
PtrSize* __fastcall read_other(PtrSize* out,void*,uint64_t,uint32_t) {static uint8_t inv[kInventorySize]={};*out={inv,sizeof inv};return out;}
void* __fastcall item_find(uint32_t id,void*) {return id==7||id==8?fixture::recipe:nullptr;}
void __fastcall resolve(const void*,void* vec,const void*,void*) {auto* v=static_cast<ResolveVec*>(vec);v->count=1;wr(v->inline_,0x10,uint32_t{7});wr(v->inline_,0x14,uint32_t{5});}
void* __fastcall recipe_find(uint32_t id,void*) {return id==7?fixture::recipe:nullptr;}
void* __fastcall fetch(void* out,void*,uint32_t page) {
    if(page==2100)++fixture::base_fetches;
    std::memset(out,0,56);wr(out,0,page==2100?fixture::base_page_error:page==2400?uint8_t{0x1f}:uint8_t{0});
    if(!rd<uint8_t>(out,0) && !fixture::empty_fetch_view)wr(out,8,reinterpret_cast<void*>(1));
    return fixture::null_fetch?nullptr:out;
}
PayOut* __fastcall take(PayOut* out,void* tx,uint32_t entity,uint32_t,uint32_t count) {
    uint8_t page[56]={};
    if(fixture::unrelated_fetch) gf::items::inventoryPageFetch::invoke_for_test(page,reinterpret_cast<void*>(2),2400,fixture::fetch_ret);
    if(!(fixture::skip_base_fetch && entity==2100)) gf::items::inventoryPageFetch::invoke_for_test(page,tx,entity==1?99:entity,fixture::fetch_ret);
    // Native InventoryRemoveItems skips a failed page, yet returns error 0 and the unpaid remainder.
    *out={};out->error=fixture::native_error;out->left=count+fixture::bad_remainder;
    fixture::last_outer_error=out->error;fixture::last_outer_left=out->left;
    return fixture::null_take?nullptr:out;
}
// RecipePayAlt (0x3f9700): mode tx+0xb1 == 0 asks PayMaterial for the owner's whole line (return site 0x3f9777); any other
// mode first subtracts the client stock table's u16 count (0x4709a0 -> bases+0x1610), skips a covered line with no take,
// and asks PayMaterial for the remainder (return site 0x3f98a3). An error keeps the whole need; any remainder answers 4.
uint32_t __fastcall alt_pay(void* tx,void* costs,uint32_t owner,uint32_t multiplier,void* extra) {
    ++fixture::alt_calls;
    const auto* c=static_cast<const uint8_t*>(costs);
    const auto* lines=rd<const uint8_t*>(c,0);const uint64_t n=rd<uint64_t>(c,8);
    const uint8_t mode=static_cast<const uint8_t*>(tx)[0xb1];
    for(uint64_t i=0;i<n;++i) {
        const uint8_t* line=lines+i*24;
        const uint32_t item=extra?*static_cast<const uint32_t*>(extra):rd<uint32_t>(line,0x10);
        uint32_t need=multiplier*rd<uint32_t>(line,0x14);
        if(mode) {const auto t=fixture::table.find(item);const uint32_t have=t==fixture::table.end()?0:t->second;
                  if(have>=need)continue;need-=have;}
        if(fixture::alt_skip_take)return 4;
        fixture::take_ret=fixture::take_site_override?fixture::take_site_override:mode?g_preview_alt_stock_take_ret:g_preview_alt_take_ret;
        ++fixture::alt_takes;
        PayOut out{};gf::gems::payMaterial::invoke_for_test(&out,tx,owner,item,need,fixture::take_ret);
        if((out.error==0?out.left:need)!=0)return 4;
    }
    return 0;
}
uint32_t __fastcall apply(void* tx,const void*,const void* inputs,uint64_t,const void*,const uint32_t*,uint32_t owner,int32_t amount) {
    if(fixture::eligibility)return fixture::eligibility;
    ++fixture::payment_calls;
    // RecipeApply 0x3f8fe3: `test al,0x40` picks RecipePayAlt (returns to 0x3f8ff3) over InventoryPay (0x3f8fec)
    if((static_cast<uint8_t*>(tx)[0xb0]&0x40) && !fixture::pay_route_override) {
        if(fixture::late_foreign)fixture::code_states[fixture::late_foreign]=KILN_CODE_FOREIGN;
        const uint32_t paid=gf::rules::recipePayAlt::invoke_for_test(tx,const_cast<void*>(inputs),owner,amount,nullptr,fixture::alt_ret).value;
        return paid?paid:fixture::after_payment;
    }
    PayOut out{};if(fixture::observe_take) {gf::gems::payMaterial::invoke_for_test(&out,tx,owner,7,5,fixture::take_ret);gf::gems::payMaterial::invoke_for_test(&out,tx,2100,7,5,fixture::take_ret);}
    if(fixture::late_foreign)fixture::code_states[fixture::late_foreign]=KILN_CODE_FOREIGN;
    const uint32_t paid=craft_preview_impl(tx,const_cast<void*>(inputs),owner,amount,nullptr,g_preview_paid,fixture::native_payment);
    return paid?paid:fixture::after_payment;
}
KilnResult KILN_CALL raw(KilnOwner,uintptr_t target,const KilnHookOrder*,void* detour,void** next,KilnHandle* h) {
    // RecipePayAlt keeps its pinned address (its code-state range must not overlap the fixture's own functions)
    ++fixture::installs;*next=target==g_preview_alt?reinterpret_cast<void*>(&alt_pay):reinterpret_cast<void*>(target);*h=target;if(target==reinterpret_cast<uintptr_t>(&fetch))fixture::fetch_detour=reinterpret_cast<fixture::FetchFn>(detour);return KILN_OK;
}
KilnResult KILN_CALL code_state(uintptr_t at,size_t n,uint32_t* out,uint64_t* generation) {
    *out=KILN_CODE_ORIGINAL;*generation=1;
    for(auto [point,state]:fixture::code_states)if(point>=at && point-at<n) {*out=state;break;}
    return KILN_OK;
}
int KILN_CALL rules_free(int answered) {if(answered && fixture::free_on)++fixture::free_counted;return fixture::free_on;}
KilnResult KILN_CALL revoke(KilnHandle) {return KILN_OK;}
uintptr_t KILN_CALL caller(KilnHandle h) {
    if(h==reinterpret_cast<uintptr_t>(&fetch))return fixture::fetch_ret;
    if(h==reinterpret_cast<uintptr_t>(&take))return fixture::take_ret;
    if(h==g_preview_alt)return fixture::alt_ret;
    return fixture::ret;
}
KilnHooksApi hooks=[] {KilnHooksApi t{};t.header={sizeof t,KILN_HOOKS_VERSION};t.raw_detour=&raw;t.caller=&caller;t.revoke=&revoke;t.code_state=&code_state;return t;}();
KilnResult KILN_CALL describe_conflict(uintptr_t at,size_t n,char* text,size_t size) {
    if(fixture::report_conflict_at < at || fixture::report_conflict_at-at >= n) return KILN_ERR_NOT_FOUND;
    std::snprintf(text,size," (first unrecognised difference at +0x%llx, call redirected to example.dll)",
                  static_cast<unsigned long long>(fixture::report_conflict_at-at));
    return KILN_OK;
}
KilnHooksInternalApi internal_hooks={{sizeof internal_hooks,KILN_HOOKS_INTERNAL_VERSION},nullptr,&describe_conflict};
const void* KILN_CALL service(KilnStr name,uint32_t) {
    const std::string_view sv(name.ptr,name.len);
    if(sv==KILN_HOOKS_INTERNAL_SERVICE) return &internal_hooks;
    if(sv==KILN_GATE_FUNCTIONS_SERVICE) return gf_test_shim::api();
    return &hooks;
}
}
int main() {
    seed_station_layout(kitems::G);
    using namespace kitems;
    int checks=0,failed=0;
#define CHECK(x) do {++checks;if(!(x)){++failed;std::printf("FAIL %d %s\n",__LINE__,#x);}}while(0)
    KilnApi api{};api.size=sizeof api;api.service=&service;g_api=&api;g_owner=10;
    gf_test_shim::reset();
    gf_test_shim::state().on_subscribe = [](uint32_t, uint32_t phase, const char*) -> KilnResult {
        if (phase == KILN_GF_PHASE_AFTER) ++fixture::installs;
        return KILN_OK;
    };
    auto fk_js = gf::items::jobStorage::set_fake([](void* j) -> void* { return job_storage(j); });
    auto fk_cmf = gf::items::componentMapFind::set_fake([](void* m, const void* h) -> void* { return component_index(m, static_cast<const uint32_t*>(h)); });
    auto fk_ro = gf::world::readOther::set_fake([](void* o, void* s, uint64_t a, uint32_t e) -> void* { return read_other(static_cast<PtrSize*>(o), s, a, e); });
    auto fk_res = gf::stations::resolveRecipeInputs::set_fake([](const void* r, void* v, const void* s, void* reg) { resolve(r, v, s, reg); });
    auto fk_rf = gf::content::recipeFind::set_fake([](uint32_t id, void* reg) -> void* { return recipe_find(id, reg); });
    auto make_item_find_fake = [] { return gf::content::itemRegistryFind::set_fake([](uint32_t id, void* reg) -> void* { return item_find(id, reg); }); };
    auto fk_if = make_item_find_fake();
    auto fk_fetch = gf::items::inventoryPageFetch::set_fake([](void* o, void* t, uint32_t p) -> void* { return fetch(o, t, p); });
    auto fk_take = gf::gems::payMaterial::set_fake([](void* o, void* t, uint32_t e, uint32_t it, uint32_t c) -> void* { return take(static_cast<PayOut*>(o), t, e, it, c); });
    auto fk_alt = gf::rules::recipePayAlt::set_fake([](void* t, void* c, uint32_t o, uint32_t m, void* x) -> uint32_t { return alt_pay(t, c, o, m, x); });
    auto make_apply_fake = [] {
        return gf::items::recipeApply::set_fake([](void* t, const void* r, const void* in, uint64_t f, const void* s, const void* p, uint32_t o, int32_t a) -> uint32_t {
            return apply(t, r, in, f, s, static_cast<const uint32_t*>(p), o, a);
        });
    };
    auto fk_apply = make_apply_fake();
    auto reset_preview_hooks = [&] {
        const auto* f = gf::bound();
        if (g_preview_apply_before_sub) { f->unsubscribe(g_preview_apply_before_sub); g_preview_apply_before_sub = 0; }
        if (g_preview_apply_after_sub) { f->unsubscribe(g_preview_apply_after_sub); g_preview_apply_after_sub = 0; }
        if (g_preview_take_before_sub) { f->unsubscribe(g_preview_take_before_sub); g_preview_take_before_sub = 0; }
        if (g_preview_take_after_sub) { f->unsubscribe(g_preview_take_after_sub); g_preview_take_after_sub = 0; }
        if (g_preview_alt_sub) { f->unsubscribe(g_preview_alt_sub); g_preview_alt_sub = 0; }
        g_preview_hooked.store(false);
    };
    E.tx_ok=true;g_preview_paid=0x1234;g_client_recipes.store(reinterpret_cast<void*>(1));
    g_preview_apply=reinterpret_cast<uintptr_t>(&apply);g_preview_ret=0x5678;g_preview_pay=0x9876;g_preview_take=reinterpret_cast<uintptr_t>(&take);g_preview_feat=true;
    g_preview_remove=0x140411360;g_preview_stock=0x14046fa10;g_preview_rollback=0x140418150;
    g_preview_fetch=reinterpret_cast<uintptr_t>(&fetch);g_preview_fetch_ret=0x14041154b;g_preview_preferred_ret=0x140411474;
    g_preview_alt=0x1403f9700;g_preview_alt_ret=0x1234+7;g_preview_alt_table=0x1404709a0;
    g_preview_alt_take_ret=0x1403f9777;g_preview_alt_stock_take_ret=0x1403f98a3;fixture::alt_ret=g_preview_alt_ret;
    KilnStationStack stock[]={{7,5},{8,2}};CHECK(t_set_craft_stock(stock,2)==KILN_OK);
    // A foreign hook (including CBS at this site) or unknown code means no second patch and no attempt to enable.
    for(uint32_t state : {KILN_CODE_FOREIGN,KILN_CODE_UNKNOWN}) {
        fixture::code_states[g_preview_apply]=state;g_preview_failed=false;preview_hook_on_demand();CHECK(fixture::installs==0);
    }
    // The stand-down line names the occupied dependency of the route the pinned client's preview takes (RecipePayAlt).
    for(auto [at,name] : {std::pair<uintptr_t,const char*>{0x140411380,"InventoryRemoveItems"},{0x1404185a0,"InventoryRollback"},
                          {0x1403f9710,"RecipePayAlt"},{0x1404709a4,"stock table"}}) {
        fixture::code_states.clear();fixture::code_states[at]=KILN_CODE_FOREIGN;fixture::last_warn.clear();g_preview_failed=false;
        preview_hook_on_demand();CHECK(fixture::installs==0 && fixture::last_warn.find(name)!=std::string::npos);
    }
    fixture::code_states.clear();g_preview_failed=false;
    fixture::report_conflict_at=g_preview_alt+0x10e;
    fixture::code_states[fixture::report_conflict_at]=KILN_CODE_FOREIGN;
    preview_hook_on_demand();
    CHECK(fixture::installs==0 && fixture::last_warn.find("RecipePayAlt code state FOREIGN")!=std::string::npos &&
          fixture::last_warn.find("+0x10e, call redirected to example.dll")!=std::string::npos);
    // GitHub #132: Building Tools 0.34.0 redirects a call inside InventoryPay (+0x10e, 0x3f8aee) and Unified Tweaks Live
    // hooks inside BaseStockForPlayer (+0x155, 0x46fb65). Neither is on the RecipePayAlt route: the preview installs.
    fixture::report_conflict_at=0;fixture::code_states.clear();g_preview_failed=false;
    fixture::code_states[g_preview_pay+0x10e]=KILN_CODE_FOREIGN;fixture::code_states[0x14046fa10+0x155]=KILN_CODE_FOREIGN;
    preview_hook_on_demand();CHECK(fixture::installs==4 && g_preview_hooked.load());
    fixture::code_states.clear();
    uint8_t tx[0x100]={};void* job=reinterpret_cast<void*>(1);void* ctx=&job;wr(tx,0,ctx);wr(tx,8,reinterpret_cast<void*>(1));
    uint16_t accessor=1;wr(tx,0x18,&accessor);wr(tx,0x20,&accessor);tx[0xb1]=2;fixture::storage[8]=2;wr(fixture::storage,0,reinterpret_cast<void*>(1));
    wr(fixture::recipe,0x10,uint32_t{7});
    uint8_t lines[48]={};wr(lines,0x10,uint32_t{7});wr(lines,0x14,uint32_t{5});wr(lines,0x28,uint32_t{8});wr(lines,0x2c,uint32_t{2});
    struct {void* ptr;uint64_t n;} costs{lines,2};
    fixture::ret=g_preview_ret;
    auto run=[&] {return gf::items::recipeApply::invoke_for_test(tx,fixture::recipe,&costs,0,nullptr,nullptr,1,1,fixture::ret).value;};
    // Beside those two patches: the RecipePayAlt preview complements, an InventoryPay-route preview stays native and says
    // which code it saw (route, descriptor, module offset).
    fixture::code_states[g_preview_pay+0x10e]=KILN_CODE_FOREIGN;fixture::code_states[0x14046fa10+0x155]=KILN_CODE_FOREIGN;
    tx[0xb0]=0x40;{const auto calls=fixture::payment_calls;CHECK(run()==0 && fixture::payment_calls==calls+1);}
    tx[0xb0]=0;fixture::last_info.clear();CHECK(run()==4);
    CHECK(fixture::last_info.find("entry-code (payment 4 via InventoryPay, descriptor 0x00 mode 2")!=std::string::npos &&
          fixture::last_info.find("InventoryPay code state FOREIGN")!=std::string::npos);    fixture::code_states.erase(g_preview_pay+0x10e);fixture::last_info.clear();CHECK(run()==4);
    CHECK(fixture::last_info.find("BaseStockForPlayer code state FOREIGN")!=std::string::npos);
    fixture::code_states.clear();fixture::payment_calls=0;
    uint32_t display=99;
    CHECK(craft_adjust_impl(7,10,4,nullptr,&display)==0); // no status-as-count shortcut, even with stock
    CHECK(run()==0 && fixture::payment_calls==1); // linked-only authorized stock, native material shortage only
    {
        const bool stock = G.stock_layout.ok, fill = G.fill_layout.ok;
        G.stock_layout.ok = G.fill_layout.ok = false;
        CHECK(run()==0 && E.tx_ok && G.preview_layout.ok); // unrelated server layout loss does not stop the client preview
        G.stock_layout.ok = stock; G.fill_layout.ok = fill;
        G.preview_layout.ok = false;
        CHECK(run()==4 && E.tx_ok && G.stack_layout.ok); // its own capture loss keeps the native result
        G.preview_layout.ok = true;
        G.stack_layout.ok = false;
        CHECK(run()==4 && E.tx_ok && G.preview_layout.ok);
        G.stack_layout.ok = true;
    }
    CHECK(!t_preview.tx && !t_preview_diag); // scope never leaks to a real craft, another recipe or another worker
    CHECK(craft_preview_impl(tx,&costs,1,1,nullptr,g_preview_paid,4)==4);
    stock[1].count=1;t_set_craft_stock(stock,2);CHECK(run()==4); // every ingredient, not just the displayed recipe count
    CHECK(fixture::last_info.find("snapshot-insufficient (payment 4 via InventoryPay, descriptor 0x00 mode 2, item 0x00000008, need 2, counted 1")!=std::string::npos);
    stock[1].count=2;t_set_craft_stock(stock,2);
    fixture::eligibility=4;const auto called=fixture::payment_calls;CHECK(run()==4 && fixture::payment_calls==called);
    CHECK(fixture::last_info.find("no-matching-payment (payment not-observed")!=std::string::npos);
    fixture::eligibility=5;CHECK(run()==5);fixture::eligibility=0;
    for(uint32_t code : {2u,3u,5u}) {fixture::native_payment=code;CHECK(run()==code);}
    fixture::native_payment=4;
    fixture::base_page_error=0x1f;fixture::base_fetches=0;CHECK(run()==4);
    CHECK(fixture::last_info.find("native-page-read-error")!=std::string::npos);
    CHECK(fixture::base_fetches==1 && fixture::last_outer_error==0 && fixture::last_outer_left==5);
    fixture::native_payment=0;CHECK(run()==0);fixture::native_payment=4;fixture::base_page_error=0;
    fixture::skip_base_fetch=true;CHECK(run()==4);fixture::skip_base_fetch=false;
    fixture::null_fetch=true;CHECK(run()==4);fixture::null_fetch=false;
    fixture::empty_fetch_view=true;CHECK(run()==4);fixture::empty_fetch_view=false;
    fixture::fetch_ret=0x9999;CHECK(run()==4);fixture::fetch_ret=g_preview_preferred_ret;CHECK(run()==0);fixture::fetch_ret=g_preview_fetch_ret;
    fixture::unrelated_fetch=true;CHECK(run()==0);fixture::unrelated_fetch=false;
    uint8_t outside[56]={};CHECK(gf::items::inventoryPageFetch::invoke_for_test(outside,tx,2400,fixture::fetch_ret).value==outside && outside[0]==0x1f);CHECK(run()==0);
    CHECK(!t_preview_fetch && t_preview_take_stack.depth == 0);
    // Regression: post-payment output page fetch inside RecipeApply must not poison preview take observation.
    {
        auto fk_apply_post = gf::items::recipeApply::set_fake(
            [](void* t, const void* r, const void* in, uint64_t f, const void* s, const void* p, uint32_t o, int32_t a) -> uint32_t {
                const uint32_t rc = apply(t, r, in, f, s, static_cast<const uint32_t*>(p), o, a);
                uint8_t post_page[56]{};
                gf::items::inventoryPageFetch::invoke_for_test(post_page, t, 99, 0x7777);
                return rc;
            });
        CHECK(run()==0 && !t_preview_fetch && t_preview_take_stack.depth == 0);
    }
    // Regression: pre-payment InventoryPageFetch inside RecipeApply (before PayMaterial) must NOT be observed or poison take_error.
    {
        auto fk_apply_pre = gf::items::recipeApply::set_fake(
            [](void* t, const void* r, const void* in, uint64_t f, const void* s, const void* p, uint32_t o, int32_t a) -> uint32_t {
                uint8_t pre_page[56]{};
                gf::items::inventoryPageFetch::invoke_for_test(pre_page, t, 2400, 0x7777);
                return apply(t, r, in, f, s, static_cast<const uint32_t*>(p), o, a);
            });
        CHECK(run()==0 && !t_preview_fetch && t_preview_take_stack.depth == 0);
    }
    fk_apply = make_apply_fake();
    fixture::native_error=0x0b;CHECK(run()==4);fixture::native_error=0;
    g_log_preview_payment.budget.store(2);
    fixture::observe_take=false;CHECK(run()==4);fixture::observe_take=true;
    CHECK(fixture::last_info.find("no-native-material-take")!=std::string::npos);
    fixture::null_take=true;CHECK(run()==4);fixture::null_take=false;
    fixture::bad_remainder=true;CHECK(run()==4);fixture::bad_remainder=false;
    for(uint32_t code : {2u,4u,5u}) {fixture::after_payment=code;CHECK(run()==code);} // room, water, output checks remain native
    fixture::after_payment=0;
    fixture::native_payment=0;CHECK(run()==0); // bag/native/CBS already pays: unmodified
    fixture::native_payment=4;
    fixture::last_info.clear();fixture::ret=0x9999;CHECK(run()==4);fixture::ret=g_preview_ret;
    CHECK(fixture::last_info.empty()); // hosted/server RecipeApply is not this desktop's exact UI dry run
    fixture::storage[8]=0;CHECK(run()==4);fixture::storage[8]=2;
    CHECK(fixture::last_info.find("client-storage")!=std::string::npos);
    for(uint8_t flags : {uint8_t{0x10},uint8_t{0x04},uint8_t{0x50},uint8_t{0x44},uint8_t{0x41},uint8_t{0x80},uint8_t{0xc0}}) {
        tx[0xb0]=flags;fixture::last_info.clear();CHECK(run()==4);
        CHECK(fixture::last_info.find("transaction-mode-or-flags")!=std::string::npos);
    }
    tx[0xb0]=0;
    tx[0xb1]=1;CHECK(run()==4);tx[0xb1]=2;
    E.tx_ok=false;CHECK(run()==4);E.tx_ok=true;
    fk_if.reset();CHECK(run()==4);fk_if=make_item_find_fake();
    wr(tx,8,uint64_t{0});CHECK(run()==4);wr(tx,8,reinterpret_cast<void*>(1));
    fixture::initialized=false;CHECK(run()==4);fixture::initialized=true;
    fixture::pages_ok=false;CHECK(run()==4);fixture::pages_ok=true;
    wr(fixture::recipe,0x10,uint32_t{99});CHECK(run()==4);wr(fixture::recipe,0x10,uint32_t{7});
    wr(lines,0x14,uint32_t{0});CHECK(run()==4);wr(lines,0x14,uint32_t{5});
    wr(lines,0x28,uint32_t{7});CHECK(run()==4);wr(lines,0x28,uint32_t{8}); // duplicate lines cannot spend one snapshot twice
    CHECK(gf::items::recipeApply::invoke_for_test(tx,fixture::recipe,&costs,0,nullptr,nullptr,1,2,fixture::ret).value==4); // multiplication must be covered too
    fixture::code_states[g_preview_apply]=KILN_CODE_FOREIGN;CHECK(run()==4);
    fixture::code_states[g_preview_apply]=KILN_CODE_MANAGED;CHECK(run()==0);fixture::code_states.clear();
    // Address-specific dependency checks, including changes after entering the preview's original call.
    for(uintptr_t at : {g_preview_apply+0x10,g_preview_pay+0x10,g_preview_take+0x10,g_preview_ret,
                          uintptr_t{0x140411380},uintptr_t{0x14046fa70},uintptr_t{0x1404185a0},reinterpret_cast<uintptr_t>(&fetch)+0x20}) {
        // InventoryPay and BaseStockForPlayer are the InventoryPay route's alone: installing (the RecipePayAlt route) goes on
        const bool pay_route_only = at==g_preview_pay+0x10 || at==uintptr_t{0x14046fa70};
        for(uint32_t state : {KILN_CODE_FOREIGN,KILN_CODE_UNKNOWN}) {
            fixture::code_states[at]=state;CHECK(run()==4);
            fixture::native_payment=0;CHECK(run()==0);fixture::native_payment=4;fixture::code_states.clear();
        }
        fixture::code_states[at]=KILN_CODE_MANAGED;CHECK(run()==0);fixture::code_states.clear();
        fixture::late_foreign=at;CHECK(run()==4);fixture::late_foreign=0;fixture::code_states.clear();
        reset_preview_hooks();g_preview_failed=false;fixture::installs=0;
        for(uint32_t state : {KILN_CODE_FOREIGN,KILN_CODE_UNKNOWN}) {
            fixture::code_states[at]=state;g_preview_failed=false;preview_hook_on_demand();CHECK(fixture::installs==(pay_route_only?3u:0u));
        }
        fixture::code_states.clear();g_preview_failed=false;preview_hook_on_demand();
    }
    // ---- the alternate payer: the descriptor 0x40 the pinned client's preview actually uses (common setup 0x2bd88b) ----
    fixture::code_states.clear();
    tx[0xb0]=0x40;tx[0xb1]=2;fixture::table.clear();
    g_log_preview_payment.budget.store(1000);g_log_preview_entry.budget.store(1000);g_log_preview_native.budget.store(1000);
    {const auto calls=fixture::alt_calls;fixture::last_info.clear();g_log_preview.budget.store(4);
     CHECK(run()==0 && fixture::alt_calls==calls+1);            // linked-only stock: native 4, snapshot covers every line
     CHECK(fixture::last_info.find("material shortfall covered")!=std::string::npos);}
    CHECK(!t_preview.tx && !t_preview_diag);
    tx[0xb0]=0x48;CHECK(run()==0);tx[0xb0]=0x40;                // the workshop bit 0x08 (inputs only) keeps the route
    tx[0xb1]=0;CHECK(run()==0);tx[0xb1]=1;CHECK(run()==4);tx[0xb1]=2; // mode 0 (owner takes only) too; mode 1 unknown
    // the client table covers line 1 (no take there), the owner pays nothing of line 2: still one observed take
    fixture::table[7]=5;{const auto takes=fixture::alt_takes;CHECK(run()==0 && fixture::alt_takes==takes+1);}
    fixture::table[8]=2;{const auto takes=fixture::alt_takes;CHECK(run()==0 && fixture::alt_takes==takes);} // native 0 stays
    fixture::table.clear();
    stock[1].count=1;t_set_craft_stock(stock,2);fixture::last_info.clear();CHECK(run()==4);
    CHECK(fixture::last_info.find("snapshot-insufficient (payment 4 via RecipePayAlt, descriptor 0x40 mode 2, item 0x00000008, need 2, counted 1")!=std::string::npos);
    stock[1].count=2;t_set_craft_stock(stock,2);
    CHECK(gf::items::recipeApply::invoke_for_test(tx,fixture::recipe,&costs,0,nullptr,nullptr,1,2,fixture::ret).value==4); // the multiplier counts here too
    // identities: the payer's return, each take's return site, and the payer the descriptor names
    fixture::alt_ret=g_preview_paid;fixture::last_info.clear();CHECK(run()==4);
    CHECK(fixture::last_info.find("payment-caller")!=std::string::npos);fixture::alt_ret=g_preview_alt_ret;
    fixture::take_site_override=g_preview_alt_take_ret;fixture::last_info.clear();CHECK(run()==4); // mode 2 must take at 0x3f98a3
    CHECK(fixture::last_info.find("unrecognized-take-caller")!=std::string::npos);
    fixture::take_site_override=0x1403f8b00;CHECK(run()==4);fixture::take_site_override=0;
    fixture::pay_route_override=true;fixture::last_info.clear();CHECK(run()==4);   // 0x40 descriptor paid through InventoryPay
    CHECK(fixture::last_info.find("payment-caller")!=std::string::npos);fixture::pay_route_override=false;
    tx[0xb0]=0;{const auto calls=fixture::alt_calls;CHECK(run()==0 && fixture::alt_calls==calls);}tx[0xb0]=0x40; // route 0 kept
    // native observations: no take, take error, page read error, outer remainder beyond the asked count
    fixture::alt_skip_take=true;fixture::last_info.clear();CHECK(run()==4);fixture::alt_skip_take=false;
    CHECK(fixture::last_info.find("no-native-material-take")!=std::string::npos);
    fixture::native_error=0x0b;CHECK(run()==4);fixture::native_error=0;
    fixture::fetch_ret=0x9999;CHECK(run()==4);fixture::fetch_ret=g_preview_fetch_ret;
    fixture::bad_remainder=true;CHECK(run()==4);fixture::bad_remainder=false;
    for(uint32_t code : {2u,4u,5u}) {fixture::after_payment=code;CHECK(run()==code);} // water/output checks stay native
    fixture::after_payment=0;fixture::eligibility=5;CHECK(run()==5);fixture::eligibility=0;
    // outside the exact preview (another caller, another thread's craft, a server station's 0x40 cycle): native result
    fixture::ret=0x9999;CHECK(run()==4);fixture::ret=g_preview_ret;
    {fixture::take_ret=g_preview_alt_stock_take_ret;const auto calls=fixture::alt_calls;
     CHECK(gf::rules::recipePayAlt::invoke_for_test(tx,&costs,1,1,nullptr,fixture::alt_ret).value==4 && fixture::alt_calls==calls+1);}
    // code state of the payer and its stock-table read, at entry and changed during the call; and at install
    for(uintptr_t at : {g_preview_alt+0x10,g_preview_alt+0x1f0,uintptr_t{0x1404709a0}}) {
        for(uint32_t state : {KILN_CODE_FOREIGN,KILN_CODE_UNKNOWN}) {fixture::code_states[at]=state;CHECK(run()==4);fixture::code_states.clear();}
        fixture::code_states[at]=KILN_CODE_MANAGED;CHECK(run()==0);fixture::code_states.clear(); // kiln.rules' free-crafting link
        fixture::late_foreign=at;CHECK(run()==4);fixture::late_foreign=0;fixture::code_states.clear();
    }
    reset_preview_hooks();fixture::installs=0;
    for(uintptr_t at : {g_preview_alt+0x10,uintptr_t{0x1404709a0}}) {
        fixture::code_states[at]=KILN_CODE_FOREIGN;g_preview_failed=false;fixture::last_warn.clear();preview_hook_on_demand();
        CHECK(fixture::installs==0 && fixture::last_warn.find(at==0x1404709a0?"stock table":"RecipePayAlt")!=std::string::npos);
        fixture::code_states.clear();
    }
    g_preview_failed=false;preview_hook_on_demand();CHECK(fixture::installs==3 && g_preview_hooked.load()); // fetch kept
    // A stand-down is checked again in the next world, not once per session (Fuzen777's third ask on #132).
    reset_preview_hooks();fixture::installs=0;
    fixture::code_states[g_preview_alt+0x10]=KILN_CODE_FOREIGN;g_preview_failed=false;preview_hook_on_demand();
    CHECK(fixture::installs==0 && g_preview_failed.load());
    fixture::code_states.clear();preview_hook_on_demand();CHECK(fixture::installs==0); // the same world: still down
    {KilnWorldEvent stop{sizeof stop,KILN_WORLD_STOPPING,KILN_WORLD_CLIENT,1,0};client_world(&stop,nullptr);}
    CHECK(!g_preview_failed.load() && !g_craft_on.load());
    CHECK(t_set_craft_stock(stock,2)==KILN_OK);preview_hook_on_demand();CHECK(fixture::installs==3 && g_preview_hooked.load());
    t_set_craft_stock(nullptr,0);CHECK(run()==4); // missing/cleared snapshot is unknown, not free
    t_set_craft_stock(stock,2);tx[0xb0]=0;
    // ---- free crafting (AlphaNovaLight, 0.2.0-dev.31.31: Craft needed the materials with Kiln's free crafting on) ----
    // The same exact dry run answers the material payment "paid" while kiln.rules says the local player crafts free.
    reset_preview_hooks();g_preview_failed=false;fixture::installs=0;
    fixture::code_states.clear();fixture::table.clear();tx[0xb0]=0x40;tx[0xb1]=2;
    g_client_recipes.store(reinterpret_cast<void*>(1));         // the world stop above cleared it (client_pre reads it again)
    t_set_craft_stock(nullptr,0);                               // no linked stock at all
    preview_hook_on_demand();CHECK(fixture::installs==0);       // nothing asks for the dry run yet
    g_rules_free.store(&rules_free);
    preview_hook_on_demand();CHECK(fixture::installs==0 && !g_preview_hooked.load()); // kiln.rules: no free crafting
    fixture::free_on=1;
    preview_hook_on_demand();CHECK(fixture::installs==3 && g_preview_hooked.load());   // free crafting alone hooks it
    // zero materials (the bag and the client table hold nothing): payable on both routes, for one and for ten
    {const auto takes=fixture::alt_takes;fixture::free_counted=0;fixture::last_info.clear();g_log_preview_free.budget.store(4);
     CHECK(run()==0 && fixture::alt_takes==takes+1 && fixture::free_counted==1);
     CHECK(fixture::last_info.find("free crafting (the local player's FreeCrafting) answers the materials paid")!=std::string::npos);}
    CHECK(gf::items::recipeApply::invoke_for_test(tx,fixture::recipe,&costs,0,nullptr,nullptr,1,10,fixture::ret).value==0);
    tx[0xb1]=0;CHECK(run()==0);tx[0xb1]=2;                      // the owner alone (stock mode 0)
    tx[0xb0]=0x48;CHECK(run()==0);tx[0xb0]=0x40;                // a workshop's inputs-only bit
    tx[0xb0]=0;CHECK(run()==0);tx[0xb0]=0x40;                   // the InventoryPay route (kiln.rules' payment hook)
    CHECK(!t_preview.tx && !t_preview_diag);
    // the native takes and the server stock do not matter to free crafting
    fixture::native_error=0x0b;CHECK(run()==0);fixture::native_error=0;
    fixture::alt_skip_take=true;CHECK(run()==0);fixture::alt_skip_take=false;
    stock[1].count=1;t_set_craft_stock(stock,2);CHECK(run()==0);stock[1].count=2;t_set_craft_stock(nullptr,0);
    // what free crafting never changes: the game's eligibility before the payment, its water and output space after it,
    // a payment the game already made, other codes, another caller, another payer, foreign code on the route
    {const auto counted=fixture::free_counted;
     fixture::eligibility=4;CHECK(run()==4);fixture::eligibility=5;CHECK(run()==5);fixture::eligibility=0;
     fixture::table[7]=5;fixture::table[8]=2;CHECK(run()==0);fixture::table.clear(); // the table pays: the game's own 0
     CHECK(fixture::free_counted==counted);}
    for(uint32_t code : {2u,4u,5u}) {fixture::after_payment=code;CHECK(run()==code);}
    fixture::after_payment=0;
    tx[0xb0]=0;for(uint32_t code : {2u,3u,5u}) {fixture::native_payment=code;CHECK(run()==code);}fixture::native_payment=4;tx[0xb0]=0x40;
    fixture::ret=0x9999;CHECK(run()==4);fixture::ret=g_preview_ret; // the hosted server's RecipeApply: kiln.rules' own payment
    fixture::alt_ret=g_preview_paid;CHECK(run()==4);fixture::alt_ret=g_preview_alt_ret;
    fixture::pay_route_override=true;CHECK(run()==4);fixture::pay_route_override=false;
    for(uintptr_t at : {g_preview_alt+0x10,g_preview_apply+0x10,uintptr_t{0x1404709a0}}) {
        fixture::code_states[at]=KILN_CODE_FOREIGN;CHECK(run()==4);fixture::code_states.clear();
        fixture::late_foreign=at;CHECK(run()==4);fixture::late_foreign=0;fixture::code_states.clear();
    }
    g_off.store(true);CHECK(run()==4);g_off.store(false);
    for(uint8_t flags : {uint8_t{0x10},uint8_t{0x50}}) {tx[0xb0]=flags;CHECK(run()==4);}tx[0xb0]=0x40; // unknown descriptors
    // without the flag nothing changes: no linked stock refuses, linked stock still counts, and still needs the takes
    fixture::free_on=0;
    {const auto counted=fixture::free_counted;fixture::last_info.clear();
     CHECK(run()==4 && fixture::last_info.empty());             // no snapshot, no free crafting: not even scoped
     CHECK(t_set_craft_stock(stock,2)==KILN_OK);preview_hook_on_demand(); // linked crafting alone keeps the dry run hooked
     CHECK(g_preview_hooked.load() && run()==0);                // the linked chests' stock covers it
     stock[1].count=1;t_set_craft_stock(stock,2);fixture::last_info.clear();CHECK(run()==4);
     CHECK(fixture::last_info.find("snapshot-insufficient (payment 4 via RecipePayAlt")!=std::string::npos);
     stock[1].count=2;t_set_craft_stock(stock,2);
     fixture::native_error=0x0b;CHECK(run()==4);fixture::native_error=0;
     fixture::alt_skip_take=true;CHECK(run()==4);fixture::alt_skip_take=false;
     CHECK(fixture::free_counted==counted);}
    fixture::free_on=1;stock[1].count=1;t_set_craft_stock(stock,2);CHECK(run()==0); // free crafting wins over a short snapshot
    fixture::free_on=0;CHECK(run()==4);stock[1].count=2;t_set_craft_stock(stock,2); // and revoking it is immediate
    g_rules_free.store(nullptr);t_set_craft_stock(nullptr,0);fixture::free_on=1;CHECK(run()==4); // no kiln-rules.dll: the game's
    fixture::free_on=0;t_set_craft_stock(stock,2);tx[0xb0]=0;
    // Verify gf_test_shim::api()->call_ex supports BYPASS_ALL and DOWNSTREAM filtering.
    {
        int hi_hits = 0, lo_hits = 0;
        auto sub_hi = gf::gems::payMaterial::before(g_owner, [&](gf::gems::payMaterial::BeforeEvent&) { ++hi_hits; }, 5);
        auto sub_lo = gf::gems::payMaterial::before(g_owner, [&](gf::gems::payMaterial::BeforeEvent&) { ++lo_hits; }, -5);
        PayOut out{};
        CHECK(gf::gems::payMaterial::call_unhooked(g_owner, &out, tx, 1, 7, 1).ok() && hi_hits == 0 && lo_hits == 0);
        CHECK(gf::gems::payMaterial::call_downstream(g_owner, 0, &out, tx, 1, 7, 1).ok() && hi_hits == 0 && lo_hits == 1);
        KilnCallFrame bad_frame{};
        CHECK(gf::bound()->call_ex(g_owner, gf::gems::payMaterial::kStableId, &bad_frame, 0,
                                   KILN_GF_CALL_EX_BYPASS_ALL | KILN_GF_CALL_EX_DOWNSTREAM) == KILN_ERR_INVALID_ARGUMENT);
    }
    // Regression: nested PayMaterial with same tx cancelled by a higher-priority before must NOT pop the outer frame;
    // depth > 8 overflow must NOT attribute 9th-level fetches to frames[7] or leak t_preview_fetch.
    {
        bool cancel_inner_now = false;
        KilnGameFuncSubDesc cancel_desc{};
        cancel_desc.size = sizeof(cancel_desc);
        cancel_desc.func_id = gf::gems::payMaterial::kStableId;
        cancel_desc.phase = KILN_GF_PHASE_BEFORE;
        cancel_desc.priority = 10;
        KilnHandle cancel_h = 0;
        auto cancel_cb = +[](KilnGameFuncCall* call, void* user) {
            auto* flag = static_cast<bool*>(user);
            if (*flag) {
                *flag = false;
                call->flags |= KILN_GF_CALL_CANCELLED;
                call->frame->rax = call->frame->gpr[0];
            }
        };
        CHECK(gf::bound()->subscribe(g_owner, &cancel_desc, cancel_cb, &cancel_inner_now, &cancel_h) == KILN_OK);
        auto nested_take_fake = gf::gems::payMaterial::set_fake(
            [&](void* o, void* t, uint32_t e, uint32_t it, uint32_t c) -> void* {
                if (e == 1) {
                    // Inner cancelled PayMaterial on the SAME tx with a distinct PayOut* must not pop outer frame!
                    PayOut inner_out{};
                    cancel_inner_now = true;
                    gf::gems::payMaterial::invoke_for_test(&inner_out, t, 999, it, 1, fixture::take_ret);
                    CHECK(t_preview_take_stack.depth == 1 && t_preview_fetch != nullptr);
                }
                return take(static_cast<PayOut*>(o), t, e, it, c);
            });
        CHECK(run() == 0 && t_preview_take_stack.depth == 0 && t_preview_take_stack.overflow == 0 && !t_preview_fetch);
        gf::bound()->unsubscribe(cancel_h);
        nested_take_fake.reset();

        // Depth > 8 overflow isolation: 9th nested PayMaterial fetches a bad page; frames[7] must remain clean.
        int nest_level = 0;
        std::function<void*(void*, void*, uint32_t, uint32_t, uint32_t)> recurse_take;
        recurse_take = [&](void* o, void* t, uint32_t e, uint32_t it, uint32_t c) -> void* {
            ++nest_level;
            if (nest_level < 9) {
                PayOut inner_out{};
                gf::gems::payMaterial::invoke_for_test(&inner_out, t, e, it, c, fixture::take_ret);
            } else if (nest_level == 9) {
                // Overflowed 9th level: t_preview_fetch must be nullptr so this bad fetch cannot poison frames[7].
                CHECK(t_preview_take_stack.overflow == 1 && !t_preview_fetch);
                uint8_t bad_page[56]{};
                gf::items::inventoryPageFetch::invoke_for_test(bad_page, t, 2400, 0x7777);
            }
            --nest_level;
            return take(static_cast<PayOut*>(o), t, e, it, c);
        };
        auto ov_take_fake = gf::gems::payMaterial::set_fake(
            [&](void* o, void* t, uint32_t e, uint32_t it, uint32_t c) -> void* { return recurse_take(o, t, e, it, c); });
        CHECK(run() == 0 && t_preview_take_stack.depth == 0 && t_preview_take_stack.overflow == 0 &&
              !t_preview_fetch && !t_preview_take_stack.overflow_saved_fetch);
        ov_take_fake.reset();
        fk_take = gf::gems::payMaterial::set_fake(
            [](void* o, void* t, uint32_t e, uint32_t it, uint32_t c) -> void* { return take(static_cast<PayOut*>(o), t, e, it, c); });
    }
    std::printf("craft preview: %d checks, %d failed\n",checks,failed);return failed?1:0;
}
