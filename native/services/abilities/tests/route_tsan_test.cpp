// SPDX-License-Identifier: MIT
// Since 0.2.0-dev.32.37 (native-pool), built with TSan by run.sh: the route table (natives_core.h RouteTable) read by
// routers on job threads with no lock while the tick thread adds programs' routes (past chunk boundaries) and binds
// natives that register. A reader sees a route whole or not at all: never a route with another native's hash or site,
// and a slot only once it is the native's.
#include <atomic>
#include <cstdio>
#include <mutex>
#include <thread>
#include <vector>

#include "natives_core.h"

using namespace kab;

namespace {
constexpr uint32_t kRoutes = 3 * RouteTable::kChunk + 123;  // four chunks
constexpr uint32_t hash_of(uint32_t i) { return 0x10000u + i % 997; }  // 997 natives, several routes each
constexpr uint32_t site_of_route(uint32_t i) { return 0x7e570000u + i; }
constexpr int32_t slot_of(uint32_t hash) { return static_cast<int32_t>(160 + hash % 3000); }
}  // namespace

int main() {
    RouteTable table;
    std::mutex mu;  // g_mu's part: the writer's lock
    std::atomic<bool> done{false};
    std::atomic<uint64_t> seen{0}, bound{0}, bad{0};
    std::vector<std::thread> readers;
    for (int r = 0; r < 4; ++r)
        readers.emplace_back([&, r] {
            uint32_t i = static_cast<uint32_t>(r) * 7;
            while (!done.load(std::memory_order_acquire)) {
                const uint32_t n = table.size();
                if (!n) continue;
                i = (i * 2654435761u + 1) % n;
                const Route* route = table.at(RouteTable::site_of(i));
                if (!route) {
                    bad.fetch_add(1);
                    continue;
                }
                const int32_t slot = route->slot.load(std::memory_order_acquire);
                if (route->hash != hash_of(i) || route->site != site_of_route(i) || (slot != -1 && slot != slot_of(route->hash)))
                    bad.fetch_add(1);
                seen.fetch_add(1, std::memory_order_relaxed);
                if (slot >= 0) bound.fetch_add(1, std::memory_order_relaxed);
                // a site no route names answers null, never a half-made route: one past every route the writer makes (review:
                // n + 5000 was racy, a reader that stalled while the writer added 5000 routes saw one there)
                if (table.at(RouteTable::site_of(kRoutes + i % 5000)) != nullptr) bad.fetch_add(1);
            }
        });
    for (uint32_t i = 0; i < kRoutes; ++i) {
        std::lock_guard lock(mu);
        const uint32_t h = hash_of(i);
        // natives with an even hash registered before their programs; the others are bound once a later program arrives
        const int32_t slot = h % 2 == 0 ? slot_of(h) : -1;
        if (table.add(h, site_of_route(i), slot) != i) bad.fetch_add(1);
        if (i % 1000 == 999) table.bind(hash_of(i - 500), slot_of(hash_of(i - 500)));
    }
    {
        std::lock_guard lock(mu);
        for (uint32_t h = 0x10000u; h < 0x10000u + 997; ++h) table.bind(h, slot_of(h));
    }
    while (seen.load() < 200000) std::this_thread::yield();
    done.store(true, std::memory_order_release);
    for (auto& t : readers) t.join();
    const bool ok = bad.load() == 0 && table.size() == kRoutes && bound.load() > 0;
    std::printf("route_tsan_test: %llu route reads (%llu bound), %llu inconsistent, %u routes: %s\n",
                static_cast<unsigned long long>(seen.load()), static_cast<unsigned long long>(bound.load()),
                static_cast<unsigned long long>(bad.load()), table.size(), ok ? "passed" : "FAILED");
    return ok ? 0 : 1;
}
