// SPDX-License-Identifier: MIT
// Host unit tests for kiln.spawn's pure bitset entity-map scanners (entity_scan.h): verifies scan_all and
// scan_by_template agree across sparse/dense words, null templates, mismatched record ids, and buffer growth.
#include "entity_scan.h"

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace {

int g_fails = 0;

void check(bool ok, const char* msg) {
    if (!ok) {
        std::fprintf(stderr, "FAIL: %s\n", msg);
        ++g_fails;
    }
}

struct FakeRec {
    uint32_t id;
    uint32_t parent;
    uintptr_t tmpl;
};

struct FakeTmpl {
    uint8_t guid[16];
};

constexpr int32_t kIdOff = static_cast<int32_t>(offsetof(FakeRec, id));
constexpr int32_t kParentOff = static_cast<int32_t>(offsetof(FakeRec, parent));
constexpr int32_t kTmplOff = static_cast<int32_t>(offsetof(FakeRec, tmpl));

FakeTmpl make_guid(uint8_t seed) {
    FakeTmpl t{};
    for (int i = 0; i < 16; ++i) t.guid[i] = static_cast<uint8_t>(seed + i * 7);
    return t;
}

void test_sparse_and_dense_parity() {
    constexpr uint64_t kCap = 256;
    std::vector<uint64_t> bits(kCap / 64, 0);
    std::vector<uint32_t> keys(kCap, 0);
    std::vector<uintptr_t> recs(kCap, 0);
    std::vector<FakeRec> storage;
    storage.reserve(kCap);

    FakeTmpl gA = make_guid(1);
    FakeTmpl gB = make_guid(2);
    FakeTmpl gC = make_guid(3);

    auto put = [&](uint64_t slot, uint32_t id, uint32_t parent, const FakeTmpl* tmpl) {
        bits[slot >> 6] |= (1ull << (slot & 63));
        keys[slot] = id;
        storage.push_back(FakeRec{id, parent, reinterpret_cast<uintptr_t>(tmpl)});
        recs[slot] = reinterpret_cast<uintptr_t>(&storage.back());
    };

    // Word 0: sparse bits (0, 63), including null template.
    put(0, 100, 1, &gA);
    put(63, 101, 2, nullptr);
    // Word 1: completely empty (tests zero-word skip).
    // Word 2: dense bits across all 64 slots.
    for (uint64_t b = 0; b < 64; ++b) {
        const FakeTmpl* t = (b % 5 == 0) ? &gA : (b % 3 == 0 ? &gB : &gC);
        put(128 + b, static_cast<uint32_t>(200 + b), static_cast<uint32_t>(b), t);
    }
    // Word 3: bit set with null record pointer (ignored) and one valid gA entry at slot 255.
    bits[3] |= (1ull << 10);
    keys[192 + 10] = 999;
    recs[192 + 10] = 0;
    put(255, 500, 7, &gA);

    std::vector<kspawn::scan::EntityRaw> all(128);
    size_t total = 0, bad = 0;
    const size_t n_all = kspawn::scan::scan_all(bits.data(), keys.data(), recs.data(), kCap, kIdOff, kParentOff,
                                                kTmplOff, all.data(), all.size(), &total, &bad);
    check(bad == 0, "scan_all has zero bad records");
    check(total == 67 && n_all == 67, "scan_all finds all 67 non-null records");

    std::vector<uint32_t> expected_a;
    for (size_t i = 0; i < n_all; ++i) {
        if (all[i].has && std::memcmp(all[i].guid, gA.guid, 16) == 0) expected_a.push_back(all[i].id);
    }

    std::vector<uint32_t> filtered(64);
    size_t matched = 0;
    const size_t n_a = kspawn::scan::scan_by_template(bits.data(), keys.data(), recs.data(), kCap, kIdOff, kTmplOff,
                                                      gA.guid, filtered.data(), filtered.size(), &matched, &bad);
    check(bad == 0, "scan_by_template has zero bad records");
    check(matched == expected_a.size() && n_a == expected_a.size(), "scan_by_template count matches scan_all");
    filtered.resize(n_a);
    check(filtered == expected_a, "scan_by_template ids match scan_all exactly");

    // Small cap_out reports full matched count for caller retry without writing past cap_out.
    uint32_t small[3]{};
    const size_t n_small = kspawn::scan::scan_by_template(bits.data(), keys.data(), recs.data(), kCap, kIdOff, kTmplOff,
                                                          gA.guid, small, 3, &matched, &bad);
    check(bad == 0 && n_small == 3 && matched == expected_a.size(), "scan_by_template reports full matched on short buffer");
    check(small[0] == expected_a[0] && small[1] == expected_a[1] && small[2] == expected_a[2], "short buffer prefix exact");

    // Missing template returns 0 cleanly.
    FakeTmpl gMissing = make_guid(99);
    const size_t n_none = kspawn::scan::scan_by_template(bits.data(), keys.data(), recs.data(), kCap, kIdOff, kTmplOff,
                                                         gMissing.guid, filtered.data(), filtered.size(), &matched, &bad);
    check(bad == 0 && matched == 0 && n_none == 0, "unmatched template returns 0");

    // All 16 bytes count: a GUID one bit off in its first or its last byte matches nothing.
    for (const int byte : {0, 7, 8, 15}) {
        FakeTmpl near = gA;
        near.guid[byte] ^= 1;
        const size_t n_near = kspawn::scan::scan_by_template(bits.data(), keys.data(), recs.data(), kCap, kIdOff, kTmplOff,
                                                             near.guid, filtered.data(), filtered.size(), &matched, &bad);
        check(bad == 0 && matched == 0 && n_near == 0, "a GUID differing in one byte matches nothing");
    }
}

void test_bad_record_and_invalid_cap() {
    constexpr uint64_t kCap = 16;  // smaller than one 64-bit word
    uint64_t bits[1] = {(1ull << 3) | (1ull << 20)};  // bit 20 is >= cap and must be ignored
    uint32_t keys[kCap]{};
    uintptr_t recs[kCap]{};
    FakeTmpl gA = make_guid(5);
    FakeRec bad_rec{999, 0, reinterpret_cast<uintptr_t>(&gA)};
    keys[3] = 123;  // mismatch with bad_rec.id
    recs[3] = reinterpret_cast<uintptr_t>(&bad_rec);

    size_t matched = 0, bad = 0;
    uint32_t out[4]{};
    const size_t n = kspawn::scan::scan_by_template(bits, keys, recs, kCap, kIdOff, kTmplOff, gA.guid, out, 4, &matched, &bad);
    check(n == 0 && matched == 0 && bad == 1, "mismatched record id increments bad and stops matching");

    // Non-power-of-2 capacity fails closed with bad = 1.
    const size_t n_inv = kspawn::scan::scan_by_template(bits, keys, recs, 12, kIdOff, kTmplOff, gA.guid, out, 4, &matched, &bad);
    check(n_inv == 0 && bad == 1, "non-power-of-two cap sets bad = 1");
}

}  // namespace

int main() {
    test_sparse_and_dense_parity();
    test_bad_record_and_invalid_cap();
    if (g_fails) {
        std::fprintf(stderr, "entity_scan_test: %d failure(s)\n", g_fails);
        return 1;
    }
    std::printf("entity_scan_test: OK\n");
    return 0;
}
