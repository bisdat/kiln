// SPDX-License-Identifier: MIT
// gate: binder playerState (rules.landing: a character's collision readiness and teleport count, read only)
// kiln.rules' landing read (feature rules.landing; since 0.2.0-dev.32.17; kiln_rules.h landing(); docs/kiln/services/rules.md
// "Protected teleport"). What Kiln.Rules' ProtectedTeleport waits on, read from the game's own components; nothing of the
// game's is written here, and nothing is hooked.
//
//  - MovementCollider.isWorldColliderReady: the movement_collider program sets it once the voxels round the character are
//    loaded. The collision step (resolve_actor_collider) tests it second, after isEnabled: 0 copies the last position back
//    over the current one, so a character whose ground is not loaded yet stays where it was. sigdb captures the offset
//    from that test (@rules/ResolveActorCollider.ready, constant rules/collider.ready); it is used only where the build's
//    reflection (kiln.types) has the same one-byte field there.
//  - TeleportCount.counter: the game adds one each time it carries out a teleport of the character (kiln.world's
//    teleport waits on the same count), so a caller tells that its teleport happened and that no other came after it.
//  - The rules the hooks apply to the character now (its snapshot), and which of the NoGlider and FallSpeed hooks are
//    placed in the game's code (falls.cpp places them late).
//
// Worlds: on the server world's thread the server world (a dedicated server, a hosting game). On the client's world
// thread the local player (KilnClientState.local_player, the id the server gave its character): its
// readiness in the prediction world (what the player's own game simulates and collides), its teleport count in the
// client world, the copy the server replicates. No prediction program reads or writes TeleportCount, so whether the
// prediction world's copy follows the server's is not shown. The client world's render_transform_with_teleport reads it
// and the server's teleport program writes it, and by the game's own rule that makes it a replicated client-channel
// component (sigdb rules/ComponentUsage and @rules/ComponentUsage.*: a client program's read sets usage bit 1, a server
// program's write bit 0x10, both together the registry's replication bit, which queues the entity on each write; every
// pinned build's program record has both, rules_sigdb_test check_landing). Each component read goes through the game's
// GetComponent under a structured-exception guard: a fault reads as "not there".
#ifndef KILN_RULES_HOST_TEST
#include <windows.h>
#endif

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>

#include "creative.h"
#include "game_functions/world.g.h"
#include "kiln_game_enum.hpp"

