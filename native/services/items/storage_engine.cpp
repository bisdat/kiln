// SPDX-License-Identifier: MIT
// gate: binder inventoryState (player storage: restore item entities and holder slots through the game's inventory)
// Game-memory adapters. Structural calls require the no-jobs Post gate; inventory writes use program accessors.
#include "storage_engine.h"
#include "game_functions/content.g.h"
#include "game_functions/items.g.h"
#include "game_functions/spawn.g.h"
#include "game_functions/world.g.h"
#include "xfer.h"
#include <windows.h>
namespace kitems::storage {
EngineStorage S;
namespace {
namespace gf = kiln::gate::functions;
constexpr uint32_t kGfFaultError = 0xE0474601u;
template <class T> T read(const void* p, size_t at) {
    T v{};
    std::memcpy(&v, static_cast<const uint8_t*>(p) + at, sizeof v);
    return v;
}
template <class T> void put(void* p, size_t at, T v) { std::memcpy(static_cast<uint8_t*>(p) + at, &v, sizeof v); }
// Exception codes are captured in the filter (the documented, compiler-independent place for GetExceptionCode), never
// read back in the handler block; the handler only reports the fail-closed result.
int capture(unsigned long code, uint32_t* error) {
    if (error)
        *error = static_cast<uint32_t>(code);
    return EXCEPTION_EXECUTE_HANDLER;
}
__declspec(noinline) bool copy(void* out, const void* in, size_t n, uint32_t* error = nullptr) {
    __try {
        if (!in)
            return false;
        std::memcpy(out, in, n);
        return true;
    } __except (capture(GetExceptionCode(), error)) {
        return false;
    }
}
__declspec(noinline) void* component(uintptr_t world, uint32_t hash, uint32_t entity, size_t size,
                                        uint32_t* error = nullptr, uint64_t* actual_size = nullptr) {
    PtrSize p{};
    const auto r = gf::world::getComponent::call(items_owner(), &p, reinterpret_cast<void*>(world), hash, entity);
    if (!r.ok()) {
        if (error)
            *error = r.status == KILN_GF_ERR_FAULTED ? kGfFaultError : static_cast<uint32_t>(r.status);
        return nullptr;
    }
    if (actual_size)
        *actual_size = p.size;
    return p.size >= size ? p.ptr : nullptr;
}
NativeCall make(uintptr_t world, const CreateDesc* d) {
    NativeCall result{};
    result.called = true;
    const auto r = gf::items::createEntity::call(items_owner(), reinterpret_cast<void*>(world), d);
    if (r.ok())
        result.value = r.value;
    else
        result.error = r.status == KILN_GF_ERR_FAULTED ? kGfFaultError : static_cast<uint32_t>(r.status);
    return result;
}
bool remove(void* storage, uint32_t entity, NativeCall* out = nullptr) {
    NativeCall result{};
    result.called = true;
    const auto r = gf::spawn::destroyEntity::call(items_owner(), storage, entity, 1, 0);
    if (r.ok())
        result.value = r.value;
    else
        result.error = r.status == KILN_GF_ERR_FAULTED ? kGfFaultError : static_cast<uint32_t>(r.status);
    if (out)
        *out = result;
    return !result.error && result.value != 0;
}
bool write_record(const uint8_t record[56], uint8_t* out, uint8_t* length) {
    uint64_t buffer[]{reinterpret_cast<uint64_t>(out), KIS_RECORD_MAX, 0};
    uint64_t ptr = reinterpret_cast<uint64_t>(buffer);
    const auto r = gf::items::recordWrite::call(items_owner(), &ptr, record);
    if (!r.ok() || buffer[2] < 8 || buffer[2] > KIS_RECORD_MAX)
        return false;
    *length = static_cast<uint8_t>(buffer[2]);
    return true;
}
bool convert_record(uint8_t record[56], const void* stack, uint8_t slot, void* attrs, void* bindings, EntityRef* ref) {
    Result8 out{};
    const auto r = gf::items::recordFromStack::call(items_owner(), &out, record, stack, slot, attrs, bindings, ref);
    return r.ok() && !out.error;
}
bool read_record(const uint8_t* data, size_t length, uint8_t out[56]) {
    uint64_t buffer[]{reinterpret_cast<uint64_t>(data), length, 0, 0, 0, 0, 0};
    uint64_t ptr = reinterpret_cast<uint64_t>(buffer);
    std::memset(out, 0, 56);
    const auto r = gf::items::recordRead::call(items_owner(), out, &ptr);
    return r.ok() && buffer[3] == length && !(buffer[4] & 255u);
}
uint32_t rebuild_record(const uint8_t record[56], uint32_t owner, const void* info, const void* ctx) {
    const auto r = gf::items::pideFromRecord::call(items_owner(), record, owner, info, ctx);
    return r.ok() ? r.value : 0u;
}
void* item_info(uint32_t item, void* registry) {
    const auto r = gf::content::itemRegistryFind::call(items_owner(), item, registry);
    return r.ok() ? r.value : nullptr;
}
bool contains_page(const uint32_t* pages, size_t count, uint32_t id) {
    for (size_t i = 0; i < count; ++i)
        if (pages[i] == id)
            return true;
    return false;
}
__declspec(noinline) bool clear_holder_references_guarded(uintptr_t world, uint32_t player, const uint32_t* pages,
                                                          size_t page_count) {
    __try {
        PtrSize ps{};
        if (!gf::world::getComponent::call(items_owner(), &ps, reinterpret_cast<void*>(world), kHashSlotSelection, player).ok())
            return false;
        if (!ps.ptr)
            return true;
        if (ps.size < 216)
            return false;
        bool needed = false;
        constexpr uint32_t equip[]{12, 14, 15, 16};
        for (auto slot : equip) {
            auto cell = read<uint64_t>(ps.ptr, slot * 8);
            if (contains_page(pages, page_count, KILN_SLOT_INVENTORY(cell)))
                needed = true;
        }
        if (!needed)
            return true;
        if (!gf::items::writeComponentTick::call(items_owner(), &ps, reinterpret_cast<void*>(world), kHashSlotSelection, player).ok())
            return false;
        if (!ps.ptr || ps.size < 216)
            return false;
        for (auto slot : equip) {
            auto cell = read<uint64_t>(ps.ptr, slot * 8);
            if (contains_page(pages, page_count, KILN_SLOT_INVENTORY(cell)))
                put(ps.ptr, slot * 8, uint64_t(0));
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
__declspec(noinline) bool reference_write_guarded(const Access* a, uint32_t player, uint32_t equip, uint64_t slot,
                                                  bool only_empty, bool has_only_from, const uint32_t* only_from_pages,
                                                  size_t only_from_count) {
    __try {
        PtrSize p{};
        const auto tr = gf::items::jobTracker::call(items_owner(), a->job);
        if (!tr.ok())
            return false;
        const auto fr = gf::items::jobWriteFlag::call(items_owner(), a->ctx);
        if (!fr.ok())
            return false;
        if (!gf::items::writeOther::call(items_owner(), &p, a->storage, tr.value, a->acc[A_SLOTSEL], player, fr.value).ok())
            return false;
        if (!p.ptr || p.size < 216)
            return false;
        const auto current = read<uint64_t>(p.ptr, equip * 8);
        if (only_empty && current != 0)
            return true;
        if (has_only_from && !contains_page(only_from_pages, only_from_count, KILN_SLOT_INVENTORY(current)))
            return true;
        std::memcpy(static_cast<uint8_t*>(p.ptr) + equip * 8, &slot, 8);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}
} // namespace
bool item_traits(void* registry, uint32_t item, ItemTraits* out) {
    auto info = static_cast<const uint8_t*>(item_info(item, registry));
    if (!info)
        return false;
    uint32_t flags = 0;
    if (!copy(&out->max_stack, info + E.item_max_stack, 2) || !copy(&flags, info + E.item_flags, 4) ||
        !copy(&out->category, info + 0xcc, 1) || !copy(&out->equip, info + 0x104, 1))
        return false;
    out->pide = flags & 2u;
    return true;
}
bool component_copy(uintptr_t world, uint32_t hash, uint32_t e, void* out, size_t size) {
    return copy(out, component(world, hash, e, size), size);
}
bool record_from_memory(const uint8_t* p, Record* out) {
    uint8_t bytes[56]{};
    if (!copy(bytes, p, sizeof bytes))
        return false;
    *out = {};
    out->count = read<uint16_t>(bytes, 0);
    out->slot = bytes[4];
    out->item = read<uint32_t>(bytes, 8);
    const unsigned present[]{3, 20, 32, 40, 7, 52}, offset[]{2, 12, 24, 36, 5, 44};
    for (unsigned i = 0; i < 6; ++i) {
        out->present[i] = bytes[present[i]] != 0;
        if (out->present[i])
            out->options[i].assign(bytes + offset[i], bytes + offset[i] + option_sizes[i]);
    }
    return true;
}
bool memory_from_record(const Record& r, uint8_t* out) {
    std::memset(out, 0, 56);
    put(out, 0, r.count);
    put(out, 4, r.slot);
    put(out, 8, r.item);
    const unsigned present[]{3, 20, 32, 40, 7, 52}, offset[]{2, 12, 24, 36, 5, 44};
    for (unsigned i = 0; i < 6; ++i)
        if (r.present[i]) {
            if (r.options[i].size() != option_sizes[i])
                return false;
            out[present[i]] = 1;
            std::memcpy(out + offset[i], r.options[i].data(), option_sizes[i]);
        }
    return true;
}
bool inventory_from_character(const void* character, Inventory* out) {
    if (!character)
        return false;
    const auto& l = S.layout;
    std::vector<uint8_t> b(static_cast<size_t>(l.list) + 24);
    if (l.list <= 0 || !copy(b.data(), character, b.size()))
        return false;
    *out = {};
    for (unsigned i = 0; i < 16; ++i) {
        auto p = b.data() + l.equip0 + i * l.equip_stride;
        if (p[56]) {
            Record r;
            if (!record_from_memory(p, &r))
                return false;
            out->equipment[i] = std::move(r);
        }
    }
    for (unsigned i = 0; i < 4; ++i) {
        auto p = b.data() + l.refs + i * 4;
        if (p[2])
            out->refs[i] = read<uint16_t>(p, 0);
    }
    auto main = b.data() + l.main_pages, extra = b.data() + l.extra_pages;
    out->main_pages = main[0];
    out->extra_pages = extra[0];
    uint32_t first[2]{read<uint32_t>(main, 4), read<uint32_t>(extra, 4)},
        count[2]{read<uint32_t>(main, 8), read<uint32_t>(extra, 8)};
    uint64_t n = read<uint64_t>(b.data(), l.list + 8), cap = read<uint64_t>(b.data(), l.list + 16);
    auto ptr = read<const uint8_t*>(b.data(), l.list);
    // A capture of a character without a backpack leaves the backpack range as its default {0, 0, 0} (page_ranges_ok):
    // refusing it refused every save's storage freeze of such a character ("refused freeze for slot mask", saves-io).
    if (out->main_pages > 16 || out->extra_pages > 16 || n > 248 || cap < n ||
        !page_ranges_ok(first[0], count[0], first[1], count[1], n) || (n && !ptr))
        return false;
    for (unsigned k = 0; k < 2; ++k) {
        if (!count[k])
            continue;
        if (first[k] > n || count[k] > n - first[k])
            return false;
        for (uint32_t i = 0; i < count[k]; ++i) {
            Record r;
            if (!record_from_memory(ptr + (first[k] + i) * l.record_stride, &r))
                return false;
            (k ? out->extra : out->main).push_back(std::move(r));
        }
    }
    return true;
}
bool character_witness(const void* p, uint64_t* out, uint32_t baseline, uint32_t* flags) {
    Inventory inv;
    std::vector<uint8_t> bytes;
    if (!out || !inventory_from_character(p, &inv) || !encode(inv, &bytes))
        return false;
    *out = witness(bytes);
    if (flags)
        *flags = KIS_WITNESS_READ | (inv.main_pages > baseline ? KIS_WITNESS_EXTRA_MAIN_PAGES : 0u);
    return true;
}
bool create_holder(const Access& a, uint32_t player, uint32_t slots, Holder* out, HolderBuild* diagnostic) {
    HolderBuild result{};
    *out = {};
    auto failed = [&] {
        if (out->entity) {
            destroy_holder(a, out, &result.cleanup);
            *out = {};
        }
        if (diagnostic)
            *diagnostic = result;
        return false;
    };
    result.stage = HolderStage::Preconditions;
    if (!S.structural_gate || !gf::items::createEntity::is_resolved() || !gf::spawn::destroyEntity::is_resolved() ||
        !S.server_world || !a.storage || !player || !slots || slots > KIS_MAX_SLOTS)
        return failed();
    // items/CreateEntity takes the World and finds the entity storage itself: hand it the live server World that owns
    // this storage, never the storage (#135) and never another world's.
    const uintptr_t world = world_of(a.storage);
    result.stage = HolderStage::World;
    if (!world || world != S.server_world())
        return failed();
    result.stage = HolderStage::Gate;
    if (!S.structural_gate())
        return failed(); // the only retryable case: no native call has run
    uint8_t setup[84]{};
    setup[81] = static_cast<uint8_t>((slots + 7) / 8 * 8);
    setup[82] = setup[81];
    setup[83] = 1;
    uint32_t owner = player;
    ComponentDesc cs[]{{kHashInventorySetup, 0, setup, 84}, {0xd7361788u, 0, &owner, 4}};
    CreateDesc d{};
    std::memcpy(d.guid, default_inventory_guid, 16);
    d.flags = 4;
    d.components = cs;
    d.count = 2;
    result.stage = HolderStage::RootCreate;
    result.native = make(world, &d);
    uint32_t root = result.native.value;
    if (result.native.error || !root || root <= kMaxPlayer || root == UINT32_MAX)
        return failed(); // never try to delete a reserved/unknown id
    result.root = root;
    out->entity = root;
    out->slots = slots;
    owner = root;
    for (uint32_t i = 0; i < (slots + 7) / 8; ++i) {
        uint8_t inv[96]{};
        cs[0] = {kHashInventory, 0, inv, 96};
        result.stage = HolderStage::PageCreate;
        result.page = i; // zero based; pages counts only accepted ids
        result.native = make(world, &d);
        uint32_t id = result.native.value;
        if (result.native.error || !id || id <= kMaxPlayer || id == UINT32_MAX)
            return failed();
        out->pages.push_back(id);
        ++result.pages;
        put(setup, i * 4, id);
        setup[64 + i] = 4;
    }
    result.stage = HolderStage::SetupLookup;
    result.page = UINT32_MAX;
    auto p = component(world, kHashInventorySetup, root, 84, &result.error, &result.setup_size);
    if (!p)
        return failed();
    result.stage = HolderStage::SetupCopy;
    if (!copy(p, setup, 84, &result.error))
        return failed();
    result.stage = HolderStage::None;
    if (diagnostic)
        *diagnostic = result;
    return true;
}
static bool destroy_holder_impl(const Access& a, const Holder* h, HolderCleanup* result) {
    if (!S.structural_gate || !S.structural_gate() || !gf::spawn::destroyEntity::is_resolved())
        return false;
    // Cleanup is only for exact native holders, never a player or a player's own Generic pages.
    if (!h || h->entity <= kMaxPlayer || h->entity == UINT32_MAX)
        return false;
    bool ok = true;
    auto destroy = [&](uint32_t entity) {
        NativeCall call{};
        const bool removed = remove(a.storage, entity, &call);
        ++result->calls;
        result->succeeded += removed ? 1u : 0u;
        result->last = call;
        if (!removed && !result->failed_entity) {
            result->failed_entity = entity;
            result->first_failed = call;
        }
        return removed;
    };
    const uintptr_t world = world_of(a.storage);
    uint8_t setup[84]{};
    const bool root_present = component_copy(world, kHashInventorySetup, h->entity, setup, sizeof setup);
    if (root_present && setup[kSetupFlags] != 0)
        return false;
    std::vector<uint32_t> present_pages;
    for (uint32_t page : h->pages) {
        if (page <= kMaxPlayer || page == UINT32_MAX)
            return false;
        uint32_t owner = 0;
        if (!component_copy(world, 0xd7361788u, page, &owner, sizeof owner)) {
            uint8_t inventory[96]{};
            if (component_copy(world, kHashInventory, page, inventory, sizeof inventory))
                return false;
            continue; // The engine may already have removed a leaving player's owned entities.
        }
        if (owner != h->entity)
            return false;
        present_pages.push_back(page);
    }
    for (uint32_t page : present_pages) {
        uint32_t inv[24]{};
        if (component_copy(world, kHashInventory, page, inv, 96))
            for (unsigned i = 0; i < 8; ++i)
                if (inv[3 * i + 2] && inv[3 * i + 2] != UINT32_MAX)
                    ok = destroy(inv[3 * i + 2]) && ok;
        ok = destroy(page) && ok;
    }
    if (root_present)
        ok = destroy(h->entity) && ok;
    return ok;
}
bool destroy_holder(const Access& a, const Holder* h, HolderCleanup* diagnostic) {
    HolderCleanup result{};
    result.attempted = true;
    result.reported_ok = destroy_holder_impl(a, h, &result);
    if (diagnostic)
        *diagnostic = result;
    return result.reported_ok;
}
bool insert_record(const Access& a, const Holder& h, const KilnStorageRecord& input, uint32_t* reason) {
    *reason = KIS_QUARANTINE_DECODE;
    if (!S.structural_gate || !S.structural_gate())
        return false;
    Record record;
    if (input.length > KIS_RECORD_MAX || !decode_record(input.data, input.length, &record))
        return false;
    if (record.slot != input.slot || record.item != input.item || record.count != input.count)
        return false;
    uint8_t memory[56]{};
    if (!gf::items::recordRead::is_resolved() || !read_record(input.data, input.length, memory))
        return false;
    if (record.slot >= h.slots || record.slot >= h.pages.size() * 8) {
        *reason = KIS_QUARANTINE_SLOT;
        return false;
    }
    auto info = item_info(record.item, a.items);
    if (!info) {
        *reason = KIS_QUARANTINE_UNKNOWN_ITEM;
        return false;
    }
    uint16_t max = 0;
    uint32_t flags = 0;
    if (!copy(&max, static_cast<uint8_t*>(info) + E.item_max_stack, 2) ||
        !copy(&flags, static_cast<uint8_t*>(info) + E.item_flags, 4)) {
        *reason = KIS_QUARANTINE_REBUILD;
        return false;
    }
    if (!record.count || record.count > max || ((flags & 2) && record.count != 1)) {
        *reason = KIS_QUARANTINE_COUNT;
        return false;
    }
    uint32_t page = h.pages[record.slot / 8];
    const uintptr_t world = world_of(a.storage);
    auto inv = static_cast<uint8_t*>(component(world, kHashInventory, page, 96));
    uint32_t old[3]{};
    if (!inv || !copy(old, inv + (record.slot % 8) * 12, 12)) {
        *reason = KIS_QUARANTINE_REBUILD;
        return false;
    }
    if (old[0] || old[1] || old[2]) {
        *reason = KIS_QUARANTINE_SLOT;
        return false;
    }
    uint32_t pide = 0;
    if (flags & 2) {
        uint8_t template_guid[16]{};
        // The same per-build capture createPide's spawn hook uses (+0x54c on 26430253, +0x550 on 27054986).
        const auto* host = items_api();
        constexpr char name[] = "items/item.pid_entity";
        int64_t pid_entity = 0;
        if (!host || !host->constant || host->constant(KilnStr{name, sizeof name - 1}, &pid_entity) != KILN_OK ||
            pid_entity <= 0 || static_cast<uint64_t>(pid_entity) > 0x1000 - sizeof template_guid ||
            !copy(template_guid, static_cast<const uint8_t*>(info) + pid_entity, sizeof template_guid) ||
            std::all_of(std::begin(template_guid), std::end(template_guid), [](uint8_t b) { return b == 0; })) {
            *reason = KIS_QUARANTINE_REBUILD;
            return false;
        }
        // PideFromRecord hands context +0 to items/CreateEntity (client 0xe507e4, server 0x7ac3e4): the World.
        uint8_t ctx[80]{};
        put(ctx, 0, world);
        put(ctx, 64, a.items);
        put(ctx, 72, a.attributes);
        pide = rebuild_record(memory, h.entity, info, ctx);
        if (!pide) {
            *reason = KIS_QUARANTINE_REBUILD;
            return false;
        }
    }
    // Rebuilding can create entities (and a gem), invalidating earlier component views.
    inv = static_cast<uint8_t*>(component(world, kHashInventory, page, 96));
    if (!inv || !copy(old, inv + (record.slot % 8) * 12, 12) || old[0] || old[1] || old[2]) {
        if (pide)
            remove(a.storage, pide);
        *reason = KIS_QUARANTINE_REBUILD;
        return false;
    }
    uint32_t stack[]{record.item, record.count, pide};
    if (!copy(inv + (record.slot % 8) * 12, stack, 12)) {
        if (pide)
            remove(a.storage, pide);
        *reason = KIS_QUARANTINE_REBUILD;
        return false;
    }
    if (pide) {
        auto is = static_cast<uint8_t*>(component(world, kHashItemState, pide, 20));
        if (!is) {
            std::memset(inv + (record.slot % 8) * 12, 0, 12);
            remove(a.storage, pide);
            *reason = KIS_QUARANTINE_REBUILD;
            return false;
        }
        uint64_t cell = KILN_SLOT_ID(page, record.slot % 8);
        auto owner = component(world, 0xd7361788u, pide, 4);
        if (!copy(is, &cell, 8) || !owner || !copy(owner, &h.entity, 4)) {
            std::memset(inv + (record.slot % 8) * 12, 0, 12);
            remove(a.storage, pide);
            *reason = KIS_QUARANTINE_REBUILD;
            return false;
        }
    }
    *reason = 0;
    return true;
}
bool freeze_holder(const Holder& h, void* attrs, void* bindings, EntityRef* ref, Entry* out) {
    if (!gf::items::recordFromStack::is_resolved() || !gf::items::recordWrite::is_resolved() || !ref || !ref->world)
        return false;
    const uintptr_t world = ref->world; // the game's own reference names the World (characters/CapturesDone)
    out->records.clear();
    for (size_t p = 0; p < h.pages.size(); ++p) {
        uint32_t inv[24]{};
        if (!component_copy(world, kHashInventory, h.pages[p], inv, 96))
            return false;
        for (unsigned i = 0; i < 8; ++i) {
            auto st = inv + i * 3;
            if (!st[0] || !st[1])
                continue;
            if (st[1] > 65535)
                return false;
            uint8_t memory[56]{};
            KilnStorageRecord r{};
            r.slot = static_cast<uint16_t>(p * 8 + i);
            if (!convert_record(memory, st, static_cast<uint8_t>(r.slot), attrs, bindings, ref) ||
                !write_record(memory, r.data, &r.length))
                return false;
            Record record;
            if (!decode_record(r.data, r.length, &record))
                return false;
            r.item = record.item;
            r.count = record.count;
            r.flags = r.data[7];
            r.level = record.present[0] ? record.options[0][0] : 0;
            out->records.push_back(r);
        }
    }
    out->row.count = static_cast<uint32_t>(out->records.size());
    std::copy(h.refs.begin(), h.refs.end(), out->row.refs);
    uint64_t selection[20]{};
    if (component_copy(world, kHashSlotSelection, ref->id, selection, sizeof selection)) {
        static constexpr unsigned equip[]{12, 14, 15, 16};
        for (unsigned r = 0; r < 4; ++r) {
            out->row.refs[r] = KIS_REF_NONE;
            auto cell = selection[equip[r]];
            for (size_t p = 0; p < h.pages.size(); ++p)
                if (KILN_SLOT_INVENTORY(cell) == h.pages[p] && KILN_SLOT_INDEX(cell) < 8)
                    out->row.refs[r] = static_cast<uint16_t>(p * 8 + KILN_SLOT_INDEX(cell));
        }
    }
    return true;
}
bool clear_holder_references(uintptr_t world, uint32_t player, const Holder& h) {
    if (!S.structural_gate || !S.structural_gate() || !gf::items::writeComponentTick::is_resolved())
        return false;
    return clear_holder_references_guarded(world, player, h.pages.data(), h.pages.size());
}
bool reference_write(const Access& a, uint32_t player, uint32_t equip, uint64_t slot, bool only_empty,
                     const std::vector<uint32_t>* only_from) {
    if (equip != 12 && equip != 14 && equip != 15 && equip != 16)
        return false;
    const bool has_only_from = only_from != nullptr;
    const uint32_t* pages = has_only_from ? only_from->data() : nullptr;
    const size_t count = has_only_from ? only_from->size() : 0;
    return reference_write_guarded(&a, player, equip, slot, only_empty, has_only_from, pages, count);
}
} // namespace kitems::storage
