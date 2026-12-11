// SPDX-License-Identifier: MIT
// kiln.combat.modattr: mods' own attributes (kiln_combat_modattr.h). The rules and the store are modattr_core.h
// (host-tested); this file is the glue: the service table, the six Before attachments on the game's attribute natives
// (kiln.abilities native_attach, the way the shelter attaches to applyBuff), players leaving, and the Pre housekeeping.
// Decision and evidence: /dev32/out/attr-custom/SPIKE.md (route H); docs: docs/kiln/services/attributes.md.
#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "kiln_api.h"
#include "modattr_core.h"
#include "services/kiln_abilities.h"
#include "services/kiln_caps.h"
#include "services/kiln_combat_modattr.h"
#include "services/kiln_players.h"
#include "services/kiln_types.h"
#include "services/kiln_world.h"

namespace kc::modattr {
void boot(const KilnApi* api, KilnOwner owner);
void on_ready();
void pre(uintptr_t world);
void world_reset();
}  // namespace kc::modattr

namespace {
using namespace kc::modattr;

const KilnApi* g_api = nullptr;
KilnOwner g_owner = 0;
const KilnAbilitiesApi* g_ab = nullptr;
const KilnWorldApi* g_world = nullptr;
const KilnCapsApi* g_caps = nullptr;
VarLayout g_vl{};          // keen::ImpactVariable as kiln.types reflects it (on_ready)
bool g_vl_ok = false;      // on_ready: reflected and sane; without it the natives are not attached

// the definitions: an immutable Table, replaced whole on the tick thread; the old ones stay alive (a job thread may be
// reading one) until the process ends: 25 KB per definition that added or changed something (one defined again
// unchanged, as a hot reload does, publishes nothing)
std::atomic<const Table*> g_table{nullptr};
std::vector<std::unique_ptr<Table>> g_tables;  // tick: every table ever published
std::unique_ptr<Store> g_store;                // made at boot, lives for the process
Counters g_counters;

KilnHandle g_attach[kNatives] = {};   // tick
uint32_t g_attached = 0;              // tick: how many of the six are on
bool g_attach_refused = false;        // tick: kiln.abilities said no for good (status.detail says why)
std::mutex g_detail_mu;
std::string g_detail = "nothing defined";  // g_detail_mu
uint64_t g_pres = 0;                       // tick
uint64_t g_drained = 0;                    // tick: the Pre of the last changes() call
constexpr uint64_t kSweepEvery = 64;       // about 2.5 s on a dedicated server

std::mutex g_left_mu;
std::vector<uint32_t> g_left;  // g_left_mu: players who left, cleared in the next Pre

void logf(int32_t level, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    int n = std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    if (n < 0) return;
    if (static_cast<size_t>(n) >= sizeof buf) n = sizeof buf - 1;
    std::string line = "modattr: ";
    line.append(buf, static_cast<size_t>(n));
    g_api->log(g_owner, level, KilnStr{line.data(), line.size()});
}
#define LOGI(...) logf(KILN_LOG_INFO, __VA_ARGS__)
#define LOGW(...) logf(KILN_LOG_WARN, __VA_ARGS__)

KilnStr ks(const char* s) { return KilnStr{s, std::strlen(s)}; }
bool on_tick() { return !g_api->on_tick_thread || g_api->on_tick_thread(); }
// The row combat.mod_attributes: available when the game's grant paths can reach mod attributes (kiln.abilities' native
// attachments are here and none was refused); code-only reads and writes work either way.
void report_row() {
    if (!g_caps || !g_caps->report) return;
    std::string why;
    {
        std::lock_guard l(g_detail_mu);
        why = g_detail;
    }
    const Table* t = g_table.load();
    const uint32_t n = t ? t->count : 0;
    const bool on = g_ab != nullptr && !g_attach_refused;
    char text[320];
    if (on)
        std::snprintf(text, sizeof text, "%u mod attribute(s); %s", n,
                      g_attached == kNatives ? "the game's six attribute natives answer them (gear, buffs, food, skills)"
                                             : "the game's attribute natives are attached at the first definition");
    else
        std::snprintf(text, sizeof text, "%u mod attribute(s); code reads and writes only: %s", n, why.c_str());
    static const char kRow[] = "combat.mod_attributes";
    g_caps->report(g_owner, KilnStr{kRow, sizeof kRow - 1}, on ? KILN_CAP_AVAILABLE : KILN_CAP_UNAVAILABLE,
                   on ? KILN_CAP_REASON_NONE : KILN_CAP_REASON_SERVICE_MISSING, KilnStr{text, std::strlen(text)});
}

void set_detail(const std::string& s) {
    {
        std::lock_guard l(g_detail_mu);
        g_detail = s;
    }
    report_row();
}

// ---- the natives (the thread that runs impact_simulation, inside the step) ----
void KILN_CALL on_native(KilnNativeCall* c, void* user) {
    if (!c || c->original_called) return;  // a mod's wrap already ran the game's native
    const Table* t = g_table.load(std::memory_order_acquire);
    if (!t || !t->count) return;
    const Call call{c->args, c->argc, static_cast<const uint8_t*>(c->layout), c->layout_count, c->data, c->data_size, g_vl};
    const Answer a = handle(static_cast<Native>(reinterpret_cast<uintptr_t>(user)), call, *t, *g_store, g_counters);
    if (!a.answered) return;
    c->out_error = a.error;
    c->out_value = a.value;
}

// Tick, not inside a native call: the six attachments, once anything is defined. Before, priority 1000: a mod
// attribute is answered before any mod's own Before or Natives.Wrap of the same native (they see game ids as before).
void sync_attach() {
    if (g_attached == kNatives || g_attach_refused) return;
    const Table* t = g_table.load();
    if (!t || !t->count) return;
    if (!g_vl_ok) {
        g_attach_refused = true;
        set_detail("kiln.types does not reflect keen::ImpactVariable on this build (size, type, size, offsetInBytes): the natives' "
                   "arguments cannot be read, so gear, buffs and skills cannot grant mod attributes (code still can)");
        LOGW("keen::ImpactVariable is not reflected: gear, buffs and skills cannot grant mod attributes");
        return;
    }
    if (!g_ab) {
        g_attach_refused = true;
        set_detail("kiln.abilities' native attachments are not here: gear, buffs and skills cannot grant mod attributes "
                   "(code still can)");
        LOGW("kiln.abilities' native attachments are not here: gear, buffs and skills cannot grant mod attributes");
        return;
    }
    for (uint32_t i = 0; i < kNatives; ++i) {
        if (g_attach[i]) continue;
        uint32_t refusal = 0;
        KilnHandle h = 0;
        const KilnResult rc = g_ab->native_attach(g_owner, kNativeHash[i], nullptr, KILN_NATIVE_BEFORE, 1000, &on_native,
                                                  reinterpret_cast<void*>(static_cast<uintptr_t>(i)), &h, &refusal);
        if (rc == KILN_OK) {
            g_attach[i] = h;
            ++g_attached;
        } else if (rc != KILN_ERR_WRONG_THREAD) {
            g_attach_refused = true;
            char why[200];
            std::snprintf(why, sizeof why, "kiln.abilities refused the %s attachment (rc %d, refusal %u)", kNativeName[i], rc,
                          refusal);
            set_detail(why);
            LOGW("%s: gear, buffs and skills cannot grant mod attributes (code still can)", why);
            return;
        }
    }
    if (g_attached == kNatives) {
        set_detail("");  // and the row
        LOGI("attached to the game's six attribute natives: gear, buffs, food and skills grant mod attributes (%u defined)",
             t->count);
    }
}

void drop_left() {
    std::vector<uint32_t> left;
    {
        std::lock_guard l(g_left_mu);
        left.swap(g_left);
    }
    for (uint32_t e : left) g_store->clear(e);
}

void KILN_CALL on_player(const KilnPlayerEvent* ev, void*) {
    if (!ev || ev->kind != KILN_PLAYER_LEFT) return;
    std::lock_guard l(g_left_mu);
    if (g_left.size() < 4096) g_left.push_back(ev->player.entity);
}

// ---- the table ----
KilnResult KILN_CALL t_define(KilnOwner, const KilnModAttrDef* d, uint32_t* out_index) {
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    if (!d || d->size < sizeof(KilnModAttrDef)) return KILN_ERR_INVALID_ARGUMENT;
    for (int i = 0; i < 4; ++i) {
        if (!d->ids[i]) return KILN_ERR_INVALID_ARGUMENT;
        for (int j = 0; j < i; ++j)
            if (d->ids[i] == d->ids[j]) return KILN_ERR_INVALID_ARGUMENT;
    }
    if (std::isnan(d->default_value) || std::isnan(d->min) || std::isnan(d->max) || d->min > d->max ||
        !std::isfinite(d->default_value))
        return KILN_ERR_INVALID_ARGUMENT;
    const Table* old = g_table.load();
    uint32_t index = old ? old->count : 0;
    if (old) {
        uint32_t at = 0, slot = 0;
        if (old->find(d->ids[0], &at, &slot)) {
            const Def& e = old->defs[at];
            if (slot != kRoot || std::memcmp(e.ids, d->ids, sizeof e.ids) != 0) {
                if (out_index) *out_index = at;
                return KILN_ERR_INVALID_ARGUMENT;
            }
            index = at;  // a redefinition: same ids
        } else {
            for (int i = 1; i < 4; ++i)
                if (old->find(d->ids[i], &at, &slot)) {
                    if (out_index) *out_index = at;
                    return KILN_ERR_INVALID_ARGUMENT;
                }
        }
    }
    if (index >= kMax) return KILN_ERR_BUFFER_TOO_SMALL;
    const bool again = old && index < old->count;
    if (again) {
        const Def& e = old->defs[index];
        if (std::memcmp(&e.def, &d->default_value, sizeof(float)) == 0 && std::memcmp(&e.min, &d->min, sizeof(float)) == 0 &&
            std::memcmp(&e.max, &d->max, sizeof(float)) == 0 && e.flags == d->flags) {
            if (out_index) *out_index = index;  // the same definition again (a hot reload): nothing to publish
            sync_attach();
            return KILN_OK;
        }
    }
    auto t = std::make_unique<Table>();
    if (old) std::memcpy(static_cast<void*>(t.get()), old, sizeof(Table));
    Def& nd = t->defs[index];
    std::memcpy(nd.ids, d->ids, sizeof nd.ids);
    nd.def = d->default_value, nd.min = d->min, nd.max = d->max, nd.flags = d->flags;
    if (index == t->count) {
        for (uint32_t s = 0; s < 4; ++s)
            if (!t->put(d->ids[s], index << 2 | s)) return KILN_ERR_BUFFER_TOO_SMALL;
        ++t->count;
    }
    g_table.store(t.get(), std::memory_order_release);
    const Table* now = t.get();
    g_tables.push_back(std::move(t));
    // a redefinition: the values every entity holds follow the new default, Min, Max and formula at once
    if (again) resettle(*now, *g_store, index);
    if (out_index) *out_index = index;
    sync_attach();
    return KILN_OK;
}

KilnResult KILN_CALL t_get(KilnEntity e, uint32_t id, float* out) {
    const Table* t = g_table.load(std::memory_order_acquire);
    uint32_t index = 0, slot = 0;
    if (!out) return KILN_ERR_INVALID_ARGUMENT;
    if (!t || !t->find(id, &index, &slot)) return KILN_ERR_NOT_FOUND;
    *out = read_value(*t, g_store->find(e), index, slot);
    return KILN_OK;
}

KilnResult KILN_CALL t_slots(KilnEntity e, uint32_t index, KilnModAttrValue* out) {
    if (!out || out->size < sizeof(KilnModAttrValue)) return KILN_ERR_INVALID_ARGUMENT;
    const Table* t = g_table.load(std::memory_order_acquire);
    if (!t || index >= t->count) return KILN_ERR_NOT_FOUND;
    const Row* r = g_store->find(e);
    out->own = r && r->active.load(std::memory_order_acquire) ? 1u : 0u;
    out->base = read_value(*t, r, index, kBase);
    out->multiplier = read_value(*t, r, index, kMult);
    out->adder = read_value(*t, r, index, kAdder);
    out->inner = t->inner(index, out->base - t->defs[index].def, out->multiplier - 1.0f, out->adder);
    out->effective = read_value(*t, r, index, kRoot);
    return KILN_OK;
}

KilnResult KILN_CALL t_change(KilnOwner, KilnEntity e, uint32_t id, uint32_t op, float operand, float* out) {
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    const Table* t = g_table.load();
    uint32_t index = 0, slot = 0;
    if (!t || !t->find(id, &index, &slot)) return KILN_ERR_NOT_FOUND;
    if (op > kSet || std::isnan(operand) || (op == kDiv && operand == 0.0f) || !e) return KILN_ERR_INVALID_ARGUMENT;
    float after = 0;
    if (!change(*t, *g_store, e, index, slot, op, operand, &after)) {
        g_counters.refused.fetch_add(1, std::memory_order_relaxed);
        return KILN_ERR_BUFFER_TOO_SMALL;
    }
    if (out) *out = after;
    return KILN_OK;
}

KilnResult KILN_CALL t_set_effective(KilnEntity e, uint32_t index, float value) {
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    const Table* t = g_table.load();
    if (!t || index >= t->count) return KILN_ERR_NOT_FOUND;
    if (!(t->defs[index].flags & kFormula) || !e) return KILN_ERR_INVALID_ARGUMENT;
    if (!set_formula(*t, *g_store, e, index, value)) {
        g_counters.refused.fetch_add(1, std::memory_order_relaxed);
        return KILN_ERR_BUFFER_TOO_SMALL;
    }
    return KILN_OK;
}

uint32_t KILN_CALL t_changes(KilnModAttrChange* out, uint32_t capacity) {
    const Table* t = g_table.load();
    if (!t) return 0;
    if (!out || !capacity) return pending(*g_store);
    g_drained = g_pres;
    return collect(*t, *g_store, capacity, [&](uint32_t e, uint32_t i, float v) {
        KilnModAttrChange& c = *out++;
        c.entity = e, c.index = i, c.value = v, c.reserved = 0;
    });
}

uint32_t KILN_CALL t_entities(KilnEntity* out, uint32_t capacity) {
    uint32_t n = 0;
    g_store->each([&](Row& r) {
        if (!r.active.load(std::memory_order_acquire)) return;
        if (out && n < capacity) out[n] = r.entity.load(std::memory_order_acquire);
        ++n;
    });
    return n;
}

KilnResult KILN_CALL t_clear(KilnEntity e) {
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    g_store->clear(e);
    return KILN_OK;
}

KilnResult KILN_CALL t_status(KilnModAttrStatus* out) {
    if (!out || out->size < sizeof(KilnModAttrStatus)) return KILN_ERR_INVALID_ARGUMENT;
    const Table* t = g_table.load(std::memory_order_acquire);
    out->defined = t ? t->count : 0;
    out->attached = g_attached;
    out->entities = g_store ? g_store->count() : 0;
    out->answered = g_counters.answered.load(std::memory_order_relaxed);
    out->passed = g_counters.passed.load(std::memory_order_relaxed);
    out->refused = g_counters.refused.load(std::memory_order_relaxed);
    out->bad_calls = g_counters.bad_calls.load(std::memory_order_relaxed);
    std::lock_guard l(g_detail_mu);
    std::snprintf(out->detail, sizeof out->detail, "%s", g_detail.c_str());
    return KILN_OK;
}

const KilnCombatModAttrApi kTable = {
    {sizeof(KilnCombatModAttrApi), KILN_COMBAT_MODATTR_VERSION},
    &t_define,
    &t_get,
    &t_slots,
    &t_change,
    &t_set_effective,
    &t_changes,
    &t_entities,
    &t_clear,
    &t_status,
};

}  // namespace

