// SPDX-License-Identifier: MIT
// gate: binder visuals (immutable RCU override store, ResolveEquipmentVisuals override/mask application, and glider spawn substitution)
#include "visuals_core.h"

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace kvis {

namespace {

bool validate_override(const KilnVisualOverride* entry) {
    if (!entry || entry->size < sizeof(KilnVisualOverride)) return false;
    if (entry->entity_id == 0) return false;
    if (entry->slot >= KILN_VISUAL_SLOT_COUNT) return false;
    if (entry->mode > KILN_VISUAL_HIDE) return false;
    if ((entry->flags & ~kAllVisualFlags) != 0) return false;
    if (entry->mode == KILN_VISUAL_ITEM && entry->item_id == 0) return false;
    return true;
}

void copy_override_into(const KilnVisualOverride& src, KilnVisualOverride* dst) {
    const uint32_t caller_size = dst->size;
    std::memcpy(dst, &src, sizeof(KilnVisualOverride));
    dst->size = caller_size;
}

void apply_item_and_dye(const KilnVisualOverride& ov, const void* item_registry, const VisualMemOps& mem,
                        GameVisualSlot* slot, bool* touched) {
    if (!item_registry) return;
    const bool has_existing = (slot->item_info != nullptr);
    if (!has_existing && (ov.flags & KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY) == 0) return;

    const void* found = nullptr;
    if (!mem.item_registry_find(ov.item_id, item_registry, &found, mem.user) || !found) return;

    slot->item_id = ov.item_id;
    slot->item_info = found;

    if ((ov.flags & KILN_VISUAL_FLAG_CLEAR_DYE) != 0) {
        slot->dye_palette_item_id = 0;
        slot->dye_item_info = nullptr;
    } else if ((ov.flags & KILN_VISUAL_FLAG_OVERRIDE_DYE) != 0) {
        if (ov.dye_item_id != 0) {
            const void* dye = nullptr;
            if (mem.item_registry_find(ov.dye_item_id, item_registry, &dye, mem.user) && dye) {
                slot->dye_palette_item_id = ov.dye_item_id;
                slot->dye_item_info = dye;
            } else {
                slot->dye_palette_item_id = 0;
                slot->dye_item_info = nullptr;
            }
        } else {
            slot->dye_palette_item_id = 0;
            slot->dye_item_info = nullptr;
        }
    }
    *touched = true;
}

} // namespace

const EntityEffective* Snapshot::find(uint32_t entity_id) const {
    auto it = std::lower_bound(entities.begin(), entities.end(), entity_id,
                               [](const EntityEffective& e, uint32_t id) { return e.entity_id < id; });
    if (it == entities.end() || it->entity_id != entity_id) return nullptr;
    return &(*it);
}

size_t RawEntryKeyHash::operator()(const RawEntryKey& k) const noexcept {
    uint64_t h = static_cast<uint64_t>(k.owner) * 0x9e3779b97f4a7c15ULL;
    h ^= static_cast<uint64_t>(k.entity_id) + 0x517cc1b727220a95ULL + (h << 6) + (h >> 2);
    h ^= (static_cast<uint64_t>(k.slot) << 1) | (k.local_preview ? 1ULL : 0ULL);
    h ^= h >> 30;
    h *= 0xbf58476d1ce4e5b9ULL;
    h ^= h >> 27;
    return static_cast<size_t>(h);
}

bool wins_over(KilnOwner owner_a, const KilnVisualOverride& a, KilnOwner owner_b, const KilnVisualOverride& b) {
    const bool a_preview = (a.flags & KILN_VISUAL_FLAG_LOCAL_PREVIEW) != 0;
    const bool b_preview = (b.flags & KILN_VISUAL_FLAG_LOCAL_PREVIEW) != 0;
    if (a_preview != b_preview) return a_preview;
    if (a.priority != b.priority) return a.priority > b.priority;
    return owner_a > owner_b;
}

Store::ReadGuard::ReadGuard(const Store* s) : store_(s), snap_(nullptr), slot_(0) {
    uint32_t idx = store_->hazard_cursor_.fetch_add(1, std::memory_order_relaxed) % kHazardSlots;
    for (;;) {
        uintptr_t expected = 0;
        if (store_->hazards_[idx].compare_exchange_strong(expected, static_cast<uintptr_t>(1),
                                                          std::memory_order_acq_rel, std::memory_order_relaxed)) {
            slot_ = idx;
            break;
        }
        idx = (idx + 1) % kHazardSlots;
    }

    for (;;) {
        const Snapshot* p = store_->snapshot_.load(std::memory_order_seq_cst);
        store_->hazards_[slot_].store(reinterpret_cast<uintptr_t>(p), std::memory_order_seq_cst);
        if (store_->snapshot_.load(std::memory_order_seq_cst) == p) {
            snap_ = p;
            break;
        }
    }
}

Store::ReadGuard::~ReadGuard() {
    store_->hazards_[slot_].store(0, std::memory_order_release);
}

Store::Store() {
    std::snprintf(detail_, sizeof(detail_), "initialized");
    snapshot_.store(new Snapshot(), std::memory_order_release);
}

Store::~Store() {
    const Snapshot* cur = snapshot_.exchange(nullptr, std::memory_order_acq_rel);
    delete cur;
    for (const Snapshot* r : retired_) {
        delete r;
    }
    retired_.clear();
}

void Store::reclaim_retired_locked() {
    size_t write = 0;
    for (size_t i = 0; i < retired_.size(); ++i) {
        const Snapshot* r = retired_[i];
        const uintptr_t target = reinterpret_cast<uintptr_t>(r);
        bool in_use = false;
        for (uint32_t h = 0; h < kHazardSlots; ++h) {
            if (hazards_[h].load(std::memory_order_seq_cst) == target) {
                in_use = true;
                break;
            }
        }
        if (!in_use) {
            delete r;
        } else {
            retired_[write++] = r;
        }
    }
    retired_.resize(write);
}

void Store::rebuild_and_publish_locked() {
    auto* next = new Snapshot();
    next->active_entries = static_cast<uint32_t>(entries_.size());

    struct Winner {
        bool               set = false;
        KilnOwner          owner = 0;
        KilnVisualOverride ov{};
    };
    std::unordered_map<uint32_t, Winner[KILN_VISUAL_SLOT_COUNT]> grouped;
    for (const auto& [k, v] : entries_) {
        auto& arr = grouped[k.entity_id];
        auto& w = arr[k.slot];
        if (!w.set || wins_over(k.owner, v.data, w.owner, w.ov)) {
            w.set = true;
            w.owner = k.owner;
            w.ov = v.data;
        }
    }

    next->entities.reserve(grouped.size());
    for (const auto& [entity_id, arr] : grouped) {
        EntityEffective eff{};
        eff.entity_id = entity_id;
        for (uint32_t s = 0; s < KILN_VISUAL_SLOT_COUNT; ++s) {
            if (arr[s].set) {
                eff.has_slot[s] = 1;
                eff.slots[s] = arr[s].ov;
                if (s < kVisualEqSlotCount) eff.has_any_equipment = true;
            }
        }
        next->entities.push_back(eff);
    }
    std::sort(next->entities.begin(), next->entities.end(),
              [](const EntityEffective& a, const EntityEffective& b) { return a.entity_id < b.entity_id; });
    next->active_entities = static_cast<uint32_t>(next->entities.size());

    const Snapshot* old = snapshot_.exchange(next, std::memory_order_seq_cst);
    active_count_.store(next->active_entries, std::memory_order_release);
    if (old) retired_.push_back(old);
    reclaim_retired_locked();
}

KilnResult Store::set(KilnOwner owner, const KilnVisualOverride* entry) {
    if (!owner || !validate_override(entry)) return KILN_ERR_INVALID_ARGUMENT;

    std::lock_guard<std::mutex> lk(mu_);
    if (retired_owners_.count(owner)) return KILN_ERR_REVOKED;

    const bool local_preview = (entry->flags & KILN_VISUAL_FLAG_LOCAL_PREVIEW) != 0;
    const RawEntryKey key{owner, entry->entity_id, entry->slot, local_preview};
    bool changed = false;

    if (entry->mode == KILN_VISUAL_NONE) {
        changed = entries_.erase(key) > 0;
    } else {
        KilnVisualOverride norm{};
        norm.size = sizeof(KilnVisualOverride);
        norm.entity_id = entry->entity_id;
        norm.slot = entry->slot;
        norm.mode = entry->mode;
        norm.item_id = (entry->mode == KILN_VISUAL_HIDE) ? 0u : entry->item_id;
        norm.dye_item_id = (entry->mode == KILN_VISUAL_ITEM && (entry->flags & KILN_VISUAL_FLAG_OVERRIDE_DYE))
                               ? entry->dye_item_id
                               : 0u;
        norm.flags = entry->flags;
        norm.priority = entry->priority;

        entries_[key] = RawEntryValue{norm};
        changed = true;
    }

    if (changed) rebuild_and_publish_locked();
    return KILN_OK;
}

KilnResult Store::set_batch(KilnOwner owner, const KilnVisualOverride* entries, uint32_t count) {
    if (!owner) return KILN_ERR_INVALID_ARGUMENT;
    if (count > 0 && !entries) return KILN_ERR_INVALID_ARGUMENT;
    for (uint32_t i = 0; i < count; ++i) {
        if (!validate_override(&entries[i])) return KILN_ERR_INVALID_ARGUMENT;
    }

    std::lock_guard<std::mutex> lk(mu_);
    if (retired_owners_.count(owner)) return KILN_ERR_REVOKED;

    bool changed = false;
    for (uint32_t i = 0; i < count; ++i) {
        const KilnVisualOverride& e = entries[i];
        const bool local_preview = (e.flags & KILN_VISUAL_FLAG_LOCAL_PREVIEW) != 0;
        const RawEntryKey key{owner, e.entity_id, e.slot, local_preview};
        if (e.mode == KILN_VISUAL_NONE) {
            if (entries_.erase(key) > 0) changed = true;
        } else {
            KilnVisualOverride norm{};
            norm.size = sizeof(KilnVisualOverride);
            norm.entity_id = e.entity_id;
            norm.slot = e.slot;
            norm.mode = e.mode;
            norm.item_id = (e.mode == KILN_VISUAL_HIDE) ? 0u : e.item_id;
            norm.dye_item_id = (e.mode == KILN_VISUAL_ITEM && (e.flags & KILN_VISUAL_FLAG_OVERRIDE_DYE))
                                   ? e.dye_item_id
                                   : 0u;
            norm.flags = e.flags;
            norm.priority = e.priority;

            entries_[key] = RawEntryValue{norm};
            changed = true;
        }
    }

    if (changed) rebuild_and_publish_locked();
    return KILN_OK;
}

KilnResult Store::clear_slot(KilnOwner owner, uint32_t entity_id, uint32_t slot, uint32_t flags) {
    if (!owner || entity_id == 0 || slot >= KILN_VISUAL_SLOT_COUNT || (flags & ~kAllVisualFlags) != 0) {
        return KILN_ERR_INVALID_ARGUMENT;
    }

    std::lock_guard<std::mutex> lk(mu_);
    if (retired_owners_.count(owner)) return KILN_ERR_REVOKED;

    const bool local_preview = (flags & KILN_VISUAL_FLAG_LOCAL_PREVIEW) != 0;
    const RawEntryKey key{owner, entity_id, slot, local_preview};
    if (entries_.erase(key) > 0) {
        rebuild_and_publish_locked();
    }
    return KILN_OK;
}

KilnResult Store::clear_entity(KilnOwner owner, uint32_t entity_id, uint32_t flags) {
    if (!owner || entity_id == 0 || (flags & ~kAllVisualFlags) != 0) {
        return KILN_ERR_INVALID_ARGUMENT;
    }

    std::lock_guard<std::mutex> lk(mu_);
    if (retired_owners_.count(owner)) return KILN_ERR_REVOKED;

    const bool local_preview = (flags & KILN_VISUAL_FLAG_LOCAL_PREVIEW) != 0;
    bool changed = false;
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (it->first.owner == owner && it->first.entity_id == entity_id && it->first.local_preview == local_preview) {
            it = entries_.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    if (changed) rebuild_and_publish_locked();
    return KILN_OK;
}

KilnResult Store::clear_owner(KilnOwner owner) {
    if (!owner) return KILN_ERR_INVALID_ARGUMENT;

    std::lock_guard<std::mutex> lk(mu_);
    if (retired_owners_.count(owner)) return KILN_ERR_REVOKED;

    bool changed = false;
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (it->first.owner == owner) {
            it = entries_.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    if (changed) rebuild_and_publish_locked();
    return KILN_OK;
}

void Store::retire_owner(KilnOwner owner) {
    if (!owner) return;
    std::lock_guard<std::mutex> lk(mu_);
    retired_owners_.insert(owner);
    bool changed = false;
    for (auto it = entries_.begin(); it != entries_.end();) {
        if (it->first.owner == owner) {
            it = entries_.erase(it);
            changed = true;
        } else {
            ++it;
        }
    }
    if (changed) rebuild_and_publish_locked();
}

void Store::reset_all() {
    std::lock_guard<std::mutex> lk(mu_);
    entries_.clear();
    retired_owners_.clear();
    rebuild_and_publish_locked();
}

bool Store::copy_entity_effective(uint32_t entity_id, EntityEffective* out) const {
    ReadGuard rg(this);
    const Snapshot* snap = rg.get();
    if (!snap) return false;
    const EntityEffective* found = snap->find(entity_id);
    if (!found) return false;
    *out = *found;
    return true;
}

bool Store::copy_effective_slot(uint32_t entity_id, uint32_t slot, KilnVisualOverride* out) const {
    if (slot >= KILN_VISUAL_SLOT_COUNT) return false;
    ReadGuard rg(this);
    const Snapshot* snap = rg.get();
    if (!snap) return false;
    const EntityEffective* found = snap->find(entity_id);
    if (!found || !found->has_slot[slot]) return false;
    *out = found->slots[slot];
    return true;
}

KilnResult Store::get_effective(uint32_t entity_id, uint32_t slot, KilnVisualOverride* out) const {
    if (!out || out->size < sizeof(KilnVisualOverride) || entity_id == 0 || slot >= KILN_VISUAL_SLOT_COUNT) {
        return KILN_ERR_INVALID_ARGUMENT;
    }
    const uint32_t caller_size = out->size;
    std::memset(out, 0, sizeof(KilnVisualOverride));
    out->size = caller_size;
    out->entity_id = entity_id;
    out->slot = slot;

    KilnVisualOverride found{};
    if (!copy_effective_slot(entity_id, slot, &found)) {
        return KILN_ERR_NOT_FOUND;
    }
    copy_override_into(found, out);
    return KILN_OK;
}

void Store::get_counts(uint32_t* out_entities, uint32_t* out_entries) const {
    ReadGuard rg(this);
    const Snapshot* snap = rg.get();
    if (out_entities) *out_entities = snap ? snap->active_entities : 0u;
    if (out_entries) *out_entries = snap ? snap->active_entries : 0u;
}

void Store::set_hook_status(bool eq_installed, bool glider_installed, const char* detail) {
    std::lock_guard<std::mutex> lk(status_mu_);
    equipment_hook_installed_ = eq_installed;
    glider_hook_installed_ = glider_installed;
    if (detail) {
        std::snprintf(detail_, sizeof(detail_), "%s", detail);
    } else {
        detail_[0] = '\0';
    }
}

KilnResult Store::status(KilnVisualsStatus* out) const {
    if (!out || out->size < sizeof(KilnVisualsStatus)) return KILN_ERR_INVALID_ARGUMENT;
    const uint32_t caller_size = out->size;
    std::memset(out, 0, sizeof(KilnVisualsStatus));
    out->size = caller_size;

    get_counts(&out->active_entities, &out->active_entries);
    {
        std::lock_guard<std::mutex> lk(status_mu_);
        out->equipment_hook_installed = equipment_hook_installed_ ? 1u : 0u;
        out->glider_hook_installed = glider_hook_installed_ ? 1u : 0u;
        std::memcpy(out->detail, detail_, sizeof(out->detail));
        out->detail[sizeof(out->detail) - 1] = '\0';
    }
    return KILN_OK;
}

void Store::apply_equipment_visuals(const VisualLayout& layout, const VisualMemOps& mem,
                                  void* out_slots_ptr, uint32_t* in_out_hide_mask,
                                  uint32_t* opt_out_blend_mask, const void* params,
                                  ResolveEquipmentOrigFn call_orig, void* orig_user) const {
    if (!call_orig) return;
    if (!layout.equipment_valid || active_count() == 0 || !mem.copy_in || !mem.copy_out ||
        !mem.current_entity_id || !mem.item_registry_find || !out_slots_ptr || !in_out_hide_mask || !params) {
        call_orig(out_slots_ptr, in_out_hide_mask, opt_out_blend_mask, params, orig_user);
        return;
    }

    const void* ctx = nullptr;
    if (!mem.copy_in(reinterpret_cast<uintptr_t>(params), &ctx, sizeof(ctx), mem.user) || !ctx) {
        call_orig(out_slots_ptr, in_out_hide_mask, opt_out_blend_mask, params, orig_user);
        return;
    }

    uint32_t entity_id = 0;
    if (!mem.current_entity_id(ctx, &entity_id, mem.user) || entity_id == 0) {
        call_orig(out_slots_ptr, in_out_hide_mask, opt_out_blend_mask, params, orig_user);
        return;
    }

    EntityEffective ov{};
    if (!copy_entity_effective(entity_id, &ov) || !ov.has_any_equipment) {
        call_orig(out_slots_ptr, in_out_hide_mask, opt_out_blend_mask, params, orig_user);
        return;
    }

    uint32_t orig_hide_mask = 0;
    if (!mem.copy_in(reinterpret_cast<uintptr_t>(in_out_hide_mask), &orig_hide_mask, sizeof(orig_hide_mask), mem.user)) {
        call_orig(out_slots_ptr, in_out_hide_mask, opt_out_blend_mask, params, orig_user);
        return;
    }
    uint32_t orig_blend_mask = 0;
    if (opt_out_blend_mask &&
        !mem.copy_in(reinterpret_cast<uintptr_t>(opt_out_blend_mask), &orig_blend_mask, sizeof(orig_blend_mask), mem.user)) {
        call_orig(out_slots_ptr, in_out_hide_mask, opt_out_blend_mask, params, orig_user);
        return;
    }

    call_orig(out_slots_ptr, in_out_hide_mask, opt_out_blend_mask, params, orig_user);

    GameVisualSpan span{};
    if (!mem.copy_in(reinterpret_cast<uintptr_t>(out_slots_ptr), &span, sizeof(span), mem.user)) return;
    if (!span.data || span.count < layout.slot_count || layout.slot_count == 0 || layout.slot_count > kMaxEngineVisualSlots) {
        return;
    }

    const void* item_registry = nullptr;
    (void)mem.copy_in(reinterpret_cast<uintptr_t>(params) + layout.item_registry_param_off,
                      &item_registry, sizeof(item_registry), mem.user);

    GameVisualSlot slots[kMaxEngineVisualSlots]{};
    const size_t bytes = static_cast<size_t>(layout.slot_count) * sizeof(GameVisualSlot);
    if (!mem.copy_in(reinterpret_cast<uintptr_t>(span.data), slots, bytes, mem.user)) return;

    bool force_hide_shield = false;
    bool force_hide_main_hand = false;
    bool touched_slots = false;

    for (uint32_t s = 0; s < kVisualEqSlotCount; ++s) {
        if (!ov.has_slot[s]) continue;
        const KilnVisualOverride& o = ov.slots[s];
        const uint32_t idx = layout.visual_slot_indices[s];
        if (idx >= layout.slot_count) continue;
        GameVisualSlot& entry = slots[idx];

        if (s <= KILN_VISUAL_FEET) {
            if (o.mode == KILN_VISUAL_HIDE) {
                std::memset(&entry, 0, sizeof(entry));
                touched_slots = true;
            } else if (o.mode == KILN_VISUAL_ITEM) {
                apply_item_and_dye(o, item_registry, mem, &entry, &touched_slots);
            }
        } else if (s == KILN_VISUAL_SHIELD) {
            if (o.mode == KILN_VISUAL_HIDE) {
                force_hide_shield = true;
            } else if (o.mode == KILN_VISUAL_ITEM) {
                apply_item_and_dye(o, item_registry, mem, &entry, &touched_slots);
            }
        } else if (s == KILN_VISUAL_MAIN_HAND) {
            if (o.mode == KILN_VISUAL_HIDE) {
                force_hide_main_hand = true;
            } else if (o.mode == KILN_VISUAL_ITEM) {
                apply_item_and_dye(o, item_registry, mem, &entry, &touched_slots);
            }
        }
    }

    if (touched_slots) {
        if (!mem.copy_out(reinterpret_cast<uintptr_t>(span.data), slots, bytes, mem.user)) return;
    }

    uint32_t hide = orig_hide_mask;
    uint32_t blend = orig_blend_mask;
    for (uint32_t i = 0; i < layout.slot_count; ++i) {
        const uintptr_t info = reinterpret_cast<uintptr_t>(slots[i].item_info);
        if (!info) continue;
        uint32_t item_hide = 0;
        uint32_t item_blend = 0;
        if (mem.copy_in(info + layout.item_hide_mask_off, &item_hide, sizeof(item_hide), mem.user)) {
            hide |= item_hide;
        }
        if (mem.copy_in(info + layout.item_blend_shape_mask_off, &item_blend, sizeof(item_blend), mem.user)) {
            blend |= item_blend;
        }
    }

    if (force_hide_shield && layout.visual_slot_indices[KILN_VISUAL_SHIELD] < 32) {
        hide |= (1u << layout.visual_slot_indices[KILN_VISUAL_SHIELD]);
    }
    if (force_hide_main_hand && layout.visual_slot_indices[KILN_VISUAL_MAIN_HAND] < 32) {
        hide |= (1u << layout.visual_slot_indices[KILN_VISUAL_MAIN_HAND]);
    }

    (void)mem.copy_out(reinterpret_cast<uintptr_t>(in_out_hide_mask), &hide, sizeof(hide), mem.user);
    if (opt_out_blend_mask) {
        (void)mem.copy_out(reinterpret_cast<uintptr_t>(opt_out_blend_mask), &blend, sizeof(blend), mem.user);
    }
}

void Store::apply_glider_spawn(const VisualLayout& layout, const VisualMemOps& mem,
                               uintptr_t rsi_iter, uintptr_t* in_out_rax_item_info) const {
    if (!layout.glider_valid || active_count() == 0 || !mem.copy_in || !mem.current_entity_id ||
        !mem.item_registry_find || !rsi_iter || !in_out_rax_item_info || !*in_out_rax_item_info) {
        return;
    }

    uint8_t equip_slot = 0;
    if (!mem.copy_in(*in_out_rax_item_info + layout.item_equip_slot_off, &equip_slot, sizeof(equip_slot), mem.user)) {
        return;
    }
    if (equip_slot != layout.glider_equip_slot) return;

    const void* ctx = nullptr;
    if (!mem.copy_in(rsi_iter, &ctx, sizeof(ctx), mem.user) || !ctx) return;

    uint32_t entity_id = 0;
    if (!mem.current_entity_id(ctx, &entity_id, mem.user) || entity_id == 0) return;

    KilnVisualOverride ov{};
    if (!copy_effective_slot(entity_id, KILN_VISUAL_GLIDER, &ov)) return;
    if (ov.mode != KILN_VISUAL_ITEM || ov.item_id == 0) return;

    const void* item_registry = nullptr;
    if (!mem.copy_in(rsi_iter + layout.spawn_item_registry_off, &item_registry, sizeof(item_registry), mem.user) ||
        !item_registry) {
        return;
    }

    const void* sub_info = nullptr;
    if (!mem.item_registry_find(ov.item_id, item_registry, &sub_info, mem.user) || !sub_info) return;

    uint64_t placed_guid[2]{};
    if (!mem.copy_in(reinterpret_cast<uintptr_t>(sub_info) + layout.item_placed_entity_off,
                     placed_guid, sizeof(placed_guid), mem.user)) {
        return;
    }
    if (placed_guid[0] == 0 && placed_guid[1] == 0) return;

    *in_out_rax_item_info = reinterpret_cast<uintptr_t>(sub_info);
}

void Store::copy_equipment_entities(std::vector<EntityEffective>* out) const {
    out->clear();
    ReadGuard rg(this);
    const Snapshot* snap = rg.get();
    if (!snap || snap->entities.empty()) return;
    out->reserve(snap->entities.size());
    for (const EntityEffective& e : snap->entities) {
        if (e.has_any_equipment) out->push_back(e);
    }
}

bool VisualGuid::operator==(const VisualGuid& o) const {
    return std::memcmp(b, o.b, sizeof(b)) == 0;
}

namespace {

bool inv_slot_has_item(const VisualLayout& layout, const EntityVisualOps& ops, uintptr_t inv_slot_addr) {
    if (!ops.read_inventory || !ops.copy_in || layout.inv_slot_stride == 0 || layout.inv_slot_count == 0) return false;
    uint32_t inv_entity = 0;
    uint8_t slot_index = 0;
    if (!ops.copy_in(inv_slot_addr + layout.slot_id_entity_off, &inv_entity, sizeof(inv_entity), ops.user)) return false;
    if (!ops.copy_in(inv_slot_addr + layout.slot_id_index_off, &slot_index, sizeof(slot_index), ops.user)) return false;
    if (inv_entity == 0 || slot_index >= layout.inv_slot_count) return false;

    uint32_t inv_sz = 0;
    const void* inv = ops.read_inventory(inv_entity, &inv_sz, ops.user);
    if (!inv || inv_sz < layout.inv_size) return false;

    const uintptr_t stack_addr = reinterpret_cast<uintptr_t>(inv) + layout.inv_slots_off +
                                 static_cast<uintptr_t>(slot_index) * layout.inv_slot_stride + layout.inv_slot_id_off;
    uint32_t item_id = 0;
    if (!ops.copy_in(stack_addr, &item_id, sizeof(item_id), ops.user)) return false;
    return item_id != 0;
}

bool holder_has_real_item(const VisualLayout& layout, const EntityVisualOps& ops, uint32_t holder_id, uint32_t slot) {
    if (!layout.slot_selection_valid || !ops.read_slot_selection || !ops.copy_in) return false;
    uint32_t sel_sz = 0;
    const void* sel = ops.read_slot_selection(holder_id, &sel_sz, ops.user);
    if (!sel || sel_sz < layout.slot_sel_size) return false;
    const uintptr_t base = reinterpret_cast<uintptr_t>(sel);

    if (slot == KILN_VISUAL_MAIN_HAND) {
        uint32_t item_id = 0;
        if (!ops.copy_in(base + layout.slot_sel_action_item_id_off, &item_id, sizeof(item_id), ops.user)) return false;
        return item_id != 0;
    }
    if (slot == KILN_VISUAL_SHIELD) {
        return inv_slot_has_item(layout, ops, base + layout.slot_sel_shield_off);
    }
    if (slot <= KILN_VISUAL_FEET) {
        return inv_slot_has_item(layout, ops, base + layout.slot_sel_vanity_off[slot]) ||
               inv_slot_has_item(layout, ops, base + layout.slot_sel_armour_off[slot]);
    }
    return false;
}

bool is_owned_visual_alive(const VisualLayout& layout, const EntityVisualOps& ops, uint32_t visual_id, uint32_t holder_id) {
    if (visual_id == 0 || !ops.read_despawn_link || !ops.copy_in) return false;
    uint32_t sz = 0;
    const void* dl = ops.read_despawn_link(visual_id, &sz, ops.user);
    if (!dl || sz < layout.despawn_link_parent_off + sizeof(uint32_t)) return false;
    uint32_t parent = 0;
    if (!ops.copy_in(reinterpret_cast<uintptr_t>(dl) + layout.despawn_link_parent_off, &parent, sizeof(parent), ops.user)) {
        return false;
    }
    return parent == holder_id;
}

} // namespace

void EntityVisualTracker::reset() {
    tracked_.clear();
    scratch_entities_.clear();
    last_session_ = 0;
    step_ = 0;
}

uint32_t EntityVisualTracker::spawned_entity_for(uint32_t holder_id, uint32_t slot) const {
    auto it = tracked_.find(TrackedKey{holder_id, slot});
    return it != tracked_.end() ? it->second.spawned_id : 0u;
}

void EntityVisualTracker::reconcile(const Store& store, const VisualLayout& layout, const EntityVisualOps& ops,
                                    const void* item_registry, uint64_t world_session) {
    if (world_session != last_session_) {
        tracked_.clear();
        last_session_ = world_session;
        step_ = 0;
    }
    ++step_;

    if (store.active_count() == 0 && tracked_.empty()) return;
    if (!layout.entity_visuals_valid || !item_registry || !ops.copy_in || !ops.item_registry_find ||
        !ops.read_ag_slots || !ops.read_despawn_link || !ops.create_visual_entity || !ops.destroy_visual_entity) {
        return;
    }

    store.copy_equipment_entities(&scratch_entities_);

    std::unordered_map<TrackedKey, DesiredVisual, TrackedKeyHash> desired;
    for (const EntityEffective& e : scratch_entities_) {
        const uint32_t holder = e.entity_id;

        // Entities carrying both Equipment and PlayerState are handled natively by the game's equipment_visuals.
        uint32_t eq_sz = 0;
        uint32_t ps_sz = 0;
        const bool has_equipment = ops.read_equipment && ops.read_equipment(holder, &eq_sz, ops.user) != nullptr;
        const bool has_player_state = ops.read_player_state && ops.read_player_state(holder, &ps_sz, ops.user) != nullptr;
        if (has_equipment && has_player_state) continue;

        // Require ServerAnimationGraphSlotComponent so the entity exists and exposes bone attachment slots.
        uint32_t ag_sz = 0;
        if (!ops.read_ag_slots(holder, &ag_sz, ops.user)) continue;

        // Respect Hide.isHidden when present on the holder.
        if (layout.hide_valid && ops.read_hide) {
            uint32_t hide_sz = 0;
            const void* hide_ptr = ops.read_hide(holder, &hide_sz, ops.user);
            if (hide_ptr && hide_sz >= layout.hide_is_hidden_off + sizeof(uint8_t)) {
                uint8_t hidden = 0;
                if (ops.copy_in(reinterpret_cast<uintptr_t>(hide_ptr) + layout.hide_is_hidden_off,
                                &hidden, sizeof(hidden), ops.user) && hidden != 0) {
                    continue;
                }
            }
        }

        for (uint32_t s = 0; s < kVisualEqSlotCount; ++s) {
            if (!e.has_slot[s]) continue;
            const KilnVisualOverride& ov = e.slots[s];
            if ((ov.flags & KILN_VISUAL_FLAG_LOCAL_PREVIEW) != 0) continue;
            if (ov.mode != KILN_VISUAL_ITEM || ov.item_id == 0) continue;
            if ((ov.flags & KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY) == 0 &&
                !holder_has_real_item(layout, ops, holder, s)) {
                continue;
            }

            const void* item_info = nullptr;
            if (!ops.item_registry_find(ov.item_id, item_registry, &item_info, ops.user) || !item_info) continue;

            uint8_t equip_slot = 0;
            if (!ops.copy_in(reinterpret_cast<uintptr_t>(item_info) + layout.item_equip_slot_off,
                             &equip_slot, sizeof(equip_slot), ops.user)) {
                continue;
            }
            // Reject EquipmentSlotType::Invalid (0) so saveable non-equipment world props are never spawned.
            if (equip_slot == layout.invalid_equip_slot) continue;

            VisualGuid guid{};
            if (!ops.copy_in(reinterpret_cast<uintptr_t>(item_info) + layout.item_visual_entity_off,
                             guid.b, sizeof(guid.b), ops.user)) {
                continue;
            }
            if (guid.is_zero()) continue;

            desired[TrackedKey{holder, s}] = DesiredVisual{ov.item_id, guid};
        }
    }

    // Pass 1: clean up removed/replaced visual entities and verify liveness of existing ones.
    for (auto it = tracked_.begin(); it != tracked_.end();) {
        const TrackedKey key = it->first;
        TrackedVisual& rec = it->second;
        auto dit = desired.find(key);
        // A refused destroy (the job's command buffer is full) keeps the record so the destroy is retried next step,
        // as the game's own equipment_visuals keeps its cached id; dropping it would orphan the entity on the holder.
        if (dit == desired.end()) {
            if (rec.spawned_id != 0 &&
                (step_ <= rec.created_step + 1 || is_owned_visual_alive(layout, ops, rec.spawned_id, key.holder_id)) &&
                !ops.destroy_visual_entity(key.holder_id, rec.spawned_id, ops.user)) {
                ++it;
                continue;
            }
            it = tracked_.erase(it);
            continue;
        }

        const DesiredVisual& want = dit->second;
        if (rec.guid != want.guid) {
            if (rec.spawned_id != 0 &&
                (step_ <= rec.created_step + 1 || is_owned_visual_alive(layout, ops, rec.spawned_id, key.holder_id)) &&
                !ops.destroy_visual_entity(key.holder_id, rec.spawned_id, ops.user)) {
                // Keep the old entity tracked (pass 2 skips it): no second weapon until its destroy is queued.
                ++it;
                continue;
            }
            rec = TrackedVisual{};
            rec.item_id = want.item_id;
            rec.guid = want.guid;
        } else {
            rec.item_id = want.item_id;
            if (!rec.failed && rec.spawned_id != 0 && step_ > rec.created_step) {
                if (is_owned_visual_alive(layout, ops, rec.spawned_id, key.holder_id)) {
                    rec.seen_alive = true;
                } else if (rec.seen_alive) {
                    rec.spawned_id = 0;
                    rec.seen_alive = false;
                    if (rec.attempts >= kMaxSpawnAttempts) rec.failed = true;
                } else if (step_ >= rec.created_step + 2) {
                    // Never materialized in the ECS (unknown template or engine refusal): stop retrying.
                    rec.spawned_id = 0;
                    rec.failed = true;
                }
            }
        }
        ++it;
    }

    // Pass 2: spawn missing visual entities.
    for (const auto& [key, want] : desired) {
        TrackedVisual& rec = tracked_[key];
        if (rec.spawned_id != 0 || rec.failed) continue;
        if (rec.attempts >= kMaxSpawnAttempts) {
            rec.failed = true;
            continue;
        }
        ++rec.attempts;
        rec.item_id = want.item_id;
        rec.guid = want.guid;
        const uint32_t new_id = ops.create_visual_entity(key.holder_id, want.guid, ops.user);
        if (new_id != 0) {
            rec.spawned_id = new_id;
            rec.created_step = step_;
            rec.seen_alive = false;
        } else if (rec.attempts >= kMaxSpawnAttempts) {
            rec.failed = true;
        }
    }
}

} // namespace kvis
