// SPDX-License-Identifier: MIT
// A folder Kiln could not name never becomes a path relative to the current directory.
#include <doctest.h>

#include "folder_path.h"

using namespace kiln::devbridge;

TEST_CASE("folder path: no folder means no path, never a relative one") {
    CHECK(folder_from(L"").empty());
    CHECK(folder_from(L"kiln").empty());  // relative
    CHECK(folder_from(L"kiln\\logs").empty());
    CHECK(folder_from(L"\\kiln").empty());  // rooted on the current drive
    CHECK(folder_from(L"C:kiln").empty());  // relative to the current directory of C:
    CHECK(folder_from(L"C:\\game\\kiln") == L"C:\\game\\kiln\\");
    CHECK(folder_from(L"C:\\game\\kiln\\") == L"C:\\game\\kiln\\");
    CHECK(folder_from(L"d:/game") == L"d:/game\\");
    CHECK(folder_from(L"\\\\server\\share\\game") == L"\\\\server\\share\\game\\");

    CHECK(join_folder(L"", L"kiln.json").empty());
    CHECK(join_folder(folder_from(L""), L"kiln.log").empty());
    CHECK(join_folder(folder_from(L"kiln"), L"console\\").empty());
    CHECK(join_folder(L"C:\\game\\kiln\\", nullptr).empty());
    CHECK(join_folder(L"C:\\game\\kiln\\", L"").empty());
    CHECK(join_folder(L"C:\\game\\kiln\\", L"kiln.json") == L"C:\\game\\kiln\\kiln.json");
}
