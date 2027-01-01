#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Gate checks for the built mxl2012-pocket APK:
#   aapt2 (identity, manifest, shortcuts, tagger), zipalign (-P 16), readelf (16 KB PT_LOAD + hidden Rust symbols),
#   bundled AGPL legal assets, debug-key-only signature, and zero game content.
set -euo pipefail

if [[ $# -lt 1 ]]; then
    echo "Usage: $0 <path-to-apk> [--expect-rust] [--release] [--expect-host=HOST] [--expect-version=VER]" >&2
    exit 1
fi

APK="$1"
shift
EXPECT_RUST=0
RELEASE_MODE=0
EXPECT_HOST="${D2_REALM_HOST:-}"
EXPECT_VERSION=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --expect-rust)
            EXPECT_RUST=1
            shift
            ;;
        --release)
            RELEASE_MODE=1
            EXPECT_RUST=1
            shift
            ;;
        --expect-host=*)
            EXPECT_HOST="${1#*=}"
            shift
            ;;
        --expect-version=*)
            EXPECT_VERSION="${1#*=}"
            shift
            ;;
        *)
            echo "FAIL: unknown flag: $1" >&2
            exit 1
            ;;
    esac
done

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
APK_VERSION="$(sed -n "s/.*versionName='\([^']*\)'.*/\1/p" <<< "${BADGING}" | head -n 1)"
if [[ "${RELEASE_MODE}" -eq 1 ]]; then
    if [[ -z "${APK_VERSION}" || "${APK_VERSION}" == "1.14d" ]]; then
        bad "release APK versionName invalid or placeholder: '${APK_VERSION}'"
    elif [[ -n "${EXPECT_VERSION}" && "${APK_VERSION}" != "${EXPECT_VERSION}" ]]; then
        bad "release APK versionName mismatch: got '${APK_VERSION}', expected '${EXPECT_VERSION}'"
    else
        ok "release APK versionName is ${APK_VERSION}"
    fi
fi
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

if [[ "${RELEASE_MODE}" -eq 1 ]]; then
    if grep -qE 'android:debuggable(\([^)]*\))?=\(type 0x12\)0xffffffff|android:debuggable.*=true' <<< "${MANIFEST}"; then
        bad "release APK manifest has android:debuggable=true"
    else
        ok "release APK manifest is not debuggable"
    fi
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

RESOURCES="$("${AAPT2}" dump resources "${APK}")"
apk_res_path() {
    python3 -c '
import re, sys
res_name, dump = sys.argv[1], sys.argv[2]
found = False
for line in dump.splitlines():
    if "resource " in line:
        found = line.rstrip().endswith(" " + res_name)
    elif found:
        m = re.search(r"\(file\)\s+(\S+)", line)
        if m:
            print(m.group(1))
            sys.exit(0)
sys.exit(1)
' "$1" "${RESOURCES}"
}

SHORTCUTS_FILE="$(apk_res_path "xml/shortcuts")"
SHORTCUTS="$("${AAPT2}" dump xmltree "${APK}" --file "${SHORTCUTS_FILE}")"
if grep -q "targetPackage.*=\"${APP_ID}\"" <<< "${SHORTCUTS}" && \
   grep -q 'targetClass.*="com\.d2pocket\.app\.FilesShortcutActivity"' <<< "${SHORTCUTS}"; then
    ok "shortcuts.xml targets ${APP_ID} / com.d2pocket.app.FilesShortcutActivity"
else
    bad "shortcuts.xml targetPackage/targetClass wrong"
fi

# Check backup & transfer rules exclude legacy internal login folder (files/<APP_NAME>).
BACKUP_FILE="$(apk_res_path "xml/backup_rules")"
EXTRACT_FILE="$(apk_res_path "xml/data_extraction_rules")"
BACKUP_XML="$("${AAPT2}" dump xmltree "${APK}" --file "${BACKUP_FILE}")"
EXTRACT_XML="$("${AAPT2}" dump xmltree "${APK}" --file "${EXTRACT_FILE}")"
BACKUP_CHECK_ERR="$(python3 - "${APP_NAME}" "${BACKUP_XML}" "${EXTRACT_XML}" <<'PY'
import re, sys

