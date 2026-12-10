// SPDX-License-Identifier: MIT
// gate: binder playerState (rules.digRadius, rakeRadius, overgrowthRadius, decayRadius, mineAnyMaterial: the player's terraforming)
// kiln.rules' tool tuning (since 0.2.0-dev.32.16; features rules.tool_radius and rules.mine_any; the math in
// tool_tuning.h; docs/re/rules.md 4.1, docs/kiln/services/rules.md "Tool tuning").
//
//  - radius: a link on TerraformImpact (the Terraforming native: out, Slice<u32>* args, NativeCtx* ctx) under its own
//    owner, kiln.rules.tuning, ordered before kiln.tools, kiln.gameplay and kiln.rules. For an acting player whose rules
//    carry a radius factor for the kind of edit, the context and the instance data are copied, the copy's radius (and
//    the dig's damage) scaled, and the rest of the chain and the game run on the copy: the program's own data is never
//    written. kiln.tools' family strokes reach this link with their marker kind, which is never scaled (their area check
//    stays true); kiln.gameplay's zones and kiln.rules' dig damage see the scaled call. Server world only (the root's
//    rules are the server world's per-entity ones).
//  - mine any: rules.cpp's terrain damage hook (rules.dig) asks again with the softer hardness categories softer() gives.
//
// Everything is resolved before the link goes in: the argument places (sigdb rules/terraform.arg_*), that this build's
// impact context matches Kiln's mirror (gameplay/impact.arg_base, arg_offset, arg_stride against abilities/engine.h),
// keen::TerraformingType's values, keen::ds::impact::DamageTerraformingSetup's fields and keen::HardnessCategory's values
// (kiln.types, by name). Every read of the game's memory is guarded; a fault counts, and the game's own call runs.
#include <windows.h>

#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <memory>
#include <new>
#include <string>

#include "../abilities/engine.h"  // kab::NativeCtx, kab::ImpactVariable, kab::ArgSlice: Kiln's mirror of the native ABI
#include "creative.h"
#include "game_functions/gameplay.g.h"
#include "kiln_game_enum.hpp"
#include "services/kiln_gameplay.h"
#include "tool_tuning.h"

