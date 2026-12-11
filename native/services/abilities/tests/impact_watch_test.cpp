// SPDX-License-Identifier: MIT
// Host tests of kiln.abilities' impact pool watch (impact_watch.h, since 0.2.0-dev.29.19; inbox 116): the layout check,
// the threshold crossings with their hysteresis, the per-program counts and their top five, the oldest-K pick and the
// lock-free age table (insert, overwrite, clear, full, wrap), and the control file's words. Since 0.2.0-dev.31.33
// (kiln#116): an instance's fate (owned, ending, replaced, gone), the creation ring (order, lapping, four writers), the
// sampling stride, the makers, the per-instance maker table and the counts by program and maker.
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <thread>
#include <vector>

#include "impact_watch.h"

using namespace kab::iw;

static int g_fail = 0;
static void check(bool ok, const char* what) {
    if (!ok) {
        std::printf("FAIL: %s\n", what);
        ++g_fail;
    }
}

constexpr uint64_t MiB = 1024 * 1024;

static void test_layout() {
    Reading r{1 * MiB, 2 * MiB, 16 * MiB, 10, 20};
    check(check_layout(r) == Layout::Ok, "a 16 MiB pool at 1 MiB used is sane");
    check(check_layout(Reading{0, 0, 16 * MiB, 0, 0}) == Layout::Ok, "an empty pool is sane");
    check(check_layout(Reading{16 * MiB, 16 * MiB, 16 * MiB, 1144, 1144}) == Layout::Ok, "a full pool is sane");
    check(check_layout(Reading{0, 0, 32 * MiB, 0, 0}) == Layout::Ok, "another power of two (32 MiB) is sane");
    check(check_layout(Reading{0, 0, 0, 0, 0}) == Layout::BadCapacity, "capacity 0 fails");
    check(check_layout(Reading{0, 0, 16 * MiB + 8, 0, 0}) == Layout::BadCapacity, "a capacity that is no power of two fails");
    check(check_layout(Reading{0, 0, 512 * 1024, 0, 0}) == Layout::BadCapacity, "below 1 MiB fails");
    check(check_layout(Reading{0, 0, 2048 * MiB, 0, 0}) == Layout::BadCapacity, "above 1 GiB fails");
    check(check_layout(Reading{0, 0, 1024 * MiB, 0, 0}) == Layout::Ok, "1 GiB is the largest sane capacity");
    check(check_layout(Reading{0, 0, 1 * MiB, 0, 0}) == Layout::Ok, "1 MiB is the smallest sane capacity");
    check(check_layout(Reading{16 * MiB + 1, 16 * MiB + 1, 16 * MiB, 0, 0}) == Layout::UsedOverCapacity, "used over capacity fails");
    check(check_layout(Reading{2 * MiB, 1 * MiB, 16 * MiB, 0, 0}) == Layout::PeakUnderUsed, "peak under used fails");
    check(check_layout(Reading{1 * MiB, 17 * MiB, 16 * MiB, 0, 0}) == Layout::UsedOverCapacity, "peak over capacity fails");
    check(check_layout(Reading{1 * MiB, 1 * MiB, 16 * MiB, 21, 20}) == Layout::LiveOverPeak, "live over its peak fails");
    check(check_layout(Reading{1 * MiB, 1 * MiB, 16 * MiB, 0, 1u << 24}) == Layout::LiveOverPeak, "an absurd instance peak fails");
    check(check_layout(Reading{1 * MiB, 1 * MiB, 16 * MiB, 0, (1u << 24) - 1}) == Layout::Ok, "an instance peak under 2^24 is sane");
    check(std::strlen(layout_text(Layout::LiveOverPeak)) > 0 && std::strcmp(layout_text(Layout::Ok), "ok") == 0, "layout texts");
    check(used_pct(Reading{4 * MiB, 8 * MiB, 16 * MiB, 0, 0}) == 25.0 && peak_pct(Reading{4 * MiB, 8 * MiB, 16 * MiB, 0, 0}) == 50.0,
          "percentages of capacity");
    check(used_pct(Reading{4 * MiB, 8 * MiB, 0, 0, 0}) == 0.0, "no capacity: 0 %");
}

static void test_thresholds() {
    Thresholds t;
    check(t.step(10) == kNone && t.step(49.99) == kNone, "under 50 %: nothing");
    check(t.step(50) == kWarn50, "50 % warns once");
    check(t.step(60) == kNone && t.step(50) == kNone, "and not again");
    check(t.step(30) == kNone, "a drop before 75 % says nothing");
    check(t.step(55) == kNone, "crossing 50 % again in the same session says nothing");
    check(t.step(75) == kWarn75, "75 % warns once");
    check(t.step(74) == kNone && t.step(80) == kNone, "and not again");
    check(t.step(40) == kNone, "40 % is not under 40 %");
    check(t.step(39.9) == kRecovered, "under 40 % after 75 %: recovered, once");
    check(t.step(10) == kNone && t.step(39) == kNone, "recovered only once");
    check(t.step(90) == kWarn90, "90 % warns once, also after a recovery");
    check(t.step(20) == kNone, "no second recovery line in the session");
    Thresholds j;
    check(j.step(95) == (kWarn50 | kWarn75 | kWarn90), "a jump past every level reports each of them");
    check(highest(kWarn50 | kWarn75 | kWarn90) == 90 && highest(kWarn50) == 50 && highest(kWarn75) == 75 && highest(kNone) == 0,
          "the highest level crossed");
    j.reset();
    check(j.step(51) == kWarn50, "reset: a new session warns again");
    Thresholds k;
    check(k.step(76) == (kWarn50 | kWarn75) && k.step(39) == kRecovered, "recovery after 75 % reached in one jump");
}

