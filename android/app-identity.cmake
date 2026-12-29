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
foreach(_line IN LISTS _d2_identity_lines)
    if(_line MATCHES "^app\\.displayName=(.+)$")
        set(D2_APP_NAME "${CMAKE_MATCH_1}")
    elseif(_line MATCHES "^app\\.applicationId=(.+)$")
        set(D2_APP_ID "${CMAKE_MATCH_1}")
    endif()
endforeach()
if(NOT D2_APP_NAME OR NOT D2_APP_ID)
    message(FATAL_ERROR "${_d2_identity_file}: must define app.displayName and app.applicationId")
endif()

add_compile_definitions(
    "D2_APP_NAME=\"${D2_APP_NAME}\""
    "D2_APP_ID=\"${D2_APP_ID}\""
)