app_name, backup_tree, extract_tree = sys.argv[1], sys.argv[2], sys.argv[3]

def parse_excludes(tree):
    sections = {}
    cur_section = None
    in_exclude = False
    cur_attrs = {}
    def flush():
        if in_exclude and cur_section is not None:
            sections.setdefault(cur_section, []).append((cur_attrs.get("domain"), cur_attrs.get("path")))
    for line in tree.splitlines():
        s = line.strip()
        m_e = re.match(r"E:\s+(\S+)", s)
        if m_e:
            flush()
            tag = m_e.group(1)
            in_exclude = False
            cur_attrs = {}
            if tag in ("full-backup-content", "cloud-backup", "device-transfer"):
                cur_section = tag
            elif tag == "exclude":
                in_exclude = True
        elif in_exclude:
            m_a = re.match(r'A:\s+(?:[^=]*:)?(\w+)(?:\([^)]*\))?="([^"]*)"', s)
            if m_a:
                cur_attrs[m_a.group(1)] = m_a.group(2)
    flush()
    return sections

errs = []
b_sec = parse_excludes(backup_tree)
if ("file", app_name) not in b_sec.get("full-backup-content", []):
    errs.append(f"backup_rules.xml missing exclude domain=file path={app_name}")
e_sec = parse_excludes(extract_tree)
for sec in ("cloud-backup", "device-transfer"):
    if ("file", app_name) not in e_sec.get(sec, []):
        errs.append(f"data_extraction_rules.xml <{sec}> missing exclude domain=file path={app_name}")
print("; ".join(errs))
PY
)"
if [[ -z "${BACKUP_CHECK_ERR}" ]]; then
    ok "backup_rules.xml and data_extraction_rules.xml exclude internal ${APP_NAME} login folder"
else
    bad "backup/transfer exclusion check failed: ${BACKUP_CHECK_ERR}"
fi

if "${ZIPALIGN}" -c -P 16 -v 4 "${APK}" >/dev/null 2>&1; then
    ok "zipalign -c -P 16 -v 4 passed"
else
    bad "zipalign -c -P 16 -v 4 failed"
fi

TMPDIR="$(mktemp -d)"
trap 'rm -rf "${TMPDIR}"' EXIT

LISTING="$(unzip -Z1 "${APK}")"

# Check no game content files exist in the APK (both by filename AND by magic bytes + assets allowlist).
GAME_HITS="$(grep -iE '\.(mpq|d2s|d2i|d2x|dc6|dcc|dt1|ds1|cof|tbl|bik|smk|wav|ogg|mp3|d2pstash)$' <<< "${LISTING}" || true)"
if [[ -z "${GAME_HITS}" ]]; then
    ok "no game content file extensions in APK"
else
    bad "unexpected game content filename(s) in APK: ${GAME_HITS}"
fi

MAGIC_HITS="$(python3 - "${APK}" <<'PY'
import sys, zipfile

apk_path = sys.argv[1]
ALLOWED_ASSETS = {
    "assets/LICENSE-AGPL-3.0.txt",
    "assets/LICENSE-GPL-3.0.txt",
    "assets/NOTICE.txt",
    "assets/SOURCE_OFFER.txt",
    "assets/THIRD_PARTY_LICENSES.txt",
    "assets/dexopt/baseline.prof",
    "assets/dexopt/baseline.profm",
}

def skip_magic(name: str) -> bool:
    if name.endswith("/"):
        return True
    if name in ("AndroidManifest.xml", "resources.arsc", "DebugProbesKt.bin"):
        return True
    if name.startswith("META-INF/") or name.startswith("lib/"):
        return True
    if name.startswith("classes") and name.endswith(".dex"):
        return True
    if name.startswith("assets/dexopt/"):
        return True
    return False

