// SPDX-License-Identifier: MIT
// Animation state holds (anim_state.cpp): per-owner animationStateId overrides applied in an After stage on
// locomotion_animation, with one-shot retriggerCount bumps, root-motion mask clearing, multi-owner layers, fast slice
// skip, despawn/world-stop/owner-release cleanup, and fail-closed behaviour when reflection or slot views are absent.
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <vector>

#include "../anim_state.cpp"

namespace kcr {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 1;
uint64_t g_step = 0;
Layout L;
Fns fn;
Features F;
std::vector<std::pair<int, std::string>> g_logs;
void logf(int level, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    g_logs.emplace_back(level, buf);
}
}  // namespace kcr

namespace {
int failures = 0, checks = 0;
#define CHECK(c)                                                     \
    do {                                                             \
        ++checks;                                                    \
        if (!(c)) {                                                  \
            ++failures;                                              \
            std::printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
        }                                                            \
    } while (0)

constexpr uint32_t kOffRootMotion = 0x228;
constexpr uint32_t kOffStateId = 0x22c;
constexpr uint32_t kOffRetrigger = 0x230;
constexpr uint32_t kIdle = 0x1490bed7u;
constexpr uint32_t kDieFullBody = 0x5e840c07u;
constexpr uint32_t kDeathLoop = 0x7af03811u;

struct Entity {
    uint8_t anim[1104] = {};
    uint32_t state() const {
        uint32_t v = 0;
        std::memcpy(&v, anim + kOffStateId, 4);
        return v;
    }
    void set_state(uint32_t v) { std::memcpy(anim + kOffStateId, &v, 4); }
    uint32_t retrigger() const {
        uint32_t v = 0;
        std::memcpy(&v, anim + kOffRetrigger, 4);
        return v;
    }
    uint8_t& root_motion() { return anim[kOffRootMotion]; }
};

struct Fake {
    std::map<KilnEntity, Entity> ents;
    bool world = true, tick = true;
    bool refl_ok = true;
    bool body_row = true;
    bool directory = true;
    bool refuse_wrap = false;
    bool no_slot = false;
    int wrap_state = -1;
    int32_t wrap_stage = -1, wrap_priority = 0;
    KilnWrapStageFn stage_fn = nullptr;
    std::string view_detail;
    int iter_calls = 0;
} g;

}  // namespace

namespace kcr {
bool on_tick() { return g.tick; }
uintptr_t world() { return g.world ? 0x2000 : 0; }
bool entity_exists(KilnEntity e) { return g.ents.count(e) != 0; }
bool type_info(std::string_view qname, TypeInfo* out, std::string* err) {
    if (!g.refl_ok || qname != "keen::ecs::ServerAnimationGraphInput") {
        if (err) *err = "missing type";
        return false;
    }
    out->qname = std::string(qname);
    out->size = 1104;
    out->record = 1;
    return true;
}
bool field_layout(const TypeInfo& t, std::string_view name, uint32_t* offset, uint32_t* size) {
    if (!g.refl_ok || t.qname != "keen::ecs::ServerAnimationGraphInput") return false;
    if (name == "animationStateId") {
        *offset = kOffStateId;
        *size = 4;
        return true;
    }
    if (name == "retriggerCount") {
        *offset = kOffRetrigger;
        *size = 4;
        return true;
    }
    if (name == "animationRootMotionMask") {
        *offset = kOffRootMotion;
        *size = 1;
        return true;
    }
    return false;
}
}  // namespace kcr

