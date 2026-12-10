// SPDX-License-Identifier: MIT
// Production overlay hook lifecycle on the host, with a fake kiln.hooks table. No game or Wine; C++ exceptions model
// the guarded calls, not Windows SEH. The unused PE loader needs these declarations but never reads an image here.
#include <cstdint>
struct IMAGE_DOS_HEADER { uint16_t e_magic; int32_t e_lfanew; };
struct IMAGE_DATA_DIRECTORY { uint32_t VirtualAddress, Size; };
struct IMAGE_NT_HEADERS64 {
    uint32_t Signature;
    struct { uint16_t Magic; uint32_t NumberOfRvaAndSizes, SizeOfImage; IMAGE_DATA_DIRECTORY DataDirectory[16]; } OptionalHeader;
};
constexpr uint16_t IMAGE_DOS_SIGNATURE = 0x5a4d, IMAGE_NT_OPTIONAL_HDR64_MAGIC = 0x20b;
constexpr uint32_t IMAGE_NT_SIGNATURE = 0x4550, IMAGE_DIRECTORY_ENTRY_EXCEPTION = 3;
inline void* GetModuleHandleW(const wchar_t*) { return nullptr; }
inline unsigned long GetExceptionCode() { return 0; }
#define EXCEPTION_EXECUTE_HANDLER 1
#include "gf_test_shim.h"
#include "../basestock.cpp"

