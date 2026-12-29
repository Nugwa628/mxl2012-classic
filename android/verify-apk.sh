#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Gate checks for the built mxl2012-pocket APK:
#   aapt2 (identity, manifest, shortcuts, tagger), zipalign (-P 16), readelf (16 KB PT_LOAD + hidden Rust symbols),
#   bundled AGPL legal assets, debug-key-only signature, and zero game content.
set -euo pipefail

if [[ $# -lt 1 ]]; then
    echo "Usage: $0 <path-to-apk> [--expect-rust]" >&2
    exit 1
fi

APK="$1"
EXPECT_RUST=0
if [[ "${2:-}" == "--expect-rust" ]]; then
    EXPECT_RUST=1
fi

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "${SCRIPT_DIR}/.." && pwd)"
ANDROID_SDK_ROOT="${ANDROID_SDK_ROOT:-/storage/android-sdk}"
BUILD_TOOLS="${ANDROID_SDK_ROOT}/build-tools/35.0.0"
AAPT2="${BUILD_TOOLS}/aapt2"
ZIPALIGN="${BUILD_TOOLS}/zipalign"
APKSIGNER="${BUILD_TOOLS}/apksigner"
READELF="${READELF:-readelf}"

IDENTITY_FILE="${SCRIPT_DIR}/app-identity.properties"
APP_NAME="$(awk -F= '/^app\.displayName=/{print $2}' "${IDENTITY_FILE}")"
APP_ID="$(awk -F= '/^app\.applicationId=/{print $2}' "${IDENTITY_FILE}")"

[[ -f "${APK}" ]] || { echo "FAIL: APK not found: ${APK}" >&2; exit 1; }

PASS=0
FAIL=0
ok() { echo "PASS: $*"; PASS=$((PASS + 1)); }
bad() { echo "FAIL: $*" >&2; FAIL=$((FAIL + 1)); }

APK_BYTES="$(wc -c < "${APK}" | tr -d '[:space:]')"
APK_MB="$(awk "BEGIN { printf \"%.2f\", ${APK_BYTES} / 1048576 }")"
echo "=== Verifying ${APK} (${APK_MB} MiB, ${APK_BYTES} bytes) ==="

BADGING="$("${AAPT2}" dump badging "${APK}")"
if grep -q "package: name='${APP_ID}'" <<< "${BADGING}"; then
    ok "aapt2 package name is ${APP_ID}"
else
    bad "aapt2 package name mismatch (expected ${APP_ID})"
fi

if grep -q "application-label:'${APP_NAME}'" <<< "${BADGING}"; then
    ok "aapt2 application-label is ${APP_NAME}"
else
    bad "aapt2 application-label mismatch (expected ${APP_NAME})"
fi

if grep -q "launchable-activity: name='com.d2pocket.app.D2PocketActivity'" <<< "${BADGING}"; then
    ok "aapt2 launchable-activity keeps com.d2pocket.app.D2PocketActivity"
else
    bad "aapt2 launchable-activity missing or renamed"
fi

MANIFEST="$("${AAPT2}" dump xmltree "${APK}" --file AndroidManifest.xml)"
if grep -q "allowNativeHeapPointerTagging.*=false" <<< "${MANIFEST}"; then
    ok "manifest preserves allowNativeHeapPointerTagging=false"
else
    bad "manifest missing allowNativeHeapPointerTagging=false"
fi

for suffix in setup shortcut restart; do
    if grep -q "taskAffinity.*=\"${APP_ID}\.${suffix}\"" <<< "${MANIFEST}"; then
        ok "manifest taskAffinity=${APP_ID}.${suffix}"
    else
        bad "manifest missing taskAffinity=${APP_ID}.${suffix}"
    fi
done

if grep -q 'taskAffinity.*="com\.d2pocket\.app\.' <<< "${MANIFEST}"; then
    bad "manifest still contains old com.d2pocket.app taskAffinity"
else
    ok "manifest has no com.d2pocket.app taskAffinity"
fi

SHORTCUTS="$("${AAPT2}" dump xmltree "${APK}" --file res/xml/shortcuts.xml)"
if grep -q "targetPackage.*=\"${APP_ID}\"" <<< "${SHORTCUTS}" && \
   grep -q 'targetClass.*="com\.d2pocket\.app\.FilesShortcutActivity"' <<< "${SHORTCUTS}"; then
    ok "shortcuts.xml targets ${APP_ID} / com.d2pocket.app.FilesShortcutActivity"
else
    bad "shortcuts.xml targetPackage/targetClass wrong"
fi

if "${ZIPALIGN}" -c -P 16 -v 4 "${APK}" >/dev/null 2>&1; then
    ok "zipalign -c -P 16 -v 4 passed"
else
    bad "zipalign -c -P 16 -v 4 failed"
fi

TMPDIR="$(mktemp -d)"
trap 'rm -rf "${TMPDIR}"' EXIT

LISTING="$(unzip -Z1 "${APK}")"

# Check no game content files exist in the APK.
GAME_HITS="$(grep -iE '\.(mpq|d2s|d2i|d2x|dc6|dcc|dt1|ds1|cof|tbl|bik|smk|wav|ogg|mp3|d2pstash)$' <<< "${LISTING}" || true)"
if [[ -z "${GAME_HITS}" ]]; then
    ok "no game content files in APK"
else
    bad "unexpected game content in APK: ${GAME_HITS}"
fi

# Check bundled legal assets exist and match repo files.
for pair in "assets/LICENSE-AGPL-3.0.txt:${REPO_ROOT}/LICENSE" \
            "assets/NOTICE.txt:${REPO_ROOT}/NOTICE" \
            "assets/SOURCE_OFFER.txt:${SCRIPT_DIR}/SOURCE_OFFER.txt"; do
    asset="${pair%%:*}"
    src="${pair#*:}"
    if grep -qx "${asset}" <<< "${LISTING}"; then
        unzip -p "${APK}" "${asset}" > "${TMPDIR}/asset.tmp"
        if cmp -s "${TMPDIR}/asset.tmp" "${src}"; then
            ok "bundled ${asset} matches $(basename "${src}")"
        else
            bad "bundled ${asset} differs from ${src}"
        fi
    else
        bad "missing bundled legal asset ${asset}"
    fi
done

# Check debug-key-only signing (CN=Android Debug).
if [[ -x "${APKSIGNER}" ]]; then
    CERTS="$("${APKSIGNER}" verify --print-certs "${APK}" 2>&1 || true)"
    if grep -q "CN=Android Debug" <<< "${CERTS}"; then
        ok "APK signed with Android debug key only (CN=Android Debug)"
    else
        bad "APK signing check failed (expected CN=Android Debug): ${CERTS}"
    fi
fi

# Check native libraries for both ABIs: presence, 16 KB PT_LOAD alignment, hidden Rust symbols.
for ABI in arm64-v8a x86_64; do
    for LIB in libmain.so libSDL3.so; do
        ENTRY="lib/${ABI}/${LIB}"
        if ! grep -qx "${ENTRY}" <<< "${LISTING}"; then
            bad "missing ${ENTRY} in APK"
            continue
        fi
        OUT="${TMPDIR}/${ABI}_${LIB}"
        unzip -p "${APK}" "${ENTRY}" > "${OUT}"
        LIB_BYTES="$(wc -c < "${OUT}" | tr -d '[:space:]')"
        LIB_MB="$(awk "BEGIN { printf \"%.2f\", ${LIB_BYTES} / 1048576 }")"
        echo "  ${ENTRY}: ${LIB_MB} MiB (${LIB_BYTES} bytes)"

        BAD_ALIGN="$(python3 -c '
import subprocess, sys
out = subprocess.check_output([sys.argv[1], "-lW", sys.argv[2]], text=True)
bad = []
for line in out.splitlines():
    parts = line.split()
    if parts and parts[0] == "LOAD":
        align = int(parts[-1], 0)
        if align < 16384:
            bad.append(line.strip())
print("\n".join(bad))
' "${READELF}" "${OUT}")"
        if [[ -z "${BAD_ALIGN}" ]]; then
            ok "readelf 16 KB PT_LOAD alignment on ${ENTRY}"
        else
            bad "readelf PT_LOAD < 16 KB on ${ENTRY}: ${BAD_ALIGN}"
        fi

        if [[ "${LIB}" == "libmain.so" ]]; then
            LEAKED_RUST="$("${READELF}" --dyn-syms -W "${OUT}" | awk '$4 != "NOTYPE" && $7 != "UND" && ($8 ~ /^xp_/ || $8 ~ /^d2_xplay_/ || $8 ~ /^_RN/ || $8 ~ /^rust_eh_personality$/ || $8 ~ /^__rust_/ || $8 ~ /^ring_core_/)' || true)"
            if [[ -z "${LEAKED_RUST}" ]]; then
                ok "no leaked Rust/xplay dynamic symbols in ${ENTRY}"
            else
                COUNT="$(wc -l <<< "${LEAKED_RUST}")"
                bad "${COUNT} leaked Rust/xplay dynamic symbol(s) in ${ENTRY}: $(head -n 5 <<< "${LEAKED_RUST}")"
            fi
            if [[ "${EXPECT_RUST}" -eq 1 ]]; then
                if strings "${OUT}" | grep -qE '^stub($|[ :/-])'; then
                    bad "${ENTRY} appears to contain stub xp_build_info"
                else
                    ok "${ENTRY} has no stub xp_build_info marker"
                fi
            fi
        fi
    done
done

echo "=== Summary: ${PASS} passed, ${FAIL} failed ==="
[[ "${FAIL}" -eq 0 ]]