static void test_counts() {
    ProgramCounts<8> c;
    for (int i = 0; i < 5; ++i) c.add(0xAAAA);
    for (int i = 0; i < 3; ++i) c.add(0xBBBB);
    c.add(0xCCCC);
    for (int i = 0; i < 3; ++i) c.add(0x1111);
    c.add(0);  // no program: counted like any other id
    Top top[5];
    const size_t n = c.top(top, 5);
    check(n == 5, "five distinct programs");
    check(top[0].id == 0xAAAA && top[0].count == 5, "the most live instances first");
    check(top[1].id == 0x1111 && top[1].count == 3 && top[2].id == 0xBBBB && top[2].count == 3, "ties: the lower id first");
    check(top[3].count == 1 && top[4].count == 1 && top[3].id == 0 && top[4].id == 0xCCCC, "the singles last, by id");
    check(c.total() == 13 && c.distinct() == 5 && c.overflow() == 0, "totals");
    Top two[2];
    check(c.top(two, 2) == 2 && two[0].id == 0xAAAA && two[1].id == 0x1111, "top 2 of 5");
    ProgramCounts<4> small;
    for (uint32_t id = 1; id <= 6; ++id) small.add(id);
    check(small.distinct() == 4 && small.overflow() == 2 && small.total() == 6, "a full table counts the overflow");
    small.add(1);
    Top one[1];
    check(small.top(one, 1) == 1 && one[0].id == 1 && one[0].count == 2, "an id already in a full table still counts");
    small.clear();
    check(small.distinct() == 0 && small.total() == 0 && small.overflow() == 0 && small.top(one, 1) == 0, "clear");
}

static void test_oldest() {
    OldestK<3> o;
    o.offer(10, 500);
    o.offer(11, 100);
    o.offer(12, kUnknownAge);
    o.offer(13, 300);
    o.offer(14, 50);
    check(o.size() == 3, "keeps K");
    check(o.at(0).key == 14 && o.at(1).key == 11 && o.at(2).key == 13, "the oldest (smallest creation time) first");
    OldestK<3> u;
    u.offer(1, kUnknownAge);
    u.offer(2, 7);
    u.offer(3, kUnknownAge);
    u.offer(4, kUnknownAge);
    check(u.size() == 3 && u.at(0).key == 2 && u.at(1).key == 1 && u.at(2).key == 3, "unknown ages after known ones, first seen first");
    u.clear();
    check(u.size() == 0, "clear");
}

static void test_age_table() {
    AgeTable<16, 4> t;
    check(t.find(key_of(1, 0x01000005)) == nullptr, "empty: not found");
    check(t.insert_id(key_of(1, 0x01000005), 0x01000005, 1000), "insert");
    const auto* e = t.find(key_of(1, 0x01000005));
    check(e && stamp_id(e->stamp.load()) == 0x01000005 && stamp_ms(e->stamp.load()) == 1000, "the full id and the time");
    // the same slot reused with a new generation: one entry, the newer instance
    check(t.insert_id(key_of(1, 0x02000005), 0x02000005, 2000), "reuse");
    e = t.find(key_of(1, 0x02000005));
    check(e && stamp_id(e->stamp.load()) == 0x02000005 && stamp_ms(e->stamp.load()) == 2000 && t.used() == 1,
          "a reused slot overwrites its entry");
    check(key_of(1, 0x01000005) == key_of(1, 0x02000005) && key_of(1, 5) != key_of(2, 5), "the key: system and slot, no generation");
    // full: 16 slots, probe 4 -> keys pile into one probe window
    AgeTable<16, 4> f;
    std::vector<uint64_t> same;
    for (uint32_t id = 1; same.size() < 6 && id < 100000; ++id)
        if (AgeTable<16, 4>::home(key_of(1, id)) == 3) same.push_back(key_of(1, id));
    check(same.size() == 6, "found keys with one home");
    for (int i = 0; i < 4; ++i) check(f.insert(same[i], 10 + i), "fills the probe window");
    check(!f.insert(same[4], 99) && f.full() == 1, "a fifth key with the same home: full, counted");
    check(f.find(same[4]) == nullptr && f.find(same[3]) != nullptr, "the refused key is not there; the others are");
    // clear one system: tombstones that inserts reuse and lookups skip
    f.clear_system(1);
    check(f.find(same[0]) == nullptr && f.used() == 0, "clear_system removes that system's entries");
    check(f.insert(same[4], 5) && f.find(same[4]) && stamp_ms(f.find(same[4])->stamp.load()) == 5, "a tombstone is reused");
    // remove keeps the probe chain: an entry after a removed one is still found
    AgeTable<16, 4> r;
    for (int i = 0; i < 3; ++i) r.insert(same[i], 100 + i);
    r.remove(same[0]);
    check(r.find(same[0]) == nullptr && r.find(same[2]) && stamp_ms(r.find(same[2])->stamp.load()) == 102, "remove keeps the chain");
    check(r.insert(same[2], 7) && r.used() == 2, "re-inserting an existing key after a tombstone does not duplicate it");
    // wrap: a home at the last slot probes on at slot 0
    AgeTable<16, 4> w;
    std::vector<uint64_t> last;
    for (uint32_t id = 1; last.size() < 3 && id < 100000; ++id)
        if (AgeTable<16, 4>::home(key_of(2, id)) == 15) last.push_back(key_of(2, id));
    check(last.size() == 3, "found keys whose home is the last slot");
    for (int i = 0; i < 3; ++i) check(w.insert(last[i], 1 + i), "insert at the end");
    check(w.slot_of(last[1]) == 0 && w.slot_of(last[2]) == 1, "the probe wraps to slot 0");
    check(w.find(last[2]) && stamp_ms(w.find(last[2])->stamp.load()) == 3, "and is found there");
    // other system's entries survive a clear
    w.insert(key_of(1, 77), 9);
    w.clear_system(2);
    check(w.find(key_of(1, 77)) && w.find(last[0]) == nullptr, "clear_system leaves the other system alone");
    // age arithmetic wraps with the 32-bit millisecond clock
    check(age_ms(0xFFFFFF00u, 0x100u) == 0x200u && age_ms(1000, 3500) == 2500, "age across the clock's wrap");
}

