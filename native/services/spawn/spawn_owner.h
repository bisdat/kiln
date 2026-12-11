// SPDX-License-Identifier: MIT
// kiln.spawn deterministic spawn-ownership graph (Ask 1: broken ImpactHierarchy actor spawns like thrown totems,
// Impact VM spawns with unconnected out-args, Buff/Skill/Weapon/Gem child spawns, and multi-hop parent resolution).
// Pure C++ and one leaf mutex; nothing here touches game memory or platform APIs directly.
// Host-tested: tests/spawn_owner_test.cpp.
#pragma once
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

#include "kiln_api.h"
#include "services/kiln_spawn.h"

namespace kspawn::owner {

constexpr size_t kMaxRecords = 65536;
constexpr size_t kMaxPendingEvents = 8192;
constexpr int kMaxChainHops = 16;
constexpr uint32_t kPlayerMax = 1023u;

// FNV-1a-32("keen::ecs::<Component>") hashes verified against sigdb type snapshots.
constexpr uint32_t kCompImpact = 0xD6086B0Du;             // keen::ecs::Impact (24 B)
constexpr uint32_t kCompImpactHierarchy = 0xCD3947E0u;    // keen::ecs::ImpactHierarchy (16 B)
constexpr uint32_t kCompDespawnLink = 0x7A10128Fu;        // keen::ecs::DespawnLink (8 B)
constexpr uint32_t kCompOwnerRelationship = 0xD7361788u;  // keen::ecs::OwnerRelationship (4 B)
constexpr uint32_t kCompWeaponReference = 0xEC39B114u;    // keen::ecs::WeaponReference (8 B)
constexpr uint32_t kCompImpactItemConfig = 0x4006F1F8u;   // keen::ecs::ImpactItemConfig (44 B)
constexpr uint32_t kCompSkillId = 0x3337A09Cu;            // keen::ecs::SkillIdComponent (4 B)

inline bool is_player(uint32_t id) { return id >= 1u && id <= kPlayerMax; }

inline bool zero_guid(const KilnGuid& g) {
    uint8_t acc = 0;
    for (uint8_t b : g.b) acc |= b;
    return acc == 0;
}

inline bool same_guid(const KilnGuid& a, const KilnGuid& b) { return std::memcmp(a.b, b.b, 16) == 0; }

// Exact layout of the engine's SpawnComponent element in CreateEntitySpec.
struct RawComp {
    uint32_t hash;
    uint32_t flags;
    const void* data;
    uint64_t size;
};

struct ParsedComps {
    uint32_t parent_impact = 0;
    uint32_t root_impact = 0;
    uint32_t weapon_pide = 0;
    uint32_t despawn_parent = 0;
    uint32_t owner_rel = 0;
    uint32_t weapon_entity = 0;
    uint32_t weapon_owner = 0;
    uint32_t used_item = 0;
    uint32_t ammo_item = 0;
    uint32_t used_perk = 0;
    uint32_t skill_id = 0;
    uint32_t impact_program_id = 0;
    uint32_t self_impact_id = 0;

