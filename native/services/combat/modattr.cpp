// SPDX-License-Identifier: MIT
// kiln.combat.modattr: mods' own attributes (kiln_combat_modattr.h). The rules and the store are modattr_core.h
// (host-tested); this file is the glue: the service table, the six Before attachments on the game's attribute natives
// (kiln.abilities native_attach, the way the shelter attaches to applyBuff), players leaving, and the Pre housekeeping.
// Decision and evidence: /dev32/out/attr-custom/SPIKE.md (route H); docs: docs/kiln/services/attributes.md.
// Item bonuses (lane modattr-equip): the table and the applier are modattr_equip.h (host-tested); here the players'
// Equipment components are read each Pre (kiln.world, the layout from kiln.types) and kiln.internal.modbonus is published
// for the items registry. Evidence: /dev32/out/modattr-equip/RE.md.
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

#include "../content/gameconfig_internal.h"
#include "../owner_retire.h"
#include "kiln_api.h"
#include "modattr_core.h"
#include "modattr_equip.h"
#include "modbonus_internal.h"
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
void release_owner(KilnOwner owner);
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

// ---- item bonuses (lane modattr-equip) ----
equip::Items g_items;            // tick (copy(): any thread)
equip::Applier g_applier;        // tick, under g_eq_mu (equipped() reads it from any thread)
std::mutex g_eq_mu;
equip::Layout g_eq;              // Equipment.equipmentImpacts as kiln.types reflects it (on_ready)
bool g_eq_ok = false;            // on_ready: reflected and sane; without it nothing is applied
uint32_t g_eq_hash = 0, g_sel_hash = 0;  // component hashes of Equipment, SlotSelection
const KilnPlayersApi* g_players = nullptr;
uint32_t g_player_slots = 16;    // player entities are slot + 1 (kiln.players status.slots, at most 64)
std::vector<uint32_t> g_extra;   // tick: other holders (a SlotSelection outside the player slots), found every kFindEvery Pre
bool g_find_due = true;          // tick: look for them at the next Pre (a world's first; then every kFindEvery)
constexpr uint64_t kFindEvery = 64;
constexpr uint64_t kRegistryOwner = 0;  // the items registry's layer of the table (a mod's owner is never 0)
std::mutex g_eq_detail_mu;
std::string g_eq_detail = "no server world yet";  // g_eq_detail_mu
std::atomic<bool> g_eq_on{false};
std::mutex g_retired_mu;
std::vector<KilnOwner> g_retired;  // g_retired_mu: owners the core revoked (a mod unloaded): their item bonuses go in the next Pre
// review of lane modattr-equip: a mod attribute's ids share items.configs' key space with the game's config ids (both FNV-1a-32 of a
// GUID). Each defined attribute's four ids are looked up in kiln.gamedata's config vocabulary (kiln.internal.gameconfig) when it is
// defined, again each kFindEvery Pre while the vocabulary is not built; a clash is logged as an error and counted in the
// capability row, and the items registry refuses that key (it cannot tell the two apart). Nothing else of the attribute changes.
std::vector<uint32_t> g_clash_pending;  // tick: attribute indexes whose ids are not all looked up yet
std::atomic<uint32_t> g_clashes{0};     // ids found to clash (the capability row says how many)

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
#define LOGE(...) logf(KILN_LOG_ERROR, __VA_ARGS__)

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
    char text[480];
    // lane modattr-equip: whether item bonuses (data on items, from the players' equipment) apply here
    const char* items = g_eq_ok ? "; item bonuses follow the game's equipment" : "; item bonuses are off (kiln.log says why)";
    char clash[96] = "";
    if (const uint32_t c = g_clashes.load())
        std::snprintf(clash, sizeof clash, "; %u id(s) clash with the game's config ids (kiln.log names them)", c);
    if (on)
        std::snprintf(text, sizeof text, "%u mod attribute(s); %s%s%s", n,
                      g_attached == kNatives ? "the game's six attribute natives answer them (gear, buffs, food, skills)"
                                             : "the game's attribute natives are attached at the first definition",
                      items, clash);
    else
        std::snprintf(text, sizeof text, "%u mod attribute(s); code reads and writes only: %s%s%s", n, why.c_str(), items, clash);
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
    for (uint32_t e : left) {
        g_store->clear(e);
        std::lock_guard l(g_eq_mu);
        g_applier.forget(e);  // whoever has the id next is computed afresh (the row's generation moved too)
    }
}

