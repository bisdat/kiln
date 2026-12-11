// SPDX-License-Identifier: MIT
// Exercise the production thunk, extracted by run.sh, with a fake VM dispatch.
#include <atomic>
#include <cassert>
#include <cstdint>
#include <cstdio>
struct NativeResult { uint8_t error; uint32_t zero; uint8_t value; };
struct ArgSlice {};
struct NativeCtx { uint32_t site = 0; };
std::atomic<uint32_t> g_inflight{0};
thread_local NativeCtx* t_ctx = nullptr;
thread_local int t_slot = -1;
thread_local bool t_orig_ran = false, t_in_game = false;
thread_local int32_t t_stage = 0;
struct OwnerGate;
thread_local OwnerGate* t_gate = nullptr;
thread_local int t_inside = -1;
thread_local NativeCtx* t_route_ctx = nullptr;  // since 0.2.0-dev.32.37: a router's call (dispatch_routed sets them)
thread_local uint32_t t_route_site = 0;
int seh_dispatch(int, NativeResult*, ArgSlice*, NativeCtx*);
int g_fault_slot = -1;
void on_fault(int slot, NativeResult*, ArgSlice*, NativeCtx*) { g_fault_slot = slot; }
#include "thunk_under_test.h"
int seh_dispatch(int slot, NativeResult*, ArgSlice* args, NativeCtx* ctx) {
    if (slot == 2 || slot == 3) {  // a router (2, 3): the routed native runs with the program's own site
        t_slot = 200;              // dispatch_routed: the routed native's slot
        t_route_ctx = ctx;
        t_route_site = ctx->site;
        ctx->site = 0x0abc;
        return slot == 3;  // 3: the native's handler faults
    }
    if (slot == 0) {
        t_stage = 2; // outer After: original was suppressed, CallOriginal must remain forbidden
        NativeResult nested{};
        thunk<1>(&nested, args, ctx);
        assert(t_stage == 2);
        assert(t_slot == 0 && !t_orig_ran && !t_in_game);
        assert(g_inflight == 1);
    } else {
        t_stage = 0; // nested wrapped dispatch resets its stage to Before
        t_orig_ran = true;
    }
    return 0;
}
int main() {
    NativeResult out{};
    ArgSlice args;
    NativeCtx ctx;
    thunk<0>(&out, &args, &ctx);
    assert(g_inflight == 0 && t_slot == -1 && t_stage == 0);
    // since 0.2.0-dev.32.37: a router's call puts the site Kiln numbered back, also after a fault, which is answered as
    // the routed native's (its slot, not the router's)
    NativeCtx routed{0x4B000007u};
    thunk<2>(&out, &args, &routed);
    assert(routed.site == 0x4B000007u && t_route_ctx == nullptr && t_slot == -1 && g_fault_slot == -1);
    thunk<3>(&out, &args, &routed);
    assert(routed.site == 0x4B000007u && t_route_ctx == nullptr && t_slot == -1 && g_fault_slot == 200);
    puts("thunk_test: nested stage, latch, slot, in-flight and routed-site restoration passed");
}
