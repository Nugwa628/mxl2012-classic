#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
set -euo pipefail

ALLOW_STUB=0
ARGS=()
for arg in "$@"; do
    case "${arg}" in
        --allow-stub) ALLOW_STUB=1 ;;
        -h|--help)
            echo "Usage: $0 [--allow-stub] BUILD_DIR OUT_DIR" >&2
            exit 0
            ;;
        *) ARGS+=("${arg}") ;;
    esac
done

if [[ ${#ARGS[@]} -ne 2 ]]; then
    echo "Usage: $0 [--allow-stub] BUILD_DIR OUT_DIR" >&2
    exit 1
fi

BUILD_DIR="$(realpath "${ARGS[0]}")"
OUT_DIR="${ARGS[1]}"
SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "${SCRIPT_DIR}/.." && pwd)"

IDENTITY_FILE="${REPO_ROOT}/android/app-identity.properties"
APP_NAME="$(awk -F= '/^app\.displayName=/{print $2}' "${IDENTITY_FILE}")"
if [[ -z "${APP_NAME}" ]]; then
    echo "ERROR: could not read app.displayName from ${IDENTITY_FILE}" >&2
    exit 1
fi

BIN_SRC="${BUILD_DIR}/diablo2"
if [[ ! -x "${BIN_SRC}" ]]; then
    echo "ERROR: executable not found: ${BIN_SRC}" >&2
    exit 1
fi

SDL3_SRC=""
if [[ -f "${BUILD_DIR}/libSDL3.so.0" ]]; then
    SDL3_SRC="$(realpath "${BUILD_DIR}/libSDL3.so.0")"
else
    LDD_SDL="$(ldd "${BIN_SRC}" 2>/dev/null | awk '$1 == "libSDL3.so.0" && $2 == "=>" && $3 != "not" {print $3; exit}' || true)"
    if [[ -n "${LDD_SDL}" && -f "${LDD_SDL}" ]]; then
        SDL3_SRC="$(realpath "${LDD_SDL}")"
    elif [[ -f "${BUILD_DIR}/CMakeCache.txt" ]]; then
        CACHE_SDL_DIR="$(awk -F= '/^SDL3_DIR:PATH=/{print $2; exit}' "${BUILD_DIR}/CMakeCache.txt" || true)"
        if [[ -n "${CACHE_SDL_DIR}" && -f "${CACHE_SDL_DIR}/../../libSDL3.so.0" ]]; then
            SDL3_SRC="$(realpath "${CACHE_SDL_DIR}/../../libSDL3.so.0")"
        fi
    fi
fi
if [[ -z "${SDL3_SRC}" || ! -f "${SDL3_SRC}" ]]; then
    echo "ERROR: libSDL3.so.0 not found beside ${BIN_SRC} or via ldd/CMakeCache" >&2
    exit 1
fi

STAGE="$(mktemp -d)"
trap 'rm -rf "${STAGE}"' EXIT

cp -L "${BIN_SRC}" "${STAGE}/diablo2"
chmod 0755 "${STAGE}/diablo2"
strip --strip-all "${STAGE}/diablo2"

cp -L "${SDL3_SRC}" "${STAGE}/libSDL3.so.0"
chmod 0644 "${STAGE}/libSDL3.so.0"
strip --strip-unneeded "${STAGE}/libSDL3.so.0" 2>/dev/null || true

cp "${REPO_ROOT}/LICENSE" "${STAGE}/LICENSE"
cp "${REPO_ROOT}/LICENSE-GPL-3.0.txt" "${STAGE}/LICENSE-GPL-3.0.txt"
cp "${REPO_ROOT}/NOTICE" "${STAGE}/NOTICE"
cp "${REPO_ROOT}/THIRD_PARTY_LICENSES.txt" "${STAGE}/THIRD_PARTY_LICENSES.txt"
cp "${REPO_ROOT}/desktop/README-linux.txt" "${STAGE}/README-linux.txt"

IS_STUB=0
if grep -aFq "stub: a scripted realm" "${STAGE}/diablo2"; then
    IS_STUB=1
    if [[ "${ALLOW_STUB}" -ne 1 ]]; then
        echo "ERROR: refusing to pack stub binary containing 'stub: a scripted realm' (pass --allow-stub for test zips)" >&2
        exit 1
    fi
fi

KIND="$("${REPO_ROOT}/desktop/source-offer.sh" "${BUILD_DIR}" "${STAGE}/diablo2" "${STAGE}/SOURCE_OFFER.txt" "${ALLOW_STUB}")"

if [[ "${KIND}" == release ]]; then
    "${REPO_ROOT}/tools/check-no-dev-overlay.sh" "${STAGE}/diablo2" || exit 1
fi

if grep -aFq "The Wi-Fi game was closed because you were away." "${STAGE}/diablo2"; then
    echo "ERROR: refusing to pack diablo2 built with Wi-Fi play (configure without -DD2_MBEDTLS_DIR)" >&2
    exit 1
fi

# Reject private paths of the build machine in the stripped binary or bundled SDL library.
PRIVATE_PATTERNS=("/home/" "/d2work" "/storage/" "/mnt/" "/media/" "/root/")
if [[ -n "${HOME:-}" && "${HOME}" != "/" ]]; then
    PRIVATE_PATTERNS+=("${HOME}")
fi
if [[ -n "${REPO_ROOT}" && "${REPO_ROOT}" != "/" ]]; then
    PRIVATE_PATTERNS+=("${REPO_ROOT}")
fi
if [[ -n "${BUILD_DIR}" && "${BUILD_DIR}" != "/" ]]; then
    PRIVATE_PATTERNS+=("${BUILD_DIR}")
fi
for pat in "${PRIVATE_PATTERNS[@]}"; do
    if grep -aFq "${pat}" "${STAGE}/diablo2"; then
        echo "ERROR: refusing to pack diablo2 containing private path '${pat}'" >&2
        exit 1
    fi
    if grep -aFq "${pat}" "${STAGE}/libSDL3.so.0"; then
        echo "ERROR: refusing to pack libSDL3.so.0 containing private path '${pat}'" >&2
        exit 1
    fi
done
BUILD_USER="$(id -un 2>/dev/null || printf '%s' "${USER:-}")"
if [[ -n "${BUILD_USER}" ]]; then
    USER_REGEX="$(printf '%s' "${BUILD_USER}" | sed 's/[][\.^$*+?(){}|\\/]/\\&/g')"
    USER_PATH_RE="/[A-Za-z0-9._-]+/${USER_REGEX}/"
    for bin in "${STAGE}/diablo2" "${STAGE}/libSDL3.so.0"; do
        if grep -aEq "${USER_PATH_RE}" "${bin}"; then
            echo "ERROR: refusing to pack $(basename "${bin}") containing build-user path matching '${USER_PATH_RE}'" >&2
            exit 1
        fi
    done
fi

RUNPATH="$(readelf -d "${STAGE}/diablo2" | awk '/\((RPATH|RUNPATH)\)/{print $NF}' | tr -d '[]' || true)"
if [[ -n "${RUNPATH}" && "${RUNPATH}" != '$ORIGIN' ]]; then
    echo "ERROR: refusing to pack diablo2 with non-\$ORIGIN RPATH/RUNPATH: ${RUNPATH}" >&2
    exit 1
fi

# Verify ldd resolves libSDL3.so.0 from $ORIGIN and only uses the short allowed baseline list.
ALLOWED_LIBS="^(linux-vdso\.so\.1|ld-linux-x86-64\.so\.2|libc\.so\.6|libm\.so\.6|libdl\.so\.2|libpthread\.so\.0|librt\.so\.1|libstdc\+\+\.so\.6|libgcc_s\.so\.1|libGL\.so\.1|libGLU\.so\.1|libGLX\.so\.0|libGLdispatch\.so\.0|libOpenGL\.so\.0|libX11\.so\.6|libxcb\.so\.1|libXau\.so\.6|libXdmcp\.so\.6|libXext\.so\.6|libbsd\.so\.0|libmd\.so\.0|libSDL3\.so\.0)$"

check_ldd() {
    local target="$1"
    local require_local_sdl="$2"
    local out
    out="$(env -u LD_LIBRARY_PATH ldd "${target}")"
    if grep -q "not found" <<< "${out}"; then
        echo "ERROR: unresolved shared library in ${target}:" >&2
        echo "${out}" >&2
        exit 1
    fi
    if [[ "${require_local_sdl}" -eq 1 ]]; then
        local sdl_resolved
        sdl_resolved="$(awk '$1 == "libSDL3.so.0" && $2 == "=>" {print $3; exit}' <<< "${out}")"
        if [[ "${sdl_resolved}" != "${STAGE}/libSDL3.so.0" ]]; then
            echo "ERROR: libSDL3.so.0 resolved to '${sdl_resolved}' instead of '${STAGE}/libSDL3.so.0'" >&2
            exit 1
        fi
    fi
    while IFS= read -r line; do
        [[ -z "${line}" ]] && continue
        local lib
        lib="$(awk '{print $1}' <<< "${line}")"
        lib="$(basename "${lib}")"
        if [[ ! "${lib}" =~ ${ALLOWED_LIBS} ]]; then
            echo "ERROR: disallowed library '${lib}' in ${target} (line: ${line})" >&2
            exit 1
        fi
    done <<< "${out}"
}

check_ldd "${STAGE}/diablo2" 1
check_ldd "${STAGE}/libSDL3.so.0" 0

mkdir -p "${OUT_DIR}"
if [[ "${IS_STUB}" -eq 1 ]]; then
    ZIP_NAME="${APP_NAME}-stub-linux-x86_64.zip"
elif [[ "${KIND}" != release ]]; then
    ZIP_NAME="${APP_NAME}-test-linux-x86_64.zip"
else
    ZIP_NAME="${APP_NAME}-linux-x86_64.zip"
fi
OUT_ZIP="$(realpath "${OUT_DIR}")/${ZIP_NAME}"
rm -f "${OUT_ZIP}"

(cd "${STAGE}" && zip -q -9 "${OUT_ZIP}" diablo2 libSDL3.so.0 LICENSE LICENSE-GPL-3.0.txt NOTICE THIRD_PARTY_LICENSES.txt SOURCE_OFFER.txt README-linux.txt)

python3 -B "${REPO_ROOT}/tools/check-quarantine.py" "${OUT_ZIP}" || { rm -f "${OUT_ZIP}"; exit 1; }

ZIP_BYTES="$(wc -c < "${OUT_ZIP}" | tr -d '[:space:]')"
echo "Packed ${OUT_ZIP} (${ZIP_BYTES} bytes)"
