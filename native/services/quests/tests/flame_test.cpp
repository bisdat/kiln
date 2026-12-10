// SPDX-License-Identifier: MIT
// Exercise the production writer and world reset against synthetic attribute storage, without game data or Wine.
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <iostream>
#include "../flame.cpp"
#include "../../../core/src/gate_functions_schema.g.h"

namespace kiln::knowledge {
// no Kiln services here: kiln.internal.worldstate (the Gate's hub) is not found, as on a Kiln without kiln-time.dll
const KilnApi kNoServices = [] {
    KilnApi a{};
    a.size = sizeof a;
    a.service = [](KilnStr, uint32_t) -> const void* { return nullptr; };
    return a;
}();
const KilnApi* g_api = &kNoServices;
KilnOwner g_owner = 0;
void logf(int, const char*, ...) {}
}

int main() {
    using namespace kiln::knowledge;
    struct Attribute { uint32_t root; uint16_t offset; uint8_t flags, count; uint32_t value, cap; } level{7, 8, 1, 2, 3, 20};
    alignas(8) static uint8_t info[16]{};
    std::memcpy(info, &level.root, 4);
    int recomputed = 0, marked = 0;
    static int* recomputed_p = &recomputed;
    static int* marked_p = &marked;
    static uint8_t* info_p = info;
    static void (*recompute_fn)(void*, void*) = nullptr;
    recompute_fn = [](void* component, void*) {
        ++*recomputed_p;
        auto* a = static_cast<Attribute*>(component);
        if (a->value > a->cap) a->value = a->cap;
    };
    KilnGateFunctionsApi gf_api{};
    gf_api.header = {sizeof gf_api, KILN_GATE_FUNCTIONS_VERSION};
    // Capabilities held by the Gate (or off on the build): the core reports every entry its catalog gates by one
    // UNAVAILABLE (game_functions_core.cpp compute_func_state), so is_resolved() is false.
    static std::vector<std::string> held;
    gf_api.info = [](uint32_t id, KilnGameFuncInfo* out) -> KilnResult {
        if (!out) return KILN_ERR_INVALID_ARGUMENT;
        std::memset(out, 0, sizeof *out);
        out->size = sizeof *out;
        out->stable_id = id;
        out->state = KILN_GF_STATE_RESOLVED;
        out->address = 0x1000;
        for (const auto& f : kiln::gate::functions_schema::kFunctions)
            if (f.stable_id == id && f.capability && *f.capability &&
                std::find(held.begin(), held.end(), f.capability) != held.end())
                out->state = KILN_GF_STATE_UNAVAILABLE, out->address = 0;
        return KILN_OK;
    };
    gf_api.call = [](KilnOwner, uint32_t id, KilnCallFrame* f) -> KilnResult {
        if (id == kiln::gate::functions::items::attrFind::kStableId) {
            auto* out = reinterpret_cast<uint8_t*>(static_cast<uintptr_t>(f->gpr[0]));
            out[0] = 0;
            *reinterpret_cast<void**>(out + 8) = info_p;
            f->rax = reinterpret_cast<uintptr_t>(out);
            return KILN_OK;
        }
        if (id == kiln::gate::functions::players::attrRecompute::kStableId) {
            if (recompute_fn) {
                try {
                    recompute_fn(reinterpret_cast<void*>(static_cast<uintptr_t>(f->gpr[0])),
                                 reinterpret_cast<void*>(static_cast<uintptr_t>(f->gpr[1])));
                } catch (...) {
                    return KILN_ERR_INTERNAL;
                }
            }
            return KILN_OK;
        }
        return KILN_ERR_UNAVAILABLE;
    };
    kiln::gate::functions::bind(&gf_api);
    KilnWorldApi world{};
    world.mark_written = [](KilnProgramCtx*, const uint64_t*) { ++*marked_p; };
    W = &world;
    s_level = 0;
    uint64_t iter[6]{reinterpret_cast<uint64_t>(&level), 0, 0, 0, 0, 0};
    int registry = 0;

    // The layouts come from the running build (flame_layout, 0.2.0-dev.32.15): without kiln.types nothing reads, and
    // until they read no attribute is found, read or written.
    std::string why;
    assert(!flame_layout(g_api, &g_fl, &why) && why.find("kiln.types") != std::string::npos && !g_fl.ok);
    assert(attr_slot(&level, 1, &registry, nullptr) == nullptr && level.value == 3);
    // what every supported build gives (native/services/quests/tests/quest_layout_types_test.py proves it on all 7)
    g_fl = FlameLayout{true, 0, 4, 6, 7, 1, 8, 0xc, 0x10, 0x14};
    assert(attr_slot(&level, 1, &registry, nullptr) == &level.value && max_word(&level.value) == &level.cap);

    // A component without a tracker must stay untouched, and must not claim a persistent write succeeded.
    apply_one(nullptr, iter, &level, &registry, Pending{1, 4}, 1);
    KilnFlameResult r{}; r.size = sizeof r;
    assert(flame_result(1, &r) == KILN_OK && r.status == KILN_ERR_UNAVAILABLE);
    assert(level.value == 3 && marked == 0 && recomputed == 0 && !g_await.active);

    // The real writer marks first, runs the game's formula, and remembers the resulting (clamped) target.
    iter[5] = 1;
    apply_one(nullptr, iter, &level, &registry, Pending{2, 250}, 2);
    assert(level.value == 20 && marked == 1 && recomputed == 1);
    assert(g_await.active && g_await.res.marked && g_await.res.clamped && g_await.target == 20);
    finish_await(true, 1, nullptr);
    r.size = sizeof r;
    assert(flame_result(2, &r) == KILN_OK && r.status == KILN_OK && r.mirrored && r.after == 20);

    // A mirror that was never observed in this world cannot be completed by the next world's equal value.
    apply_one(nullptr, iter, &level, &registry, Pending{3, 4}, 3);
    g_pending.push_back({4, 6});
    g_pending_n = 1;
    KilnWorldEvent ended{sizeof(KilnWorldEvent), KILN_WORLD_STOPPING, KILN_WORLD_SERVER, 1, 0};
    flame_world(&ended, nullptr);
    assert(!g_await.active && !g_awaiting && g_pending.empty() && g_pending_n == 0);
    r.size = sizeof r;
    assert(flame_result(3, &r) == KILN_OK && r.status == KILN_ERR_UNAVAILABLE && !r.mirrored);
    assert(std::strstr(r.reason, "world ended"));
    r.size = sizeof r;
    assert(flame_result(4, &r) == KILN_OK && r.status == KILN_ERR_UNAVAILABLE);

    // A failing game formula is a failure, never a successful result with invented readback.
    const auto old = level;
    recompute_fn = [](void* component, void*) {
        static_cast<Attribute*>(component)->cap = 2;  // partial formula work before its fault
        throw 1;
    };
    apply_one(nullptr, iter, &level, &registry, Pending{5, 250}, 5);
    r.size = sizeof r;
    assert(flame_result(5, &r) == KILN_OK && r.status == KILN_ERR_INTERNAL && !r.mirrored);
    assert(level.value == old.value && level.cap == old.cap);
    assert(std::strstr(r.reason, "restored"));

    // If guarded restoration itself fails, the final result explicitly says state may have changed.
    level.value = 250; level.cap = 2;
    KilnFlameResult failed{}; failed.size = sizeof failed; failed.request = 6; failed.marked = 1;
    fail_apply(Pending{6, 250}, failed, &level.value, old.value, old.cap, "injected fault", [](void*, uint32_t) { return false; });
    r.size = sizeof r;
    assert(flame_result(6, &r) == KILN_OK && r.status == KILN_ERR_INTERNAL);
    assert(level.value == 250 && level.cap == 2 && std::strstr(r.reason, "ROLLBACK FAILED"));
    level = old;

    // One active plus eight queued writes take 9 * (180 + 2) updates without a network mirror. They remain work until each
    // final native result; callers cannot use a shorter independent deadline and claim the later writes were lost.
    recompute_fn = [](void*, void*) {};
    g_ok = true; g_updates = 0; s_nsp = 6; s_reg = 7;
    uint16_t network = 0;
    uint64_t queue_iter[8]{reinterpret_cast<uint64_t>(&level), 0, 0, 0, 0, 1,
                           reinterpret_cast<uint64_t>(&network), reinterpret_cast<uint64_t>(&registry)};
    for (uint64_t id = 10; id < 18; ++id) g_pending.push_back({id, static_cast<uint32_t>(id - 9)});
    g_pending_n = 8;
    flame_each(nullptr, queue_iter, 7, nullptr);  // one active, seven waiting
    g_pending.push_back({18, 9}); g_pending_n = 8;
    static_assert(KILN_FLAME_BATCH_UPDATES == 1638);
    for (uint64_t update = 1; update <= KILN_FLAME_BATCH_UPDATES; ++update) {
        if (update > 1) flame_each(nullptr, queue_iter, 7, nullptr);
        assert(level.value == (update - 1) / (kMirrorSteps + 2) + 1);  // later queued requests really mutate later
        for (uint64_t id = 10; id < 19; ++id) {
            r.size = sizeof r;
            const auto result = flame_result(id, &r);
            const bool done = update >= (id - 9) * (kMirrorSteps + 2);
            assert((result == KILN_OK) == done);
            if (done) assert(r.status == KILN_OK && !r.mirrored);
        }
    }
    assert(g_pending.empty() && !g_await.active);

    // The Gate's worldState.flameLevel (lane G9, review of G9): a Gate write the game's formula limits answers CLAMPED
    // with the formula's words, and flame_set's change by a caller without an owner is noted under kiln.knowledge's own.
    static std::vector<KilnGateResult> completes;
    static std::vector<KilnOwner> notes;
    static KilnWorldStateApi hub{};
    hub.header = {sizeof hub, KILN_WORLDSTATE_INTERNAL_VERSION};
    hub.part_size = sizeof(KilnWorldStatePart);
    hub.complete = [](uint64_t, const KilnGateResult* gr) -> KilnResult { completes.push_back(*gr); return KILN_OK; };
    hub.note = [](KilnOwner o, uint32_t, const KilnContentValue*, const KilnContentValue*, uint32_t, KilnStr) -> KilnResult {
        notes.push_back(o);
        return KILN_OK;
    };
    g_ws = &hub;
    g_ws_field = 7;
    g_owner = 5;
    recompute_fn = [](void* component, void*) {
        auto* a = static_cast<Attribute*>(component);
        if (a->value > a->cap) a->value = a->cap;
    };
    level.value = 3, level.cap = 20;
    Pending gate_write{30, 250, 77, 991, true};
    apply_one(nullptr, iter, &level, &registry, gate_write, 30);
    assert(completes.size() == 1 && completes[0].ticket == 991 && completes[0].outcome == KILN_GATE_CLAMPED);
    std::cout << "flame host: the Gate's CLAMPED reason: " << completes[0].reason << "\n";
    assert(std::strstr(completes[0].reason, "gate:range") && std::strstr(completes[0].reason, "limited 250 to 20"));
    assert(notes.empty());  // the Gate journals its own write
    finish_await(true, 1, nullptr);
    apply_one(nullptr, iter, &level, &registry, Pending{31, 4}, 31);  // flame_set by a caller without an owner
    assert(notes.size() == 1 && notes[0] == 5);
    finish_await(true, 1, nullptr);
    g_ws = nullptr;

    // A2 C1: the flame's recompute is gated by players' own feature (players.progression with players/AttrRecompute), as
    // on the base: items.gear held, or off on a build, leaves the game's attribute functions resolved (the flame then
    // stops at the layout, which needs kiln.types).
    static const KilnApi ready_api = [] {
        KilnApi a{};
        a.size = sizeof a;
        a.service = [](KilnStr, uint32_t) -> const void* { return nullptr; };
        a.feature = [](KilnStr n) {
            const std::string_view s(n.ptr, n.len);
            return s == "players.progression" || s == "quests.flame";
        };
        a.constant = [](KilnStr, int64_t* out) -> KilnResult { *out = 7; return KILN_OK; };
        return a;
    }();
    const KilnApi* const saved_api = g_api;
    g_api = &ready_api;
    held = {"items.gear"};
    flame_ready();
    std::cout << "flame host: items.gear held: " << g_reason << "\n";
    assert(g_reason.find("attribute functions") == std::string::npos && g_reason.find("layout") != std::string::npos);
    held.clear();
    g_api = saved_api;
    std::cout << "flame host: PASS tracker refusal, marked/clamped write, mirror, world cancellation, verified rollback, explicit rollback failure, serialized queue bound, own capability gate\n";
}