static void test_age_table_threads() {
    static AgeTable<4096, 64> t;
    std::vector<std::thread> th;
    for (uint32_t s = 0; s < 4; ++s)
        th.emplace_back([s] {
            for (uint32_t i = 0; i < 500; ++i) t.insert(key_of(1 + (s & 1), s * 1000 + i), s * 100000 + i);
        });
    for (auto& x : th) x.join();
    uint32_t found = 0;
    for (uint32_t s = 0; s < 4; ++s)
        for (uint32_t i = 0; i < 500; ++i)
            if (const auto* e = t.find(key_of(1 + (s & 1), s * 1000 + i)))
                found += stamp_ms(e->stamp.load()) == s * 100000 + i;
    check(found == 2000 && t.full() == 0, "four writers: every entry there once, with its own time");
}

static void test_control() {
    check(parse_control("dump") == Control::Dump && parse_control("dump\r\n") == Control::Dump && parse_control("  DUMP ") == Control::Dump,
          "dump");
    check(parse_control("off") == Control::Off && parse_control("Off\n") == Control::Off, "off");
    check(parse_control("") == Control::None && parse_control("on") == Control::None && parse_control("dumpster") == Control::None &&
              parse_control("offset") == Control::None,
          "anything else: nothing");
}

static void test_fate() {
    check(fate_of(0x01, true, 0x0700000a, 0x0700000a) == Fate::Owned, "its entity's Impact runs it: owned");
    check(fate_of(0x01, false, 0, 0x0700000a) == Fate::Gone, "no Impact on its entity: gone");
    check(fate_of(0x01, true, 0x0800000a, 0x0700000a) == Fate::Replaced, "its entity's Impact runs another instance: replaced");
    check(fate_of(0x01, true, 0, 0x0700000a) == Fate::Replaced, "an Impact whose instance is 0 does not run it either");
    check(fate_of(0x81, false, 0, 0x0700000a) == Fate::Ending && fate_of(0x80, true, 0x0800000a, 0x0700000a) == Fate::Ending,
          "ShutdownScheduled: the game ends it at its next simulation step, whatever its entity");
    check(orphaned(Fate::Gone) && orphaned(Fate::Replaced) && !orphaned(Fate::Owned) && !orphaned(Fate::Ending),
          "orphaned: gone or replaced, the two the game never ends");
    check(std::strcmp(fate_text(Fate::Gone), "impact entity gone") == 0 && std::strlen(fate_text(Fate::Replaced)) > 0 &&
              std::strlen(fate_text(Fate::Owned)) > 0 && std::strlen(fate_text(Fate::Ending)) > 0,
          "fate texts");
}

static void test_made_ring() {
    static MadeRing<8> r;
    MadeReader<8> rd;
    Made m{};
    check(!rd.pop(r, &m), "empty: nothing");
    for (uint32_t i = 1; i <= 5; ++i) r.push(0x01000000u | i, 175368754u, 109050 + i, 1000 + i);
    uint32_t got = 0, ok = 0;
    while (rd.pop(r, &m)) ok += m.id == (0x01000000u | (got + 1)) && m.entity == 109051 + got && m.ms == 1001 + got, ++got;
    check(got == 5 && ok == 5 && rd.lost == 0, "five pushes, five pops in creation order, every field");
    // lapped: 20 pushes into 8 slots before the reader comes back: the 8 newest, 12 lost
    for (uint32_t i = 0; i < 20; ++i) r.push(i + 1, 7, 500 + i, i);
    got = 0;
    uint32_t first = 0;
    while (rd.pop(r, &m)) {
        if (!got) first = m.entity;
        ++got;
    }
    check(got == 8 && first == 500 + 12 && rd.lost == 12, "a reader 20 behind an 8-slot ring: the newest 8, the 12 oldest lost");
    // a slot that is being written stops the reader until it is done
    r.push(1, 2, 3, 4);
    const uint64_t t = r.head.load() - 1;
    r.s[t & 7].seq.store(2 * t + 1);  // as if its writer were between its two stores
    check(!rd.pop(r, &m), "a slot being written: not yet");
    r.s[t & 7].seq.store(2 * t + 2);
    check(rd.pop(r, &m) && m.entity == 3 && !rd.pop(r, &m), "then it pops");
}

static void test_made_ring_threads() {
    static MadeRing<1 << 14> r;
    MadeReader<1 << 14> rd;
    std::vector<std::thread> th;
    for (uint32_t w = 0; w < 4; ++w)
        th.emplace_back([w] {
            for (uint32_t i = 0; i < 2000; ++i) r.push((w << 24) | i, w, w * 100000 + i, i);
        });
    uint32_t popped = 0, bad = 0, last[4] = {0, 0, 0, 0};
    bool seen[4] = {false, false, false, false};
    Made m{};
    auto drain = [&] {
        while (rd.pop(r, &m)) {
            const uint32_t w = m.program;
            if (w > 3 || m.entity != w * 100000 + (m.id & 0xffffff) || m.ms != (m.id & 0xffffff) || (seen[w] && m.ms <= last[w])) ++bad;
            else seen[w] = true, last[w] = m.ms;
            ++popped;
        }
    };
    for (int k = 0; k < 200; ++k) drain();  // reading while they write
    for (auto& x : th) x.join();
    drain();
    check(popped == 8000 && bad == 0 && rd.lost == 0, "four writers, one reader: 8000 whole entries, each writer's in its order");
}

