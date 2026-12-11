// SPDX-License-Identifier: MIT
// gate: binder gameplay (the game's terraforming impact: its arguments and its impact's owner, read for kiln.gameplay's zone check)
// Who a terraforming call acts for, and the sphere it works on (since 0.2.0-dev.32.37). Pure: hooks.cpp reads the game's
// memory with these under its SEH guard; the host test (tests/remaining_hooks_test.cpp, mode "terraform-owner")
// runs them on made-up programs. Evidence: docs/re/gameplay.md "Terraforming: whose call it is".
//
// The game's terraforming native (gameplay/TerraformImpact, impact_nodes::Terraforming) decides permissions in two ways:
//  - its first argument (root) connected: a player's tool (getRoot): that entity is the actor (the cursor/undo path);
//  - unconnected (every explosion, a meteor, an enemy's terrain damage, Kiln's own terraform impacts): the running
//    impact's ImpactHierarchy (the iterator's, [NativeCtx + ctx_iter] + iter_hier): rootImpactId, else
//    permissionCheckId; the first of them that is a player (1..1023) is checked, none = no permission check at all.
//    No hierarchy: rootImpactId is the impact itself and permissionCheckId the invalid id: no player.
// A thrown TNT's crater child is spawned with the hierarchy broken, which keeps permissionCheckId (the thrower).
// The work box is the transform's position +- the range (the kernels treat it as a sphere): Remove reads `range` (5),
// Add `rangeAdd` (6) when bound, Flatten `rangeFlatten` (7) when bound. Kiln checks the larger of `range` and the call's
// own kind's optional range (a pickaxe's Remove is never judged by a rangeAdd its program also binds); on a build whose
// keen::TerraformingType names did not resolve, the largest bound one.
#pragma once
#include <cmath>
#include <cstdint>
#include <cstring>