namespace kiln_rules_landing {
namespace {

namespace gf = kiln::gate::functions;
const KilnApi* g_api = nullptr;

void logf(int level, const char* fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0) kiln_rules_bridge::log(level, b);
}

// The game's GetComponent(out, world, component hash, entity): out = {data, size} (a size of 0: the entity has none).
struct Slice {
    const uint8_t* ptr;
    uint64_t size;
};

struct Layout {
    int64_t ready_sig = -1;       // sigdb rules/collider.ready: the collision step's own read
    uint32_t collider = 0;        // keen::ecs::MovementCollider's component hash (kiln.types)
    uint64_t ready = 0;           // isWorldColliderReady's offset, where sigdb and the reflection agree
    uint32_t teleport = 0;        // keen::ecs::TeleportCount's component hash
    uint64_t counter = 0;         // TeleportCount.counter's offset
    uint32_t counter_size = 0;    // 1, 2 or 4 bytes
} L;
std::atomic<bool> g_booted{false}, g_on{false};

bool read_component(uintptr_t world, uint32_t hash, uint32_t entity, Slice* out) {
    *out = Slice{};
    if (!gf::world::getComponent::call(0, out, reinterpret_cast<void*>(world), hash, entity).ok()) {
        *out = Slice{};
        return false;
    }
    return out->ptr && out->size;
}

bool read_bytes(const uint8_t* from, void* to, size_t n) {
    __try {
        std::memcpy(to, from, n);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
    return true;
}

// A struct's component hash (the FNV-1a of its qualified name, as kiln.types reads it from the game's table) and size.
bool component_of(const KilnTypesApi* t, const char* name, uint32_t* hash, uint32_t* size) {
    const KilnType* ty = t->type_by_name(KilnStr{name, std::strlen(name)});
    KilnTypeInfo ti{};
    ti.size = sizeof ti;
    if (!ty || t->type_info(ty, &ti) != KILN_OK || ti.kind != KILN_TYPE_STRUCT || !ti.hash || !ti.type_size) return false;
    *hash = ti.hash;
    *size = ti.type_size;
    return true;
}

}  // namespace

uint32_t install(const KilnApi* api, std::string& off) {
    g_api = api;
    if (!gf::bound() && api) gf::bind_from(api);
    g_booted.store(false);
    g_on.store(false);
    L = Layout{};
    if (!api->feature(KilnStr{"rules.landing", 13}) || !gf::world::getComponent::is_resolved() ||
        api->constant(KilnStr{"rules/collider.ready", 20}, &L.ready_sig) != KILN_OK || L.ready_sig < 0) {
        off = "landing read (rules.landing)";
        return 0;
    }
    g_booted.store(true);
    return 0;  // on: from resolve(), once kiln.types answers
}

uint32_t resolve(const KilnTypesApi* t, std::string& off) {
    if (!g_booted.load()) return 0;
    uint32_t collider_size = 0, teleport_size = 0, ready_size = 0;
    uint64_t ready = 0;
    const char* why = nullptr;
    if (!t) why = "kiln.types is not loaded";
    else if (!component_of(t, "keen::ecs::MovementCollider", &L.collider, &collider_size) ||
             !kiln::game_enum::field(t, "keen::ecs::MovementCollider", "isWorldColliderReady", &ready, &ready_size))
        why = "the build's reflection has no MovementCollider.isWorldColliderReady";
    else if (ready_size != 1 || ready != static_cast<uint64_t>(L.ready_sig) || ready >= collider_size)
        why = "MovementCollider.isWorldColliderReady in the reflection is not the byte the collision step reads";
    else if (!component_of(t, "keen::ecs::TeleportCount", &L.teleport, &teleport_size) ||
             !kiln::game_enum::field(t, "keen::ecs::TeleportCount", "counter", &L.counter, &L.counter_size))
        why = "the build's reflection has no TeleportCount.counter";
    else if ((L.counter_size != 1 && L.counter_size != 2 && L.counter_size != 4) || L.counter + L.counter_size > teleport_size)
        why = "TeleportCount.counter is not a 1-, 2- or 4-byte count";
    if (why) {
        off = std::string("landing read (") + why + ")";
        logf(KILN_LOG_WARN, "landing read OFF: %s (ProtectedTeleport refuses on this build)", why);
        return 0;
    }
    L.ready = ready;
    g_on.store(true);
    logf(KILN_LOG_INFO, "landing read on: MovementCollider +0x%llx (isWorldColliderReady), TeleportCount +0x%llx (%u bytes)",
         static_cast<unsigned long long>(L.ready), static_cast<unsigned long long>(L.counter), L.counter_size);
    return KILN_RULES_HOOK_LANDING;
}

bool on() { return g_on.load(std::memory_order_relaxed); }

KilnResult KILN_CALL read(KilnEntity entity, KilnRulesLanding* out) {
    if (!out || out->size < sizeof(KilnRulesLanding)) return KILN_ERR_INVALID_ARGUMENT;
    if (!g_on.load(std::memory_order_acquire)) return KILN_ERR_UNAVAILABLE;
    KilnRulesLanding r{};
    r.size = sizeof r;
    uintptr_t world = 0, counted = 0;  // readiness from `world`, the teleport count from `counted`
    if (g_api->on_world_thread(KILN_WORLD_SERVER)) {
        if (entity == 0) return KILN_ERR_INVALID_ARGUMENT;
        world = counted = g_api->world(KILN_WORLD_SERVER);
        r.world_kind = KILN_WORLD_SERVER;
    } else if (g_api->on_world_thread(KILN_WORLD_CLIENT)) {
        const uint32_t local = kiln_rules_bridge::local_entity();
        if (local == 0) return KILN_ERR_UNAVAILABLE;
        if (entity != 0 && entity != local) return KILN_ERR_NOT_FOUND;
        entity = local;
        world = g_api->world(KILN_WORLD_PREDICTION);
        counted = g_api->world(KILN_WORLD_CLIENT);  // the replicated count, not the prediction world's
        r.world_kind = KILN_WORLD_PREDICTION;
    } else {
        return KILN_ERR_WRONG_THREAD;
    }
    if (!world) return KILN_ERR_UNAVAILABLE;
    r.entity = entity;
    Slice c{};
    if (!read_component(world, L.collider, entity, &c)) return KILN_ERR_NOT_FOUND;
    uint8_t ready = 0;
    if (c.size > L.ready && read_bytes(c.ptr + L.ready, &ready, 1))
        r.flags |= KILN_RULES_LANDING_READY_KNOWN | (ready ? static_cast<uint32_t>(KILN_RULES_LANDING_READY) : 0u);
    Slice tc{};
    uint32_t count = 0;
    if (counted && read_component(counted, L.teleport, entity, &tc) && tc.size >= L.counter + L.counter_size &&
        read_bytes(tc.ptr + L.counter, &count, L.counter_size)) {  // little-endian: the low bytes of `count`
        r.teleports = count;
        r.flags |= KILN_RULES_LANDING_TELEPORTS_KNOWN;
    }
    // the rules the hooks find for this character, looked up as they look them up (rules.cpp glide_rules): the server
    // world's per-entity rules, else (a game's prediction) the local player's
    KilnRulesPlayer p{};
    const bool has = kiln_rules_bridge::rules_of(entity, &p) ||
                     (r.world_kind != KILN_WORLD_SERVER && kiln_rules_bridge::local_rules(&p));
    r.rules_flags = has ? p.flags : 0u;
    r.fall_speed = has ? p.fall_speed : 1.0f;
    for (uint32_t bit : {static_cast<uint32_t>(KILN_RULES_HOOK_NO_GLIDER), static_cast<uint32_t>(KILN_RULES_HOOK_FALL_SPEED)})
        if (kiln_rules_falls::active(bit)) r.hooks |= bit;
    std::memcpy(out, &r, sizeof r);
    return KILN_OK;
}

}  // namespace kiln_rules_landing