// Review of kiln#116: one writer at a time per slot, so a lap in flight never leaves an entry made of two creations.
static void test_made_ring_laps() {
    static MadeRing<2> r;
    r.head.store(2);       // tickets 0 and 1 taken
    r.s[0].seq.store(1);   // ticket 0's writer is between its stores
    r.s[0].id.store(0xA), r.s[0].program.store(0xA);
    r.push(0xB, 0xB, 0xB, 0xB);  // ticket 2: the same slot
    check(r.s[0].seq.load() == 1 && r.s[0].id.load() == 0xA && r.s[0].program.load() == 0xA && r.s[0].entity.load() == 0 &&
              r.s[0].ms.load() == 0,
          "a writer whose slot another lap's writer holds leaves it to that one (ticket 2 lost, ticket 0 whole)");
    static MadeRing<2> late;
    late.s[0].seq.store(2 * 2 + 2);  // ticket 2 is done in slot 0 ...
    late.s[0].id.store(0xC);
    late.push(0xD, 0xD, 0xD, 0xD);   // ... when ticket 0's writer comes: a straggler
    check(late.s[0].seq.load() == 6 && late.s[0].id.load() == 0xC, "a straggler leaves a later ticket's entry as it is");
    late.push(0xE, 0xE, 0xE, 0xE);   // ticket 1, slot 1: free, written as usual
    MadeReader<2> lr;
    lr.tail = 1;
    Made m{};
    check(lr.pop(late, &m) && m.id == 0xE && m.ms == 0xE, "a free slot is written as before");
    // many writers lapping a two-slot ring while one reader reads: every entry it takes is one push's, whole
    static MadeRing<2> tiny;
    MadeReader<2> rd;
    std::atomic<uint32_t> running{8};
    std::vector<std::thread> th;
    for (uint32_t w = 0; w < 8; ++w)
        th.emplace_back([w, &running] {
            for (uint32_t i = 1; i <= 300000; ++i) {
                const uint32_t v = (w << 24) | i;
                tiny.push(v, v, v, v);
            }
            running.fetch_sub(1);
        });
    uint64_t popped = 0, torn = 0;
    auto drain = [&] {
        while (rd.pop(tiny, &m)) {
            ++popped;
            torn += m.id != m.program || m.id != m.entity || m.id != m.ms;
        }
    };
    while (running.load()) drain();
    for (auto& x : th) x.join();
    drain();
    check(popped > 0 && torn == 0, "eight writers lapping a two-slot ring: no entry made of two pushes");
    if (torn) std::printf("  (%llu of %llu entries torn)\n", static_cast<unsigned long long>(torn), static_cast<unsigned long long>(popped));
}

static void test_sampling() {
    uint32_t picked = 0;
    for (uint64_t i = 0; i < 20; ++i) picked += sample(i, 20, 32);
    check(picked == 20, "under the budget: every creation is resolved");
    picked = 0;
    for (uint64_t i = 0; i < 1000; ++i) picked += sample(i, 1000, 32);
    check(picked >= 32 && picked <= 33, "1000 queued, budget 32: about 32, evenly spread");
    check(sample(0, 1000, 32) && !sample(1, 1000, 32), "the stride starts at the first");
    check(!sample(0, 10, 0), "no budget: nothing");
    check(since(5000, 2000) == 3000 && since(5000, kNever) == kNever && since(0x10, 0xFFFFFFF0u) == 0x20, "since: wraps, never stays never");
    check(since(2000, 2500) == kNever, "since: a time after now (a teleport reported later in the step) is never, not 4294966.8 s");
}

static void test_makers() {
    MakerSet<4> s;
    const uint8_t a[16] = {1}, b[16] = {2}, none[16] = {};
    check(s.size() == 1 && s.intern(a, b) == 1 && s.intern(a, b) == 1, "index 0 is 'not sampled'; one maker once");
    check(s.intern(b, a) == 2 && s.intern(a, none) == 3, "the order of hit and root templates matters; no root is a maker too");
    check(s.intern(none, none) == 0 && s.over == 1, "a full set (index 0 reserved, 3 makers): the next is counted, index 0");
    check(std::memcmp(s.hit(2), b, 16) == 0 && std::memcmp(s.root(2), a, 16) == 0, "a maker's templates");
    s.clear();
    check(s.size() == 1 && s.over == 0 && s.intern(b, b) == 1, "clear");
}

static void test_info_table() {
    InfoTable<16, 4> t;
    MadeInfo v{};
    v.maker = 3;
    v.first = static_cast<uint8_t>(Fate::Owned);
    v.root = 4242;
    check(t.get(key_of(1, 0x01000005), 0x01000005) == nullptr, "empty: nothing");
    t.put(key_of(1, 0x01000005), 0x01000005, v);
    const MadeInfo* g = t.get(key_of(1, 0x01000005), 0x01000005);
    check(g && g->maker == 3 && g->root == 4242, "put, get");
    check(t.get(key_of(1, 0x02000005), 0x02000005) == nullptr, "another generation of the slot: not this instance's record");
    v.maker = 4;
    t.put(key_of(1, 0x02000005), 0x02000005, v);
    check(t.get(key_of(1, 0x01000005), 0x01000005) == nullptr && t.get(key_of(1, 0x02000005), 0x02000005)->maker == 4 && t.used() == 1,
          "a reused slot's new instance takes the entry");
    // a full probe window evicts its oldest entry, counted
    std::vector<uint32_t> same;
    for (uint32_t id = 1; same.size() < 5 && id < 100000; ++id)
        if (InfoTable<16, 4>::home(key_of(1, id)) == 6) same.push_back(id);
    InfoTable<16, 4> f;
    for (int i = 0; i < 5; ++i) v.maker = static_cast<uint16_t>(10 + i), f.put(key_of(1, same[i]), same[i], v);
    check(f.evicted == 1 && f.get(key_of(1, same[4]), same[4]) && f.get(key_of(1, same[4]), same[4])->maker == 14,
          "a fifth key with one home: put, one entry evicted");
    f.clear();
    check(f.used() == 0 && f.get(key_of(1, same[4]), same[4]) == nullptr, "clear");
}

static void test_pair_counts() {
    PairCounts<8> c;
    for (int i = 0; i < 4; ++i) c.add(175368754u, 2);
    for (int i = 0; i < 2; ++i) c.add(0x565222b9u, 0);
    c.add(0x565222b9u, 1);
    c.add(175368754u, 0);
    PairTop top[3];
    const size_t n = c.top(top, 3);
    check(n == 3 && top[0].program == (175368754u) && top[0].maker == 2 && top[0].count == 4, "the largest pair first");
    check(top[1].program == 0x565222b9u && top[1].maker == 0 && top[1].count == 2, "then the next");
    check(c.total() == 8 && c.distinct() == 4, "totals");
    PairCounts<2> small;
    small.add(1, 1), small.add(2, 2), small.add(3, 3);
    check(small.overflow() == 1 && small.distinct() == 2, "a full table counts the overflow");
    c.clear();
    check(c.total() == 0 && c.top(top, 3) == 0, "clear");
}

