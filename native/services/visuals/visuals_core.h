// SPDX-License-Identifier: MIT
#ifndef KILN_VISUALS_CORE_H
#define KILN_VISUALS_CORE_H

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "services/kiln_visuals.h"

namespace kvis {

constexpr uint32_t kAllVisualFlags =
    KILN_VISUAL_FLAG_APPLY_WHEN_EMPTY | KILN_VISUAL_FLAG_OVERRIDE_DYE |
    KILN_VISUAL_FLAG_CLEAR_DYE | KILN_VISUAL_FLAG_PRESERVE_ANIM_SETS |
    KILN_VISUAL_FLAG_LOCAL_PREVIEW;

constexpr uint32_t kVisualEqSlotCount = KILN_VISUAL_MAIN_HAND + 1; // 0..6 (Head..MainHand)
constexpr uint32_t kMaxEngineVisualSlots = 32;                    // defensive cap over engine Count (24)

// Dynamic engine offsets and enum indices resolved from sigdb + kiln.types at on_ready.
struct VisualLayout {
    bool     equipment_valid = false;
    bool     glider_valid = false;
    uint32_t item_registry_param_off = 0;                   // ResolveParams.itemRegistry
    uint32_t spawn_item_registry_off = 0;                   // ResolveSpawnEntity Iter -> ItemRegistry*
    uint32_t slot_count = 0;                                // keen::VisualEquippedItems::Count (24)
    uint32_t visual_slot_indices[kVisualEqSlotCount]{};     // [0..6] -> engine VisualEquippedItems index
    uint32_t item_equip_slot_off = 0;                       // keen::ItemInfo.equipment.slot
    uint32_t item_hide_mask_off = 0;                        // keen::ItemInfo.equipment.hideMask
    uint32_t item_blend_shape_mask_off = 0;                 // keen::ItemInfo.equipment.blendShapeMask
    uint32_t item_placed_entity_off = 0;                    // keen::ItemInfo.equipment.placedEntity
    uint8_t  glider_equip_slot = 0;                         // keen::EquipmentSlotType::Glider
};

// Engine ResolvedVisualSlot (48 bytes; flat fields avoid ItemInstanceInfo 8-byte tail padding).
struct GameVisualSlot {
    uint64_t    slot_id;
    uint32_t    item_id;
    uint32_t    pide;
    uint32_t    state_mask;
    uint32_t    dye_palette_item_id;
    const void* item_info;
    const void* dye_item_info;
    uint64_t    reserved;
};
// kiln-game-value: sigdb @visuals/ResolveEquipmentVisuals.contract (48-byte entry stride 3*16) checked with kiln.types keen::ItemInstanceInfo
static_assert(sizeof(GameVisualSlot) == 48, "GameVisualSlot must match engine 48-byte stride");
// kiln-game-value: kiln.types keen::ItemInstanceInfo.itemId (verified at on_ready against ItemInstanceInfo size/offset)
static_assert(offsetof(GameVisualSlot, item_id) == 8, "item_id at +8");
// kiln-game-value: sigdb @visuals/ResolveEquipmentVisuals.contract (dye_palette_item_id at rsp+0x44 after 20-byte ItemInstanceInfo)
static_assert(offsetof(GameVisualSlot, dye_palette_item_id) == 20, "dye_palette_item_id at +20");
// kiln-game-value: sigdb @visuals/ResolveEquipmentVisuals.contract (item_info stored at rsp+0x48 -> slot+0x18)
static_assert(offsetof(GameVisualSlot, item_info) == 24, "item_info at +24");
// kiln-game-value: sigdb @visuals/ResolveEquipmentVisuals.contract (dye_item_info stored at rsp+0x50 -> xmm7 -> slot+0x20)
static_assert(offsetof(GameVisualSlot, dye_item_info) == 32, "dye_item_info at +32");

struct GameVisualSpan {
    GameVisualSlot* data;
    uint64_t        count;
};
// kiln-game-value: sigdb @visuals/ResolveEquipmentVisuals.contract (Span<ResolvedVisualSlot> { data*, u64 count })
static_assert(sizeof(GameVisualSpan) == 16, "GameVisualSpan must match engine Span");

// Guarded memory access and game calls (SEH on Windows, checked stubs in host unit tests).
struct VisualMemOps {
    bool (*copy_in)(uintptr_t addr, void* dst, size_t n, void* user) = nullptr;
    bool (*copy_out)(uintptr_t addr, const void* src, size_t n, void* user) = nullptr;
    bool (*current_entity_id)(const void* ctx, uint32_t* out_id, void* user) = nullptr;
    bool (*item_registry_find)(uint32_t item_id, const void* registry, const void** out_info, void* user) = nullptr;
    void* user = nullptr;
};

using ResolveEquipmentOrigFn = void (*)(void* out_slots, uint32_t* in_out_hide_mask,
                                        uint32_t* opt_out_blend_mask, const void* params, void* user);

struct EntityEffective {
    uint32_t           entity_id = 0;
    uint8_t            has_slot[KILN_VISUAL_SLOT_COUNT]{};
    bool               has_any_equipment = false;
    KilnVisualOverride slots[KILN_VISUAL_SLOT_COUNT]{};
};

struct Snapshot {
    uint32_t                   active_entities = 0;
    uint32_t                   active_entries = 0;
    std::vector<EntityEffective> entities; // sorted by entity_id

