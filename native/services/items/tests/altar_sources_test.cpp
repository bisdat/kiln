// SPDX-License-Identifier: MIT
// GitHub #211: Flame Altar and Flame upgrades from the player's links registered with KILN_CRAFT_SOURCE_ALTAR,
// on the real kiln-items glue: altar_resolve, source_stock(KILN_CRAFT_SOURCE_STOCK_ALTAR) reading altar & flame
// recipe inputs from RecipeRegistry, altar_server_pre hooking items/RecipeApply, craft_pay_impl isolating altar/flame
// workshops to Altar-opted links only (never regular crafting links or station outputs), kiln.log payment path line,
// and client set_altar_stock + preview & AvailableListRet isolation between CraftStock and AltarStock.
#include "gf_test_shim.h"
#include "../stations.cpp"
#include "station_layout_fixture.h"
#include <cstdarg>
#include <map>
#include <string>

namespace fixture {
std::map<uint32_t, std::map<uint32_t, uint32_t>> inventory;
bool server_storage = true;
uint8_t stock_error = 0;
std::vector<uint32_t> paid, calls, stock_list;
void* bases = nullptr;
void* recipes = nullptr;
bool in_base = true;
void* expected_tx = nullptr;
bool wrong_tx = false;
}  // namespace fixture

namespace kitems {
Engine E{};
KilnResult KILN_CALL dyes_set_stock(KilnEntity, const KilnStationStack*, uint32_t) { return KILN_ERR_UNAVAILABLE; }
const char* const kAccNames[A_COUNT] = {};
const uint32_t kAccHashes[A_COUNT] = {};
uint32_t stamp_for(uint32_t, uint32_t) { std::abort(); }
KilnResult gear_read(KilnEntity, uint32_t, KilnItemsGearState*) { std::abort(); }
void tx_op_list(const uint8_t*, const uint8_t**, uint64_t*) { std::abort(); }
bool commit_rolls_back(const uint8_t*) { std::abort(); }
bool access_from_tx_reads(void*, Access*, TxWhy*) { std::abort(); }
bool verify_access(const uint64_t*, const int*, const int*, const int*, void*, Access*, bool*, char*, unsigned long*) { std::abort(); }
void abandon_tx(uint8_t*) { std::abort(); }
bool note_wanted() { return false; }
NoteLease::~NoteLease() {}
void NoteLease::begin(const Access&, const uint32_t*, uint32_t) { std::abort(); }
void NoteLease::end(const Access&) { std::abort(); }
bool run_move(const Access&, const MoveJob&, uint8_t*, KilnItemsMoveResult*, unsigned long*) { std::abort(); }
void items_count_move(bool) { std::abort(); }
bool read_fuel(uintptr_t, void*, KilnEntity, int32_t*, int32_t*, bool*, unsigned long*) { std::abort(); }
uint64_t items_next_ticket() { std::abort(); }
bool read_inventory(uintptr_t, void*, KilnEntity e, ReadOut* out, unsigned long*) {
    out->found = fixture::inventory.count(e) != 0;
    out->written = 0;
    out->info.initialized = out->found;
    for (auto [item, count] : fixture::inventory[e])
        if (count && out->written < out->capacity) {
            auto& slot = out->slots[out->written++];
            slot = {};
            slot.item = item;
            slot.count = count;
        }
    return true;
}
uintptr_t items_server_world() { return 1; }
std::vector<std::string> logs;
void items_log(int, const char* fmt, ...) {
    char b[1024]; va_list a; va_start(a, fmt); std::vsnprintf(b, sizeof b, fmt, a); va_end(a);
    logs.emplace_back(b);
}
uint64_t current_step() { return 1; }
const KilnApi* items_api() { return g_api; }
KilnOwner items_owner() { return 10; }
bool access_from_tx(void*, Access* out) { *out = {}; return fixture::server_storage; }
bool access_from_tx_reads(void*, Access* out) { *out = {}; return fixture::server_storage; }
bool setup_flags(const Access&, KilnEntity e, uint8_t* flags) { *flags = e <= 1023 ? 1 : 0; return fixture::inventory.count(e) != 0; }
bool read_pages(const Access&, KilnEntity e, PageSet* out, bool* initialized) {
    *out = {};
    *initialized = fixture::inventory.count(e) != 0;
    if (!*initialized) return false;
    out->n = 1;
    out->p[0].entity = e;
    size_t i = 0;
    for (auto [item, count] : fixture::inventory[e]) {
        if (i == 8) break;
        out->p[0].s[i++] = {0, item, count, 0};
    }
    return true;
}
void player_guard(const Access&, KilnEntity e, PlayerGuard* out) { *out = {}; out->is_player = e <= 1023; }
bool inventory_matches(uintptr_t, KilnEntity e, uint32_t, bool* match, unsigned long*) { *match = e > 1023 && fixture::inventory.count(e); return true; }
}  // namespace kitems

