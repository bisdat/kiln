// SPDX-License-Identifier: MIT
// Production transaction readers on synthetic, deliberately relocated records. No game or hooks run.
#include "gf_test_shim.h"
#include "../engine.cpp"
#include "../transaction_layout.h"
#include <array>
#include <cstdio>
#include <map>
#include <string>

namespace kitems {
KilnOwner items_owner() { return 10; }
}

namespace {
int checks = 0, failed = 0;
#define CHECK(x) do { ++checks; if (!(x)) { ++failed; std::printf("FAIL %d %s\n", __LINE__, #x); } } while (0)
uint8_t storage[16]{};
uint16_t component_type = 1;
void* __fastcall storage_of(void*) { return storage; }
uint16_t* __fastcall component_find(void*, const uint32_t*) { return &component_type; }
}

int main() {
    using namespace kitems;
    std::map<std::string, int64_t> facts = {
        {"items/tx.attributes", 112}, {"items/tx.owner", 152}, {"items/tx.slot_selection", 200},
        {"items/tx.empty_state", 136}, {"items/op.type", 42}, {"items/op.item", 12},
        {"items/op.pide", 16}, {"items/op.amount", 20}, {"items/op.stride", 64}, {"items/op.emptied", 52}
    };
    const auto get = [&](const char* name, int64_t* out) {
        auto it = facts.find(name);
        if (it == facts.end()) return false;
        *out = it->second;
        return true;
    };
    const auto accessors = [&] { return resolve_transaction_accessors(get, 256, &E); };
    const auto op_record = [&] { return resolve_op_layout(get, &E); };
    CHECK(accessors() && op_record());
    const auto valid = facts;
    // Each capture fails only its own half: a lost op capture never holds the accessors (items.transaction and every
    // transaction user), a lost accessor capture never passes the accessors.
    for (const auto& [name, value] : valid) {
        const bool op = name.rfind("items/op.", 0) == 0;
        facts.erase(name);
        CHECK(op ? accessors() && !op_record() : !accessors() && op_record());
        facts[name] = value;
    }
    for (const auto& [name, value] : valid) {
        const bool op = name.rfind("items/op.", 0) == 0;
        for (int64_t bad : {int64_t(-1), INT64_MAX}) {
            // A stride alone is a span rather than a displacement; the captures of all its fields bound the minimum.
            if (name == "items/op.stride" && bad == INT64_MAX) continue;
            facts[name] = bad;
            CHECK(op ? accessors() && !op_record() : !accessors() && op_record());
        }
        facts[name] = value;
    }
    facts["items/op.stride"] = 8;
    CHECK(accessors() && !op_record());
    facts = valid;
    facts["items/tx.attributes"] = 248;
    CHECK(accessors());  // exactly ends at transaction boundary
    facts["items/tx.attributes"] = 249;
    CHECK(!accessors());
    facts = valid;
    E.tx_layout_ok = accessors();
    E.op_layout_ok = op_record();
    CHECK(E.tx_layout_ok && E.op_layout_ok);

    std::array<uint8_t, 256> tx{}, ops{};
    E.tx_ops = 16;
    const uint8_t* data = ops.data();
    const uint64_t count = 2;
    std::memcpy(tx.data() + E.tx_ops, &data, sizeof data);
    std::memcpy(tx.data() + E.tx_ops + 8, &count, sizeof count);
    // Old offsets are poisoned. Only the captured offsets describe two plain takes.
    for (int i = 0; i < 2; ++i) {
        ops[i * E.op_stride + 0x26] = 7;
        ops[i * E.op_stride + 0x30] = 1;
        ops[i * E.op_stride + E.op_type] = 1;
    }
    CHECK(tx_takes_plain_only(tx.data()));
    uint32_t pide = 123;
    std::memcpy(ops.data() + E.op_stride + E.op_pide, &pide, sizeof pide);
    CHECK(tx_takes_plain_only(tx.data()));  // non-emptying takes do not destroy an item entity
    ops[E.op_stride + E.op_emptied] = 1;
    CHECK(!tx_takes_plain_only(tx.data()));
    pide = 0;
    std::memcpy(ops.data() + E.op_stride + E.op_pide, &pide, sizeof pide);
    CHECK(tx_takes_plain_only(tx.data()));  // an emptied plain stack is still a plain take
    E.op_layout_ok = false;
    CHECK(!tx_takes_plain_only(tx.data()));  // an unread op list is never proved plain

    // Both production access readers must use the relocated accessor fields, including the read-only variant.
    void* job = storage;
    void* context = &job;
    void* registry = &component_type;
    std::memcpy(storage, &registry, sizeof registry);
    gf_test_shim::reset();
    auto fake_job_storage = kiln::gate::functions::items::jobStorage::set_fake([](void* j) -> void* { return storage_of(j); });
    auto fake_comp_find = kiln::gate::functions::items::componentMapFind::set_fake(
        [](void* map, const void* hash) -> void* { return component_find(map, static_cast<const uint32_t*>(hash)); });
    E.registry_components = 0;
    auto put = [&](int64_t off, uint64_t value) { std::memcpy(tx.data() + off, &value, sizeof value); };
    put(0, reinterpret_cast<uint64_t>(context));
    put(8, reinterpret_cast<uint64_t>(registry));
    for (int word : {3, 4, 5, 7}) put(word * 8, reinterpret_cast<uint64_t>(&component_type));
    put(E.tx_attributes, reinterpret_cast<uint64_t>(registry));
    for (int64_t off : {E.tx_empty_state, E.tx_owner, E.tx_slot_selection}) put(off, reinterpret_cast<uint64_t>(&component_type));
    Access access{};
    TxWhy why{};
    CHECK(access_from_tx(tx.data(), &access, &why));
    CHECK(access.attributes == registry && access.acc[A_EMPTY] == reinterpret_cast<uint64_t>(&component_type) &&
          access.acc[A_OWNER] == reinterpret_cast<uint64_t>(&component_type) && access.acc[A_SLOTSEL] == reinterpret_cast<uint64_t>(&component_type));
    CHECK(access_from_tx_reads(tx.data(), &access, &why));
    CHECK(access.attributes == registry && access.acc[A_EMPTY] == reinterpret_cast<uint64_t>(&component_type) &&
          access.acc[A_OWNER] == reinterpret_cast<uint64_t>(&component_type) && access.acc[A_SLOTSEL] == reinterpret_cast<uint64_t>(&component_type));
    CHECK(!E.op_layout_ok);  // both readers above ran with the op record held: moves, transfers and payments stay on
    E.tx_layout_ok = false;
    CHECK(!access_from_tx(reinterpret_cast<void*>(1), &access, &why));
    CHECK(!access_from_tx_reads(reinterpret_cast<void*>(1), &access, &why));
    std::printf("transaction layout runtime: %d checks, %d failed\n", checks, failed);
    return failed ? 1 : 0;
}