namespace kg::terra {

// A player entity, as the game tests it (lea ecx,[id-1]; cmp ecx,0x3fe; ja): players are entities 1..1023.
inline bool is_player(uint32_t e) { return e - 1u <= 1022u; }  // kiln-game-value: sigdb gameplay/ImpactRootId (the game's own player range test next to it)

// Where the arguments and the owner sit (sigdb gameplay.terraform and gameplay.terraform_owner).
struct Layout {
    int64_t arg_offset = -1, arg_base = -1, arg_stride = 24;  // ImpactVariable: offset field, data at NativeCtx+base
    bool owner = false;                                        // gameplay.terraform_owner resolved and checked
    int64_t ctx_iter = -1;   // NativeCtx -> the iterator context (the program's IterSelf accessor)
    int64_t iter_hier = -1;  // iterator context -> the current entity's ImpactHierarchy (0: none)
    int64_t hier_root = -1, hier_perm = -1;  // ImpactHierarchy.rootImpactId, .permissionCheckId
    // keen::TerraformingType's Add, Flatten and FlattenHorizontal (kiln.types, by name; -1 not resolved): which optional
    // range a call's kind works with
    int64_t kind_add = -1, kind_flatten = -1, kind_flatten_h = -1;
};

// Whether a call of `type` works with `rangeAdd` (6) / `rangeFlatten` (7). Unknown kinds (the names did not resolve): both,
// the safe side for a zone check.
inline bool uses_range_add(const Layout& l, uint32_t type) {
    if (l.kind_add < 0 || l.kind_flatten < 0 || l.kind_flatten_h < 0) return true;
    return type == static_cast<uint64_t>(l.kind_add);
}
inline bool uses_range_flatten(const Layout& l, uint32_t type) {
    if (l.kind_add < 0 || l.kind_flatten < 0 || l.kind_flatten_h < 0) return true;
    return type == static_cast<uint64_t>(l.kind_flatten) || type == static_cast<uint64_t>(l.kind_flatten_h);
}

// Whether a Layout's owner part reads as the game's code does (checked once at resolve).
inline bool owner_layout_ok(const Layout& l) {
    return l.ctx_iter > 0 && l.ctx_iter < 0x100 && l.iter_hier >= 0 && l.iter_hier < 0x100 && l.hier_root >= 0 &&
           l.hier_root <= 12 && l.hier_perm >= 0 && l.hier_perm <= 12 && l.hier_root % 4 == 0 && l.hier_perm % 4 == 0;
}

// One call, as read.
struct Call {
    bool ok = false;              // the transform was readable (the native refuses a call without it)
    bool root_connected = false;  // argument 0 is bound: a player's tool
    uint32_t root = 0;            // its value (root_connected)
    bool hier_read = false;       // the owner part was read (Layout::owner)
    bool has_hier = false;        // the impact has an ImpactHierarchy
    uint32_t hier_root = 0, hier_perm = 0;
    uintptr_t iter_accessor = 0;  // *[NativeCtx + ctx_iter]: what the game's CurrentEntityId takes (the impact itself)
    int64_t pos[3]{};             // 32.32 fixed point
    uint32_t type = 0xFFu;        // TerraformingType, 0xFF unbound
    float range = 0;              // the range the kind works with (5, or the larger of 5 and 6 / 7; uses_range_*); 0 none
};

// Reads one call. args: the native's ArgSlice* (data first), ctx: its NativeCtx*. Plain loads: the caller guards them.
inline void read(const void* args, const void* ctx, const Layout& l, Call* out) {
    *out = Call{};
    const uint32_t* handles = *static_cast<const uint32_t* const*>(args);
    const auto* c = static_cast<const uint8_t*>(ctx);
    uintptr_t table = 0, base = 0;
    std::memcpy(&table, c, sizeof table);
    std::memcpy(&base, c + l.arg_base, sizeof base);
    auto argp = [&](int i) -> const uint8_t* {
        const uint32_t h = handles[i];
        if (!h) return nullptr;
        uint16_t off = 0;
        std::memcpy(&off, reinterpret_cast<const void*>(table + static_cast<uintptr_t>(l.arg_offset) + (h & 0xFFFFu) * static_cast<uintptr_t>(l.arg_stride)), 2);
        return reinterpret_cast<const uint8_t*>(base + off);
    };
    const uint8_t* a0 = argp(0);
    const uint8_t* a1 = argp(1);
    const uint8_t* a2 = argp(2);
    if (!a1) return;
    std::memcpy(out->pos, a1, sizeof out->pos);
    out->type = a2 ? *a2 : 0xFFu;
    if (a0) {
        out->root_connected = true;
        std::memcpy(&out->root, a0, 4);
    }
    for (int i : {5, 6, 7}) {
        if (i == 6 && !uses_range_add(l, out->type)) continue;
        if (i == 7 && !uses_range_flatten(l, out->type)) continue;
        if (const uint8_t* r = argp(i)) {
            float v = 0;
            std::memcpy(&v, r, 4);
            if (std::isfinite(v) && v > out->range) out->range = v;
        }
    }
    if (l.owner) {
        uintptr_t iter = 0;
        std::memcpy(&iter, c + l.ctx_iter, sizeof iter);
        if (iter) {
            std::memcpy(&out->iter_accessor, reinterpret_cast<const void*>(iter), sizeof out->iter_accessor);
            uintptr_t hier = 0;
            std::memcpy(&hier, reinterpret_cast<const void*>(iter + static_cast<uintptr_t>(l.iter_hier)), sizeof hier);
            if (hier) {
                out->has_hier = true;
                std::memcpy(&out->hier_root, reinterpret_cast<const void*>(hier + static_cast<uintptr_t>(l.hier_root)), 4);
                std::memcpy(&out->hier_perm, reinterpret_cast<const void*>(hier + static_cast<uintptr_t>(l.hier_perm)), 4);
            }
            out->hier_read = true;
        }
    }
    out->ok = true;
}

// Who the call acts for.
enum class Owner : uint8_t {
    Tool,     // argument 0: a player's tool (actor = that entity, a player or not)
    Player,   // no root argument; the impact's hierarchy names a player (actor = that player)
    Unowned,  // no root argument and no player in the hierarchy: an explosion, an enemy, a meteor (no player is asked)
    Unknown,  // no root argument and the owner part could not be read (gameplay.terraform_owner off): as before 32.37
};
struct Actor {
    Owner kind = Owner::Unknown;
    uint32_t entity = 0;  // Tool / Player: the entity; else 0
};

// The game's rule (S 0x192331): root argument, else rootImpactId if a player, else permissionCheckId if a player.
inline Actor actor_of(const Call& c) {
    if (c.root_connected) return Actor{Owner::Tool, c.root};
    if (!c.hier_read) return Actor{Owner::Unknown, 0};
    if (c.has_hier) {
        if (is_player(c.hier_root)) return Actor{Owner::Player, c.hier_root};
        if (is_player(c.hier_perm)) return Actor{Owner::Player, c.hier_perm};
    }
    return Actor{Owner::Unowned, 0};
}

}  // namespace kg::terra