namespace {
using namespace kitems;
BaseHit* __fastcall base_at(BaseHit* hit, void*, const float*) { *hit = {}; hit->error = fixture::in_base ? 0 : 0x1f; return hit; }
void __fastcall base_stock(StockErr* err, StockLists* stock, uint64_t, uint64_t, void*, uint32_t) {
    *err = {}; err->error = fixture::stock_error; *stock = {};
    if (!err->error) { stock->items = fixture::stock_list.data(); stock->nitems = fixture::stock_list.size(); }
}
PayOut* __fastcall pay(PayOut* out, void* tx, uint32_t entity, uint32_t item, uint32_t n) {
    if (tx != fixture::expected_tx) fixture::wrong_tx = true;
    fixture::calls.push_back(entity);
    auto& count = fixture::inventory[entity][item];
    const auto take = std::min(n, count);
    count -= take;
    if (take) fixture::paid.push_back(entity);
    *out = {};
    out->left = n - take;
    return out;
}
PtrSize* __fastcall component(PtrSize* out, uintptr_t, uint32_t, uint32_t) { *out = {}; return out; }
bool KILN_CALL tick_thread() { return true; }
uintptr_t KILN_CALL singleton(uintptr_t, KilnStr name) {
    const std::string_view s(name.ptr, name.len);
    if (s == "PlayerBasesSystemServer") return reinterpret_cast<uintptr_t>(fixture::bases);
    if (s == "g38_items::RecipeRegistry") return reinterpret_cast<uintptr_t>(fixture::recipes);
    return 0;
}
KilnResult KILN_CALL session(KilnSessionInfo* info) { info->state = KILN_SESSION_DEDICATED; return KILN_OK; }
KilnResult KILN_CALL position(KilnEntity e, KilnVec3* out) { *out = {}; return e == 1 && fixture::in_base ? KILN_OK : KILN_ERR_NOT_FOUND; }

std::map<uintptr_t, int> raw_links;
std::vector<uintptr_t> foreign, managed;
uintptr_t fake_caller_ret = 0;
uint32_t fake_avail_game = 0, fake_fixed_game = 0;
uint32_t __fastcall fake_avail_orig(uint32_t, const void*, const void*) { return fake_avail_game; }
uint32_t __fastcall fake_fixed_orig(uint32_t, const void*) { return fake_fixed_game; }
// RecipeApply stand-in that invokes craft_pay_impl so we exercise the real hk_altar_apply -> craft_pay_impl chain!
struct ApplyCallSpec { void* costs = nullptr; uintptr_t ret = 0; int handled = -1; uint32_t code = 99; } g_apply_spec;
uint32_t __fastcall fake_recipe_apply_orig(void* tx, const void*, const void*, uint64_t, const void*, const uint32_t*, uint32_t owner, int32_t) {
    g_apply_spec.handled = craft_pay_impl(tx, g_apply_spec.costs, owner, 1, nullptr, g_apply_spec.ret, &g_apply_spec.code);
    return g_apply_spec.handled ? g_apply_spec.code : 4;
}
KilnResult KILN_CALL raw_hook(KilnOwner, uintptr_t target, const KilnHookOrder*, void*, void** next, KilnHandle* h) {
    ++raw_links[target];
    *next = target == g_avail_fn ? reinterpret_cast<void*>(&fake_avail_orig) : reinterpret_cast<void*>(&fake_recipe_apply_orig);
    *h = 300 + target;
    return KILN_OK;
}
uintptr_t KILN_CALL hook_caller(KilnHandle) { return fake_caller_ret; }
KilnResult KILN_CALL revoke(KilnHandle) { return KILN_OK; }
KilnResult KILN_CALL code_state(uintptr_t at, size_t n, uint32_t* state, uint64_t* generation) {
    *state = KILN_CODE_ORIGINAL; *generation = 0;
    for (uintptr_t m : managed) if (m >= at && m - at < n) *state = KILN_CODE_MANAGED;
    for (uintptr_t f : foreign) if (f >= at && f - at < n) *state = KILN_CODE_FOREIGN;
    return KILN_OK;
}
KilnHooksApi hooks = [] {
    KilnHooksApi t{};
    t.header = {sizeof t, KILN_HOOKS_VERSION};
    t.raw_detour = &raw_hook; t.caller = &hook_caller; t.revoke = &revoke; t.code_state = &code_state;
    return t;
}();

std::map<std::string, uint32_t> lowered;
KilnResult KILN_CALL report(KilnOwner, KilnStr feature, uint32_t, uint32_t reason, KilnStr) {
    lowered[std::string(feature.ptr, feature.len)] = reason;
    return KILN_OK;
}
KilnCapsApi caps = [] { KilnCapsApi t{}; t.header = {sizeof t, KILN_CAPS_VERSION}; t.report = &report; return t; }();
const void* KILN_CALL service(KilnStr name, uint32_t) {
    const std::string s(name.ptr, name.len);
    return s == KILN_HOOKS_SERVICE ? static_cast<const void*>(&hooks)
         : s == KILN_CAPS_SERVICE ? static_cast<const void*>(&caps)
         : s == KILN_GATE_FUNCTIONS_SERVICE ? static_cast<const void*>(gf_test_shim::api())
         : nullptr;
}
uint32_t side_now = KILN_SIDE_SERVER;
uint32_t KILN_CALL side() { return side_now; }
std::map<std::string, uintptr_t> symbols;
std::map<std::string, int64_t> constants;
bool feat_on = true;
KilnResult KILN_CALL get_symbol(KilnStr n, uintptr_t* out) {
    const auto it = symbols.find(std::string(n.ptr, n.len));
    if (it == symbols.end()) return KILN_ERR_NOT_FOUND;
    *out = it->second; return KILN_OK;
}
KilnResult KILN_CALL get_constant(KilnStr n, int64_t* out) {
    const auto it = constants.find(std::string(n.ptr, n.len));
    if (it == constants.end()) return KILN_ERR_NOT_FOUND;
    *out = it->second; return KILN_OK;
}
bool KILN_CALL get_feature(KilnStr n) { return std::string_view(n.ptr, n.len) == "crafting.altar_sources" && feat_on; }
KilnApi api = [] {
    KilnApi a{};
    a.size = sizeof a;
    a.on_tick_thread = &tick_thread; a.singleton = &singleton; a.session = &session;
    a.service = &service; a.side = &side;
    a.symbol = &get_symbol; a.constant = &get_constant; a.feature = &get_feature;
    return a;
}();

int fail = 0, pass = 0;
#define CHECK(c) do { if (c) ++pass; else { ++fail; std::printf("FAIL line %d: %s\n", __LINE__, #c); } } while (0)
}  // namespace

