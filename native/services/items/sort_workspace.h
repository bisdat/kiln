// SPDX-License-Identifier: MIT
// gate: binder inventoryState (sort_workspace.cpp's binder: the sigdb names its layout resolves through the constant
// lookup sort_workspace.cpp passes in, and plain reads and writes of the frame bytes it is given)
// kiln.items: the game's sort of a large inventory (kiln#258, based on sdfox945's prototype). Plain logic: no Windows,
// no game memory of its own, so tests/sort_workspace_test.cpp runs it under ASan/UBSan on Linux.
//
// The sort handler (gameplay/InventorySort; docs/re/items.md "Expanded backpack sort workspaces") builds two small
// vectors in its frame before its transaction: the page links it sorts (inline room for items/sort_ws.links_inline_cap
// pages, 16 on the measured builds) and the stacks it takes off them (inline room for items/sort_ws.stacks_inline_cap,
// 128). Neither has an allocator, so the 17th page of a backpack past 128 slots, or a 129th stack, fails the grow: the
// sort takes its own out-of-memory branch and does nothing. Their resize already speaks the game's tagged allocator
// interface (the backpack vectors of kiln#206 use the same one), so at items/SortTxReady, when the inventory has more
// links than fit inline, Kiln puts its bounded allocator in both allocator words; the game's own grow allocates there
// and every way out of the sort frees there (@items/SortTxReady.cleanup). Inventories that fit inline never allocate.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>

#include "../ui/bounded_allocator.h"

