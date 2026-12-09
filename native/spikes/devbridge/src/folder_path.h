// SPDX-License-Identifier: MIT
#pragma once
// A Kiln folder as the plugin may use it: an absolute path with a trailing backslash, or nothing. Every file name the
// plugin builds goes through join_folder(), so a folder Kiln could not name (KilnApi::path failed, or answered a path
// that is not absolute) never turns into a path relative to the game's current directory: there is "no path" instead,
// and the caller stays off. No Windows API here (host tests).
#include <string>

namespace kiln::devbridge {

// "X:\..." or "X:/..." (a drive) or "\\..." (a UNC or device path).
inline bool absolute_path(const std::wstring& p) {
    if (p.size() >= 3 && ((p[0] >= L'A' && p[0] <= L'Z') || (p[0] >= L'a' && p[0] <= L'z')) && p[1] == L':' &&
        (p[2] == L'\\' || p[2] == L'/'))
        return true;
    return p.size() >= 3 && p[0] == L'\\' && p[1] == L'\\';
}

// `dir` with a trailing backslash; "" when it is empty or not absolute.
inline std::wstring folder_from(std::wstring dir) {
    if (dir.empty() || !absolute_path(dir)) return L"";
    if (dir.back() != L'\\') dir += L'\\';
    return dir;
}

// `dir` (as folder_from gives it) and a file or sub-folder name; "" ("no path") when there is no folder or no name.
inline std::wstring join_folder(const std::wstring& dir, const wchar_t* name) {
    if (dir.empty() || !name || !*name) return L"";
    return dir + name;
}

}  // namespace kiln::devbridge
