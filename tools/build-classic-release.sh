#!/usr/bin/env bash
# SPDX-License-Identifier: AGPL-3.0-or-later
# Builds, signs and packages one tagged Classic release for every platform, then writes the CDN feeds.
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd -P)"
REPO_ROOT="$(cd -- "${SCRIPT_DIR}/.." && pwd -P)"

die() { echo "ERROR: $*" >&2; exit 1; }
note() { echo "== $*"; }

usage() {
    cat <<'EOF'
Usage: build-classic-release.sh --tag TAG --out-dir DIR --realm-host HOST:PORT --realm-trust HEX [options]

  --tag TAG                 release tag and version, e.g. classic-beta-1.0.0
  --out-dir DIR             staging folder; upload DIR/classic to the CDN site root
                            (https://files.wyrd.games/median-xl-2012/, mirror https://dl.wyrd.games/median-xl-2012/)
  --build-root DIR          build folder (default: OUT_DIR/build-work)
  --platforms CSV           default linux-x64,windows-x64,android-universal;
                            macos-arm64 and macos-x64 only as prebuilt archives (below)
  --macos-arm64-zip PATH    prebuilt macOS arm64 archive to add to the feeds
  --macos-x64-zip PATH      prebuilt macOS x64 archive to add to the feeds
  --channels CSV            default stable,test
  --source-url URL          default https://github.com/Nugwa628/mxl2012-classic
  --source-commit SHA       40-hex client HEAD commit (or D2_SOURCE_COMMIT)
  --realm-host HOST:PORT    realm the programs connect to (or D2_REALM_HOST)
  --realm-trust HEX         64-hex realm certificate fingerprint (or D2_REALM_TRUST)
  --expect-d2-proto-sha SHA require ../d2-proto to be clean at this commit (prefix allowed)
  --skip-cargo-deny         do not run cargo-deny
  --skip-windows-sign       package unsigned Windows binaries
  --offline                 no crate downloads
  --patch-file PATH         verify this Patch_D2.mpq against the published size and SHA-256 (never packed)
  --warlock-overlay-file PATH   verify and stage warlock_overlay.mpq into the CDN feed tree (or D2_WARLOCK_OVERLAY_MPQ)
  --warlock-overlay-id ID       overlay version id, default warlock-v1 (or D2_WARLOCK_OVERLAY_ID)
  --warlock-overlay-path PATH   override CDN-relative path for warlock_overlay.mpq
  --warlock-overlay-optional    mark warlockOverlay as optional in feeds and manifest

Environment:
  D2_BUILD_WRAPPER          program every heavy build command is run through
  linux-x64                 D2_LINUX_SDL3_DIR; D2_CLANG_SUFFIX (default -19)
  windows-x64               D2_WIN_SDL3_DIR; D2_WIN_XPLAY_CARGO (default cargo;+stable);
                            WYRD_SIGNING_TOOLS_DIR, WYRD_SIGNING_ACCOUNT_JSON
  android-universal         ANDROID_SDK_ROOT; D2_RELEASE_KEYSTORE, D2_RELEASE_KEY_ALIAS,
                            D2_RELEASE_STORE_PASSWORD_FILE, D2_RELEASE_KEY_PASSWORD_FILE; D2_MBEDTLS_DIR (optional)
  CARGO_DENY                cargo-deny program (default: cargo-deny on PATH)
EOF
}

TAG= OUT_DIR= BUILD_ROOT= PATCH_FILE= EXPECT_PROTO= MAC_ARM_ZIP= MAC_X64_ZIP=
WARLOCK_OVERLAY_FILE="${D2_WARLOCK_OVERLAY_MPQ:-}"
WARLOCK_OVERLAY_ID="${D2_WARLOCK_OVERLAY_ID:-}"
WARLOCK_OVERLAY_PATH=
WARLOCK_OVERLAY_OPTIONAL=0
PLATFORMS=linux-x64,windows-x64,android-universal
CHANNELS=stable,test
SOURCE_URL=https://github.com/Nugwa628/mxl2012-classic
SOURCE_COMMIT="${D2_SOURCE_COMMIT:-}"
REALM_HOST="${D2_REALM_HOST:-}"
REALM_TRUST="${D2_REALM_TRUST:-}"
SKIP_DENY=0 SKIP_SIGN=0 OFFLINE=0

while [[ $# -gt 0 ]]; do
    case "$1" in
        --skip-cargo-deny) SKIP_DENY=1; shift; continue ;;
        --skip-windows-sign) SKIP_SIGN=1; shift; continue ;;
        --offline) OFFLINE=1; shift; continue ;;
        --warlock-overlay-optional) WARLOCK_OVERLAY_OPTIONAL=1; shift; continue ;;
        -h|--help) usage; exit 0 ;;
    esac
    [[ $# -ge 2 && -n "$2" ]] || die "an option needs a value or is unknown; see --help"
    case "$1" in
        --tag) TAG="$2" ;;
        --out-dir) OUT_DIR="$2" ;;
        --build-root) BUILD_ROOT="$2" ;;
        --platforms) PLATFORMS="$2" ;;
        --channels) CHANNELS="$2" ;;
        --source-url) SOURCE_URL="$2" ;;
        --source-commit) SOURCE_COMMIT="$2" ;;
        --realm-host) REALM_HOST="$2" ;;
        --realm-trust) REALM_TRUST="$2" ;;
        --expect-d2-proto-sha) EXPECT_PROTO="$2" ;;
        --patch-file) PATCH_FILE="$2" ;;
        --warlock-overlay-file) WARLOCK_OVERLAY_FILE="$2" ;;
        --warlock-overlay-id) WARLOCK_OVERLAY_ID="$2" ;;
        --warlock-overlay-path) WARLOCK_OVERLAY_PATH="$2" ;;
        --macos-arm64-zip) MAC_ARM_ZIP="$2" ;;
        --macos-x64-zip) MAC_X64_ZIP="$2" ;;
        *) die "unknown argument; see --help" ;;
    esac
    shift 2