void KILN_CALL on_player(const KilnPlayerEvent* ev, void*) {
    if (!ev || ev->kind != KILN_PLAYER_LEFT) return;
    std::lock_guard l(g_left_mu);
    if (g_left.size() < 4096) g_left.push_back(ev->player.entity);
}

// ---- the table ----
// The defined attributes' ids against the game's config ids (tick, review of lane modattr-equip): each pending index's four ids in
// kiln.gamedata's config vocabulary (kiln.internal.gameconfig, a look that never walks the programs); an index with an id not known
// yet stays pending (pre() looks again every kFindEvery steps). A clash is an error in kiln.log and a count in the capability row.
void check_clashes() {
    if (g_clash_pending.empty()) return;
    const auto* gc = static_cast<const KilnGameConfigInternalApi*>(
        g_api->service(ks(KILN_GAMECONFIG_INTERNAL_SERVICE), KILN_GAMECONFIG_INTERNAL_VERSION));
    if (!gc || gc->header.version != KILN_GAMECONFIG_INTERNAL_VERSION || gc->header.size < sizeof(KilnGameConfigInternalApi) || !gc->declared)
        return;
    const Table* t = g_table.load();
    if (!t) return;
    static const char* const kSlotName[4] = {"value", "base", "multiplier", "adder"};
    std::vector<uint32_t> keep;
    const uint32_t before = g_clashes.load();
    for (const uint32_t index : g_clash_pending) {
        if (index >= t->count) continue;
        const Def& d = t->defs[index];
        uint32_t r[4];
        bool unknown = false;
        for (int k = 0; k < 4; ++k) unknown |= (r[k] = gc->declared(d.ids[k])) == KILN_GAMECONFIG_UNKNOWN;
        if (unknown) {
            keep.push_back(index);
            continue;
        }
        for (int k = 0; k < 4; ++k)
            if (r[k] == KILN_GAMECONFIG_YES) {
                g_clashes.fetch_add(1);
                LOGE("mod attribute 0x%08x: its %s id 0x%08x is also a config id of the game's (a game program declares it): items.configs "
                     "cannot tell the two apart, so the items registry refuses configs.0x%08x on every item (the attribute's grants, code and "
                     "gear blocks' bonuses are not affected); give the attribute another name (Attributes.Define; kiln.log's line "
                     "\"<key>: ids 0x%08x ...\" names it)",
                     d.ids[0], kSlotName[k], d.ids[k], d.ids[k], d.ids[0]);
            }
    }
    g_clash_pending.swap(keep);
    if (g_clashes.load() != before) report_row();
}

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
    if (!again) {  // a new attribute: its ids against the game's config ids (a redefinition keeps its ids)
        g_clash_pending.push_back(index);
        check_clashes();
    }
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
    out->own = r && r->holds() ? 1u : 0u;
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
        if (!r.holds()) return;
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

// ---- item bonuses ----
KilnResult KILN_CALL t_item_bonus(KilnOwner owner, uint32_t item, uint32_t attribute, double value) {
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    if (owner == kRegistryOwner || !item || !attribute || !std::isfinite(value)) return KILN_ERR_INVALID_ARGUMENT;
    if (kiln::retire::gone(owner)) return KILN_ERR_REVOKED;  // a mod that unloaded gives no more (its queued bonuses arrive late)
    return g_items.put(owner, item, attribute, value) ? KILN_OK : KILN_ERR_BUFFER_TOO_SMALL;
}

KilnResult KILN_CALL t_item_bonus_clear(KilnOwner owner) {
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    if (owner == kRegistryOwner) return KILN_ERR_INVALID_ARGUMENT;
    g_items.clear(owner);
    return KILN_OK;
}