    bool has_owner_signal() const {
        return parent_impact || root_impact || despawn_parent || owner_rel || weapon_entity || weapon_owner ||
               used_item || ammo_item || used_perk || skill_id || impact_program_id || self_impact_id;
    }
};

template <typename T>
inline T copy_le(const void* p, size_t off) {
    T v{};
    std::memcpy(&v, static_cast<const uint8_t*>(p) + off, sizeof(T));
    return v;
}

inline void parse_single_comp(uint32_t hash, const void* data, uint64_t size, ParsedComps* out) {
    if (!data) return;
    switch (hash) {
        case kCompImpactHierarchy:
            if (size >= 16) {
                out->parent_impact = copy_le<uint32_t>(data, 0);
                out->root_impact = copy_le<uint32_t>(data, 4);
                out->weapon_pide = copy_le<uint32_t>(data, 8);
            }
            break;
        case kCompDespawnLink:
            if (size >= 4) out->despawn_parent = copy_le<uint32_t>(data, 0);
            break;
        case kCompOwnerRelationship:
            if (size >= 4) out->owner_rel = copy_le<uint32_t>(data, 0);
            break;
        case kCompWeaponReference:
            if (size >= 8) {
                out->weapon_entity = copy_le<uint32_t>(data, 0);
                out->weapon_owner = copy_le<uint32_t>(data, 4);
            }
            break;
        case kCompImpactItemConfig:
            if (size >= 44) {
                out->used_item = copy_le<uint32_t>(data, 8);
                out->ammo_item = copy_le<uint32_t>(data, 28);
                out->used_perk = copy_le<uint32_t>(data, 40);
            }
            break;
        case kCompSkillId:
            if (size >= 4) out->skill_id = copy_le<uint32_t>(data, 0);
            break;
        case kCompImpact:
            if (size >= 24) {
                out->impact_program_id = copy_le<uint32_t>(data, 16);
                out->self_impact_id = copy_le<uint32_t>(data, 20);
            }
            break;
        default:
            break;
    }
}

inline ParsedComps parse_comps(const RawComp* comps, uint64_t count) {
    ParsedComps out;
    if (!comps || count == 0) return out;
    const uint64_t n = std::min<uint64_t>(count, 256);
    for (uint64_t i = 0; i < n; ++i) {
        parse_single_comp(comps[i].hash, comps[i].data, comps[i].size, &out);
    }
    return out;
}

// Per-thread spawn scope pushed by ActorSpawnEntity and SpawnFromImpact detours while CommandCreateEntity runs.
struct Hint {
    uint32_t source_kind = KILN_SPAWN_OWNER_SOURCE_NONE;
    uint32_t spawner = 0;
    uint32_t root_override = 0;
    uint32_t item_id = 0;
    uint32_t impact_id = 0;
    uint32_t program_id = 0;
    uint32_t flags = 0;
    uint32_t used_item = 0, ammo_item = 0;  // an actor spawn's used item and ammunition, both (since 0.2.0-dev.32.37)
    bool active = false;
};

inline Hint& thread_hint() {
    static thread_local Hint h;
    return h;
}

struct ScopeHint {
    Hint prev;
    explicit ScopeHint(const Hint& next) : prev(thread_hint()) { thread_hint() = next; }
    ~ScopeHint() { thread_hint() = prev; }
    ScopeHint(const ScopeHint&) = delete;
    ScopeHint& operator=(const ScopeHint&) = delete;
};

// Optional tick-thread ECS bridge supplied by game.cpp / spawn.cpp; keeps spawn_owner.h independent of game memory.
struct EcsQueryFn {
    void* ctx = nullptr;
    bool (*fetch_comp)(void* ctx, uint32_t entity, uint32_t hash, const void** data, uint64_t* size) = nullptr;
    bool (*fetch_tmpl)(void* ctx, uint32_t entity, KilnGuid* tmpl, uint32_t* parent) = nullptr;
};

struct CaptureIn {
    uint64_t world_tag = 0;  // opaque server vs client ECS world tag (0 = unverified / host test)
    uint32_t spawned = 0;
    uint32_t session = 0;
    KilnGuid tmpl{};
    uint64_t step = 0;
    double now_s = 0;
    ParsedComps comps{};
    Hint hint{};
};

struct Record {
    uint32_t entity = 0;
    uint32_t spawner = 0;
    uint32_t owner_player = 0;
    uint32_t source_kind = 0;
    uint32_t flags = 0;
    uint32_t item_id = 0;
    uint32_t impact_id = 0;
    uint32_t self_impact_id = 0;
    uint32_t program_id = 0;
    uint32_t skill_id = 0;
    uint32_t hop_count = 0;
    // The ImpactItemConfig pair the entity was made with (the actor spawn's, its components', else the nearest recorded
    // ancestor's): the used item (a weapon, a tool, a perk's carrier) and the ammunition (an arrow, a spell). owner_items
    // (since 0.2.0-dev.32.37; item_id keeps one of them, the ammunition first).
    uint32_t used_item = 0;
    uint32_t ammo_item = 0;
    uint32_t session = 0;
    uint64_t world_tag = 0;
    uint64_t step = 0;
    double made_at = 0;
    uint64_t seq = 0;
    KilnGuid tmpl{};
};

struct PendingEvent {
    uint32_t session = 0;
    uint64_t world_tag = 0;
    KilnSpawnOwnerEvent ev{};
};

class Registry {
public:
    void reset(uint32_t next_session) {
        std::lock_guard lock(mu_);
        by_entity_.clear();
        by_impact_.clear();
        order_.clear();
        order_head_ = 0;
        pending_.clear();
        pending_head_ = 0;
        probes_.clear();
        verified_tag_ = 0;
        fast_verified_tag_.store(0, std::memory_order_release);
        rejected_tags_.clear();
        sweep_cursor_ = 0;
        session_ = next_session;
        live_session_.store(next_session, std::memory_order_release);
    }

    void set_step(uint64_t step) { live_step_.store(step, std::memory_order_release); }
    uint32_t current_session() const { return live_session_.load(std::memory_order_acquire); }
    uint64_t current_step() const { return live_step_.load(std::memory_order_acquire); }

    void set_has_listener(bool on) { has_listener_.store(on, std::memory_order_release); }
    bool has_listener() const { return has_listener_.load(std::memory_order_acquire); }

