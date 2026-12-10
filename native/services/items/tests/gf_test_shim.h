// SPDX-License-Identifier: MIT
// Lightweight in-memory KilnGateFunctionsApi test runtime for kiln.items host and Win64 tests.
// Supports info/tap_info, typed fakes (set_fake/clear_fake), entry/tap subscriptions with priority
// ordering and call_original, fail_nth injection, and invoke_hook_for_test / trigger_tap_for_test.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "game_functions/common.g.h"
#include "services/kiln_gate_functions.h"

namespace gf_test_shim {

struct TapKey {
    uint32_t func_id = 0;
    uint32_t tap_index = 0;
    bool operator<(const TapKey& o) const noexcept {
        return func_id != o.func_id ? func_id < o.func_id : tap_index < o.tap_index;
    }
};

struct SubRecord {
    KilnHandle handle = 0;
    KilnOwner owner = 0;
    uint32_t func_id = 0;
    uint32_t phase = 0;
    int32_t priority = 0;
    uint32_t flags = 0;
    uint64_t seq = 0;
    std::string label;
    KilnGameFuncFn fn = nullptr;
    void* user = nullptr;
    KilnGameFuncDestroyFn destroy = nullptr;
};

struct TapSubRecord {
    KilnHandle handle = 0;
    KilnOwner owner = 0;
    uint32_t func_id = 0;
    uint32_t tap_index = 0;
    uint32_t mode = 0;
    int32_t priority = 0;
    uint32_t flags = 0;
    uint64_t seq = 0;
    std::string label;
    KilnGameTapFn fn = nullptr;
    void* user = nullptr;
    KilnGameFuncDestroyFn destroy = nullptr;
};

struct FakeRecord {
    KilnHandle handle = 0;
    uint32_t func_id = 0;
    KilnGameFuncFakeFn fn = nullptr;
    void* user = nullptr;
};

inline std::atomic<bool>& state_alive() noexcept {
    static std::atomic<bool> alive{false};
    return alive;
}

struct State {
    std::mutex mu;
    KilnHandle next_handle = 1;
    uint64_t next_seq = 1;
    std::map<uint32_t, uintptr_t> func_addrs;
    std::map<TapKey, uintptr_t> tap_addrs;
    std::map<uint32_t, FakeRecord> fakes;
    std::vector<SubRecord> subs;
    std::vector<TapSubRecord> tap_subs;
    int sub_attempts = 0;
    int entry_sub_attempts = 0;
    int tap_sub_attempts = 0;
    int fail_nth_sub = 0;  // 1-based across entry + tap subscribe calls (0 = never)
    KilnResult fail_rc = KILN_ERR_UNAVAILABLE;
    bool route_calls_through_hooks = true;
    bool auto_resolve_fakes = true;
    uintptr_t default_caller = 0;
    std::function<KilnResult(uint32_t func_id, uint32_t phase, const char* label)> on_subscribe;
    std::function<KilnResult(uint32_t func_id, uint32_t tap_index, const char* label)> on_subscribe_tap;
    std::vector<KilnHandle> unsubscribed;

