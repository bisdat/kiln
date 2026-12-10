// SPDX-License-Identifier: MIT
// Host-test helper wiring the real kiln::gate::GameFunctionsCore into native/services/rules/*_test.cpp.
#pragma once

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include "game_functions/common.g.h"
#include "services/game_functions_core.h"

namespace kiln_rules_test {

struct GfHost {
    uint32_t side = KILN_SIDE_SERVER;
    std::map<std::string, uintptr_t> symbols;
    std::function<bool(std::string_view, uintptr_t*)> custom_resolve;
    std::function<bool(std::string_view)> custom_feature;
    std::function<void(uintptr_t)> on_install;
    std::function<uintptr_t(KilnHandle)> custom_entry_continuation;
    std::function<bool(uintptr_t, KilnCallFrame*, uint32_t)> custom_call_with_frame;
    std::function<KilnResult(KilnCallFrame*)> custom_call_original_frame;  // a live entry hook's original
    std::function<bool(uint32_t)> custom_on_thread;  // the calling thread's kind (unset: every kind matches)

    std::atomic<bool> fail_all{false};
    std::atomic<uintptr_t> fail_target{0};
    std::atomic<int> attempts{0};
    std::atomic<int> installs{0};
    std::atomic<uint64_t> next_hook{1};
    std::mutex mu;
    std::vector<uintptr_t> installed;

    std::unique_ptr<kiln::gate::GameFunctionsCore> core;

    static bool resolve_cb(void* ctx, std::string_view name, uintptr_t* out) {
        auto* self = static_cast<GfHost*>(ctx);
        if (self->custom_resolve) return self->custom_resolve(name, out);
        const auto it = self->symbols.find(std::string(name));
        if (it == self->symbols.end() || !it->second) return false;
        *out = it->second;
        return true;
    }

    static bool feature_cb(void* ctx, std::string_view cap) {
        auto* self = static_cast<GfHost*>(ctx);
        if (self->custom_feature) return self->custom_feature(cap);
        return true;
    }

    static KilnResult install_entry_cb(void* ctx, uint32_t, uintptr_t target, uint32_t, uint32_t, bool, KilnTypedFn,
                                       void*, KilnHandle* out) {
        return static_cast<GfHost*>(ctx)->record_install(target, out);
    }

    static KilnResult install_tap_cb(void* ctx, uint32_t, uint32_t, uintptr_t target, bool, KilnMidFn, void*,
                                     KilnHandle* out) {
        return static_cast<GfHost*>(ctx)->record_install(target, out);
    }

    static uintptr_t entry_continuation_cb(void* ctx, KilnHandle link) {
        auto* self = static_cast<GfHost*>(ctx);
        return self->custom_entry_continuation ? self->custom_entry_continuation(link) : 0;
    }

    static bool call_with_frame_cb(void* ctx, uintptr_t target, KilnCallFrame* frame, uint32_t nstack) {
        auto* self = static_cast<GfHost*>(ctx);
        return self->custom_call_with_frame ? self->custom_call_with_frame(target, frame, nstack) : false;
    }

    static KilnResult call_original_frame_cb(void* ctx, KilnCallFrame* frame) {
        auto* self = static_cast<GfHost*>(ctx);
        return self->custom_call_original_frame ? self->custom_call_original_frame(frame) : KILN_OK;
    }

    static bool on_thread_cb(void* ctx, uint32_t kind) {
        auto* self = static_cast<GfHost*>(ctx);
        return !self->custom_on_thread || self->custom_on_thread(kind);
    }

    KilnResult record_install(uintptr_t target, KilnHandle* out) {
        attempts.fetch_add(1, std::memory_order_relaxed);
        const uintptr_t ft = fail_target.load(std::memory_order_relaxed);
        if (fail_all.load(std::memory_order_relaxed) || (ft && target == ft) || !target)
            return KILN_ERR_UNAVAILABLE;
        installs.fetch_add(1, std::memory_order_relaxed);
        {
            std::lock_guard lock(mu);
            installed.push_back(target);
        }
        if (on_install) on_install(target);
        if (out) *out = next_hook.fetch_add(1, std::memory_order_relaxed);
        return KILN_OK;
    }

    void rebuild() {
        kiln::gate::GameFunctionsEnv env{};
        env.side = side;
        env.resolve_symbol = &resolve_cb;
        env.feature_on = &feature_cb;
        env.install_entry_hook = &install_entry_cb;
        env.install_tap_hook = &install_tap_cb;
        env.entry_continuation = &entry_continuation_cb;
        env.call_with_frame = &call_with_frame_cb;
        env.call_original_frame = &call_original_frame_cb;
        env.on_thread = &on_thread_cb;
        env.ctx = this;
        core = std::make_unique<kiln::gate::GameFunctionsCore>(env);
        kiln::gate::functions::bind(core->table());
    }

    const KilnGateFunctionsApi* table() const noexcept { return core ? core->table() : nullptr; }

    void clear_installed() {
        std::lock_guard lock(mu);
        installed.clear();
    }

    void refresh() {
        if (core) core->refresh_resolution();
    }
};

}  // namespace kiln_rules_test
