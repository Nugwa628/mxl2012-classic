#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "${SCRIPT_DIR}/.." && pwd)"

ANDROID_SDK_ROOT="${ANDROID_SDK_ROOT:-/storage/android-sdk}"
NDK_VERSION="${NDK_VERSION:-27.2.12479018}"
NDK_DIR="${ANDROID_SDK_ROOT}/ndk/${NDK_VERSION}"
ANDROID_PLATFORM="${ANDROID_PLATFORM:-android-26}"
# Debug avoids Bionic _FORTIFY_SOURCE=2 aborts on decompiled string ops.
BUILD_TYPE="${BUILD_TYPE:-Debug}"
D2_XPLAY="${D2_XPLAY:-rust}"
ABIS=("arm64-v8a" "x86_64")

usage() {
    cat <<'EOF'
Usage: build-apk.sh [--xplay=rust|stub] [--offline] [--apk-only] [-h|--help]

Build native Android libraries (arm64-v8a, x86_64) including the realm library
(Rust staticlib by default, or the C++ stub), stage jniLibs, and assemble the debug APK
(signed with the debug key only).
D2_MBEDTLS_DIR names the folder android/get-mbedtls.sh made; without it, the APK has no Wi-Fi play.

Options:
  --xplay=MODE  Realm library backend: rust (default) or stub
  --offline     Pass CARGO_NET_OFFLINE=true without fetching crates first
  --apk-only    Skip native CMake/Rust build and jniLibs staging; run Gradle only
  -h, --help    Show this help message and exit
EOF
}

APK_ONLY=0
OFFLINE="${CARGO_NET_OFFLINE:-0}"
while [[ $# -gt 0 ]]; do
    case "$1" in
        --apk-only)
            APK_ONLY=1
            shift
            ;;
        --xplay=*)
            D2_XPLAY="${1#*=}"
            shift
            ;;
        --offline)
            OFFLINE=1
            shift
            ;;
        -h|--help)
            usage
            exit 0
            ;;
        *)
            echo "Error: unknown argument: $1" >&2
            usage >&2
            exit 1
            ;;
    esac
done

if [[ "${D2_XPLAY}" != "rust" && "${D2_XPLAY}" != "stub" ]]; then
    echo "Error: --xplay must be 'rust' or 'stub', got '${D2_XPLAY}'" >&2
    exit 1
fi

LOCAL_PROPERTIES="${SCRIPT_DIR}/local.properties"
EXPECTED_LOCAL_PROPERTIES="sdk.dir=${ANDROID_SDK_ROOT}"
if [[ ! -f "${LOCAL_PROPERTIES}" ]] || ! printf '%s\n' "${EXPECTED_LOCAL_PROPERTIES}" | cmp -s - "${LOCAL_PROPERTIES}"; then
    printf '%s\n' "${EXPECTED_LOCAL_PROPERTIES}" > "${LOCAL_PROPERTIES}"
fi

