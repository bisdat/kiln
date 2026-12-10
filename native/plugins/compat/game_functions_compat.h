// SPDX-License-Identifier: MIT
// Shared kiln.gate.functions v1 bridge for hosted compat loader plugins (kiln-emf, kiln-set, kiln-greeneye,
// kiln-shroudforge, kiln-shroudtopia, kiln-dllmod). Header-only and portable (no Windows): host tests include it
// with a fake KilnApi or KilnGateFunctionsApi.
//
// Provides:
//   - bind: retrieves the kiln.gate.functions v1 service table from KilnApi;
//   - resolve_function_name: maps a live address to its canonical gameFunctions ID string via resolve_address
//     (e.g. "ui.gameUiFrame", "ui.gameUiFrame#slotLoaded", "items.equipItem+0x12", or "");
//   - is_reserved_game_function: checks whether an address is one of Kiln's reserved engine-loop functions
//     (core.simStep, types.programRunner) using gameFunctions metadata;
//   - log_overlap_if_registered: logs the canonical gameFunctions ID when a hosted loader places a dynamic
//     pattern/address detour on a registered game function.
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>

#include "kiln_api.h"
#include "services/kiln_gate_functions.h"

namespace kcompat::gf {

inline const KilnGateFunctionsApi* bind(const KilnApi* api) {
    if (!api || api->size < offsetof(KilnApi, service) + sizeof(api->service) || !api->service) return nullptr;
    const auto* t = static_cast<const KilnGateFunctionsApi*>(
        api->service(KilnStr{KILN_GATE_FUNCTIONS_SERVICE, sizeof(KILN_GATE_FUNCTIONS_SERVICE) - 1},
                     KILN_GATE_FUNCTIONS_VERSION));
    if (!t || t->header.version < KILN_GATE_FUNCTIONS_VERSION ||
        t->header.size < offsetof(KilnGateFunctionsApi, resolve_address) + sizeof(t->resolve_address)) {
        return nullptr;
    }
    return t;
}

inline size_t bounded_cstr_len(const char* buf, size_t reported, size_t cap) noexcept {
    if (!buf || cap == 0) return 0;
    const size_t max_len = cap - 1;
    const size_t limit = reported < max_len ? reported : max_len;
    const void* nul = std::memchr(buf, '\0', limit);
    return nul ? static_cast<size_t>(static_cast<const char*>(nul) - buf) : limit;
}

inline std::string resolve_function_name(const KilnGateFunctionsApi* gf, uintptr_t addr) {
    if (!gf || !gf->resolve_address || !addr) return {};
    char buf[256] = {};
    size_t len = 0;
    const KilnResult rc = gf->resolve_address(addr, buf, sizeof buf, &len);
    if (rc == KILN_OK && len > 0) {
        buf[sizeof(buf) - 1] = '\0';
        const size_t safe_len = bounded_cstr_len(buf, len, sizeof buf);
        return safe_len > 0 ? std::string(buf, safe_len) : std::string{};
    }
    if (rc == KILN_ERR_BUFFER_TOO_SMALL && len > 0 && len < 4096) {
        std::string out(len + 1, '\0');
        size_t got = 0;
        if (gf->resolve_address(addr, out.data(), out.size(), &got) == KILN_OK && got > 0) {
            out.back() = '\0';
            const size_t safe_got = bounded_cstr_len(out.data(), got, out.size());
            out.resize(safe_got);
            return out;
        }
    }
    return {};
}

inline bool info_has_live_address(const KilnGameFuncInfo& fi) noexcept {
    return fi.address != 0 && (fi.state == KILN_GF_STATE_RESOLVED || fi.state == KILN_GF_STATE_HOOKED);
}

inline uintptr_t address_by_id(const KilnGateFunctionsApi* gf, std::string_view id, uint32_t* stable_id = nullptr) {
    if (stable_id) *stable_id = 0;
    if (!gf || !gf->find || id.empty()) return 0;
    KilnGameFuncInfo fi{};
    fi.size = sizeof fi;
    if (gf->find(KilnStr{id.data(), id.size()}, &fi) != KILN_OK || !info_has_live_address(fi)) return 0;
    if (stable_id) *stable_id = fi.stable_id;
    return fi.address;
}

inline uintptr_t address_by_symbol(const KilnGateFunctionsApi* gf, std::string_view symbol,
                                   uint32_t* stable_id = nullptr) {
    if (stable_id) *stable_id = 0;
    if (!gf || !gf->find_by_symbol || symbol.empty()) return 0;
    KilnGameFuncInfo fi{};
    fi.size = sizeof fi;
    if (gf->find_by_symbol(KilnStr{symbol.data(), symbol.size()}, &fi) != KILN_OK || !info_has_live_address(fi))
        return 0;
    if (stable_id) *stable_id = fi.stable_id;
    return fi.address;
}

// Reserved engine-loop functions that hosted rule engines (kiln-set) must never place raw hooks on.
inline bool is_reserved_game_function(const KilnGateFunctionsApi* gf, uintptr_t addr, uint32_t* stable_id = nullptr) {
    if (stable_id) *stable_id = 0;
    if (!gf || !gf->find || !addr) return false;
    static constexpr std::string_view kReserved[] = {"core.simStep", "types.programRunner"};
    for (const std::string_view id : kReserved) {
        KilnGameFuncInfo fi{};
        fi.size = sizeof fi;
        if (gf->find(KilnStr{id.data(), id.size()}, &fi) != KILN_OK || !fi.address) continue;
        if (fi.state != KILN_GF_STATE_RESOLVED && fi.state != KILN_GF_STATE_HOOKED &&
            fi.state != KILN_GF_STATE_FAULTED) {
            continue;
        }
        if (fi.address == addr) {
            if (stable_id) *stable_id = fi.stable_id;
            return true;
        }
    }
    return false;
}

inline bool overlaps_reserved_game_function(const KilnGateFunctionsApi* gf, uintptr_t addr, size_t radius = 16,
                                            std::string* out_id = nullptr) {
    if (out_id) out_id->clear();
    if (!gf || !gf->find || !addr || radius == 0) return false;
    static constexpr std::string_view kReserved[] = {"core.simStep", "types.programRunner"};
    for (const std::string_view id : kReserved) {
        KilnGameFuncInfo fi{};
        fi.size = sizeof fi;
        if (gf->find(KilnStr{id.data(), id.size()}, &fi) != KILN_OK || !fi.address) continue;
        if (fi.state != KILN_GF_STATE_RESOLVED && fi.state != KILN_GF_STATE_HOOKED &&
            fi.state != KILN_GF_STATE_FAULTED) {
            continue;
        }
        const uintptr_t diff = addr >= fi.address ? (addr - fi.address) : (fi.address - addr);
        if (diff < radius) {
            if (out_id) *out_id = std::string(id);
            return true;
        }
    }
    return false;
}

inline std::string log_overlap_if_registered(const KilnApi* api, KilnOwner owner, const KilnGateFunctionsApi* gf,
                                             const char* loader, uintptr_t addr, const char* detail = nullptr) {
    const std::string name = resolve_function_name(gf, addr);
    if (name.empty()) return {};
    if (api && api->log) {
        char buf[384];
        const char* who = (loader && *loader) ? loader : "compat";
        const int n = detail && *detail
                          ? std::snprintf(buf, sizeof buf,
                                          "%s: dynamic detour (%s) at 0x%llx overlaps registered gameFunction %s", who,
                                          detail, static_cast<unsigned long long>(addr), name.c_str())
                          : std::snprintf(buf, sizeof buf,
                                          "%s: dynamic detour at 0x%llx overlaps registered gameFunction %s", who,
                                          static_cast<unsigned long long>(addr), name.c_str());
        if (n > 0) {
            const size_t len =
                static_cast<size_t>(n < static_cast<int>(sizeof buf) ? n : static_cast<int>(sizeof buf) - 1);
            api->log(owner, KILN_LOG_INFO, KilnStr{buf, len});
        }
    }
    return name;
}

}  // namespace kcompat::gf
