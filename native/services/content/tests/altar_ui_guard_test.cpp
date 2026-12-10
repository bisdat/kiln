// SPDX-License-Identifier: MIT
#define __except(x) catch (...)
#include "../registry/altar_ui_guard.cpp"
#include <string_view>
#include <array>
#include <cassert>
#include <cstdio>

using kc::registry::altar_ui::Layout;
using kc::registry::altar_ui::checked_base;

static void layout_tests() {
    const Layout layout{8, 16, 80, 32, 32};
    assert(layout.valid(40, 48, 56));
    assert(!layout.valid(40, 48, 64));
    assert(!(Layout{8, 24, 80, 32, 32}).valid(40, 48, 56));
    assert(!(Layout{8, 16, 64, 32, 32}).valid(40, 48, 56));
    assert(!(Layout{INT64_MAX, INT64_MIN, 80, 32, 32}).valid(40, 48, 56));
    // limits/ui.allocator (since 0.2.0-dev.32.16): the grow callback's allocator word, the one after grow
    assert(!(Layout{8, 16, 80, 32, 24}).valid(40, 48, 56));
    assert(!(Layout{8, 16, 80, 32, 40}).valid(40, 48, 56));
    assert(!(Layout{8, 16, 80, 32, -1}).valid(40, 48, 56));
    assert(!(Layout{8, 16, 80, 32, INT64_MAX}).valid(40, 48, 56));
    assert((Layout{8, 16, 64, 24, 32}).valid(32, 40, 48));   // the stride reaches the allocator word's end
    assert(!(Layout{8, 16, 56, 24, 32}).valid(32, 40, 48));  // it does not

    std::array<uintptr_t, 20> bases{};
    std::array<uintptr_t, 3> ui{0, reinterpret_cast<uintptr_t>(bases.data()), 2};
    const auto state = reinterpret_cast<uintptr_t>(ui.data());
    auto* list = bases.data() + 14;  // base 1, offset 32
    list[2] = 32;
    list[1] = 31;
    assert(checked_base(layout, state, 1) == 1);
    list[1] = 32;
    assert(checked_base(layout, state, 1) == 2);
    list[4] = 1;  // a flag without an allocator
    assert(checked_base(layout, state, 1) == 2);
    list[4] = 0x1000;
    assert(checked_base(layout, state, 1) == 1);
    assert(checked_base(layout, state, 2) == 2);
    ui[1] = 0;
    assert(checked_base(layout, state, 1) == 1);
    assert(checked_base(layout, 0, 1) == 1);
}

