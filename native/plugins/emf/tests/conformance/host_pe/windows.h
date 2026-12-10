// SPDX-License-Identifier: MIT
// Host-only declarations for the conformance binary that links api_hooks.cpp and api_core.cpp's game_build (kiln#215):
// tests/host/windows.h plus what those two read of a PE file and of the process: a PE header with its section table, the
// module handle and file name of the exe, and the memory query. They answer from what the test binary sets in the
// kemf_test_* globals below (defined by conformance/test_api_patterns.cpp); nothing here touches the real process.
#pragma once
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

// api_hooks.cpp opens the exe with std::ifstream(wchar_t[]) (the MSVC overload). libstdc++ has none, so the name
// becomes a stream that takes a wide path too (after <fstream>, so only the sources after this header see it).
namespace std {
struct kemf_host_ifstream : basic_ifstream<char> {
    using basic_ifstream<char>::basic_ifstream;
    kemf_host_ifstream(const wchar_t *path, ios_base::openmode mode)
        : basic_ifstream<char>(std::filesystem::path(std::wstring(path)), mode) {}
};
}  // namespace std
#define ifstream kemf_host_ifstream

using HMODULE = void *;
using LPCWSTR = const wchar_t *;
using DWORD = uint32_t;
using WORD = uint16_t;
using BYTE = uint8_t;
using LONG = int32_t;
using ULONGLONG = uint64_t;
using BOOL = int;
using SIZE_T = size_t;
constexpr unsigned GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS = 4, GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT = 2,
                   GET_MODULE_HANDLE_EX_FLAG_PIN = 1;
constexpr size_t MAX_PATH = 260;
inline bool GetModuleHandleExW(unsigned, LPCWSTR, HMODULE *) { return false; }

// what the test binary says the process looks like
extern std::wstring kemf_test_exe_path;    // the exe's file on disk (a PE file the test wrote)
extern uintptr_t kemf_test_image_base;     // where it is "mapped"
extern size_t kemf_test_image_size;
inline HMODULE GetModuleHandleW(LPCWSTR) { return reinterpret_cast<HMODULE>(kemf_test_image_base); }
inline unsigned GetModuleFileNameW(HMODULE, wchar_t *out, unsigned capacity) {
    const std::wstring &p = kemf_test_exe_path;
    if (p.size() + 1 > capacity) return 0;
    for (size_t i = 0; i <= p.size(); ++i) out[i] = p[i];
    return static_cast<unsigned>(p.size());
}

// ---- the PE header (the standard layout) ----
constexpr WORD IMAGE_DOS_SIGNATURE = 0x5A4D;
struct IMAGE_DOS_HEADER {
    WORD e_magic;
    WORD e_rest[29];
    LONG e_lfanew;
};
struct IMAGE_FILE_HEADER {
    WORD Machine, NumberOfSections;
    DWORD TimeDateStamp, PointerToSymbolTable, NumberOfSymbols;
    WORD SizeOfOptionalHeader, Characteristics;
};
struct IMAGE_DATA_DIRECTORY {
    DWORD VirtualAddress, Size;
};
struct IMAGE_OPTIONAL_HEADER64 {
    WORD Magic;
    BYTE MajorLinkerVersion, MinorLinkerVersion;
    DWORD SizeOfCode, SizeOfInitializedData, SizeOfUninitializedData, AddressOfEntryPoint, BaseOfCode;
    ULONGLONG ImageBase;
    DWORD SectionAlignment, FileAlignment;
    WORD MajorOperatingSystemVersion, MinorOperatingSystemVersion, MajorImageVersion, MinorImageVersion, MajorSubsystemVersion,
        MinorSubsystemVersion;
    DWORD Win32VersionValue, SizeOfImage, SizeOfHeaders, CheckSum;
    WORD Subsystem, DllCharacteristics;
    ULONGLONG SizeOfStackReserve, SizeOfStackCommit, SizeOfHeapReserve, SizeOfHeapCommit;
    DWORD LoaderFlags, NumberOfRvaAndSizes;
    IMAGE_DATA_DIRECTORY DataDirectory[16];
};
struct IMAGE_NT_HEADERS64 {
    DWORD Signature;
    IMAGE_FILE_HEADER FileHeader;
    IMAGE_OPTIONAL_HEADER64 OptionalHeader;
};
struct IMAGE_SECTION_HEADER {
    BYTE Name[8];
    union {
        DWORD PhysicalAddress;
        DWORD VirtualSize;
    } Misc;
    DWORD VirtualAddress, SizeOfRawData, PointerToRawData, PointerToRelocations, PointerToLinenumbers;
    WORD NumberOfRelocations, NumberOfLinenumbers;
    DWORD Characteristics;
};
#define IMAGE_FIRST_SECTION(nt)                                                                                         \
    reinterpret_cast<IMAGE_SECTION_HEADER *>(reinterpret_cast<uintptr_t>(nt) + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) + \
                                             (nt)->FileHeader.SizeOfOptionalHeader)