    void set_server_world_tag(uint64_t tag) {
        if (!tag) return;
        std::lock_guard lock(mu_);
        if (verified_tag_ == tag) return;
        lock_tag_locked(tag);
        purge_rejected_locked();
    }

    uint64_t server_world_tag() const {
        std::lock_guard lock(mu_);
        return verified_tag_;
    }

    uint64_t fast_server_world_tag() const { return fast_verified_tag_.load(std::memory_order_acquire); }

    size_t size() const {
        std::lock_guard lock(mu_);
        return by_entity_.size();
    }

    void on_create(CaptureIn in) {
        if (!in.spawned) return;
        if (!in.session) in.session = live_session_.load(std::memory_order_acquire);
        if (!in.session) return;
        if (!in.step) in.step = live_step_.load(std::memory_order_acquire);
        if (in.now_s == 0.0) {
            using namespace std::chrono;
            in.now_s = duration<double>(steady_clock::now().time_since_epoch()).count();
        }
        std::lock_guard lock(mu_);
        if (in.session != session_) return;

        // Filter out entities known to belong to another world (e.g. client prediction/visual world in co-op).
        if (in.world_tag != 0) {
            if (verified_tag_ != 0 && in.world_tag != verified_tag_) return;
            if (is_rejected_locked(in.world_tag)) return;
            if (verified_tag_ == 0) record_probe_locked(in.world_tag, in.spawned, in.tmpl);
        }

        const bool has_signal = in.hint.active || in.comps.has_owner_signal();
        if (!has_signal) {
            // EntityId was created with no owner/spawner/impact relation (or recycled for a plain world entity): drop stale.
            erase_locked(in.spawned);
            return;
        }

        Record rec{};
        rec.entity = in.spawned;
        rec.session = in.session;
        rec.world_tag = in.world_tag;
        rec.tmpl = in.tmpl;
        rec.step = in.step;
        rec.made_at = in.now_s;
        rec.source_kind = (in.hint.active && in.hint.source_kind) ? in.hint.source_kind
                                                                 : static_cast<uint32_t>(KILN_SPAWN_OWNER_SOURCE_CREATE);
        rec.flags = in.hint.active ? in.hint.flags : 0u;
        rec.impact_id = (in.hint.active && in.hint.impact_id) ? in.hint.impact_id : in.comps.self_impact_id;
        rec.self_impact_id = in.comps.self_impact_id;
        rec.program_id = in.comps.impact_program_id ? in.comps.impact_program_id : (in.hint.active ? in.hint.program_id : 0u);
        rec.skill_id = in.comps.skill_id;

        if (in.hint.active && (in.hint.used_item || in.hint.ammo_item)) {
            rec.used_item = in.hint.used_item, rec.ammo_item = in.hint.ammo_item;
        } else {
            rec.used_item = in.comps.used_item, rec.ammo_item = in.comps.ammo_item;
        }
        if (in.hint.active && in.hint.item_id) {
            rec.item_id = in.hint.item_id;
        } else if (in.comps.ammo_item) {
            rec.item_id = in.comps.ammo_item;
            rec.flags |= KILN_SPAWN_OWNER_FLAG_AMMO_ITEM;
        } else {
            rec.item_id = in.comps.used_item;
        }

        uint32_t spawner = 0;
        if (in.hint.active && in.hint.spawner) spawner = in.hint.spawner;
        else if (in.comps.parent_impact) spawner = in.comps.parent_impact;
        else if (in.comps.despawn_parent) spawner = in.comps.despawn_parent;
        else if (in.comps.owner_rel) spawner = in.comps.owner_rel;
        else if (in.comps.weapon_owner) spawner = in.comps.weapon_owner;
        else if (in.comps.weapon_entity) spawner = in.comps.weapon_entity;
        else if (in.comps.root_impact) spawner = in.comps.root_impact;
        else if (in.hint.active && in.hint.root_override) spawner = in.hint.root_override;

        // If SpawnFromImpact did not pass an explicit parent entity id, check whether the source impact_id owns an entity.
        if (spawner == 0 && rec.impact_id != 0) {
            auto imp_it = by_impact_.find(rec.impact_id);
            if (imp_it != by_impact_.end() && imp_it->second != rec.entity) {
                spawner = imp_it->second;
            }
        }
        if (spawner == rec.entity) spawner = 0;
        rec.spawner = spawner;

        // Resolve transitive owner_player and inherit item/skill attribution up the parent chain.
        uint32_t owner_player = 0;
        uint32_t inherited_item = rec.item_id;
        bool inherited_ammo = (rec.flags & KILN_SPAWN_OWNER_FLAG_AMMO_ITEM) != 0;
        uint32_t inherited_skill = rec.skill_id;
        uint32_t inherited_used = rec.used_item, inherited_ammo_item = rec.ammo_item;
        uint32_t hops = 0;

        if (is_player(spawner)) {
            owner_player = spawner;
            hops = 1;
        } else if (spawner != 0) {
            uint32_t cur = spawner;
            uint32_t seen[kMaxChainHops]{};
            for (int depth = 1; depth <= kMaxChainHops && cur != 0; ++depth) {
                bool dup = (cur == rec.entity);
                for (int k = 0; k < depth - 1 && !dup; ++k) dup = (seen[k] == cur);
                if (dup) break;
                seen[depth - 1] = cur;

                if (is_player(cur)) {
                    owner_player = cur;
                    hops = static_cast<uint32_t>(depth);
                    break;
                }
                auto it = by_entity_.find(cur);
                if (it == by_entity_.end() || it->second.session != in.session) break;
                const Record& anc = it->second;
                if (in.world_tag != 0 && anc.world_tag != 0 && anc.world_tag != in.world_tag) break;
                if (inherited_item == 0 && anc.item_id != 0) {
                    inherited_item = anc.item_id;
                    inherited_ammo = (anc.flags & KILN_SPAWN_OWNER_FLAG_AMMO_ITEM) != 0;
                }
                if (!inherited_used && !inherited_ammo_item) inherited_used = anc.used_item, inherited_ammo_item = anc.ammo_item;
                if (inherited_skill == 0 && anc.skill_id != 0) {
                    inherited_skill = anc.skill_id;
                }
                if (is_player(anc.owner_player)) {
                    owner_player = anc.owner_player;
                    hops = anc.hop_count ? static_cast<uint32_t>(depth) + anc.hop_count : static_cast<uint32_t>(depth + 1);
                    if (!anc.spawner || is_player(anc.spawner)) break;
                }
                cur = anc.spawner;
            }
        }

        // Fallback to direct owner/root fields carried on the entity's own SpawnComponents / hints.
        if (owner_player == 0) {
            uint32_t cand = 0;
            if (is_player(in.comps.owner_rel)) cand = in.comps.owner_rel;
            else if (is_player(in.comps.root_impact)) cand = in.comps.root_impact;
            else if (is_player(in.comps.weapon_owner)) cand = in.comps.weapon_owner;
            else if (in.hint.active && is_player(in.hint.root_override)) cand = in.hint.root_override;
            if (cand != 0) {
                owner_player = cand;
                if (rec.spawner == 0) rec.spawner = cand;
                if (hops == 0) hops = 1;
            } else {
                // Check whether root_impact / root_override names a tracked non-player entity whose owner we know.
                const uint32_t alt = in.comps.root_impact ? in.comps.root_impact
                                                          : (in.hint.active ? in.hint.root_override : 0u);
                if (alt != 0 && alt != rec.entity) {
                    auto it = by_entity_.find(alt);
                    if (it != by_entity_.end() && it->second.session == in.session && is_player(it->second.owner_player)) {
                        owner_player = it->second.owner_player;
                        if (inherited_item == 0 && it->second.item_id != 0) {
                            inherited_item = it->second.item_id;
                            inherited_ammo = (it->second.flags & KILN_SPAWN_OWNER_FLAG_AMMO_ITEM) != 0;
                        }
                        if (!inherited_used && !inherited_ammo_item)
                            inherited_used = it->second.used_item, inherited_ammo_item = it->second.ammo_item;
                        if (inherited_skill == 0 && it->second.skill_id != 0) inherited_skill = it->second.skill_id;
                        if (hops == 0) hops = it->second.hop_count ? it->second.hop_count + 1 : 1;
                    }
                }
            }
        }

        rec.owner_player = owner_player;
        rec.item_id = inherited_item;
        if (inherited_ammo && rec.item_id != 0) rec.flags |= KILN_SPAWN_OWNER_FLAG_AMMO_ITEM;
        rec.skill_id = inherited_skill;
        rec.used_item = inherited_used, rec.ammo_item = inherited_ammo_item;
        rec.hop_count = hops;

        insert_locked(rec);
        if (in.comps.self_impact_id != 0) by_impact_[in.comps.self_impact_id] = rec.entity;

        if (has_listener_.load(std::memory_order_acquire) && (rec.spawner != 0 || rec.owner_player != 0)) {
            if (pending_.size() - pending_head_ >= kMaxPendingEvents) pop_pending_front_locked();
            PendingEvent pe{};
            pe.session = in.session;
            pe.world_tag = in.world_tag;
            pe.ev.size = sizeof(KilnSpawnOwnerEvent);
            pe.ev.source_kind = rec.source_kind;
            pe.ev.flags = rec.flags;
            pe.ev.hop_count = rec.hop_count;
            pe.ev.owner_player = rec.owner_player;
            pe.ev.spawner = rec.spawner;
            pe.ev.spawned = rec.entity;
            pe.ev.item_id = rec.item_id;
            pe.ev.impact_id = rec.impact_id;
            pe.ev.program_id = rec.program_id;
            pe.ev.skill_id = rec.skill_id;
            pe.ev.tmpl = rec.tmpl;
            pe.ev.step = rec.step;
            pending_.push_back(pe);
        }
    }