done

[[ -n "$TAG" ]] || die "--tag is required"
[[ "$TAG" =~ ^[A-Za-z0-9][A-Za-z0-9._-]*$ && "$TAG" != *..* ]] || die "invalid --tag: $TAG"
[[ -n "$OUT_DIR" ]] || die "--out-dir is required"
# The URL goes through the environment so it never shows in a process list or a log.
CHECK_URL="$SOURCE_URL" python3 -B - "$SCRIPT_DIR/gen-classic-feeds.py" <<'PY' || die "--source-url was refused"
import importlib.util, os, sys
spec = importlib.util.spec_from_file_location("feeds", sys.argv[1])
feeds = importlib.util.module_from_spec(spec)
spec.loader.exec_module(feeds)
try:
    feeds.check_url(os.environ["CHECK_URL"], "--source-url")
except feeds.FeedError as e:
    sys.exit(f"ERROR: {e}")
PY
[[ -n "$REALM_HOST" ]] || die "--realm-host (or D2_REALM_HOST) is required"
[[ "$REALM_TRUST" =~ ^[0-9a-f]{64}$ && ! "$REALM_TRUST" =~ ^0+$ ]] ||
    die "--realm-trust (or D2_REALM_TRUST) must be a non-zero lowercase 64-hex fingerprint"
[[ "$SOURCE_COMMIT" =~ ^[0-9a-f]{40}$ ]] ||
    die "--source-commit (or D2_SOURCE_COMMIT) is required and must be a 40-hex commit matching HEAD"

