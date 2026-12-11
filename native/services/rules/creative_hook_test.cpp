// SPDX-License-Identifier: MIT
// Execute the production hook bodies with fake trampolines and the real synchronized rule snapshots.
#define KILN_RULES_HOST_TEST
#include "rules.cpp"
#include "creative.cpp"
#include "fake_gf.h"

#include <cstdlib>
#include <string>
#include <thread>

// flight.cpp is not part of this test (flight_math_test.cpp checks its decisions)
namespace kiln_rules_flight {
void counters(uint64_t* a, uint64_t* b, uint64_t* c, uint64_t* d) { *a = *b = *c = *d = 0; }
}  // namespace kiln_rules_flight
namespace kiln_rules_flight_pose {
void counters(uint64_t* a, uint64_t* b, uint64_t* c, uint64_t* d) { *a = 7; *b = 7; *c = 5; *d = 0; }
}  // namespace kiln_rules_flight_pose

namespace {
kiln_rules_test::GfHost g_gf;
kiln::gate::functions::ScopedFake g_fake_alt, g_fake_remove, g_fake_fog;
int failures = 0, payments = 0, removals = 0, fog_calls = 0;
float last_fog_range = 0.0f, max_fog_range = 0.0f;
void check(bool ok, const char* message) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", message);
    failures += !ok;
}
uint32_t pay(void*, void*, uint32_t, uint32_t, void*) { ++payments; return 9; }
void* remove_items(void* out_raw, void*, uint32_t, uint32_t, uint64_t, uint32_t) {
    auto* out = static_cast<kiln_rules_creative::Result12*>(out_raw);
    ++removals; out->error = 1; out->value = 1; return out;
}
KilnResult fog_fault(void*, const void*, float range) {
    ++fog_calls;
    last_fog_range = range;
    max_fog_range = std::max(max_fog_range, range);
    if (range > 120) return KILN_GF_ERR_FAULTED;
    return KILN_OK;
}
// A widened discover that fails without a fault (the function went unavailable between the check and the call).
KilnResult fog_unavailable(void*, const void*, float range) {
    ++fog_calls;
    last_fog_range = range;
    max_fog_range = std::max(max_fog_range, range);
    if (range > 120) return KILN_ERR_UNAVAILABLE;
    return KILN_OK;
}
void fog_record(void*, const void*, float range) {
    ++fog_calls;
    last_fog_range = range;
    max_fog_range = std::max(max_fog_range, range);
}

// kiln.flame and a game API with no symbols, for the Creative Mode check
bool flame_on = false;
int flame_asks = 0;
bool KILN_CALL flame_running(KilnStr id) { ++flame_asks; return flame_on && std::string(id.ptr, id.len) == "creative"; }
const KilnFlameApi flame_table = {{sizeof(KilnFlameApi), KILN_FLAME_VERSION}, nullptr, nullptr, &flame_running, nullptr};
// kiln-flame 1.1.0's symbols(): what <game>\mods\creative holds for this game build
uint32_t flame_symbols_state = KILN_FLAME_SYMBOLS_FOUND;
uint32_t KILN_CALL flame_symbols(KilnStr id, KilnStr* file) {
    static const char sigs[] = "S:\\Enshrouded\\mods\\creative\\sigs\\6AEB144C-2A3F000.json";
    if (file) *file = KilnStr{sigs, sizeof sigs - 1};
    return std::string(id.ptr, id.len) == "creative" ? flame_symbols_state : KILN_FLAME_SYMBOLS_UNKNOWN;
}
KilnFlameApi flame_table_symbols = {{sizeof(KilnFlameApi), KILN_FLAME_VERSION}, nullptr, nullptr, &flame_running, nullptr, &flame_symbols};
// an older kiln-flame: the four functions of 1.0.0 only, its header.size says so
const KilnFlameApi flame_table_old = {{offsetof(KilnFlameApi, symbols), KILN_FLAME_VERSION}, nullptr, nullptr, &flame_running, nullptr, nullptr};
const KilnFlameApi* flame_published_table = &flame_table;
bool flame_published = true;
const void* KILN_CALL api_service(KilnStr name, uint32_t) {
    const std::string_view s(name.ptr, name.len);
    if (s == KILN_GATE_FUNCTIONS_SERVICE) return g_gf.table();
    return flame_published && s == KILN_FLAME_SERVICE ? flame_published_table : nullptr;
}
uint32_t KILN_CALL api_side() { return KILN_SIDE_CLIENT; }
// the features and symbols this build "has" (empty: none)
std::string features_on, symbols_on;
bool listed(const std::string& list, KilnStr name) { return list.find("," + std::string(name.ptr, name.len) + ",") != std::string::npos; }
bool KILN_CALL api_feature(KilnStr name) { return listed(features_on, name); }
KilnResult KILN_CALL api_symbol(KilnStr name, uintptr_t* out) {
    if (!listed(symbols_on, name)) return KILN_ERR_NOT_FOUND;
    *out = 0x140b2ddd0;  // never called: a hook on it is only recorded
    return KILN_OK;
}
// kiln-items.dll and its dry-run bridge (kiln_stations_craft_preview), when `items_loaded`
bool items_loaded = false;
void* module_export(const wchar_t* module, const char* name) {
    static int bridge = 0;
    return items_loaded && std::wstring(module) == L"kiln-items.dll" && std::string(name) == "kiln_stations_craft_preview" ? &bridge : nullptr;
}
KilnResult KILN_CALL api_constant(KilnStr, int64_t*) { return KILN_ERR_NOT_FOUND; }
}

