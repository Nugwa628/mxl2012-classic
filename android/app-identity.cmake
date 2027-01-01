# SPDX-License-Identifier: AGPL-3.0-or-later
# Reads app.displayName and app.applicationId from android/app-identity.properties (the single place in the build).
include_guard(GLOBAL)

set(_d2_identity_file "${CMAKE_SOURCE_DIR}/android/app-identity.properties")
if(NOT EXISTS "${_d2_identity_file}")
    message(FATAL_ERROR "Missing ${_d2_identity_file}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_d2_identity_file}")
file(STRINGS "${_d2_identity_file}" _d2_identity_lines)

set(D2_APP_NAME "")
set(D2_APP_ID "")
set(_d2_identity_source_url "")
foreach(_line IN LISTS _d2_identity_lines)
    if(_line MATCHES "^app\\.displayName=(.+)$")
        set(D2_APP_NAME "${CMAKE_MATCH_1}")
    elseif(_line MATCHES "^app\\.applicationId=(.+)$")
        set(D2_APP_ID "${CMAKE_MATCH_1}")
    elseif(_line MATCHES "^app\\.sourceUrl=(.*)$")
        string(STRIP "${CMAKE_MATCH_1}" _d2_identity_source_url)
    endif()
endforeach()
if(NOT D2_APP_NAME OR NOT D2_APP_ID)
    message(FATAL_ERROR "${_d2_identity_file}: must define app.displayName and app.applicationId")
endif()

set(D2_SOURCE_URL "${_d2_identity_source_url}" CACHE STRING "Public Corresponding Source URL for AGPL-3.0-or-later (required for release builds)")
if(NOT D2_SOURCE_URL AND _d2_identity_source_url)
    set(D2_SOURCE_URL "${_d2_identity_source_url}" CACHE STRING "Public Corresponding Source URL for AGPL-3.0-or-later (required for release builds)" FORCE)
endif()

set(_d2_gradle_file "${CMAKE_SOURCE_DIR}/android/app/build.gradle")
if(NOT EXISTS "${_d2_gradle_file}")
    message(FATAL_ERROR "Missing ${_d2_gradle_file}")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_d2_gradle_file}")
file(STRINGS "${_d2_gradle_file}" _d2_version_lines REGEX "^ *versionName *=")
if(NOT _d2_version_lines MATCHES "^ *versionName *= *\"([0-9A-Za-z.-]+)\" *$")
    message(FATAL_ERROR "${_d2_gradle_file}: not exactly one versionName line: ${_d2_version_lines}")
endif()
set(D2_APP_VERSION "${CMAKE_MATCH_1}")

set(D2_SOURCE_COMMIT "" CACHE STRING "Commit of the Corresponding Source, git rev-parse HEAD (required for release builds)")
set(D2_REALM_HOST "" CACHE STRING "Realm host or host:port baked into the client (required for release builds)")
set(D2_REALM_TRUST "" CACHE STRING "Realm certificate SHA-256 fingerprint, 64 hex chars (required for release builds)")
option(D2_RELEASE_BUILD "Refuse placeholders, stub library, and runtime host overrides in release builds" OFF)

string(TOLOWER "${D2_SOURCE_URL}" _d2_source_lower)
if(D2_SOURCE_URL MATCHES "^https?://[^ ]+$" AND NOT _d2_source_lower MATCHES "(unconfigured|localhost|127\\.0\\.0\\.1|::1|todo|placeholder)")
    set(_d2_has_valid_source_url 1)
else()
    set(_d2_has_valid_source_url 0)
endif()

