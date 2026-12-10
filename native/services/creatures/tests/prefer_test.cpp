// SPDX-License-Identifier: MIT
// kiln.creatures' PreferTarget (rules.cpp: target_prefer_api, rules_pre_work, rules_release_owner) over a fake of kiln.world's
// frame ai.target binder (kiln.internal.world.aitarget): the API, timer and expiry stay kiln.creatures'; every byte is the
// binder's, under the stored calling owner; every way a preference ends releases its claim and never asks for "target
// none"; a new server world ends them without a call. No game, no Wine.
#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>
#include "services/game_functions_core.h"
#include "../../world/kiln_world_aitarget_internal.h"  // the binder's table this test fakes
#include "../rules.cpp"

namespace {
int failed = 0, passed = 0;
void check(bool ok, const char* what) {
    std::printf("%s %s\n", ok ? "PASS" : "FAIL", what);
    ok ? ++passed : ++failed;
}
bool exists[8] = {false, true, true, true, true, true, true, true};
int raw_writes = 0;
uintptr_t the_world = 0x1000;
struct Call {
    char op;  // 'p' prefer, 'r' release
    KilnOwner owner;
    KilnEntity e, target;
    std::string source;
};
std::vector<Call> calls;
KilnResult ready_rc = KILN_OK, prefer_rc = KILN_OK;
KilnWorldAiTargetInternalApi target_table{};
std::unique_ptr<kiln::gate::GameFunctionsCore> g_gf;
KilnWorldEventFn world_event = nullptr;
std::vector<std::string> logs;
}  // namespace

namespace kcr {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 1;
uint64_t g_step = 1;
Layout L;
Fns fn;
Features F;
ArsenalLayout AL;
void logf(int, const char* fmt, ...) {
    char text[1024];
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(text, sizeof text, fmt, args);
    va_end(args);
    logs.emplace_back(text);
}
bool on_tick() { return true; }
uintptr_t world() { return the_world; }
bool entity_exists(KilnEntity e) { return e < 8 && exists[e]; }
uint8_t component_bytes[64];
void* component(KilnEntity e, uint32_t, uint32_t* n) {
    if (n) *n = sizeof component_bytes;
    return entity_exists(e) ? component_bytes : nullptr;
}
bool seh_read(const void*, void*, size_t) { return false; }
bool seh_write(void*, const void*, size_t) { return ++raw_writes, false; }
bool seh_current_entity(void*, uint32_t* out) { return *out = 0, false; }
RuleUses arsenal_uses() { return {}; }
bool brains_switch_for(KilnEntity) { return true; }
void arsenal_release_owner(KilnOwner) {}
}  // namespace kcr