uint32_t KILN_CALL t_item_bonuses(uint32_t item, KilnModAttrItemBonus* out, uint32_t capacity, uint64_t* out_generation) {
    if (on_tick() && g_items.dirty()) g_items.publish();  // the tick's own changes since the last step, at once
    static_assert(sizeof(equip::Bonus) == sizeof(KilnModAttrItemBonus) && offsetof(equip::Bonus, value) == offsetof(KilnModAttrItemBonus, value),
                  "equip::Bonus is KilnModAttrItemBonus");
    return g_items.copy(item, reinterpret_cast<equip::Bonus*>(out), out ? capacity : 0, out_generation);
}

KilnResult KILN_CALL t_equipped(KilnEntity e, KilnModAttrEquipped* out) {
    if (!out || out->size < sizeof(KilnModAttrEquipped)) return KILN_ERR_INVALID_ARGUMENT;
    std::lock_guard l(g_eq_mu);
    const equip::Holder* h = g_applier.find(e);
    if (!h || !h->set) return KILN_ERR_NOT_FOUND;
    std::memcpy(out->items, h->items, sizeof out->items);
    out->step = h->step;
    out->generation = h->items_gen;
    return KILN_OK;
}

KilnResult KILN_CALL t_equip_status(KilnModAttrEquipStatus* out) {
    if (!out || out->size < sizeof(KilnModAttrEquipStatus)) return KILN_ERR_INVALID_ARGUMENT;
    out->on = g_eq_on.load() ? 1u : 0u;
    {
        std::lock_guard l(g_eq_mu);
        out->holders = static_cast<uint32_t>(g_applier.holders());
        out->applied = g_applier.applied();
        out->refused = g_applier.refused();
    }
    out->items = g_items.items();
    out->generation = g_items.generation();
    std::lock_guard l(g_eq_detail_mu);
    std::snprintf(out->detail, sizeof out->detail, "%s", out->on ? "" : g_eq_detail.c_str());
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
    &t_item_bonus,
    &t_item_bonus_clear,
    &t_item_bonuses,
    &t_equipped,
    &t_equip_status,
};

// ---- kiln.internal.modbonus: the items registry's layer ----
uint32_t KILN_CALL i_is_mod_attribute(uint32_t id) {
    const Table* t = g_table.load(std::memory_order_acquire);
    uint32_t index = 0, slot = 0;
    return t && t->find(id, &index, &slot) ? 1u : 0u;
}

KilnResult KILN_CALL i_set_registry_item_bonus(uint32_t item, uint32_t attribute, double value) {
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    if (!item || !attribute || !std::isfinite(value)) return KILN_ERR_INVALID_ARGUMENT;
    return g_items.put(kRegistryOwner, item, attribute, value) ? KILN_OK : KILN_ERR_BUFFER_TOO_SMALL;
}

KilnResult KILN_CALL i_clear_registry() {
    if (!on_tick()) return KILN_ERR_WRONG_THREAD;
    g_items.clear(kRegistryOwner);
    return KILN_OK;
}

const KilnModBonusInternalApi kModBonus = {
    {sizeof(KilnModBonusInternalApi), KILN_MODBONUS_INTERNAL_VERSION},
    &i_is_mod_attribute,
    &i_set_registry_item_bonus,
    &i_clear_registry,
};

void set_eq_detail(const char* s) {
    std::lock_guard l(g_eq_detail_mu);
    g_eq_detail = s;
}

