// SPDX-License-Identifier: MIT
// Shared by kiln.ui and its native host-feed consumer. Query only after raw input was observed: a missing registration
// lets legacy input take over without a timeout (which would duplicate a delayed raw/legacy quick tap).
#pragma once
#include <windows.h>

#include <vector>

namespace kui::raw_input {
namespace detail {
template <typename Fn>
inline bool visit_devices(bool on_error, Fn&& fn) {
    RAWINPUTDEVICE stack[64];
    UINT count = 64;
    UINT n = GetRegisteredRawInputDevices(stack, &count, sizeof(RAWINPUTDEVICE));
    if (n != static_cast<UINT>(-1)) return fn(stack, n);
    if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || count <= 64 || count > 4096) return on_error;
    std::vector<RAWINPUTDEVICE> heap(count);
    for (int attempt = 0; attempt < 2; ++attempt) {
        n = GetRegisteredRawInputDevices(heap.data(), &count, sizeof(RAWINPUTDEVICE));
        if (n != static_cast<UINT>(-1)) return fn(heap.data(), n);
        if (GetLastError() != ERROR_INSUFFICIENT_BUFFER || count == 0 || count > 4096) return on_error;
        heap.resize(count);
    }
    return on_error;
}
}  // namespace detail

inline bool registered_for(USHORT usage, HWND window) {
    // An unavailable/oversized registration list is not proof that raw input stopped. Keep the existing source.
    return detail::visit_devices(true, [usage, window](const RAWINPUTDEVICE* devices, UINT n) {
        bool page = false;
        for (UINT i = 0; i < n; ++i) {
            const auto& d = devices[i];
            if (d.usUsagePage != 1) continue;
            if (d.usUsage == usage) {
                if ((d.dwFlags & RIDEV_NOLEGACY) == RIDEV_EXCLUDE) return false;
                return !d.hwndTarget || d.hwndTarget == window || (!window && IsWindow(d.hwndTarget));
            }
            if (!d.usUsage && (d.dwFlags & RIDEV_PAGEONLY))
                page = !d.hwndTarget || d.hwndTarget == window || (!window && IsWindow(d.hwndTarget));
        }
        return page;
    });
}

// True only when raw input explicitly suppresses legacy window messages (RIDEV_NOLEGACY) for `usage`.
inline bool no_legacy_for(USHORT usage, HWND window) {
    return detail::visit_devices(false, [usage, window](const RAWINPUTDEVICE* devices, UINT n) {
        bool page_no_legacy = false;
        for (UINT i = 0; i < n; ++i) {
            const auto& d = devices[i];
            if (d.usUsagePage != 1) continue;
            const bool target_ok = !d.hwndTarget || d.hwndTarget == window || (!window && IsWindow(d.hwndTarget));
            if (d.usUsage == usage) return target_ok && (d.dwFlags & RIDEV_NOLEGACY) == RIDEV_NOLEGACY;
            if (target_ok && !d.usUsage &&
                (d.dwFlags & (RIDEV_PAGEONLY | RIDEV_NOLEGACY)) == (RIDEV_PAGEONLY | RIDEV_NOLEGACY))
                page_no_legacy = true;
        }
        return page_no_legacy;
    });
}
}  // namespace kui::raw_input