namespace {
using namespace kcr;
size_t count(char op) {
    size_t n = 0;
    for (const auto& c : calls) n += c.op == op;
    return n;
}
void reset() {
    g_prefer.clear();
    calls.clear();
    raw_writes = 0;
    ready_rc = prefer_rc = KILN_OK;
    g_test_tick_ms = 1000;
}

void test_prefer_through_the_binder() {
    reset();
    check(target_prefer_api(501, 2, 3, 5.f) == KILN_OK && calls.size() == 1 && calls[0].op == 'p' && calls[0].owner == 501 &&
              calls[0].e == 2 && calls[0].target == 3 && calls[0].source == "CreatureRef.PreferTarget",
          "test_prefer_through_the_binder: the claim goes to the binder under the calling owner");
    rules_pre_work();
    check(calls.size() == 2 && calls[1].op == 'p' && calls[1].owner == 501 && calls[1].target == 3,
          "test_prefer_through_the_binder: every Pre reasserts it with the stored owner, not kiln.creatures'");
    check(raw_writes == 0, "test_prefer_through_the_binder: no byte of it is written here");
    ready_rc = KILN_ERR_UNAVAILABLE;
    calls.clear();
    check(target_prefer_api(502, 4, 3, 5.f) == KILN_ERR_UNAVAILABLE && calls.empty() && !g_prefer.count(4),
          "test_prefer_through_the_binder: without the binder it is unavailable, no raw fallback");
    check(!logs.empty() && logs.back().find("PreferTarget") != std::string::npos &&
              logs.back().find("test: both target components must be READY") != std::string::npos,
          "test_prefer_through_the_binder: an unavailable binder reports its actual reason, not only a result code");
    ready_rc = KILN_OK;
    prefer_rc = KILN_ERR_NOT_FOUND;
    check(target_prefer_api(502, 4, 3, 5.f) == KILN_ERR_NOT_FOUND && !g_prefer.count(4),
          "test_prefer_through_the_binder: a claim the binder refuses is not kept");
    prefer_rc = KILN_OK;
    exists[6] = false;
    check(target_prefer_api(502, 4, 6, 5.f) == KILN_ERR_NOT_FOUND && target_prefer_api(502, 6, 3, 5.f) == KILN_ERR_NOT_FOUND,
          "test_prefer_through_the_binder: a missing creature or target is NOT_FOUND as before");
    exists[6] = true;
}

void test_prefer_queue_refusal_ends_untracked_claim() {
    reset();
    // The backend installs the claim before Binder::internal tries its queue. A full queue rejects the work, not
    // that metadata: kiln.creatures must release the attempted owner because it will not retain an expiry for it.
    prefer_rc = KILN_ERR_BUFFER_TOO_SMALL;
    check(target_prefer_api(501, 2, 3, 5.f) == KILN_ERR_BUFFER_TOO_SMALL && !g_prefer.count(2) &&
              calls.size() == 2 && calls[0].op == 'p' && calls[1].op == 'r' && calls[1].owner == 501,
          "test_prefer_queue_refusal_ends_untracked_claim: a rejected new preference leaves no untracked binder claim");
    prefer_rc = KILN_OK;
    target_prefer_api(501, 2, 3, 5.f);
    calls.clear();
    prefer_rc = KILN_ERR_BUFFER_TOO_SMALL;
    check(target_prefer_api(502, 2, 5, 5.f) == KILN_ERR_BUFFER_TOO_SMALL && g_prefer.at(2).owner == 501 &&
              g_prefer.at(2).target == 3 && calls.size() == 2 && calls[1].op == 'r' && calls[1].owner == 502,
          "test_prefer_queue_refusal_ends_untracked_claim: a failed replacement ends only the attempted owner's claim");
}

void test_prefer_expiry() {
    reset();
    target_prefer_api(501, 2, 3, 2.f);
    g_test_tick_ms = 2999;
    rules_pre_work();
    check(count('r') == 0 && count('p') == 2, "test_prefer_expiry: held until it expires");
    g_test_tick_ms = 3000;
    calls.clear();
    rules_pre_work();
    check(calls.size() == 1 && calls[0].op == 'r' && calls[0].owner == 501 && calls[0].e == 2 && g_prefer.empty(),
          "test_prefer_expiry: expiry releases the owner's claim (never a target none)");
    rules_pre_work();
    check(calls.size() == 1, "test_prefer_expiry: nothing after it ended");
    // a dead target or creature ends it the same way, under its owner
    reset();
    target_prefer_api(501, 2, 3, 60.f);
    target_prefer_api(502, 4, 5, 60.f);
    exists[3] = false;
    exists[4] = false;
    calls.clear();
    rules_pre_work();
    check(count('r') == 2 && count('p') == 0 && g_prefer.empty(),
          "test_prefer_expiry: a gone target or creature releases its claim");
    exists[3] = exists[4] = true;
}

void test_prefer_explicit_release() {
    reset();
    target_prefer_api(501, 2, 3, 60.f);
    calls.clear();
    check(target_prefer_api(502, 2, 0, 0.f) == KILN_OK && calls.empty() && g_prefer.count(2),
          "test_prefer_explicit_release: another owner's release is not this one's");
    check(target_prefer_api(501, 2, 0, 0.f) == KILN_OK && calls.size() == 1 && calls[0].op == 'r' && calls[0].owner == 501 &&
              !g_prefer.count(2),
          "test_prefer_explicit_release: ReleaseTarget releases the claim, never a target none");
    check(raw_writes == 0, "test_prefer_explicit_release: no byte written here");
    // the binder cannot write now: a release still ends the claim (it is metadata first), a new preference is refused
    target_prefer_api(501, 2, 3, 60.f);
    ready_rc = KILN_ERR_UNAVAILABLE;
    calls.clear();
    check(target_prefer_api(501, 2, 0, 0.f) == KILN_OK && !g_prefer.count(2) && calls.size() == 1 && calls[0].op == 'r',
          "test_prefer_explicit_release: a release while the binder cannot write still releases the claim");
    ready_rc = KILN_OK;
    // another mod's PreferTarget replaces it: the new claim first, then the replaced owner's release
    reset();
    target_prefer_api(501, 2, 3, 60.f);
    calls.clear();
    target_prefer_api(502, 2, 5, 60.f);
    check(calls.size() == 2 && calls[0].op == 'p' && calls[0].owner == 502 && calls[1].op == 'r' && calls[1].owner == 501,
          "test_prefer_explicit_release: a replaced preference's claim is released after the new one is in");
}

void test_prefer_owner_release() {
    reset();
    target_prefer_api(501, 2, 3, 60.f);
    target_prefer_api(502, 4, 5, 60.f);
    calls.clear();
    rules_release_owner(501);
    check(calls.size() == 1 && calls[0].op == 'r' && calls[0].owner == 501 && calls[0].e == 2 && g_prefer.size() == 1,
          "test_prefer_owner_release: the owner's removal releases its claims only");
    exists[2] = false;
    target_prefer_api(501, 2, 3, 60.f);  // NOT_FOUND now: nothing kept
    exists[2] = true;
    target_prefer_api(501, 2, 3, 60.f);
    exists[2] = false;
    calls.clear();
    rules_release_owner(501);
    check(calls.size() == 1 && calls[0].op == 'r',
          "test_prefer_owner_release: a creature gone by then still has its claim released (the binder drops the work)");
    exists[2] = true;
}

void test_prefer_world_change() {
    reset();
    target_prefer_api(501, 2, 3, 60.f);
    calls.clear();
    KilnWorldEvent stopping{};
    stopping.kind = KILN_WORLD_SERVER;
    stopping.event = KILN_WORLD_STOPPING;
    check(world_event != nullptr, "test_prefer_world_change: kiln.creatures hears a server world stop");
    if (world_event) world_event(&stopping, nullptr);
    rules_pre_work();
    check(g_prefer.empty() && calls.empty(),
          "test_prefer_world_change: a stopped world's preferences end without a call into the next");
    target_prefer_api(501, 2, 3, 60.f);
    calls.clear();
    the_world = 0x2000;  // a new server world without the lifecycle event
    rules_pre_work();
    check(g_prefer.empty() && calls.empty(), "test_prefer_world_change: so do they when the world pointer changes");
    the_world = 0x1000;
}
}  // namespace