    // Drain tick-thread events; verifies provisional world tags against server storage on co-op clients before emitting.
    void drain_events(uint32_t session, const EcsQueryFn* ecs, std::vector<KilnSpawnOwnerEvent>* out) {
        out->clear();
        std::lock_guard lock(mu_);
        if (session != session_) {
            pending_.clear();
            pending_head_ = 0;
            return;
        }
        if (pending_head_ >= pending_.size()) {
            pending_.clear();
            pending_head_ = 0;
            return;
        }

        // First try to lock in verified_tag_ when running in multi-world client builds and not yet verified.
        if (verified_tag_ == 0 && ecs && ecs->fetch_tmpl) {
            probe_tags_locked(ecs);
            for (size_t i = pending_head_; i < pending_.size(); ++i) {
                const PendingEvent& pe = pending_[i];
                if (verified_tag_ != 0) break;
                if (!pe.world_tag || is_rejected_locked(pe.world_tag)) continue;
                KilnGuid live_tmpl{};
                uint32_t live_parent = 0;
                if (ecs->fetch_tmpl(ecs->ctx, pe.ev.spawned, &live_tmpl, &live_parent)) {
                    if (same_guid(live_tmpl, pe.ev.tmpl)) {
                        lock_tag_locked(pe.world_tag);
                        break;
                    }
                    reject_tag_locked(pe.world_tag);
                }
            }
            purge_rejected_locked();
        }

        std::vector<PendingEvent> hold;
        for (size_t i = pending_head_; i < pending_.size(); ++i) {
            const PendingEvent& pe = pending_[i];
            if (pe.session != session) continue;
            if (pe.world_tag != 0) {
                if (is_rejected_locked(pe.world_tag)) continue;
                if (verified_tag_ != 0 && pe.world_tag != verified_tag_) continue;
                // Keep unverified events queued briefly until verified_tag_ locks in (when fetch_tmpl is provided).
                if (verified_tag_ == 0 && ecs && ecs->fetch_tmpl) {
                    hold.push_back(pe);
                    continue;
                }
            }
            out->push_back(pe.ev);
        }
        pending_.clear();
        pending_head_ = 0;
        if (!hold.empty()) {
            // Bound held events so a world with zero persistent CommandCreateEntity spawns never accumulates indefinitely.
            const size_t keep_from = hold.size() > 512 ? hold.size() - 512 : 0;
            pending_.assign(hold.begin() + static_cast<std::ptrdiff_t>(keep_from), hold.end());
        }
    }