WANT_LINUX=0 WANT_WINDOWS=0 WANT_ANDROID=0
IFS=, read -r -a platform_list <<< "$PLATFORMS"
for p in "${platform_list[@]}"; do
    case "$p" in
        linux-x64) WANT_LINUX=1 ;;
        windows-x64) WANT_WINDOWS=1 ;;
        android-universal) WANT_ANDROID=1 ;;
        macos-arm64) [[ -n "$MAC_ARM_ZIP" ]] || die "this script does not build macOS: build $p on a Mac and pass --macos-arm64-zip" ;;
        macos-x64) [[ -n "$MAC_X64_ZIP" ]] || die "this script does not build macOS: build $p on a Mac and pass --macos-x64-zip" ;;
        *) die "unknown platform: $p" ;;
    esac
done
for f in "$MAC_ARM_ZIP" "$MAC_X64_ZIP" "$PATCH_FILE" "$WARLOCK_OVERLAY_FILE"; do
    [[ -z "$f" || -f "$f" ]] || die "file not found: $f"
done

# Everything a platform needs is checked before the first long build.
if [[ $WANT_LINUX -eq 1 ]]; then
    [[ -n "${D2_LINUX_SDL3_DIR:-}" ]] || die "linux-x64 needs D2_LINUX_SDL3_DIR"
fi
if [[ $WANT_WINDOWS -eq 1 ]]; then
    [[ -n "${D2_WIN_SDL3_DIR:-}" ]] || die "windows-x64 needs D2_WIN_SDL3_DIR"
    if [[ $SKIP_SIGN -eq 0 ]]; then
        [[ -d "${WYRD_SIGNING_TOOLS_DIR:-}" ]] || die "windows-x64 needs WYRD_SIGNING_TOOLS_DIR (or --skip-windows-sign)"
        [[ -f "${WYRD_SIGNING_ACCOUNT_JSON:-}" ]] || die "windows-x64 needs WYRD_SIGNING_ACCOUNT_JSON (or --skip-windows-sign)"
    fi
fi
if [[ $WANT_ANDROID -eq 1 ]]; then
    [[ -d "${ANDROID_SDK_ROOT:-}" ]] || die "android-universal needs ANDROID_SDK_ROOT"
    [[ -f "${D2_RELEASE_KEYSTORE:-}" ]] || die "android-universal needs D2_RELEASE_KEYSTORE"
    [[ -n "${D2_RELEASE_KEY_ALIAS:-}" ]] || die "android-universal needs D2_RELEASE_KEY_ALIAS"
    [[ -n "${D2_RELEASE_STORE_PASSWORD:-}" || -f "${D2_RELEASE_STORE_PASSWORD_FILE:-}" ]] ||
        die "android-universal needs D2_RELEASE_STORE_PASSWORD_FILE"
    [[ -n "${D2_RELEASE_KEY_PASSWORD:-}" || -f "${D2_RELEASE_KEY_PASSWORD_FILE:-}" ]] ||
        die "android-universal needs D2_RELEASE_KEY_PASSWORD_FILE"
fi
DENY="${CARGO_DENY:-cargo-deny}"
if [[ $SKIP_DENY -eq 0 ]]; then
    command -v "$DENY" >/dev/null 2>&1 || die "cargo-deny not found: set CARGO_DENY or pass --skip-cargo-deny"
fi

WRAP=()
[[ -z "${D2_BUILD_WRAPPER:-}" ]] || WRAP=("$D2_BUILD_WRAPPER")
run_heavy() { ${WRAP[@]+"${WRAP[@]}"} "$@"; }

OFFLINE_ARGS=()
if [[ $OFFLINE -eq 1 ]]; then
    export CARGO_NET_OFFLINE=true
    OFFLINE_ARGS=(--offline)
fi

PROTO_DIR="${REPO_ROOT}/../d2-proto"
[[ -d "$PROTO_DIR" ]] || die "the d2-proto sibling is not at ../d2-proto"
CLIENT_SHA="$(git -C "$REPO_ROOT" rev-parse HEAD)"
PROTO_SHA="$(git -C "$PROTO_DIR" rev-parse HEAD)"
if [[ -n "$EXPECT_PROTO" ]]; then
    [[ "$PROTO_SHA" == "$EXPECT_PROTO"* ]] || die "d2-proto is at $PROTO_SHA, expected $EXPECT_PROTO"
    [[ -z "$(git -C "$PROTO_DIR" status --porcelain)" ]] || die "d2-proto has uncommitted changes"