namespace {
using namespace kcr;

int32_t KILN_CALL f_program_find(uint32_t kind, KilnStr name) {
    return kind == KILN_WORLD_SERVER && g.directory && sv(name) == "locomotion_animation" ? 77 : -1;
}
int32_t KILN_CALL f_program_list(uint32_t, int32_t index, int32_t list, KilnStr* names, uint32_t cap) {
    static const char* write[] = {"ClientLocomotion", "ServerAnimationGraphInput"};
    if (index != 77 || list != KILN_GAME_LIST_WRITE) return 0;
    for (uint32_t i = 0; i < 2 && i < cap; ++i) names[i] = kstr(write[i]);
    return 2;
}
KilnResult KILN_CALL f_wrap(KilnOwner, uint32_t kind, int32_t index, int32_t st, int32_t prio, KilnWrapStageFn fn_, void*, KilnHandle* out) {
    if (g.refuse_wrap || kind != KILN_WORLD_SERVER || index != 77) return KILN_ERR_UNAVAILABLE;
    g.wrap_state = KILN_WRAP_PENDING;
    g.wrap_stage = st;
    g.wrap_priority = prio;
    g.stage_fn = fn_;
    *out = 9;
    return KILN_OK;
}
KilnResult KILN_CALL f_wrap_info(KilnHandle h, KilnGameWrapInfo* out) {
    if (h != 9 || g.wrap_state < 0) return KILN_ERR_NOT_FOUND;
    out->state = static_cast<uint32_t>(g.wrap_state);
    out->disabled = KILN_WRAP_OK;
    std::snprintf(out->detail, sizeof out->detail, "%s",
                  g.wrap_state == KILN_WRAP_ACTIVE ? g.view_detail.c_str() : "pending");
    return KILN_OK;
}

struct FakeSlice {
    KilnGameSlice s{};
    std::vector<KilnEntity> ids;
    std::vector<uint32_t> strided;  // stride 16 bytes (4 uint32_ts per entity)
};

KilnResult KILN_CALL f_slice_iterate(KilnGameSlice* s, KilnSliceEntityFn each_, void* user) {
    ++g.iter_calls;
    auto* fs = reinterpret_cast<FakeSlice*>(s);
    for (uint32_t row = 0; row < fs->ids.size(); ++row) {
        uint64_t iter[2] = {row, 0};
        if (each_(iter, row, fs->ids[row], user)) break;
    }
    return KILN_OK;
}
void* KILN_CALL f_slice_slot(KilnGameSlice* s, const uint64_t* iter, int32_t list, int32_t i, uint32_t* size, uint8_t* writable) {
    auto* fs = reinterpret_cast<FakeSlice*>(s);
    if (g.no_slot || list != KILN_GAME_LIST_WRITE || i != 1) return nullptr;
    Entity& x = g.ents[fs->ids[iter[0]]];
    *size = sizeof x.anim;
    *writable = 1;
    return x.anim;
}
KilnResult KILN_CALL f_slice_mark(KilnGameSlice*, const uint64_t*, int32_t, int32_t) {
    return KILN_ERR_UNAVAILABLE;  // untracked component (exact engine behaviour for ServerAnimationGraphInput)
}

KilnWorldApi g_world_api{};
KilnCapsApi g_caps_api{};
KilnApi g_core{};
KilnWorldEventFn g_world_fn = nullptr;

KilnResult KILN_CALL c_find(KilnStr name, KilnCapRow* out) {
    if (sv(name) != "villagers.combat.body" || !g.body_row) return KILN_ERR_NOT_FOUND;
    out->state = KILN_CAP_AVAILABLE;
    return KILN_OK;
}
const void* KILN_CALL a_service(KilnStr name, uint32_t) {
    if (sv(name) == KILN_WORLD_SERVICE) return &g_world_api;
    if (sv(name) == KILN_CAPS_SERVICE) return &g_caps_api;
    return nullptr;
}
KilnResult KILN_CALL a_subscribe_world(KilnOwner, KilnWorldEventFn f, void*, KilnHandle* h) {
    g_world_fn = f;
    *h = 1;
    return KILN_OK;
}

void boot() {
    g_world_api.header.size = sizeof g_world_api;
    g_world_api.game_program_find = &f_program_find;
    g_world_api.game_program_list = &f_program_list;
    g_world_api.game_program_wrap = &f_wrap;
    g_world_api.game_wrap_info = &f_wrap_info;
    g_world_api.game_slice_iterate = &f_slice_iterate;
    g_world_api.game_slice_slot = &f_slice_slot;
    g_world_api.game_slice_mark = &f_slice_mark;
    g_caps_api.header.size = sizeof g_caps_api;
    g_caps_api.find = &c_find;
    g_core.size = sizeof g_core;
    g_core.service = &a_service;
    g_core.subscribe_world = &a_subscribe_world;
    g_api = &g_core;
    anim_state_init(&g_core);
}

void fresh(Fake f = Fake{}) {
    g = std::move(f);
    kcr::g_holds.clear();
    kcr::g_layout_tried = false;
    kcr::g_off_state = -1;
    kcr::g_off_retrigger = -1;
    kcr::g_off_root_motion = -1;
    kcr::g_layout_err.clear();
    kcr::g_state = KILN_VILLAGER_BRAINS_OFF;
    kcr::s_state = KILN_VILLAGER_BRAINS_OFF;
    kcr::g_armed = -1;
    kcr::g_wrap = 0;
    kcr::g_list = -1;
    kcr::g_slot = -1;
    kcr::g_logs.clear();
    kcr::s_slices = 0;
    kcr::s_writes = 0;
    kcr::s_retriggers = 0;
    kcr::s_slot_misses = 0;
    kcr::s_held = 0;
    kcr::publish();
}

void run_locomotion_slice(std::vector<KilnEntity> ids, uint32_t loco_state = kIdle) {
    // Simulate locomotion_animation writing its normal locomotion state first, then our After stage runs.
    for (KilnEntity e : ids) g.ents[e].set_state(loco_state);
    FakeSlice fs{};
    fs.ids = ids;
    fs.strided.resize(ids.size() * 4, 0);
    for (size_t i = 0; i < ids.size(); ++i) fs.strided[i * 4] = ids[i];
    fs.s.size = sizeof fs.s;
    fs.s.world_kind = KILN_WORLD_SERVER;
    fs.s.count = static_cast<uint32_t>(ids.size());
    fs.s.entity_ids = fs.strided.empty() ? nullptr : fs.strided.data();
    fs.s.entity_stride = 16;
    fs.s.stage = KILN_WRAP_AFTER;
    if (g.stage_fn) g.stage_fn(&fs.s, nullptr);
}

KilnAnimStateStatus status() {
    KilnAnimStateStatus s{};
    s.size = sizeof s;
    CHECK(anim_state_status_api(&s) == KILN_OK);
    return s;
}

void test_downed_fall_idle_clear_and_retrigger() {
    fresh();
    g.ents[1268].root_motion() = 3;  // interrupted mid-swing attack with root motion active
    anim_state_pre();
    CHECK(g.wrap_stage == KILN_WRAP_AFTER);
    CHECK(status().state == KILN_VILLAGER_BRAINS_PENDING);
    g.wrap_state = KILN_WRAP_ACTIVE;
    anim_state_pre();
    CHECK(status().state == KILN_VILLAGER_BRAINS_ACTIVE);

    // Enter Downed: Fall (Die_FullBody) with RETRIGGER
    CHECK(anim_state_set_api(10, 1268, kDieFullBody, KILN_ANIM_STATE_RETRIGGER) == KILN_OK);
    uint32_t got = 0;
    CHECK(anim_state_get_api(1268, &got) == KILN_OK && got == kDieFullBody);

    // Tick 1: overwrites Idle with Die_FullBody, bumps retriggerCount once, clears root motion mask
    run_locomotion_slice({1268});
    CHECK(g.ents[1268].state() == kDieFullBody);
    CHECK(g.ents[1268].retrigger() == 1);
    CHECK(g.ents[1268].root_motion() == 0);

    // Tick 2: still overwrites Idle with Die_FullBody, does NOT bump retriggerCount again
    run_locomotion_slice({1268});
    CHECK(g.ents[1268].state() == kDieFullBody);
    CHECK(g.ents[1268].retrigger() == 1);

    // Transition to Death_Loop (no RETRIGGER): overwrites state, does NOT bump retriggerCount
    CHECK(anim_state_set_api(10, 1268, kDeathLoop, 0) == KILN_OK);
    run_locomotion_slice({1268});
    CHECK(g.ents[1268].state() == kDeathLoop);
    CHECK(g.ents[1268].retrigger() == 1);

    // Unrelated slice is fast-skipped before calling game_slice_iterate
    g.ents[2000].set_state(kIdle);
    const int before_iter = g.iter_calls;
    run_locomotion_slice({2000});
    CHECK(g.iter_calls == before_iter);
    CHECK(g.ents[2000].state() == kIdle);

    // Exit Downed (clear hold): locomotion_animation's Idle survives untouched
    CHECK(anim_state_set_api(10, 1268, 0, 0) == KILN_OK);
    CHECK(anim_state_get_api(1268, &got) == KILN_OK && got == 0);
    run_locomotion_slice({1268});
    CHECK(g.ents[1268].state() == kIdle);
    CHECK(g.ents[1268].retrigger() == 1);

    // Second downing retriggers Die_FullBody cleanly
    CHECK(anim_state_set_api(10, 1268, kDieFullBody, KILN_ANIM_STATE_RETRIGGER) == KILN_OK);
    run_locomotion_slice({1268});
    CHECK(g.ents[1268].state() == kDieFullBody);
    CHECK(g.ents[1268].retrigger() == 2);
}

void test_multi_owner_and_cleanup() {
    fresh();
    g.ents[50];
    anim_state_pre();
    g.wrap_state = KILN_WRAP_ACTIVE;
    anim_state_pre();

    // Owner 1 holds Die_FullBody (retrigger consumed)
    CHECK(anim_state_set_api(1, 50, kDieFullBody, KILN_ANIM_STATE_RETRIGGER) == KILN_OK);
    run_locomotion_slice({50});
    CHECK(g.ents[50].state() == kDieFullBody && g.ents[50].retrigger() == 1);

    // Owner 2 overrides with Death_Loop (retrigger consumed)
    CHECK(anim_state_set_api(2, 50, kDeathLoop, KILN_ANIM_STATE_RETRIGGER) == KILN_OK);
    run_locomotion_slice({50});
    CHECK(g.ents[50].state() == kDeathLoop && g.ents[50].retrigger() == 2);

    // Owner 2 releases: Owner 1 comes back WITHOUT retriggering Owner 1 again
    anim_state_release_owner(2);
    run_locomotion_slice({50});
    CHECK(g.ents[50].state() == kDieFullBody && g.ents[50].retrigger() == 2);

    // Revoked owner cannot set new hold, but clearing still succeeds
    kiln::retire::mark(300);
    CHECK(anim_state_set_api(300, 50, kDeathLoop, 0) == KILN_ERR_REVOKED);
    CHECK(anim_state_set_api(300, 50, 0, 0) == KILN_OK);

    // Despawn cleanup in anim_state_pre
    g.ents.erase(50);
    anim_state_pre();
    uint32_t got = 1;
    CHECK(anim_state_get_api(50, &got) == KILN_OK && got == 0);
    CHECK(status().held == 0);

    // World stop clears all holds
    g.ents[51];
    CHECK(anim_state_set_api(1, 51, kDieFullBody, 0) == KILN_OK);
    CHECK(status().held == 1);
    const KilnWorldEvent stop{sizeof(KilnWorldEvent), KILN_WORLD_STOPPING, KILN_WORLD_SERVER, 1, 0x2000};
    g_world_fn(&stop, nullptr);
    CHECK(status().held == 0);
    CHECK(anim_state_get_api(51, &got) == KILN_OK && got == 0);
}

void test_errors_and_fail_closed() {
    fresh();
    g.ents[99];

    // Thread / argument / entity validation
    g.tick = false;
    CHECK(anim_state_set_api(1, 99, kDieFullBody, 0) == KILN_ERR_WRONG_THREAD);
    g.tick = true;
    CHECK(anim_state_set_api(0, 99, kDieFullBody, 0) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(anim_state_set_api(1, 0, kDieFullBody, 0) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(anim_state_set_api(1, 9999, kDieFullBody, 0) == KILN_ERR_NOT_FOUND);

    // Missing reflection fails closed
    fresh();
    g.refl_ok = false;
    g.ents[99];
    CHECK(anim_state_set_api(1, 99, kDieFullBody, 0) == KILN_ERR_UNAVAILABLE);

    // No slot view fails closed
    fresh();
    g.ents[99];
    anim_state_pre();
    g.wrap_state = KILN_WRAP_ACTIVE;
    g.view_detail = "no slot view: mismatch";
    anim_state_pre();
    CHECK(status().state == KILN_VILLAGER_BRAINS_FAILED);
    CHECK(anim_state_set_api(1, 99, kDieFullBody, 0) == KILN_ERR_UNAVAILABLE);
}

}  // namespace

int main() {
    boot();
    test_downed_fall_idle_clear_and_retrigger();
    test_multi_owner_and_cleanup();
    test_errors_and_fail_closed();
    std::printf("kiln.creatures anim_state: %d checks, %d failed\n", checks, failures);
    return failures ? 1 : 0;
}