    const EntityEffective* find(uint32_t entity_id) const;
};

struct RawEntryKey {
    KilnOwner owner = 0;
    uint32_t  entity_id = 0;
    uint32_t  slot = 0;
    bool      local_preview = false;

    bool operator==(const RawEntryKey& o) const {
        return owner == o.owner && entity_id == o.entity_id && slot == o.slot && local_preview == o.local_preview;
    }
};

struct RawEntryKeyHash {
    size_t operator()(const RawEntryKey& k) const noexcept;
};

struct RawEntryValue {
    KilnVisualOverride data{};
};

// Compares candidate winning override A against current best B.
// Precedence: LOCAL_PREVIEW layer > higher priority > higher owner (deterministic tiebreak).
bool wins_over(KilnOwner owner_a, const KilnVisualOverride& a, KilnOwner owner_b, const KilnVisualOverride& b);

struct EquipmentPending {
    bool            active = false;
    EntityEffective ov{};
    uint32_t        orig_hide_mask = 0;
    uint32_t        orig_blend_mask = 0;
};

class Store {
public:
    Store();
    ~Store();
    Store(const Store&) = delete;
    Store& operator=(const Store&) = delete;

    KilnResult set(KilnOwner owner, const KilnVisualOverride* entry);
    KilnResult set_batch(KilnOwner owner, const KilnVisualOverride* entries, uint32_t count);
    KilnResult clear_slot(KilnOwner owner, uint32_t entity_id, uint32_t slot, uint32_t flags);
    KilnResult clear_entity(KilnOwner owner, uint32_t entity_id, uint32_t flags);
    KilnResult clear_owner(KilnOwner owner);
    void       retire_owner(KilnOwner owner);
    void       reset_all();

    KilnResult get_effective(uint32_t entity_id, uint32_t slot, KilnVisualOverride* out) const;
    void       get_counts(uint32_t* out_entities, uint32_t* out_entries) const;
    uint32_t   active_count() const { return active_count_.load(std::memory_order_acquire); }

    void       set_hook_status(bool eq_installed, bool glider_installed, const char* detail);
    KilnResult status(KilnVisualsStatus* out) const;

    bool prepare_equipment_visuals(const VisualLayout& layout, const VisualMemOps& mem,
                                   void* out_slots_ptr, uint32_t* in_out_hide_mask,
                                   uint32_t* opt_out_blend_mask, const void* params,
                                   EquipmentPending* out_pending) const;

    void finish_equipment_visuals(const VisualLayout& layout, const VisualMemOps& mem,
                                  void* out_slots_ptr, uint32_t* in_out_hide_mask,
                                  uint32_t* opt_out_blend_mask, const void* params,
                                  const EquipmentPending& pending) const;

    void apply_equipment_visuals(const VisualLayout& layout, const VisualMemOps& mem,
                                 void* out_slots_ptr, uint32_t* in_out_hide_mask,
                                 uint32_t* opt_out_blend_mask, const void* params,
                                 ResolveEquipmentOrigFn call_orig, void* orig_user) const;

    void apply_glider_spawn(const VisualLayout& layout, const VisualMemOps& mem,
                            uintptr_t rsi_iter, uintptr_t* in_out_rax_item_info) const;

private:
    static constexpr uint32_t kHazardSlots = 256;

    class ReadGuard {
    public:
        explicit ReadGuard(const Store* s);
        ~ReadGuard();
        ReadGuard(const ReadGuard&) = delete;
        ReadGuard& operator=(const ReadGuard&) = delete;
        const Snapshot* get() const { return snap_; }
    private:
        const Store*    store_ = nullptr;
        const Snapshot* snap_ = nullptr;
        uint32_t        slot_ = 0;
    };

    void rebuild_and_publish_locked();
    void reclaim_retired_locked();
    bool copy_entity_effective(uint32_t entity_id, EntityEffective* out) const;
    bool copy_effective_slot(uint32_t entity_id, uint32_t slot, KilnVisualOverride* out) const;

    mutable std::mutex                                              mu_;
    std::unordered_map<RawEntryKey, RawEntryValue, RawEntryKeyHash> entries_;
    std::unordered_set<KilnOwner>                                   retired_owners_;
    std::vector<const Snapshot*>                                    retired_;

    std::atomic<const Snapshot*>      snapshot_{nullptr};
    std::atomic<uint32_t>             active_count_{0};
    mutable std::atomic<uintptr_t>    hazards_[kHazardSlots]{};
    mutable std::atomic<uint32_t>     hazard_cursor_{0};

    mutable std::mutex status_mu_;
    bool               equipment_hook_installed_ = false;
    bool               glider_hook_installed_ = false;
    char               detail_[128]{};
};

} // namespace kvis

#endif // KILN_VISUALS_CORE_H