int main() {
    KilnApi api{};
    api.size = sizeof api;
    api.feature = [](KilnStr) { return true; };
    kiln::gate::GameFunctionsEnv env{};
    env.side = KILN_SIDE_SERVER;
    env.resolve_symbol = [](void*, std::string_view, uintptr_t* out) -> bool {
        *out = 0x2000;
        return true;
    };
    env.install_entry_hook = [](void*, uint32_t, uintptr_t, uint32_t, uint32_t, bool, KilnTypedFn, void*,
                                KilnHandle* out) -> KilnResult {
        *out = 1;
        return KILN_OK;
    };
    g_gf = std::make_unique<kiln::gate::GameFunctionsCore>(env);
    kiln::gate::functions::bind(g_gf->table());
    target_table.header = {sizeof target_table, KILN_WORLD_AITARGET_INTERNAL_VERSION};
    target_table.ready = [](char* why, size_t cap) {
        if (why && cap) std::snprintf(why, cap, "%s", ready_rc == KILN_OK ? "" : "test: both target components must be READY");
        return ready_rc;
    };
    target_table.prefer = [](KilnOwner o, KilnEntity e, KilnEntity t, KilnStr s) -> KilnResult {
        calls.push_back({'p', o, e, t, std::string(s.ptr, s.len)});
        return prefer_rc;
    };
    target_table.prefer_release = [](KilnOwner o, KilnEntity e, KilnStr s) -> KilnResult {
        calls.push_back({'r', o, e, 0, std::string(s.ptr, s.len)});
        return KILN_OK;
    };
    api.service = [](KilnStr name, uint32_t) -> const void* {
        const std::string n(name.ptr, name.len);
        if (n == KILN_WORLD_AITARGET_INTERNAL_SERVICE) return &target_table;
        if (n == KILN_GATE_FUNCTIONS_SERVICE && g_gf) return g_gf->table();
        return nullptr;
    };
    api.subscribe_world = [](KilnOwner, KilnWorldEventFn fn, void*, KilnHandle*) -> KilnResult {
        world_event = fn;
        return KILN_OK;
    };
    kcr::g_api = &api;
    kcr::L.world_storage = 0x20;
    kcr::rules_lifetime_init();
    test_prefer_through_the_binder();
    test_prefer_queue_refusal_ends_untracked_claim();
    test_prefer_expiry();
    test_prefer_explicit_release();
    test_prefer_owner_release();
    test_prefer_world_change();
    kcr::rules_lifetime_unload(nullptr);
    kiln::gate::functions::bind(nullptr);
    g_gf.reset();
    std::printf("creatures prefer: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