    // Verify provisional world tags against live server templates when running in multi-world builds.
    void verify_world_tag(uint32_t session, const EcsQueryFn* ecs) {
        if (!ecs || !ecs->fetch_tmpl) return;
        std::lock_guard lock(mu_);
        if (session != session_ || verified_tag_ != 0) return;
        probe_tags_locked(ecs);
        int probed = 0;
        for (auto it = order_.rbegin(); it != order_.rend() && probed < 64 && verified_tag_ == 0; ++it) {
            auto rec_it = by_entity_.find(it->second);
            if (rec_it == by_entity_.end()) continue;
            const Record& r = rec_it->second;
            if (r.session != session || !r.world_tag || is_rejected_locked(r.world_tag)) continue;
            ++probed;
            KilnGuid live_tmpl{};
            uint32_t live_parent = 0;
            if (ecs->fetch_tmpl(ecs->ctx, r.entity, &live_tmpl, &live_parent)) {
                if (same_guid(live_tmpl, r.tmpl)) {
                    lock_tag_locked(r.world_tag);
                    break;
                }
                reject_tag_locked(r.world_tag);
            }
        }
        purge_rejected_locked();
    }

    bool find_info(uint32_t entity, uint32_t session, const EcsQueryFn* ecs, KilnSpawnOwnerInfo* out) const {
        if (!entity || !out) return false;
        std::memset(out, 0, sizeof *out);
        out->size = sizeof(KilnSpawnOwnerInfo);
        out->entity = entity;

        {
            std::lock_guard lock(mu_);
            if (session != 0 && session == session_) {
                auto it = by_entity_.find(entity);
                if (it != by_entity_.end() && it->second.session == session &&
                    (!it->second.world_tag || !verified_tag_ || it->second.world_tag == verified_tag_) &&
                    !is_rejected_locked(it->second.world_tag)) {
                    const Record& r = it->second;
                    out->state = 1;
                    out->source_kind = r.source_kind;
                    out->flags = r.flags;
                    out->spawner = r.spawner;
                    out->owner_player = r.owner_player;
                    out->item_id = r.item_id;
                    out->impact_id = r.impact_id;
                    out->program_id = r.program_id;
                    out->skill_id = r.skill_id;
                    out->hop_count = r.hop_count;
                    out->tmpl = r.tmpl;
                    out->step = r.step;
                    return true;
                }
            }
        }

        // Tick-thread ECS fallback when no hook record exists (save-loaded entities, pre-existing links).
        if (is_player(entity)) {
            out->state = 1;
            out->source_kind = KILN_SPAWN_OWNER_SOURCE_ECS;
            out->spawner = entity;
            out->owner_player = entity;
            out->hop_count = 0;
            return true;
        }
        if (!ecs || !ecs->fetch_comp) return false;
        return resolve_ecs_chain(entity, session, ecs, out);
    }

