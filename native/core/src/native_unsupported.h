// SPDX-License-Identifier: MIT
// Clear status/log formatting when a native mod returns KILN_NATIVE_INIT_UNSUPPORTED (2).
#pragma once

#include <string>
#include <string_view>

namespace kiln {

inline std::string format_native_unsupported_reason(std::string_view init_fn, std::string_view side,
                                                    std::string_view build_sha256) {
    std::string reason = init_fn.empty() ? std::string("native init") : std::string(init_fn);
    reason += " returned KILN_NATIVE_INIT_UNSUPPORTED (2)";
    if (!side.empty() || !build_sha256.empty()) {
        reason += " on ";
        if (!side.empty()) {
            reason += side;
            reason += ' ';
        }
        reason += "build ";
        if (!build_sha256.empty()) {
            const size_t n = build_sha256.size() > 12 ? 12 : build_sha256.size();
            reason.append(build_sha256.data(), n);
        } else {
            reason += "?";
        }
    }
    reason += "; mod authors: log the reason via ctx->api->log (e.g. unsupported game build or missing symbol)";
    return reason;
}

}  // namespace kiln
