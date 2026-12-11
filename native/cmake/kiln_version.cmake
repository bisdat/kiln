# SPDX-License-Identifier: MIT
# Kiln's version for native/CMakeLists.txt (include()d there, in its scope) -> generated/kiln_version.h (KILN_VERSION, ...).
# A release export's VERSION is the release's own and is used as it is; a tree's committed VERSION (0.2.0-dev) is not a
# release, and a build of it says which one it is made after: "0.2.0-dev.32.37.local" (tools/release/version.sh build,
# which also says why), so a mod's "kiln": ">=0.2.0-dev.32.36" accepts it. Everything that stamps the version reads it
# the same way: the core's KilnCore/1 marker, the proxy's, kiln_build_stamp(), kiln-sfi's, kiln-runtime.json.
#   in:  KILN_REPO_DIR (the repository's root), KILN_BASH
#   out: KILN_VERSION, KILN_VERSION_MAJOR/MINOR/PATCH/PRERELEASE, KILN_VERSION_FILE, KILN_VERSION_SCRIPT, KILN_VERSIONS_PAGE
# Run as a script it prints the version (tools/release/test_version.py):
#   cmake -DKILN_REPO_DIR=<repo> -DKILN_BASH=<bash> -DKILN_VERSION_PRINT=ON -P native/cmake/kiln_version.cmake
set(KILN_VERSION_FILE "${KILN_REPO_DIR}/VERSION")
set(KILN_VERSION_SCRIPT "${KILN_REPO_DIR}/tools/release/version.sh")
set(KILN_VERSIONS_PAGE "${KILN_REPO_DIR}/agent/skills/kiln-modding/references/versions.md")
if(EXISTS "${KILN_VERSION_SCRIPT}")
    execute_process(COMMAND "${KILN_BASH}" "${KILN_VERSION_SCRIPT}" build
                    OUTPUT_VARIABLE KILN_VERSION ERROR_VARIABLE KILN_VERSION_ERROR RESULT_VARIABLE KILN_VERSION_RESULT)
    if(NOT KILN_VERSION_RESULT EQUAL 0)
        message(FATAL_ERROR "tools/release/version.sh build failed (${KILN_VERSION_RESULT}): ${KILN_VERSION_ERROR}")
    endif()
    string(STRIP "${KILN_VERSION_ERROR}" KILN_VERSION_ERROR)
    if(KILN_VERSION_ERROR)  # its warning (no usable "**Current:**" line in versions.md): the version is VERSION's own
        message(WARNING "${KILN_VERSION_ERROR}")
    endif()
else()  # a scratch copy of native/ without tools/
    file(STRINGS "${KILN_VERSION_FILE}" KILN_VERSION LIMIT_COUNT 1)
endif()
string(STRIP "${KILN_VERSION}" KILN_VERSION)
if(NOT KILN_VERSION MATCHES "^([0-9]+)\\.([0-9]+)\\.([0-9]+)(-([0-9A-Za-z.-]+))?(\\+[0-9A-Za-z.-]+)?$")
    message(FATAL_ERROR "VERSION must hold a semantic version, found '${KILN_VERSION}'")
endif()
set(KILN_VERSION_MAJOR ${CMAKE_MATCH_1})
set(KILN_VERSION_MINOR ${CMAKE_MATCH_2})
set(KILN_VERSION_PATCH ${CMAKE_MATCH_3})
set(KILN_VERSION_PRERELEASE "${CMAKE_MATCH_5}")
if(KILN_VERSION_PRINT)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E echo "${KILN_VERSION}")
endif()