if [[ "${APK_ONLY}" -eq 0 ]]; then
    TOOLCHAIN_FILE="${NDK_DIR}/build/cmake/android.toolchain.cmake"
    if [[ ! -f "${TOOLCHAIN_FILE}" ]]; then
        echo "Error: NDK toolchain file not found: ${TOOLCHAIN_FILE}" >&2
        exit 1
    fi

    # Never leak host C/C++ flags into NDK CMake or Rust cc-rs builds (e.g. ring).
    unset CFLAGS CXXFLAGS CPPFLAGS

    # Offline after the first fetch: fetch once when online, then lock Cargo offline for all ABIs.
    if [[ "${D2_XPLAY}" == "rust" ]]; then
        if [[ "${OFFLINE}" != "1" && "${OFFLINE}" != "true" ]]; then
            cargo +1.99.1 fetch --locked --manifest-path "${REPO_ROOT}/xplay/Cargo.toml"
        fi
        export CARGO_NET_OFFLINE=true
    fi

    CCACHE_ARGS=()
    if command -v ccache >/dev/null 2>&1; then
        CCACHE_ARGS=(
            -DCMAKE_C_COMPILER_LAUNCHER=ccache
            -DCMAKE_CXX_COMPILER_LAUNCHER=ccache
        )
    fi

    JOBS="${CMAKE_BUILD_PARALLEL_LEVEL:-$(nproc)}"

    for ABI in "${ABIS[@]}"; do
        BUILD_DIR="${REPO_ROOT}/build-android-${D2_XPLAY}-${ABI}"
        SDL3_PREFIX="${ANDROID_SDK_ROOT}/sdl3-install/${ABI}"
        SDL3_DIR="${SDL3_PREFIX}/lib/cmake/SDL3"

        if [[ ! -d "${SDL3_DIR}" ]]; then
            echo "Error: SDL3 CMake directory not found for ${ABI}: ${SDL3_DIR}" >&2
            exit 1
        fi
        if [[ ! -f "${SDL3_PREFIX}/lib/libSDL3.so" ]]; then
            echo "Error: libSDL3.so not found for ${ABI}: ${SDL3_PREFIX}/lib/libSDL3.so" >&2
            exit 1
        fi

        cmake -S "${REPO_ROOT}" -B "${BUILD_DIR}" \
            -G Ninja \
            -DCMAKE_TOOLCHAIN_FILE="${TOOLCHAIN_FILE}" \
            -DANDROID_ABI="${ABI}" \
            -DANDROID_PLATFORM="${ANDROID_PLATFORM}" \
            -DANDROID_STL=c++_static \
            -DCMAKE_BUILD_TYPE="${BUILD_TYPE}" \
            -DD2_XPLAY="${D2_XPLAY}" \
            -DSDL3_DIR="${SDL3_DIR}" \
            -DD2_MBEDTLS_DIR="${D2_MBEDTLS_DIR:-}" \
            -DD2_SOURCE_URL="${D2_SOURCE_URL:-}" \
            ${CCACHE_ARGS[@]+"${CCACHE_ARGS[@]}"}

        # d2_modern is EXCLUDE_FROM_ALL and outputs libmain.so.
        cmake --build "${BUILD_DIR}" --target d2_modern -j"${JOBS}"

        if [[ ! -f "${BUILD_DIR}/libmain.so" ]]; then
            echo "Error: built native library not found for ${ABI}: ${BUILD_DIR}/libmain.so" >&2
            exit 1
        fi

        JNILIBS_DIR="${SCRIPT_DIR}/app/src/main/jniLibs/${ABI}"
        mkdir -p "${JNILIBS_DIR}"
        cp -f "${SDL3_PREFIX}/lib/libSDL3.so" "${JNILIBS_DIR}/libSDL3.so"
        cp -f "${BUILD_DIR}/libmain.so" "${JNILIBS_DIR}/libmain.so"
    done
fi

GRADLE_ARGS=(--no-daemon --console=plain)
if [[ -n "${D2_SOURCE_URL:-}" ]]; then
    GRADLE_ARGS+=(-P "D2_SOURCE_URL=${D2_SOURCE_URL}")
fi
(cd "${SCRIPT_DIR}" && export ANDROID_HOME="${ANDROID_SDK_ROOT}" ANDROID_SDK_ROOT="${ANDROID_SDK_ROOT}" && ./gradlew "${GRADLE_ARGS[@]}" assembleDebug </dev/null)

APK_PATH="${SCRIPT_DIR}/app/build/outputs/apk/debug/app-debug.apk"
if [[ ! -f "${APK_PATH}" ]]; then
    echo "Error: expected APK not found: ${APK_PATH}" >&2
    exit 1
fi

APK_SIZE="$(du -h "${APK_PATH}" | cut -f1)"
APK_BYTES="$(wc -c < "${APK_PATH}" | tr -d '[:space:]')"
echo "APK built (xplay=${D2_XPLAY}): ${APK_PATH} (${APK_SIZE}, ${APK_BYTES} bytes)"
if [[ "${APK_ONLY}" -eq 0 && -z "${D2_MBEDTLS_DIR:-}" ]]; then
    echo "NOTE: this APK has no Wi-Fi play, because D2_MBEDTLS_DIR is not set (see android/get-mbedtls.sh)."
fi
