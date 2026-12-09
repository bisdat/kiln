// SPDX-License-Identifier: MIT
// gate: binder visuals (kiln.visuals v1 plugin entry, sigdb + kiln.types resolution, SafetyHook attachment, and owner cleanup)
#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

#include "kiln_api.h"
#include "kiln_game_enum.hpp"
#include "kiln_hook.hpp"
#include "../owner_retire.h"
#include "safetyhook.hpp"
#include "services/kiln_caps.h"
#include "services/kiln_types.h"
#include "services/kiln_visuals.h"

#include "seh.h"
#include "visuals_core.h"

namespace {

const KilnApi*     g_api = nullptr;
KilnOwner          g_owner = 0;
const KilnCapsApi* g_caps = nullptr;

// Keep Store alive for process lifetime so static destruction never races hooked game worker threads.
kvis::Store&        g_store = *new kvis::Store();
kvis::VisualLayout  g_layout;

kvis::seh::CurrentEntityIdFn  g_fn_current_entity_id = nullptr;
kvis::seh::ItemRegistryFindFn g_fn_item_registry_find = nullptr;

kiln::RawHook  g_hk_equipment;
kiln::MidHook2 g_hk_glider;

KilnStr ks(const char* s) { return KilnStr{s, s ? std::strlen(s) : 0}; }

void logf(int level, const char* fmt, ...) {
    if (!g_api || !g_api->log) return;
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    if (n > 0) g_api->log(g_owner, level, KilnStr{buf, static_cast<size_t>(n)});
}

void report_cap(const char* name, uint32_t state, uint32_t reason, const char* text) {
    if (!g_caps || !g_caps->report) return;
    g_caps->report(g_owner, ks(name), state, reason, ks(text));
}

bool sym(const char* name, uintptr_t* out) {
    *out = 0;
    return g_api && g_api->symbol && g_api->symbol(ks(name), out) == KILN_OK && *out != 0;
}

bool cst(const char* name, uint32_t* out) {
    int64_t v = -1;
    if (!g_api || !g_api->constant || g_api->constant(ks(name), &v) != KILN_OK || v < 0) return false;
    *out = static_cast<uint32_t>(v);
    return true;
}

bool feat(const char* name) {
    return g_api && g_api->feature && g_api->feature(ks(name));
}

bool find_struct_field(const KilnTypesApi* types, const KilnType* type, const char* field_name,
                       uint32_t* out_off, const KilnType** out_field_type) {
    if (!types || !types->type_info || !types->type_field || !type || !field_name) return false;
    const size_t target_len = std::strlen(field_name);
    const KilnType* cur = type;
    for (int depth = 0; cur && depth < 16; ++depth) {
        KilnTypeInfo info{};
        info.size = sizeof(info);
        if (types->type_info(cur, &info) != KILN_OK) return false;
        if (info.kind == KILN_TYPE_TYPEDEF) {
            cur = info.inner;
            continue;
        }
        for (uint32_t i = 0; i < info.field_count; ++i) {
            KilnTypeField f{};
            if (types->type_field(cur, i, &f) != KILN_OK) continue;
            if (f.name.len == target_len && f.name.ptr && std::memcmp(f.name.ptr, field_name, target_len) == 0) {
                if (out_off) *out_off = static_cast<uint32_t>(f.offset);
                if (out_field_type) *out_field_type = f.type;
                return true;
            }
        }
        cur = info.inner;
    }
    return false;
}

bool resolve_item_info_offsets(const KilnTypesApi* types, uint32_t* out_slot, uint32_t* out_hide,
                               uint32_t* out_blend, uint32_t* out_placed) {
    if (!types || !types->type_by_name) return false;
    const KilnType* item_type = types->type_by_name(ks("keen::ItemInfo"));
    if (!item_type) return false;

    uint32_t eq_base = 0;
    const KilnType* eq_type = nullptr;
    if (!find_struct_field(types, item_type, "equipment", &eq_base, &eq_type) || !eq_type) return false;

    uint32_t off_slot = 0, off_hide = 0, off_blend = 0, off_placed = 0;
    if (!find_struct_field(types, eq_type, "slot", &off_slot, nullptr)) return false;
    if (!find_struct_field(types, eq_type, "hideMask", &off_hide, nullptr)) return false;
    if (!find_struct_field(types, eq_type, "blendShapeMask", &off_blend, nullptr)) return false;
    if (!find_struct_field(types, eq_type, "placedEntity", &off_placed, nullptr)) return false;

    *out_slot = eq_base + off_slot;
    *out_hide = eq_base + off_hide;
    *out_blend = eq_base + off_blend;
    *out_placed = eq_base + off_placed;
    return true;
}

bool mem_copy_in(uintptr_t addr, void* dst, size_t n, void*) {
    return kvis::seh::copy_in(addr, dst, n);
}

bool mem_copy_out(uintptr_t addr, const void* src, size_t n, void*) {
    return kvis::seh::copy_out(addr, src, n);
}

bool mem_current_entity_id(const void* ctx, uint32_t* out_id, void*) {
    return kvis::seh::current_entity_id(g_fn_current_entity_id, ctx, out_id);
}

bool mem_item_registry_find(uint32_t item_id, const void* registry, const void** out_info, void*) {
    return kvis::seh::item_registry_find(g_fn_item_registry_find, item_id, registry, out_info);
}

const kvis::VisualMemOps kLiveMemOps{
    &mem_copy_in,
    &mem_copy_out,
    &mem_current_entity_id,
    &mem_item_registry_find,
    nullptr,
};

void call_orig_equipment_visuals(void* out_slots, uint32_t* in_out_hide_mask, uint32_t* opt_out_blend_mask,
                                 const void* params, void*) {
    g_hk_equipment.call<void>(out_slots, in_out_hide_mask, opt_out_blend_mask, params);
}

void __fastcall hook_resolve_equipment_visuals(void* out_slots, uint32_t* in_out_hide_mask,
                                               uint32_t* opt_out_blend_mask, const void* params) {
    g_store.apply_equipment_visuals(g_layout, kLiveMemOps, out_slots, in_out_hide_mask, opt_out_blend_mask,
                                    params, &call_orig_equipment_visuals, nullptr);
}

void hook_resolve_spawn_entity_mid(safetyhook::Context& regs) {
    g_store.apply_glider_spawn(g_layout, kLiveMemOps, static_cast<uintptr_t>(regs.rsi),
                               reinterpret_cast<uintptr_t*>(&regs.rax));
}

void KILN_CALL owner_retiring(KilnOwner owner, void*) {
    kiln::retire::mark(owner);
    g_store.retire_owner(owner);
}

// ---- KilnVisualsApi table implementation ----

KilnResult KILN_CALL api_set(KilnOwner owner, const KilnVisualOverride* entry) {
    return g_store.set(owner, entry);
}

KilnResult KILN_CALL api_set_batch(KilnOwner owner, const KilnVisualOverride* entries, uint32_t count) {
    return g_store.set_batch(owner, entries, count);
}

KilnResult KILN_CALL api_clear_slot(KilnOwner owner, uint32_t entity_id, uint32_t slot, uint32_t flags) {
    return g_store.clear_slot(owner, entity_id, slot, flags);
}

KilnResult KILN_CALL api_clear_entity(KilnOwner owner, uint32_t entity_id, uint32_t flags) {
    return g_store.clear_entity(owner, entity_id, flags);
}

KilnResult KILN_CALL api_clear_owner(KilnOwner owner) {
    return g_store.clear_owner(owner);
}

KilnResult KILN_CALL api_get_effective(uint32_t entity_id, uint32_t slot, KilnVisualOverride* out) {
    return g_store.get_effective(entity_id, slot, out);
}

KilnResult KILN_CALL api_status(KilnVisualsStatus* out) {
    return g_store.status(out);
}

const KilnVisualsApi kVisualsTable = {
    {sizeof(KilnVisualsApi), KILN_VISUALS_VERSION},
    &api_set,
    &api_set_batch,
    &api_clear_slot,
    &api_clear_entity,
    &api_clear_owner,
    &api_get_effective,
    &api_status,
};

void KILN_CALL on_ready(void*) {
    g_caps = static_cast<const KilnCapsApi*>(g_api->service(ks(KILN_CAPS_SERVICE), KILN_CAPS_VERSION));
    const KilnTypesApi* types = kiln::game_enum::types(g_api);

    uintptr_t cur_ent_addr = 0;
    uintptr_t item_find_addr = 0;
    const bool have_common_syms = sym("world/CurrentEntityId", &cur_ent_addr) && sym("items/ItemRegistryFind", &item_find_addr);
    g_fn_current_entity_id = reinterpret_cast<kvis::seh::CurrentEntityIdFn>(cur_ent_addr);
    g_fn_item_registry_find = reinterpret_cast<kvis::seh::ItemRegistryFindFn>(item_find_addr);

    uint32_t sig_slot = 0, sig_hide = 0, sig_blend = 0, sig_placed = 0;
    const bool have_eq_item_csts =
        cst("visuals/item.equip_slot", &sig_slot) &&
        cst("visuals/item.hide_mask", &sig_hide) &&
        cst("visuals/item.blend_shape_mask", &sig_blend);
    const bool have_glider_item_csts =
        cst("visuals/item.equip_slot", &sig_slot) &&
        cst("visuals/item.placed_entity", &sig_placed);

    uint32_t ref_slot = 0, ref_hide = 0, ref_blend = 0, ref_placed = 0;
    const bool have_ref_offsets = resolve_item_info_offsets(types, &ref_slot, &ref_hide, &ref_blend, &ref_placed);

    bool eq_item_offsets_ok = false;
    bool glider_item_offsets_ok = false;
    if (have_ref_offsets && have_eq_item_csts) {
        if (ref_slot == sig_slot && ref_hide == sig_hide && ref_blend == sig_blend) {
            g_layout.item_equip_slot_off = ref_slot;
            g_layout.item_hide_mask_off = ref_hide;
            g_layout.item_blend_shape_mask_off = ref_blend;
            eq_item_offsets_ok = true;
        } else {
            logf(KILN_LOG_ERROR,
                 "visuals: ItemInfo equipment reflection/sigdb mismatch (slot %u/%u hide %u/%u blend %u/%u)",
                 ref_slot, sig_slot, ref_hide, sig_hide, ref_blend, sig_blend);
        }
    }
    if (have_ref_offsets && have_glider_item_csts) {
        if (ref_slot == sig_slot && ref_placed == sig_placed) {
            g_layout.item_equip_slot_off = ref_slot;
            g_layout.item_placed_entity_off = ref_placed;
            glider_item_offsets_ok = true;
        } else {
            logf(KILN_LOG_ERROR,
                 "visuals: ItemInfo glider reflection/sigdb mismatch (slot %u/%u placed %u/%u)",
                 ref_slot, sig_slot, ref_placed, sig_placed);
        }
    }
    if (!have_ref_offsets || !have_eq_item_csts || !have_glider_item_csts) {
        logf(KILN_LOG_WARN, "visuals: ItemInfo layout incomplete (reflection=%d eq_sigdb=%d glider_sigdb=%d)",
             have_ref_offsets ? 1 : 0, have_eq_item_csts ? 1 : 0, have_glider_item_csts ? 1 : 0);
    }

    // Verify ResolvedVisualSlot's keen::ItemInstanceInfo prefix against kiln.types.
    bool slot_layout_ok = false;
    if (types) {
        uint64_t ii_item_off = 0;
        uint32_t ii_item_sz = 0;
        const uint32_t ii_sz = kiln::game_enum::type_size(types, "keen::ItemInstanceInfo");
        if (ii_sz == offsetof(kvis::GameVisualSlot, dye_palette_item_id) &&
            kiln::game_enum::field(types, "keen::ItemInstanceInfo", "itemId", &ii_item_off, &ii_item_sz) &&
            ii_item_off == offsetof(kvis::GameVisualSlot, item_id) && ii_item_sz == sizeof(uint32_t)) {
            slot_layout_ok = true;
        } else {
            logf(KILN_LOG_ERROR,
                 "visuals: keen::ItemInstanceInfo layout mismatch (size=%u itemId=%llu/%u)",
                 ii_sz, static_cast<unsigned long long>(ii_item_off), ii_item_sz);
        }
    }

    // Resolve VisualEquippedItems slot indices from kiln.types
    bool eq_enums_ok = false;
    uint32_t sig_slot_count = 0;
    if (types && cst("visuals/eq_params.item_registry", &g_layout.item_registry_param_off) &&
        cst("visuals/resolved_slot.count", &sig_slot_count)) {
        const int64_t v_head = kiln::game_enum::value(types, "keen::VisualEquippedItems", "Armour_Head");
        const int64_t v_upper = kiln::game_enum::value(types, "keen::VisualEquippedItems", "Armour_UpperBody");
        const int64_t v_arms = kiln::game_enum::value(types, "keen::VisualEquippedItems", "Armour_Arms");
        const int64_t v_lower = kiln::game_enum::value(types, "keen::VisualEquippedItems", "Armour_LowerBody");
        const int64_t v_feet = kiln::game_enum::value(types, "keen::VisualEquippedItems", "Armour_Feet");
        const int64_t v_shield = kiln::game_enum::value(types, "keen::VisualEquippedItems", "Shield");
        const int64_t v_main = kiln::game_enum::value(types, "keen::VisualEquippedItems", "MainHand");
        const int64_t v_cnt = kiln::game_enum::value(types, "keen::VisualEquippedItems", "Count");
        if (v_head >= 0 && v_upper >= 0 && v_arms >= 0 && v_lower >= 0 &&
            v_feet >= 0 && v_shield >= 0 && v_main >= 0 &&
            v_cnt > 0 && static_cast<uint32_t>(v_cnt) == sig_slot_count &&
            static_cast<uint32_t>(v_cnt) <= kvis::kMaxEngineVisualSlots) {
            g_layout.slot_count = static_cast<uint32_t>(v_cnt);
            g_layout.visual_slot_indices[KILN_VISUAL_HEAD] = static_cast<uint32_t>(v_head);
            g_layout.visual_slot_indices[KILN_VISUAL_UPPER_BODY] = static_cast<uint32_t>(v_upper);
            g_layout.visual_slot_indices[KILN_VISUAL_ARMS] = static_cast<uint32_t>(v_arms);
            g_layout.visual_slot_indices[KILN_VISUAL_LOWER_BODY] = static_cast<uint32_t>(v_lower);
            g_layout.visual_slot_indices[KILN_VISUAL_FEET] = static_cast<uint32_t>(v_feet);
            g_layout.visual_slot_indices[KILN_VISUAL_SHIELD] = static_cast<uint32_t>(v_shield);
            g_layout.visual_slot_indices[KILN_VISUAL_MAIN_HAND] = static_cast<uint32_t>(v_main);
            eq_enums_ok = true;
        }
    }

    // Resolve Glider enum value from kiln.types
    bool glider_enum_ok = false;
    if (types && cst("visuals/spawn.item_registry", &g_layout.spawn_item_registry_off)) {
        const int64_t glider_slot_val = kiln::game_enum::value(types, "keen::EquipmentSlotType", "Glider");
        if (glider_slot_val >= 0 && glider_slot_val <= 255) {
            g_layout.glider_equip_slot = static_cast<uint8_t>(glider_slot_val);
            glider_enum_ok = true;
        }
    }

    bool eq_installed = false;
    bool glider_installed = false;
    std::string detail;

    // 1. visuals.equipment
    if (feat("visuals.equipment") && !kiln_caps_held(g_caps, ks("visuals.equipment"))) {
        uintptr_t eq_addr = 0;
        if (!have_common_syms || !eq_item_offsets_ok || !slot_layout_ok || !eq_enums_ok ||
            !sym("visuals/ResolveEquipmentVisuals", &eq_addr)) {
            report_cap("visuals.equipment", KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED,
                       "missing symbols or ItemInfo/ItemInstanceInfo/VisualEquippedItems reflection");
            detail += "eq:layout/sym missing; ";
        } else {
            g_layout.equipment_valid = true;
            g_hk_equipment = kiln::RawHook::create(
                g_api, g_owner, eq_addr, reinterpret_cast<void*>(&hook_resolve_equipment_visuals),
                "visuals/ResolveEquipmentVisuals");
            if (g_hk_equipment) {
                eq_installed = true;
                logf(KILN_LOG_INFO, "visuals: hooked ResolveEquipmentVisuals at 0x%llx",
                     static_cast<unsigned long long>(eq_addr));
            } else {
                g_layout.equipment_valid = false;
                const char* err = g_hk_equipment.error() ? g_hk_equipment.error() : "hook failed";
                report_cap("visuals.equipment", KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, err);
                logf(KILN_LOG_WARN, "visuals: ResolveEquipmentVisuals hook failed (%s)", err);
                detail += "eq:hook failed; ";
            }
        }
    } else {
        detail += "eq:feature off; ";
    }

    // 2. visuals.glider (runs on dedicated server and hosted SP/co-op server sim)
    if (feat("visuals.glider") && !kiln_caps_held(g_caps, ks("visuals.glider"))) {
        uintptr_t mid_addr = 0;
        if (!have_common_syms || !glider_item_offsets_ok || !glider_enum_ok ||
            !sym("visuals/ResolveSpawnEntityMid", &mid_addr)) {
            report_cap("visuals.glider", KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED,
                       "missing symbols or ItemInfo/EquipmentSlotType reflection");
            detail += "glider:layout/sym missing";
        } else {
            g_layout.glider_valid = true;
            const KilnHooksApi* hv = kiln::hooks_v2(g_api);
            const bool has_checked =
                hv && hv->header.size >= offsetof(KilnHooksApi, mid2_checked) + sizeof(void*) && hv->mid2_checked;
            const bool ok = has_checked
                ? g_hk_glider.install_checked(g_api, g_owner, mid_addr, &hook_resolve_spawn_entity_mid,
                                              "visuals/ResolveSpawnEntityMid")
                : g_hk_glider.install(g_api, g_owner, mid_addr, &hook_resolve_spawn_entity_mid,
                                      "visuals/ResolveSpawnEntityMid");
            if (ok) {
                glider_installed = true;
                logf(KILN_LOG_INFO, "visuals: hooked ResolveSpawnEntityMid at 0x%llx",
                     static_cast<unsigned long long>(mid_addr));
            } else {
                g_layout.glider_valid = false;
                const char* err = g_hk_glider.error() ? g_hk_glider.error() : "hook failed";
                report_cap("visuals.glider", KILN_CAP_UNAVAILABLE, KILN_CAP_REASON_FAULTED, err);
                logf(KILN_LOG_WARN, "visuals: ResolveSpawnEntityMid hook failed (%s)", err);
                detail += "glider:hook failed";
            }
        }
    } else {
        detail += "glider:feature off";
    }

    if (eq_installed && glider_installed) {
        detail = "equipment and glider hooks active";
    } else if (eq_installed) {
        detail = "equipment hook active; " + detail;
    } else if (glider_installed) {
        detail += "; glider hook active";
    }
    g_store.set_hook_status(eq_installed, glider_installed, detail.c_str());
}

} // namespace