def detect_magic(head: bytes) -> str | None:
    if len(head) >= 4:
        # MPQ archive (MPQ\x1a) or user-data (MPQ\x1b) at offset 0 or any 512-byte sector boundary
        for off in range(0, min(len(head), 4096) - 3, 512):
            sig = head[off : off + 4]
            if sig == b"MPQ\x1a":
                return f"MPQ archive header (MPQ\\x1a at +{off})"
            if sig == b"MPQ\x1b":
                return f"MPQ user-data header (MPQ\\x1b at +{off})"
        if head[:4] == b"\x55\xaa\x55\xaa":
            return "Diablo II save header (D2S 55aa55aa)"
        if head[:4] in (b"BIKi", b"BIKb") or head[:3] == b"KB2":
            return "RAD Bink video header"
        if head[:4] in (b"SMK2", b"SMK4"):
            return "RAD Smacker video header"
        if head[:4] == b"RIFF" and len(head) >= 12 and head[8:12] == b"WAVE":
            return "WAV audio header"
        if head[:4] == b"OggS":
            return "Ogg audio header"
        if head[:3] == b"ID3":
            return "MP3 ID3 audio header"
        if head[:4] in (b"SSS\x00", b"CSTM", b"D2PS"):
            return "Diablo II shared stash header"
    if len(head) >= 2 and head[:2] == b"JM" and not all(32 <= b < 127 or b in (9, 10, 13) for b in head[:32]):
        return "Diablo II item binary header (JM)"
    return None

hits = []
with zipfile.ZipFile(apk_path, "r") as zf:
    for info in zf.infolist():
        name = info.filename
        if name.startswith("assets/") and not name.endswith("/") and name not in ALLOWED_ASSETS:
            hits.append(f"{name}: unexpected file under assets/ (not in allowlist)")
        if skip_magic(name):
            continue
        with zf.open(info, "r") as fh:
            head = fh.read(4096)
        found = detect_magic(head)
        if found:
            hits.append(f"{name}: {found}")

print("\n".join(hits))
PY
)"
if [[ -z "${MAGIC_HITS}" ]]; then
    ok "magic-byte scan and assets allowlist found no game archives in APK"
else
    bad "game archive magic bytes or unexpected assets detected: ${MAGIC_HITS}"
fi

# Check bundled legal assets exist and match repo files.
for pair in "assets/LICENSE-AGPL-3.0.txt:${REPO_ROOT}/LICENSE" \
            "assets/LICENSE-GPL-3.0.txt:${REPO_ROOT}/LICENSE-GPL-3.0.txt" \
            "assets/NOTICE.txt:${REPO_ROOT}/NOTICE" \
            "assets/THIRD_PARTY_LICENSES.txt:${REPO_ROOT}/THIRD_PARTY_LICENSES.txt"; do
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

if grep -qx "assets/NOTICE.txt" <<< "${LISTING}"; then
    unzip -p "${APK}" "assets/NOTICE.txt" > "${TMPDIR}/notice_check.tmp"
    if python3 "${SCRIPT_DIR}/gen-rust-notices.py" --check --offline --notice "${TMPDIR}/notice_check.tmp" >/dev/null 2>&1; then
        ok "bundled assets/NOTICE.txt matches xplay/Cargo.lock"
    else
        bad "bundled assets/NOTICE.txt is out of date with xplay/Cargo.lock (run python3 android/gen-rust-notices.py)"
    fi
fi

if grep -qx "assets/THIRD_PARTY_LICENSES.txt" <<< "${LISTING}"; then
    unzip -p "${APK}" "assets/THIRD_PARTY_LICENSES.txt" > "${TMPDIR}/tp_lic_check.tmp"
    if python3 "${SCRIPT_DIR}/gen-third-party-licenses.py" --check --offline --output "${TMPDIR}/tp_lic_check.tmp" >/dev/null 2>&1; then
        ok "bundled assets/THIRD_PARTY_LICENSES.txt matches 3rdparty/ and linked crates"
    else
        bad "bundled assets/THIRD_PARTY_LICENSES.txt is out of date (run python3 android/gen-third-party-licenses.py --offline)"
    fi