static void test_suspects() {
    Suspects<16, 4> t;
    const uint64_t k1 = key_of(1, 0x0700000a), k2 = key_of(1, 0x0700000b);
    check(t.seen(k1, 0x0700000a, 1000, 1) == 0, "first seen orphaned: 0 ms");
    check(t.seen(k2, 0x0700000b, 1000, 1) == 0, "another one");
    check(t.seen(k1, 0x0700000a, 11000, 2) == 10000, "seen again 10 s later: orphaned 10 s");
    t.prune(2);
    check(t.used() == 1, "prune: the one not seen in the last count goes (it ended, or is owned again)");
    check(t.seen(k2, 0x0700000b, 12000, 3) == 0, "seen again after a gap: counted from 0 again");
    check(t.seen(k1, 0x0800000a, 12000, 3) == 0, "the slot's next instance (another generation): from 0, not the old one's time");
    check(t.seen(k1, 0x0800000a, 0x10, 4) == 0x10 - 12000u, "the clock wraps");
    t.forget(k1);
    check(t.seen(k1, 0x0800000a, 20000, 5) == 0, "forget: ended through Kiln, a later orphan of the slot starts again");
    // a full probe window refuses (counted), never evicts a suspect's time
    std::vector<uint32_t> same;
    for (uint32_t id = 1; same.size() < 5 && id < 100000; ++id)
        if (Suspects<16, 4>::home(key_of(1, id)) == 9) same.push_back(id);
    Suspects<16, 4> f;
    for (int i = 0; i < 4; ++i) f.seen(key_of(1, same[i]), same[i], 100, 1);
    check(f.seen(key_of(1, same[4]), same[4], 100, 1) == kNever && f.full == 1, "a full window: not tracked (kNever), counted");
    check(f.seen(key_of(1, same[0]), same[0], 5100, 2) == 5000, "the tracked ones keep their time");
}

static void test_cleanup_pick() {
    // gone for long enough: ended; gone too briefly, replaced (its entity lives), ending, owned: left alone
    int asked = 0;
    auto none = [&] { return ++asked, true; };   // kiln.spawn: no entity of that id
    auto other = [&] { return ++asked, false; }; // kiln.spawn: the id names another entity now
    check(cleanup_ends(Fate::Gone, kInitialized, 60000, 60000, none), "gone, no such entity, orphaned 60 s of 60: end it");
    check(!cleanup_ends(Fate::Gone, kInitialized, 59999, 60000, none), "gone for less: not yet");
    check(!cleanup_ends(Fate::Gone, kInitialized, 600000, 60000, other), "no Impact but the entity id names another entity (reused): left alone");
    check(!cleanup_ends(Fate::Replaced, kInitialized, 600000, 60000, none), "replaced: its entity lives, its shutdown code would run on it: left alone");
    check(!cleanup_ends(Fate::Ending, kInitialized | kShutdownScheduled, 600000, 60000, none) &&
              !cleanup_ends(Fate::Owned, kInitialized, 600000, 60000, none),
          "owned or ending: the game's");
    check(!cleanup_ends(Fate::Gone, kInitialized, kNever, 60000, none), "not tracked: left alone");
    // review of kiln#116: the game's Impact destroy callback ends only an Initialized instance (S 0x994bd0); so does Kiln
    check(!cleanup_ends(Fate::Gone, 0, 600000, 60000, none), "not Initialized (a create that did not finish): left alone, as the game's callback does");
    asked = 0;
    cleanup_ends(Fate::Gone, kInitialized, 1000, 60000, none);
    cleanup_ends(Fate::Replaced, kInitialized, 600000, 60000, none);
    cleanup_ends(Fate::Gone, 0, 600000, 60000, none);
    check(asked == 0, "kiln.spawn is asked only for an orphan that is otherwise due (not for every orphan every 10 s)");
    cleanup_ends(Fate::Gone, kInitialized, 60000, 60000, none);
    check(asked == 1 && kInitialized == 0x01, "and asked once for one that is due");
}

static void test_again_list() {
    AgainList<3> a;
    uint32_t n = 99;
    check(a.swap(&n) && n == 0, "first Pre: nothing from before");
    a.push({1, 10, 7, 2, 1});
    a.push({2, 11, 7, 2, 0});
    const Again* last = a.swap(&n);
    check(n == 2 && last[0].id == 1 && last[1].entity == 11 && last[1].marked == 0, "the next Pre reads what the last one pushed");
    a.push({3, 12, 7, 2, 1});
    check(last[0].id == 1 && last[1].id == 2, "pushing this Pre's leaves the last Pre's list as it was");
    for (uint32_t i = 4; i < 8; ++i) a.push({i, 0, 0, 0, 0});
    check(a.over == 2, "a full half counts what it could not take");
    last = a.swap(&n);
    check(n == 3 && last[0].id == 3 && last[2].id == 5, "three of this Pre's, in order");
    last = a.swap(&n);
    check(n == 0, "a Pre that pushed nothing: nothing next time");
    a.push({9, 0, 0, 0, 0});
    a.clear();
    last = a.swap(&n);
    check(n == 0 && a.over == 0, "clear (a new world)");
    check(kImpactInitialized == 0xadf19f25u, "ImpactInitialized's hash");
}

// ==== since 0.2.0-dev.32.37 (kiln#116): mods' impact instances (tracks, the watch table, notes, release requests) ====
static const uint8_t kMelee[16] = {0x76, 0x71, 0x3a, 0x0c, 0x36, 0x93, 0xa3, 0x47, 0xae, 0x98, 0xd9, 0x43, 0x3a, 0xc5, 0xff, 0xbb};
static const uint8_t kStamina[16] = {0xf1, 0xa6, 0x04, 0x17, 0xa9, 0xa0, 0x84, 0x4c, 0xb3, 0x1c, 0xa9, 0x53, 0x65, 0xb4, 0xd7, 0x42};
static const uint8_t kHitTemplate[16] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16};

