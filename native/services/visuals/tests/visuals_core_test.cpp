// SPDX-License-Identifier: MIT
#include "visuals_core.h"

#include <atomic>
#include <cassert>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <unordered_map>
#include <vector>

namespace {

int g_failures = 0;

#define CHECK(expr)                                                                                 \
    do {                                                                                            \
        if (!(expr)) {                                                                              \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #expr);                    \
            ++g_failures;                                                                           \
        }                                                                                           \
    } while (0)

#define CHECK_EQ(a, b)                                                                              \
    do {                                                                                            \
        const auto va_ = (a);                                                                       \
        const auto vb_ = (b);                                                                       \
        if (va_ != vb_) {                                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s != %s\n", __FILE__, __LINE__, #a, #b);             \
            ++g_failures;                                                                           \
        }                                                                                           \
    } while (0)

// Fake game ItemInfo + Iter + ResolveParams structs (using offsetof, no magic hex).
struct FakeGuid {
    uint64_t lo = 0;
    uint64_t hi = 0;
};

struct FakeItemInfo {
    uint8_t  pad0[32]{};
    uint32_t item_id = 0;
    uint8_t  equip_slot = 0;
    uint32_t blend_shape_mask = 0;
    uint32_t hide_mask = 0;
    FakeGuid placed_entity{};
};

struct FakeResolveParams {
    const void* ctx = nullptr;
    const void* registry = nullptr;
};

struct FakeSpawnIter {
    const void* ctx = nullptr;
    const void* registry = nullptr;
};

struct FakeWorld {
    std::unordered_map<uint32_t, const FakeItemInfo*> items;
    std::unordered_map<const void*, uint32_t>         ctx_entities;
    kvis::GameVisualSlot                              base_slots[24]{};
    uint32_t                                          base_hide_mask = 0;
    uint32_t                                          base_blend_mask = 0;
    int                                               orig_calls = 0;
    bool                                              fail_mem = false;
};

bool host_copy_in(uintptr_t addr, void* dst, size_t n, void* user) {
    const auto* w = static_cast<const FakeWorld*>(user);
    if (!addr || (w && w->fail_mem)) return false;
    std::memcpy(dst, reinterpret_cast<const void*>(addr), n);
    return true;
}

bool host_copy_out(uintptr_t addr, const void* src, size_t n, void* user) {
    const auto* w = static_cast<const FakeWorld*>(user);
    if (!addr || (w && w->fail_mem)) return false;
    std::memcpy(reinterpret_cast<void*>(addr), src, n);
    return true;
}

bool host_current_entity_id(const void* ctx, uint32_t* out_id, void* user) {
    if (!ctx || !out_id) return false;
    const auto* w = static_cast<const FakeWorld*>(user);
    auto it = w->ctx_entities.find(ctx);
    *out_id = (it != w->ctx_entities.end()) ? it->second : 0u;
    return *out_id != 0;
}

bool host_item_registry_find(uint32_t item_id, const void* registry, const void** out_info, void* user) {
    if (!registry || !out_info || !item_id) return false;
    const auto* w = static_cast<const FakeWorld*>(user);
    auto it = w->items.find(item_id);
    *out_info = (it != w->items.end()) ? it->second : nullptr;
    return true;
}

kvis::VisualLayout make_test_layout() {
    kvis::VisualLayout l{};
    l.equipment_valid = true;
    l.glider_valid = true;
    l.item_registry_param_off = static_cast<uint32_t>(offsetof(FakeResolveParams, registry));
    l.spawn_item_registry_off = static_cast<uint32_t>(offsetof(FakeSpawnIter, registry));
    l.slot_count = 24;
    l.visual_slot_indices[KILN_VISUAL_HEAD] = 15;
    l.visual_slot_indices[KILN_VISUAL_UPPER_BODY] = 16;
    l.visual_slot_indices[KILN_VISUAL_ARMS] = 17;
    l.visual_slot_indices[KILN_VISUAL_LOWER_BODY] = 18;
    l.visual_slot_indices[KILN_VISUAL_FEET] = 19;
    l.visual_slot_indices[KILN_VISUAL_SHIELD] = 22;
    l.visual_slot_indices[KILN_VISUAL_MAIN_HAND] = 23;
    l.item_equip_slot_off = static_cast<uint32_t>(offsetof(FakeItemInfo, equip_slot));
    l.item_hide_mask_off = static_cast<uint32_t>(offsetof(FakeItemInfo, hide_mask));
    l.item_blend_shape_mask_off = static_cast<uint32_t>(offsetof(FakeItemInfo, blend_shape_mask));
    l.item_placed_entity_off = static_cast<uint32_t>(offsetof(FakeItemInfo, placed_entity));
    l.glider_equip_slot = 35;
    return l;
}

void fake_orig_resolve(void* out_slots_ptr, uint32_t* in_out_hide_mask, uint32_t* opt_out_blend_mask,
                       const void* /*params*/, void* user) {
    auto* w = static_cast<FakeWorld*>(user);
    ++w->orig_calls;
    auto* span = static_cast<kvis::GameVisualSpan*>(out_slots_ptr);
    std::memcpy(span->data, w->base_slots, sizeof(w->base_slots));
    const kvis::VisualLayout l = make_test_layout();
    for (uint32_t i = 0; i < l.slot_count; ++i) {
        const auto* info = static_cast<const FakeItemInfo*>(span->data[i].item_info);
        if (info) {
            *in_out_hide_mask |= info->hide_mask;
            if (opt_out_blend_mask) *opt_out_blend_mask |= info->blend_shape_mask;
        }
    }
}

KilnVisualOverride make_ov(uint32_t entity, uint32_t slot, uint32_t mode, uint32_t item_id = 0,
                           uint32_t dye_id = 0, uint32_t flags = 0, int32_t prio = 0) {
    KilnVisualOverride ov{};
    ov.size = sizeof(KilnVisualOverride);
    ov.entity_id = entity;
    ov.slot = slot;
    ov.mode = mode;
    ov.item_id = item_id;
    ov.dye_item_id = dye_id;
    ov.flags = flags;
    ov.priority = prio;
    return ov;
}

void test_validation_and_composition() {
    kvis::Store store;
    const KilnOwner mod_a = 10;
    const KilnOwner mod_b = 20;
    const uint32_t player = 777;

    // Invalid argument checks
    CHECK_EQ(store.set(0, nullptr), KILN_ERR_INVALID_ARGUMENT);
    const KilnVisualOverride valid = make_ov(player, KILN_VISUAL_HEAD, KILN_VISUAL_ITEM, 1001);
    CHECK_EQ(store.set(0, &valid), KILN_ERR_INVALID_ARGUMENT);
    CHECK_EQ(store.set(mod_a, nullptr), KILN_ERR_INVALID_ARGUMENT);

    auto bad_size = valid;
    bad_size.size = 16;
    CHECK_EQ(store.set(mod_a, &bad_size), KILN_ERR_INVALID_ARGUMENT);

    auto bad_slot = valid;
    bad_slot.slot = KILN_VISUAL_SLOT_COUNT;
    CHECK_EQ(store.set(mod_a, &bad_slot), KILN_ERR_INVALID_ARGUMENT);

    auto bad_mode = valid;
    bad_mode.mode = 99;
    CHECK_EQ(store.set(mod_a, &bad_mode), KILN_ERR_INVALID_ARGUMENT);

    auto bad_item = valid;
    bad_item.item_id = 0;
    CHECK_EQ(store.set(mod_a, &bad_item), KILN_ERR_INVALID_ARGUMENT);

    auto bad_flags = valid;
    bad_flags.flags = 1u << 12;
    CHECK_EQ(store.set(mod_a, &bad_flags), KILN_ERR_INVALID_ARGUMENT);

    auto bad_entity = valid;
    bad_entity.entity_id = 0;
    CHECK_EQ(store.set(mod_a, &bad_entity), KILN_ERR_INVALID_ARGUMENT);

    // Status before hooks/overrides
    KilnVisualsStatus st{};
    st.size = sizeof(st);
    store.set_hook_status(true, false, "equipment ready");
    CHECK_EQ(store.status(&st), KILN_OK);
    CHECK_EQ(st.equipment_hook_installed, 1u);
    CHECK_EQ(st.glider_hook_installed, 0u);
    CHECK_EQ(st.active_entities, 0u);
    CHECK_EQ(st.active_entries, 0u);

    // Priority composition and deterministic owner tiebreak
    const auto a_low = make_ov(player, KILN_VISUAL_HEAD, KILN_VISUAL_ITEM, 101, 0, 0, 5);
    const auto b_same_prio = make_ov(player, KILN_VISUAL_HEAD, KILN_VISUAL_ITEM, 202, 0, 0, 5);
    const auto a_higher = make_ov(player, KILN_VISUAL_HEAD, KILN_VISUAL_ITEM, 103, 0, 0, 10);
    CHECK_EQ(store.set(mod_a, &a_low), KILN_OK);
    CHECK_EQ(store.set(mod_b, &b_same_prio), KILN_OK);

    KilnVisualOverride eff{};
    eff.size = sizeof(eff);
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_HEAD, &eff), KILN_OK);
    CHECK_EQ(eff.item_id, 202u); // mod_b (20) beats mod_a (10) on equal priority

    CHECK_EQ(store.set(mod_a, &a_higher), KILN_OK);
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_HEAD, &eff), KILN_OK);
    CHECK_EQ(eff.item_id, 103u); // priority 10 beats priority 5

    // LOCAL_PREVIEW beats higher-priority synced override without overwriting mod_a's normal entry
    const auto a_preview = make_ov(player, KILN_VISUAL_HEAD, KILN_VISUAL_ITEM, 999, 0,
                                   KILN_VISUAL_FLAG_LOCAL_PREVIEW, -100);
    CHECK_EQ(store.set(mod_a, &a_preview), KILN_OK);
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_HEAD, &eff), KILN_OK);
    CHECK_EQ(eff.item_id, 999u);
    CHECK((eff.flags & KILN_VISUAL_FLAG_LOCAL_PREVIEW) != 0);

    // Clearing LOCAL_PREVIEW restores mod_a's priority-10 normal entry
    CHECK_EQ(store.clear_slot(mod_a, player, KILN_VISUAL_HEAD, KILN_VISUAL_FLAG_LOCAL_PREVIEW), KILN_OK);
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_HEAD, &eff), KILN_OK);
    CHECK_EQ(eff.item_id, 103u);

    // Batch set (atomic validation failure should apply nothing)
    KilnVisualOverride bad_batch[2] = {
        make_ov(player, KILN_VISUAL_ARMS, KILN_VISUAL_ITEM, 301),
        make_ov(player, KILN_VISUAL_FEET, 42, 302),
    };
    CHECK_EQ(store.set_batch(mod_b, bad_batch, 2), KILN_ERR_INVALID_ARGUMENT);
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_ARMS, &eff), KILN_ERR_NOT_FOUND);

    KilnVisualOverride good_batch[2] = {
        make_ov(player, KILN_VISUAL_ARMS, KILN_VISUAL_ITEM, 301),
        make_ov(player, KILN_VISUAL_FEET, KILN_VISUAL_HIDE, 0),
    };
    CHECK_EQ(store.set_batch(mod_b, good_batch, 2), KILN_OK);
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_ARMS, &eff), KILN_OK);
    CHECK_EQ(eff.item_id, 301u);

    // clear_slot with NONE mode via set()
    const auto clear_arms = make_ov(player, KILN_VISUAL_ARMS, KILN_VISUAL_NONE);
    CHECK_EQ(store.set(mod_b, &clear_arms), KILN_OK);
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_ARMS, &eff), KILN_ERR_NOT_FOUND);

    // clear_owner cleans all entries of mod_b
    CHECK_EQ(store.clear_owner(mod_b), KILN_OK);
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_FEET, &eff), KILN_ERR_NOT_FOUND);
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_HEAD, &eff), KILN_OK);
    CHECK_EQ(eff.item_id, 103u);

    // clear_entity cleans remaining entries for mod_a on that layer
    CHECK_EQ(store.clear_entity(mod_a, player, 0), KILN_OK);
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_HEAD, &eff), KILN_ERR_NOT_FOUND);
    CHECK_EQ(store.active_count(), 0u);

    // Owner revocation wipes overrides and rejects future calls
    CHECK_EQ(store.set(mod_a, &a_higher), KILN_OK);
    CHECK_EQ(store.active_count(), 1u);
    store.retire_owner(mod_a);
    CHECK_EQ(store.active_count(), 0u);
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_HEAD, &eff), KILN_ERR_NOT_FOUND);
    CHECK_EQ(store.set(mod_a, &a_higher), KILN_ERR_REVOKED);
    CHECK_EQ(store.set_batch(mod_a, good_batch, 2), KILN_ERR_REVOKED);
    CHECK_EQ(store.clear_slot(mod_a, player, KILN_VISUAL_HEAD, 0), KILN_ERR_REVOKED);
    CHECK_EQ(store.clear_entity(mod_a, player, 0), KILN_ERR_REVOKED);
    CHECK_EQ(store.clear_owner(mod_a), KILN_ERR_REVOKED);

    // get_effective validation, larger-size preservation, clear_entity layer isolation, PRESERVE_ANIM_SETS round-trip
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_HEAD, nullptr), KILN_ERR_INVALID_ARGUMENT);
    KilnVisualOverride small_out{};
    small_out.size = 16;
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_HEAD, &small_out), KILN_ERR_INVALID_ARGUMENT);
    CHECK_EQ(store.get_effective(0, KILN_VISUAL_HEAD, &eff), KILN_ERR_INVALID_ARGUMENT);
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_SLOT_COUNT, &eff), KILN_ERR_INVALID_ARGUMENT);

    CHECK_EQ(store.clear_slot(0, player, KILN_VISUAL_HEAD, 0), KILN_ERR_INVALID_ARGUMENT);
    CHECK_EQ(store.clear_slot(mod_b, 0, KILN_VISUAL_HEAD, 0), KILN_ERR_INVALID_ARGUMENT);
    CHECK_EQ(store.clear_slot(mod_b, player, KILN_VISUAL_SLOT_COUNT, 0), KILN_ERR_INVALID_ARGUMENT);
    CHECK_EQ(store.clear_slot(mod_b, player, KILN_VISUAL_HEAD, 1u << 12), KILN_ERR_INVALID_ARGUMENT);
    CHECK_EQ(store.clear_entity(0, player, 0), KILN_ERR_INVALID_ARGUMENT);
    CHECK_EQ(store.clear_entity(mod_b, 0, 0), KILN_ERR_INVALID_ARGUMENT);
    CHECK_EQ(store.clear_entity(mod_b, player, 1u << 12), KILN_ERR_INVALID_ARGUMENT);
    CHECK_EQ(store.clear_owner(0), KILN_ERR_INVALID_ARGUMENT);

    const auto main_anim = make_ov(player, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, 555, 0,
                                   KILN_VISUAL_FLAG_PRESERVE_ANIM_SETS, 3);
    const auto main_prev = make_ov(player, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, 666, 0,
                                   KILN_VISUAL_FLAG_LOCAL_PREVIEW, 1);
    CHECK_EQ(store.set(mod_b, &main_anim), KILN_OK);
    CHECK_EQ(store.set(mod_b, &main_prev), KILN_OK);
    KilnVisualOverride big_out{};
    big_out.size = 64;
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_MAIN_HAND, &big_out), KILN_OK);
    CHECK_EQ(big_out.size, 64u);
    CHECK_EQ(big_out.item_id, 666u);
    CHECK_EQ(store.clear_entity(mod_b, player, 0), KILN_OK); // only normal layer cleared; preview stays
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_MAIN_HAND, &big_out), KILN_OK);
    CHECK_EQ(big_out.item_id, 666u);
    CHECK_EQ(store.clear_entity(mod_b, player, KILN_VISUAL_FLAG_LOCAL_PREVIEW), KILN_OK);
    CHECK_EQ(store.get_effective(player, KILN_VISUAL_MAIN_HAND, &big_out), KILN_ERR_NOT_FOUND);
    CHECK_EQ(big_out.size, 64u);
}