fi

if grep -qx "assets/SOURCE_OFFER.txt" <<< "${LISTING}"; then
    unzip -p "${APK}" "assets/SOURCE_OFFER.txt" > "${TMPDIR}/source_offer.tmp"
    if grep -q "@D2_SOURCE_URL@" "${TMPDIR}/source_offer.tmp"; then
        bad "bundled assets/SOURCE_OFFER.txt still contains unexpanded @D2_SOURCE_URL@ token"
    elif grep -q "@D2_SOURCE_COMMIT@" "${TMPDIR}/source_offer.tmp"; then
        bad "bundled assets/SOURCE_OFFER.txt still contains unexpanded @D2_SOURCE_COMMIT@ token"
    elif [[ "${RELEASE_MODE}" -eq 1 ]]; then
        HEAD_SHA="$(git --no-optional-locks -C "${REPO_ROOT}" rev-parse HEAD)"
        if grep -qx "    Source commit: ${HEAD_SHA}" "${TMPDIR}/source_offer.tmp"; then
            ok "release assets/SOURCE_OFFER.txt names source commit ${HEAD_SHA}"
        else
            bad "release assets/SOURCE_OFFER.txt does not name source commit ${HEAD_SHA} (HEAD)"
        fi
        if grep -qiE "UNCONFIGURED-SOURCE-URL|localhost|127\.0\.0\.1|TODO|PLACEHOLDER" "${TMPDIR}/source_offer.tmp"; then
            bad "release assets/SOURCE_OFFER.txt contains placeholder/loopback source URL"
        elif grep -qE "https?://[^[:space:]]+" "${TMPDIR}/source_offer.tmp"; then
            ok "release assets/SOURCE_OFFER.txt contains configured Corresponding Source URL"
        else
            bad "release assets/SOURCE_OFFER.txt missing http(s) Corresponding Source URL"
        fi
    else
        ok "bundled assets/SOURCE_OFFER.txt present with @D2_SOURCE_URL@ and @D2_SOURCE_COMMIT@ expanded"
    fi
else
    bad "missing bundled legal asset assets/SOURCE_OFFER.txt"
fi

# Check APK signature: debug mode expects CN=Android Debug; release mode refuses debug key.
if [[ -x "${APKSIGNER}" ]]; then
    CERTS="$("${APKSIGNER}" verify --print-certs "${APK}" 2>&1 || true)"
    if [[ "${RELEASE_MODE}" -eq 1 ]]; then
        if ! "${APKSIGNER}" verify "${APK}" >/dev/null 2>&1; then
            bad "release APK failed apksigner verify"
        elif grep -q "CN=Android Debug" <<< "${CERTS}"; then
            bad "release APK is signed with Android debug key (CN=Android Debug)"
        else
            ok "release APK is signed with a non-debug certificate"
        fi
    else
        if grep -q "CN=Android Debug" <<< "${CERTS}"; then
            ok "APK signed with Android debug key only (CN=Android Debug)"
        else
            bad "APK signing check failed (expected CN=Android Debug): ${CERTS}"
        fi
    fi
fi

# Check native libraries for both ABIs: presence, 16 KB PT_LOAD alignment, hidden Rust symbols.
FIRST_RELEASE_MARKER=""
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
                if grep -aFq "stub: a scripted realm" "${OUT}"; then
                    bad "${ENTRY} contains stub xp_build_info"
                else
                    ok "${ENTRY} has no stub xp_build_info marker"
                fi
            fi
            if [[ "${RELEASE_MODE}" -eq 1 ]]; then
                if grep -aFq "UNCONFIGURED-SOURCE-URL" "${OUT}"; then
                    bad "release ${ENTRY} contains UNCONFIGURED-SOURCE-URL placeholder"
                else
                    ok "release ${ENTRY} has no UNCONFIGURED-SOURCE-URL placeholder"
                fi
                MARKER_RES="$(python3 - "${OUT}" "${APK_VERSION}" "${EXPECT_HOST}" "${EXPECT_VERSION}" <<'PY'