int main() {
    g_api = &api; g_owner = 10;
    gf_test_shim::reset();
    gf_test_shim::state().auto_resolve_fakes = false;
    auto fk_pay = gf::gems::payMaterial::set_fake([](void* o, void* t, uint32_t e, uint32_t it, uint32_t n) -> void* {
        return pay(static_cast<PayOut*>(o), t, e, it, n);
    });
    auto fk_stock = gf::stations::baseStockForPlayer::set_fake([](void* e, void* s, uint64_t a, uint64_t b, void* c, uint32_t d) {
        base_stock(static_cast<StockErr*>(e), static_cast<StockLists*>(s), a, b, c, d);
    });
    auto fk_base_at = gf::stations::baseAtPosition::set_fake([](void* h, void* b, const void* p) -> void* {
        return base_at(static_cast<BaseHit*>(h), b, static_cast<const float*>(p));
    });
    auto fk_comp = gf::world::getComponent::set_fake([](void* o, void* w, uint32_t h, uint32_t e) -> void* {
        return component(static_cast<PtrSize*>(o), reinterpret_cast<uintptr_t>(w), h, e);
    });
    auto fk_apply = gf::items::recipeApply::set_fake([](void* t, const void* r, const void* in, uint64_t f, const void* s, const void* p, uint32_t o, int32_t a) -> uint32_t {
        return fake_recipe_apply_orig(t, r, in, f, s, static_cast<const uint32_t*>(p), o, a);
    });
    auto fk_avail = gf::stations::clientUiAvailableCount::set_fake([](uint32_t it, const void* v, const void* m) -> uint32_t {
        return fake_avail_orig(it, v, m);
    });
    auto fk_fixed = gf::stations::clientUiFixedSlotsCount::set_fake([](uint32_t it, const void* v) -> uint32_t {
        return fake_fixed_orig(it, v);
    });
    // G.pay, G.base_stock, G.base_at, E.get_component and g_avail_fixed were set before the port: the faked functions
    // are resolved
    gf_test_shim::set_addr(gf::world::getComponent::kStableId, 0x1003);
    gf_test_shim::set_addr(gf::stations::baseAtPosition::kStableId, 0x1004);
    gf_test_shim::set_addr(gf::stations::baseStockForPlayer::kStableId, 0x1005);
    gf_test_shim::set_addr(gf::gems::payMaterial::kStableId, 0x1006);
    gf_test_shim::set_addr(gf::stations::clientUiFixedSlotsCount::kStableId, 0x1007);
    auto sync_altar_gf = [&] {
        auto get = [&](const char* k) -> uintptr_t { auto it = symbols.find(k); return it == symbols.end() ? 0 : it->second; };
        gf_test_shim::set_addr(gf::items::recipeApply::kStableId, get("items/RecipeApply"));
        gf_test_shim::set_addr(gf::rules::inventoryPay::kStableId, get("rules/InventoryPay"));
    };
    auto resolve_altar = [&] { sync_altar_gf(); altar_resolve(); };
    gf_test_shim::state().on_subscribe = [&](uint32_t func_id, uint32_t phase, const char*) -> KilnResult {
        if (phase == KILN_GF_PHASE_BEFORE) {
            KilnGameFuncInfo fi{}; fi.size = sizeof fi;
            if (gf_test_shim::api()->info(func_id, &fi) == KILN_OK && fi.address) ++raw_links[fi.address];
        }
        return KILN_OK;
    };
    KilnWorldApi world{}; world.position = &position; g_w = &world;
    G.craft_ok = G.registered_ok = G.read = true;
    H_FACTORY = 99;
    seed_station_layout(G);

    uint8_t infos[0xa0 * 2] = {}; wr(infos, 0, uint32_t{1}); infos[0x9d] = 2;
    uint8_t bases[0x400] = {}; wr(bases, 0x10, infos);
    g_srv_bases.store(bases); fixture::bases = bases;
    G.bases_count = 0; G.stride = 0x100;
    G.stock_items = 0x20; G.stock_items_count = 0x28; G.stock_water = 0x30; G.stock_water_count = 0x38;

    // Fake RecipeRegistry with 3 recipes: AltarUpgrade (ws_altar), FlameUpgrade (ws_flame), Bench (ws_bench)
    constexpr uint32_t WS_ALTAR = 0xb326e042, WS_FLAME = 0x6f7d5d2f, WS_BENCH = 0x12345678;
    constexpr uint32_t SHROUD_CORE = 0x1001, STONE = 0x1002, SPARK = 0x1003, BOSS_HEAD = 0x1004, WOOD = 0x1005;
    struct FakeRecipe {
        alignas(8) uint8_t hdr[0x40] = {};
        uint8_t in[2 * kInputStride] = {};
        FakeRecipe(uint32_t id, uint32_t ws, uint32_t item0, uint32_t item1) {
            wr(hdr, kRecipeId, id);
            wr(hdr, kRecipeWorkshop, ws);
            wr(hdr, kRecipeInputs, int32_t{0x40 - kRecipeInputs});
            wr(hdr, kRecipeInputs + 4, uint32_t{item1 ? 2u : 1u});
            wr(in, kInputItem, item0);
            if (item1) wr(in + kInputStride, kInputItem, item1);
        }
    };
    FakeRecipe r_altar(0xa001, WS_ALTAR, SHROUD_CORE, STONE);
    FakeRecipe r_flame(0xa002, WS_FLAME, SPARK, BOSS_HEAD);
    FakeRecipe r_bench(0xa003, WS_BENCH, WOOD, 0);
    uint64_t rmap_bits[1] = {0b111};
    const uint8_t* rmap_vals[4] = {r_altar.hdr, r_flame.hdr, r_bench.hdr, nullptr};
    uint8_t rreg[0x80] = {};
    g_rmap_cap = 0x00; g_rmap_bits = 0x08; g_rmap_values = 0x10; g_rmap_count = 0x18;
    wr(rreg, 0x00, uint64_t{4});
    wr(rreg, 0x08, rmap_bits);
    wr(rreg, 0x10, rmap_vals);
    wr(rreg, 0x18, uint64_t{3});
    fixture::recipes = rreg;
    g_srv_recipes.store(rreg);

    alignas(16) uint8_t code[0x200] = {};
    auto put_call = [&](size_t at, uintptr_t target) -> uintptr_t {
        code[at] = 0xE8;
        const auto rel = static_cast<int32_t>(target - (reinterpret_cast<uintptr_t>(code) + at + 5));
        std::memcpy(code + at + 1, &rel, 4);
        return reinterpret_cast<uintptr_t>(code + at + 5);
    };
    const uintptr_t ws_chk = reinterpret_cast<uintptr_t>(code + 0x10);
    const uintptr_t apply_fn = reinterpret_cast<uintptr_t>(code + 0x40);
    const uintptr_t inv_pay = reinterpret_cast<uintptr_t>(code + 0x100);
    const uintptr_t recipe_paid = put_call(0x80, inv_pay);
    G.recipe_paid = recipe_paid;

    symbols = {{"altar/WorkshopCheck", ws_chk}, {"items/RecipeApply", apply_fn}, {"rules/RecipePaid", recipe_paid}, {"rules/InventoryPay", inv_pay}};
    constants = {{"altar/recipe.workshop", kRecipeWorkshop}, {"altar/workshop.altar", WS_ALTAR}, {"altar/workshop.flame", WS_FLAME}};

    // ---- 1. Resolve ----
    resolve_altar();
    CHECK(g_altar_feat && g_altar.ws_altar == WS_ALTAR && g_altar.ws_flame == WS_FLAME && lowered.empty());

    // Wrong workshop offset lowers crafting.altar_sources
    constants["altar/recipe.workshop"] = 0x99;
    resolve_altar();
    CHECK(!g_altar_feat && lowered["crafting.altar_sources"] == KILN_CAP_REASON_SYMBOL_MISSING);
    constants["altar/recipe.workshop"] = kRecipeWorkshop; lowered.clear();
    resolve_altar();
    CHECK(g_altar_feat);

    // ---- 2. Registration + source_stock(KILN_CRAFT_SOURCE_STOCK_ALTAR) ----
    constexpr uint32_t PLAYER = 1, CHEST = 2001, LINK = 2002, CRAFT_ONLY = 2003;
    auto add = [&](uint32_t container, uint32_t flags) {
        KilnCraftSourceRequest r{sizeof r, PLAYER, container, 0, 0, 0, nullptr, flags, 0};
        uint64_t h = 0; return t_add_source(10, &r, &h) == KILN_OK ? h : 0;
    };
    fixture::inventory = {
        {PLAYER, {{SHROUD_CORE, 1}, {STONE, 10}, {WOOD, 0}}},
        {CHEST, {{SHROUD_CORE, 2}, {SPARK, 1}}},
        {LINK, {{SHROUD_CORE, 5}, {SPARK, 4}, {BOSS_HEAD, 1}, {WOOD, 50}}},
        {CRAFT_ONLY, {{SHROUD_CORE, 99}, {SPARK, 99}, {WOOD, 20}}},
    };
    { KilnCraftSourceRequest bad{sizeof bad, PLAYER, LINK, 0, 0, 0, nullptr, 64, 0}; uint64_t h = 0;
      CHECK(t_add_source(10, &bad, &h) == KILN_ERR_INVALID_ARGUMENT && !h); }
    const uint64_t craft_only = add(CRAFT_ONLY, 0);
    CHECK(craft_only && !g_registered.any_altar());

    // altar_server_pre installs hk_altar_apply even when only craft-only links exist, to enforce Altar opt-in isolation!
    altar_server_pre();
    CHECK(g_altar_hooked.load() && raw_links[apply_fn] == 1);

    // ---- 3. Opt-in isolation: craft-only link must NEVER pay AltarUpgrade or FlameUpgrade! ----
    uint8_t tx[0x100] = {}; wr(tx, 0x70, bases); tx[0xb1] = 2; fixture::expected_tx = tx;
    uint8_t line[24] = {}; wr(line, 0x10, SHROUD_CORE); wr(line, 0x14, uint32_t{5});
    struct { const uint8_t* ptr; uint64_t n; } costs{line, 1};
    fixture::in_base = true; fixture::stock_error = 0; fixture::stock_list = {CHEST};
    g_apply_spec = {&costs, recipe_paid, -1, 99};
    fixture::paid.clear();
    gf::items::recipeApply::invoke_for_test(tx, r_altar.hdr, &costs, 0, nullptr, nullptr, PLAYER, 1);
    CHECK(g_apply_spec.handled == 0 && fixture::paid.empty() && fixture::inventory[CRAFT_ONLY][SHROUD_CORE] == 99);

    // Regular crafting recipe (WS_BENCH) DOES pay from craft-only link!
    wr(line, 0x10, WOOD); wr(line, 0x14, uint32_t{5});
    g_apply_spec = {&costs, recipe_paid, -1, 99};
    fixture::paid.clear();
    gf::items::recipeApply::invoke_for_test(tx, r_bench.hdr, &costs, 0, nullptr, nullptr, PLAYER, 1);
    CHECK(g_apply_spec.handled == 1 && g_apply_spec.code == 0 && fixture::inventory[CRAFT_ONLY][WOOD] == 15);

    // ---- 4. Register Altar-opted link -> source_stock returns altar/flame recipe inputs ONLY (no WOOD) ----
    const uint64_t altar_link = add(LINK, KILN_CRAFT_SOURCE_ALTAR);
    CHECK(altar_link && g_registered.any_altar());
    altar_server_pre();
    CHECK(g_altar_ready.load());

    KilnStationStack rows[8] = {}; uint32_t n = 0;
    CHECK(t_source_stock(PLAYER, KILN_CRAFT_SOURCE_STOCK_ALTAR, rows, 8, &n) == KILN_OK && n == 4);
    CHECK(rows[0].item == SHROUD_CORE && rows[0].count == 5 &&
          rows[1].item == STONE && rows[1].count == 0 &&
          rows[2].item == SPARK && rows[2].count == 4 &&
          rows[3].item == BOSS_HEAD && rows[3].count == 1);
    CHECK(t_source_stock(PLAYER, uint32_t{KILN_CRAFT_SOURCE_STOCK_ALTAR} | KILN_CRAFT_SOURCE_STOCK_GEMS, rows, 8, &n) == KILN_ERR_INVALID_ARGUMENT);

    // ---- 5. AltarUpgrade pays bag (1) -> base chest (2) -> Altar link (2), logs CraftRecipe/RecipeApply/InventoryPay ----
    logs.clear();
    wr(line, 0x10, SHROUD_CORE); wr(line, 0x14, uint32_t{5});
    g_apply_spec = {&costs, recipe_paid, -1, 99};
    fixture::paid.clear();
    gf::items::recipeApply::invoke_for_test(tx, r_altar.hdr, &costs, 0, nullptr, nullptr, PLAYER, 1);
    CHECK(g_apply_spec.handled == 1 && g_apply_spec.code == 0);
    CHECK(fixture::paid == std::vector<uint32_t>({PLAYER, CHEST, LINK}));
    CHECK(fixture::inventory[PLAYER][SHROUD_CORE] == 0 && fixture::inventory[CHEST][SHROUD_CORE] == 0 &&
          fixture::inventory[LINK][SHROUD_CORE] == 3 && fixture::inventory[CRAFT_ONLY][SHROUD_CORE] == 99);
    bool has_path_log = false;
    for (const auto& l : logs)
        if (l.find("altar:") != std::string::npos && l.find("InventoryPay") != std::string::npos) has_path_log = true;
    CHECK(has_path_log);

    // ---- 6. FlameUpgrade pays from bag/base -> Altar link ----
    wr(line, 0x10, SPARK); wr(line, 0x14, uint32_t{3});
    g_apply_spec = {&costs, recipe_paid, -1, 99};
    fixture::paid.clear();
    gf::items::recipeApply::invoke_for_test(tx, r_flame.hdr, &costs, 0, nullptr, nullptr, PLAYER, 1);
    CHECK(g_apply_spec.handled == 1 && g_apply_spec.code == 0 && fixture::paid == std::vector<uint32_t>({CHEST, LINK}));
    CHECK(fixture::inventory[CHEST][SPARK] == 0 && fixture::inventory[LINK][SPARK] == 2);

    // ---- 7. Client set_altar_stock + AvailableListRet + preview isolation ----
    CHECK(t_set_altar_stock(2, nullptr, 0) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(t_set_altar_stock(1, nullptr, 1) == KILN_ERR_INVALID_ARGUMENT);
    { const KilnStationStack bad[] = {{0, 1}}; CHECK(t_set_altar_stock(1, bad, 1) == KILN_ERR_INVALID_ARGUMENT); }
    const KilnStationStack asnap[] = {{SHROUD_CORE, 8}, {STONE, 10}};
    CHECK(t_set_altar_stock(1, asnap, 2) == KILN_OK && g_altar_on.load());

    // AvailableListRet raises displayed count when g_altar_on is true
    g_avail_fn = reinterpret_cast<uintptr_t>(code + 0x140);
    g_avail_sites.list = 0x8001; g_avail_sites.row1 = 0x8002;
    auto sub_avail = gf::stations::clientUiAvailableCount::after(g_owner, &hk_avail, 0, 0, "test");
    auto call_avail = [&](uint32_t item) { return gf::stations::clientUiAvailableCount::invoke_for_test(item, nullptr, nullptr, fake_caller_ret).value; };
    fake_avail_game = 3; fake_fixed_game = 0; fake_caller_ret = 0x8001;
    CHECK(call_avail(SHROUD_CORE) == 8);
    CHECK(call_avail(WOOD) == 3);  // non-altar item untouched
    fake_caller_ret = 0x8002;
    CHECK(call_avail(SHROUD_CORE) == 3);  // station row untouched

    // Preview isolation: craft_preview_impl routes t_preview.altar strictly to g_altar_have, never g_craft_have!
    G.stack_layout = {0x10, 0x14, 24, true};
    t_preview = {};
    t_preview.tx = tx; t_preview.owner = PLAYER; t_preview.amount = 1; t_preview.pay_ret = recipe_paid;
    t_preview.saw_take = true; t_preview.route = kPreviewPayRoute;
    t_preview.costs.n = 1; t_preview.costs.item[0] = SHROUD_CORE; t_preview.costs.count[0] = 5;
    t_preview.altar = true;
    wr(line, 0x10, SHROUD_CORE); wr(line, 0x14, uint32_t{5});
    // Set preview code check hook targets to valid code_state addresses
    g_preview_apply = apply_fn; g_preview_take = apply_fn; g_preview_remove = apply_fn;
    g_preview_fetch = apply_fn; g_preview_rollback = apply_fn; g_preview_ret = apply_fn + 8;
    g_preview_pay = inv_pay; g_preview_stock = inv_pay; g_preview_alt = inv_pay; g_preview_alt_table = inv_pay;
    CHECK(craft_preview_impl(tx, &costs, PLAYER, 1, nullptr, recipe_paid, 4) == 0);  // covered by g_altar_have (8 >= 5)
    // Regular craft preview must NOT use g_altar_have while g_craft_on is false
    t_preview.altar = false;
    CHECK(craft_preview_impl(tx, &costs, PLAYER, 1, nullptr, recipe_paid, 4) == 4);
    // And with g_craft_on true and g_altar_on false, altar preview must NOT use g_craft_have!
    CHECK(t_set_altar_stock(0, nullptr, 0) == KILN_OK && !g_altar_on.load());
    { std::lock_guard lk(g_craft_mu); g_craft_have[SHROUD_CORE] = 50; g_craft_on.store(true); }
    t_preview.altar = true;
    CHECK(craft_preview_impl(tx, &costs, PLAYER, 1, nullptr, recipe_paid, 4) == 4);
    t_preview.altar = false;
    CHECK(craft_preview_impl(tx, &costs, PLAYER, 1, nullptr, recipe_paid, 4) == 0);
    { std::lock_guard lk(g_craft_mu); g_craft_have.clear(); g_craft_on.store(false); }

    // ---- 8. Active g_altar_on takes precedence over stale g_craft_on in hk_avail AND avail_option_impl ----
    CHECK(t_set_altar_stock(1, asnap, 2) == KILN_OK && g_altar_on.load());
    {
        std::lock_guard lk(g_craft_mu);
        g_craft_have[SHROUD_CORE] = 50;
        g_craft_have[WOOD] = 40;
        g_craft_on.store(true);
    }
    fake_avail_game = 3; fake_fixed_game = 0; fake_caller_ret = 0x8001;
    CHECK(call_avail(SHROUD_CORE) == 8);
    CHECK(call_avail(WOOD) == 3);
    fake_caller_ret = 0x8002;
    CHECK(call_avail(SHROUD_CORE) == 3);

    g_avail_option_slot = 0x10;
    g_avail_option_flag = 4;
    uint8_t opt_frame[0x40] = {}, opt_menu[0x20] = {};
    opt_menu[4] = 1;
    wr(opt_frame, 0x10, opt_menu);
    uint32_t opt_item = SHROUD_CORE;
    KilnRegisters opt_r{};
    opt_r.rbp = reinterpret_cast<uintptr_t>(opt_frame);
    opt_r.rsi = reinterpret_cast<uintptr_t>(&opt_item);
    opt_r.rdi = 3;
    { auto ev = gf::stations::clientCraftingMenuOption::tap_availableOptionRet::ModifyEvent::from_regs_(&opt_r, 0); avail_option_impl(ev); ev.flush_(&opt_r); }
    CHECK(opt_r.rdi == 8);
    opt_item = WOOD; opt_r.rdi = 3;
    { auto ev = gf::stations::clientCraftingMenuOption::tap_availableOptionRet::ModifyEvent::from_regs_(&opt_r, 0); avail_option_impl(ev); ev.flush_(&opt_r); }
    CHECK(opt_r.rdi == 3);
    { std::lock_guard lk(g_craft_mu); g_craft_have.clear(); g_craft_on.store(false); }

    // ---- 9. altar_server_pre coexists with KILN_CODE_MANAGED (hk_preview_apply) and stands down on KILN_CODE_FOREIGN ----
    g_altar_ready.store(false); g_altar_hooked.store(false); g_altar_off.store(false);
    managed = {apply_fn};
    foreign.clear();
    altar_server_pre();
    CHECK(!g_altar_off.load() && g_altar_hooked.load() && g_altar_ready.load());
    managed.clear();

    g_altar_ready.store(false); g_altar_hooked.store(false); g_altar_off.store(false); lowered.clear();
    foreign = {recipe_paid - 5};
    altar_server_pre();
    CHECK(g_altar_off.load() && !g_altar_ready.load() && !g_altar_hooked.load() &&
          lowered["crafting.altar_sources"] == KILN_CAP_REASON_FAULTED);
    foreign.clear();

    // ---- 10. World teardown clears client altar stock ----
    CHECK(t_set_altar_stock(1, asnap, 2) == KILN_OK && g_altar_on.load());
    stations_world_closed();
    CHECK(!g_altar_on.load());

    std::printf("altar_sources_test: %d passed, %d failed\n", pass, fail);
    return fail ? 1 : 0;
}