static void test_orphan_reasons() {
    check(orphan_of(Fate::Owned, true) == Orphan::None && orphan_of(Fate::Ending, false) == Orphan::None, "owned and ending are no orphans");
    check(orphan_of(Fate::Gone, false) == Orphan::EntityGone, "no entity of the id: entity gone");
    check(orphan_of(Fate::Gone, true) == Orphan::ImpactGone, "an entity of the id without Impact: impact gone");
    check(orphan_of(Fate::Replaced, true) == Orphan::Replaced && orphan_of(Fate::Replaced, false) == Orphan::Replaced, "replaced");
    check(orphan_bit(Orphan::None) == 0 && orphan_bit(Orphan::EntityGone) == 2 && orphan_bit(Orphan::ImpactGone) == 4 &&
              orphan_bit(Orphan::Replaced) == 8 && kOrphanBits == 14,
          "reason bits are 1 << KILN_IMPACT_ORPHAN_*");
    check(abi_fate(Fate::Owned) == 0 && abi_fate(Fate::Ending) == 1 && abi_fate(Fate::Replaced) == 2 && abi_fate(Fate::Gone) == 2,
          "KILN_IMPACT_OWNED / ENDING / ORPHANED");
}

static void test_release_verdict() {
    check(release_verdict(Fate::Owned, kInitialized, true) == Verdict::Owned, "an instance its entity runs is the entity's to end");
    check(release_verdict(Fate::Ending, kInitialized | kShutdownScheduled, false) == Verdict::Ending, "one on the end list is ending");
    check(release_verdict(Fate::Gone, kInitialized | kShutdownScheduled, false) == Verdict::Ending, "the flag alone says ending");
    check(release_verdict(Fate::Gone, kInitialized, false) == Verdict::Release, "a set-up orphan whose entity is gone is released");
    check(release_verdict(Fate::Gone, kInitialized | 0x08, false) == Verdict::Release, "halted too");
    check(release_verdict(Fate::Gone, 0, false) == Verdict::NotSetUp, "not Initialized: the game's own callback skips it too");
    check(release_verdict(Fate::Gone, kInitialized, true) == Verdict::EntityAlive,
          "an entity of its id lives (impact gone): never ended under a live owner");
    check(release_verdict(Fate::Replaced, kInitialized, true) == Verdict::EntityAlive, "replaced: its entity lives");
    check(release_verdict(Fate::Owned, 0, true) == Verdict::Owned, "owned, set up or not");
    check(kReleasableBits == orphan_bit(Orphan::EntityGone), "a release rule may name entity-gone orphans only");
}

static void test_tracks() {
    check(fnv_guid(kStamina) == 0x565222b9u, "a program GUID's FNV-1a is the id the game keys it by (1704a6f1 = 0x565222b9)");
    Tracks<4> t;
    check(!t.any() && !t.by_template() && !t.program_tracked(fnv_guid(kMelee)), "no tracks");
    const uint64_t a = t.add(7, kMelee, orphan_bit(Orphan::EntityGone) | 0x80000000u, 60000);
    const uint64_t b = t.add(9, kHitTemplate, 0, 0);
    check(a && b && a != b && t.n == 2 && t.any(), "two tracks, distinct handles");
    check(t.find(a) && t.find(a)->release == orphan_bit(Orphan::EntityGone), "unknown release bits are dropped");
    check(t.program_tracked(fnv_guid(kMelee)) && t.by_template(), "before the registry is read a track is both kinds");
    check(Tracks<4>::covers(t.t[0], fnv_guid(kMelee), nullptr), "a program track covers its program's instances");
    check(t.any_covers(1234, kHitTemplate) && !t.any_covers(1234, nullptr), "a template track covers its template's instances");
    t.t[0].kind = TrackKind::Program;
    t.t[1].kind = TrackKind::Template;
    check(!t.program_tracked(fnv_guid(kHitTemplate)), "a template track is not matched as a program");
    check(!t.any_covers(1234, kMelee), "a program track does not match a template GUID");
    check(t.rule(fnv_guid(kMelee), nullptr, Orphan::EntityGone) == &t.t[0], "the melee track's rule ends entity-gone orphans");
    check(!t.rule(fnv_guid(kMelee), nullptr, Orphan::Replaced) && !t.rule(fnv_guid(kMelee), nullptr, Orphan::None),
          "and nothing else");
    check(!t.rule(1234, kHitTemplate, Orphan::EntityGone), "a track without release ends nothing");
    const uint64_t c = t.add(9, kMelee, kOrphanBits, 1000);
    check(t.rule(fnv_guid(kMelee), nullptr, Orphan::EntityGone)->handle == c, "the shortest wait of the covering rules wins");
    check(t.rule(fnv_guid(kMelee), nullptr, Orphan::Replaced)->handle == c, "a rule with every reason ends a replaced orphan");
    check(t.add(1, kMelee, 0, 0) && !t.add(1, kMelee, 0, 0) && t.n == 4, "four tracks fill a table of four");
    check(t.remove_owner(9) == 2 && t.n == 2 && !t.find(b) && !t.find(c), "an owner's tracks go together");
    check(t.remove(a) && !t.remove(a) && !t.remove(0) && t.n == 1, "remove: once, never handle 0");
    t.clear();
    check(!t.any() && t.add(1, kMelee, 0, 0) > c, "handles are never reused");
}

static void test_watch_table() {
    WatchTable<8, 4> wt;
    bool fresh = false;
    Watched* a = wt.put(key_of(1, 0x01000005), 0x01000005, &fresh);
    check(a && fresh && wt.used() == 1, "a new instance gets an entry");
    a->program = 42, a->has_template = 1;
    check(wt.put(key_of(1, 0x01000005), 0x01000005, &fresh) == a && !fresh && a->program == 42, "the same instance keeps it");
    check(wt.get(key_of(1, 0x01000005), 0x01000005) == a && !wt.get(key_of(1, 0x02000005), 0x02000005),
          "get checks the full id (a reused slot's id is another instance)");
    Watched* b = wt.put(key_of(1, 0x02000005), 0x02000005, &fresh);
    check(b == a && fresh && b->program == 0 && !b->has_template && wt.used() == 1, "a reused slot's new instance takes the entry over");
    check(b->orphan_ms == kNever && !b->released, "fresh: not orphaned, not released");
    wt.erase(b);
    check(wt.used() == 0 && !wt.get(key_of(1, 0x02000005), 0x02000005), "erase");
    wt.erase(b);
    check(wt.used() == 0, "erasing a free entry changes nothing");
    uint32_t got = 0;
    for (uint32_t i = 0; i < 64; ++i)
        if (wt.put(key_of(1, i + 1), i + 1, &fresh)) ++got;
    check(got == 8 && wt.used() == 8 && wt.full == 56, "a full table records no more and counts them");
    wt.clear();
    check(wt.used() == 0 && wt.full == 0, "clear");
}

