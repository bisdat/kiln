// SPDX-License-Identifier: MIT
// gate: binder creatureState (kiln.creatures' guarded engine access)
// kiln.creatures: guarded engine access. Game function calls route through kiln.gate.functions (which already SEH-guards
// native invocations); raw layout reads and callback dispatch stay SEH-guarded here.
#include <windows.h>

#include "game_functions/content.g.h"
#include "game_functions/creatures.g.h"
#include "game_functions/items.g.h"
#include "game_functions/world.g.h"
#include "internal.h"

namespace kcr {

namespace gf = kiln::gate::functions;

bool seh_component(uintptr_t w, uint32_t hash, uint32_t entity, void** out, uint32_t* size) {
    *out = nullptr;
    if (size) *size = 0;
    if (!w || !entity || !gf::world::getComponent::is_resolved()) return false;
    Slice s{};
    const auto res = gf::world::getComponent::call(g_owner, &s, reinterpret_cast<void*>(w), hash, entity);
    if (!res.ok()) return false;
    *out = s.ptr;
    if (size) *size = static_cast<uint32_t>(s.size);
    return s.ptr != nullptr;
}

bool seh_template_component(uintptr_t w, uint32_t hash, uint32_t entity, void** out) {
    *out = nullptr;
    if (!w || !entity || !gf::world::getTemplateComponent::is_resolved()) return false;
    const auto res = gf::world::getTemplateComponent::call(g_owner, reinterpret_cast<void*>(w), hash, entity);
    if (!res.ok()) return false;
    *out = res.value;
    return *out != nullptr;
}

bool seh_transform(uintptr_t w, uint32_t entity, int64_t** out) {
    *out = nullptr;
    if (!w || !entity || !gf::world::getEntityTransform::is_resolved()) return false;
    const auto res = gf::world::getEntityTransform::call(g_owner, reinterpret_cast<void*>(w), entity);
    if (!res.ok()) return false;
    *out = const_cast<int64_t*>(static_cast<const int64_t*>(res.value));
    return *out != nullptr;
}

namespace {
// The entity record from the entity map (storage + entity_map), checked against its id.
bool record_of(uintptr_t w, uint32_t entity, uint8_t** rec) {
    *rec = nullptr;
    uint8_t* storage = reinterpret_cast<uint8_t*>(w + L.world_storage);
    uint8_t* map = storage + L.entity_map;
    const uint32_t id = entity;
    const auto si = gf::creatures::entityMapFind::call(g_owner, map, &id);
    uint64_t cap = 0;
    uint8_t* values = nullptr;
    if (!si.ok() || !seh_read(map + L.map_cap, &cap, sizeof cap) || si.value >= cap ||
        !seh_read(map + L.map_values, &values, sizeof values) || !values)
        return false;
    uint8_t* r = nullptr;
    uint32_t got = 0;
    if (!seh_read(values + si.value * 8, &r, sizeof r) || !r ||
        !seh_read(r + 0x10, &got, sizeof got) || got != entity)
        return false;
    *rec = r;
    return true;
}
}  // namespace

bool seh_template_slot(uintptr_t w, uint32_t hash, uint32_t entity, void*** out) {
    *out = nullptr;
    if (!w || !F.slots || !entity) return false;
    uint8_t* storage = reinterpret_cast<uint8_t*>(w + L.world_storage);
    uint8_t* registry = nullptr;
    if (!seh_read(storage, &registry, sizeof registry) || !registry) return false;
    uint16_t ti = 0;
    if (!seh_component_index(registry + L.tpl_map, hash, &ti)) return false;
    uint8_t* rec = nullptr;
    if (!record_of(w, entity, &rec)) return false;
    const uint8_t* arch = nullptr;
    uint64_t bits = 0;
    if (!seh_read(rec + L.rec_archetype, &arch, sizeof arch) || !arch ||
        !seh_read(arch + (ti >> 6) * 8, &bits, sizeof bits))
        return false;
    if (!((bits >> (ti & 63)) & 1)) return true;  // the archetype has no such template component: no slot
    uint16_t col = 0;
    uint8_t* chunk = nullptr;
    uint32_t index = 0;
    if (!seh_read(arch + L.tpl_columns + 2 * ti, &col, sizeof col) ||
        !seh_read(rec + L.rec_chunk, &chunk, sizeof chunk) || !chunk ||
        !seh_read(rec + L.rec_index, &index, sizeof index))
        return false;
    *out = reinterpret_cast<void**>(chunk + col + static_cast<uint64_t>(index) * 8);
    return true;
}

bool seh_component_index(void* map, uint32_t hash, uint16_t* out) {
    *out = 0;
    if (!map || !gf::items::componentMapFind::is_resolved()) return false;
    const uint32_t h = hash;
    const auto res = gf::items::componentMapFind::call(g_owner, map, &h);
    if (!res.ok() || !res.value) return false;
    return seh_read(res.value, out, sizeof *out);
}

bool seh_record_template(uintptr_t w, uint32_t entity, uintptr_t* out) {
    *out = 0;
    if (!w || !entity || !gf::creatures::entityMapFind::is_resolved()) return false;
    uint8_t* rec = nullptr;
    if (!record_of(w, entity, &rec)) return false;
    return seh_read(rec + L.rec_template, out, sizeof *out);
}

bool seh_read(const void* p, void* out, size_t n) {
    if (!p) return false;
    __try {
        std::memcpy(out, p, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_write(void* p, const void* in, size_t n) {
    if (!p) return false;
    __try {
        std::memcpy(p, in, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool seh_current_entity(void* program_ctx, uint32_t* out) {
    *out = 0;
    if (!program_ctx || !gf::world::currentEntityId::is_resolved()) return false;
    uint32_t v = 0;
    const auto res = gf::world::currentEntityId::call(g_owner, program_ctx, &v);
    if (!res.ok()) return false;
    if (res.value) return seh_read(res.value, out, sizeof *out);
    *out = v;
    return true;
}

bool seh_type_by_hash(uint32_t hash, uintptr_t* out) {
    *out = 0;
    if (!gf::content::typeByHash::is_resolved()) return false;
    const auto res = gf::content::typeByHash::call(g_owner, hash);
    if (!res.ok() || !res.value) return false;
    *out = reinterpret_cast<uintptr_t>(res.value);
    return true;
}

bool seh_arsenal_find(void* registry, const uint8_t* guid, void** out) {
    *out = nullptr;
    if (!registry || !gf::creatures::arsenalFind::is_resolved()) return false;
    const auto res = gf::creatures::arsenalFind::call(g_owner, registry, guid);
    if (!res.ok()) return false;
    *out = res.value;
    return true;
}

bool seh_listener(KilnCreatureListenerFn f, const KilnCreatureEvent* ev, uint32_t n, void* user, uint32_t* out,
                  unsigned long* code) {
    __try {
        *out = f(ev, n, user);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

}  // namespace kcr