void test_equipment_visuals_simulation() {
    const kvis::VisualLayout layout = make_test_layout();
    kvis::Store store;
    FakeWorld world;
    kvis::VisualMemOps mem{host_copy_in, host_copy_out, host_current_entity_id, host_item_registry_find, &world};

    // Fake item infos
    FakeItemInfo helm_worn{}, helm_xmog{}, chest_worn{}, chest_xmog{}, cloak{}, shield_worn{}, shield_xmog{}, sword_worn{}, sword_xmog{};
    FakeItemInfo dye_red{}, dye_blue{};

    helm_worn.item_id = 10; helm_worn.hide_mask = 0x00000002u; helm_worn.blend_shape_mask = 0x0001u;
    helm_xmog.item_id = 11; helm_xmog.hide_mask = 0x00000004u; helm_xmog.blend_shape_mask = 0x0002u;
    chest_worn.item_id = 20; chest_worn.hide_mask = 0x00000040u; chest_worn.blend_shape_mask = 0x0010u;
    chest_xmog.item_id = 21; chest_xmog.hide_mask = 0x00000080u; chest_xmog.blend_shape_mask = 0x0020u;
    cloak.item_id = 30; cloak.hide_mask = 0x00000100u; cloak.blend_shape_mask = 0x0040u; // non-overridden slot 6 (ring/cloak etc)
    shield_worn.item_id = 40; shield_worn.hide_mask = 0x00001000u;
    shield_xmog.item_id = 41; shield_xmog.hide_mask = 0x00002000u;
    sword_worn.item_id = 50; sword_worn.hide_mask = 0x00004000u;
    sword_xmog.item_id = 51; sword_xmog.hide_mask = 0x00008000u;
    dye_red.item_id = 900;
    dye_blue.item_id = 901;

    for (const FakeItemInfo* p : {&helm_worn, &helm_xmog, &chest_worn, &chest_xmog, &cloak,
                                  &shield_worn, &shield_xmog, &sword_worn, &sword_xmog, &dye_red, &dye_blue}) {
        world.items[p->item_id] = p;
    }

    int dummy_ctx = 1, dummy_reg = 2;
    const uint32_t entity = 42;
    world.ctx_entities[&dummy_ctx] = entity;

    world.base_slots[15].item_id = helm_worn.item_id;
    world.base_slots[15].item_info = &helm_worn;
    world.base_slots[15].dye_palette_item_id = dye_red.item_id;
    world.base_slots[15].dye_item_info = &dye_red;

    world.base_slots[16].item_id = chest_worn.item_id;
    world.base_slots[16].item_info = &chest_worn;
    world.base_slots[16].dye_palette_item_id = dye_red.item_id;
    world.base_slots[16].dye_item_info = &dye_red;

    world.base_slots[6].item_id = cloak.item_id;
    world.base_slots[6].item_info = &cloak;

    world.base_slots[22].item_id = shield_worn.item_id;
    world.base_slots[22].item_info = &shield_worn;

    world.base_slots[23].item_id = sword_worn.item_id;
    world.base_slots[23].item_info = &sword_worn;

    FakeResolveParams params{&dummy_ctx, &dummy_reg};
    kvis::GameVisualSlot out_buf[24]{};
    kvis::GameVisualSpan span{out_buf, 24};

    // 1. Fast path when 0 active overrides
    uint32_t hide_mask = 0x00000001u; // pre-existing caller bit preserved
    uint32_t blend_mask = 0x00000008u;
    store.apply_equipment_visuals(layout, mem, &span, &hide_mask, &blend_mask, &params, fake_orig_resolve, &world);
    CHECK_EQ(world.orig_calls, 1);
    CHECK_EQ(out_buf[15].item_info, &helm_worn);
    CHECK_EQ(hide_mask, 0x00000001u | 0x2u | 0x40u | 0x100u | 0x1000u | 0x4000u);
    CHECK_EQ(blend_mask, 0x00000008u | 0x1u | 0x10u | 0x40u);

    // 2. Armor swap (preserve dye), Armor hide (restores body parts by removing worn hideMask/blendMask),
    //    APPLY_WHEN_EMPTY on empty slot (Feet 19), Shield hide (bit 22 set, itemInfo preserved),
    //    MainHand hide (bit 23 set, itemInfo preserved)
    const KilnOwner owner = 5;
    auto set_ov = [&](KilnVisualOverride ov) { return store.set(owner, &ov); };
    CHECK_EQ(set_ov(make_ov(entity, KILN_VISUAL_HEAD, KILN_VISUAL_ITEM, helm_xmog.item_id)), KILN_OK);
    CHECK_EQ(set_ov(make_ov(entity, KILN_VISUAL_UPPER_BODY, KILN_VISUAL_HIDE)), KILN_OK);
    CHECK_EQ(set_ov(make_ov(entity, KILN_VISUAL_ARMS, KILN_VISUAL_ITEM, chest_xmog.item_id)), KILN_OK); // slot 17 empty, no APPLY_WHEN_EMPTY -> skipped
    CHECK_EQ(set_ov(make_ov(entity, KILN_VISUAL_FEET, KILN_VISUAL_ITEM, chest_xmog.item_id, dye_blue.item_id,
                            KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY | KILN_VISUAL_FLAG_OVERRIDE_DYE)), KILN_OK);
    CHECK_EQ(set_ov(make_ov(entity, KILN_VISUAL_SHIELD, KILN_VISUAL_HIDE)), KILN_OK);
    CHECK_EQ(set_ov(make_ov(entity, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_HIDE)), KILN_OK);

    hide_mask = 0x00000001u;
    blend_mask = 0x00000008u;
    store.apply_equipment_visuals(layout, mem, &span, &hide_mask, &blend_mask, &params, fake_orig_resolve, &world);

    // Head: swapped + worn dye preserved
    CHECK_EQ(out_buf[15].item_id, helm_xmog.item_id);
    CHECK_EQ(out_buf[15].item_info, &helm_xmog);
    CHECK_EQ(out_buf[15].dye_palette_item_id, dye_red.item_id);
    CHECK_EQ(out_buf[15].dye_item_info, &dye_red);

    // Upper body: hidden -> zeroed completely, worn chest hideMask/blendMask gone
    CHECK_EQ(out_buf[16].item_id, 0u);
    CHECK_EQ(out_buf[16].item_info, nullptr);
    CHECK_EQ(out_buf[16].dye_palette_item_id, 0u);

    // Arms (17): empty and APPLY_WHEN_EMPTY not set -> still empty
    CHECK_EQ(out_buf[17].item_info, nullptr);

    // Feet (19): empty + APPLY_WHEN_EMPTY + OVERRIDE_DYE -> populated
    CHECK_EQ(out_buf[19].item_id, chest_xmog.item_id);
    CHECK_EQ(out_buf[19].item_info, &chest_xmog);
    CHECK_EQ(out_buf[19].dye_palette_item_id, dye_blue.item_id);
    CHECK_EQ(out_buf[19].dye_item_info, &dye_blue);

    // Shield (22) & MainHand (23): itemInfo PRESERVED, bits 22 & 23 SET
    CHECK_EQ(out_buf[22].item_info, &shield_worn);
    CHECK_EQ(out_buf[23].item_info, &sword_worn);

    const uint32_t expected_hide =
        0x00000001u |
        helm_xmog.hide_mask |   // 0x4 (worn helm's 0x2 stripped)
        cloak.hide_mask |       // 0x100
        chest_xmog.hide_mask |  // 0x80 (from Feet slot 19 override; worn chest's 0x40 stripped)
        shield_worn.hide_mask | // preserved itemInfo
        sword_worn.hide_mask |  // preserved itemInfo
        (1u << 22) | (1u << 23);
    CHECK_EQ(hide_mask, expected_hide);

    const uint32_t expected_blend =
        0x00000008u |
        helm_xmog.blend_shape_mask |
        cloak.blend_shape_mask |
        chest_xmog.blend_shape_mask;
    CHECK_EQ(blend_mask, expected_blend);

    // 3. CLEAR_DYE + Shield swap + MainHand swap
    CHECK_EQ(set_ov(make_ov(entity, KILN_VISUAL_HEAD, KILN_VISUAL_ITEM, helm_xmog.item_id, 0,
                            KILN_VISUAL_FLAG_CLEAR_DYE)), KILN_OK);
    CHECK_EQ(set_ov(make_ov(entity, KILN_VISUAL_SHIELD, KILN_VISUAL_ITEM, shield_xmog.item_id)), KILN_OK);
    CHECK_EQ(set_ov(make_ov(entity, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_xmog.item_id)), KILN_OK);

    hide_mask = 0;
    blend_mask = 0;
    store.apply_equipment_visuals(layout, mem, &span, &hide_mask, &blend_mask, &params, fake_orig_resolve, &world);
    CHECK_EQ(out_buf[15].dye_palette_item_id, 0u);
    CHECK_EQ(out_buf[15].dye_item_info, nullptr);
    CHECK_EQ(out_buf[22].item_info, &shield_xmog);
    CHECK_EQ(out_buf[23].item_info, &sword_xmog);
    CHECK((hide_mask & ((1u << 22) | (1u << 23))) == 0);

    // 4. Null opt_out_blend_mask path (used by equipment_visuals caller)
    hide_mask = 0x00000001u;
    store.apply_equipment_visuals(layout, mem, &span, &hide_mask, nullptr, &params, fake_orig_resolve, &world);
    CHECK_EQ(out_buf[15].item_info, &helm_xmog);
    CHECK_EQ(out_buf[22].item_info, &shield_xmog);
    CHECK_EQ(hide_mask,
             0x00000001u | helm_xmog.hide_mask | cloak.hide_mask | chest_xmog.hide_mask |
                 shield_xmog.hide_mask | sword_xmog.hide_mask);

    // 5. Simulated SEH memory fault still invokes orig_resolve and leaves worn slots intact
    hide_mask = 0x00000001u;
    blend_mask = 0x00000008u;
    world.fail_mem = true;
    store.apply_equipment_visuals(layout, mem, &span, &hide_mask, &blend_mask, &params, fake_orig_resolve, &world);
    world.fail_mem = false;
    CHECK_EQ(out_buf[15].item_info, &helm_worn);
    CHECK_EQ(out_buf[16].item_info, &chest_worn);
    CHECK_EQ(hide_mask, 0x00000001u | helm_worn.hide_mask | chest_worn.hide_mask | cloak.hide_mask |
                            shield_worn.hide_mask | sword_worn.hide_mask);

    // 6. Missing override item_id leaves worn item intact; missing OVERRIDE_DYE item_id clears dye safely
    CHECK_EQ(set_ov(make_ov(entity, KILN_VISUAL_HEAD, KILN_VISUAL_ITEM, 999998u)), KILN_OK);
    CHECK_EQ(set_ov(make_ov(entity, KILN_VISUAL_SHIELD, KILN_VISUAL_ITEM, shield_xmog.item_id, 999999u,
                            KILN_VISUAL_FLAG_OVERRIDE_DYE)), KILN_OK);
    hide_mask = 0;
    blend_mask = 0;
    store.apply_equipment_visuals(layout, mem, &span, &hide_mask, &blend_mask, &params, fake_orig_resolve, &world);
    CHECK_EQ(out_buf[15].item_info, &helm_worn);
    CHECK_EQ(out_buf[22].item_info, &shield_xmog);
    CHECK_EQ(out_buf[22].dye_palette_item_id, 0u);
    CHECK_EQ(out_buf[22].dye_item_info, nullptr);
}

