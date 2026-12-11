// SPDX-License-Identifier: MIT
// kiln.combat.modattr's item bonuses (lane modattr-equip, 0.2.0-dev.32.37), the portable core: no Windows headers;
// tests/modattr_equip_test.cpp runs it on the host (ASan+UBSan, TSan). The glue is modattr.cpp; the ABI kiln_combat_modattr.h.
//
// A mod attribute's bonus on an item is data, like the game's own config bonuses: an item carries (attribute id, value)
// pairs, and whoever has the item active gets their sum, exactly while the game's equipment program runs for it. The game
// decides that in `equipment_impacts` (server 27235125 `0x149cd0`, evidence /dev32/out/modattr-equip/RE.md): every step,
// for every player, it fills the 11 slots of `Equipment.equipmentImpacts` (ImpactEquippedItems: MainHand, Shield, the five
// armour pieces, two rings, Arrow, Spell), each with the item whose impact entity it runs (`itemInstance.itemId`, and
// `entityId` nonzero while that entity is there), after its own rules: the hand holds the action item or the selected
// action bar slot's; ammunition counts only while the weapon in hand takes it; a broken item, one the player lacks the
// permission or the DLC for, one its water usability refuses where the player is, and a slot another item disables
// (a two-handed weapon's shield) are left out. So the applier reads exactly those pairs and needs none of the rules.
//
// The table: each owner's bonuses (a mod's gear blocks under its owner, the items registry under owner 0), summed per
// (item, attribute) into one sorted list the applier reads. The applier: per holder (a player entity) the active item of
// each slot, read once per step between steps; only when those, the table, the attribute definitions or the entity's row
// moved does it sum the bonuses (in the store's fixed point, so the order of items never matters) and set the entity's
// equipment layer whole (modattr_core.h equip_set). Nothing is persisted: the layer is derived, and a world, a join or a
// clear derives it again.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <mutex>
#include <tuple>
#include <vector>

#include "modattr_core.h"

namespace kc::modattr::equip {

constexpr uint32_t kSlots = 11;  // keen::ImpactEquippedItems::Count; kiln-game-value: kept: KILN_MODATTR_SLOTS, the ABI array length (the build's own count is reflected: Layout.count, the first 11 are read)

// Where Equipment.equipmentImpacts keeps each slot's item and impact entity: reflected per build at on_ready (modattr.cpp,
// kiln.types: Equipment.equipmentImpacts, ItemImpact.itemInstance.itemId, ItemImpact.entityId). These defaults are the host
// tests' (server 27235125's reflection: sigdb/types/server/41bef056...json).
struct Layout {
    uint32_t impacts = 8, stride = 72, count = kSlots, item = 8, entity = 20;  // kiln-game-value: kiln.types keen::ecs::Equipment / ItemImpact (modattr.cpp reflect_equipment; these are the host tests' defaults)
    bool ok() const { return stride >= 8 && count > 0 && item + 4 <= stride && entity + 4 <= stride && item != entity; }
};

// The active item of each impact slot of one Equipment component (`eq`, `size` bytes; null: none): its item id while the game
// runs the item's impact (entityId nonzero), else 0. Slots past the component's bytes or past kSlots read 0.
inline void read_active(const uint8_t* eq, uint64_t size, const Layout& l, uint32_t out[kSlots]) {
    for (uint32_t i = 0; i < kSlots; ++i) out[i] = 0;
    if (!eq || !l.ok()) return;
    const uint32_t n = l.count < kSlots ? l.count : kSlots;
    for (uint32_t i = 0; i < n; ++i) {
        const uint64_t at = static_cast<uint64_t>(l.impacts) + static_cast<uint64_t>(i) * l.stride;
        if (at + l.stride > size) break;
        uint32_t item = 0, entity = 0;
        std::memcpy(&item, eq + at + l.item, 4);
        std::memcpy(&entity, eq + at + l.entity, 4);
        out[i] = entity ? item : 0;
    }
}

struct Bonus {
    uint32_t item = 0, attribute = 0;
    double value = 0;
};

// The item bonus table. put/clear/publish on the tick thread; of() on the tick thread after publish; copy() on any thread.
class Items {
public:
    static constexpr size_t kMaxEntries = 1u << 20;  // owner layers' entries, every owner together (16 MB of map at most)