    // The ImpactItemConfig pair of a recorded entity (Record.used_item / ammo_item), from the hook table only: any thread,
    // no ECS read, no template lookup (owner_items, since 0.2.0-dev.32.37: kiln.combat.damage asks for each hit that lands).
    // false: no record of this session, or one with neither item.
    bool find_items(uint32_t entity, uint32_t session, uint32_t* used, uint32_t* ammo) const {
        if (used) *used = 0;
        if (ammo) *ammo = 0;
        if (!entity || session == 0) return false;
        std::lock_guard lock(mu_);
        if (session != session_) return false;
        auto it = by_entity_.find(entity);
        if (it == by_entity_.end() || it->second.session != session ||
            (it->second.world_tag && verified_tag_ && it->second.world_tag != verified_tag_) ||
            is_rejected_locked(it->second.world_tag))
            return false;
        const Record& r = it->second;
        if (!r.used_item && !r.ammo_item) return false;
        if (used) *used = r.used_item;
        if (ammo) *ammo = r.ammo_item;
        return true;
    }

    void sweep(uint32_t session, double cutoff_s, bool (*still_live)(void* ctx, uint32_t entity), void* ctx) {
        if (!still_live) return;
        std::vector<std::pair<uint32_t, uint64_t>> batch;
        {
            std::lock_guard lock(mu_);
            if (session != session_ || by_entity_.empty()) return;
            const size_t active = order_.size() - order_head_;
            if (active == 0) return;
            size_t checked = 0;
            for (size_t i = 0; i < active && checked < 512; ++i) {
                const size_t idx = order_head_ + ((sweep_cursor_ + i) % active);
                const auto& [seq, ent] = order_[idx];
                auto it = by_entity_.find(ent);
                if (it == by_entity_.end() || it->second.seq != seq) continue;
                ++checked;
                if (it->second.made_at > cutoff_s) continue;
                batch.push_back({ent, seq});
            }
            sweep_cursor_ = (sweep_cursor_ + std::min<size_t>(active, 512)) % active;
        }
        if (batch.empty()) return;
        std::vector<std::pair<uint32_t, uint64_t>> dead;
        for (const auto& item : batch) {
            if (!still_live(ctx, item.first)) dead.push_back(item);
        }
        if (dead.empty()) return;
        std::lock_guard lock(mu_);
        if (session != session_) return;
        for (const auto& item : dead) {
            auto it = by_entity_.find(item.first);
            if (it != by_entity_.end() && it->second.seq == item.second) {
                erase_locked(item.first);
            }
        }
    }

private:
    struct TagProbe {
        uint64_t tag = 0;
        uint32_t entity = 0;
        KilnGuid tmpl{};
    };

    void record_probe_locked(uint64_t tag, uint32_t entity, const KilnGuid& tmpl) {
        for (TagProbe& p : probes_) {
            if (p.tag == tag) {
                p.entity = entity;
                p.tmpl = tmpl;
                return;
            }
        }
        if (probes_.size() < 16) probes_.push_back({tag, entity, tmpl});
    }

    void probe_tags_locked(const EcsQueryFn* ecs) {
        if (verified_tag_ != 0 || !ecs || !ecs->fetch_tmpl || probes_.empty()) return;
        for (const TagProbe& p : probes_) {
            if (!p.tag || is_rejected_locked(p.tag)) continue;
            KilnGuid live_tmpl{};
            uint32_t live_parent = 0;
            if (ecs->fetch_tmpl(ecs->ctx, p.entity, &live_tmpl, &live_parent)) {
                if (same_guid(live_tmpl, p.tmpl)) {
                    lock_tag_locked(p.tag);
                    return;
                }
                reject_tag_locked(p.tag);
            }
        }
    }