namespace kitems::sort_ws {

// The allocator table's room (slots of 8 bytes): its two slots must fall inside it.
inline constexpr size_t kTableSlots = 32;
// Kiln's own ceiling for one buffer of the sort (bytes); the game's own input vector holds at most
// items/sort_ws.links_in_inline_cap links (32 on the measured builds: at most 256 stacks, 6 KiB).
inline constexpr size_t kMaxBufferBytes = 16 * 1024;  // kiln-game-value: not a game value: Kiln's own bound for one sort buffer

// Offsets from the sort's rbp (signed), the vector header fields, the inline rooms and the allocator interface, all
// from sigdb (feature items.sort_workspace_growth).
struct Vec {
    int64_t data = 0, count = 0, cap = 0, grow = 0, alloc = 0, inl = 0;
    uint64_t inline_cap = 0;
};
struct Layout {
    Vec links, stacks, links_in;
    size_t alloc_slot = 0, free_slot = 0, alloc_align = 0;
    uintptr_t alloc_tag = 0;
};

inline int64_t sign8(int64_t v) { return static_cast<int8_t>(static_cast<uint8_t>(v)); }
inline int64_t sign32(int64_t v) { return static_cast<int32_t>(static_cast<uint32_t>(v)); }

// Reads and checks every capture; nullptr when the layout holds, else what did not (nothing is written then).
template <class Constant>
const char* resolve_layout(Constant constant, Layout* out) {
    if (!out) return "no layout";
    const char* const names[] = {
        "items/sort.pages", "items/sort_ws.links_count", "items/sort_ws.links_cap", "items/sort_ws.links_grow",
        "items/sort_ws.links_alloc", "items/sort_ws.links_inline", "items/sort_ws.links_inline_cap",
        "items/sort_ws.stacks", "items/sort_ws.stacks_count", "items/sort_ws.stacks_cap", "items/sort_ws.stacks_grow",
        "items/sort_ws.stacks_alloc", "items/sort_ws.stacks_inline", "items/sort_ws.stacks_inline_cap",
        "items/sort_ws.links_in", "items/sort_ws.links_in_count", "items/sort_ws.links_in_cap",
        "items/sort_ws.links_in_alloc", "items/sort_ws.links_in_inline", "items/sort_ws.links_in_inline_cap",
        "items/sort_ws.vec_count", "items/sort_ws.vec_cap", "items/sort_ws.vec_alloc", "items/sort_ws.alloc_tag",
        "items/sort_ws.alloc_align", "items/sort_ws.alloc_slot", "items/sort_ws.free_slot"};
    enum { l_data, l_count, l_cap, l_grow, l_alloc, l_inl, l_icap, s_data, s_count, s_cap, s_grow, s_alloc, s_inl, s_icap,
           i_data, i_count, i_cap, i_alloc, i_inl, i_icap, v_count, v_cap, v_alloc, a_tag, a_align, a_slot, f_slot, kCount };
    static_assert(sizeof names / sizeof *names == kCount);
    int64_t v[kCount]{};
    for (int i = 0; i < kCount; ++i)
        if (!constant(names[i], &v[i])) return "a capture of items.sort_workspace_growth did not resolve";

    Layout L{};
    // the links' frame slots are disp8 captures below rbp ([rbp-0x48]), the others disp32 ones
    L.links = {sign8(v[l_data]), sign8(v[l_count]), sign8(v[l_cap]), sign8(v[l_grow]), sign8(v[l_alloc]), sign8(v[l_inl]),
               static_cast<uint64_t>(v[l_icap])};
    L.stacks = {sign32(v[s_data]), sign32(v[s_count]), sign32(v[s_cap]), sign32(v[s_grow]), sign32(v[s_alloc]),
                sign32(v[s_inl]), static_cast<uint64_t>(v[s_icap])};
    L.links_in = {sign32(v[i_data]), sign32(v[i_count]), sign32(v[i_cap]), 0, sign32(v[i_alloc]), sign32(v[i_inl]),
                  static_cast<uint64_t>(v[i_icap])};

    // one small-vector header {data, count, capacity, grow, allocator} then the inline room, as the resizes address it
    if (v[v_count] <= 0 || v[v_cap] <= v[v_count] || v[v_alloc] <= v[v_cap] || v[v_count] % 8 || v[v_cap] % 8 ||
        v[v_alloc] % 8 || v[v_alloc] >= 0x100)
        return "the work vectors' header is not one small vector";
    for (const Vec* x : {&L.links, &L.stacks, &L.links_in}) {
        if (x->data % 8 || x->data <= -0x8000 || x->data >= 0x8000) return "a work vector is not a frame slot";
        if (x->count - x->data != v[v_count] || x->cap - x->data != v[v_cap] || x->alloc - x->data != v[v_alloc])
            return "a work vector's fields are not the resizes' header";
        if (x->inl < x->alloc + 8 || x->inl % 8) return "a work vector's inline room overlaps its header";
        if (x->inline_cap == 0 || x->inline_cap > 4096) return "a work vector's inline room is not a plausible count";
    }
    for (const Vec* x : {&L.links, &L.stacks})
        if (x->grow <= x->cap || x->grow >= x->alloc) return "a work vector's grow word is not between capacity and allocator";
    // the input links never grow (no allocator: the vector holds at most its inline room), and growth is only
    // needed past the links' own inline room
    if (L.links_in.inline_cap <= L.links.inline_cap) return "the sort's input never holds more links than fit inline";

    if (v[a_tag] <= 0 || v[a_tag] >= 8 || (v[a_tag] & (v[a_tag] - 1))) return "the allocator tag is not a low bit of a pointer";
    if (v[a_align] < 8 || v[a_align] > static_cast<int64_t>(kiln::bounded_allocator::kMaxAllocAlign) ||
        (v[a_align] & (v[a_align] - 1)))
        return "the allocator alignment is not a small power of two";
    if (v[a_slot] <= 0 || v[f_slot] <= 0 || v[a_slot] % 8 || v[f_slot] % 8 || v[a_slot] == v[f_slot] ||
        v[a_slot] >= static_cast<int64_t>(kTableSlots * 8) || v[f_slot] >= static_cast<int64_t>(kTableSlots * 8))
        return "the allocator's functions are not two slots of its table";
    L.alloc_tag = static_cast<uintptr_t>(v[a_tag]);
    L.alloc_align = static_cast<size_t>(v[a_align]);
    L.alloc_slot = static_cast<size_t>(v[a_slot]);
    L.free_slot = static_cast<size_t>(v[f_slot]);
    *out = L;
    return nullptr;
}

inline uint64_t read_u64(const uint8_t* p) {
    uint64_t v = 0;
    std::memcpy(&v, p, sizeof v);
    return v;
}
inline void write_u64(uint8_t* p, uint64_t v) { std::memcpy(p, &v, sizeof v); }

// A work vector as the handler just built it: its data is its own inline room, empty, the inline capacity, a grow
// function and no allocator.
inline bool fresh(const uint8_t* frame, const Vec& x) {
    const uintptr_t inline_room = reinterpret_cast<uintptr_t>(frame + x.inl);
    return read_u64(frame + x.data) == inline_room && read_u64(frame + x.count) == 0 &&
           read_u64(frame + x.cap) == x.inline_cap && read_u64(frame + x.grow) != 0 && read_u64(frame + x.alloc) == 0;
}

enum class Arm {
    inline_fits,    // the inventory's links fit the inline room: nothing to do (every vanilla inventory)
    armed,          // both work vectors got Kiln's allocator
    input_unknown,  // the input links are not the inline, allocator-less vector Kiln measured (or hold more than it)
    not_fresh,      // a work vector is not as the handler builds it (another hook, or another build's code)
};

// At items/SortTxReady, `frame` = the sort's rbp. Writes only the two allocator words, and only when every check holds.
inline Arm arm(uint8_t* frame, const Layout& l, uintptr_t tagged_allocator) {
    const uint64_t links = read_u64(frame + l.links_in.count);
    if (links <= l.links.inline_cap) return Arm::inline_fits;
    if (links > l.links_in.inline_cap || read_u64(frame + l.links_in.alloc) != 0 ||
        read_u64(frame + l.links_in.cap) != l.links_in.inline_cap ||
        read_u64(frame + l.links_in.data) != reinterpret_cast<uintptr_t>(frame + l.links_in.inl))
        return Arm::input_unknown;
    if (!tagged_allocator || !fresh(frame, l.links) || !fresh(frame, l.stacks)) return Arm::not_fresh;
    write_u64(frame + l.links.alloc, tagged_allocator);
    write_u64(frame + l.stacks.alloc, tagged_allocator);
    return Arm::armed;
}

}  // namespace kitems::sort_ws
