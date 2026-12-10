// SPDX-License-Identifier: MIT
// kiln.combat's lazy fall taps (combat.cpp sync_mid_hooks): which of fallCheck / fallStore to keep armed. Header-only,
// so the host test (tests/fall_taps_test.cpp) checks the same code.
//
// The order of the two reads matters. hk_fall_check (a job worker) takes a decided fall in two steps: it counts a
// pending restore (fall_restore_acquire_gen) and then drops the pending decision (g_fall_pending.fetch_sub, acq_rel).
// Reading the pending decisions first (acquire) and the restore count second means a sync that sees the decision gone
// also sees the restore it became, so fallStore can never be disarmed between the worker's fallCheck and its fallStore.
#pragma once

namespace kc {

struct FallTapWant {
    bool check = false;  // fallCheck: a listener asked for falls, or a decision is still pending
    bool store = false;  // fallStore: fallCheck is wanted, or a restore is still pending
};

// `fall_pending` and `restore_count` read g_fall_pending and the restore count; they are called in that order, once
// each. `store_armed`: fallStore is armed now (a restore pending keeps it even when falls turned off).
template <typename PendingFn, typename RestoreFn>
FallTapWant want_fall_taps(bool falls_ok, bool fall_interest, bool store_armed, PendingFn&& fall_pending,
                           RestoreFn&& restore_count) {
    const bool pending_decision = fall_pending();  // first: see the header comment
    const bool pending_restore = restore_count();
    FallTapWant w;
    w.check = falls_ok && (fall_interest || pending_decision);
    w.store = (falls_ok && (w.check || pending_restore)) || (store_armed && pending_restore);
    return w;
}

}  // namespace kc
