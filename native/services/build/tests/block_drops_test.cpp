// SPDX-License-Identifier: MIT
// Production runtime and policy over fake service tables; no game pointers or engine execution.
#include "../block_runtime.cpp"
#include "../../../plugins/emf/tests/fake_game_types.h"
#include <cstdio>
namespace {
KilnVoxel cell=KILN_VOXEL_MAKE(143,17);
bool on_tick=true,item_known=true,spawn_ok=true,drop_known=true;
uint64_t session_id=1;
int writes=0,pickups=0;KilnOwner seen_owner=0;std::string seen_origin;
KilnVec3 seen_position{};
KilnSpawnApi spawn{};KilnItemsApi items{};KilnTypesApi types{};
uint32_t KILN_CALL spawn_caps(){return KILN_SPAWN_CAP_PICKUP_RARITY;}
KilnResult KILN_CALL spawn_item(KilnOwner owner,uint32_t item,uint32_t count,KilnVec3 at,int32_t level,uint32_t rarity,uint32_t flags,KilnStr,KilnStr origin,KilnEntity* out){
    seen_owner=owner;seen_origin=std::string(kb::sv(origin));seen_position=at;
    if(!spawn_ok || !owner || !item || !count || count>65535 || level || rarity || flags!=KILN_SPAWN_NO_TRACK)return KILN_ERR_UNAVAILABLE;
    pickups+=count;*out=99;return KILN_OK;
}
KilnResult KILN_CALL item_info(uint32_t,KilnItemInfo*){return item_known?KILN_OK:KILN_ERR_NOT_FOUND;}
const void* KILN_CALL service(KilnStr name,uint32_t){
    const auto n=kb::sv(name);
    return n==KILN_SPAWN_SERVICE?static_cast<void*>(&spawn):n==KILN_ITEMS_SERVICE?static_cast<void*>(&items):n==KILN_TYPES_SERVICE?static_cast<void*>(&types):nullptr;
}
KilnResult KILN_CALL session(KilnSessionInfo* s){s->state=KILN_SESSION_HOST;s->lifecycle=1;s->worlds[KILN_WORLD_SERVER]=123;s->sessions[KILN_WORLD_SERVER]=session_id;return KILN_OK;}
uintptr_t KILN_CALL singleton(uintptr_t,KilnStr){return 123;}
}
namespace kb {
const KilnApi* g_api=nullptr;KilnOwner g_owner=7;Features F;
uint32_t fnv1a(std::string_view s,uint32_t h){for(unsigned char c:s)h=(h^c)*0x01000193u;return h;}
void logf(int,const char*,...){}
void set_detail(const char*,...){}
bool tick_thread(){return on_tick;}
bool world_running(){return true;}
uintptr_t server_world(){return 123;}
const VoxelWorld* vox(){static VoxelWorld v;v.cell=.5;v.tile[0]=v.tile[1]=16;v.tiles[0]=v.tiles[1]=1;return &v;}
KilnResult vox_read(const int32_t*,const uint32_t*,KilnVoxel* out,size_t count){if(count!=1)return KILN_ERR_INVALID_ARGUMENT;*out=cell;return KILN_OK;}
KilnResult vox_write(const KilnBuildWrite* q,KilnBuildResult* r,uint32_t){
    if(q->flags&KILN_BUILD_F_DRY_RUN){r->flags=KILN_BUILD_R_DRY_RUN;return KILN_OK;}
    ++writes;cell=q->cells[0];r->flags=KILN_BUILD_R_VERIFIED;return KILN_OK;
}
bool block_config_read(bool,uintptr_t,uint8_t,int64_t,int64_t,int32_t* h,int32_t* hp,KilnOwner){*h=0;*hp=100;return true;}
bool block_drop_read(bool,uintptr_t,uint8_t,const DropFields&,uint8_t guid[16],int32_t* rate,KilnOwner){guid[0]=42;*rate=2;return drop_known;}
int block_base_brick(uintptr_t,const int32_t*,KilnVoxel*,KilnOwner){return 0;}
bool block_damage_read(uintptr_t,const int32_t*,uint8_t*,KilnOwner){return false;}
bool block_damage_apply(uintptr_t,int64_t,uint32_t,const int32_t*,uint8_t,uint8_t*,KilnOwner){return false;}
}
int main(){
    int checks=0,failed=0;auto check=[&](bool ok,const char* what){++checks;if(!ok){++failed;std::printf("FAIL %s\n",what);}};
    fake_game_types::Catalog catalog;
    catalog.add_struct("keen::BuildingTerraformingConfig",64,{{"materialItem",0},{"blocksPerLootItemExchangeRate",24}},{16,4});
    catalog.add_struct("keen::TerrainTerraformingConfig",64,{{"terrainItem",4},{"terrainPerLootItemExchangeRate",28}},{16,4});
    types=fake_game_types::api(&catalog);
    spawn.header.size=sizeof spawn;spawn.capabilities=&spawn_caps;spawn.spawn_item_ex=&spawn_item;
    items.header.size=sizeof items;items.item_info=&item_info;
    KilnApi api{};api.service=&service;api.session=&session;api.singleton=&singleton;kb::g_api=&api;
    kb::F.read=kb::F.write=true;kb::metadata_on=true;
    kb::resolve_drops();
    KilnBuildBreak q{};q.size=sizeof q;q.flags=KILN_BUILD_BREAK_INSTANT|KILN_BUILD_BREAK_WORLD|KILN_BUILD_BREAK_DROPS;
    q.dims[0]=q.dims[1]=q.dims[2]=1;q.origin_mod=kb::kstr("test-mod");
    KilnBuildBreakResult r{};r.size=sizeof r;
    check(kb::break_box(&q,&r)==KILN_OK && r.removed==1 && r.dropped==0,"legacy runtime attaches qualified drop seams and carries half an item");
    cell=KILN_VOXEL_MAKE(143,255);
    check(kb::break_box(&q,&r)==KILN_OK && r.dropped==1 && pickups==1 && seen_owner==7 && seen_origin=="test-mod","legacy runtime attributes actual pickups to the service owner and preserves origin");
    check(seen_position.x==.25 && seen_position.y==.25 && seen_position.z==.25,"runtime drops at the world-space box center");
    auto reset_cell=[&]{cell=KILN_VOXEL_MAKE(143,23);};
    reset_cell();check(kb::break_box_owned(22,&q,&r)==KILN_OK && !r.dropped,"one caller has its own fractional yield");
    reset_cell();check(kb::break_box_owned(33,&q,&r)==KILN_OK && !r.dropped,"another caller cannot spend the first caller's yield");
    reset_cell();check(kb::break_box_owned(22,&q,&r)==KILN_OK && r.dropped==1 && seen_owner==22,"owned runtime preserves caller attribution");
    kb::block_world_closed();reset_cell();
    check(kb::break_box_owned(33,&q,&r)==KILN_OK && !r.dropped,"world close discards fractional yield");
    KilnTickInfo tick{};tick.clock=1;tick.clock_period=100000000;kb::block_tick(&tick);
    reset_cell();check(kb::break_box_owned(33,&q,&r)==KILN_OK && !r.dropped,"first world tick starts a new carry scope");
    ++session_id;kb::block_tick(&tick);reset_cell();
    check(kb::break_box_owned(33,&q,&r)==KILN_OK && !r.dropped,"replacement session clears yield even when the world address is reused");
    reset_cell();spawn_ok=false;const int paid=pickups;
    check(kb::break_box_owned(33,&q,&r)==KILN_ERR_UNAVAILABLE && r.refusal==KILN_BUILD_BLOCK_DROP_FAILED && r.removed==1 && !r.dropped && pickups==paid && cell==0,"failed pickup retains verified removal and never counts undelivered items");
    spawn_ok=true;reset_cell();
    check(kb::break_box_owned(33,&q,&r)==KILN_OK && !r.dropped,"pickup failure does not disable later breaks or refund its spent carry");
    item_known=false;reset_cell();int before=writes;
    check(kb::break_box_owned(33,&q,&r)==KILN_ERR_UNAVAILABLE && writes==before && cell!=0,"unknown catalog item refuses before voxel mutation");
    item_known=true;drop_known=false;
    check(kb::break_box_owned(33,&q,&r)==KILN_ERR_UNAVAILABLE && writes==before,"unreadable config refuses before voxel mutation");drop_known=true;
    spawn.header.size=offsetof(KilnSpawnApi,spawn_item_ex);
    check(kb::break_box_owned(33,&q,&r)==KILN_ERR_UNAVAILABLE && writes==before,"an old spawn table cannot enter the drop path");spawn.header.size=sizeof spawn;
    kb::loot_layout={};catalog.drop("keen::TerrainTerraformingConfig");
    check(kb::break_box_owned(33,&q,&r)==KILN_ERR_UNAVAILABLE && writes==before && !kb::drops_why.empty(),"missing reflection refuses with a capability reason");
    q.flags&=~KILN_BUILD_BREAK_DROPS;
    check(kb::break_box_owned(33,&q,&r)==KILN_OK && r.removed==1,"missing loot prerequisites do not disable non-drop breaks");
    on_tick=false;reset_cell();before=writes;
    check(kb::break_box_owned(33,&q,&r)==KILN_ERR_WRONG_THREAD && writes==before,"owned runtime retains server-thread enforcement");
    std::printf("block_drops_test: %d checks, %d failures\n",checks,failed);return failed?1:0;
}