    State() { state_alive().store(true, std::memory_order_release); }
    ~State() {
        state_alive().store(false, std::memory_order_release);
        for (const auto& sub : subs)
            if (sub.destroy) sub.destroy(sub.user);
        for (const auto& sub : tap_subs)
            if (sub.destroy) sub.destroy(sub.user);
    }
};

inline State& state() {
    static State s;
    return s;
}

namespace detail {

struct OrigCtx {
    uint32_t func_id = 0;
    KilnCallFrame* frame = nullptr;
    uintptr_t caller = 0;
    const SubRecord* overrides = nullptr;
    size_t index = 0;
    bool called = false;
    KilnResult rc = KILN_OK;
    OrigCtx* prev = nullptr;
};

inline thread_local OrigCtx* t_orig_top = nullptr;

inline KilnResult invoke_fake_guarded(KilnGameFuncFakeFn fn, KilnCallFrame* frame, void* user) {
#ifdef _MSC_VER
    __try {
        return fn(frame, user);
    } __except (1) {
        return KILN_GF_ERR_FAULTED;
    }
#else
    try {
        return fn(frame, user);
    } catch (...) {
        return KILN_GF_ERR_FAULTED;
    }
#endif
}

inline KilnResult call_fake_only(uint32_t stable_id, KilnCallFrame* frame) {
    FakeRecord fake{};
    {
        auto& s = state();
        std::lock_guard lk(s.mu);
        const auto it = s.fakes.find(stable_id);
        if (it == s.fakes.end() || !it->second.fn) return KILN_ERR_UNAVAILABLE;
        fake = it->second;
    }
    return invoke_fake_guarded(fake.fn, frame, fake.user);
}

inline KilnResult run_override_at(uint32_t stable_id, KilnCallFrame* frame, uintptr_t caller,
                                  const SubRecord* overrides, size_t index, uint32_t* call_flags) {
    const SubRecord& ov = overrides[index];
    KilnGameFuncCall call{};
    call.size = sizeof(call);
    call.func_id = stable_id;
    call.frame = frame;
    call.caller = caller;
    call.flags = (call_flags ? *call_flags : 0u) | KILN_GF_CALL_OVERRIDDEN;
    OrigCtx ctx{stable_id, frame, caller, overrides, index, false, KILN_OK, t_orig_top};
    struct OrigScope {
        OrigCtx* prev;
        explicit OrigScope(OrigCtx* c) noexcept : prev(c->prev) { t_orig_top = c; }
        ~OrigScope() { t_orig_top = prev; }
    } scope(&ctx);
    call.handle = ov.handle;
    call.reserved = &ctx;
    ov.fn(&call, ov.user);
    call.reserved = nullptr;
    if (ctx.called) call.flags |= KILN_GF_CALL_ORIG_CALLED;
    if (call_flags) *call_flags = call.flags;
    return ctx.called ? ctx.rc : KILN_OK;
}

inline KilnResult dispatch_entry(uint32_t stable_id, KilnCallFrame* frame, uintptr_t caller,
                                 bool filter_priority = false, int32_t below_priority = 0) {
    auto matches = [filter_priority, below_priority](const SubRecord& sub) noexcept {
        return !filter_priority || sub.priority < below_priority;
    };
    // Fast path: check for single-override / no-sub cases without heap allocation.
    SubRecord single_ov{};
    size_t match_n = 0;
    bool all_simple_ov = true;
    {
        auto& s = state();
        std::lock_guard lk(s.mu);
        for (const auto& sub : s.subs) {
            if (sub.func_id != stable_id || !matches(sub)) continue;
            ++match_n;
            if (sub.phase == KILN_GF_PHASE_OVERRIDE && match_n == 1) single_ov = sub;
            else all_simple_ov = false;
        }
    }
    if (match_n == 0) return call_fake_only(stable_id, frame);
    if (match_n == 1 && all_simple_ov) {
        uint32_t flags = 0;
        return run_override_at(stable_id, frame, caller, &single_ov, 0, &flags);
    }

    std::vector<SubRecord> before, overrides, after, observe;
    {
        auto& s = state();
        std::lock_guard lk(s.mu);
        for (const auto& sub : s.subs) {
            if (sub.func_id != stable_id || !matches(sub)) continue;
            switch (sub.phase) {
                case KILN_GF_PHASE_BEFORE: before.push_back(sub); break;
                case KILN_GF_PHASE_OVERRIDE: overrides.push_back(sub); break;
                case KILN_GF_PHASE_AFTER: after.push_back(sub); break;
                case KILN_GF_PHASE_OBSERVE: observe.push_back(sub); break;
                default: break;
            }
        }
    }
    auto by_desc = [](const SubRecord& a, const SubRecord& b) {
        return a.priority != b.priority ? a.priority > b.priority : a.seq < b.seq;
    };
    auto by_asc = [](const SubRecord& a, const SubRecord& b) {
        return a.priority != b.priority ? a.priority < b.priority : a.seq > b.seq;
    };
    if (before.size() > 1) std::sort(before.begin(), before.end(), by_desc);
    if (after.size() > 1) std::sort(after.begin(), after.end(), by_asc);
    if (observe.size() > 1) std::sort(observe.begin(), observe.end(), by_desc);

    KilnGameFuncCall call{};
    call.size = sizeof(call);
    call.func_id = stable_id;
    call.frame = frame;
    call.caller = caller;

    for (const auto& sub : before) {
        call.handle = sub.handle;
        call.reserved = nullptr;
        sub.fn(&call, sub.user);
        if (call.flags & KILN_GF_CALL_CANCELLED) break;
    }

    bool after_ran = false;
    auto run_after = [&] {
        if (after_ran) return;
        after_ran = true;
        for (const auto& sub : after) {
            call.handle = sub.handle;
            call.reserved = nullptr;
            sub.fn(&call, sub.user);
        }
    };
    struct AfterGuard {
        decltype(run_after)& fn;
        bool& ran;
        AfterGuard(decltype(run_after)& f, bool& r) noexcept : fn(f), ran(r) {}
        ~AfterGuard() noexcept {
            if (!ran) {
                try { fn(); } catch (...) {}
            }
        }
    };

    KilnResult rc = KILN_OK;
    {
        AfterGuard after_guard(run_after, after_ran);
        if ((call.flags & KILN_GF_CALL_CANCELLED) == 0) {
            if (!overrides.empty()) {
                rc = run_override_at(stable_id, frame, caller, overrides.data(), overrides.size() - 1, &call.flags);
            } else {
                rc = call_fake_only(stable_id, frame);
            }
        }
        run_after();
    }

    if (!observe.empty()) {
        KilnCallFrame snap = *frame;
        KilnGameFuncCall obs = call;
        obs.frame = &snap;
        obs.reserved = nullptr;
        for (const auto& sub : observe) {
            obs.handle = sub.handle;
            sub.fn(&obs, sub.user);
        }
    }
    return rc;
}

inline KilnResult KILN_CALL api_info(uint32_t stable_id, KilnGameFuncInfo* out) {
    if (!out || out->size < sizeof(KilnGameFuncInfo)) return KILN_ERR_INVALID_ARGUMENT;
    auto& s = state();
    std::lock_guard lk(s.mu);
    std::memset(out, 0, sizeof(*out));
    out->size = sizeof(*out);
    out->stable_id = stable_id;
    out->side = KILN_GF_SIDE_BOTH;
    out->stability = KILN_GF_STABILITY_SERVICE;
    out->modes = KILN_GF_MODE_CALL | KILN_GF_MODE_OBSERVE | KILN_GF_MODE_BEFORE | KILN_GF_MODE_AFTER |
                 KILN_GF_MODE_CANCEL | KILN_GF_MODE_OVERRIDE;
    uintptr_t addr = 0;
    const auto it = s.func_addrs.find(stable_id);
    if (it != s.func_addrs.end()) {
        addr = it->second;
    } else if (s.auto_resolve_fakes && s.fakes.count(stable_id)) {
        addr = 0x10000000ull + (stable_id & 0xFFFFu);
    }
    uint32_t sub_n = 0, ov_n = 0;
    for (const auto& sub : s.subs) {
        if (sub.func_id == stable_id) {
            ++sub_n;
            if (sub.phase == KILN_GF_PHASE_OVERRIDE) ++ov_n;
        }
    }
    out->subscriber_count = sub_n;
    out->override_count = ov_n;
    out->address = addr;
    out->state = addr ? (sub_n ? KILN_GF_STATE_HOOKED : KILN_GF_STATE_RESOLVED) : KILN_GF_STATE_UNRESOLVED;
    return KILN_OK;
}

inline KilnResult KILN_CALL api_tap_info(uint32_t stable_id, uint32_t tap_index, KilnGameFuncTapInfo* out) {
    if (!out || out->size < sizeof(KilnGameFuncTapInfo)) return KILN_ERR_INVALID_ARGUMENT;
    auto& s = state();
    std::lock_guard lk(s.mu);
    std::memset(out, 0, sizeof(*out));
    out->size = sizeof(*out);
    out->func_id = stable_id;
    out->tap_index = tap_index;
    out->mode = KILN_GF_TAP_MODIFY;
    uintptr_t addr = 0;
    const auto it = s.tap_addrs.find(TapKey{stable_id, tap_index});
    if (it != s.tap_addrs.end()) addr = it->second;
    uint32_t sub_n = 0;
    for (const auto& sub : s.tap_subs) {
        if (sub.func_id == stable_id && sub.tap_index == tap_index) ++sub_n;
    }
    out->subscriber_count = sub_n;
    out->address = addr;
    out->state = addr ? (sub_n ? KILN_GF_STATE_HOOKED : KILN_GF_STATE_RESOLVED) : KILN_GF_STATE_UNRESOLVED;
    return KILN_OK;
}

inline KilnResult KILN_CALL api_subscribe(KilnOwner owner, const KilnGameFuncSubDesc* desc, KilnGameFuncFn fn,
                                          void* user, KilnHandle* out) {
    if (!desc || !fn || !out) return KILN_ERR_INVALID_ARGUMENT;
    auto& s = state();
    std::string label(desc->label.ptr ? desc->label.ptr : "", desc->label.len);
    std::function<KilnResult(uint32_t, uint32_t, const char*)> cb;
    {
        std::lock_guard lk(s.mu);
        ++s.sub_attempts;
        ++s.entry_sub_attempts;
        if (s.fail_nth_sub > 0 && s.sub_attempts == s.fail_nth_sub) return s.fail_rc;
        cb = s.on_subscribe;
    }
    if (cb) {
        const KilnResult rc = cb(desc->func_id, desc->phase, label.c_str());
        if (rc != KILN_OK) return rc;
    }
    std::lock_guard lk(s.mu);
    const KilnHandle h = s.next_handle++;
    s.subs.push_back(SubRecord{h, owner, desc->func_id, desc->phase, desc->priority, desc->flags, s.next_seq++,
                               std::move(label), fn, user, desc->destroy_user});
    *out = h;
    return KILN_OK;
}

inline KilnResult KILN_CALL api_subscribe_tap(KilnOwner owner, const KilnGameFuncTapDesc* desc, KilnGameTapFn fn,
                                              void* user, KilnHandle* out) {
    if (!desc || !fn || !out) return KILN_ERR_INVALID_ARGUMENT;
    auto& s = state();
    std::string label(desc->label.ptr ? desc->label.ptr : "", desc->label.len);
    std::function<KilnResult(uint32_t, uint32_t, const char*)> cb;
    {
        std::lock_guard lk(s.mu);
        ++s.sub_attempts;
        ++s.tap_sub_attempts;
        if (s.fail_nth_sub > 0 && s.sub_attempts == s.fail_nth_sub) return s.fail_rc;
        cb = s.on_subscribe_tap;
    }
    if (cb) {
        const KilnResult rc = cb(desc->func_id, desc->tap_index, label.c_str());
        if (rc != KILN_OK) return rc;
    }
    std::lock_guard lk(s.mu);
    const KilnHandle h = s.next_handle++;
    s.tap_subs.push_back(TapSubRecord{h, owner, desc->func_id, desc->tap_index, desc->mode, desc->priority,
                                      desc->flags, s.next_seq++, std::move(label), fn, user, desc->destroy_user});
    *out = h;
    return KILN_OK;
}

inline KilnResult KILN_CALL api_unsubscribe(KilnHandle h) {
    if (!state_alive().load(std::memory_order_acquire)) return KILN_OK;
    KilnGameFuncDestroyFn d = nullptr;
    void* u = nullptr;
    {
        auto& s = state();
        std::lock_guard lk(s.mu);
        for (auto it = s.subs.begin(); it != s.subs.end(); ++it) {
            if (it->handle == h) {
                d = it->destroy;
                u = it->user;
                s.subs.erase(it);
                s.unsubscribed.push_back(h);
                goto found;
            }
        }
        for (auto it = s.tap_subs.begin(); it != s.tap_subs.end(); ++it) {
            if (it->handle == h) {
                d = it->destroy;
                u = it->user;
                s.tap_subs.erase(it);
                s.unsubscribed.push_back(h);
                goto found;
            }
        }
        return KILN_ERR_NOT_FOUND;
    }
found:
    if (d) d(u);
    return KILN_OK;
}

inline uint32_t KILN_CALL api_revoke_owner(KilnOwner owner) {
    if (!state_alive().load(std::memory_order_acquire)) return 0;
    std::vector<std::pair<KilnGameFuncDestroyFn, void*>> to_destroy;
    uint32_t removed = 0;
    {
        auto& s = state();
        std::lock_guard lk(s.mu);
        for (auto it = s.subs.begin(); it != s.subs.end();) {
            if (it->owner == owner) {
                if (it->destroy) to_destroy.emplace_back(it->destroy, it->user);
                it = s.subs.erase(it);
                ++removed;
            } else {
                ++it;
            }
        }
        for (auto it = s.tap_subs.begin(); it != s.tap_subs.end();) {
            if (it->owner == owner) {
                if (it->destroy) to_destroy.emplace_back(it->destroy, it->user);
                it = s.tap_subs.erase(it);
                ++removed;
            } else {
                ++it;
            }
        }
    }
    for (const auto& [d, u] : to_destroy) d(u);
    return removed;
}

inline KilnResult KILN_CALL api_call(KilnOwner, uint32_t stable_id, KilnCallFrame* frame) {
    if (!frame) return KILN_ERR_INVALID_ARGUMENT;
    bool has_subs = false;
    uintptr_t caller = 0;
    {
        auto& s = state();
        std::lock_guard lk(s.mu);
        caller = s.default_caller;
        if (s.route_calls_through_hooks) {
            for (const auto& sub : s.subs) {
                if (sub.func_id == stable_id) {
                    has_subs = true;
                    break;
                }
            }
        }
    }
    if (has_subs) return dispatch_entry(stable_id, frame, caller);
    return call_fake_only(stable_id, frame);
}

inline KilnResult KILN_CALL api_call_ex(KilnOwner owner, uint32_t stable_id, KilnCallFrame* frame,
                                        int32_t below_priority, uint32_t flags) {
    constexpr uint32_t kKnown = KILN_GF_CALL_EX_BYPASS_ALL | KILN_GF_CALL_EX_DOWNSTREAM;
    if ((flags & ~kKnown) != 0) return KILN_ERR_INVALID_ARGUMENT;
    if ((flags & KILN_GF_CALL_EX_BYPASS_ALL) != 0 && (flags & KILN_GF_CALL_EX_DOWNSTREAM) != 0)
        return KILN_ERR_INVALID_ARGUMENT;
    if (flags == 0) return api_call(owner, stable_id, frame);
    if (!frame) return KILN_ERR_INVALID_ARGUMENT;
    if ((flags & KILN_GF_CALL_EX_BYPASS_ALL) != 0) return call_fake_only(stable_id, frame);
    uintptr_t caller = 0;
    {
        auto& s = state();
        std::lock_guard lk(s.mu);
        caller = s.default_caller;
    }
    return dispatch_entry(stable_id, frame, caller, true, below_priority);
}

inline KilnResult KILN_CALL api_call_original(KilnGameFuncCall* call) {
    if (!call || !call->reserved) return KILN_ERR_INVALID_ARGUMENT;
    for (OrigCtx* cur = t_orig_top; cur != nullptr; cur = cur->prev) {
        if (cur == call->reserved) {
            if (cur->called) return KILN_OK;
            cur->called = true;
            call->flags |= KILN_GF_CALL_ORIG_CALLED;
            if (cur->overrides && cur->index > 0) {
                uint32_t child_flags = 0;
                cur->rc = run_override_at(cur->func_id, cur->frame, cur->caller, cur->overrides, cur->index - 1, &child_flags);
            } else {
                cur->rc = call_fake_only(cur->func_id, cur->frame);
            }
            return cur->rc;
        }
    }
    return KILN_ERR_INVALID_ARGUMENT;
}

inline KilnResult KILN_CALL api_set_fake(uint32_t stable_id, KilnGameFuncFakeFn fn, void* user, KilnHandle* out) {
    if (!fn) return KILN_ERR_INVALID_ARGUMENT;
    auto& s = state();
    std::lock_guard lk(s.mu);
    const KilnHandle h = s.next_handle++;
    s.fakes[stable_id] = FakeRecord{h, stable_id, fn, user};
    if (out) *out = h;
    return KILN_OK;
}

inline KilnResult KILN_CALL api_clear_fake(KilnHandle h) {
    if (!state_alive().load(std::memory_order_acquire)) return KILN_OK;
    auto& s = state();
    std::lock_guard lk(s.mu);
    for (auto it = s.fakes.begin(); it != s.fakes.end(); ++it) {
        if (it->second.handle == h) {
            s.fakes.erase(it);
            return KILN_OK;
        }
    }
    return KILN_ERR_NOT_FOUND;
}

inline KilnResult KILN_CALL api_invoke_hook_for_test(uint32_t stable_id, KilnCallFrame* frame, uintptr_t caller) {
    if (!frame) return KILN_ERR_INVALID_ARGUMENT;
    return dispatch_entry(stable_id, frame, caller);
}

inline KilnResult KILN_CALL api_trigger_tap_for_test(uint32_t stable_id, uint32_t tap_index, KilnRegisters* regs,
                                                     uintptr_t caller) {
    if (!regs) return KILN_ERR_INVALID_ARGUMENT;
    std::vector<TapSubRecord> matched;
    {
        auto& s = state();
        std::lock_guard lk(s.mu);
        for (const auto& sub : s.tap_subs) {
            if (sub.func_id == stable_id && sub.tap_index == tap_index) matched.push_back(sub);
        }
    }
    std::sort(matched.begin(), matched.end(), [](const TapSubRecord& a, const TapSubRecord& b) {
        return a.priority != b.priority ? a.priority > b.priority : a.seq < b.seq;
    });
    for (const auto& sub : matched) {
        if (sub.mode == KILN_GF_TAP_OBSERVE) {
            KilnRegisters snap = *regs;
            sub.fn(&snap, caller, sub.user);
        } else {
            sub.fn(regs, caller, sub.user);
        }
    }
    return KILN_OK;
}

}  // namespace detail

inline const KilnGateFunctionsApi* api() {
    static const KilnGateFunctionsApi table = [] {
        KilnGateFunctionsApi t{};
        t.header = {sizeof t, KILN_GATE_FUNCTIONS_VERSION};
        t.info = &detail::api_info;
        t.tap_info = &detail::api_tap_info;
        t.subscribe = &detail::api_subscribe;
        t.subscribe_tap = &detail::api_subscribe_tap;
        t.unsubscribe = &detail::api_unsubscribe;
        t.revoke_owner = &detail::api_revoke_owner;
        t.call = &detail::api_call;
        t.call_original = &detail::api_call_original;
        t.set_fake = &detail::api_set_fake;
        t.clear_fake = &detail::api_clear_fake;
        t.invoke_hook_for_test = &detail::api_invoke_hook_for_test;
        t.trigger_tap_for_test = &detail::api_trigger_tap_for_test;
        t.call_ex = &detail::api_call_ex;
        return t;
    }();
    return &table;
}

inline void bind() { kiln::gate::functions::bind(api()); }

inline void reset() {
    std::vector<std::pair<KilnGameFuncDestroyFn, void*>> to_destroy;
    {
        auto& s = state();
        std::lock_guard lk(s.mu);
        for (const auto& sub : s.subs)
            if (sub.destroy) to_destroy.emplace_back(sub.destroy, sub.user);
        for (const auto& sub : s.tap_subs)
            if (sub.destroy) to_destroy.emplace_back(sub.destroy, sub.user);
        s.subs.clear();
        s.tap_subs.clear();
        s.fakes.clear();
        s.func_addrs.clear();
        s.tap_addrs.clear();
        s.sub_attempts = 0;
        s.entry_sub_attempts = 0;
        s.tap_sub_attempts = 0;
        s.fail_nth_sub = 0;
        s.fail_rc = KILN_ERR_UNAVAILABLE;
        s.route_calls_through_hooks = true;
        s.auto_resolve_fakes = true;
        s.default_caller = 0;
        s.on_subscribe = nullptr;
        s.on_subscribe_tap = nullptr;
        s.unsubscribed.clear();
    }
    for (const auto& [d, u] : to_destroy) d(u);
    bind();
}

inline void clear_subs() {
    std::vector<std::pair<KilnGameFuncDestroyFn, void*>> to_destroy;
    {
        auto& s = state();
        std::lock_guard lk(s.mu);
        for (const auto& sub : s.subs)
            if (sub.destroy) to_destroy.emplace_back(sub.destroy, sub.user);
        for (const auto& sub : s.tap_subs)
            if (sub.destroy) to_destroy.emplace_back(sub.destroy, sub.user);
        s.subs.clear();
        s.tap_subs.clear();
    }
    for (const auto& [d, u] : to_destroy) d(u);
}

inline void set_addr(uint32_t stable_id, uintptr_t addr) {
    auto& s = state();
    std::lock_guard lk(s.mu);
    if (addr) s.func_addrs[stable_id] = addr;
    else s.func_addrs.erase(stable_id);
}

inline void set_tap_addr(uint32_t stable_id, uint32_t tap_index, uintptr_t addr) {
    auto& s = state();
    std::lock_guard lk(s.mu);
    if (addr) s.tap_addrs[TapKey{stable_id, tap_index}] = addr;
    else s.tap_addrs.erase(TapKey{stable_id, tap_index});
}

inline size_t entry_sub_count(uint32_t stable_id) {
    auto& s = state();
    std::lock_guard lk(s.mu);
    size_t n = 0;
    for (const auto& sub : s.subs)
        if (sub.func_id == stable_id) ++n;
    return n;
}

inline size_t tap_sub_count(uint32_t stable_id, uint32_t tap_index) {
    auto& s = state();
    std::lock_guard lk(s.mu);
    size_t n = 0;
    for (const auto& sub : s.tap_subs)
        if (sub.func_id == stable_id && sub.tap_index == tap_index) ++n;
    return n;
}

}  // namespace gf_test_shim
