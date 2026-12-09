// SPDX-License-Identifier: MIT
// Shared by kiln.ui and its native host-feed consumer. Query only after raw input was observed: a missing registration
// lets legacy input take over without a timeout (which would duplicate a delayed raw/legacy quick tap).
#pragma once
#include <windows.h>

namespace kui::raw_input {
inline bool registered_for(USHORT usage, HWND window) {
    RAWINPUTDEVICE devices[64];
    UINT count = 64;
    const UINT n = GetRegisteredRawInputDevices(devices, &count, sizeof(RAWINPUTDEVICE));
    // An unavailable/oversized registration list is not proof that raw input stopped. Keep the existing source.
    if (n == static_cast<UINT>(-1)) return true;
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
}

// True only when raw input explicitly suppresses legacy window messages (RIDEV_NOLEGACY) for `usage`.
inline bool no_legacy_for(USHORT usage, HWND window) {
    RAWINPUTDEVICE devices[64];
    UINT count = 64;
    const UINT n = GetRegisteredRawInputDevices(devices, &count, sizeof(RAWINPUTDEVICE));
    if (n == static_cast<UINT>(-1)) return false;
    bool page_no_legacy = false;
    for (UINT i = 0; i < n; ++i) {
        const auto& d = devices[i];
        if (d.usUsagePage != 1) continue;
        const bool target_ok = !d.hwndTarget || d.hwndTarget == window || (!window && IsWindow(d.hwndTarget));
        if (!target_ok) continue;
        if (d.usUsage == usage) return (d.dwFlags & RIDEV_NOLEGACY) == RIDEV_NOLEGACY;
        if (!d.usUsage && (d.dwFlags & (RIDEV_PAGEONLY | RIDEV_NOLEGACY)) == (RIDEV_PAGEONLY | RIDEV_NOLEGACY))
            page_no_legacy = true;
    }
    return page_no_legacy;
}
}  // namespace kui::raw_input
