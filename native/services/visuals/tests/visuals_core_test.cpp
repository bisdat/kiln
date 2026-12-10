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
    uint8_t          pad0[32]{};
    uint32_t         item_id = 0;
    uint8_t          equip_slot = 0;
    uint32_t         blend_shape_mask = 0;
    uint32_t         hide_mask = 0;
    FakeGuid         placed_entity{};
    kvis::VisualGuid visual_entity{};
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
    l.item_visual_entity_off = static_cast<uint32_t>(offsetof(FakeItemInfo, visual_entity));
    l.glider_equip_slot = 35;
    l.invalid_equip_slot = 0;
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

struct FakeDespawnLink {
    uint32_t parent_entity_id = 0;
    uint8_t  despawn_on_death = 0;
    uint8_t  pad[3]{};
};

struct FakeHide {
    uint8_t is_hidden = 0;
    uint8_t is_locally_hidden = 0;
};

struct FakeInvSlotId {
    uint32_t entity_id = 0;
    uint8_t  slot_index = 0;
    uint8_t  pad[3]{};
};

struct FakeItemStack {
    uint32_t id = 0;
    uint32_t data[2]{};
};

struct FakeInventory {
    FakeItemStack slots[8]{};
};

struct FakeSlotSelection {
    FakeInvSlotId vanity[5]{};
    FakeInvSlotId armour[5]{};
    FakeInvSlotId shield{};
    uint32_t      action_item_id = 0;
};

struct FakeEntityWorld {
    struct CreatedRec {
        uint32_t         id = 0;
        uint32_t         holder_id = 0;
        kvis::VisualGuid guid{};
    };
    struct DestroyedRec {
        uint32_t holder_id = 0;
        uint32_t visual_id = 0;
    };

    std::unordered_map<uint32_t, const FakeItemInfo*> items;
    std::unordered_map<uint32_t, uint8_t>             equipment;
    std::unordered_map<uint32_t, uint8_t>             player_state;
    std::unordered_map<uint32_t, uint8_t>             ag_slots;
    std::unordered_map<uint32_t, FakeDespawnLink>     despawn_links;
    std::unordered_map<uint32_t, FakeHide>            hides;
    std::unordered_map<uint32_t, FakeSlotSelection>   slot_sels;
    std::unordered_map<uint32_t, FakeInventory>       inventories;

    // Queued commands applied at commit_step() to mimic the engine's end-of-step command buffer.
    std::vector<CreatedRec>   pending_creates;
    std::vector<DestroyedRec> pending_destroys;
    std::vector<CreatedRec>   created_log;
    std::vector<DestroyedRec> destroyed_log;
    uint32_t                  next_id = 5000;
    bool                      materialize_creates = true;
    bool                      fail_creates = false;
    uint32_t                  fail_destroys = 0; // next N destroys are refused (engine command buffer full)
    uint32_t                  refused_destroys = 0;

    void commit_step() {
        for (const auto& d : pending_destroys) {
            despawn_links.erase(d.visual_id);
        }
        pending_destroys.clear();
        for (const auto& c : pending_creates) {
            if (materialize_creates) {
                despawn_links[c.id] = FakeDespawnLink{c.holder_id, 0, {}};
            }
        }
        pending_creates.clear();
    }
};

