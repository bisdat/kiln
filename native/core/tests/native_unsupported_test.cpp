// SPDX-License-Identifier: MIT
#include "../src/native_unsupported.h"

#include <cassert>
#include <cstdio>
#include <string>

int main() {
    unsigned checks = 0;
    const std::string r = kiln::format_native_unsupported_reason(
        "kiln_native_init", "client", "12360f808cd3abcdef0123456789");
    assert(r.find("kiln_native_init") != std::string::npos);
    assert(r.find("KILN_NATIVE_INIT_UNSUPPORTED (2)") != std::string::npos);
    assert(r.find("client") != std::string::npos);
    assert(r.find("12360f808cd3") != std::string::npos);
    assert(r.find("ctx->api->log") != std::string::npos);
    checks += 5;

    const std::string server = kiln::format_native_unsupported_reason("", "server", "");
    assert(server.find("native init") != std::string::npos);
    assert(server.find("server build ?") != std::string::npos);
    checks += 2;

    std::printf("native_unsupported: %u checks passed\n", checks);
    return 0;
}