// Each Pre (tick, between steps, a server world): the players' (and other holders') active items, and the equipment layer of
// whoever's moved. No item carrying a bonus and nobody holding one: nothing is read.
void equip_pump() {
    {
        std::vector<KilnOwner> gone;
        {
            std::lock_guard l(g_retired_mu);
            gone.swap(g_retired);
        }
        for (KilnOwner o : gone) g_items.clear(o);  // its gear blocks' bonuses go with it
    }
    if (g_items.dirty()) g_items.publish();
    const Table* t = g_table.load();
    if (!g_eq_ok || !g_world || !g_world->component || !t || !t->count) return;
    if (!g_items.entries() && !g_applier.nonzero()) return;
    if (g_find_due || g_pres % kFindEvery == 0) {
        g_find_due = false;
        if (g_players && g_players->status) {
            KilnPlayersStatus st{};
            st.size = sizeof st;
            if (g_players->status(&st) == KILN_OK && st.slots) g_player_slots = st.slots < KILN_PLAYERS_MAX_SLOTS ? st.slots : KILN_PLAYERS_MAX_SLOTS;
        }
        if (g_world->find && g_sel_hash) {
            KilnEntity found[256];
            uint32_t n = 0;
            const KilnResult rc = g_world->find(g_sel_hash, found, 256, &n);
            if (rc == KILN_OK || rc == KILN_ERR_BUFFER_TOO_SMALL) {
                if (n > 256) n = 256;
                g_extra.clear();
                for (uint32_t i = 0; i < n; ++i)
                    if (found[i] > g_player_slots) g_extra.push_back(found[i]);
            }
        }
    }
    std::lock_guard l(g_eq_mu);
    auto one = [&](uint32_t e) {
        uint32_t size = 0;
        const void* eq = g_world->component(e, g_eq_hash, &size);
        uint32_t items[equip::kSlots];
        equip::read_active(static_cast<const uint8_t*>(eq), eq ? size : 0, g_eq, items);
        static bool warned = false;  // tick: an Equipment component too short for its 11 slots reads as no items; said once
        if (const uint64_t need = static_cast<uint64_t>(g_eq.impacts) + static_cast<uint64_t>(g_eq.count) * g_eq.stride; eq && !warned && size < need) {
            warned = true;
            LOGW("entity %u's Equipment is %u bytes, too short for the 11 impact slots kiln.types places in %llu (of %u): its items give "
                 "no mod attribute bonus", e, size, static_cast<unsigned long long>(need), g_eq.component);
        }
        g_applier.update(*t, *g_store, g_items, e, items, g_pres);
    };
    for (uint32_t e = 1; e <= g_player_slots; ++e) one(e);
    for (uint32_t e : g_extra) one(e);
}

}  // namespace