// ---- the memory query: the exe's range is committed, executable image memory; anything else is not mapped ----
constexpr DWORD MEM_COMMIT = 0x1000, MEM_IMAGE = 0x1000000, MEM_PRIVATE = 0x20000;
constexpr DWORD PAGE_NOACCESS = 1, PAGE_READONLY = 2, PAGE_READWRITE = 4, PAGE_WRITECOPY = 8, PAGE_EXECUTE = 0x10,
                PAGE_EXECUTE_READ = 0x20, PAGE_EXECUTE_READWRITE = 0x40, PAGE_EXECUTE_WRITECOPY = 0x80, PAGE_GUARD = 0x100;
struct MEMORY_BASIC_INFORMATION {
    void *BaseAddress;
    void *AllocationBase;
    DWORD AllocationProtect;
    SIZE_T RegionSize;
    DWORD State, Protect, Type;
};
// private pages a case makes up (kiln#215, the v7 write_memory case): a heap block the case says is committed private
// memory with a protection; VirtualProtect changes the protection. Empty for the cases that have none.
struct KemfTestPage {
    uintptr_t base;
    size_t size;
    DWORD protect;
};
inline std::vector<KemfTestPage> kemf_test_pages;
inline SIZE_T VirtualQuery(const void *address, MEMORY_BASIC_INFORMATION *mbi, SIZE_T) {
    const uintptr_t a = reinterpret_cast<uintptr_t>(address);
    *mbi = {};
    for (const KemfTestPage &pg : kemf_test_pages)
        if (a >= pg.base && a < pg.base + pg.size) {
            mbi->BaseAddress = reinterpret_cast<void *>(pg.base);
            mbi->RegionSize = pg.size;
            mbi->State = MEM_COMMIT;
            mbi->Type = MEM_PRIVATE;
            mbi->Protect = pg.protect;
            return sizeof *mbi;
        }
    if (a >= kemf_test_image_base && a < kemf_test_image_base + kemf_test_image_size) {
        mbi->BaseAddress = reinterpret_cast<void *>(kemf_test_image_base);
        mbi->RegionSize = kemf_test_image_size;
        mbi->State = MEM_COMMIT;
        mbi->Type = MEM_IMAGE;
        mbi->Protect = PAGE_EXECUTE_READ;
        return sizeof *mbi;
    }
    return 0;  // not mapped
}
inline BOOL VirtualProtect(void *address, SIZE_T, DWORD protect, DWORD *old) {
    *old = PAGE_READWRITE;
    for (KemfTestPage &pg : kemf_test_pages)
        if (reinterpret_cast<uintptr_t>(address) >= pg.base && reinterpret_cast<uintptr_t>(address) < pg.base + pg.size) {
            *old = pg.protect;
            pg.protect = protect;
        }
    return 1;
}