fi
[[ "$SOURCE_COMMIT" == "$CLIENT_SHA" ]] ||
    die "D2_SOURCE_COMMIT is $SOURCE_COMMIT, but the client HEAD is $CLIENT_SHA"
TREE_CHANGES="$(git --no-optional-locks -C "$REPO_ROOT" status --porcelain)" || die "cannot read the state of the client tree"
[[ -z "$TREE_CHANGES" ]] || die "the client tree has uncommitted changes: $CLIENT_SHA would not describe this build"
note "release $TAG: client $CLIENT_SHA, d2-proto $PROTO_SHA"

mkdir -p "$OUT_DIR"
OUT_DIR="$(realpath "$OUT_DIR")"
BUILD_ROOT="$(realpath -m "${BUILD_ROOT:-$OUT_DIR/build-work}")"
mkdir -p "$BUILD_ROOT"
APP_NAME="$(awk -F= '/^app\.displayName=/{print $2}' "$REPO_ROOT/android/app-identity.properties")"
[[ -n "$APP_NAME" ]] || die "no app.displayName in android/app-identity.properties"

if [[ $SKIP_DENY -eq 0 ]]; then
    for config in deny.toml deny-desktop.toml; do
        note "cargo-deny ($config)"
        run_heavy "$DENY" --manifest-path "$REPO_ROOT/xplay/Cargo.toml" --locked ${OFFLINE_ARGS[@]+"${OFFLINE_ARGS[@]}"} \
            --config "$REPO_ROOT/android/$config" check licenses bans sources
    done
fi

note "legal notices"
python3 -B "$REPO_ROOT/android/gen-rust-notices.py" --check --offline || die "NOTICE is out of date with xplay/Cargo.lock"
python3 -B "$REPO_ROOT/android/gen-third-party-licenses.py" --check --offline || die "THIRD_PARTY_LICENSES.txt is out of date"

validate_desktop_archive() {
    local archive="$1"
    python3 -B - "$archive" "$REPO_ROOT" "$CLIENT_SHA" "$SOURCE_URL" <<'PY' || die "desktop archive failed legal validation: $archive"
import sys, zipfile
from pathlib import Path

archive_path, repo_root, expected_commit, expected_url = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3], sys.argv[4]
def norm(b: bytes) -> bytes:
    return b.replace(b"\r\n", b"\n")
try:
    with zipfile.ZipFile(archive_path) as zf:
        names = set(zf.namelist())
        for req in ("LICENSE", "LICENSE-GPL-3.0.txt", "NOTICE", "THIRD_PARTY_LICENSES.txt", "SOURCE_OFFER.txt"):
            if req not in names:
                sys.exit(f"ERROR: {archive_path.name}: missing {req}")
        for req in ("LICENSE", "LICENSE-GPL-3.0.txt", "NOTICE", "THIRD_PARTY_LICENSES.txt"):
            if norm(zf.read(req)) != norm((repo_root / req).read_bytes()):
                sys.exit(f"ERROR: {archive_path.name}: {req} does not match repository")
        offer = norm(zf.read("SOURCE_OFFER.txt")).decode("utf-8")
        lines = [ln.strip() for ln in offer.splitlines()]
        commit_lines = [ln for ln in lines if ln.startswith("Source commit:")]
        if commit_lines != [f"Source commit: {expected_commit}"]:
            sys.exit(f"ERROR: {archive_path.name}: SOURCE_OFFER.txt must have exact Source commit line {expected_commit}")
        if expected_url not in lines:
            sys.exit(f"ERROR: {archive_path.name}: SOURCE_OFFER.txt missing exact source URL line {expected_url}")
        if "@D2_SOURCE_URL@" in offer or "@D2_SOURCE_COMMIT@" in offer or "test build" in offer.lower():
            sys.exit(f"ERROR: {archive_path.name}: SOURCE_OFFER.txt contains unexpanded or test-build marker")