void test_glider_spawn_simulation() {
    const kvis::VisualLayout layout = make_test_layout();
    kvis::Store store;
    FakeWorld world;
    kvis::VisualMemOps mem{host_copy_in, host_copy_out, host_current_entity_id, host_item_registry_find, &world};

    FakeItemInfo worn_glider{}, xmog_glider{}, broken_glider{}, non_glider{};
    worn_glider.item_id = 500;
    worn_glider.equip_slot = 35;
    worn_glider.placed_entity = {0x1111, 0x2222};

    xmog_glider.item_id = 501;
    xmog_glider.equip_slot = 35;
    xmog_glider.placed_entity = {0xAAAA, 0xBBBB};

    broken_glider.item_id = 502;
    broken_glider.equip_slot = 35;
    broken_glider.placed_entity = {0, 0};

    non_glider.item_id = 600;
    non_glider.equip_slot = 1; // MeleeWeapon
    non_glider.placed_entity = {0x3333, 0x4444};

    for (const FakeItemInfo* p : {&worn_glider, &xmog_glider, &broken_glider, &non_glider}) {
        world.items[p->item_id] = p;
    }

    int dummy_ctx = 1, dummy_reg = 2;
    const uint32_t entity = 88;
    world.ctx_entities[&dummy_ctx] = entity;
    FakeSpawnIter iter{&dummy_ctx, &dummy_reg};

    const KilnOwner owner = 9;
    auto set_g = [&](uint32_t item_id) {
        const auto ov = make_ov(entity, KILN_VISUAL_GLIDER, KILN_VISUAL_ITEM, item_id);
        return store.set(owner, &ov);
    };
    CHECK_EQ(set_g(xmog_glider.item_id), KILN_OK);

    // 1. Valid glider swaps ItemInfo* cleanly
    uintptr_t rax = reinterpret_cast<uintptr_t>(&worn_glider);
    store.apply_glider_spawn(layout, mem, reinterpret_cast<uintptr_t>(&iter), &rax);
    CHECK_EQ(rax, reinterpret_cast<uintptr_t>(&xmog_glider));

    // 2. Non-glider item untouched even when glider override is active
    rax = reinterpret_cast<uintptr_t>(&non_glider);
    store.apply_glider_spawn(layout, mem, reinterpret_cast<uintptr_t>(&iter), &rax);
    CHECK_EQ(rax, reinterpret_cast<uintptr_t>(&non_glider));

    // 3. Glider override with zero placedEntity falls back safely
    CHECK_EQ(set_g(broken_glider.item_id), KILN_OK);
    rax = reinterpret_cast<uintptr_t>(&worn_glider);
    store.apply_glider_spawn(layout, mem, reinterpret_cast<uintptr_t>(&iter), &rax);
    CHECK_EQ(rax, reinterpret_cast<uintptr_t>(&worn_glider));

    // 4. Missing override itemId falls back safely
    CHECK_EQ(set_g(999999u), KILN_OK);
    rax = reinterpret_cast<uintptr_t>(&worn_glider);
    store.apply_glider_spawn(layout, mem, reinterpret_cast<uintptr_t>(&iter), &rax);
    CHECK_EQ(rax, reinterpret_cast<uintptr_t>(&worn_glider));
}