    bool is_rejected_locked(uint64_t tag) const {
        if (!tag) return false;
        for (uint64_t bad : rejected_tags_) {
            if (bad == tag) return true;
        }
        return false;
    }

    void reject_tag_locked(uint64_t tag) {
        if (!tag || is_rejected_locked(tag)) return;
        if (rejected_tags_.size() >= 16) rejected_tags_.erase(rejected_tags_.begin());
        rejected_tags_.push_back(tag);
    }

    void purge_rejected_locked() {
        if (rejected_tags_.empty() && verified_tag_ == 0) return;
        std::vector<uint32_t> doomed;
        for (const auto& [id, rec] : by_entity_) {
            if (rec.world_tag != 0 && (is_rejected_locked(rec.world_tag) || (verified_tag_ != 0 && rec.world_tag != verified_tag_))) {
                doomed.push_back(id);
            }
        }
        for (uint32_t id : doomed) erase_locked(id);
    }

    void lock_tag_locked(uint64_t tag) {
        verified_tag_ = tag;
        fast_verified_tag_.store(tag, std::memory_order_release);
        probes_.clear();
    }

    void erase_locked(uint32_t entity) {
        auto it = by_entity_.find(entity);
        if (it == by_entity_.end()) return;
        const auto erase_impact = [&](uint32_t id) {
            if (!id) return;
            auto imp = by_impact_.find(id);
            if (imp != by_impact_.end() && imp->second == entity) by_impact_.erase(imp);
        };
        erase_impact(it->second.impact_id);
        erase_impact(it->second.self_impact_id);
        by_entity_.erase(it);
    }

    void insert_locked(Record rec) {
        erase_locked(rec.entity);
        while (by_entity_.size() >= kMaxRecords && order_head_ < order_.size()) {
            const auto [old_seq, old_ent] = order_[order_head_++];
            auto it = by_entity_.find(old_ent);
            if (it != by_entity_.end() && it->second.seq == old_seq) erase_locked(old_ent);
        }
        rec.seq = ++next_seq_;
        order_.push_back({rec.seq, rec.entity});
        if (order_.size() > kMaxRecords * 2 || order_head_ > kMaxRecords) compact_order_locked();
        by_entity_.emplace(rec.entity, rec);
    }

    void compact_order_locked() {
        std::vector<std::pair<uint64_t, uint32_t>> fresh;
        fresh.reserve(by_entity_.size() + 64);
        for (size_t i = order_head_; i < order_.size(); ++i) {
            const auto& [seq, ent] = order_[i];
            auto it = by_entity_.find(ent);
            if (it != by_entity_.end() && it->second.seq == seq) fresh.push_back({seq, ent});
        }
        order_.swap(fresh);
        order_head_ = 0;
        sweep_cursor_ = 0;
    }

    void pop_pending_front_locked() {
        if (pending_head_ < pending_.size()) ++pending_head_;
        if (pending_head_ >= 1024) {
            pending_.erase(pending_.begin(), pending_.begin() + static_cast<std::ptrdiff_t>(pending_head_));
            pending_head_ = 0;
        }
    }

    bool fetch_ecs_comps(const EcsQueryFn* ecs, uint32_t entity, ParsedComps* out, KilnGuid* tmpl, uint32_t* rec_parent) const {
        bool any = false;
        const uint32_t hashes[] = {kCompImpactHierarchy, kCompDespawnLink, kCompOwnerRelationship,
                                   kCompWeaponReference, kCompImpactItemConfig, kCompSkillId, kCompImpact};
        for (uint32_t h : hashes) {
            const void* data = nullptr;
            uint64_t sz = 0;
            if (ecs->fetch_comp(ecs->ctx, entity, h, &data, &sz) && data) {
                parse_single_comp(h, data, sz, out);
                any = true;
            }
        }
        if (ecs->fetch_tmpl) {
            KilnGuid g{};
            uint32_t p = 0;
            if (ecs->fetch_tmpl(ecs->ctx, entity, &g, &p)) {
                if (tmpl) *tmpl = g;
                if (rec_parent) *rec_parent = p;
                if (p) any = true;
            }
        }
        return any;
    }