extern "C" KILN_EXPORT const char* KILN_CALL kiln_service_manifest(void) {
    return "{\"format\":1,\"sides\":[\"server\",\"client\"],\"services\":[\"" KILN_VISUALS_SERVICE "\"]}";
}

extern "C" KILN_EXPORT KilnResult KILN_CALL kiln_plugin_main(const KilnApi* api, KilnOwner owner, KilnPluginInfo* info) {
    if (!api || !info || api->abi_version != KILN_ABI_VERSION || api->size < sizeof(KilnApi)) {
        return KILN_ERR_UNAVAILABLE;
    }
    g_api = api;
    g_owner = owner;
    info->id = ks(KILN_VISUALS_SERVICE);
    info->version = ks("1");
    info->on_ready = &on_ready;
    if (info->size >= offsetof(KilnPluginInfo, on_unload) + sizeof(info->on_unload)) {
        info->on_unload = [](void*) { kiln::retire::shut_down(); };
    }

    if (!kiln::retire::attach(api, owner, &owner_retiring)) {
        logf(KILN_LOG_WARN, "visuals: kiln.hooks owner-retire listener unavailable; explicit clear_owner still works");
    }

    return api->register_service(owner, KilnStr{KILN_VISUALS_SERVICE, sizeof(KILN_VISUALS_SERVICE) - 1}, &kVisualsTable);
}
