// SPDX-License-Identifier: MIT
// Host test of xinput_order.h (greeneye-pad-freeze): Kiln's XInput hook waits for the game's start (ArmGate: armed once,
// from any thread; library loads before that make no hook), the hook-jump walk kiln.log's notes use (jmp rel32,
// jmp [rip+d], mov rax + jmp rax, as kiln-greeneye's stub and thunk chain them; loops and unreadable memory stop it), and
// the one-time notes (Once).
#include "../xinput_order.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <map>
#include <thread>
#include <vector>

using namespace kui::xorder;

namespace {
int g_fails = 0, g_checks = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    ++g_checks;
    if (!ok) ++g_fails;
}

// A sparse address space: code bytes and pointers at made-up addresses.
struct Mem {
    std::map<uintptr_t, uint8_t> bytes;
    void put(uintptr_t at, std::vector<uint8_t> b) {
        for (size_t i = 0; i < b.size(); ++i) bytes[at + i] = b[i];
    }
    void put_ptr(uintptr_t at, uint64_t p) {
        for (int i = 0; i < 8; ++i) bytes[at + i] = static_cast<uint8_t>(p >> (8 * i));
    }
    bool read(uintptr_t at, uint8_t* out, size_t n) const {
        for (size_t i = 0; i < n; ++i) {
            auto it = bytes.find(at + i);
            if (it == bytes.end()) return false;
            out[i] = it->second;
        }
        return true;
    }
};
std::vector<uint8_t> rel32(uintptr_t at, uintptr_t to) {
    const int32_t d = static_cast<int32_t>(static_cast<intptr_t>(to) - static_cast<intptr_t>(at + 5));
    std::vector<uint8_t> b{0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90, 0x90};
    std::memcpy(b.data() + 1, &d, 4);
    return b;
}
std::vector<uint8_t> rip_indirect(int32_t d) {
    std::vector<uint8_t> b{0xFF, 0x25, 0, 0, 0, 0};
    std::memcpy(b.data() + 2, &d, 4);
    return b;
}
std::vector<uint8_t> movrax(uint64_t to) {
    std::vector<uint8_t> b{0x48, 0xB8, 0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xE0};
    std::memcpy(b.data() + 2, &to, 8);
    return b;
}
size_t walk_of(const Mem& m, uintptr_t entry, uintptr_t* hops, size_t max) {
    return walk(entry, [&](uintptr_t a, uint8_t* b) { return m.read(a, b, 12); },
                [&](uintptr_t a, uint64_t* p) {
                    uint8_t b[8];
                    if (!m.read(a, b, 8)) return false;
                    std::memcpy(p, b, 8);
                    return true;
                },
                hops, max);
}

void arm_gate() {
    ArmGate g;
    check(!g.after_load(), "gate: before the game's start a library load makes no XInput hook");
    check(g.arm(), "gate: the first arm is the one that hooks what is loaded");
    check(g.after_load(), "gate: after the game's start every load may hook");
    check(!g.arm(), "gate: a second arm (the first UI screen after the swapchain) does nothing");
    ArmGate race;
    std::atomic<int> winners{0};
    std::vector<std::thread> ts;
    for (int i = 0; i < 8; ++i) ts.emplace_back([&] { winners += race.arm() ? 1 : 0; });
    for (auto& t : ts) t.join();
    check(winners == 1 && race.after_load(), "gate: armed from 8 threads at once, exactly one arms");
}

void jumps() {
    check(jump_of(rel32(0x1000, 0x2000).data()) == Jump::Rel32, "jump: E9 rel32");
    std::vector<uint8_t> ind = rip_indirect(0);
    ind.resize(12, 0);
    check(jump_of(ind.data()) == Jump::RipIndirect, "jump: FF 25");
    check(jump_of(movrax(0x1234).data()) == Jump::MovRax, "jump: mov rax, imm64; jmp rax");
    const std::vector<uint8_t> prologue{0x48, 0x89, 0x5C, 0x24, 0x08, 0x48, 0x89, 0x6C, 0x24, 0x10, 0x57, 0x48};
    check(jump_of(prologue.data()) == Jump::None, "jump: xinput1_4's ordinal 100 prologue is no jump");

    // The Kiln-hosted Greeneye chain of 12-10: the export's E9 -> a stub near it (jmp [rip+0] -> thunk) -> the thunk
    // (jmp [rip+10], destination at +16) -> the mod's detour (own code).
    Mem m;
    const uintptr_t entry = 0x7ffd14199bd0, stub = 0x7ffd10000000, thunk = 0x1700000000, detour = 0x7ffd30001000;
    m.put(entry, rel32(entry, stub));
    m.put(stub, rip_indirect(0));
    m.put_ptr(stub + 6, thunk);
    m.put(thunk, rip_indirect(10));
    m.put(thunk + 6, std::vector<uint8_t>(10, 0));
    m.put_ptr(thunk + 16, detour);
    m.put(detour, prologue);
    uintptr_t hops[6] = {};
    const size_t n = walk_of(m, entry, hops, 6);
    check(n == 4 && hops[0] == entry && hops[1] == stub && hops[2] == thunk && hops[3] == detour,
          "walk: E9 -> stub (FF 25) -> thunk (FF 25 +10) -> the mod's detour");
    m.put(detour, movrax(0x7ff900002000));
    m.put(0x7ff900002000, prologue);
    check(walk_of(m, entry, hops, 6) == 5 && hops[4] == 0x7ff900002000, "walk: a mod's mov rax jump is followed too");
    check(walk_of(m, entry, hops, 3) == 3, "walk: stops at the hop limit");
    m.put(0x7ff900002000, rel32(0x7ff900002000, entry));  // a loop back to the entry
    check(walk_of(m, entry, hops, 6) == 5, "walk: a loop of jumps stops where it closes");
    Mem own;
    own.put(entry, prologue);
    check(walk_of(own, entry, hops, 6) == 1 && hops[0] == entry, "walk: an unhooked export is its own code");
    Mem gone;
    gone.put(entry, rel32(entry, stub));  // the stub is not readable
    check(walk_of(gone, entry, hops, 6) == 1, "walk: an unreadable destination ends it at the readable entry");
    Mem none;
    check(walk_of(none, entry, hops, 6) == 0, "walk: an unreadable entry gives nothing");
}

void once() {
    Once o;
    check(o.first(0) && !o.first(0), "once: the first poll of an export is said once");
    check(o.first(8) && o.first(16) && !o.first(8) && !o.first(16), "once: each controller's notes are their own bits");
    Once race;
    std::atomic<int> said{0};
    std::vector<std::thread> ts;
    for (int i = 0; i < 8; ++i) ts.emplace_back([&] { said += race.first(3) ? 1 : 0; });
    for (auto& t : ts) t.join();
    check(said == 1, "once: 8 polling threads, one note");
}
}  // namespace

int main() {
    arm_gate();
    jumps();
    once();
    std::printf("xinput_order: %d checks, %d failed\n", g_checks, g_fails);
    return g_fails ? 1 : 0;
}