namespace kc::modattr {

void boot(const KilnApi* api, KilnOwner owner) {
    g_api = api;
    g_owner = owner;
    g_store = std::make_unique<Store>();
    api->register_service(owner, ks(KILN_COMBAT_MODATTR_SERVICE), &kTable);
}

// keen::ImpactVariable from kiln.types: its size and the offsets of type (its value), size and offsetInBytes.
bool reflect_layout() {
    const auto* types = static_cast<const KilnTypesApi*>(g_api->service(ks(KILN_TYPES_SERVICE), 1));
    if (!types || types->header.size < offsetof(KilnTypesApi, type_field) + sizeof(void*) || !types->type_by_name ||
        !types->type_info || !types->type_field)
        return false;
    const KilnType* t = types->type_by_name(ks("keen::ImpactVariable"));
    if (!t) return false;
    KilnTypeInfo info{};
    info.size = sizeof info;
    if (types->type_info(t, &info) != KILN_OK) return false;
    int64_t type = -1, size = -1, off = -1;
    for (uint32_t i = 0; i < info.field_count; ++i) {
        KilnTypeField f{};
        if (types->type_field(t, i, &f) != KILN_OK) continue;
        const std::string name(f.name.ptr, f.name.len);
        if (name == "type") type = static_cast<int64_t>(f.offset);
        else if (name == "size") size = static_cast<int64_t>(f.offset);
        else if (name == "offsetInBytes") off = static_cast<int64_t>(f.offset);
    }
    const int64_t stride = static_cast<int64_t>(info.type_size);
    if (type < 0 || size < 0 || off < 0 || stride <= 0 || type + 4 > stride || size + 2 > stride || off + 2 > stride) return false;
    g_vl = VarLayout{static_cast<uint32_t>(stride), static_cast<uint32_t>(type), static_cast<uint32_t>(size), static_cast<uint32_t>(off)};
    return true;
}

void on_ready() {
    g_vl_ok = reflect_layout();
    if (g_vl_ok)
        LOGI("keen::ImpactVariable: %u bytes, type +0x%x, size +0x%x, offsetInBytes +0x%x", g_vl.stride, g_vl.type, g_vl.size, g_vl.offset);
    g_ab = static_cast<const KilnAbilitiesApi*>(g_api->service(ks(KILN_ABILITIES_SERVICE), 1));
    if (g_ab && (g_ab->header.size < offsetof(KilnAbilitiesApi, native_attach_state) + sizeof(void*) || !g_ab->native_attach ||
                 !g_ab->native_detach))
        g_ab = nullptr;
    if (g_ab && g_ab->native_counters) {
        KilnNativeCounters nc{};
        nc.size = sizeof nc;
        if (g_ab->native_counters(&nc) != KILN_OK || !(nc.flags & KILN_NATIVE_COUNTERS_NATIVES)) g_ab = nullptr;
    }
    g_world = static_cast<const KilnWorldApi*>(g_api->service(ks(KILN_WORLD_SERVICE), 1));
    if (g_world && (g_world->header.size < sizeof(KilnWorldApi) || !g_world->exists)) g_world = nullptr;
    g_caps = static_cast<const KilnCapsApi*>(g_api->service(ks(KILN_CAPS_SERVICE), 1));
    if (!g_ab) set_detail("kiln.abilities' native attachments are not here on this build: gear, buffs and skills cannot grant mod "
                          "attributes");
    else report_row();
    const auto* players = static_cast<const KilnPlayersApi*>(g_api->service(ks(KILN_PLAYERS_SERVICE), 1));
    KilnHandle h = 0;
    if (!players || players->subscribe(g_owner, &on_player, nullptr, &h) != KILN_OK)
        LOGW("kiln.players is not here: a player's mod attribute values are dropped when the sweep finds them gone");
    sync_attach();  // a mod that defined before Kiln's services were ready
}

void pre(uintptr_t world) {
    if (!world) return;
    sync_attach();
    drop_left();
    if (++g_pres % kSweepEvery != 0 || !g_store->count()) return;
    // entities that are gone (a creature that died with a mod attribute's buff on it) and rows with nothing left
    if (g_world) {
        std::vector<uint32_t> gone;
        g_store->each([&](Row& r) {
            const uint32_t e = r.entity.load();
            if (e && r.active.load() && !g_world->exists(e)) gone.push_back(e);
        });
        for (uint32_t e : gone) g_store->clear(e);
    }
    // nobody reads the changes (no managed side): drop them, so rows that hold nothing can leave
    if (g_pres - g_drained > 2 * kSweepEvery) {
        if (const Table* t = g_table.load()) collect(*t, *g_store, UINT32_MAX, [](uint32_t, uint32_t, float) {});
    }
    g_store->sweep();
}

void world_reset() {
    if (g_store) g_store->reset();
    std::lock_guard l(g_left_mu);
    g_left.clear();
}

}  // namespace kc::modattr