import re, sys

lib_path, apk_ver, expect_host, expect_ver = sys.argv[1:5]
data = open(lib_path, "rb").read()
matches = set(re.findall(rb"D2_RELEASE_BUILD=1;host=([^;\x00]+);version=([^;\x00]+);", data))
if not matches:
    print("ERR:missing positive release marker (D2_RELEASE_BUILD=1;host=...;version=...;)")
    sys.exit(0)
if len(matches) != 1:
    print(f"ERR:multiple conflicting release markers ({len(matches)})")
    sys.exit(0)
raw_host, raw_ver = next(iter(matches))
try:
    host = raw_host.decode("ascii")
    ver = raw_ver.decode("ascii")
except UnicodeDecodeError:
    print("ERR:non-ASCII positive release marker")
    sys.exit(0)
low = host.lower()
if (not host or any(c.isspace() or ord(c) < 0x21 or ord(c) > 0x7e for c in host)
        or re.fullmatch(r"(localhost|127\.0\.0\.1|::1|\[::1\]|0\.0\.0\.0)(:[0-9]+)?", low)
        or any(tok in low for tok in ("unconfigured", "todo", "placeholder"))):
    print(f"ERR:release marker has invalid/loopback/placeholder host '{host}'")
    sys.exit(0)
if not ver or ver == "1.14d":
    print(f"ERR:release marker has invalid/placeholder version '{ver}'")
    sys.exit(0)
target_ver = expect_ver or apk_ver
if target_ver and ver != target_ver:
    print(f"ERR:release marker version '{ver}' does not match expected '{target_ver}'")
    sys.exit(0)
if expect_host and host != expect_host:
    print(f"ERR:release marker host '{host}' does not match expected '{expect_host}'")
    sys.exit(0)
print(f"OK:D2_RELEASE_BUILD=1;host={host};version={ver};")
PY
)"
                if [[ "${MARKER_RES}" == OK:* ]]; then
                    MARKER_VAL="${MARKER_RES#OK:}"
                    ok "release ${ENTRY} has valid positive release marker (${MARKER_VAL})"
                    if [[ -z "${FIRST_RELEASE_MARKER}" ]]; then
                        FIRST_RELEASE_MARKER="${MARKER_VAL}"
                    elif [[ "${MARKER_VAL}" != "${FIRST_RELEASE_MARKER}" ]]; then
                        bad "release marker mismatch across ABIs: '${MARKER_VAL}' != '${FIRST_RELEASE_MARKER}'"
                    fi
                else
                    bad "release ${ENTRY} ${MARKER_RES#ERR:}"
                fi
            fi
        fi
    done
done

# Scan every lib/*/*.so and classes*.dex for private host/workspace paths without flagging standard Android paths.
BUILD_USER="$(id -un 2>/dev/null || printf '%s' "${USER:-}")"
PRIV_PATH_RES="$(python3 - "${APK}" "${HOME:-}" "${REPO_ROOT}" "${ANDROID_SDK_ROOT}" "${BUILD_USER}" <<'PY'
import re, sys, zipfile

