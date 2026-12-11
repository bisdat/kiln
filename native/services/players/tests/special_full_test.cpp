// SPDX-License-Identifier: MIT
// kiln.special_ability's pure logic (special_full_logic.h): the game's test, fire requests and the ring.
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <thread>

#include "../special_full_logic.h"

using namespace kiln::special;

static int g_failed = 0;
#define CHECK(c, m)                                                    \
    do {                                                               \
        if (!(c)) {                                                    \
            std::fprintf(stderr, "FAIL %s:%d %s\n", __FILE__, __LINE__, m); \
            ++g_failed;                                                \
        }                                                              \
    } while (0)

int main() {
    // The game's own test, as at abilities/SpecialAbilityChargeCheck.
    CHECK(game_notifies(90, 100, 100), "crossing the max notifies");
    CHECK(game_notifies(90, 130, 100), "passing the max notifies");
    CHECK(!game_notifies(100, 100, 100), "already full at the start: no notification");
    CHECK(!game_notifies(40, 60, 100), "below the max: none");
    CHECK(can_force(40, 100) && !can_force(100, 100), "a fire needs the step to start below the max");
    CHECK(static_cast<int32_t>(kForcedValue) >= 100 && static_cast<int32_t>(kForcedValue) > 0,
          "the forced value passes any positive max as an int32");

    // Observe: natural crossings recorded, nothing forced.
    Fires fires;
    Ring ring;
    bool rec = false;
    CHECK(!decide({40, 60, 100, 1, 7}, fires, ring, 1000, &rec) && !rec, "no crossing, no request: nothing");
    CHECK(!decide({90, 100, 100, 1, 7}, fires, ring, 1000, &rec) && rec, "a natural crossing is recorded, not forced");
    KilnSpecialFull out[8]{};
    uint32_t n = 0;
    uint64_t last = 0;
    ring.copy(0, out, 8, &n, &last);
    CHECK(n == 1 && last == 1 && out[0].entity == 7 && out[0].world == 1 && out[0].previous == 90 && out[0].value == 100 &&
              out[0].max == 100 && out[0].flags == 0 && out[0].seq == 1 && out[0].size == sizeof(KilnSpecialFull),
          "the record carries entity, world and the three values");

    // Fire: taken once, for the right world and entity, within its time.
    fires.add({1, 7, KILN_SPECIAL_WORLD_PREDICTION, 3000});
    CHECK(fires.pending() == 1, "one pending");
    CHECK(!decide({40, 60, 100, KILN_SPECIAL_WORLD_SERVER, 7}, fires, ring, 1000, &rec) && !rec,
          "the server world's run does not take a prediction request");
    CHECK(!decide({40, 60, 100, KILN_SPECIAL_WORLD_PREDICTION, 8}, fires, ring, 1000, &rec) && !rec,
          "another entity does not take it");
    CHECK(!decide({100, 100, 100, KILN_SPECIAL_WORLD_PREDICTION, 7}, fires, ring, 1000, &rec) && !rec && fires.pending() == 1,
          "full at the start: the game's test cannot pass, the request waits");
    CHECK(decide({40, 60, 100, KILN_SPECIAL_WORLD_PREDICTION, 7}, fires, ring, 1000, &rec) && rec && fires.pending() == 0,
          "the matching run is forced and the request is used up");
    ring.copy(1, out, 8, &n, &last);
    CHECK(n == 1 && last == 2 && (out[0].flags & KILN_SPECIAL_FULL_FIRED) && out[0].value == 60,
          "the forced notification is marked FIRED with the game's real value");
    CHECK(!decide({40, 61, 100, KILN_SPECIAL_WORLD_PREDICTION, 7}, fires, ring, 1001, &rec) && !rec, "one request, one fire");

    // entity 0: the first run of that world.
    fires.add({1, 0, KILN_SPECIAL_WORLD_PREDICTION, 3000});
    CHECK(decide({10, 11, 100, KILN_SPECIAL_WORLD_PREDICTION, 99}, fires, ring, 1000, &rec), "entity 0 matches the first run");

    // A natural crossing meets a waiting request.
    fires.add({1, 5, KILN_SPECIAL_WORLD_PREDICTION, 3000});
    CHECK(!decide({95, 100, 100, KILN_SPECIAL_WORLD_PREDICTION, 5}, fires, ring, 1000, &rec) && rec && fires.pending() == 0,
          "the game notifies anyway: no forcing, the request is met");

    // Expiry and owner retirement.
    fires.add({1, 5, KILN_SPECIAL_WORLD_PREDICTION, 3000});
    CHECK(!decide({10, 11, 100, KILN_SPECIAL_WORLD_PREDICTION, 5}, fires, ring, 3000, &rec) && fires.pending() == 0,
          "an expired request is dropped, not fired");
    fires.add({4, 5, KILN_SPECIAL_WORLD_PREDICTION, 9000});
    fires.add({6, 5, KILN_SPECIAL_WORLD_PREDICTION, 9000});
    fires.retire_owner(4);
    CHECK(fires.pending() == 1, "an unloading owner's requests go");
    fires.expire(9000);
    CHECK(fires.pending() == 0, "expire drops what is due");

    // The ring keeps the newest KILN_SPECIAL_RING records.
    Ring big;
    for (int i = 0; i < 100; ++i) big.push(KilnSpecialFull{});
    KilnSpecialFull many[128]{};
    big.copy(0, many, 128, &n, &last);
    CHECK(n == KILN_SPECIAL_RING && last == 100 && many[0].seq == 100 - KILN_SPECIAL_RING + 1 && many[n - 1].seq == 100,
          "a late reader gets the newest 64, oldest first");
    big.copy(98, many, 128, &n, &last);
    CHECK(n == 2 && many[0].seq == 99, "a reader after seq 98 gets 99 and 100");
    big.copy(100, many, 128, &n, &last);
    CHECK(n == 0 && last == 100, "nothing new");
    big.copy(0, many, 3, &n, &last);
    CHECK(n == 3, "capacity limits");

    // Job threads record while a reader copies.
    Ring shared;
    Fires none;
    std::thread a([&] {
        bool r = false;
        for (int i = 0; i < 5000; ++i) decide({0, 100, 100, 0, 1}, none, shared, 0, &r);
    });
    std::thread b([&] {
        bool r = false;
        for (int i = 0; i < 5000; ++i) decide({0, 100, 100, 1, 2}, none, shared, 0, &r);
    });
    uint64_t seen = 0;
    bool ordered = true;
    while (seen < 10000) {
        KilnSpecialFull buf[16];
        uint32_t c = 0;
        uint64_t l = 0;
        shared.copy(seen, buf, 16, &c, &l);
        for (uint32_t i = 0; i < c; ++i) {
            if (buf[i].seq <= seen) ordered = false;
            seen = buf[i].seq;
        }
        if (c == 0 && l == 10000) break;
    }
    a.join();
    b.join();
    CHECK(ordered && shared.last() == 10000, "concurrent records: unique increasing sequence numbers");

    // Fire requests added on one thread (a mod's Fire) while two job threads run the test: every request is taken
    // exactly once (also run under TSan by run.sh).
    Fires racing;
    Ring sink;
    constexpr int kRequests = 2000;
    std::atomic<int> forced{0};
    std::atomic<bool> added{false};
    std::thread adder([&] {
        for (int i = 0; i < kRequests; ++i) racing.add({1, 3, KILN_SPECIAL_WORLD_PREDICTION, UINT64_MAX});
        added.store(true);
    });
    auto job = [&] {
        bool r = false;
        while (!added.load() || racing.pending() != 0) {
            if (decide({10, 11, 100, KILN_SPECIAL_WORLD_PREDICTION, 3}, racing, sink, 1000, &r)) forced.fetch_add(1);
        }
    };
    std::thread j1(job), j2(job);
    adder.join();
    j1.join();
    j2.join();
    CHECK(forced.load() == kRequests && racing.pending() == 0 && sink.last() == static_cast<uint64_t>(kRequests),
          "concurrent fires: each request forces exactly one run");

    if (g_failed) {
        std::fprintf(stderr, "special_full_test: %d failed\n", g_failed);
        return 1;
    }
    std::printf("special_full_test: passed\n");
    return 0;
}