namespace kitems {
void items_log(int32_t, const char*, ...) {}
uintptr_t items_server_world() { return 0; }
namespace {
int passed = 0, failed = 0, rebuilt = 0;
#define CHECK(x) ((x) ? ++passed : (++failed, std::printf("FAIL line %d: %s\n", __LINE__, #x)))
KilnApi fake_api{};
KilnHooksApi fake_hooks{};
bool refuse_rebuild = false;
gf::ScopedFake g_rebuild_fake;
KilnResult KILN_CALL state(uintptr_t, size_t, uint32_t* out, uint64_t* generation) {
    *out = KILN_CODE_ORIGINAL;
    *generation = 1;
    return KILN_OK;
}
const void* KILN_CALL service(KilnStr name, uint32_t) {
    const std::string_view sv(name.ptr, name.len);
    if (sv == KILN_HOOKS_SERVICE) return &fake_hooks;
    if (sv == KILN_GATE_FUNCTIONS_SERVICE) return gf_test_shim::api();
    return nullptr;
}
void reset() {
    g_rebuild_sub = 0;
    g_deposit_sub = 0;
    g_rebuild_fake.reset();
    gf_test_shim::reset();
    gf_test_shim::set_addr(gf::stations::rebuildBaseStock::kStableId, 0x1000);
    gf_test_shim::set_addr(gf::stations::addToBaseStock::kStableId, 0x2000);
    gf_test_shim::set_tap_addr(gf::items::areaDeposit::kStableId, gf::items::areaDeposit::tap_areaDepositStockRet::kTapIndex, 0x4000);
    g_rebuild_fake = gf::stations::rebuildBaseStock::set_fake([](void*, void*) -> gf::CallResult<void> {
        ++rebuilt;
        return {KILN_OK};
    });
    gf_test_shim::state().on_subscribe = [](uint32_t func_id, uint32_t, const char*) -> KilnResult {
        if (refuse_rebuild && func_id == gf::stations::rebuildBaseStock::kStableId) return KILN_ERR_UNAVAILABLE;
        return KILN_OK;
    };
    rebuilt = 0;
    refuse_rebuild = false;
    g_worlds[0] = World{};
    g_worlds[1] = World{};
    g_values.clear();
    g_remote.clear();
    g_feat = g_guard_feat = true;
    g_off.store(false);
    g_guard_off.store(false);
    g_guard_said.store(false);
    g_hooks_on.store(false);
    g_guard_on.store(false);
    g_armed.store(false);
    g_marks_any.store(false);
    g_status.store(KILN_BASESTOCK_READY);
    L.rebuild = 0x1000; L.add = 0x2000; L.stock_fn = 0x3000; L.deposit_ret = 0x4000;
    L.rebuild_size = L.add_size = L.stock_size = 0x200;
    L.view = 0x60; L.view_count = 0x68;
    L.deposit = CallRange{0x4000 - 0x60, 0x9d};  // [stations/AreaDepositStockCall, AreaDepositStockEnd): sigdb since pr-s5-hooks
}
void tracked_world(int kind, uintptr_t storage) {
    auto& w = g_worlds[kind];
    w.world = w.storage = storage;
    w.nmarks = 1;
    w.marks[0] = Mark{storage + 0x100, 1, 2};
    marks_changed();
}
void stand_down_retires_after_both_rebuilds() {
    reset();
    CHECK(install() && g_rebuild_sub && g_deposit_sub);
    tracked_world(0, 0x5000);
    tracked_world(1, 0x6000);
    stand_down("test foreign code", "test stand-down");
    CHECK(g_status.load() == KILN_BASESTOCK_STOOD_DOWN && g_rebuild_sub && g_deposit_sub);
    gf::stations::rebuildBaseStock::invoke_for_test(nullptr, reinterpret_cast<void*>(0x5000));
    CHECK(rebuilt == 1 && g_worlds[0].nmarks == 0 && g_worlds[1].nmarks == 1);
    CHECK(g_deposit_sub && gf_test_shim::state().unsubscribed.empty());  // the other world still has unsafe entries
    gf::stations::rebuildBaseStock::invoke_for_test(nullptr, reinterpret_cast<void*>(0x6000));
    CHECK(rebuilt == 2 && !g_marks_any.load());
    CHECK(!g_rebuild_sub && !g_deposit_sub && !g_hooks_on.load() && !g_guard_on.load());
    CHECK(gf_test_shim::state().unsubscribed.size() == 2);
}
void stopped_world_retires_without_another_frame() {
    reset();
    CHECK(install());
    tracked_world(0, 0x5000);
    stand_down("test fault", "test fault");
    world_closed(0);
    CHECK(!g_marks_any.load() && !g_rebuild_sub && !g_deposit_sub);
}
void guard_only_failure_retires_only_the_guard() {
    reset();
    CHECK(install());
    const KilnHandle dep_h = g_deposit_sub;
    tracked_world(0, 0x5000);
    guard_off("test guard failure");
    CHECK(g_rebuild_sub && g_deposit_sub);  // the current frame still needs its cut
    gf::stations::rebuildBaseStock::invoke_for_test(nullptr, reinterpret_cast<void*>(0x5000));
    CHECK(g_rebuild_sub && !g_deposit_sub && g_hooks_on.load() && !g_guard_on.load());
    CHECK(g_status.load() == KILN_BASESTOCK_REMOVALS_ONLY && gf_test_shim::state().unsubscribed == std::vector<KilnHandle>{dep_h});
}
void stand_down_without_tails_retires_at_pre() {
    reset();
    CHECK(install());
    stand_down("test fault before appending", "test fault");
    world_pre(0, 0);
    CHECK(!g_rebuild_sub && !g_deposit_sub);
}
void refused_rebuild_leaves_no_guard() {
    reset();
    refuse_rebuild = true;
    CHECK(!install());
    CHECK(!g_rebuild_sub && !g_deposit_sub && !g_hooks_on.load() && !g_guard_on.load());
    CHECK(g_status.load() == KILN_BASESTOCK_STOOD_DOWN && gf_test_shim::state().unsubscribed.size() == 1);
    // the one handle taken back is the deposit guard's (the only tap subscribed; the rebuild's was refused)
    CHECK(gf_test_shim::state().tap_sub_attempts == 1 && gf_test_shim::state().entry_sub_attempts == 1 &&
          gf_test_shim::tap_sub_count(gf::items::areaDeposit::kStableId, gf::items::areaDeposit::tap_areaDepositStockRet::kTapIndex) == 0 &&
          gf_test_shim::entry_sub_count(gf::stations::rebuildBaseStock::kStableId) == 0);
}
void both_bounded_remote_lists_are_kept_whole() {
    reset();
    std::vector<basestock::Guid> add(kMaxListGuids), remove(kMaxListGuids);
    for (uint32_t i = 0; i < kMaxListGuids; ++i) {
        const uint32_t a = i + 1, r = i + 1 + kMaxListGuids;
        std::memcpy(add[i].b, &a, sizeof a);
        std::memcpy(remove[i].b, &r, sizeof r);
    }
    CHECK(basestock_set_remote(reinterpret_cast<const uint8_t*>(add.data()), kMaxListGuids,
                               reinterpret_cast<const uint8_t*>(remove.data()), kMaxListGuids) == KILN_OK);
    CHECK(g_remote.size() == 2 * kMaxListGuids);
    CHECK(g_remote.list() == remote_values(add, remove, nullptr));
    CHECK(basestock_set_remote(nullptr, 1, nullptr, 0) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(basestock_set_remote(nullptr, kMaxListGuids + 1, nullptr, 0) == KILN_ERR_INVALID_ARGUMENT);
    CHECK(basestock_set_remote(nullptr, 0, nullptr, 0) == KILN_OK && g_remote.size() == 0);
}
void guard_keeps_the_right_prefix() {
    reset();
    tracked_world(0, 0x5000);
    tracked_world(1, 0x6000);
    uint8_t frame[0x80] = {};
    wr<uint64_t>(frame, L.view, 0x6100);
    wr<uint64_t>(frame, L.view_count, 2);
    KilnRegisters r{};
    r.rbp = reinterpret_cast<uintptr_t>(frame);
    on_deposit(gf::items::areaDeposit::tap_areaDepositStockRet::Event::from_regs_(&r, 0));
    CHECK(rd<uint64_t>(frame, L.view_count) == 1);
    CHECK(rd<uint64_t>(frame, L.view) == 0x6100);
}
}  // namespace
}  // namespace kitems
int main() {
    using namespace kitems;
    fake_hooks.header = {sizeof fake_hooks, 2};
    fake_hooks.code_state = &state;
    fake_api.size = sizeof fake_api;
    fake_api.service = &service;
    g_api = &fake_api;
    gf_test_shim::bind();
    both_bounded_remote_lists_are_kept_whole();
    guard_keeps_the_right_prefix();
    stand_down_retires_after_both_rebuilds();
    stopped_world_retires_without_another_frame();
    guard_only_failure_retires_only_the_guard();
    stand_down_without_tails_retires_at_pre();
    refused_rebuild_leaves_no_guard();
    g_rebuild_sub = 0;
    g_deposit_sub = 0;
    g_rebuild_fake.reset();
    gf_test_shim::reset();
    std::printf("basestock-runtime-test: %d passed, %d failed\n", passed, failed);
    return failed ? 1 : 0;
}
