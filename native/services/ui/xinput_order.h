// SPDX-License-Identifier: MIT
// kiln.ui: when Kiln hooks the game's XInput exports, and what kiln.log says about who else hooks them (greeneye-pad-freeze,
// ewabsgm 12-10: a Steam Controller 2 through Steam Input froze on the main menu with Greeneye mods hosted by Kiln).
//
// Kiln's XInput hook (input.cpp input_hook_xinput) used to be made after whatever library load first brought xinput1_4:
// with Greeneye mods hosted by kiln-greeneye that is a mod's own LoadLibraryW inside Kiln's on_ready, seconds before the
// game has a window. The mods' hooks then chain onto Kiln's jump (jumppatch Rel32), so Kiln's hook sat innermost, under
// every mod, and the mods' own pad reads went through it. In every set-up that worked the order was the other way round:
// Kiln alone (the game loads XInput after its swapchain), and Greeneye's own dbgcore.dll loader (the mods hook XInput at the
// exe's entry point, Kiln hooks over them later). Kiln now hooks XInput only once the game has started (ArmGate below: the
// first swapchain, else the game's first UI screen), the moment it hooked in the working runs, so a hook another loader
// made during Kiln's start lies under Kiln's, as with Greeneye's own loader. The game polls no pad before that. With the
// overlay's drawing off Kiln makes no XInput hook at all, as before.
//
// Plain C++20 without Windows calls (tests/xinput_order_test.cpp).
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace kui::xorder {

// Kiln's XInput hook waits for the game's start. arm() is true for the call that armed it (that caller hooks what is
// already loaded; a later caller only looks for a library no load hooked, input.cpp input_xinput_game_ready); after_load()
// is true when a library load may make the hook (load_hook.h after every load). Any thread.
class ArmGate {
    std::atomic<bool> armed_{false};
public:
    bool arm() { return !armed_.load(std::memory_order_acquire) && !armed_.exchange(true, std::memory_order_acq_rel); }
    bool after_load() const { return armed_.load(std::memory_order_acquire); }
};

// The hook jumps found at a function's entry (the forms jumppatch.h, safetyhook and Steam's overlay write).
enum class Jump : uint8_t { None, Rel32, RipIndirect, MovRax };

inline Jump jump_of(const uint8_t* b) {
    if (b[0] == 0xE9) return Jump::Rel32;
    if (b[0] == 0xFF && b[1] == 0x25) return Jump::RipIndirect;
    if (b[0] == 0x48 && b[1] == 0xB8 && b[10] == 0xFF && b[11] == 0xE0) return Jump::MovRax;
    return Jump::None;
}

// Where the jump in the 12 bytes `b` read at `at` leads; 0 when they hold no jump or the pointer cannot be read.
// `read_ptr(address, &out)` reads the 8-byte pointer a jmp [rip+d] goes through.
template <class ReadPtr>
uintptr_t jump_target(uintptr_t at, const uint8_t* b, ReadPtr&& read_ptr) {
    int32_t d = 0;
    uint64_t p = 0;
    switch (jump_of(b)) {
        case Jump::Rel32: std::memcpy(&d, b + 1, 4); return at + 5 + static_cast<intptr_t>(d);
        case Jump::RipIndirect:
            std::memcpy(&d, b + 2, 4);
            return read_ptr(at + 6 + static_cast<intptr_t>(d), &p) ? static_cast<uintptr_t>(p) : 0;
        case Jump::MovRax: std::memcpy(&p, b + 2, 8); return static_cast<uintptr_t>(p);
        default: return 0;
    }
}

// Follows the jumps from `entry` (read12(address, bytes) reads 12 bytes) for at most `max` hops into hops[]; the last one
// written is the first address that holds no jump (or the one where reading stopped). Returns the number written (>= 1
// when entry was readable).
template <class Read12, class ReadPtr>
size_t walk(uintptr_t entry, Read12&& read12, ReadPtr&& read_ptr, uintptr_t* hops, size_t max) {
    size_t n = 0;
    uintptr_t at = entry;
    while (n < max) {
        uint8_t b[12];
        if (!read12(at, b)) break;
        hops[n++] = at;
        const uintptr_t next = jump_target(at, b, read_ptr);
        if (!next || next == at) break;
        bool seen = false;  // a loop of jumps: stop there
        for (size_t i = 0; i < n; ++i) seen = seen || hops[i] == next;
        if (seen) break;
        at = next;
    }
    return n;
}

// One-time kiln.log notes on the pad polls through Kiln's hook (the first poll of each hooked export, the first time each
// controller answers connected, its first button): first(bit) is true once per bit. Any thread. It runs at every poll: a
// bit already said costs one plain load, never a write to the shared word (polling threads do not contend for it).
class Once {
    std::atomic<uint32_t> said_{0};
public:
    bool first(uint32_t bit) {
        const uint32_t m = 1u << (bit & 31u);
        if (said_.load(std::memory_order_relaxed) & m) return false;
        return !(said_.fetch_or(m, std::memory_order_acq_rel) & m);
    }
};

}  // namespace kui::xorder
