// SPDX-License-Identifier: MIT
// Shipped 27054636/27063612 expanded their selector inline storage. No game code runs here.
#define main ammo_existing_fixture
#include "presentation_api.cpp"
#undef main

static bool qualified=true;
static std::map<std::string,int64_t> measured;
static bool KILN_CALL measured_feature(KilnStr name) {
    return catalog_fixture_feature(name)||(qualified&&(std::string(name.ptr,name.len)=="qualified/ui.ammo.list"||
                       std::string(name.ptr,name.len)=="qualified/ui.ammo.pick"));
}
static KilnResult KILN_CALL measured_constant(KilnStr name,int64_t* out) {
    const auto i=measured.find(std::string(name.ptr,name.len));
    if(i==measured.end())return catalog_fixture_constant(name,out);*out=i->second;return KILN_OK;
}
static uint32_t layout_generation=7,layout_player=123;
static KilnResult KILN_CALL layout_state(KilnClientState* out) {
    *out={};out->size=sizeof *out;out->side=KILN_SIDE_CLIENT;out->session=KILN_SESSION_HOST;
    out->client_session=9;out->generation=layout_generation;out->local_player=layout_player;return KILN_OK;
}
static bool KILN_CALL layout_thread() {return true;}
static int absent(uint32_t,uint32_t) {return 0;}

int main() {
    KilnApi host{};host.constant=&measured_constant;host.feature=&measured_feature;
    host.subscribe_tick=&tick;host.unsubscribe=&unsubscribe;api=&host;
    measured={{"ui/ammo.group_stride",0xa20},{"ui/ammo.group_selected",0xa00},
              {"ui/ammo.group_valid",0xa08},{"ui/ammo.group_active",0x46e0}};
    CHECK(ammo::setup_layout());
    qualified=false;CHECK(!ammo::setup_layout());qualified=true;
    measured["ui/ammo.group_active"]++;CHECK(!ammo::setup_layout());measured["ui/ammo.group_active"]--;
    measured.erase("ui/ammo.group_valid");CHECK(!ammo::setup_layout());measured["ui/ammo.group_valid"]=0xa08;
    CHECK(ammo::setup_layout());
    alignas(SelectorGroup) std::array<uint8_t,0x46e8> storage{};
    auto* groups=reinterpret_cast<SelectorGroup*>(storage.data());
    auto* group=reinterpret_cast<SelectorGroup*>(storage.data()+0xa20);
    CHECK(ammo::group_at(groups,1)==group);
    SelectorRow rows[64]{};rows[0].item=555;rows[0].count=9;rows[1].item=556;rows[1].count=307;
    group->data=rows;group->count=2;group->capacity=64;
    uint64_t selected=1;uint8_t valid=1;
    std::memcpy(storage.data()+0xa20+0xa00,&selected,sizeof selected);
    std::memcpy(storage.data()+0xa20+0xa08,&valid,sizeof valid);
    CHECK(ammo::selection(group)==556);
    CHECK(ammo::select_identity(group,555));
    std::memcpy(&selected,storage.data()+0xa20+0xa00,sizeof selected);CHECK(selected==0);
    CHECK(ammo::cursor(group).valid&&ammo::cursor(group).item==555);
    CHECK(ammo::write_rows(group,rows,2,556));CHECK(ammo::selection(group)==556);
    // Every write left the old tail (now part of inline row storage) untouched.
    CHECK(std::all_of(storage.begin()+0xa20+0x628,storage.begin()+0xa20+0x638,[](uint8_t b){return b==0;}));
    storage[0x46e0]=1;
    {ammo::Frame current(groups,nullptr,1);CHECK(!current.rebuild[0]&&current.rebuild[1]);}

    // Replace -> native group -> synthetic pick -> public queue, then a cast's updated publication.
    KilnClientApi client_api{};client_api.state=&layout_state;client_api.on_client_thread=&layout_thread;
    ammo::client=&client_api;ammo::load_readers();ammo::ready.store(true);ammo::backpack_probe=&absent;
    ammo::catalog_session=9;ammo::catalog[1]={555,556};
    const uint32_t held=42;const uint32_t* access[16]{};access[15]=&held;
    auto* access_ptr=const_cast<void*>(static_cast<const void*>(access));
    {ammo::Frame frame(groups,access_ptr,0);ammo::after(frame,groups,access_ptr);}
    KilnUiAmmoContext context{};context.size=sizeof context;
    CHECK(ammo::context(7,KUA_KIND_SPELL,&context)==KILN_OK);
    KilnUiAmmoRow provided[]={{555,1,0,0},{556,307,0,1}};
    KilnUiAmmoPublish pub{sizeof pub,KUA_KIND_SPELL,KUA_MODE_REPLACE,2,9,0,context.game_serial,provided};
    CHECK(ammo::publish(7,&pub)==KILN_OK);
    {ammo::Frame frame(groups,access_ptr,0);ammo::after(frame,groups,access_ptr);}
    CHECK(group->count==2&&group->data[1].count==307);
    // Treat 556 as stored rather than backpack stock for the pick route.
    ammo::bindings.at(reinterpret_cast<uintptr_t>(group)).original.rows[1].count=0;
    ammo::bindings.at(reinterpret_cast<uintptr_t>(group)).original.rows[0].count=0;
    ammo_pick_call(groups,nullptr,1,556,1);CHECK(ammo::selection(group)==556);
    KilnUiAmmoPick picked{};uint32_t written=0;
    CHECK(ammo::take_picks(7,&picked,1,&written)==KILN_OK&&written==1&&picked.item==556&&picked.count==307);
    ammo_pick_call(groups,nullptr,1,555,2);CHECK(ammo::selection(group)==555);
    CHECK(ammo::take_picks(7,&picked,1,&written)==KILN_OK&&written==1&&picked.item==555);
    // Expanded-layout picks carry the same world/player identity as the old client's picks.
    ammo_pick_call(groups,nullptr,1,556,3);++layout_generation;
    CHECK(ammo::take_picks(7,&picked,1,&written)==KILN_OK&&written==0);--layout_generation;
    ammo_pick_call(groups,nullptr,1,555,4);++layout_player;
    CHECK(ammo::take_picks(7,&picked,1,&written)==KILN_OK&&written==0);--layout_player;
    provided[1].count=306;CHECK(ammo::publish(7,&pub)==KILN_OK);
    {ammo::Frame frame(groups,access_ptr,0);ammo::after(frame,groups,access_ptr);}
    CHECK(group->count==2&&group->data[1].count==306);
    CHECK(std::all_of(storage.begin()+0xa20+0x628,storage.begin()+0xa20+0x638,[](uint8_t b){return b==0;}));
    // The reveal counter belongs to play data, not the expanded group's old active-byte location.
    alignas(SelectorGroup) std::array<uint8_t,0x196b8> play{};
    auto* hud_groups=reinterpret_cast<SelectorGroup*>(play.data()+0x14fd0);
    play[0x14fd0+0x46e0]=1;ammo::reveal_sites.groups=0x14fd0;ammo::reveal_sites.count=0x2fe8;
    ammo::reveal(hud_groups,1);uint32_t count=0;std::memcpy(&count,play.data()+0x2fe8,sizeof count);
    CHECK(count==1);
    ammo::reveal(hud_groups,0);std::memcpy(&count,play.data()+0x2fe8,sizeof count);CHECK(count==1);
    std::cout<<"ammo new-build layout: "<<checks<<" checks passed\n";
}