static void test_note_ring() {
    NoteRing<4> r;
    Note n, out;
    check(!r.pop(&out), "empty");
    for (uint32_t i = 1; i <= 6; ++i) n.kind = 1, n.v.id = i, r.push(n);
    check(r.size() == 4 && r.lost == 2, "a full ring drops the oldest");
    check(r.pop(&out) && out.v.id == 3 && r.pop(&out) && out.v.id == 4, "oldest first");
    r.clear();
    check(r.size() == 0 && !r.pop(&out), "clear");
}

static void test_release_queue() {
    ReleaseQueue<2> q;
    check(q.push(5, 9, 100, 1) && q.push(5, 9, 100, 2) && q.n == 1 && q.v[0].owner == 1, "the same instance asked twice in a step is one request");
    check(q.v[0].program == 9 && q.v[0].entity == 100, "a request keeps what the call saw");
    check(q.push(6, 9, 101, 1) && !q.push(7, 9, 102, 1) && q.over == 1 && q.n == 2, "a full queue refuses and counts");
    q.clear();
    check(q.n == 0 && q.push(7, 9, 102, 1), "clear");
}

// The melee leak as a mod sees it: a track on 0c3a7176 with an entity-gone rule; one instance owned (left alone), one
// orphan whose hit entity is gone (released once due), one whose entity runs another instance (noted, not released).
static void test_track_scenario() {
    Tracks<8> t;
    const uint64_t h = t.add(77, kMelee, orphan_bit(Orphan::EntityGone), 5000);
    t.t[0].kind = TrackKind::Program;
    const uint32_t melee = fnv_guid(kMelee);
    struct Inst {
        uint32_t id;
        Fate fate;
        bool entity_lives;
    } in[3] = {{0x01000001, Fate::Owned, true}, {0x01000002, Fate::Gone, false}, {0x01000003, Fate::Replaced, true}};
    WatchTable<16, 8> wt;
    bool fresh = false;
    for (auto& i : in) check(t.program_tracked(melee) && wt.put(key_of(1, i.id), i.id, &fresh) && fresh, "recorded when made");
    uint32_t released = 0, noted = 0;
    for (uint32_t now : {1000u, 3000u, 6500u, 9000u}) {
        for (auto& i : in) {
            Watched* r = wt.get(key_of(1, i.id), i.id);
            if (!orphaned(i.fate)) continue;
            if (r->orphan_ms == kNever) r->orphan_ms = now, r->reason = static_cast<uint8_t>(orphan_of(i.fate, i.entity_lives)), ++noted;
            const Track* rule = t.rule(melee, nullptr, static_cast<Orphan>(r->reason));
            if (r->released || !rule || now - r->orphan_ms < rule->after_ms) continue;
            if (release_verdict(i.fate, kInitialized, i.entity_lives) == Verdict::Release)
                r->released = 1, ++released, check(rule->handle == h, "by the track");
        }
    }
    check(noted == 2, "both orphans are noted once");
    check(released == 1 && wt.get(key_of(1, 0x01000002), 0x01000002)->released, "the entity-gone orphan is released after 5 s");
    check(!wt.get(key_of(1, 0x01000003), 0x01000003)->released, "the replaced one waits for the mod");
    check(t.remove_owner(77) == 1 && !t.any_covers(melee, nullptr), "the mod unloads: its track goes");
}