namespace kiln_rules_tuning {
namespace {

namespace gf = kiln::gate::functions;
namespace tt = kiln_tool_tuning;
namespace TerraformFn = gf::gameplay::terraformImpact;
static_assert(tt::impact_id("TerraformingType") == kab::fnv1a("TerraformingType"));

// Runs outermost on gameplay.terraformImpact: before kiln.rules (100) and kiln.tools/kiln.gameplay (0).
constexpr int32_t kTunePriority = 200;

const KilnApi* g_api = nullptr;
struct Subs {
    gf::Subscription before;
    gf::Subscription after;
};
Subs& g_subs = *new Subs();
tt::Layout g_layout;   // written before the link goes in; read-only after
tt::Hardness g_hard;   // written before g_mine_on is published
std::atomic<bool> g_mine_on{false};
std::atomic<uint64_t> g_scaled{0}, g_skipped{0}, g_mined{0}, g_faults{0};
std::atomic<uint32_t> g_said{0};  // the refusals already logged once (bit per tt::Scaled)
// the reach check (written before the link goes in; read-only after): BuildZoneSystem at iter_ctx + g_access, its base
// list at + g_bases; kiln.gameplay's zone query (null: kiln.gameplay is not loaded, so there are no Kiln zones)
int64_t g_access = -1, g_bases = -1;
const KilnGameplayApi* g_gameplay = nullptr;

// BuildZoneSystem's base list record, as cursor.cpp reads it (altar_placement.h Bounds: lower inclusive, upper exclusive)
struct ZoneBase {
    int64_t low[3], high[3];
    uint8_t id[16];
    uint32_t entity;
    uint8_t shape, owner_kind, abandoned, spare;
};
static_assert(sizeof(ZoneBase) == 72 && offsetof(ZoneBase, shape) == 0x44); // kiln-game-value: sigdb build/zone.stride and tools/area.shape checked before the link goes in (as cursor.cpp)
struct BaseList {
    const uint8_t* data;
    uint64_t count;
};
// Kiln's bound on the base list (as cursor.cpp and kiln.tools' build_area.cpp)
constexpr uint64_t kMaxBases = 4096;

// The most instance data copied for one call (Kiln's bound, as kiln.tools' copy: impact_args.h).
constexpr uint64_t kMaxData = 65536;

void logf(int level, const char* fmt, ...) {
    char b[512];
    va_list ap;
    va_start(ap, fmt);
    const int n = std::vsnprintf(b, sizeof b, fmt, ap);
    va_end(ap);
    if (n > 0) kiln_rules_bridge::log(level, b);
}

bool cst(const char* name, int64_t* out) { return g_api->constant(KilnStr{name, std::strlen(name)}, out) == KILN_OK; }
bool feat(const char* name) { return g_api->feature(KilnStr{name, std::strlen(name)}); }

// The call as copied under the guard: no object with a destructor lives here.
struct Raw {
    kab::NativeCtx ctx;
    uint64_t argc;
    uint32_t handles[tt::kMaxArgs];
    kab::ImpactVariable vars[tt::kMaxArgs];
    bool have[tt::kMaxArgs];
};

// false: a fault (code set) or not a call this reads (code 0)
bool read_raw(const void* args, const void* ctx, Raw* out, [[maybe_unused]] unsigned long* code) {
    __try {
        std::memcpy(&out->ctx, ctx, sizeof out->ctx);
        const auto* slice = static_cast<const kab::ArgSlice*>(args);
        out->argc = slice->count;
        if (!slice->data || slice->count == 0 || slice->count > tt::kMaxArgs) return false;
        std::memcpy(out->handles, slice->data, size_t(slice->count) * sizeof(uint32_t));
        const auto* table = reinterpret_cast<const kab::ImpactVariable*>(out->ctx.layout);
        for (uint64_t i = 0; i < slice->count; ++i) {
            const uint32_t index = out->handles[i] & 0xffffu;  // a handle's variable index (the native ABI's)
            out->have[i] = out->handles[i] != 0 && table && index < out->ctx.layout_count;
            if (out->have[i]) std::memcpy(&out->vars[i], &table[index], sizeof out->vars[i]);
        }
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool copy_data(const uint8_t* from, uint8_t* to, size_t n, [[maybe_unused]] unsigned long* code) {
    __try {
        std::memcpy(to, from, n);
        return true;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

const char* why(tt::Scaled s) {
    switch (s) {
        case tt::Scaled::Layout: return "an argument is unbound or not of the Terraforming native's type or size";
        case tt::Scaled::Aliased: return "a scaled value is also another argument's input";
        case tt::Scaled::Range: return "the game's radius is not a positive number";
        case tt::Scaled::Base: return "the larger hit would reach a base its point is outside of";
        case tt::Scaled::Zone: return "the larger hit would reach a Kiln zone that denies the player terraforming";
        case tt::Scaled::Unchecked: return "where the larger hit would reach could not be checked";
        default: return "the call's data could not be read";
    }
}

void skip(tt::Scaled s) {
    g_skipped.fetch_add(1, std::memory_order_relaxed);
    const uint32_t bit = 1u << static_cast<uint32_t>(s);
    if (!(g_said.fetch_or(bit, std::memory_order_relaxed) & bit))
        logf(KILN_LOG_WARN, "tool radius: a terraforming call was left as the game's (%s); said once", why(s));
}

// The bases the larger hit reaches, from BuildZoneSystem's list, read under a guard: Unknown on a fault (code set), no
// list, a list that changed while it was read, or a record reach cannot test.
tt::Reach read_bases(uintptr_t iter_ctx, const int64_t hit[3], const int64_t lo[3], const int64_t hi[3],
                     [[maybe_unused]] unsigned long* code) {
    if (!iter_ctx) return tt::Reach::Unknown;
    __try {
        uintptr_t zones = 0;
        std::memcpy(&zones, reinterpret_cast<const void*>(iter_ctx + uintptr_t(g_access)), sizeof zones);
        if (!zones) return tt::Reach::Unknown;
        BaseList list{};
        std::memcpy(&list, reinterpret_cast<const void*>(zones + uintptr_t(g_bases)), sizeof list);
        if (list.count > kMaxBases || (list.count && !list.data)) return tt::Reach::Unknown;
        tt::Reach r = tt::Reach::Ok;
        for (uint64_t i = 0; i < list.count && r == tt::Reach::Ok; ++i) {
            ZoneBase b;
            std::memcpy(&b, list.data + i * sizeof(ZoneBase), sizeof b);
            tt::BaseBox box{{b.low[0], b.low[1], b.low[2]}, {b.high[0], b.high[1], b.high[2]}, b.shape};
            r = tt::base_reach(hit, lo, hi, box);
        }
        BaseList now{};
        std::memcpy(&now, reinterpret_cast<const void*>(zones + uintptr_t(g_bases)), sizeof now);
        return now.data == list.data && now.count == list.count ? r : tt::Reach::Unknown;
    } __except (*code = GetExceptionCode(), EXCEPTION_EXECUTE_HANDLER) {
        return tt::Reach::Unknown;
    }
}

// Whether the larger hit (radius `reached`) may run: Ok, or why it runs as the game's (work-49: a scaled hit never
// reaches where an unscaled hit at the same point could not; what cannot be decided runs as the game's).
tt::Scaled reach(const kab::NativeCtx& c, const tt::Impact& in, const uint8_t* data, size_t n, uint32_t player, float reached,
                 unsigned long* code) {
    int64_t hit[3], lo[3], hi[3];
    if (!tt::position(g_layout, in, data, n, hit) || !tt::reach_bounds(hit, reached, lo, hi)) return tt::Scaled::Unchecked;
    const tt::Reach bases = read_bases(c.iter_ctx, hit, lo, hi, code);
    if (bases != tt::Reach::Ok) return bases == tt::Reach::Base ? tt::Scaled::Base : tt::Scaled::Unchecked;
    if (g_gameplay) {
        uint32_t zone = 0;
        const KilnVec3 at{std::ldexp(double(hit[0]), -32), std::ldexp(double(hit[1]), -32), std::ldexp(double(hit[2]), -32)};
        if (g_gameplay->zone_denies_sphere(player, at, double(reached), KILN_GAMEPLAY_DENY_TERRAFORM, &zone))
            return zone ? tt::Scaled::Zone : tt::Scaled::Unchecked;
    }
    return tt::Scaled::Ok;
}

struct TuneFrame {
    kab::NativeCtx copy{};
    std::unique_ptr<uint8_t[]> data;
    void* out = nullptr;
    void* args = nullptr;
    void* orig_ctx = nullptr;
};
constexpr int kTuneDepth = 8;
thread_local TuneFrame t_tune_stack[kTuneDepth];
thread_local int t_tune_depth = 0;

void hk_tune_before(TerraformFn::BeforeEvent& ev) {
    if (t_tune_depth >= kTuneDepth || !kiln_rules_bridge::any_tool_radius() || !ev.args || !ev.ctx) return;
    Raw raw{};
    unsigned long code = 0;
    if (!read_raw(ev.args, ev.ctx, &raw, &code)) {
        if (code) g_faults.fetch_add(1, std::memory_order_relaxed);
        else skip(tt::Scaled::Layout);
        return;
    }
    const uint64_t n = raw.ctx.data_size;
    if (!raw.ctx.data || n == 0 || n > kMaxData) {
        skip(tt::Scaled::Layout);
        return;
    }
    std::unique_ptr<uint8_t[]> data(new (std::nothrow) uint8_t[n]);
    if (!data) return;
    if (!copy_data(raw.ctx.data, data.get(), n, &code)) {
        g_faults.fetch_add(1, std::memory_order_relaxed);
        return;
    }
    tt::Impact in;
    in.argc = static_cast<uint32_t>(raw.argc);
    for (uint32_t i = 0; i < in.argc; ++i)
        if (raw.have[i]) in.arg[i] = {true, raw.vars[i].type, raw.vars[i].size, raw.vars[i].offset};
    const uint32_t player = tt::root(g_layout, in, data.get(), n);
    KilnRulesPlayer rules;
    if (!player || !kiln_rules_bridge::rules_of(player, &rules)) return;
    const tt::Tool tool = tt::tool(g_layout, in, data.get(), n);
    const float f = tt::factor(rules, tool);
    if (tool == tt::Tool::None || f == 1.0f) return;
    float reached = 0.0f;
    tt::Scaled s = tt::scale(g_layout, in, data.get(), n, tool, f, &reached);
    if (s == tt::Scaled::Ok) s = reach(raw.ctx, in, data.get(), n, player, reached, &code);
    if (s != tt::Scaled::Ok) {
        if (code) g_faults.fetch_add(1, std::memory_order_relaxed);
        skip(s);
        return;
    }
    TuneFrame& frame = t_tune_stack[t_tune_depth++];
    frame.copy = raw.ctx;
    frame.copy.data = data.get();
    frame.data = std::move(data);
    frame.out = ev.resultOut;
    frame.args = ev.args;
    frame.orig_ctx = ev.ctx;
    g_scaled.fetch_add(1, std::memory_order_relaxed);
    ev.ctx = &frame.copy;
}

void hk_tune_after(TerraformFn::AfterEvent& ev) {
    if (t_tune_depth <= 0) return;
    TuneFrame& frame = t_tune_stack[t_tune_depth - 1];
    if (ev.ctx != &frame.copy && !(ev.resultOut == frame.out && ev.args == frame.args && ev.ctx != frame.orig_ctx)) return;
    --t_tune_depth;
    frame.data.reset();
    frame.out = nullptr;
    frame.args = nullptr;
    frame.orig_ctx = nullptr;
}

bool resolve_hardness(const KilnTypesApi* t, tt::Hardness* h) {
    static const char* const kNames[5] = {"Soft", "SlightlyHard", "ModeratelyHard", "Hard", "VeryHard"};
    for (int i = 0; i < 5; ++i) h->breakable[i] = kiln::game_enum::value(t, "keen::HardnessCategory", kNames[i]);
    h->unbreakable = kiln::game_enum::value(t, "keen::HardnessCategory", "Unbreakable");
    h->ok = h->unbreakable >= 0;
    for (int64_t v : h->breakable) h->ok = h->ok && v >= 0 && v <= 0xff;
    return h->ok;
}

bool resolve_layout(const KilnTypesApi* t, tt::Layout* l, std::string& why_not) {
    namespace ge = kiln::game_enum;
    const char* kind = "keen::TerraformingType";
    l->remove = ge::value(t, kind, "Remove");
    l->flatten = ge::value(t, kind, "Flatten");
    l->flatten_horizontal = ge::value(t, kind, "FlattenHorizontal");
    l->overgrowth_add = ge::value(t, kind, "OvergrowthAdd");
    l->overgrowth_remove = ge::value(t, kind, "OvergrowthRemove");
    l->decay_add = ge::value(t, kind, "DecayAdd");
    l->decay_remove = ge::value(t, kind, "DecayRemove");
    const uint32_t kind_size = ge::type_size(t, kind);
    if (l->remove < 0 || kind_size == 0 || kind_size > 8) return why_not = "keen::TerraformingType", false;
    l->kind_size = static_cast<uint16_t>(kind_size);
    const char* setup = "keen::ds::impact::DamageTerraformingSetup";
    static const char* const kFields[5] = {"softDamage", "slightlyHardDamage", "moderatelyHardDamage", "hardDamage", "veryHardDamage"};
    const uint32_t setup_size = ge::type_size(t, setup);
    if (setup_size == 0 || setup_size > 0xffff) return why_not = setup, false;
    l->damage_size = static_cast<uint16_t>(setup_size);
    l->damage_fields = 0;
    for (const char* f : kFields) {
        uint64_t at = 0;
        uint32_t size = 0;
        if (!ge::field(t, setup, f, &at, &size) || size != sizeof(int32_t) || at + size > setup_size)
            return why_not = std::string(setup) + "." + f, false;
        l->damage_at[l->damage_fields++] = static_cast<uint16_t>(at);
    }
    // the hit's point (the reach check)
    const char* transform = "keen::WorldTransform";
    const uint32_t transform_size = ge::type_size(t, transform);
    uint64_t position = 0;
    uint32_t position_size = 0;
    if (transform_size == 0 || transform_size > 0xffff || !ge::field(t, transform, "position", &position, &position_size) ||
        position_size != 3 * sizeof(int64_t) || position + position_size > transform_size)
        return why_not = "keen::WorldTransform.position", false;
    l->transform_size = static_cast<uint16_t>(transform_size);
    l->position_at = static_cast<uint16_t>(position);
    return true;
}

// The reach check's other inputs: BuildZoneSystem's base list (cursor.cpp's layout, checked the same way) and
// kiln.gameplay's sphere zone query. false with `why_not` set when one is not as Kiln reads it.
bool resolve_reach(const KilnApi* api, std::string& why_not) {
    int64_t count = -1, shape = -1, stride = -1;
    if (!cst("tools/area.access_zones", &g_access) || g_access <= 0 || g_access > 0x1000 || !cst("tools/area.bases", &g_bases) ||
        g_bases <= 0 || g_bases > 0x1000 || !cst("tools/area.count", &count) || count != g_bases + int64_t(offsetof(BaseList, count)) ||
        !cst("tools/area.shape", &shape) || shape != int64_t(offsetof(ZoneBase, shape)) || !cst("build/zone.stride", &stride) ||
        stride != int64_t(sizeof(ZoneBase)))
        return why_not = "build zone layout", false;
    g_gameplay = nullptr;
    const auto* gp = api->service ? static_cast<const KilnGameplayApi*>(api->service(
                                        KilnStr{KILN_GAMEPLAY_SERVICE, sizeof(KILN_GAMEPLAY_SERVICE) - 1}, KILN_GAMEPLAY_VERSION))
                                  : nullptr;
    if (gp) {
        if (gp->header.size < offsetof(KilnGameplayApi, zone_denies_sphere) + sizeof(void*) || !gp->zone_denies_sphere)
            return why_not = "kiln.gameplay zone query", false;
        g_gameplay = gp;
    }
    return true;
}

}  // namespace

uint32_t install(const KilnApi* api, const KilnTypesApi* types, bool dig, std::string& off) {
    g_api = api;
    if (!gf::bound() && api) gf::bind_from(api);
    g_subs.before.reset();
    g_subs.after.reset();
    g_mine_on.store(false, std::memory_order_release);  // resolved anew (install runs once; host tests run it again)
    g_hard = tt::Hardness{};
    uint32_t bits = 0;
    auto note = [&off](const std::string& s) { off += off.empty() ? s : ", " + s; };
    // mine any: inside rules.dig's terrain damage hook
    if (!feat("rules.mine_any")) note("mine any (rules.mine_any)");
    else if (!dig) note("mine any (needs rules.dig)");
    else if (!types) note("mine any (kiln.types)");
    else if (!resolve_hardness(types, &g_hard)) note("mine any (keen::HardnessCategory)");
    else {
        g_mine_on.store(true, std::memory_order_release);
        bits |= KILN_RULES_HOOK_MINE_ANY;
    }
    // the radius: its own link on TerraformImpact
    int64_t base = -1, offset = -1, stride = -1, at[6] = {-1, -1, -1, -1, -1, -1};
    static const char* const kArgs[6] = {"rules/terraform.arg_root", "rules/terraform.arg_type", "rules/terraform.arg_damage",
                                         "rules/terraform.arg_range", "rules/terraform.arg_range_flatten",
                                         "rules/terraform.arg_transform"};
    bool places = true;
    for (int i = 0; i < 6; ++i) places = places && cst(kArgs[i], &at[i]) && at[i] >= 0 && at[i] < int64_t(tt::kMaxArgs);
    std::string why_not;
    if (!feat("rules.tool_radius")) note("tool radius (rules.tool_radius)");
    else if (!TerraformFn::is_resolved() || !cst("gameplay/impact.arg_base", &base) ||
             !cst("gameplay/impact.arg_offset", &offset) || !cst("gameplay/impact.arg_stride", &stride) || !places)
        note("tool radius (sigdb)");
    else if (base != int64_t(offsetof(kab::NativeCtx, data)) || offset != int64_t(offsetof(kab::ImpactVariable, offset)) ||
             stride != int64_t(sizeof(kab::ImpactVariable)))
        note("tool radius (this build's impact context differs from Kiln's)");
    else if (!types) note("tool radius (kiln.types)");
    else if (!resolve_layout(types, &g_layout, why_not)) note("tool radius (" + why_not + ")");
    else if (!resolve_reach(api, why_not)) note("tool radius (" + why_not + ")");
    else {
        g_layout.root = uint32_t(at[0]), g_layout.kind = uint32_t(at[1]), g_layout.damage = uint32_t(at[2]);
        g_layout.range = uint32_t(at[3]), g_layout.range_flatten = uint32_t(at[4]), g_layout.transform = uint32_t(at[5]);
        g_layout.ok = true;
        const char* id = "kiln.rules.tuning";
        const KilnOwner owner = api->owner_create ? api->owner_create(KilnStr{id, std::strlen(id)}) : 0;
        if (owner) {
            g_subs.after = TerraformFn::after(owner, &hk_tune_after, kTunePriority, 0, "rules/ToolRadius");
            if (g_subs.after) g_subs.before = TerraformFn::before(owner, &hk_tune_before, kTunePriority, 0, "rules/ToolRadius");
        }
        if (g_subs.before && g_subs.after) {
            bits |= KILN_RULES_HOOK_TOOL_RADIUS;
        } else {
            g_subs.before.reset();
            g_subs.after.reset();
            g_layout.ok = false;
            note("tool radius (hook failed)");
        }
    }
    logf(KILN_LOG_INFO, "tool tuning: radius %s, mine any %s", bits & KILN_RULES_HOOK_TOOL_RADIUS ? "on" : "OFF",
         bits & KILN_RULES_HOOK_MINE_ANY ? "on" : "OFF");
    return bits;
}

uint8_t* mine_any(uint8_t* r, uint8_t hardness, uint8_t* (*ask)(void*, uint8_t), void* ctx) {
    float d = 0.0f;
    if (!r || !ask || (tt::dealt(r, &d) && d > 0.0f) || !g_mine_on.load(std::memory_order_acquire)) return r;
    uint8_t softer[8];
    const int n = tt::softer(g_hard, hardness, softer, 8);
    for (int i = 0; i < n; ++i) {
        uint8_t* a = ask(ctx, softer[i]);
        if (a && tt::dealt(a, &d) && d > 0.0f) {
            g_mined.fetch_add(1, std::memory_order_relaxed);
            return a;
        }
    }
    return n ? ask(ctx, hardness) : r;  // nothing softer dealt damage: the game's own answer again
}

uint64_t scaled() { return g_scaled.load(std::memory_order_relaxed); }
uint64_t skipped() { return g_skipped.load(std::memory_order_relaxed); }
uint64_t mines() { return g_mined.load(std::memory_order_relaxed); }
uint64_t faults() { return g_faults.load(std::memory_order_relaxed); }

}  // namespace kiln_rules_tuning
