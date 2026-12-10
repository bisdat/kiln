// SPDX-License-Identifier: MIT
// kiln.combat's lazy fall taps (fall_taps.h, combat.cpp sync_mid_hooks): which taps stay armed, and that a sync racing
// hk_fall_check never drops fallStore between a worker's fallCheck and its fallStore. The worker takes a decided fall in
// two steps (restore count + 1, then pending decisions - 1); every interleaving of those steps with the sync's two
// reads must keep fallStore wanted.
#include <cstdio>
#include <cstdlib>

#include "../fall_taps.h"

namespace {
int failures = 0;
void check(bool ok, const char* why) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", why);
    failures += !ok;
}

// One decided fall in flight on a worker; no listener interest (the listener just dropped FALL).
struct Race {
    int pending = 1, restores = 0, step = 0;
    void worker_step() {
        if (step == 0) ++restores;       // fall_restore_acquire_gen
        else if (step == 1) --pending;   // g_fall_pending.fetch_sub
        ++step;
    }
};
}  // namespace

int main() {
    // the plain cases
    auto never = [] { return false; };
    auto always = [] { return true; };
    kc::FallTapWant w = kc::want_fall_taps(true, true, false, never, never);
    check(w.check && w.store, "a FALL listener arms both taps (store with check)");
    w = kc::want_fall_taps(true, false, false, never, never);
    check(!w.check && !w.store, "no listener, nothing pending: both taps idle");
    w = kc::want_fall_taps(true, false, false, always, never);
    check(w.check && w.store, "a pending decision keeps fallCheck (and so fallStore)");
    w = kc::want_fall_taps(true, false, false, never, always);
    check(!w.check && w.store, "a pending restore keeps fallStore alone");
    w = kc::want_fall_taps(false, true, true, never, always);
    check(!w.check && w.store, "falls turned off: an armed fallStore stays while a restore is pending");
    w = kc::want_fall_taps(false, true, false, never, always);
    check(!w.check && !w.store, "falls off and fallStore never armed: nothing to keep");

    // the race: the worker's two steps at every point around the sync's two reads
    for (int before_first = 0; before_first <= 2; ++before_first) {
        for (int between = 0; before_first + between <= 2; ++between) {
            Race r;
            for (int i = 0; i < before_first; ++i) r.worker_step();
            int order = 0, pending_at = -1, restore_at = -1;
            const kc::FallTapWant got = kc::want_fall_taps(
                true, false, true,
                [&] {
                    pending_at = order++;
                    const bool p = r.pending != 0;
                    for (int i = 0; i < between; ++i) r.worker_step();
                    return p;
                },
                [&] {
                    restore_at = order++;
                    return r.restores != 0;
                });
            char why[160];
            std::snprintf(why, sizeof why,
                          "worker steps %d before / %d between the reads: fallStore stays wanted (pending read first)",
                          before_first, between);
            check(got.store && pending_at == 0 && restore_at == 1, why);
        }
    }

    std::printf("fall taps: %d failure(s)\n", failures);
    return failures ? EXIT_FAILURE : EXIT_SUCCESS;
}