namespace kc::modattr {

void boot(const KilnApi* api, KilnOwner owner) {
    g_api = api;
    g_owner = owner;
    g_store = std::make_unique<Store>();
    api->register_service(owner, ks(KILN_COMBAT_MODATTR_SERVICE), &kTable);
    if (api->register_service(owner, ks(KILN_MODBONUS_INTERNAL_SERVICE), &kModBonus) != KILN_OK)
        LOGW("kiln.internal.modbonus was not published: the items registry cannot give mod attribute bonuses (gear blocks still can)");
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

// Equipment.equipmentImpacts from kiln.types (modattr_equip.h reflect(): the same code the host tests run over the current
// builds' sigdb/types captures; docs: RE.md "The 11 slots"). false: a member is missing or not what Kiln reads on this build.
static_assert(equip::TypeView::kTypedef == KILN_TYPE_TYPEDEF && equip::TypeView::kStruct == KILN_TYPE_STRUCT &&
                  equip::TypeView::kStaticArray == KILN_TYPE_STATIC_ARRAY,
              "modattr_equip.h's TypeView kinds are kiln_types.h's");
struct KilnTypes final : equip::TypeView {
    const KilnTypesApi* api;
    explicit KilnTypes(const KilnTypesApi* a) : api(a) {}
    const void* named(const char* qualified) const override { return api->type_by_name(ks(qualified)); }
    bool info(const void* t, uint32_t* kind, uint64_t* size, const void** inner) const override {
        KilnTypeInfo i{};
        i.size = sizeof i;
        if (!t || api->type_info(static_cast<const KilnType*>(t), &i) != KILN_OK) return false;
        *kind = i.kind, *size = i.type_size, *inner = i.inner;
        return true;
    }
    bool own_field(const void* t, std::string_view name, uint64_t* offset, const void** type) const override {
        KilnTypeInfo i{};
        i.size = sizeof i;
        if (!t || api->type_info(static_cast<const KilnType*>(t), &i) != KILN_OK) return false;
        for (uint32_t k = 0; k < i.field_count; ++k) {
            KilnTypeField f{};
            if (api->type_field(static_cast<const KilnType*>(t), k, &f) != KILN_OK) continue;
            if (std::string_view(f.name.ptr, f.name.len) == name) return *offset = f.offset, *type = f.type, true;
        }
        return false;
    }
};

bool reflect_equipment(equip::Layout* out, std::string* why) {
    const auto* types = static_cast<const KilnTypesApi*>(g_api->service(ks(KILN_TYPES_SERVICE), 1));
    if (!types || types->header.size < offsetof(KilnTypesApi, type_field) + sizeof(void*) || !types->type_by_name ||
        !types->type_info || !types->type_field)
        return *why = "kiln.types is not here", false;
    return equip::reflect(KilnTypes(types), out, why);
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
    {
        std::string why;
        g_eq_ok = g_world && g_world->component && g_world->component_hash && reflect_equipment(&g_eq, &why);
        if (g_eq_ok) {
            g_eq_hash = g_world->component_hash(ks("Equipment"));
            g_sel_hash = g_world->component_hash(ks("SlotSelection"));
            LOGI("Equipment.equipmentImpacts +0x%x, %u x 0x%x bytes (itemInstance.itemId +0x%x): item bonuses follow the game's equipment",
                 g_eq.impacts, g_eq.count, g_eq.stride, g_eq.item);
        } else {
            if (why.empty()) why = "kiln.world's component reads are not here";
            set_eq_detail(("item bonuses are off: " + why).c_str());
            LOGW("item bonuses are off: %s", why.c_str());
        }
    }
    g_caps = static_cast<const KilnCapsApi*>(g_api->service(ks(KILN_CAPS_SERVICE), 1));
    if (!g_ab) set_detail("kiln.abilities' native attachments are not here on this build: gear, buffs and skills cannot grant mod "
                          "attributes");
    else report_row();
    const auto* players = static_cast<const KilnPlayersApi*>(g_api->service(ks(KILN_PLAYERS_SERVICE), 1));
    g_players = players && players->header.size >= offsetof(KilnPlayersApi, status) + sizeof(void*) ? players : nullptr;
    KilnHandle h = 0;
    if (!players || players->subscribe(g_owner, &on_player, nullptr, &h) != KILN_OK)
        LOGW("kiln.players is not here: a player's mod attribute values are dropped when the sweep finds them gone");
    sync_attach();  // a mod that defined before Kiln's services were ready
}

void pre(uintptr_t world) {
    if (!world) return;
    sync_attach();
    drop_left();
    ++g_pres;
    if (g_eq_ok && !g_eq_on.exchange(true)) set_eq_detail("");
    if (!g_clash_pending.empty() && g_pres % kFindEvery == 0) check_clashes();  // ids the vocabulary did not know at their definition
    equip_pump();  // item bonuses: the players' active items, between steps
    if (g_pres % kSweepEvery != 0 || !g_store->count()) return;
    // entities that are gone (a creature that died with a mod attribute's buff on it) and rows with nothing left
    if (g_world) {
        std::vector<uint32_t> gone;
        g_store->each([&](Row& r) {
            const uint32_t e = r.entity.load();
            if (e && r.holds() && !g_world->exists(e)) gone.push_back(e);
        });
        for (uint32_t e : gone) g_store->clear(e);
    }
    // nobody reads the changes (no managed side): drop them, so rows that hold nothing can leave
    if (g_pres - g_drained > 2 * kSweepEvery) {
        if (const Table* t = g_table.load()) collect(*t, *g_store, UINT32_MAX, [](uint32_t, uint32_t, float) {});
    }
    g_store->sweep();
}

// The core revoked `owner` (combat.cpp release_held, any thread): its item bonuses go in the next Pre.
void release_owner(KilnOwner owner) {
    if (owner == kRegistryOwner) return;
    std::lock_guard l(g_retired_mu);
    g_retired.push_back(owner);
}

void world_reset() {
    if (g_store) g_store->reset();
    {
        std::lock_guard l(g_eq_mu);
        g_applier.reset();  // the layers went with the store: the next world's equipment sets them again
        g_extra.clear();
        g_find_due = true;  // the next world's holders at its first Pre, not up to kFindEvery steps later
    }
    if (g_eq_on.exchange(false)) set_eq_detail("no server world");
    std::lock_guard l(g_left_mu);
    g_left.clear();
}

}  // namespace kc::modattr