// review fixes (kiln#116): what a look decides comes from the slot's instance now, never from what was recorded of an
// older instance of the same id; the pool walk goes on where the last one stopped; kiln.world's word on a gone entity.
static void test_watch_look() {
    Tracks<4> t;
    t.add(77, kMelee, orphan_bit(Orphan::EntityGone), 1000);
    t.t[0].kind = TrackKind::Program;
    const uint32_t melee = fnv_guid(kMelee);
    const uint32_t id = 0x01000007, hit = 5001, next_hit = 5002;
    WatchTable<16, 8> wt;
    bool fresh = false;
    Watched* r = wt.put(key_of(1, id), id, &fresh);
    restart(r, melee, hit);
    // the recorded hit entity is gone: an orphan, noted once, ended after the rule's wait
    uint32_t lives_asked = 0;
    auto gone = [](uint32_t) { return Fate::Gone; };
    auto no_entity = [&](uint32_t) { return ++lives_asked, false; };
    WatchLook l = watch_look(*r, t, 100, melee, hit, kInitialized, gone, no_entity);
    check(!l.erase && l.noted && !l.release && r->reason == static_cast<uint8_t>(Orphan::EntityGone), "noted, not yet due");
    l = watch_look(*r, t, 600, melee, hit, kInitialized, gone, no_entity);
    check(!l.noted && !l.release, "noted once; still waiting");
    lives_asked = 0;
    l = watch_look(*r, t, 1100, melee, hit, kInitialized, gone, no_entity);
    check(l.release && l.rule == &t.t[0] && lives_asked == 1, "due: released by the track, the entity asked again first");
    // the generation wrap: the slot's id now names a NEW melee instance whose own hit entity lives and runs it. The entry
    // still says hit 5001 (gone): judging by it would end an instance its entity runs (inert entity). The look drops it.
    restart(r, melee, hit);
    r->orphan_ms = 100;
    bool fate_asked = false;
    l = watch_look(*r, t, 5000, melee, next_hit, kInitialized,
                   [&](uint32_t e) { return fate_asked = true, e == next_hit ? Fate::Owned : Fate::Gone; }, no_entity);
    check(l.erase && !l.release && !l.noted && !fate_asked, "another impact entity in the slot: the entry goes, nothing ended");
    restart(r, melee, hit);
    l = watch_look(*r, t, 5000, fnv_guid(kStamina), hit, kInitialized, gone, no_entity);
    check(l.erase && !l.release, "another program in the slot: the entry goes");
    // an id given to another entity while it waited: never ended (its shutdown code would run under that entity)
    restart(r, melee, hit);
    l = watch_look(*r, t, 100, melee, hit, kInitialized, gone, no_entity);
    l = watch_look(*r, t, 2000, melee, hit, kInitialized, gone, [](uint32_t) { return true; });
    check(!l.release && r->reason == static_cast<uint8_t>(Orphan::ImpactGone), "an entity of its id lives at the call: not ended");
    l = watch_look(*r, t, 2300, melee, hit, kInitialized, gone, no_entity);
    check(l.release, "that entity gone too: ended at the next look");
    // replaced (its entity lives and runs another instance) and owned: never ended; owned resets the orphan time
    restart(r, melee, hit);
    l = watch_look(*r, t, 100, melee, hit, kInitialized, [](uint32_t) { return Fate::Replaced; }, no_entity);
    l = watch_look(*r, t, 9000, melee, hit, kInitialized, [](uint32_t) { return Fate::Replaced; }, no_entity);
    check(!l.release && r->reason == static_cast<uint8_t>(Orphan::Replaced), "replaced: noted, never ended by a rule");
    l = watch_look(*r, t, 9100, melee, hit, kInitialized, [](uint32_t) { return Fate::Owned; }, no_entity);
    check(!l.release && !l.erase && r->orphan_ms == kNever && r->reason == 0, "owned again: not orphaned");
    // ending already / not set up / released once: nothing
    l = watch_look(*r, t, 9200, melee, hit, kInitialized | kShutdownScheduled, [](uint32_t) { return Fate::Ending; }, no_entity);
    check(!l.release && !l.noted, "ending: nothing to do");
    restart(r, melee, hit);
    l = watch_look(*r, t, 100, melee, hit, 0, gone, no_entity);
    l = watch_look(*r, t, 5000, melee, hit, 0, gone, no_entity);
    check(!l.release, "not Initialized: the game's own callback skips it too");
    restart(r, melee, hit);
    l = watch_look(*r, t, 100, melee, hit, kInitialized, gone, no_entity);
    r->released = 1;
    l = watch_look(*r, t, 5000, melee, hit, kInitialized, gone, no_entity);
    check(!l.release, "asked once only");
    // its track went
    t.clear();
    restart(r, melee, hit);
    l = watch_look(*r, t, 100, melee, hit, kInitialized, gone, no_entity);
    check(l.erase, "no track covers it any more: the entry goes");
    // a creation of an id with an entry: the entry is the new instance's, fresh
    restart(r, melee, hit);
    r->orphan_ms = 5, r->released = 1, r->has_template = 1, r->root = 9;
    restart(r, melee, next_hit);
    check(r->id == id && r->key == key_of(1, id) && r->self == next_hit && r->orphan_ms == kNever && !r->released &&
              !r->has_template && !r->root && wt.used() == 1,
          "restart keeps the key and id, nothing else of the older instance");
}

static void test_sweep_cursor() {
    SweepCursor c;
    auto walk = [&](uint32_t slots, uint32_t budget, uint32_t* first) {
        uint32_t looked = 0;
        *first = UINT32_MAX;
        c.begin();
        for (uint32_t s = 0; s < slots; ++s) {
            if (!c.take()) continue;
            if (looked >= budget) {
                c.stop();
                continue;
            }
            if (*first == UINT32_MAX) *first = s;
            ++looked;
        }
        c.end();
        return looked;
    };
    uint32_t first = 0;
    check(walk(10, 4, &first) == 4 && first == 0 && c.from == 4, "a walk over budget stops; the next goes on there");
    check(walk(10, 4, &first) == 4 && first == 4 && c.from == 8, "and on");
    check(walk(10, 4, &first) == 2 && first == 8 && c.from == 0, "one that reaches the end starts at the first slot next time");
    check(walk(3, 4, &first) == 3 && first == 0 && c.from == 0, "a walk within budget looks at every slot");
    c.from = 50;
    check(walk(10, 4, &first) == 0 && c.from == 0, "a pool that shrank under the cursor: back to the first slot");
}

static void test_world_entity_word() {
    check(world_entity_says_alive(0) && world_entity_says_alive(101) && world_entity_says_alive(102) && world_entity_says_alive(103),
          "kiln.world finds it (or it moved, or could not be read): alive, end none");
    check(!world_entity_says_alive(2) && !world_entity_says_alive(3) && !world_entity_says_alive(1) && !world_entity_says_alive(104),
          "not found, or kiln.world reads nothing here: kiln.spawn's word stands");
}

int main() {
    test_layout();
    test_thresholds();
    test_counts();
    test_oldest();
    test_age_table();
    test_age_table_threads();
    test_control();
    test_fate();
    test_made_ring();
    test_made_ring_threads();
    test_made_ring_laps();
    test_sampling();
    test_makers();
    test_info_table();
    test_pair_counts();
    test_suspects();
    test_cleanup_pick();
    test_again_list();
    test_orphan_reasons();
    test_release_verdict();
    test_tracks();
    test_watch_table();
    test_note_ring();
    test_release_queue();
    test_track_scenario();
    test_watch_look();
    test_sweep_cursor();
    test_world_entity_word();
    if (g_fail) {
        std::printf("impact_watch_test: %d failure(s)\n", g_fail);
        return 1;
    }
    std::puts("impact_watch_test: layout check, thresholds, top programs, oldest pick, age table, control words, fates, creation "
              "ring, sampling, makers, maker table, counts by program and maker, orphan suspects, the cleanup's pick, the second look; tracks, orphan reasons, release verdicts, the watch table, "
              "notes, release requests, the track scenario, a look by the slot's instance now, the walk's cursor, kiln.world's word");
    return 0;
}