kvis::VisualLayout make_entity_test_layout() {
    kvis::VisualLayout l = make_test_layout();
    l.entity_visuals_valid = true;
    l.despawn_link_hash = 0x7a10128fu;
    l.despawn_link_size = static_cast<uint32_t>(sizeof(FakeDespawnLink));
    l.despawn_link_parent_off = static_cast<uint32_t>(offsetof(FakeDespawnLink, parent_entity_id));
    l.despawn_link_on_death_off = static_cast<uint32_t>(offsetof(FakeDespawnLink, despawn_on_death));
    l.player_in_range_hash = 0x721a46f6u;
    l.player_in_range_size = 1;
    l.hide_valid = true;
    l.hide_size = static_cast<uint32_t>(sizeof(FakeHide));
    l.hide_is_hidden_off = static_cast<uint32_t>(offsetof(FakeHide, is_hidden));
    l.slot_selection_valid = true;
    l.slot_sel_size = static_cast<uint32_t>(sizeof(FakeSlotSelection));
    l.slot_sel_action_item_id_off = static_cast<uint32_t>(offsetof(FakeSlotSelection, action_item_id));
    for (uint32_t i = 0; i <= KILN_VISUAL_FEET; ++i) {
        l.slot_sel_vanity_off[i] = static_cast<uint32_t>(offsetof(FakeSlotSelection, vanity) + i * sizeof(FakeInvSlotId));
        l.slot_sel_armour_off[i] = static_cast<uint32_t>(offsetof(FakeSlotSelection, armour) + i * sizeof(FakeInvSlotId));
    }
    l.slot_sel_shield_off = static_cast<uint32_t>(offsetof(FakeSlotSelection, shield));
    l.slot_id_entity_off = static_cast<uint32_t>(offsetof(FakeInvSlotId, entity_id));
    l.slot_id_index_off = static_cast<uint32_t>(offsetof(FakeInvSlotId, slot_index));
    l.inv_size = static_cast<uint32_t>(sizeof(FakeInventory));
    l.inv_slots_off = static_cast<uint32_t>(offsetof(FakeInventory, slots));
    l.inv_slot_stride = static_cast<uint32_t>(sizeof(FakeItemStack));
    l.inv_slot_count = 8;
    l.inv_slot_id_off = static_cast<uint32_t>(offsetof(FakeItemStack, id));
    return l;
}

kvis::VisualGuid make_guid(uint8_t tag) {
    kvis::VisualGuid g{};
    for (uint8_t i = 0; i < 16; ++i) g.b[i] = static_cast<uint8_t>(tag + i);
    return g;
}

bool ent_copy_in(uintptr_t addr, void* dst, size_t n, void*) {
    if (!addr) return false;
    std::memcpy(dst, reinterpret_cast<const void*>(addr), n);
    return true;
}

bool ent_item_find(uint32_t item_id, const void* reg, const void** out_info, void* user) {
    if (!reg || !out_info || !item_id) return false;
    const auto* w = static_cast<const FakeEntityWorld*>(user);
    auto it = w->items.find(item_id);
    *out_info = (it != w->items.end()) ? it->second : nullptr;
    return true;
}

template <typename Map>
const void* ent_read_map(const Map& m, uint32_t entity_id, uint32_t* out_size) {
    auto it = m.find(entity_id);
    if (it == m.end()) {
        if (out_size) *out_size = 0;
        return nullptr;
    }
    if (out_size) *out_size = static_cast<uint32_t>(sizeof(it->second));
    return &it->second;
}

const void* ent_read_equipment(uint32_t id, uint32_t* sz, void* u) {
    return ent_read_map(static_cast<const FakeEntityWorld*>(u)->equipment, id, sz);
}
const void* ent_read_player_state(uint32_t id, uint32_t* sz, void* u) {
    return ent_read_map(static_cast<const FakeEntityWorld*>(u)->player_state, id, sz);
}
const void* ent_read_ag_slots(uint32_t id, uint32_t* sz, void* u) {
    return ent_read_map(static_cast<const FakeEntityWorld*>(u)->ag_slots, id, sz);
}
const void* ent_read_despawn_link(uint32_t id, uint32_t* sz, void* u) {
    return ent_read_map(static_cast<const FakeEntityWorld*>(u)->despawn_links, id, sz);
}
const void* ent_read_hide(uint32_t id, uint32_t* sz, void* u) {
    return ent_read_map(static_cast<const FakeEntityWorld*>(u)->hides, id, sz);
}
const void* ent_read_slot_sel(uint32_t id, uint32_t* sz, void* u) {
    return ent_read_map(static_cast<const FakeEntityWorld*>(u)->slot_sels, id, sz);
}
const void* ent_read_inventory(uint32_t id, uint32_t* sz, void* u) {
    return ent_read_map(static_cast<const FakeEntityWorld*>(u)->inventories, id, sz);
}

