// SPDX-License-Identifier: MIT
// kiln.special_ability's pure logic (host-testable, no Windows or game headers): the game's crossing test as it runs
// at the tap, fire requests (one-shot, per world and entity, with an expiry) and the ring of recent notifications.
#pragma once
#include <atomic>
#include <cstdint>
#include <mutex>
#include <vector>

#include "services/kiln_special_ability.h"

namespace kiln::special {

// The game's own test at abilities/SpecialAbilityChargeCheck: notify when the step started below the max and the value
// after the step's gains reached it.
inline bool game_notifies(int32_t previous, int32_t value, int32_t max) { return previous < max && value >= max; }

// A fire can only make the game's test pass when the step started below the max (the game's first comparison).
inline bool can_force(int32_t previous, int32_t max) { return previous < max; }

// What the tap writes into the value register to make the game's test pass: the largest int32 (>= every max).
constexpr uint64_t kForcedValue = 0x7fffffffull;

// A world no request names: take() with it only drops what expired.
constexpr uint8_t kNoWorld = UINT8_MAX;

struct Request {
    KilnOwner owner = 0;
    KilnEntity entity = 0;  // 0: the first entity of that world
    uint8_t world = 0;
    uint64_t expires_ms = 0;
};

class Fires {
public:
    void add(const Request& r) {
        std::lock_guard lk(mu_);
        reqs_.push_back(r);
        pending_.store(static_cast<uint32_t>(reqs_.size()), std::memory_order_release);
    }
    // The tap: a request for (world, entity) still in time is taken (true); expired ones are dropped on the way.
    bool take(uint8_t world, KilnEntity entity, uint64_t now_ms) {
        if (pending_.load(std::memory_order_acquire) == 0) return false;
        std::lock_guard lk(mu_);
        bool hit = false;
        for (size_t i = 0; i < reqs_.size();) {
            const Request& r = reqs_[i];
            if (now_ms >= r.expires_ms) {
                reqs_.erase(reqs_.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
            if (!hit && r.world == world && (r.entity == 0 || r.entity == entity)) {
                reqs_.erase(reqs_.begin() + static_cast<std::ptrdiff_t>(i));
                hit = true;
                continue;
            }
            ++i;
        }
        pending_.store(static_cast<uint32_t>(reqs_.size()), std::memory_order_release);
        return hit;
    }
    void expire(uint64_t now_ms) { (void)take(kNoWorld, 0, now_ms); }
    void retire_owner(KilnOwner owner) {
        std::lock_guard lk(mu_);
        std::erase_if(reqs_, [&](const Request& r) { return r.owner == owner; });
        pending_.store(static_cast<uint32_t>(reqs_.size()), std::memory_order_release);
    }
    uint32_t pending() const { return pending_.load(std::memory_order_acquire); }
    void reset() {
        std::lock_guard lk(mu_);
        reqs_.clear();
        pending_.store(0, std::memory_order_release);
    }

private:
    std::mutex mu_;
    std::vector<Request> reqs_;
    std::atomic<uint32_t> pending_{0};
};

class Ring {
public:
    uint64_t push(KilnSpecialFull rec) {
        std::lock_guard lk(mu_);
        rec.size = sizeof rec;
        rec.seq = ++last_;
        ring_[(rec.seq - 1) % KILN_SPECIAL_RING] = rec;
        return rec.seq;
    }
    void copy(uint64_t after, KilnSpecialFull* out, uint32_t capacity, uint32_t* out_count, uint64_t* out_last) const {
        std::lock_guard lk(mu_);
        uint64_t first = after + 1;
        if (last_ > KILN_SPECIAL_RING && first < last_ - KILN_SPECIAL_RING + 1) first = last_ - KILN_SPECIAL_RING + 1;
        uint32_t n = 0;
        for (uint64_t s = first; s <= last_ && n < capacity; ++s) out[n++] = ring_[(s - 1) % KILN_SPECIAL_RING];
        if (out_count) *out_count = n;
        if (out_last) *out_last = last_;
    }
    uint64_t last() const {
        std::lock_guard lk(mu_);
        return last_;
    }
    void reset() {
        std::lock_guard lk(mu_);
        last_ = 0;
    }

private:
    mutable std::mutex mu_;
    uint64_t last_ = 0;
    KilnSpecialFull ring_[KILN_SPECIAL_RING]{};
};

struct TapInput {
    int32_t previous = 0, value = 0, max = 0;
    uint8_t world = 0;
    KilnEntity entity = 0;
};

// One run of the game's test: what to record and whether to make it pass. Returns true when the value register must
// be set to kForcedValue.
inline bool decide(const TapInput& in, Fires& fires, Ring& ring, uint64_t now_ms, bool* recorded) {
    *recorded = false;
    const bool natural = game_notifies(in.previous, in.value, in.max);
    bool force = false;
    if (!natural && can_force(in.previous, in.max)) force = fires.take(in.world, in.entity, now_ms);
    if (natural) (void)fires.take(in.world, in.entity, now_ms);  // the game notifies anyway: the request is met
    if (natural || force) {
        KilnSpecialFull rec{};
        rec.entity = in.entity;
        rec.world = in.world;
        rec.flags = force ? KILN_SPECIAL_FULL_FIRED : 0;
        rec.previous = in.previous;
        rec.value = in.value;
        rec.max = in.max;
        ring.push(rec);
        *recorded = true;
    }
    return force;
}

}  // namespace kiln::special
