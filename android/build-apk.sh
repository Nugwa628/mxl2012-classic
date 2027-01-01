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
Usage: build-apk.sh [--release] [--xplay=rust|stub] [--offline] [--apk-only] [-h|--help]

Build native Android libraries (arm64-v8a, x86_64) including the realm library
(Rust staticlib by default, or the C++ stub), stage jniLibs, and assemble the APK.
D2_MBEDTLS_DIR names the folder android/get-mbedtls.sh made; without it, the APK has no Wi-Fi play.

Options:
  --release     Build a guarded, non-debuggable release APK. Requires:
                  - --xplay=rust (never stub)
                  - D2_SOURCE_URL (public https:// AGPL Corresponding Source URL)
                  - D2_SOURCE_COMMIT (git rev-parse HEAD; no uncommitted changes)
                  - D2_REALM_HOST (non-loopback realm hostname)
                  - D2_REALM_TRUST (non-zero 64-hex SHA-256 fingerprint)
                  - D2_RELEASE_KEYSTORE, D2_RELEASE_KEY_ALIAS, and
                    D2_RELEASE_STORE_PASSWORD (or _FILE) + D2_RELEASE_KEY_PASSWORD (or _FILE)
                    (never D2Pocket's key or debug.keystore; never auto-generated)
  --xplay=MODE  Realm library backend: rust (default) or stub
  --offline     Pass CARGO_NET_OFFLINE=true without fetching crates first
  --apk-only    Skip native CMake/Rust build and jniLibs staging; run Gradle only (never with --release)
  -h, --help    Show this help message and exit
EOF
}

APK_ONLY=0
RELEASE=0
OFFLINE="${CARGO_NET_OFFLINE:-0}"
while [[ $# -gt 0 ]]; do
    case "$1" in
        --release)
            RELEASE=1
            shift
            ;;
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

if [[ "${RELEASE}" -eq 1 && "${APK_ONLY}" -eq 1 ]]; then
    echo "Error: --release refuses --apk-only (it would package native libraries of an earlier build)" >&2
    exit 1
fi

read_secret_var() {
    local val_var="$1" file_var="$2"
    local val="${!val_var:-}" file="${!file_var:-}"
    if [[ -n "${val}" ]]; then
        printf '%s' "${val}"
        return 0
    fi
    if [[ -n "${file}" && -f "${file}" ]]; then
        tr -d '\r\n' < "${file}"
        return 0
    fi
    return 1
}

if [[ "${RELEASE}" -eq 1 ]]; then
    if [[ "${D2_XPLAY}" != "rust" ]]; then
        echo "Error: --release requires --xplay=rust (refusing to package C++ stub)" >&2
        exit 1
    fi
    if [[ -z "${D2_SOURCE_URL:-}" ]] || [[ ! "${D2_SOURCE_URL}" =~ ^https?://[^[:space:]]+$ ]]; then
        echo "Error: --release requires D2_SOURCE_URL=https://... (AGPL Corresponding Source URL)" >&2
        exit 1
    fi
    if grep -qiE 'unconfigured|localhost|127\.0\.0\.1|::1|todo|placeholder' <<< "${D2_SOURCE_URL}"; then
        echo "Error: --release refused placeholder/loopback D2_SOURCE_URL: ${D2_SOURCE_URL}" >&2
        exit 1
    fi
    HEAD_SHA="$(git --no-optional-locks -C "${REPO_ROOT}" rev-parse HEAD)"
    if [[ "${D2_SOURCE_COMMIT:-}" != "${HEAD_SHA}" ]]; then
        echo "Error: --release requires D2_SOURCE_COMMIT=${HEAD_SHA} (HEAD), got '${D2_SOURCE_COMMIT:-}'" >&2
        exit 1
    fi
    TREE_CHANGES="$(git --no-optional-locks -C "${REPO_ROOT}" status --porcelain)"
    if [[ -n "${TREE_CHANGES}" ]]; then
        echo "Error: --release refuses a tree with uncommitted changes" >&2
        exit 1
    fi
    if [[ -z "${D2_REALM_HOST:-}" ]] || [[ "${D2_REALM_HOST}" =~ [[:space:]\;] ]] || \
       grep -qiE '^(localhost|127\.0\.0\.1|::1|\[::1\]|0\.0\.0\.0)(:[0-9]+)?$|unconfigured|todo|placeholder' <<< "${D2_REALM_HOST}"; then
        echo "Error: --release requires a non-loopback, non-placeholder D2_REALM_HOST" >&2
        exit 1
    fi
    if [[ -z "${D2_REALM_TRUST:-}" ]] || [[ ! "${D2_REALM_TRUST}" =~ ^[0-9a-fA-F]{64}$ ]] || [[ "${D2_REALM_TRUST}" =~ ^0+$ ]]; then
        echo "Error: --release requires a non-zero 64-hex SHA-256 fingerprint in D2_REALM_TRUST" >&2
        exit 1
    fi
    if [[ -z "${D2_RELEASE_KEYSTORE:-}" ]]; then
        echo "Error: --release requires D2_RELEASE_KEYSTORE (path to signing keystore; never auto-generated and never D2Pocket's key)" >&2
        exit 1
    fi
    if [[ ! -f "${D2_RELEASE_KEYSTORE}" ]]; then
        echo "Error: --release keystore not found: ${D2_RELEASE_KEYSTORE}" >&2
        exit 1
    fi
    KS_REAL="$(realpath -m "${D2_RELEASE_KEYSTORE}")"
    KS_LOWER="${KS_REAL,,}"
    if [[ "${KS_LOWER}" == *"debug.keystore"* || "${KS_LOWER}" == *"/.android/"* || "${KS_LOWER}" == *"d2pocket"* ]]; then
        echo "Error: --release refused forbidden keystore path (debug or D2Pocket signing folder): ${D2_RELEASE_KEYSTORE}" >&2
        exit 1
    fi
    if [[ -n "${D2POCKET_SIGNING:-}" ]]; then
        D2P_REAL="$(realpath -m "${D2POCKET_SIGNING}")"
        if [[ "${KS_REAL}" == "${D2P_REAL}" || "${KS_REAL}" == "${D2P_REAL}"/* ]]; then
            echo "Error: --release refused keystore inside D2POCKET_SIGNING: ${D2_RELEASE_KEYSTORE}" >&2
            exit 1
        fi
    fi
    if [[ -z "${D2_RELEASE_KEY_ALIAS:-}" ]]; then
        echo "Error: --release requires D2_RELEASE_KEY_ALIAS" >&2
        exit 1
    fi
    if ! read_secret_var D2_RELEASE_STORE_PASSWORD D2_RELEASE_STORE_PASSWORD_FILE >/dev/null; then
        echo "Error: --release requires D2_RELEASE_STORE_PASSWORD or D2_RELEASE_STORE_PASSWORD_FILE" >&2
        exit 1
    fi
    if ! read_secret_var D2_RELEASE_KEY_PASSWORD D2_RELEASE_KEY_PASSWORD_FILE >/dev/null; then
        echo "Error: --release requires D2_RELEASE_KEY_PASSWORD or D2_RELEASE_KEY_PASSWORD_FILE" >&2
        exit 1
    fi
fi

if [[ "${RELEASE}" -eq 0 ]]; then
    unset D2_SOURCE_COMMIT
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
            -DD2_SOURCE_COMMIT="${D2_SOURCE_COMMIT:-}" \
            -DD2_RELEASE_BUILD="$([[ "${RELEASE}" -eq 1 ]] && echo ON || echo OFF)" \
            -DD2_REALM_HOST="${D2_REALM_HOST:-}" \
            -DD2_REALM_TRUST="${D2_REALM_TRUST:-}" \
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
if [[ "${RELEASE}" -eq 1 ]]; then
    GRADLE_TASK="assembleRelease"
    GRADLE_ARGS+=(
        -P "D2_RELEASE_BUILD=1"
        -P "D2_SOURCE_COMMIT=${D2_SOURCE_COMMIT}"
        -P "D2_REALM_HOST=${D2_REALM_HOST}"
        -P "D2_REALM_TRUST=${D2_REALM_TRUST}"
        -P "D2_RELEASE_KEYSTORE=${D2_RELEASE_KEYSTORE}"
        -P "D2_RELEASE_KEY_ALIAS=${D2_RELEASE_KEY_ALIAS}"
    )
    APK_PATH="${SCRIPT_DIR}/app/build/outputs/apk/release/app-release.apk"
else
    GRADLE_TASK="assembleDebug"
    APK_PATH="${SCRIPT_DIR}/app/build/outputs/apk/debug/app-debug.apk"
fi
(cd "${SCRIPT_DIR}" && export ANDROID_HOME="${ANDROID_SDK_ROOT}" ANDROID_SDK_ROOT="${ANDROID_SDK_ROOT}" && ./gradlew "${GRADLE_ARGS[@]}" "${GRADLE_TASK}" </dev/null)

if [[ ! -f "${APK_PATH}" ]]; then
    echo "Error: expected APK not found: ${APK_PATH}" >&2
    exit 1
fi

APK_SIZE="$(du -h "${APK_PATH}" | cut -f1)"
APK_BYTES="$(wc -c < "${APK_PATH}" | tr -d '[:space:]')"
echo "APK built (mode=$([[ "${RELEASE}" -eq 1 ]] && echo release || echo debug), xplay=${D2_XPLAY}): ${APK_PATH} (${APK_SIZE}, ${APK_BYTES} bytes)"
if [[ "${APK_ONLY}" -eq 0 && -z "${D2_MBEDTLS_DIR:-}" ]]; then
    echo "NOTE: this APK has no Wi-Fi play, because D2_MBEDTLS_DIR is not set (see android/get-mbedtls.sh)."
fi
