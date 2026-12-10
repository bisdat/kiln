// SPDX-License-Identifier: MIT
// Host-only stand-in for safetyhook (kiln#215): api_hooks.cpp makes a plain inline hook only where kiln.hooks cannot take
// the target (outside the game exe, or no free target slot). create() records the request and answers as the test says
// (kemf_test_safetyhook_fails); nothing is patched.
#pragma once
#include <cstdint>
#include <vector>

extern bool kemf_test_safetyhook_fails;
extern std::vector<std::pair<void *, void *>> kemf_test_safetyhook_made;  // target, detour

namespace safetyhook {
struct InlineHook {
    enum Flags { Default = 0, StartDisabled = 1 };
    struct Error {
        int type = 1;
    };
    struct Result;
    static Result create(void *target, void *detour, Flags = Default);
    struct Enabled {
        bool ok;
        explicit operator bool() const { return ok; }
    };
    Enabled enable() { return {made}; }
    template <class T>
    T original() const {
        return reinterpret_cast<T>(uintptr_t{0x5AFE});
    }
    bool made = false;
};
struct InlineHook::Result {
    bool ok;
    InlineHook hook;
    explicit operator bool() const { return ok; }
    InlineHook &operator*() { return hook; }
    Error error() const { return {}; }
};
inline InlineHook::Result InlineHook::create(void *target, void *detour, Flags) {
    if (kemf_test_safetyhook_fails) return {false, {}};
    kemf_test_safetyhook_made.emplace_back(target, detour);
    InlineHook h;
    h.made = true;
    return {true, h};
}
}  // namespace safetyhook