    // owner's bonus `attribute` on `item` becomes `value` (0 removes it). false: a value that is no finite number, item or
    // attribute 0, or the table is full (kMaxEntries); nothing changed then.
    bool put(uint64_t owner, uint32_t item, uint32_t attribute, double value) {
        if (!item || !attribute || !std::isfinite(value)) return false;
        const auto k = std::make_tuple(owner, item, attribute);
        const auto it = layers_.find(k);
        if (value == 0) {
            if (it == layers_.end()) return true;
            layers_.erase(it);
            dirty_ = true;
            return true;
        }
        if (it != layers_.end()) {
            if (it->second != value) it->second = value, dirty_ = true;
            return true;
        }
        if (layers_.size() >= kMaxEntries) return false;
        layers_.emplace(k, value);
        dirty_ = true;
        return true;
    }
    // Every bonus of `owner` goes (its mod unloads; the registry's at a world's end).
    void clear(uint64_t owner) {
        auto it = layers_.lower_bound(std::make_tuple(owner, 0u, 0u));
        while (it != layers_.end() && std::get<0>(it->first) == owner) it = layers_.erase(it), dirty_ = true;
    }
    bool dirty() const { return dirty_; }
    // The sum per (item, attribute) over owners, sorted, zero sums left out (summed in the store's fixed point: exact, and
    // the same whatever order owners came in); the generation moves when the sum does. Allocates (tick, after changes).
    void publish() {
        if (!dirty_) return;
        dirty_ = false;
        std::map<std::pair<uint32_t, uint32_t>, int64_t> sum;
        for (const auto& [k, v] : layers_) {
            int64_t& q = sum[{std::get<1>(k), std::get<2>(k)}];
            q = q_add(q, q_of(v));
        }
        std::vector<Bonus> next;
        next.reserve(sum.size());
        for (const auto& [k, q] : sum)
            if (q) next.push_back(Bonus{k.first, k.second, of_q(q)});
        std::lock_guard g(mu_);
        if (next.size() == sum_.size() &&
            std::equal(next.begin(), next.end(), sum_.begin(), [](const Bonus& a, const Bonus& b) {
                return a.item == b.item && a.attribute == b.attribute && a.value == b.value;
            }))
            return;  // owners moved, the sum did not
        sum_.swap(next);
        gen_.fetch_add(1, std::memory_order_release);
    }
    uint64_t generation() const { return gen_.load(std::memory_order_acquire); }
    size_t entries() const { return layers_.size(); }
    // The published bonuses of `item` (tick thread): a range of the sorted sum.
    std::pair<const Bonus*, const Bonus*> of(uint32_t item) const {
        const Bonus* b = sum_.data();
        const Bonus* e = b + sum_.size();
        const Bonus* lo = std::lower_bound(b, e, item, [](const Bonus& x, uint32_t i) { return x.item < i; });
        const Bonus* hi = lo;
        while (hi != e && hi->item == item) ++hi;
        return {lo, hi};
    }
    // Any thread: the published bonuses of `item` (0: every item's), at most `cap` into `out` (may be null); returns how many
    // there are. *gen (may be null) the generation they are of.
    uint32_t copy(uint32_t item, Bonus* out, uint32_t cap, uint64_t* gen) const {
        std::lock_guard g(mu_);
        if (gen) *gen = gen_.load(std::memory_order_relaxed);
        uint32_t n = 0;
        for (const Bonus& b : sum_) {
            if (item && b.item != item) continue;
            if (out && n < cap) out[n] = b;
            ++n;
        }
        return n;
    }
    // Any thread: how many items carry a bonus now (published).
    uint32_t items() const {
        std::lock_guard g(mu_);
        uint32_t n = 0;
        for (size_t i = 0; i < sum_.size(); ++i) n += i == 0 || sum_[i].item != sum_[i - 1].item;
        return n;
    }

private:
    std::map<std::tuple<uint64_t, uint32_t, uint32_t>, double> layers_;  // tick
    bool dirty_ = false;                                                  // tick
    std::vector<Bonus> sum_;  // written on the tick under mu_; the tick reads it without (it is the only writer)
    mutable std::mutex mu_;
    std::atomic<uint64_t> gen_{0};
};

// What one holder had applied.
struct Holder {
    uint32_t entity = 0;
    uint32_t items[kSlots] = {};
    uint64_t items_gen = 0;        // the table's generation it was computed from
    const Table* table = nullptr;  // the attribute definitions it was computed under
    uint64_t row_gen = 0;          // the entity's row generation after the set (0: no row)
    uint64_t step = 0;             // the step it was applied at
    bool set = false;              // applied since the last forget
    bool nonzero = false;          // the last set held something
};

// The per-holder applier (tick thread, between steps).
class Applier {
public:
    // One holder's equipment as read now: when its items, the table, the definitions or its row moved since its last set,
    // the sum of its active items' bonuses becomes its equipment layer. true: a set was made (false: nothing moved, or the
    // store refused it: refused() counts that, and the next step tries again).
    bool update(const Table& t, Store& s, const Items& it, uint32_t entity, const uint32_t items[kSlots], uint64_t step) {
        if (!entity) return false;
        Holder& h = holder(entity);
        const Row* r = s.find(entity);
        const uint64_t rg = r ? r->gen.load(std::memory_order_acquire) : 0;
        const uint64_t ig = it.generation();
        if (h.set && h.items_gen == ig && h.table == &t && h.row_gen == rg && std::memcmp(h.items, items, sizeof h.items) == 0)
            return false;
        const uint32_t n = t.count;
        std::memset(target_, 0, sizeof(int64_t) * 3 * n);
        bool any = false;
        for (uint32_t k = 0; k < kSlots; ++k) {
            if (!items[k]) continue;
            const auto [b, e] = it.of(items[k]);
            for (const Bonus* x = b; x != e; ++x) {
                uint32_t index = 0, slot = 0;
                if (!t.find(x->attribute, &index, &slot) || index >= n) continue;  // not defined (yet): nothing
                int64_t& q = target_[index][qslot(slot)];
                q = q_add(q, q_of(x->value));
                any = true;
            }
        }
        uint64_t g = 0;
        if (!equip_set(t, s, entity, target_, n, &g)) {
            ++refused_;
            h.set = false;
            return false;
        }
        std::memcpy(h.items, items, sizeof h.items);
        h.items_gen = ig, h.table = &t, h.row_gen = g, h.step = step, h.set = true;
        if (any != h.nonzero) nonzero_ += any ? 1 : -1;
        h.nonzero = any;
        ++applied_;
        return true;
    }
    // A player left: what was applied for the id is forgotten (the store clears its row; whoever has the id next is
    // computed afresh).
    void forget(uint32_t entity) {
        for (Holder& h : holders_)
            if (h.entity == entity) {
                if (h.nonzero) --nonzero_;
                h = Holder{entity};
            }
    }
    // The world closed (the store was reset): every holder is forgotten.
    void reset() {
        holders_.clear();
        nonzero_ = 0;
    }
    const Holder* find(uint32_t entity) const {
        for (const Holder& h : holders_)
            if (h.entity == entity) return &h;
        return nullptr;
    }
    // Holders whose last set held something: while there are none and no item carries a bonus, a step has nothing to do.
    uint32_t nonzero() const { return nonzero_; }
    uint64_t applied() const { return applied_; }
    uint64_t refused() const { return refused_; }
    size_t holders() const { return holders_.size(); }

private:
    Holder& holder(uint32_t entity) {
        for (Holder& h : holders_)
            if (h.entity == entity) return h;
        holders_.push_back(Holder{entity});
        return holders_.back();
    }
    std::vector<Holder> holders_;  // players and the few other holders: linear search
    uint32_t nonzero_ = 0;
    uint64_t applied_ = 0, refused_ = 0;
    int64_t target_[kMax][3] = {};  // scratch (6 KB)
};

}  // namespace kc::modattr::equip