namespace {
using namespace std::literals;
constexpr KilnOwner owner = 5;
constexpr uintptr_t site = 0x1000, next = site + 0x200;
KilnApi api{};
KilnCapsApi caps{};
KilnHooksApi hooks{};
KilnGateFunctionsApi gf_api{};
uint32_t side = KILN_SIDE_CLIENT, state = KILN_CODE_ORIGINAL, reason = 0;
int64_t allocator = 32;     // limits/ui.allocator as the build's grow callback reads it
std::string_view lost;      // a limits/ui.* constant this build did not resolve
bool have_layout = true, hook_ok = true;
int installs = 0, notices = 0, reads = 0, revokes = 0;
uint32_t after_install = KILN_CODE_MANAGED, tail = KILN_CODE_ORIGINAL;
uintptr_t skip = next;
std::string held, missing, detail;
KilnGameTapFn cb = nullptr;
void* cb_user = nullptr;
KilnGameFuncDestroyFn cb_destroy = nullptr;
// cmp r15,[r13+16]; jae site+0x200; mov r14,[r13+8]; imul rsi,rax,80
uint8_t code[] = {0x4d,0x3b,0xbd,0x10,0,0,0,0x0f,0x83,0xf3,1,0,0,0x4d,0x8b,0xb5,8,0,0,0,0x48,0x69,0xf0,80,0,0,0};
std::string_view view(KilnStr s) { return {s.ptr, s.len}; }

void api_setup() {
    api.size = sizeof api;
    api.side = [] { return side; };
    api.service = [](KilnStr n, uint32_t) -> const void* {
        if (view(n) == "kiln.caps") return &caps;
        if (view(n) == KILN_GATE_FUNCTIONS_SERVICE) return &gf_api;
        return &hooks;
    };
    api.feature = [](KilnStr n) { assert(view(n) == "limits.altar_ui_layout"); return have_layout; };
    api.symbol = [](KilnStr n, uintptr_t* address) -> KilnResult {
        if (view(n) == "limits/AltarUiNext") *address = skip;
        else return KILN_ERR_NOT_FOUND;
        return KILN_OK;
    };
    api.constant = [](KilnStr n, int64_t* v) -> KilnResult {
        const std::pair<std::string_view, int64_t> values[] = {
            {"array",8},{"count",16},{"stride",80},{"list",32},{"used",40},{"capacity",48},{"grow",56},{"allocator",allocator}};
        for (const auto& [field,value] : values)
            if (view(n) == std::string("limits/ui.") + std::string(field) && field != lost) { *v = value; return KILN_OK; }
        return KILN_ERR_NOT_FOUND;
    };
    api.log = [](KilnOwner o, int32_t, KilnStr s) {
        assert(o == owner);
        if (view(s).find("Surplus altars were left out") != std::string_view::npos) ++notices;
    };
    caps.header = {sizeof caps,1};
    caps.find = [](KilnStr n, KilnCapRow* row) -> KilnResult {
        if (view(n) == missing) return KILN_ERR_NOT_FOUND;
        if (view(n) == held) {
            row->state = KILN_CAP_UNAVAILABLE; row->reason = KILN_CAP_REASON_POLICY;
            constexpr auto why = "game test pending: fixture"sv;
            row->text = {why.data(), why.size()};
        } else row->state = KILN_CAP_AVAILABLE;
        return KILN_OK;
    };
    caps.report = [](KilnOwner o, KilnStr n, uint32_t s, uint32_t r, KilnStr why) -> KilnResult {
        assert(o == owner && view(n) == "limits.altar_ui_guard");
        assert(s == (r == KILN_CAP_REASON_NONE ? KILN_CAP_AVAILABLE : KILN_CAP_UNAVAILABLE));
        detail = view(why); reason = r; return KILN_OK;
    };
    hooks.header = {sizeof hooks,2};
    hooks.read_original = [](uintptr_t at, void* dst, size_t size) -> KilnResult {
        assert(at == site && size == sizeof code);
        ++reads; std::memcpy(dst, code, size); return KILN_OK;
    };
    hooks.code_state = [](uintptr_t at, size_t size, uint32_t* s, uint64_t* gen) -> KilnResult {
        assert(at == site || (cb && at == site + 20));
        assert(size == next - at + 35);
        *s = cb ? (at == site ? after_install : tail) : state; *gen = 1; return KILN_OK;
    };
    gf_api.header = {sizeof gf_api, KILN_GATE_FUNCTIONS_VERSION};
    gf_api.tap_info = [](uint32_t sid, uint32_t ti, KilnGameFuncTapInfo* out) -> KilnResult {
        if (sid != kiln::gate::functions::limits::altarUiFill::kStableId ||
            ti != kiln::gate::functions::limits::altarUiFill::tap_fillGuard::kTapIndex)
            return KILN_ERR_NOT_FOUND;
        out->address = site;
        out->state = KILN_GF_STATE_RESOLVED;
        return KILN_OK;
    };
    gf_api.subscribe_tap = [](KilnOwner o, const KilnGameFuncTapDesc* desc, KilnGameTapFn fn, void* user, KilnHandle* out) -> KilnResult {
        assert(o == owner && desc && desc->func_id == kiln::gate::functions::limits::altarUiFill::kStableId);
        assert((desc->flags & KILN_GF_SUB_CHECKED) != 0);
        ++installs;
        if (!hook_ok) return KILN_HOOKS_ERR_UNCHECKED;
        cb = fn; cb_user = user; cb_destroy = desc->destroy_user; *out = 1;
        KilnRegisters regs{}; // the callback may already fire while subscribe_tap is returning
        regs.r13 = 1;
        cb(&regs, 0, user);
        assert(regs.r15 == 0);
        return KILN_OK;
    };
    gf_api.unsubscribe = [](KilnHandle h) -> KilnResult {
        assert(h == 1);
        if (cb_destroy) cb_destroy(cb_user);
        cb = nullptr; cb_user = nullptr; cb_destroy = nullptr;
        ++revokes;
        return KILN_OK;
    };
}

void expect(uint32_t r) {
    reason = UINT32_MAX;
    kc::registry::altar_ui::arm(&api, owner);
    assert(reason == r && !detail.empty());
}

void install_tests() {
    api_setup();
    side = KILN_SIDE_SERVER; expect(KILN_CAP_REASON_WRONG_SIDE); side = KILN_SIDE_CLIENT;
    for (const char* name : {"limits.altar_ui_guard","limits.altar_ui_layout","kiln.hooks","hooks.code_state","hooks.read_original"}) {
        held = name; expect(KILN_CAP_REASON_POLICY);
        if (held != "limits.altar_ui_guard") assert(detail.find(name) != std::string::npos);
    }
    held.clear();
    missing = "hooks.read_original"; expect(KILN_CAP_REASON_SERVICE_MISSING); missing.clear();
    have_layout = false; expect(KILN_CAP_REASON_SYMBOL_MISSING); have_layout = true;
    // Since 0.2.0-dev.32.16 the allocator word is the build's capture: without it, or with one that is not the word
    // after grow, the guard stays out (nothing read, nothing installed) with the layout's reason.
    lost = "allocator"; expect(KILN_CAP_REASON_SYMBOL_MISSING); lost = {};
    assert(detail.find("layout could not be verified") != std::string::npos);
    for (int64_t bad : {24, 40, 0, -8}) { allocator = bad; expect(KILN_CAP_REASON_SYMBOL_MISSING); }
    allocator = 32;
    assert(reads == 0 && installs == 0);
    for (auto bad : {KILN_CODE_MANAGED, KILN_CODE_FOREIGN, KILN_CODE_UNKNOWN}) {
        state = bad; expect(KILN_CAP_REASON_FAULTED);
    }
    state = KILN_CODE_ORIGINAL;
    for (size_t pos : {2,3,8,9,15,16,22,23}) {
        code[pos] ^= 1; expect(KILN_CAP_REASON_FAULTED); code[pos] ^= 1;
    }
    skip = site + 100; expect(KILN_CAP_REASON_FAULTED); skip = next;
    assert(installs == 0);
    hook_ok = false; expect(KILN_CAP_REASON_FAULTED); assert(installs == 1 && !cb);
    hook_ok = true;
    after_install = KILN_CODE_FOREIGN; expect(KILN_CAP_REASON_FAULTED); assert(!cb && revokes == 1);
    after_install = KILN_CODE_MANAGED;
    tail = KILN_CODE_MANAGED; expect(KILN_CAP_REASON_FAULTED); assert(!cb && revokes == 2);
    tail = KILN_CODE_ORIGINAL;
    expect(KILN_CAP_REASON_NONE); expect(KILN_CAP_REASON_NONE);
    assert(installs == 4 && cb);
}

void world_tests() {
    std::array<uintptr_t, 20> bases{};
    std::array<uintptr_t, 3> ui{0,reinterpret_cast<uintptr_t>(bases.data()),2};
    auto tick = [&](uintptr_t id, uintptr_t index, uintptr_t expected) {
        KilnRegisters regs{};
        std::memset(&regs, 0xa5, sizeof regs);
        regs.r13 = reinterpret_cast<uintptr_t>(ui.data()); regs.r15 = id; regs.rax = index;
        KilnRegisters want = regs; want.r15 = expected;
        cb(&regs, 0, cb_user);
        assert(std::memcmp(&want, &regs, sizeof regs) == 0);
    };
    for (unsigned world = 0; world < 2; ++world) {  // a new local or remote world, same installed hook
        bases.fill(0); bases[6] = 32; bases[16] = 32;
        for (unsigned n = 0; n < 128; ++n) {
            const bool full = n >= 32;
            tick(0, 0, full ? 2 : 0);
            if (!full) ++bases[5];
        }
        assert(bases[5] == 32 && notices == 1);
        tick(1,1,1); // another base still has room
        bases[15] = 32; bases[18] = 1; tick(1,1,2);
        bases[18] = 0x1001; tick(1,1,1); // game-owned growable list
        tick(0,1,0); tick(2,2,2); tick(255,255,255);
    }
}
} // namespace

int main() {
    layout_tests();
    install_tests();
    world_tests();
    std::puts("altar UI guard: layout, capability/installation failures, register preservation, two worlds, 128 fills, first overflow notice passed");
}
