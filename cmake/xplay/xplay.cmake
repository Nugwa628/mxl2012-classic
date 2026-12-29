# SPDX-License-Identifier: AGPL-3.0-or-later
# The realm library behind xplay/include/d2_xplay_client.h (contracts/ABI.md, section 8). Included after every program is defined.
#   d2_xplay              the target; every program that holds the game's code (d2_modern_objs, d2_save_load_objs) links it
#   -DD2_XPLAY=stub       the scripted library (xplay/stub), no network. The default until the real one is there; never for a release.
#   -DD2_XPLAY=rust       xplay/ffi, built by cargo. D2_XPLAY_CARGO: the command, with its toolchain.
include_guard(GLOBAL)

set(D2_XPLAY stub CACHE STRING "The realm library: stub (scripted, for tests) or rust")
set_property(CACHE D2_XPLAY PROPERTY STRINGS stub rust)
find_package(Threads REQUIRED)

if(D2_XPLAY STREQUAL "stub")
    set(_stub "${CMAKE_SOURCE_DIR}/xplay/stub")
    add_library(d2_xplay STATIC EXCLUDE_FROM_ALL
        "${_stub}/realm.cpp" "${_stub}/script.cpp" "${_stub}/stub.cpp" "${_stub}/world.cpp")
    target_include_directories(d2_xplay PUBLIC "${CMAKE_SOURCE_DIR}")
    target_link_libraries(d2_xplay PUBLIC Threads::Threads)
    set_target_properties(d2_xplay PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON POSITION_INDEPENDENT_CODE ON CXX_VISIBILITY_PRESET hidden)
    if(COMMAND d2_add_test)
        foreach(_part stub world)
            add_executable(d2_xplay_${_part}_test EXCLUDE_FROM_ALL "${_stub}/${_part}_test.cpp")
            set_target_properties(d2_xplay_${_part}_test PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
            target_link_libraries(d2_xplay_${_part}_test PRIVATE d2_xplay)
            d2_add_test(d2_xplay_${_part}_test d2_xplay_${_part}_test)
        endforeach()
    endif()
elseif(D2_XPLAY STREQUAL "rust")
    set(D2_XPLAY_CARGO "cargo;+1.99.1" CACHE STRING "cargo and its first arguments, a list")
    if(ANDROID)
        set(_triple_arm64-v8a aarch64-linux-android)
        set(_triple_x86_64 x86_64-linux-android)
        set(_triple "${_triple_${ANDROID_ABI}}")
        set(_system log)
    elseif(WIN32)
        if(MSVC)
            set(_triple x86_64-pc-windows-msvc)
        else()
            set(_triple x86_64-pc-windows-gnu)
        endif()
        set(_system ws2_32 bcrypt crypt32 userenv ntdll advapi32)
    elseif(APPLE)
        set(_triple aarch64-apple-darwin)
    else()
        set(_triple "${CMAKE_SYSTEM_PROCESSOR}-unknown-linux-gnu")
    endif()
    set(D2_XPLAY_RUST_TARGET "${_triple}" CACHE STRING "The Rust target of the realm library")
    if(NOT D2_XPLAY_RUST_TARGET)
        message(FATAL_ERROR "xplay: no Rust target for this platform; set D2_XPLAY_RUST_TARGET")
    endif()
    set(_target_dir "${CMAKE_BINARY_DIR}/xplay")
    set(_lib "${_target_dir}/${D2_XPLAY_RUST_TARGET}/release/${CMAKE_STATIC_LIBRARY_PREFIX}d2_xplay_client${CMAKE_STATIC_LIBRARY_SUFFIX}")
    # C and assembler inside the crates (ring) take the compiler that builds the game.
    string(REPLACE "-" "_" _cc_key "${D2_XPLAY_RUST_TARGET}")
    set(_env "CARGO_TARGET_DIR=${_target_dir}")
    if(ANDROID)
        list(APPEND _env "CC_${_cc_key}=${CMAKE_C_COMPILER}" "AR_${_cc_key}=${CMAKE_AR}"
            "CFLAGS_${_cc_key}=--target=${CMAKE_C_COMPILER_TARGET}")
    endif()
    if(WIN32 AND NOT MSVC)
        # A DLL beside the program: Rust's and zig's own runtime parts would meet twice in one file. cargo-zigbuild links it.
        set(_verb zigbuild --lib)
        set(_dll "${_target_dir}/${D2_XPLAY_RUST_TARGET}/release/d2_xplay_client.dll")
        set(_lib "${_target_dir}/${D2_XPLAY_RUST_TARGET}/release/libd2_xplay_client.dll.a")
    else()
        set(_verb rustc --crate-type staticlib)
    endif()
    add_custom_target(d2_xplay_cargo
        COMMAND "${CMAKE_COMMAND}" -E env ${_env} ${D2_XPLAY_CARGO} ${_verb} --release --locked -p xplay-ffi
            --target "${D2_XPLAY_RUST_TARGET}"
        WORKING_DIRECTORY "${CMAKE_SOURCE_DIR}/xplay"
        BYPRODUCTS "${_lib}"
        COMMENT "The realm library for ${D2_XPLAY_RUST_TARGET}"
        USES_TERMINAL VERBATIM)
    add_library(d2_xplay INTERFACE)
    add_dependencies(d2_xplay d2_xplay_cargo)
    target_include_directories(d2_xplay INTERFACE "${CMAKE_SOURCE_DIR}")
    if(_dll)
        target_compile_definitions(d2_xplay INTERFACE XP_DLL)
    endif()
    target_link_libraries(d2_xplay INTERFACE "${_lib}" Threads::Threads ${CMAKE_DL_LIBS} ${_system})
    if(NOT WIN32 AND NOT APPLE)
        # The game exports its own symbols; the library's stay inside.
        target_link_options(d2_xplay INTERFACE "LINKER:--exclude-libs,libd2_xplay_client.a")
    endif()
else()
    message(FATAL_ERROR "D2_XPLAY is stub or rust, not '${D2_XPLAY}'")
endif()

get_property(_targets DIRECTORY "${CMAKE_SOURCE_DIR}" PROPERTY BUILDSYSTEM_TARGETS)
foreach(_t IN LISTS _targets)
    get_target_property(_type ${_t} TYPE)
    if(_type STREQUAL "EXECUTABLE" OR _type STREQUAL "SHARED_LIBRARY")
        get_target_property(_sources ${_t} SOURCES)
        if("${_sources}" MATCHES "TARGET_OBJECTS:(d2_modern_objs|d2_save_load_objs)>")
            target_link_libraries(${_t} PRIVATE d2_xplay)
            if(_dll)
                add_custom_command(TARGET ${_t} POST_BUILD
                    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${_dll}" "$<TARGET_FILE_DIR:${_t}>" VERBATIM)
            endif()
        endif()
    endif()
endforeach()