uint32_t ent_create(uint32_t holder_id, const kvis::VisualGuid& guid, void* u) {
    auto* w = static_cast<FakeEntityWorld*>(u);
    if (w->fail_creates) return 0;
    const uint32_t id = w->next_id++;
    w->pending_creates.push_back({id, holder_id, guid});
    w->created_log.push_back({id, holder_id, guid});
    return id;
}

bool ent_destroy(uint32_t holder_id, uint32_t visual_id, void* u) {
    auto* w = static_cast<FakeEntityWorld*>(u);
    if (w->fail_destroys > 0) {
        --w->fail_destroys;
        ++w->refused_destroys;
        return false;
    }
    w->pending_destroys.push_back({holder_id, visual_id});
    w->destroyed_log.push_back({holder_id, visual_id});
    return true;
}

kvis::EntityVisualOps make_ent_ops(FakeEntityWorld* w) {
    return kvis::EntityVisualOps{
        &ent_copy_in,
        &ent_item_find,
        &ent_read_equipment,
        &ent_read_player_state,
        &ent_read_ag_slots,
        &ent_read_despawn_link,
        &ent_read_hide,
        &ent_read_slot_sel,
        &ent_read_inventory,
        &ent_create,
        &ent_destroy,
        w,
    };
}

void test_non_player_visual_entities() {
    const kvis::VisualLayout layout = make_entity_test_layout();
    kvis::Store store;
    kvis::EntityVisualTracker tracker;
    FakeEntityWorld w;
    const kvis::EntityVisualOps ops = make_ent_ops(&w);
    const int dummy_reg = 1;

    // Item catalog: weapons, shields, rigid headgear, skinned helmet (zero visualEntity), and invalid-slot painting.
    FakeItemInfo sword_a{}, sword_b{}, sword_a_reskin{}, shield_a{}, crown{}, helm_skinned{}, painting{};
    sword_a.item_id = 1001;        sword_a.equip_slot = 1;        sword_a.visual_entity = make_guid(0x10);
    sword_b.item_id = 1002;        sword_b.equip_slot = 1;        sword_b.visual_entity = make_guid(0x20);
    sword_a_reskin.item_id = 1003; sword_a_reskin.equip_slot = 1; sword_a_reskin.visual_entity = make_guid(0x10);
    shield_a.item_id = 2001;       shield_a.equip_slot = 6;       shield_a.visual_entity = make_guid(0x30);
    crown.item_id = 3001;          crown.equip_slot = 10;         crown.visual_entity = make_guid(0x40);
    helm_skinned.item_id = 3002;   helm_skinned.equip_slot = 10;  // visual_entity is zero
    painting.item_id = 9001;       painting.equip_slot = 0;       painting.visual_entity = make_guid(0x90); // Invalid!

    for (const FakeItemInfo* p : {&sword_a, &sword_b, &sword_a_reskin, &shield_a, &crown, &helm_skinned, &painting}) {
        w.items[p->item_id] = p;
    }

    const uint32_t villager = 2022; // Townsfolk: ServerAnimationGraphSlotComponent + SlotSelection + Inventory + Hide, NO Equipment/PlayerState
    const uint32_t crafter = 2023;  // Crafter: ServerAnimationGraphSlotComponent only (no SlotSelection)
    const uint32_t player = 101;    // Player: Equipment + PlayerState + ServerAnimationGraphSlotComponent
    const uint32_t prop = 3000;     // Static prop: no ServerAnimationGraphSlotComponent
    const uint32_t inv_ent = 4000;

    w.ag_slots[villager] = 1;
    w.hides[villager] = FakeHide{0, 0};
    w.slot_sels[villager] = FakeSlotSelection{};
    w.inventories[inv_ent] = FakeInventory{};

    w.ag_slots[crafter] = 1;

    w.ag_slots[player] = 1;
    w.equipment[player] = 1;
    w.player_state[player] = 1;

    const KilnOwner mod_a = 10;
    const KilnOwner mod_b = 20;

    auto step = [&](uint64_t session = 1) {
        tracker.reconcile(store, layout, ops, &dummy_reg, session);
        w.commit_step();
    };

    // 1. Without APPLY_WHEN_EMPTY on empty villager & crafter: nothing spawns.
    auto ov = make_ov(villager, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_a.item_id);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    ov = make_ov(crafter, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_a.item_id);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    step();
    CHECK_EQ(w.created_log.size(), 0u);
    CHECK_EQ(tracker.tracked_count(), 0u);

    // 2. Real item in SlotSelection (actionItem / shield -> Inventory) activates non-ApplyWhenEmpty overrides!
    w.slot_sels[villager].action_item_id = 777;
    w.slot_sels[villager].shield = FakeInvSlotId{inv_ent, 2, {}};
    w.inventories[inv_ent].slots[2].id = 888;
    ov = make_ov(villager, KILN_VISUAL_SHIELD, KILN_VISUAL_ITEM, shield_a.item_id);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    step();
    CHECK_EQ(w.created_log.size(), 2u);
    CHECK(tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND) != 0u);
    CHECK(tracker.spawned_entity_for(villager, KILN_VISUAL_SHIELD) != 0u);

    // Remove real items from SlotSelection: non-ApplyWhenEmpty overrides clean up cleanly.
    w.slot_sels[villager].action_item_id = 0;
    w.inventories[inv_ent].slots[2].id = 0;
    step();
    CHECK_EQ(w.destroyed_log.size(), 2u);
    CHECK_EQ(tracker.tracked_count(), 0u);

    // 3. APPLY_WHEN_EMPTY on villager (MainHand + Shield + rigid Head + skinned Head) and crafter,
    //    plus Player (skipped!), static prop (skipped!), painting (Invalid equip slot skipped!),
    //    and LOCAL_PREVIEW (ignored on server!).
    w.created_log.clear();
    w.destroyed_log.clear();
    CHECK_EQ(store.clear_owner(mod_a), KILN_OK);

    ov = make_ov(villager, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_a.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    ov = make_ov(villager, KILN_VISUAL_SHIELD, KILN_VISUAL_ITEM, shield_a.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    ov = make_ov(villager, KILN_VISUAL_HEAD, KILN_VISUAL_ITEM, crown.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    ov = make_ov(villager, KILN_VISUAL_UPPER_BODY, KILN_VISUAL_ITEM, helm_skinned.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    ov = make_ov(crafter, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_a.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    ov = make_ov(crafter, KILN_VISUAL_SHIELD, KILN_VISUAL_ITEM, painting.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    ov = make_ov(crafter, KILN_VISUAL_HEAD, KILN_VISUAL_ITEM, crown.item_id, 0,
                 KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY | KILN_VISUAL_FLAG_LOCAL_PREVIEW);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    ov = make_ov(player, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_a.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    ov = make_ov(prop, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_a.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);

    step();
    // Expect exactly 4 spawns: villager MainHand, Shield, Head (crown), crafter MainHand.
    CHECK_EQ(w.created_log.size(), 4u);
    CHECK_EQ(tracker.tracked_count(), 4u);
    const uint32_t v_sword_id = tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND);
    const uint32_t v_shield_id = tracker.spawned_entity_for(villager, KILN_VISUAL_SHIELD);
    const uint32_t v_crown_id = tracker.spawned_entity_for(villager, KILN_VISUAL_HEAD);
    const uint32_t c_sword_id = tracker.spawned_entity_for(crafter, KILN_VISUAL_MAIN_HAND);
    CHECK(v_sword_id != 0u && v_shield_id != 0u && v_crown_id != 0u && c_sword_id != 0u);
    CHECK_EQ(tracker.spawned_entity_for(villager, KILN_VISUAL_UPPER_BODY), 0u);
    CHECK_EQ(tracker.spawned_entity_for(crafter, KILN_VISUAL_SHIELD), 0u);
    CHECK_EQ(tracker.spawned_entity_for(crafter, KILN_VISUAL_HEAD), 0u);
    CHECK_EQ(tracker.spawned_entity_for(player, KILN_VISUAL_MAIN_HAND), 0u);
    CHECK_EQ(tracker.spawned_entity_for(prop, KILN_VISUAL_MAIN_HAND), 0u);

    // Steady-state step: zero additional creates or destroys.
    step();
    CHECK_EQ(w.created_log.size(), 4u);
    CHECK_EQ(w.destroyed_log.size(), 0u);

    // 4. Same visualEntity GUID across two item IDs does not flicker (no destroy/respawn).
    ov = make_ov(villager, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_a_reskin.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    step();
    CHECK_EQ(w.created_log.size(), 4u);
    CHECK_EQ(w.destroyed_log.size(), 0u);
    CHECK_EQ(tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND), v_sword_id);

    // 5. Higher-priority mod swaps weapon -> destroys old entity and creates new entity.
    ov = make_ov(villager, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_b.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY, 10);
    CHECK_EQ(store.set(mod_b, &ov), KILN_OK);
    step();
    CHECK_EQ(w.destroyed_log.size(), 1u);
    CHECK_EQ(w.destroyed_log.back().visual_id, v_sword_id);
    CHECK_EQ(w.created_log.size(), 5u);
    const uint32_t v_sword_b_id = tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND);
    CHECK(v_sword_b_id != 0u && v_sword_b_id != v_sword_id);
    CHECK(w.created_log.back().guid == sword_b.visual_entity);

    // 6. Mod B sets Hide -> destroys weapon; Mod B retires (unloads) -> falls back to Mod A's sword_a_reskin!
    ov = make_ov(villager, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_HIDE, 0, 0, 0, 20);
    CHECK_EQ(store.set(mod_b, &ov), KILN_OK);
    step();
    CHECK_EQ(tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND), 0u);
    CHECK_EQ(w.destroyed_log.size(), 2u);
    CHECK_EQ(w.destroyed_log.back().visual_id, v_sword_b_id);

    store.retire_owner(mod_b);
    step();
    const uint32_t v_sword_fallback = tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND);
    CHECK(v_sword_fallback != 0u);
    CHECK(w.created_log.back().guid == sword_a_reskin.visual_entity);

    // 7. Holder Hide.isHidden = 1 destroys all villager visual entities; unhiding respawns them.
    w.hides[villager].is_hidden = 1;
    step();
    CHECK_EQ(tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND), 0u);
    CHECK_EQ(tracker.spawned_entity_for(villager, KILN_VISUAL_SHIELD), 0u);
    CHECK_EQ(tracker.spawned_entity_for(villager, KILN_VISUAL_HEAD), 0u);
    CHECK_EQ(tracker.spawned_entity_for(crafter, KILN_VISUAL_MAIN_HAND), c_sword_id); // unaffected
    w.hides[villager].is_hidden = 0;
    step();
    CHECK(tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND) != 0u);
    CHECK(tracker.spawned_entity_for(villager, KILN_VISUAL_SHIELD) != 0u);
    CHECK(tracker.spawned_entity_for(villager, KILN_VISUAL_HEAD) != 0u);

    // 8. Holder despawn (loses ServerAnimationGraphSlotComponent):
    //    - If engine DespawnLink already removed visual entity -> no redundant destroy.
    //    - If visual entity still alive -> destroy IS issued.
    const uint32_t v_mh_before_despawn = tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND);
    const uint32_t v_sh_before_despawn = tracker.spawned_entity_for(villager, KILN_VISUAL_SHIELD);
    const uint32_t v_hd_before_despawn = tracker.spawned_entity_for(villager, KILN_VISUAL_HEAD);
    step(); // let all 3 be seen_alive and move past created_step + 1
    step();
    w.destroyed_log.clear();
    w.ag_slots.erase(villager);
    w.despawn_links.erase(v_sh_before_despawn); // pretend engine despawn_link already removed shield
    step();
    CHECK_EQ(w.destroyed_log.size(), 2u); // only the 2 still-alive visuals destroyed
    for (const auto& d : w.destroyed_log) {
        CHECK(d.visual_id == v_mh_before_despawn || d.visual_id == v_hd_before_despawn);
    }
    CHECK_EQ(tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND), 0u);

    // 9. 1-tick set-then-clear destroys entity even before materialization/seen_alive.
    w.ag_slots[villager] = 1;
    CHECK_EQ(store.clear_owner(mod_a), KILN_OK);
    step();
    w.created_log.clear();
    w.destroyed_log.clear();
    ov = make_ov(villager, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_a.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    w.materialize_creates = false;
    step();
    CHECK_EQ(w.created_log.size(), 1u);
    const uint32_t quick_id = tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND);
    CHECK(quick_id != 0u);
    CHECK_EQ(store.clear_slot(mod_a, villager, KILN_VISUAL_MAIN_HAND, 0), KILN_OK);
    step();
    CHECK_EQ(w.destroyed_log.size(), 1u);
    CHECK_EQ(w.destroyed_log.back().visual_id, quick_id);
    CHECK_EQ(tracker.tracked_count(), 0u);

    // 10. Never-materializing entity stops retrying after 2 steps; clearing & re-setting retries cleanly.
    w.created_log.clear();
    ov = make_ov(villager, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_a.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    step(); // creates (step N)
    step(); // step N+1: grace wait
    step(); // step N+2: marked failed, no respawn
    step(); // stays failed
    CHECK_EQ(w.created_log.size(), 1u);
    CHECK_EQ(tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND), 0u);

    // Switching to another GUID resets failure and spawns once materialization works again.
    w.materialize_creates = true;
    ov = make_ov(villager, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_b.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    step();
    CHECK_EQ(w.created_log.size(), 2u);
    CHECK(tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND) != 0u);

    // 11. External destruction after seen_alive respawns up to kMaxSpawnAttempts, then stops.
    w.created_log.clear();
    step(); // seen_alive = true (attempts == 1)
    uint32_t cur = tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND);
    w.despawn_links.erase(cur);
    step(); // respawns (attempts == 2)
    CHECK_EQ(w.created_log.size(), 1u);
    step(); // seen_alive = true
    cur = tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND);
    w.despawn_links.erase(cur);
    step(); // respawns (attempts == 3)
    CHECK_EQ(w.created_log.size(), 2u);
    step(); // seen_alive = true
    cur = tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND);
    w.despawn_links.erase(cur);
    step(); // hits cap -> failed, no more respawn
    step();
    CHECK_EQ(w.created_log.size(), 2u);
    CHECK_EQ(tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND), 0u);

    // 12. World session transition resets tracked state without destroying stale IDs, then spawns fresh in session 2.
    CHECK_EQ(store.clear_owner(mod_a), KILN_OK);
    step(1);
    ov = make_ov(villager, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_a.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    step(1);
    const uint32_t s1_id = tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND);
    CHECK(s1_id != 0u);
    w.destroyed_log.clear();
    w.created_log.clear();
    step(2); // session changed from 1 -> 2
    CHECK_EQ(w.destroyed_log.size(), 0u); // never destroy session-1 id in session 2!
    CHECK_EQ(w.created_log.size(), 1u);
    CHECK(tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND) != s1_id);
}