int main() {
    namespace c = kiln_rules_creative;
    namespace gf = kiln::gate::functions;
    bool use_test_symbols = true;
    g_gf.side = KILN_SIDE_CLIENT;
    g_gf.custom_resolve = [&](std::string_view name, uintptr_t* out) {
        if (use_test_symbols) {
            if (name == "rules/RecipePayAlt") { *out = 0x3000; return true; }
            if (name == "items/InventoryRemoveItems") { *out = 0x3100; return true; }
            if (name == "rules/client.FogDiscover") { *out = 0x3200; return true; }
            if (name == "rules/InventoryPay") { *out = 0x3300; return true; }
        }
        return api_symbol(KilnStr{name.data(), name.size()}, out) == KILN_OK;
    };
    g_gf.rebuild();
    g_fake_alt = gf::rules::recipePayAlt::set_fake(&pay);
    g_fake_remove = gf::items::inventoryRemoveItems::set_fake(&remove_items);
    g_fake_fog = gf::rules::fogDiscover::set_fake(&fog_record);
    auto bind_test_hooks = [&] {
        c::g_subs.alt = gf::rules::recipePayAlt::before(0, &c::hk_alt_before, 0, 0, "rules/RecipePayAlt");
        c::g_subs.remove = gf::items::inventoryRemoveItems::before(0, &c::hk_remove_before, 0, 0, "items/InventoryRemoveItems");
        c::g_subs.fog_after = gf::rules::fogDiscover::after(0, &c::hk_fog_after, 0, 0, "rules/client.FogDiscover");
        c::g_subs.fog_before = gf::rules::fogDiscover::before(0, &c::hk_fog_before, 0, 0, "rules/client.FogDiscover");
    };
    bind_test_hooks();
    auto call_alt = [](void* tx, void* costs, uint32_t owner, uint32_t mult, void* extra, uintptr_t caller) {
        return gf::rules::recipePayAlt::invoke_for_test(tx, costs, owner, mult, extra, caller).value;
    };
    auto call_remove = [](c::Result12* out, void* tx, uint32_t owner, uint32_t item, uint64_t a5, uint32_t count, uintptr_t caller) {
        return static_cast<c::Result12*>(
            gf::items::inventoryRemoveItems::invoke_for_test(out, tx, owner, item, a5, count, caller).value);
    };
    auto call_fog_hook = [](void* fow, const float* pos, float range) {
        gf::rules::fogDiscover::invoke_for_test(fow, pos, range);
    };

    auto rules = kDefault;
    rules.flags = KILN_RULES_FREE_CRAFTING | KILN_RULES_KEEP_CONSUMABLES;
    store(g_players[3], &rules);
    alignas(16) uint8_t tx[256]{};
    c::g_tx_operator = 224;
    auto& actor = *reinterpret_cast<uint32_t*>(tx + 224);
    actor = 3;
    uint8_t before[sizeof tx];
    std::memcpy(before, tx, sizeof tx);
    c::g_recipe_ret = 100;
    check(c::pay_free(100, tx, 3), "only the recipe payment by its authorized inventory owner is free");
    check(!storage_payment_free(400, 400, 3, 3), "free crafting alone never makes a storage upgrade free");
    check(!c::pay_free(101, tx, 3) && !c::pay_free(100, tx, 4) && !c::pay_free(100, tx, 2000),
          "trades, upgrades, building, other players and station inventories cannot borrow a waiver");
    actor = 4;
    check(!c::pay_free(100, tx, 4), "a second player's craft still pays");
    actor = 2000;
    check(!c::pay_free(100, tx, 2000), "an autonomous station still pays");
    actor = 3;
    check(call_alt(tx, nullptr, 3, 10, nullptr, 107) == 0, "flagged recipe payer accepts its exact recipe call");
    check(call_alt(tx, nullptr, 3, 1, nullptr, 108) == 9, "flagged recipe payer refuses unrelated return addresses");
    c::g_recipe_ret = 0;
    check(call_alt(tx, nullptr, 3, 1, nullptr, 7) == 9 && !c::pay_free(100, tx, 3),
          "a missing recipe call disables both waivers");
    check(payments == 2, "both refused alternate payments ran the original payer exactly once");
    check(std::memcmp(before, tx, sizeof tx) == 0, "waivers never queue removals or outputs, including multi-craft payments");
    c::g_recipe_ret = 100;
    check(!c::pay_free(100, nullptr, 3), "a missing transaction does not get a free payment");
    store(g_players[3], nullptr);
    check(!c::pay_free(100, tx, 3), "revoking free crafting takes effect on the next repeated craft");
    store(g_players[3], &rules);

    c::g_ammo_ret = 200;
    c::g_cost_ret = 300;
    c::g_buff_ret = 250;  // food and potions: ApplyBuffEvent's consume
    c::Result12 out{};
    for (auto ret : {uintptr_t{200}, uintptr_t{300}, uintptr_t{250}}) {
        out = {1, {}, 1, 1};
        check(call_remove(&out, tx, 3, 7, uint64_t{8}, 1, ret) == &out && out.error == 0 && out.zero == 0 && out.value == 0,
              "each consume site returns success with no removal for the rule's player");
    }
    check(call_remove(&out, tx, 3, 7, uint64_t{8}, 1, 201)->error == 1, "other inventory-removal callers still remove items");
    check(call_remove(&out, tx, 3, 7, uint64_t{8}, 1, 251)->error == 1, "buff application outside the exact consume call cannot borrow a waiver");
    check(call_remove(&out, tx, 4, 7, uint64_t{8}, 1, 250)->error == 1, "food consumed by another player is still removed");
    check(call_remove(&out, tx, 4, 7, uint64_t{8}, 1, 200)->error == 1, "consumption by another player still removes items");
    check(call_remove(&out, tx, 3, 7, uint64_t{8}, 2, 200)->error == 1, "consume waiver requires the pinned one-item removal");
    store(g_players[3], nullptr);
    check(call_remove(&out, tx, 3, 7, uint64_t{8}, 1, 200)->error == 1, "revoking kept consumables takes effect immediately");
    check(removals == 6, "unrelated removals ran the game's path exactly once each");
    check(std::memcmp(before, tx, sizeof tx) == 0, "kept consumables queue neither removals nor duplicate replacement items");

    // The craft buttons (AlphaNovaLight, 0.2.0-dev.31.31: Craft needed the materials with free crafting on): kiln-items'
    // crafting-menu dry run asks kiln_rules_free_crafting_preview whether the local player crafts free.
    store(g_local, nullptr);
    store(g_players[3], &rules);  // the server world's player 3 (a hosting game's own player, or a guest) crafts free
    check(!kiln_rules_free_crafting_preview(0) && !kiln_rules_free_crafting_preview(1),
          "a server player's free-crafting rule never makes the local crafting menu's dry run free");
    store(g_players[3], nullptr);
    store(g_local, &rules);
    {
        // ... and the other way round: the local player's rule (a guest's game told by its server, or edited) never makes
        // a real craft free. The server world's payment reads only the server's rules for the transaction's operator.
        const int paid = payments;
        check(!c::pay_free(100, tx, 3) && call_alt(tx, nullptr, 3, 1, nullptr, 107) == 9 && payments == paid + 1,
              "a local FREE_CRAFTING without the server's rule leaves both real recipe payments to the game");
    }
    {
        const auto counted = c::S.craft_ui.load();
        check(kiln_rules_free_crafting_preview(0) == 1 && c::S.craft_ui == counted,
              "the local player's FREE_CRAFTING makes the menu's dry run free; asking counts nothing");
        check(kiln_rules_free_crafting_preview(1) == 1 && c::S.craft_ui == counted + 1,
              "an answered dry run is counted once (creative status craft_ui)");
        KilnRulesCreative cs{};
        cs.size = sizeof cs;
        check(c::creative_status(&cs) == KILN_OK && cs.craft_ui == counted + 1, "the creative status reports the answered dry runs");
    }
    {
        auto keep_only = kDefault;
        keep_only.flags = KILN_RULES_KEEP_CONSUMABLES;
        store(g_local, &keep_only);
        const auto counted = c::S.craft_ui.load();
        check(!kiln_rules_free_crafting_preview(1) && c::S.craft_ui == counted,
              "other local rules (kept consumables alone) leave the dry run the game's, and count nothing");
    }
    store(g_local, nullptr);
    check(!kiln_rules_free_crafting_preview(0), "revoking the local rule gives the dry run back to the game at once");

    c::g_map_mode = KILN_RULES_MAP_RADIUS;
    c::g_map_radius = 200;
    last_fog_range = max_fog_range = 0.0f;
    const auto map_before = c::S.map.load();
    const auto fog_before_radius = fog_calls;
    {
        int peer_before_radius = 0, peer_after_radius = 0;
        float peer_seen_range = 0.0f;
        auto peer_after_sub = gf::rules::fogDiscover::after(
            0, [&](const gf::rules::fogDiscover::AfterEvent&) { ++peer_after_radius; }, -1000, 0, "map.fog/FogDiscover");
        auto peer_before_sub = gf::rules::fogDiscover::before(
            0,
            [&](gf::rules::fogDiscover::BeforeEvent& ev) {
                ++peer_before_radius;
                peer_seen_range = ev.range;
            },
            -1000, 0, "map.fog/FogDiscover");
        call_fog_hook(nullptr, nullptr, 120);
        check(max_fog_range == 400.0f && c::S.map.load() == map_before + 1, "radius mode widens the fog discovery range");
        check(fog_calls == fog_before_radius + 1 && last_fog_range == 400.0f && peer_before_radius == 1 &&
                  peer_after_radius == 1 && peer_seen_range == 400.0f,
              "successful widened discover cancels the game's original narrow call so discover and downstream peers run once");
    }
    {
        // Review gf-d finding 4 (preserved with cancel): a wider discover that faults is counted and does NOT cancel,
        // so the game's call with its original narrow range still runs as fallback.
        g_fake_fog = gf::rules::fogDiscover::set_fake(&fog_fault);
        const auto faults_radius = c::S.faults.load();
        const auto calls_radius = fog_calls;
        last_fog_range = max_fog_range = 0.0f;
        call_fog_hook(nullptr, nullptr, 120);
        check(c::S.faults == faults_radius + 1 && fog_calls == calls_radius + 2 && max_fog_range == 400.0f &&
                  last_fog_range == 120.0f,
              "a widened discovery fault does not cancel and falls back to the game's original range");
        // Cancel only on success: any other failure (here KILN_ERR_UNAVAILABLE, no fault) is counted the same way and
        // leaves the game's own call to run with its range untouched.
        g_fake_fog = gf::rules::fogDiscover::set_fake(&fog_unavailable);
        const auto faults_unavail = c::S.faults.load();
        const auto calls_unavail = fog_calls;
        last_fog_range = max_fog_range = 0.0f;
        call_fog_hook(nullptr, nullptr, 120);
        check(c::S.faults == faults_unavail + 1 && fog_calls == calls_unavail + 2 && max_fog_range == 400.0f &&
                  last_fog_range == 120.0f,
              "a widened discovery that fails without a fault does not cancel either: the game's range still runs");
        g_fake_fog = gf::rules::fogDiscover::set_fake(&fog_record);
        // At or under the game's range nothing is added: one call, the game's.
        c::g_map_radius = 50;
        const auto calls_small = fog_calls;
        call_fog_hook(nullptr, nullptr, 120);
        check(fog_calls == calls_small + 1 && last_fog_range == 120.0f, "a radius inside the game's adds no discover");
        c::g_map_radius = 200;
    }
    c::g_sweep_fow = c::g_done_fow = tx;
    c::reset_map();
    check(c::g_map_mode == KILN_RULES_MAP_DEFAULT && !c::g_sweep_fow && !c::g_done_fow,
          "world lifecycle clears the map mode and sweep identity even if the next world reuses the address");
    c::g_map_mode = KILN_RULES_MAP_WHOLE;
    float map[2] = {10240, 10240};
    bool bounded = true;
    for (int frame = 0; frame < 120; ++frame) {
        const auto was = fog_calls;
        call_fog_hook(map, nullptr, 120);
        bounded &= fog_calls - was <= 1 + creative_math::kSweepPerFrame;
    }
    check(bounded && c::g_done_fow == map, "the whole map completes with at most four added discover calls per frame");
    const auto was = fog_calls;
    call_fog_hook(map, nullptr, 120);
    check(fog_calls == was + 1, "a completed sweep adds no more discovery work");
    c::reset_map();
    c::g_map_mode = KILN_RULES_MAP_WHOLE;
    {
        // Cross-service re-entrancy guard: creative.cpp's sweep must call fogDiscover unhooked (entry continuation),
        // never re-entering peer fogDiscover subscribers (such as kiln.map at priority -1000).
        constexpr uintptr_t kFogEntry = 0x3200;
        constexpr uintptr_t kFogCont = 0x3201;
        g_fake_fog.reset();
        int peer_before = 0, peer_after = 0, cont_calls = 0;
        float last_cont_range = 0.0f;
        g_gf.custom_entry_continuation = [&](KilnHandle) -> uintptr_t { return kFogCont; };
        g_gf.custom_call_with_frame = [&](uintptr_t target, KilnCallFrame* f, uint32_t) -> bool {
            if (target == kFogEntry) {
                return g_gf.table()->invoke_hook_for_test(gf::rules::fogDiscover::kStableId, f, 0) == KILN_OK;
            }
            if (target == kFogCont) {
                float r = 0.0f;
                std::memcpy(&r, f->xmm[2], sizeof r);
                ++cont_calls;
                last_cont_range = r;
                return true;
            }
            return false;
        };
        auto peer_after_sub = gf::rules::fogDiscover::after(
            0, [&](const gf::rules::fogDiscover::AfterEvent&) { ++peer_after; }, -1000, 0, "map.fog/FogDiscover");
        auto peer_before_sub = gf::rules::fogDiscover::before(
            0,
            [&](gf::rules::fogDiscover::BeforeEvent& ev) {
                ++peer_before;
                ev.range *= 2.0f;
            },
            -1000, 0, "map.fog/FogDiscover");
        call_fog_hook(map, nullptr, 120);
        check(peer_before == 1 && peer_after == 1 && cont_calls == creative_math::kSweepPerFrame &&
                  last_cont_range == 2.0f * creative_math::kSweepRadius,
              "whole-map sweep calls fogDiscover unhooked and never re-enters peer subscribers");
        peer_before_sub.reset();
        peer_after_sub.reset();
        g_gf.custom_entry_continuation = nullptr;
        g_gf.custom_call_with_frame = nullptr;
        g_fake_fog = gf::rules::fogDiscover::set_fake(&fog_record);
        c::reset_map();
        c::g_map_mode = KILN_RULES_MAP_WHOLE;
    }
    {
        // The fog_of_war system is an ECS program: the game calls FogDiscover from a job worker, and the sweep's own
        // discover runs in that call's after-callback, on the same thread. A client-main-only declaration made it
        // fail there (KILN_ERR_WRONG_THREAD), and the whole-map reveal stopped at its first step as a "fault".
        g_gf.custom_on_thread = [](uint32_t kind) {
            return kind != KILN_GF_THREAD_CLIENT_MAIN && kind != KILN_GF_THREAD_SERVER_TICK;
        };
        const auto was_fog = fog_calls;
        const auto faults_worker = c::S.faults.load();
        call_fog_hook(map, nullptr, 120);
        check(fog_calls == was_fog + 1 + creative_math::kSweepPerFrame && c::S.faults == faults_worker &&
                  c::g_done_fow != map,
              "the whole-map sweep's discover runs on the fog_of_war system's worker thread");
        g_gf.custom_on_thread = nullptr;
        c::reset_map();
        c::g_map_mode = KILN_RULES_MAP_WHOLE;
    }
    g_fake_fog = gf::rules::fogDiscover::set_fake(&fog_fault);
    const auto faults_sweep = c::S.faults.load();
    call_fog_hook(map, nullptr, 120);
    check(c::S.faults == faults_sweep + 1 && c::g_done_fow == map, "a faulting sweep call disables the sweep and counts");
    g_fake_fog = gf::rules::fogDiscover::set_fake(&fog_record);
    c::reset_map();
    c::g_map_mode = KILN_RULES_MAP_WHOLE;
    map[0] = 0;
    const auto faults = c::S.faults.load();
    call_fog_hook(map, nullptr, 120);
    check(c::S.faults == faults + 1 && c::g_done_fow == map, "an unknown map layout disables the sweep for that object");
    c::g_hooks = KILN_RULES_HOOK_CRAFT | KILN_RULES_HOOK_CONSUME;
    c::pay_hook_failed();
    check(c::g_hooks == KILN_RULES_HOOK_CONSUME && !c::g_subs.alt && !c::pay_free(100, tx, 3),
          "failure to install the shared payer disables both recipe waivers while leaving consumption available");

    g_fake_alt.reset();
    g_fake_remove.reset();
    g_fake_fog.reset();
    c::g_subs.alt.reset();
    c::g_subs.remove.reset();
    c::g_subs.fog_before.reset();
    c::g_subs.fog_after.reset();
    use_test_symbols = false;
    g_gf.rebuild();
    KilnApi api{};
    api.size = sizeof api;
    api.service = &api_service;
    api.side = &api_side;
    api.feature = &api_feature;
    api.symbol = &api_symbol;
    api.constant = &api_constant;
    std::string off;
    flame_published = false;
    check(c::install(&api, 0, off) == 0 && off.find("Creative Mode") == std::string::npos && !c::flame_creative(),
          "without kiln-flame the creative hooks install as before (here: no symbols)");
    flame_published = true;
    off.clear();
    check(c::install(&api, 0, off) == 0 && off.find("Creative Mode") == std::string::npos, "kiln-flame without Creative Mode changes nothing");
    {
        // Craft buttons on a client: the menus' own dry run (kiln-items, feature stations.craft_ui), never a hook on the
        // status cache. Before: rules/client.CraftableAmount was hooked and its status raised to the amount asked.
        test_module_export = &module_export;
        features_on = ",rules.craft_ui,stations.craft_ui,";
        symbols_on = ",rules/client.CraftableAmount,";
        items_loaded = true;
        const int attempts = g_gf.attempts.load();
        off.clear();
        check(c::install(&api, 0, off) == KILN_RULES_HOOK_CRAFT_UI && off.find("craft buttons") == std::string::npos,
              "with kiln-items' dry run the craft buttons are on");
        check(g_gf.attempts.load() == attempts, "nothing is hooked for the craft buttons (the menu's status cache is left alone)");
        items_loaded = false;
        off.clear();
        check(c::install(&api, 0, off) == 0 && off.find("craft buttons (stations.craft_ui)") != std::string::npos &&
                  g_gf.attempts.load() == attempts,
              "without kiln-items' bridge the craft buttons are off and say why; the status cache is still not hooked");
        items_loaded = true;
        features_on = ",rules.craft_ui,";
        off.clear();
        check(c::install(&api, 0, off) == 0 && off.find("craft buttons (stations.craft_ui)") != std::string::npos,
              "rules.craft_ui alone (the status cache's symbol) no longer turns the craft buttons on");
        features_on.clear();
        symbols_on.clear();
        items_loaded = false;
        test_module_export = nullptr;
    }
    flame_on = true;
    off.clear();
    const int asks = flame_asks;
    check(c::install(&api, 0, off) == 0 && off.find("Creative Mode") == std::string::npos && flame_asks == asks + 1,
          "since 0.2.0-dev.32.37 Creative Mode running is asked and logged, but nothing stands aside for it (the player picks overlaps)");
    flame_on = false;
    check(c::flame_creative() && flame_asks == asks + 1, "once seen running, Creative Mode stays seen (its hooks stay too)");
    {
        // Creative Mode that cannot work: kiln-flame started it, but the folder it reads (<game>\mods\creative) has no
        // symbol file for this build and no recipes, so it switched its game features off (the player's start of
        // 2026-11-11: run from the Library, "No recipes at ...\mods\creative\symbols: game features stay disabled").
        // Kiln's creative hooks must not stay off for it; a mod that may still resolve the build keeps them off.
        c::g_flame = false;
        flame_on = true;
        flame_published_table = &flame_table_symbols;
        flame_symbols_state = KILN_FLAME_SYMBOLS_NONE;
        off.clear();
        check(!c::flame_creative() && c::install(&api, 0, off) == 0 && off.find("Creative Mode runs") == std::string::npos,
              "a Creative Mode without symbols for this build leaves Kiln's creative hooks on");
        flame_symbols_state = KILN_FLAME_SYMBOLS_RECIPES;
        check(c::flame_creative(), "a Creative Mode that may resolve this build from its recipes counts as running; the hooks stay on");
        c::g_flame = false;
        flame_symbols_state = KILN_FLAME_SYMBOLS_FOUND;
        check(c::flame_creative(), "a Creative Mode with its symbol file for this build counts as running");
        c::g_flame = false;
        flame_published_table = &flame_table_old;
        check(c::flame_creative(), "an older kiln-flame (no symbols()) is still asked whether Creative Mode runs");
        flame_published_table = &flame_table;
        flame_on = false;
        c::g_flame = true;  // as the checks above left it: Creative Mode seen running
    }
    g_fake_alt.reset();
    g_fake_remove.reset();
    g_fake_fog.reset();
    c::g_subs.alt.reset();
    c::g_subs.remove.reset();
    c::g_subs.fog_before.reset();
    c::g_subs.fog_after.reset();
    use_test_symbols = true;
    g_gf.rebuild();
    g_fake_alt = gf::rules::recipePayAlt::set_fake(&pay);
    g_fake_remove = gf::items::inventoryRemoveItems::set_fake(&remove_items);
    g_fake_fog = gf::rules::fogDiscover::set_fake(&fog_record);
    bind_test_hooks();
    store(g_players[3], &rules);
    c::g_recipe_ret = 100;
    // Since 0.2.0-dev.32.37 a late Creative Mode turns nothing off: Kiln's hooks keep acting for the players whose Kiln
    // rules carry the effect (the player picks the overlaps with /creative effect <name> off).
    check(c::pay_free(100, tx, 3), "late Creative Mode leaves the installed recipe waiver to the player's rules");
    const int old_removals = removals;
    out = {1, {}, 1, 1};
    check(call_remove(&out, tx, 3, 7, uint64_t{8}, 1, 250) == &out && out.error == 0 && removals == old_removals,
          "late Creative Mode leaves the installed food hooks to the player's rules");
    store(g_local, &rules);
    check(kiln_rules_free_crafting_preview(1) == 1, "late Creative Mode leaves the crafting menu's dry run to the local rules");
    const int old_fog = fog_calls;
    call_fog_hook(map, nullptr, 120);
    check(fog_calls == old_fog + 1, "with no map reveal in the rules the installed fog hook passes through");
    {
        // Lazy fogDiscover subscription: the default map leaves both fog subscriptions off, radius arms before only,
        // whole arms after only, and default/reset_map disarms both.
        c::g_flame = false;
        flame_on = false;
        flame_published = false;
        features_on = ",rules.map_reveal,";
        c::g_map_mode = KILN_RULES_MAP_DEFAULT;
        off.clear();
        const uint32_t h = c::install(&api, 0, off);
        check((h & KILN_RULES_HOOK_MAP) != 0 && !c::g_subs.fog_before && !c::g_subs.fog_after,
              "map_reveal installs lazily with neither fog subscription armed while default");
        check(c::map_reveal(KILN_RULES_MAP_RADIUS, 200.0f) == KILN_OK && c::g_subs.fog_before && !c::g_subs.fog_after,
              "MAP_RADIUS arms only fog_before");
        check(c::map_reveal(KILN_RULES_MAP_WHOLE, 0.0f) == KILN_OK && !c::g_subs.fog_before && c::g_subs.fog_after,
              "MAP_WHOLE arms only fog_after");
        check(c::map_reveal(KILN_RULES_MAP_DEFAULT, 0.0f) == KILN_OK && !c::g_subs.fog_before && !c::g_subs.fog_after,
              "MAP_DEFAULT disarms both fog subscriptions");
        check(c::map_reveal(KILN_RULES_MAP_RADIUS, 200.0f) == KILN_OK && c::g_subs.fog_before,
              "re-arming MAP_RADIUS subscribes fog_before again");
        c::reset_map();
        check(!c::g_subs.fog_before && !c::g_subs.fog_after, "reset_map disarms managed fog subscriptions");

        // Failed sync_fog_subs rolls back to DEFAULT only when no concurrent map_reveal changed g_map_mode.
        c::g_subs.alt.reset();
        c::g_subs.remove.reset();
        g_fake_alt.reset();
        g_fake_remove.reset();
        g_fake_fog.reset();
        g_gf.rebuild();
        off.clear();
        check((c::install(&api, 0, off) & KILN_RULES_HOOK_MAP) != 0,
              "fresh core installs lazy map_reveal before failing subscribe test");
        g_gf.fail_all = true;
        check(c::map_reveal(KILN_RULES_MAP_RADIUS, 200.0f) == KILN_ERR_UNAVAILABLE &&
                  c::g_map_mode.load() == KILN_RULES_MAP_DEFAULT && !c::g_subs.fog_before && !c::g_subs.fog_after,
              "failed map_reveal subscription rolls mode back to DEFAULT when uncontested");
        static bool simulated_race = false;
        simulated_race = false;
        api.log = [](KilnOwner, int32_t, KilnStr text) {
            if (!simulated_race && text.ptr &&
                std::string_view(text.ptr, text.len).find("discover call (before) failed") != std::string_view::npos) {
                simulated_race = true;
                kiln_rules_creative::g_map_mode.store(KILN_RULES_MAP_WHOLE, std::memory_order_release);
            }
        };
        g_api = &api;
        check(c::map_reveal(KILN_RULES_MAP_RADIUS, 200.0f) == KILN_ERR_UNAVAILABLE && simulated_race &&
                  c::g_map_mode.load() == KILN_RULES_MAP_WHOLE,
              "failed map_reveal rollback does not clobber a concurrent map_reveal mode change");
        g_api = nullptr;
        api.log = nullptr;
        g_gf.fail_all = false;
        c::reset_map();

        features_on.clear();
        c::g_fog_managed = false;
    }
    struct { uint64_t prefix; uint64_t canary; } short_status{8, 0x12345678};
    check(c::creative_status(reinterpret_cast<KilnRulesCreative*>(&short_status)) == KILN_OK && short_status.canary == 0x12345678,
          "the new creative status fields never overrun an older caller's prefix");
    static_assert(sizeof(KilnRulesCreative) == 96 && offsetof(KilnRulesCreative, flight_takeoffs) == 56 &&
                  offsetof(KilnRulesCreative, flight_poses) == 80 && offsetof(KilnRulesCreative, flight_ranged) == 88);
    {
        KilnRulesCreative full{};
        full.size = sizeof full;
        check(c::creative_status(&full) == KILN_OK && full.size == 96 && full.flight_poses == 7 && full.flight_ranged == 5,
              "the creative status carries character flight's pose and ranged weapon counters (size 96)");
        struct { uint8_t prefix[80]; uint64_t canary[2]; } older{};
        *reinterpret_cast<uint32_t*>(older.prefix) = 80;
        older.canary[0] = older.canary[1] = 0x1122334455667788ull;
        check(c::creative_status(reinterpret_cast<KilnRulesCreative*>(&older)) == KILN_OK && older.canary[0] == 0x1122334455667788ull &&
              older.canary[1] == 0x1122334455667788ull, "an 80-byte caller (before 0.2.0-dev.32.37) gets no pose counters written past it");
    }
    std::printf("creative hooks: %d failure(s)\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