except (zipfile.BadZipFile, RuntimeError, OSError, UnicodeDecodeError) as e:
    sys.exit(f"ERROR: {archive_path.name}: unreadable archive: {e}")
PY
}

RELEASE_DEFS=(
    -DCMAKE_BUILD_TYPE=RelWithDebInfo
    -DD2_XPLAY=rust
    -DD2_RELEASE_BUILD=ON
    "-DD2_SOURCE_URL=$SOURCE_URL"
    "-DD2_SOURCE_COMMIT=$CLIENT_SHA"
    "-DD2_REALM_HOST=$REALM_HOST"
    "-DD2_REALM_TRUST=$REALM_TRUST"
)
FEED_ARGS=()
QUARANTINE_FILES=()

if [[ $WANT_LINUX -eq 1 ]]; then
    note "linux-x64"
    build="$BUILD_ROOT/linux-x64"
    run_heavy env -u D2_MBEDTLS_DIR cmake -S "$REPO_ROOT" -B "$build" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$REPO_ROOT/cmake/linux-clang.cmake" \
        "-DD2_CLANG_SUFFIX=${D2_CLANG_SUFFIX:--19}" "-DSDL3_DIR=$D2_LINUX_SDL3_DIR" "${RELEASE_DEFS[@]}"
    run_heavy env -u D2_MBEDTLS_DIR cmake --build "$build" --target d2_modern
    "$SCRIPT_DIR/check-no-dev-overlay.sh" "$build/diablo2" || die "the Linux program has the development overlay"
    pkg="$BUILD_ROOT/pkg/linux-x64"
    zip="$pkg/$APP_NAME-linux-x86_64.zip"
    rm -f "$zip"
    "$REPO_ROOT/desktop/package-linux.sh" "$build" "$pkg"
    [[ -f "$zip" ]] || die "package-linux.sh did not make a release zip"
    validate_desktop_archive "$zip"
    FEED_ARGS+=(--linux-zip "$zip")
    QUARANTINE_FILES+=("$zip")
fi

if [[ $WANT_WINDOWS -eq 1 ]]; then
    note "windows-x64"
    build="$BUILD_ROOT/windows-x64"
    run_heavy env -u D2_MBEDTLS_DIR cmake -S "$REPO_ROOT" -B "$build" -G Ninja \
        -DCMAKE_TOOLCHAIN_FILE="$REPO_ROOT/cmake/desktop-zig.cmake" \
        "-DSDL3_DIR=$D2_WIN_SDL3_DIR" "-DD2_XPLAY_CARGO=${D2_WIN_XPLAY_CARGO:-cargo;+stable}" "${RELEASE_DEFS[@]}"
    run_heavy env -u D2_MBEDTLS_DIR cmake --build "$build" --target d2_modern
    binaries=("$APP_NAME.exe" d2_xplay_client.dll)
    for f in "${binaries[@]}" SDL3.dll CMakeCache.txt; do
        [[ -f "$build/$f" ]] || die "$build/$f is missing after the Windows build"
    done
    "$SCRIPT_DIR/check-no-dev-overlay.sh" "$build/$APP_NAME.exe" "$build/d2_xplay_client.dll" ||
        die "a Windows binary has the development overlay"
    receipt="$OUT_DIR/windows-signing-receipt.json"
    rm -f "$receipt"
    package_from="$build"
    if [[ $SKIP_SIGN -eq 0 ]]; then
        package_from="$BUILD_ROOT/windows-signed"
        mkdir -p "$package_from"
        for f in "${binaries[@]}" SDL3.dll CMakeCache.txt; do
            cp -f "$build/$f" "$package_from/$f"
        done
        python3 "$SCRIPT_DIR/sign-windows-wyrd.py" --receipt "$receipt" \
            "$package_from/$APP_NAME.exe" "$package_from/d2_xplay_client.dll"
        # package-windows.sh only knows the signed folder, so the real build folder is checked here.
        for f in "${binaries[@]}"; do
            ! grep -aFq -- "$build" "$package_from/$f" || die "$f names the build folder"
        done
    else
        echo "WARNING: --skip-windows-sign: the Windows binaries are NOT signed" >&2
    fi
    pkg="$BUILD_ROOT/pkg/windows-x64"
    zip="$pkg/$APP_NAME-windows-x86_64.zip"
    rm -f "$zip"
    "$REPO_ROOT/desktop/package-windows.sh" "$package_from" "$pkg"
    [[ -f "$zip" ]] || die "package-windows.sh did not make a release zip"
    validate_desktop_archive "$zip"
    if [[ $SKIP_SIGN -eq 0 ]]; then
        check_dir="$(mktemp -d "$BUILD_ROOT/verify-zip.XXXXXX")"
        trap 'rm -rf "$check_dir"' EXIT
        unzip -q "$zip" "${binaries[@]}" -d "$check_dir"
        for f in "${binaries[@]}"; do
            cmp -s "$check_dir/$f" "$package_from/$f" || die "$f in the zip differs from the signed file"
        done
        python3 "$SCRIPT_DIR/sign-windows-wyrd.py" --verify-only \
            "$check_dir/$APP_NAME.exe" "$check_dir/d2_xplay_client.dll"
    fi
    FEED_ARGS+=(--windows-zip "$zip")
    QUARANTINE_FILES+=("$zip")