void test_concurrent_rcu_reads_and_writes() {
    const kvis::VisualLayout layout = make_test_layout();
    kvis::Store store;
    FakeWorld world;
    kvis::VisualMemOps mem{host_copy_in, host_copy_out, host_current_entity_id, host_item_registry_find, &world};

    FakeItemInfo g1{}, g2{}, g_base{}, h_base{}, h1{}, h2{};
    g_base.item_id = 700; g_base.equip_slot = 35; g_base.placed_entity = {1, 1};
    g1.item_id = 701;     g1.equip_slot = 35;     g1.placed_entity = {2, 2};
    g2.item_id = 702;     g2.equip_slot = 35;     g2.placed_entity = {3, 3};
    h_base.item_id = 800; h_base.hide_mask = 0x1u; h_base.blend_shape_mask = 0x1u;
    h1.item_id = 801;     h1.hide_mask = 0x2u;     h1.blend_shape_mask = 0x2u;
    h2.item_id = 802;     h2.hide_mask = 0x4u;     h2.blend_shape_mask = 0x4u;
    for (const FakeItemInfo* p : {&g_base, &g1, &g2, &h_base, &h1, &h2}) {
        world.items[p->item_id] = p;
    }

    int dummy_ctx = 1, dummy_reg = 2;
    world.ctx_entities[&dummy_ctx] = 1234;
    world.base_slots[15].item_id = h_base.item_id;
    world.base_slots[15].item_info = &h_base;
    FakeSpawnIter iter{&dummy_ctx, &dummy_reg};
    FakeResolveParams eq_params{&dummy_ctx, &dummy_reg};

    FakeWorld eq_world = world;
    kvis::VisualMemOps eq_mem{host_copy_in, host_copy_out, host_current_entity_id, host_item_registry_find, &eq_world};

    std::atomic<bool> stop{false};
    std::vector<std::thread> readers;
    for (int t = 0; t < 4; ++t) {
        readers.emplace_back([&]() {
            while (!stop.load(std::memory_order_relaxed)) {
                uintptr_t rax = reinterpret_cast<uintptr_t>(&g_base);
                store.apply_glider_spawn(layout, mem, reinterpret_cast<uintptr_t>(&iter), &rax);
                assert(rax == reinterpret_cast<uintptr_t>(&g_base) ||
                       rax == reinterpret_cast<uintptr_t>(&g1) ||
                       rax == reinterpret_cast<uintptr_t>(&g2));
            }
        });
    }
    readers.emplace_back([&]() {
        kvis::GameVisualSlot local_out[24]{};
        kvis::GameVisualSpan local_span{local_out, 24};
        while (!stop.load(std::memory_order_relaxed)) {
            uint32_t hide = 0;
            uint32_t blend = 0;
            store.apply_equipment_visuals(layout, eq_mem, &local_span, &hide, &blend, &eq_params,
                                          fake_orig_resolve, &eq_world);
            assert(local_out[15].item_info == &h_base ||
                   local_out[15].item_info == &h1 ||
                   local_out[15].item_info == &h2);
        }
    });

    for (int i = 0; i < 400; ++i) {
        const KilnOwner o = static_cast<KilnOwner>((i % 3) + 1);
        const uint32_t g_item = (i & 1) ? 701u : 702u;
        const uint32_t h_item = (i & 1) ? 801u : 802u;
        const auto gov = make_ov(1234, KILN_VISUAL_GLIDER, KILN_VISUAL_ITEM, g_item, 0, 0, i % 5);
        const auto hov = make_ov(1234, KILN_VISUAL_HEAD, KILN_VISUAL_ITEM, h_item, 0, 0, i % 5);
        CHECK_EQ(store.set(o, &gov), KILN_OK);
        CHECK_EQ(store.set(o, &hov), KILN_OK);
        if ((i % 17) == 0) {
            CHECK_EQ(store.clear_slot(o, 1234, KILN_VISUAL_GLIDER, 0), KILN_OK);
            CHECK_EQ(store.clear_slot(o, 1234, KILN_VISUAL_HEAD, 0), KILN_OK);
        }
        if ((i % 20) == 19) {
            const KilnOwner ephemeral = static_cast<KilnOwner>(10 + (i / 20));
            const auto eov = make_ov(1234, KILN_VISUAL_GLIDER, KILN_VISUAL_ITEM, 701u, 0, 0, 10);
            CHECK_EQ(store.set(ephemeral, &eov), KILN_OK);
            store.retire_owner(ephemeral);
        }
        if ((i % 29) == 0) {
            CHECK_EQ(store.clear_owner(o), KILN_OK);
        }
    }
    stop.store(true, std::memory_order_relaxed);
    for (auto& th : readers) th.join();
}

} // namespace

int main(int argc, char** argv) {
    const bool threads_only = argc > 1 && std::strcmp(argv[1], "--threads-only") == 0;
    if (!threads_only) {
        test_validation_and_composition();
        test_equipment_visuals_simulation();
        test_glider_spawn_simulation();
    }
    test_concurrent_rcu_reads_and_writes();
    if (g_failures > 0) {
        std::fprintf(stderr, "FAILED %d assertions\n", g_failures);
        return 1;
    }
    std::printf("visuals_core_test: PASS\n");
    return 0;
}