    bool resolve_ecs_chain(uint32_t entity, uint32_t session, const EcsQueryFn* ecs, KilnSpawnOwnerInfo* out) const {
        uint32_t cur = entity;
        uint32_t seen[kMaxChainHops]{};
        bool found_any = false;
        uint32_t first_spawner = 0;
        uint32_t owner_player = 0;
        uint32_t item_id = 0;
        bool ammo_flag = false;
        uint32_t skill_id = 0;
        uint32_t impact_id = 0;
        uint32_t program_id = 0;
        KilnGuid self_tmpl{};
        uint32_t hops = 0;

        for (int depth = 0; depth < kMaxChainHops && cur != 0; ++depth) {
            bool dup = false;
            for (int k = 0; k < depth; ++k) dup = dup || (seen[k] == cur);
            if (dup) break;
            seen[depth] = cur;

            if (is_player(cur)) {
                owner_player = cur;
                hops = static_cast<uint32_t>(depth);
                break;
            }

            // If an ancestor IS present in the recorded hook table, splice immediately.
            if (depth > 0 && session != 0) {
                std::lock_guard lock(mu_);
                auto it = by_entity_.find(cur);
                if (it != by_entity_.end() && it->second.session == session &&
                    (!it->second.world_tag || !verified_tag_ || it->second.world_tag == verified_tag_)) {
                    found_any = true;
                    if (!item_id && it->second.item_id) {
                        item_id = it->second.item_id;
                        ammo_flag = (it->second.flags & KILN_SPAWN_OWNER_FLAG_AMMO_ITEM) != 0;
                    }
                    if (!skill_id && it->second.skill_id) skill_id = it->second.skill_id;
                    if (is_player(it->second.owner_player)) {
                        owner_player = it->second.owner_player;
                        hops = static_cast<uint32_t>(depth) + it->second.hop_count;
                        break;
                    }
                }
            }

            ParsedComps pc{};
            KilnGuid g{};
            uint32_t rec_parent = 0;
            if (!fetch_ecs_comps(ecs, cur, &pc, &g, &rec_parent)) break;
            found_any = true;
            if (depth == 0) {
                self_tmpl = g;
                impact_id = pc.self_impact_id;
                program_id = pc.impact_program_id;
            }
            if (!item_id) {
                if (pc.ammo_item) {
                    item_id = pc.ammo_item;
                    ammo_flag = true;
                } else if (pc.used_item) {
                    item_id = pc.used_item;
                }
            }
            if (!skill_id && pc.skill_id) skill_id = pc.skill_id;

            uint32_t next = pc.parent_impact ? pc.parent_impact
                            : (pc.despawn_parent ? pc.despawn_parent
                            : (pc.owner_rel ? pc.owner_rel
                            : (pc.weapon_owner ? pc.weapon_owner
                            : (pc.weapon_entity ? pc.weapon_entity
                            : (pc.root_impact ? pc.root_impact : rec_parent)))));
            if (depth == 0) first_spawner = next;
            if (next == cur) break;
            if (is_player(pc.owner_rel)) {
                owner_player = pc.owner_rel;
                hops = static_cast<uint32_t>(depth + 1);
                break;
            }
            if (is_player(pc.root_impact) && (next == 0 || !is_player(next))) {
                owner_player = pc.root_impact;
                hops = static_cast<uint32_t>(depth + 1);
                break;
            }
            if (is_player(pc.weapon_owner) && (next == 0 || !is_player(next))) {
                owner_player = pc.weapon_owner;
                hops = static_cast<uint32_t>(depth + 1);
                break;
            }
            cur = next;
        }

        if (!found_any || (first_spawner == 0 && owner_player == 0)) return false;
        out->state = 1;
        out->source_kind = KILN_SPAWN_OWNER_SOURCE_ECS;
        if (ammo_flag && item_id) out->flags |= KILN_SPAWN_OWNER_FLAG_AMMO_ITEM;
        out->spawner = first_spawner;
        out->owner_player = owner_player;
        out->item_id = item_id;
        out->impact_id = impact_id;
        out->program_id = program_id;
        out->skill_id = skill_id;
        out->hop_count = hops;
        out->tmpl = self_tmpl;
        return true;
    }

    mutable std::mutex mu_;
    uint32_t session_ = 0;
    uint64_t next_seq_ = 0;
    uint64_t verified_tag_ = 0;
    std::atomic<uint64_t> fast_verified_tag_{0};
    size_t sweep_cursor_ = 0;
    std::vector<uint64_t> rejected_tags_;
    std::vector<TagProbe> probes_;
    std::unordered_map<uint32_t, Record> by_entity_;
    std::unordered_map<uint32_t, uint32_t> by_impact_;
    std::vector<std::pair<uint64_t, uint32_t>> order_;
    size_t order_head_ = 0;
    std::vector<PendingEvent> pending_;
    size_t pending_head_ = 0;
    std::atomic<bool> has_listener_{false};
    std::atomic<uint32_t> live_session_{0};
    std::atomic<uint64_t> live_step_{0};
};

}  // namespace kspawn::owner