apk_path, home_dir, repo_root, sdk_root, build_user = sys.argv[1:6]
PLACEHOLDER_USERS = {
    "public", "default", "all users", "user", "username", "you", "yourname",
    "your-name", "name", "me", "<user>", "%username%", "$user", "{user}",
    "example", "foo", "someone",
}
STRING_RE = re.compile(rb"[\x20-\x7e]{6,}")
WSTRING_RE = re.compile(rb"(?:[\x20-\x7e]\x00){6,}")
ENTRY_RE = re.compile(r"^(?:lib/[^/]+/[^/]+\.so|classes[0-9]*\.dex)$")
HOMEPATH_RE = re.compile(r"(?<![\w.~:/-])/(?:home|Users)/([A-Za-z0-9._-]+)(?:/[^\s\"'<>|*?]*)?")
WINPATH_RE = re.compile(r"\b[A-Za-z]:[\\/]+Users[\\/]+([^\\/\s\"'<>|*?:]+)(?:[\\/][^\s\"'<>|*?]*)?", re.IGNORECASE)
HOST_ROOT_RE = re.compile(
    r"(?<![\w.~:/-])(?:"
    r"/d2work(?:/[^\s\"'<>|*?]*)?"
    r"|/storage/(?!(?:emulated|self)(?:/|$))[A-Za-z0-9._-]+(?:/[^\s\"'<>|*?]*)?"
    r"|/mnt/(?!(?:asec|obb|expand|runtime|user|pass_through|installer|media_rw|sdcard|vendor|product)(?:/|$))[A-Za-z0-9._-]+(?:/[^\s\"'<>|*?]*)?"
    r"|/media/[A-Za-z0-9._-]+(?:/[^\s\"'<>|*?]*)?"
    r"|/root/[A-Za-z0-9._-]+(?:/[^\s\"'<>|*?]*)?"
    r")"
)
USER_PATH_RE = re.compile(rf"(?<![\w.~:/-])/[A-Za-z0-9._-]+/{re.escape(build_user)}(?:/|$)") if build_user and len(build_user) >= 3 else None
LITERALS = [p for p in (home_dir, repo_root, sdk_root) if p and len(p) > 1 and p != "/"]

def iter_strings(data: bytes):
    for m in STRING_RE.finditer(data):
        yield m.group().decode("ascii")
    for m in WSTRING_RE.finditer(data):
        yield m.group().decode("utf-16-le")

def sanitize(s: str) -> str:
    if build_user and len(build_user) >= 3:
        s = s.replace(f"/{build_user}", "/<user>")
    return s

scanned = 0
findings = []
with zipfile.ZipFile(apk_path, "r") as zf:
    for info in zf.infolist():
        name = info.filename
        if not ENTRY_RE.match(name):
            continue
        scanned += 1
        data = zf.read(info)
        hits = set()
        for s in iter_strings(data):
            for m in HOMEPATH_RE.finditer(s):
                if m.group(1).lower() not in PLACEHOLDER_USERS:
                    hits.add(sanitize(m.group(0)))
            for m in WINPATH_RE.finditer(s):
                u = m.group(1)
                if u.lower() not in PLACEHOLDER_USERS and not u.startswith(("<", "%", "$", "{")):
                    hits.add(sanitize(m.group(0)))
            for m in HOST_ROOT_RE.finditer(s):
                hits.add(sanitize(m.group(0)))
            if USER_PATH_RE:
                for m in USER_PATH_RE.finditer(s):
                    hits.add(sanitize(m.group(0)))
            for lit in LITERALS:
                if lit in s:
                    hits.add(sanitize(lit))
        if hits:
            ordered = sorted(hits)
            preview = ", ".join(ordered[:3])
            extra = f" (+{len(ordered) - 3} more)" if len(ordered) > 3 else ""
            findings.append(f"{name}: {len(ordered)} private path(s): {preview}{extra}")

if scanned == 0:
    print("ERR:no lib/*/*.so or classes*.dex entries found in APK")
elif findings:
    print("ERR:" + "; ".join(findings))
else:
    print(f"OK:{scanned}")
PY
)"
if [[ "${PRIV_PATH_RES}" == OK:* ]]; then
    ok "no private host paths in ${PRIV_PATH_RES#OK:} APK binary/dex entries"
else
    bad "private host paths detected in APK binaries: ${PRIV_PATH_RES#ERR:}"
fi

echo "=== Summary: ${PASS} passed, ${FAIL} failed ==="
[[ "${FAIL}" -eq 0 ]]
