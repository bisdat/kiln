// SPDX-License-Identifier: MIT
#include "../src/clr_diag.h"

#include <cassert>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>

int main() {
    using namespace kiln::clr;
    unsigned checks = 0;

    // dbghelp.dll filename check
    assert(is_dbghelp_dll_name("dbghelp.dll") && is_dbghelp_dll_name("DBGHELP.DLL") &&
           is_dbghelp_dll_name("Z:\\games\\Enshrouded\\dbghelp.dll") &&
           !is_dbghelp_dll_name("dxgi.dll") && !is_dbghelp_dll_name("dbghelp_orig.dll"));
    checks += 5;

    // OptiScaler PE marker detection (ASCII + UTF-16LE, case insensitive)
    assert(is_optiscaler_pe_bytes("...OptiScaler.ini..."));
    assert(is_optiscaler_pe_bytes("...OPTISCALER.LOG..."));
    const std::string wide = {'o', 0, 'p', 0, 't', 0, 'i', 0, 's', 0, 'c', 0, 'a', 0, 'l', 0, 'e', 0, 'r', 0, '.', 0, 'i', 0, 'n', 0, 'i', 0};
    assert(is_optiscaler_pe_bytes(wide));
    assert(!is_optiscaler_pe_bytes("SymInitialize"));
    checks += 4;

    const auto tmp = std::filesystem::temp_directory_path() / "kiln-clr-diag-test";
    std::filesystem::remove_all(tmp);
    std::filesystem::create_directories(tmp);
    {
        std::ofstream(tmp / "dbghelp.dll", std::ios::binary) << "MZ...OptiScaler.ini";
        std::ofstream(tmp / "other.dll", std::ios::binary) << "MZ...SymInitialize";
    }
    assert(is_optiscaler_pe_file(tmp / "dbghelp.dll"));
    assert(!is_optiscaler_pe_file(tmp / "other.dll"));
    assert(!is_optiscaler_pe_file(tmp / "missing.dll"));
    std::filesystem::remove_all(tmp);
    checks += 3;

    // Warning text only under Wine/Proton when dbghelp.dll is OptiScaler
    assert(clr_optiscaler_dbghelp_warning(false, true, 0x8007013d).empty());
    assert(clr_optiscaler_dbghelp_warning(true, false, 0x8007013d).empty());
    const std::string w = clr_optiscaler_dbghelp_warning(true, true, 0x8007013d);
    assert(w.find("dbghelp.dll") != std::string::npos);
    assert(w.find("Wine/Proton") != std::string::npos);
    assert(w.find("0x8007013d") != std::string::npos);
    assert(w.find("dxgi.dll") != std::string::npos);
    assert(w.find("dxgi=n,b") != std::string::npos);
    checks += 7;

    std::printf("clr_diag: %u checks passed\n", checks);
    return 0;
}
