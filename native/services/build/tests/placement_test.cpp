// SPDX-License-Identifier: MIT
// zone_query (build.placement, 0.2.0-dev.32.17) without a game: the game's two functions are recorded stand-ins, so the
// test checks what kiln.build passes them (BuildZoneSystem, the cursor's box layout and kinds, 32.32 corners) and how
// their answers become KILN_BUILD_ZONE_* through the build's captured bits.
#include "../internal.h"
#include "game_functions/build.g.h"
#include "services/game_functions_core.h"
#include <cstdio>
#include <limits>
namespace kb {
const KilnApi* g_api = nullptr;
KilnOwner g_owner = 1;
Features F;
Layout L;
Fns fn;
bool g_tick = true;
uintptr_t g_server = 123;
uintptr_t server_world() { return g_server; }
bool tick_thread() { return g_tick; }
void set_detail(const char*, ...) {}
int64_t m_to_fixed(double m) { return static_cast<int64_t>(std::llround(m * 4294967296.0)); }
struct NoBuildCall {
    uintptr_t bzs = 0;
    float box[8] = {};
    uint8_t kinds = 0;
    bool aligned = false;
    int calls = 0;
};
NoBuildCall nb;
uint8_t nb_answer = 0;
bool nb_fault = false;
int64_t pa_pos[2][3] = {};
int pa_calls = 0;
bool pa_answer[2] = {true, true};
bool pa_fault = false;
}  // namespace kb
namespace {
uintptr_t g_bzs = 456;
uintptr_t KILN_CALL singleton(uintptr_t, KilnStr) { return g_bzs; }
const KilnVec3 nlo{10, 20, 30}, nhi{14.5, 26, 33.25}, blo{11, 20, 31}, bhi{13, 25, 32.5};
KilnBuildZoneQuery query(KilnVec3 a = nlo, KilnVec3 b = nhi, KilnVec3 c = blo, KilnVec3 d = bhi) {
    kb::nb = kb::NoBuildCall{};
    kb::nb_answer = 0;
    kb::nb_fault = kb::pa_fault = false;
    kb::pa_calls = 0;
    kb::pa_answer[0] = kb::pa_answer[1] = true;
    KilnBuildZoneQuery q{};
    q.size = sizeof q;
    q.result = 0xdead;
    q.no_build_min = a, q.no_build_max = b, q.bounds_min = c, q.bounds_max = d;
    return q;
}
}  // namespace
int main() {
    int total = 0, failed = 0;
    auto check = [&](bool ok, const char* name) {
        ++total;
        if (!ok) ++failed, std::printf("FAIL %s\n", name);
    };
    KilnApi api{};
    api.singleton = &singleton;
    kb::g_api = &api;
    namespace gf = kiln::gate::functions;
    kiln::gate::GameFunctionsEnv env{};
    env.side = KILN_SIDE_SERVER;
    env.resolve_symbol = [](void*, std::string_view, uintptr_t* out) -> bool {
        *out = 0x1000;
        return true;
    };
    kiln::gate::GameFunctionsCore gf_core(env);
    gf::bind(gf_core.table());
    auto fake_nb = gf::build::noBuildZoneQuery::set_fake(
        gf_core.table(), [](void* out, void* bzs, const void* box_ptr, uint8_t kinds, uint32_t exclude) -> gf::CallResult<void*> {
            const auto* box8 = static_cast<const float*>(box_ptr);
            ++kb::nb.calls;
            kb::nb.bzs = reinterpret_cast<uintptr_t>(bzs);
            for (int i = 0; i < 8; ++i) kb::nb.box[i] = box8[i];
            kb::nb.kinds = kinds;
            kb::nb.aligned = (reinterpret_cast<uintptr_t>(box8) & 15) == 0 && exclude == 0;
            if (kb::nb_fault) return {KILN_GF_ERR_FAULTED, nullptr};
            *static_cast<uint8_t*>(out) = kb::nb_answer;
            return {KILN_OK, out};
        });
    auto fake_pa = gf::build::playableAreaContains::set_fake(
        gf_core.table(), [](void*, const void* pos_ptr) -> gf::CallResult<bool> {
            if (kb::pa_fault) return {KILN_GF_ERR_FAULTED, false};
            const auto* pos3 = static_cast<const int64_t*>(pos_ptr);
            const int i = kb::pa_calls < 2 ? kb::pa_calls : 1;
            for (int a = 0; a < 3; ++a) kb::pa_pos[i][a] = pos3[a];
            const bool inside = kb::pa_answer[i];
            ++kb::pa_calls;
            return {KILN_OK, inside};
        });
    auto q = query();
    check(kb::zone_query(&q) == KILN_ERR_UNAVAILABLE && q.result == 0 && kb::nb.calls == 0,
          "build.placement off on this build: UNAVAILABLE, the game is not called");
    // the build's captures, with the answer bits moved off today's (2 strict, 1 lenient): they come from sigdb
    kb::F.placement = true;
    kb::L.nobuild_strict = 1, kb::L.nobuild_lenient = 4, kb::L.no_build_kinds = 0x7d;
    q = query();
    check(kb::zone_query(&q) == KILN_OK && q.result == 0, "every check passes: OK and result 0");
    check(kb::nb.calls == 1 && kb::nb.bzs == 456 && kb::nb.kinds == 0x7d && kb::nb.aligned,
          "the no-build query gets the BuildZoneSystem, the cursor's kinds and a 16-byte aligned box");
    check(kb::nb.box[0] == 10.0f && kb::nb.box[1] == 20.0f && kb::nb.box[2] == 30.0f && kb::nb.box[3] == 0.0f &&
              kb::nb.box[4] == 14.5f && kb::nb.box[5] == 26.0f && kb::nb.box[6] == 33.25f && kb::nb.box[7] == 0.0f,
          "the box is {min xyz, pad, max xyz, pad} in metres");
    check(kb::pa_calls == 2 && kb::pa_pos[0][0] == (11LL << 32) && kb::pa_pos[0][1] == (20LL << 32) &&
              kb::pa_pos[0][2] == (31LL << 32) && kb::pa_pos[1][0] == (13LL << 32) && kb::pa_pos[1][1] == (25LL << 32) &&
              kb::pa_pos[1][2] == (65LL << 31),
          "the playable-area test gets both corners in 32.32 fixed point");
    q = query();
    kb::nb_answer = 1;
    check(kb::zone_query(&q) == KILN_OK && q.result == KILN_BUILD_ZONE_STRICT, "the build's strict bit maps to STRICT");
    q = query();
    kb::nb_answer = 4;
    check(kb::zone_query(&q) == KILN_OK && q.result == KILN_BUILD_ZONE_LENIENT, "the build's lenient bit maps to LENIENT");
    q = query();
    kb::nb_answer = 2;
    check(kb::zone_query(&q) == KILN_OK && q.result == 0, "a bit the build does not name is no refusal");
    q = query();
    kb::pa_answer[0] = false;
    check(kb::zone_query(&q) == KILN_OK && q.result == KILN_BUILD_ZONE_OUTSIDE && kb::pa_calls == 1,
          "first corner outside: OUTSIDE, and the second is not asked (as the cursor does)");
    q = query();
    kb::pa_answer[1] = false;
    kb::nb_answer = 5;
    check(kb::zone_query(&q) == KILN_OK &&
              q.result == (KILN_BUILD_ZONE_OUTSIDE | KILN_BUILD_ZONE_LENIENT | KILN_BUILD_ZONE_STRICT),
          "second corner outside plus both zone lists: all three bits");
    q = query();
    kb::nb_fault = true;
    check(kb::zone_query(&q) == KILN_ERR_INTERNAL && q.result == 0, "a fault in the no-build query: INTERNAL, result 0");
    q = query();
    kb::pa_fault = true;
    check(kb::zone_query(&q) == KILN_ERR_INTERNAL && q.result == 0, "a fault in the playable-area test: INTERNAL, result 0");
    const double nan = std::numeric_limits<double>::quiet_NaN(), inf = std::numeric_limits<double>::infinity();
    q = query(KilnVec3{nan, 0, 0});
    check(kb::zone_query(&q) == KILN_ERR_INVALID_ARGUMENT && kb::nb.calls == 0, "a NaN coordinate: INVALID_ARGUMENT");
    q = query(nlo, nhi, blo, KilnVec3{inf, 25, 32});
    check(kb::zone_query(&q) == KILN_ERR_INVALID_ARGUMENT && kb::nb.calls == 0, "an infinite coordinate: INVALID_ARGUMENT");
    q = query(nhi, nlo);
    check(kb::zone_query(&q) == KILN_ERR_INVALID_ARGUMENT, "an inverted no-build box: INVALID_ARGUMENT");
    q = query(nlo, nhi, bhi, blo);
    check(kb::zone_query(&q) == KILN_ERR_INVALID_ARGUMENT, "inverted bounds: INVALID_ARGUMENT");
    q = query();
    q.size = sizeof q - 8;
    check(kb::zone_query(&q) == KILN_ERR_INVALID_ARGUMENT && kb::nb.calls == 0, "a short record: INVALID_ARGUMENT");
    check(kb::zone_query(nullptr) == KILN_ERR_INVALID_ARGUMENT, "no record: INVALID_ARGUMENT");
    q = query();
    kb::g_tick = false;
    check(kb::zone_query(&q) == KILN_ERR_WRONG_THREAD && kb::nb.calls == 0, "off the tick thread: WRONG_THREAD");
    kb::g_tick = true;
    q = query();
    kb::g_server = 0;
    check(kb::zone_query(&q) == KILN_ERR_UNAVAILABLE && kb::nb.calls == 0, "no server world: UNAVAILABLE");
    kb::g_server = 123;
    q = query();
    g_bzs = 0;
    check(kb::zone_query(&q) == KILN_ERR_UNAVAILABLE && kb::nb.calls == 0, "no BuildZoneSystem: UNAVAILABLE");
    fake_nb.reset();
    fake_pa.reset();
    gf::bind(nullptr);
    std::printf("placement zones: %d passed, %d failed\n", total - failed, failed);
    return failed ? 1 : 0;
}