if(D2_RELEASE_BUILD)
    if(NOT D2_XPLAY STREQUAL "rust")
        message(FATAL_ERROR "D2_RELEASE_BUILD=ON requires -DD2_XPLAY=rust (refusing stub realm library)")
    endif()
    if(NOT _d2_has_valid_source_url)
        message(FATAL_ERROR "D2_RELEASE_BUILD=ON requires a non-placeholder -DD2_SOURCE_URL=https://...")
    endif()
    find_package(Git REQUIRED)
    execute_process(COMMAND "${GIT_EXECUTABLE}" --no-optional-locks -C "${CMAKE_SOURCE_DIR}" rev-parse HEAD
        OUTPUT_VARIABLE _d2_head OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _d2_head_result)
    if(NOT _d2_head_result EQUAL 0 OR NOT D2_SOURCE_COMMIT STREQUAL _d2_head)
        message(FATAL_ERROR "D2_RELEASE_BUILD=ON requires -DD2_SOURCE_COMMIT=<git rev-parse HEAD>; got '${D2_SOURCE_COMMIT}'")
    endif()
    execute_process(COMMAND "${GIT_EXECUTABLE}" --no-optional-locks -C "${CMAKE_SOURCE_DIR}" status --porcelain
        OUTPUT_VARIABLE _d2_changes RESULT_VARIABLE _d2_status_result)
    if(NOT _d2_status_result EQUAL 0 OR NOT _d2_changes STREQUAL "")
        message(FATAL_ERROR "D2_RELEASE_BUILD=ON refuses a tree with uncommitted changes:\n${_d2_changes}")
    endif()
    string(TOLOWER "${D2_REALM_HOST}" _d2_host_lower)
    if(NOT D2_REALM_HOST OR D2_REALM_HOST MATCHES "[ \t;]" OR _d2_host_lower MATCHES "^(localhost|127\\.0\\.0\\.1|::1|\\[::1\\]|0\\.0\\.0\\.0)(:[0-9]+)?$" OR _d2_host_lower MATCHES "(unconfigured|todo|placeholder)")
        message(FATAL_ERROR "D2_RELEASE_BUILD=ON requires a non-loopback, non-placeholder -DD2_REALM_HOST")
    endif()
    string(LENGTH "${D2_REALM_TRUST}" _d2_trust_len)
    if(NOT _d2_trust_len EQUAL 64 OR NOT D2_REALM_TRUST MATCHES "^[0-9a-fA-F]+$" OR D2_REALM_TRUST MATCHES "^0+$")
        message(FATAL_ERROR "D2_RELEASE_BUILD=ON requires a non-zero 64-hex SHA-256 fingerprint in -DD2_REALM_TRUST")
    endif()
    if(NOT D2_APP_VERSION OR D2_APP_VERSION STREQUAL "1.14d")
        message(FATAL_ERROR "D2_RELEASE_BUILD=ON requires a valid app version (not 1.14d) in android/app/build.gradle")
    endif()
endif()

set(_d2_source_commit_def "${D2_SOURCE_COMMIT}")
if(NOT _d2_source_commit_def)
    find_package(Git QUIET)
    if(GIT_FOUND)
        execute_process(COMMAND "${GIT_EXECUTABLE}" --no-optional-locks -C "${CMAKE_SOURCE_DIR}" rev-parse --short=12 HEAD
            OUTPUT_VARIABLE _d2_git_short OUTPUT_STRIP_TRAILING_WHITESPACE RESULT_VARIABLE _d2_git_short_res)
        if(_d2_git_short_res EQUAL 0 AND _d2_git_short)
            set(_d2_source_commit_def "${_d2_git_short}")
        endif()
    endif()
endif()
if(NOT _d2_source_commit_def)
    set(_d2_source_commit_def "unknown")
else()
    string(LENGTH "${_d2_source_commit_def}" _d2_commit_len)
    if(_d2_commit_len GREATER 12)
        string(SUBSTRING "${_d2_source_commit_def}" 0 12 _d2_source_commit_def)
    endif()
endif()

add_compile_definitions(
    "D2_APP_NAME=\"${D2_APP_NAME}\""
    "D2_APP_ID=\"${D2_APP_ID}\""
    "D2_APP_VERSION=\"${D2_APP_VERSION}\""
    "D2_SOURCE_COMMIT=\"${_d2_source_commit_def}\""
    "D2_SOURCE_URL=\"${D2_SOURCE_URL}\""
    "D2_HAS_VALID_SOURCE_URL=${_d2_has_valid_source_url}"
    "D2_REALM_HOST=\"${D2_REALM_HOST}\""
    "D2_REALM_TRUST=\"${D2_REALM_TRUST}\""
)
if(D2_RELEASE_BUILD)
    add_compile_definitions(D2_RELEASE_BUILD=1)
endif()
