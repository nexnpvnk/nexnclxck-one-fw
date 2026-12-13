# Run this module in script mode at build time so a new commit or a changed
# working tree needs no CMake reconfigure.
function(target_firmware_version target)
    set(output_dir "${PROJECT_BINARY_DIR}/generated")
    if(NOT TARGET firmware_version)
        add_custom_target(firmware_version
            COMMAND "${CMAKE_COMMAND}"
                "-DSOURCE_DIR=${PROJECT_SOURCE_DIR}"
                "-DOUTPUT_DIR=${output_dir}"
                -P "${CMAKE_CURRENT_FUNCTION_LIST_FILE}"
            BYPRODUCTS "${output_dir}/firmware_version.h"
            COMMENT "Reading firmware version and Git revision"
            VERBATIM
        )
    endif()
    add_dependencies(${target} firmware_version)
    target_include_directories(${target} PRIVATE "${output_dir}")
endfunction()

if(NOT CMAKE_SCRIPT_MODE_FILE)
    return()
endif()

cmake_minimum_required(VERSION 3.22)

# VERSION holds SemVer without build metadata. Only Git supplies the latter.
file(READ "${SOURCE_DIR}/VERSION" version)
string(REGEX REPLACE "\r?\n$" "" version "${version}")
set(number "(0|[1-9][0-9]*)")
set(identifier "[0-9A-Za-z-]+")
if(NOT version MATCHES "^${number}[.]${number}[.]${number}(-(${identifier}([.]${identifier})*))?$")
    message(FATAL_ERROR "Expected one line in VERSION, e.g. 1.2.3, 1.2.3-dev or 1.2.3-rc.1")
endif()
set(major "${CMAKE_MATCH_1}")
set(minor "${CMAKE_MATCH_2}")
set(patch "${CMAKE_MATCH_3}")
set(prerelease "${CMAKE_MATCH_5}")
if(prerelease MATCHES "(^|[.])0[0-9]+([.]|$)")
    message(FATAL_ERROR "Numeric prerelease identifiers in VERSION must not have leading zeros")
endif()

set(git_hash "unknown")
set(git_dirty -1)
set(git_revision "unknown")
set(full_version "${version}+unknown")

# An unpacked source archive may itself be inside another repository.
find_program(git_program git)
if(git_program AND EXISTS "${SOURCE_DIR}/.git")
    execute_process(
        COMMAND "${git_program}" rev-parse --verify --short=7 HEAD
        WORKING_DIRECTORY "${SOURCE_DIR}"
        RESULT_VARIABLE hash_result OUTPUT_VARIABLE revision
        OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET
    )
    execute_process(
        COMMAND "${git_program}" --no-optional-locks status
            --porcelain=v1 --untracked-files=normal --ignore-submodules=none
        WORKING_DIRECTORY "${SOURCE_DIR}"
        RESULT_VARIABLE status_result OUTPUT_VARIABLE changes
        ERROR_QUIET
    )
    if(hash_result STREQUAL "0" AND revision MATCHES "^[0-9a-f]+$" AND status_result STREQUAL "0")
        set(git_hash "${revision}")
        set(git_revision "${revision}")
        set(git_dirty 0)
        set(full_version "${version}")
        if(NOT changes STREQUAL "")
            set(git_dirty 1)
            string(APPEND git_revision "-dirty")
            string(APPEND full_version "+g${revision}.dirty")
        elseif(prerelease STREQUAL "dev")
            string(APPEND full_version "+g${revision}")
        endif()
    endif()
endif()

# Preserve the header timestamp when the metadata did not change.
file(MAKE_DIRECTORY "${OUTPUT_DIR}")
file(CONFIGURE OUTPUT "${OUTPUT_DIR}/firmware_version.h" CONTENT [=[
/**
 * \file            firmware_version.h
 * \brief           Firmware identity generated from VERSION and Git
 */

/* SPDX-License-Identifier: Apache-2.0 */
#ifndef FIRMWARE_VERSION_H
#define FIRMWARE_VERSION_H

#ifdef __cplusplus
extern "C" {
#endif /* __cplusplus */

#define FW_VERSION_MAJOR @major@U
#define FW_VERSION_MINOR @minor@U
#define FW_VERSION_PATCH @patch@U
#define FW_VERSION_PRERELEASE "@prerelease@"
#define FW_VERSION_STRING "@version@"
#define FW_VERSION_FULL "@full_version@"
#define FW_GIT_HASH "@git_hash@"
#define FW_GIT_DIRTY (@git_dirty@)
#define FW_GIT_REVISION "@git_revision@"

#ifdef __cplusplus
}
#endif /* __cplusplus */

#endif /* FIRMWARE_VERSION_H */
]=] @ONLY NEWLINE_STYLE LF)