fi

if [[ $WANT_ANDROID -eq 1 ]]; then
    note "android-universal"
    run_heavy env "D2_SOURCE_URL=$SOURCE_URL" "D2_SOURCE_COMMIT=$CLIENT_SHA" "D2_REALM_HOST=$REALM_HOST" "D2_REALM_TRUST=$REALM_TRUST" \
        "$REPO_ROOT/android/build-apk.sh" --release --xplay=rust ${OFFLINE_ARGS[@]+"${OFFLINE_ARGS[@]}"}
    built="$REPO_ROOT/android/app/build/outputs/apk/release/app-release.apk"
    "$REPO_ROOT/android/verify-apk.sh" "$built" --release --expect-rust "--expect-host=$REALM_HOST"
    so_dir="$(mktemp -d "$BUILD_ROOT/verify-apk.XXXXXX")"
    unzip -q "$built" 'lib/*/*.so' -d "$so_dir"
    "$SCRIPT_DIR/check-no-dev-overlay.sh" "$so_dir"/lib/*/*.so ||
        { rm -rf "$so_dir"; die "an APK library has the development overlay"; }
    rm -rf "$so_dir"
    mkdir -p "$BUILD_ROOT/pkg/android-universal"
    apk="$BUILD_ROOT/pkg/android-universal/$APP_NAME.apk"
    cp -f "$built" "$apk"
    FEED_ARGS+=(--android-apk "$apk")
    QUARANTINE_FILES+=("$apk")
fi

validate_macos_archive() {
    local archive="$1"
    python3 -B - "$archive" "$REPO_ROOT" "$CLIENT_SHA" "$SOURCE_URL" <<'PY' || die "prebuilt macOS archive failed validation: $archive"
import sys, zipfile
from pathlib import Path

archive_path, repo_root, expected_commit, expected_url = Path(sys.argv[1]), Path(sys.argv[2]), sys.argv[3], sys.argv[4]
try:
    with zipfile.ZipFile(archive_path) as zf:
        names = set(zf.namelist())
        for req in ("LICENSE-GPL-3.0.txt", "NOTICE", "SOURCE_OFFER.txt"):
            if req not in names:
                sys.exit(f"ERROR: {archive_path.name}: missing {req}")
        if zf.read("LICENSE-GPL-3.0.txt") != (repo_root / "LICENSE-GPL-3.0.txt").read_bytes():
            sys.exit(f"ERROR: {archive_path.name}: LICENSE-GPL-3.0.txt does not match repository")
        if zf.read("NOTICE") != (repo_root / "NOTICE").read_bytes():
            sys.exit(f"ERROR: {archive_path.name}: NOTICE is incomplete or does not match repository")
        offer = zf.read("SOURCE_OFFER.txt").decode("utf-8")
        lines = [ln.strip() for ln in offer.splitlines()]
        commit_lines = [ln for ln in lines if ln.startswith("Source commit:")]
        if commit_lines != [f"Source commit: {expected_commit}"]:
            sys.exit(f"ERROR: {archive_path.name}: SOURCE_OFFER.txt must have exact Source commit line {expected_commit}")
        if expected_url not in lines:
            sys.exit(f"ERROR: {archive_path.name}: SOURCE_OFFER.txt missing exact source URL line {expected_url}")
        if "@D2_SOURCE_URL@" in offer or "@D2_SOURCE_COMMIT@" in offer or "test build" in offer.lower():
            sys.exit(f"ERROR: {archive_path.name}: SOURCE_OFFER.txt contains unexpanded or test-build marker")
except (zipfile.BadZipFile, RuntimeError, OSError, UnicodeDecodeError) as e:
    sys.exit(f"ERROR: {archive_path.name}: unreadable archive: {e}")
PY
    python3 -B "$SCRIPT_DIR/check-quarantine.py" "$archive" || die "prebuilt macOS archive failed the quarantine scan: $archive"
}

for mac_zip in "$MAC_ARM_ZIP" "$MAC_X64_ZIP"; do
    [[ -z "$mac_zip" ]] || validate_macos_archive "$mac_zip"
done

[[ -z "$MAC_ARM_ZIP" ]] || { FEED_ARGS+=(--macos-arm64-zip "$MAC_ARM_ZIP"); QUARANTINE_FILES+=("$MAC_ARM_ZIP"); }
[[ -z "$MAC_X64_ZIP" ]] || { FEED_ARGS+=(--macos-x64-zip "$MAC_X64_ZIP"); QUARANTINE_FILES+=("$MAC_X64_ZIP"); }
[[ -z "$PATCH_FILE" ]] || { FEED_ARGS+=(--patch-file "$PATCH_FILE"); QUARANTINE_FILES+=("$PATCH_FILE"); }
[[ -z "$WARLOCK_OVERLAY_FILE" ]] || { FEED_ARGS+=(--warlock-overlay-file "$WARLOCK_OVERLAY_FILE"); QUARANTINE_FILES+=("$WARLOCK_OVERLAY_FILE"); }
[[ -z "$WARLOCK_OVERLAY_ID" ]] || FEED_ARGS+=(--warlock-overlay-id "$WARLOCK_OVERLAY_ID")
[[ -z "$WARLOCK_OVERLAY_PATH" ]] || FEED_ARGS+=(--warlock-overlay-path "$WARLOCK_OVERLAY_PATH")
[[ $WARLOCK_OVERLAY_OPTIONAL -eq 0 ]] || FEED_ARGS+=(--warlock-overlay-optional)

note "quarantine scan"
python3 -B "$SCRIPT_DIR/check-quarantine.py" "${QUARANTINE_FILES[@]}" || die "a package failed the quarantine scan"

note "feeds"
python3 "$SCRIPT_DIR/gen-classic-feeds.py" --version "$TAG" --tag "$TAG" --out-dir "$OUT_DIR" \
    --channels "$CHANNELS" --client-rev "$CLIENT_SHA" --d2-proto-rev "$PROTO_SHA" \
    --source-url "$SOURCE_URL" --realm-host "$REALM_HOST" --realm-trust "$REALM_TRUST" \
    --copy-artifacts "${FEED_ARGS[@]}"
note "done: $OUT_DIR/classic"