// CmdDestroyEntity refuses when the job's command buffer is full (docs/re/impact.md: "fail soft ... try their destroy
// again in the next step"; the game's equipment_visuals keeps its cached id). A refused destroy must not orphan the
// visual entity, and a weapon swap must not spawn the new weapon while the old one is still alive.
void test_non_player_visual_destroy_retry() {
    const kvis::VisualLayout layout = make_entity_test_layout();
    kvis::Store store;
    kvis::EntityVisualTracker tracker;
    FakeEntityWorld w;
    const kvis::EntityVisualOps ops = make_ent_ops(&w);
    const int dummy_reg = 1;

    FakeItemInfo sword_a{}, sword_b{};
    sword_a.item_id = 1001; sword_a.equip_slot = 1; sword_a.visual_entity = make_guid(0x10);
    sword_b.item_id = 1002; sword_b.equip_slot = 1; sword_b.visual_entity = make_guid(0x20);
    w.items[sword_a.item_id] = &sword_a;
    w.items[sword_b.item_id] = &sword_b;

    const uint32_t villager = 2022;
    w.ag_slots[villager] = 1;
    const KilnOwner mod_a = 10;

    auto step = [&]() {
        tracker.reconcile(store, layout, ops, &dummy_reg, 1);
        w.commit_step();
    };

    // 1. Clear while the buffer refuses the destroy: the entity stays tracked and the destroy is retried next step.
    auto ov = make_ov(villager, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_a.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    step();
    step();
    step();
    const uint32_t first = tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND);
    CHECK(first != 0u);
    CHECK_EQ(w.created_log.size(), 1u);

    w.fail_destroys = 1;
    CHECK_EQ(store.clear_slot(mod_a, villager, KILN_VISUAL_MAIN_HAND, 0), KILN_OK);
    step();
    CHECK_EQ(w.refused_destroys, 1u);
    CHECK(w.despawn_links.count(first) == 1u); // still alive in the world
    CHECK_EQ(tracker.tracked_count(), 1u);     // so it must still be tracked
    step();
    CHECK_EQ(w.destroyed_log.size(), 1u);
    if (!w.destroyed_log.empty()) CHECK_EQ(w.destroyed_log.back().visual_id, first);
    CHECK(w.despawn_links.count(first) == 0u);
    CHECK_EQ(tracker.tracked_count(), 0u);
    step();
    CHECK_EQ(w.destroyed_log.size(), 1u); // no double destroy

    // 2. Weapon swap while the buffer refuses the destroy: no second weapon until the old one is destroyed.
    w.created_log.clear();
    w.destroyed_log.clear();
    w.refused_destroys = 0;
    ov = make_ov(villager, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_a.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    step();
    step();
    step();
    const uint32_t old_id = tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND);
    CHECK(old_id != 0u);
    CHECK_EQ(w.created_log.size(), 1u);

    w.fail_destroys = 1;
    ov = make_ov(villager, KILN_VISUAL_MAIN_HAND, KILN_VISUAL_ITEM, sword_b.item_id, 0, KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY);
    CHECK_EQ(store.set(mod_a, &ov), KILN_OK);
    step();
    CHECK_EQ(w.refused_destroys, 1u);
    CHECK_EQ(w.created_log.size(), 1u); // the new weapon waits for the old one's destroy
    CHECK_EQ(tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND), old_id);
    step();
    CHECK_EQ(w.destroyed_log.size(), 1u);
    if (!w.destroyed_log.empty()) CHECK_EQ(w.destroyed_log.back().visual_id, old_id);
    CHECK_EQ(w.created_log.size(), 2u);
    if (w.created_log.size() == 2u) CHECK(w.created_log.back().guid == sword_b.visual_entity);
    const uint32_t new_id = tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND);
    CHECK(new_id != 0u && new_id != old_id);
    step();
    step();
    CHECK_EQ(w.created_log.size(), 2u);
    CHECK_EQ(w.destroyed_log.size(), 1u);
    CHECK_EQ(tracker.spawned_entity_for(villager, KILN_VISUAL_MAIN_HAND), new_id);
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

    readers.emplace_back([&]() {
        std::vector<kvis::EntityEffective> ents;
        while (!stop.load(std::memory_order_relaxed)) {
            store.copy_equipment_entities(&ents);
            for (const auto& e : ents) {
                assert(e.has_any_equipment);
                assert(e.entity_id == 1234u);
            }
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
        test_non_player_visual_entities();
        test_non_player_visual_destroy_retry();
    }
    test_concurrent_rcu_reads_and_writes();
    if (g_failures > 0) {
        std::fprintf(stderr, "FAILED %d assertions\n", g_failures);
        return 1;
    }
    std::printf("visuals_core_test: PASS\n");
    return 0;
}
