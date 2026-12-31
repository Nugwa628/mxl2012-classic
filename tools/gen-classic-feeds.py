#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Writes the Classic (1.14d) CDN release manifest and channel feeds (schemaVersion 1).

Every path in the output is relative to the CDN site root (https://files.wyrd.games/median-xl-2012/,
mirror https://dl.wyrd.games/median-xl-2012/); upload the content of --out-dir to that root.
"""
import argparse
import contextlib
import datetime
import hashlib
import ipaddress
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import urllib.parse
import zipfile
from pathlib import Path

PRODUCT = "median-xl-2012-classic"
NAME = "Median XL 2012 Classic (1.14d)"
SOURCE_URL = "https://github.com/Nugwa628/mxl2012-classic"
CHANNELS = ("stable", "test")
REQUIRED_BASE_MPQS = ["d2char.mpq", "d2data.mpq", "d2exp.mpq", "d2music.mpq",
                      "d2sfx.mpq", "d2speech.mpq", "d2xmusic.mpq", "d2xtalk.mpq"]
PATCH_ID = "median-v005"
PATCH_FILENAME = "Patch_D2.mpq"
PATCH_PATH = "classic/patches/median-v005/Patch_D2.mpq"
PATCH_SIZE = 168375551
PATCH_SHA256 = "5a9da6ea9aa0cf229a011407a1ece89f56652fb7079c4328ffb4e6b7696b1f9b"
OVERLAY_ID = "warlock-v1"
OVERLAY_FILENAME = "warlock_overlay.mpq"
MPQ_MAGIC = (b"MPQ\x1a", b"MPQ\x1b")
DESKTOP = ("windows-x64", "linux-x64", "macos-arm64", "macos-x64")
EXE_CANDIDATES = {
    "windows": ("mxl2012-pocket.exe",),
    "linux": ("diablo2", "mxl2012-pocket"),
    "macos": ("diablo2", "mxl2012-pocket"),
}
CHUNK = 1 << 20


class FeedError(Exception):
    pass


def hash_stream(stream):
    """(size, sha256, has MPQ magic at any 512-byte aligned offset of the stream)."""
    digest = hashlib.sha256()
    size, mpq, tail = 0, False, b""
    while chunk := stream.read(CHUNK):
        digest.update(chunk)
        size += len(chunk)
        data = tail + chunk
        whole = len(data) - len(data) % 512
        mpq = mpq or any(data[o:o + 4] in MPQ_MAGIC for o in range(0, whole, 512))
        tail = data[whole:]
    return size, digest.hexdigest(), mpq or tail[:4] in MPQ_MAGIC


def hash_file(path):
    with open(path, "rb") as f:
        size, sha, _ = hash_stream(f)
    return size, sha


def member_problem(info):
    name = info.orig_filename
    if "\0" in name:
        return "NUL byte in name"
    if "\\" in name:
        return "backslash in name"
    if name.startswith("/") or re.match(r"[A-Za-z]:", name):
        return "absolute path"
    parts = name[:-1].split("/") if name.endswith("/") else name.split("/")
    if any(p in ("", ".", "..") for p in parts):
        return "path traversal or empty path component"
    if stat.S_ISLNK(info.external_attr >> 16):
        return "symlink"
    if info.flag_bits & 0x1:
        return "encrypted entry"
    if name.rstrip("/. ").lower().endswith(".mpq"):
        return "MPQ file name"
    return None


def inspect_archive(path, case_insensitive=True):
    """Validates every member; returns [{path, size, sha256, mode}] for the files, sorted by path."""
    if not path.is_file():
        raise FeedError(f"{path.name}: artifact not found")
    files, seen = [], set()
    try:
        with zipfile.ZipFile(path) as zf:
            for info in zf.infolist():
                problem = member_problem(info)
                if problem:
                    raise FeedError(f"{path.name}: refused member {info.orig_filename!r}: {problem}")
                key = info.filename.rstrip("/").lower() if case_insensitive else info.filename.rstrip("/")
                if key in seen:
                    raise FeedError(f"{path.name}: refused duplicate member {info.filename!r}")
                seen.add(key)
                with zf.open(info) as stream:
                    size, sha, mpq = hash_stream(stream)
                if mpq:
                    raise FeedError(f"{path.name}: refused member {info.filename!r}: MPQ magic bytes")
                if not info.is_dir():
                    files.append({"path": info.filename, "size": size, "sha256": sha,
                                  "mode": info.external_attr >> 16})
    except (zipfile.BadZipFile, NotImplementedError, RuntimeError) as e:
        raise FeedError(f"{path.name}: not a readable zip: {e}") from None
    return sorted(files, key=lambda f: f["path"])


def detect_exe(files, system, override, archive):
    names = {f["path"] for f in files}
    if override:
        if override not in names:
            raise FeedError(f"{archive}: executable {override!r} is not in the archive")
        return override
    found = [n for n in EXE_CANDIDATES[system] if n in names]
    if len(found) != 1:
        wanted = " or ".join(EXE_CANDIDATES[system])
        raise FeedError(f"{archive}: expected exactly one of {wanted}, found {found or 'none'} (use --{system}-exe)")
    return found[0]


def desktop_platform(platform, source, archive_path, override):
    system = platform.split("-")[0]
    files = inspect_archive(source)
    exe = detect_exe(files, system, override, source.name)
    listed = []
    for f in files:
        entry = {"path": f["path"], "size": f["size"], "sha256": f["sha256"]}
        if system != "windows" and (f["mode"] & 0o111 or f["path"] == exe):
            entry["executable"] = True
        listed.append(entry)
    size, sha = hash_file(source)
    return {"archivePath": archive_path, "size": size, "sha256": sha, "exe": exe, "files": listed}


def find_tool(name):
    sdk = os.environ.get("ANDROID_SDK_ROOT")
    if sdk:
        def version(p):
            return [int(n) for n in re.findall(r"\d+", p.parent.name)]
        found = sorted((p for p in Path(sdk, "build-tools").glob(f"*/{name}") if p.is_file()), key=version)
        if found:
            return str(found[-1])
    path = shutil.which(name)
    if not path:
        raise FeedError(f"{name} not found: set ANDROID_SDK_ROOT, put it on PATH, or pass the --android-* overrides")
    return path


def run_tool(name, *args):
    r = subprocess.run([find_tool(name), *args], capture_output=True, text=True, errors="replace")
    if r.returncode:
        raise FeedError(f"{name} failed (exit {r.returncode}): {(r.stderr or r.stdout).strip()[:400]}")
    return r.stdout


def android_platform(args, source, apk_path):
    # Android APKs are read case-sensitively by AssetManager and aapt2 resource
    # optimization emits case-differing short names such as res/ZR.png and res/zr.png.
    files = inspect_archive(source, case_insensitive=False)
    code, name = args.android_version_code, args.android_version_name
    if code is None or name is None:
        badging = run_tool("aapt2", "dump", "badging", str(source))
        line = next((ln for ln in badging.splitlines() if ln.startswith("package:")), "")
        found_code = re.search(r" versionCode='(\d+)'", line)
        found_name = re.search(r" versionName='([^']+)'", line)
        if (code is None and not found_code) or (name is None and not found_name):
            raise FeedError(f"{source.name}: aapt2 reports no versionCode/versionName")
        code = int(found_code.group(1)) if code is None else code
        name = found_name.group(1) if name is None else name
    cert = args.android_signing_cert_sha256
    if cert is None:
        out = run_tool("apksigner", "verify", "--print-certs", str(source))
        digests = {m.group(1) for ln in out.splitlines() if not ln.startswith("Source Stamp")
                   for m in [re.search(r"certificate SHA-256 digest: ([0-9a-f]{64})$", ln.strip())] if m}
        if len(digests) != 1:
            raise FeedError(f"{source.name}: expected one signing certificate, apksigner reports {len(digests)}")
        cert = digests.pop()
    if args.android_abis is not None:
        abis = [a for a in args.android_abis.split(",") if a]
    else:
        abis = sorted({m.group(1) for f in files for m in [re.match(r"lib/([^/]+)/[^/]+\.so$", f["path"])] if m})
    if not abis:
        raise FeedError(f"{source.name}: no lib/<abi>/*.so in the APK")
    if code < 1:
        raise FeedError("Android versionCode must be positive")
    size, sha = hash_file(source)
    return {"versionCode": code, "versionName": name, "apkPath": apk_path, "size": size, "sha256": sha,
            "abis": abis, "signingCertSha256": cert}


def dump(data):
    return (json.dumps(data, indent=2) + "\n").encode("utf-8")


@contextlib.contextmanager
def atomic_output(target):
    """An exclusively created temporary file that replaces target only if the block succeeds."""
    target.parent.mkdir(parents=True, exist_ok=True)
    handle = tempfile.NamedTemporaryFile(dir=target.parent, prefix=f".{target.name}.", suffix=".tmp", delete=False)
    temp = Path(handle.name)
    try:
        with handle:
            yield handle
        os.chmod(temp, 0o644)
        os.replace(temp, target)
    except BaseException:
        temp.unlink(missing_ok=True)
        raise


def write_atomic(path, data):
    with atomic_output(path) as out:
        out.write(data)


def copy_artifact(source, target, sha, expected_size=None):
    with atomic_output(target) as out:
        with open(source, "rb") as f:
            shutil.copyfileobj(f, out, CHUNK)
        out.flush()
        copied_size, copied_sha = hash_file(out.name)
        if copied_sha != sha or (expected_size is not None and copied_size != expected_size):
            raise FeedError(f"{source.name}: changed while being copied")


def check_url(value, what):
    """Public https URL without credentials, query or fragment; the value is never put in an error."""
    refused = FeedError(f"invalid {what} (value not shown): need a public https URL "
                        "without credentials, query or fragment")
    if any(c <= " " or c in "\\?#\x7f" for c in value):
        raise refused
    try:
        url = urllib.parse.urlsplit(value)
        host = (url.hostname or "").rstrip(".")
        url.port
    except ValueError:
        raise refused from None
    if url.scheme != "https" or not host or "@" in url.netloc:
        raise refused
    if host == "localhost" or host.endswith(".localhost") or any(w in host for w in ("unconfigured", "placeholder", "todo")):
        raise refused
    try:
        address = ipaddress.ip_address(host)
    except ValueError:
        return
    if address.is_loopback or address.is_unspecified:
        raise refused


def check(value, pattern, what):
    if not re.fullmatch(pattern, value):
        raise FeedError(f"invalid {what}: {value!r}")


def validate(args):
    safe = r"(?!.*\.\.)[A-Za-z0-9][A-Za-z0-9._-]*"
    check(args.version, safe, "--version")
    check(args.tag, safe, "--tag")
    check(args.client_rev, r"[0-9a-f]{40}", "--client-rev")
    check(args.d2_proto_rev, r"[0-9a-f]{40}", "--d2-proto-rev")
    check(args.realm_trust, r"(?!0{64})[0-9a-f]{64}", "--realm-trust")
    check(args.realm_host, r"[A-Za-z0-9.-]+(:\d{1,5})?", "--realm-host")
    check_url(args.source_url, "--source-url")
    check_url(args.release_notes_url, "--release-notes-url")
    check(args.patch_id, safe, "--patch-id")
    check(args.patch_filename, safe, "--patch-filename")
    check(args.patch_path, rf"{safe}(/{safe})*", "--patch-path")
    check(args.patch_sha256, r"[0-9a-f]{64}", "--patch-sha256")
    check(args.published_at, r"\d{4}-\d\d-\d\dT\d\d:\d\d:\d\dZ", "--published-at")
    if args.android_signing_cert_sha256 is not None:
        check(args.android_signing_cert_sha256, r"[0-9a-f]{64}", "--android-signing-cert-sha256")
    if args.patch_id == PATCH_ID:
        locked = {"--patch-filename": (args.patch_filename, PATCH_FILENAME), "--patch-path": (args.patch_path, PATCH_PATH),
                  "--patch-size": (args.patch_size, PATCH_SIZE), "--patch-sha256": (args.patch_sha256, PATCH_SHA256)}
        wrong = [name for name, (value, expected) in locked.items() if value != expected]
        if wrong:
            raise FeedError(f"{', '.join(wrong)} contradicts the locked {PATCH_ID} patch")
    channels = args.channels.split(",")
    if len(set(channels)) != len(channels) or any(c not in CHANNELS for c in channels):
        raise FeedError(f"invalid --channels {args.channels!r}: use {', '.join(CHANNELS)}")
    if has_warlock_overlay(args):
        overlay_id = args.warlock_overlay_id or OVERLAY_ID
        overlay_filename = args.warlock_overlay_filename
        overlay_path = args.warlock_overlay_path or f"classic/patches/{overlay_id}/{overlay_filename}"
        check(overlay_id, safe, "--warlock-overlay-id")
        check(overlay_filename, safe, "--warlock-overlay-filename")
        if overlay_filename.lower() != OVERLAY_FILENAME:
            raise FeedError(f"invalid --warlock-overlay-filename: must be {OVERLAY_FILENAME!r}")
        check(overlay_path, rf"{safe}(/{safe})*", "--warlock-overlay-path")
        if args.warlock_overlay_sha256 is not None:
            check(args.warlock_overlay_sha256, r"[0-9a-f]{64}", "--warlock-overlay-sha256")
        if args.warlock_overlay_size is not None and args.warlock_overlay_size <= 0:
            raise FeedError("invalid --warlock-overlay-size: must be positive")
        if args.warlock_overlay_file is None and (
            args.warlock_overlay_size is None or args.warlock_overlay_sha256 is None
        ):
            raise FeedError("warlock overlay requires --warlock-overlay-file or both --warlock-overlay-size and --warlock-overlay-sha256")
    return channels


def has_warlock_overlay(args):
    return (
        any(
            getattr(args, attr) is not None
            for attr in (
                "warlock_overlay_file",
                "warlock_overlay_id",
                "warlock_overlay_path",
                "warlock_overlay_size",
                "warlock_overlay_sha256",
            )
        )
        or args.warlock_overlay_optional
    )


def resolve_warlock_overlay(args):
    if not has_warlock_overlay(args):
        return None
    overlay_id = args.warlock_overlay_id or OVERLAY_ID
    overlay_filename = args.warlock_overlay_filename
    overlay_path = args.warlock_overlay_path or f"classic/patches/{overlay_id}/{overlay_filename}"
    size, sha = args.warlock_overlay_size, args.warlock_overlay_sha256
    if args.warlock_overlay_file:
        if not args.warlock_overlay_file.is_file():
            raise FeedError("--warlock-overlay-file not found")
        fsize, fsha = hash_file(args.warlock_overlay_file)
        if fsize <= 0:
            raise FeedError("--warlock-overlay-file is empty")
        if (size is not None and size != fsize) or (sha is not None and sha != fsha):
            raise FeedError(
                f"--warlock-overlay-file does not match: size {fsize} sha256 {fsha}, "
                f"expected size {size} sha256 {sha}"
            )
        size, sha = fsize, fsha
    return {
        "id": overlay_id,
        "filename": overlay_filename,
        "path": overlay_path,
        "size": size,
        "sha256": sha,
        "required": not args.warlock_overlay_optional,
    }


def generate(args):
    args.tag = args.tag or args.version
    args.release_notes_url = args.release_notes_url or f"{args.source_url}/releases/tag/{args.tag}"
    args.published_at = args.published_at or datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    channels = validate(args)

    if args.patch_file:
        if not args.patch_file.is_file():
            raise FeedError("--patch-file not found")
        size, sha = hash_file(args.patch_file)
        if (size, sha) != (args.patch_size, args.patch_sha256):
            raise FeedError(f"--patch-file does not match: size {size} sha256 {sha}, "
                            f"expected size {args.patch_size} sha256 {args.patch_sha256}")

    overlay = resolve_warlock_overlay(args)

    release = f"classic/releases/{args.version}"
    platforms, artifacts = {}, []
    for platform in DESKTOP:
        source = getattr(args, platform.replace("-", "_") + "_zip" if platform.startswith("macos")
                         else platform.split("-")[0] + "_zip")
        if not source:
            continue
        target = f"{release}/mxl2012-classic-{args.version}-{platform}.zip"
        override = getattr(args, platform.split("-")[0] + "_exe")
        platforms[platform] = desktop_platform(platform, source, target, override)
        artifacts.append((source, target, platforms[platform]["sha256"]))
    if args.android_apk:
        target = f"{release}/mxl2012-classic-{args.version}-android.apk"
        platforms["android-universal"] = android_platform(args, args.android_apk, target)
        artifacts.append((args.android_apk, target, platforms["android-universal"]["sha256"]))
    if not platforms:
        raise FeedError("no artifacts: pass at least one --*-zip or --android-apk")

    patch = {"id": args.patch_id, "filename": args.patch_filename, "path": args.patch_path,
             "size": args.patch_size, "sha256": args.patch_sha256}
    manifest_obj = {
        "schemaVersion": 1, "product": PRODUCT, "name": NAME, "version": args.version, "tag": args.tag,
        "publishedAt": args.published_at, "sourceUrl": args.source_url, "releaseNotesUrl": args.release_notes_url,
        "revisions": {"client": args.client_rev, "d2Proto": args.d2_proto_rev},
        "realm": {"host": args.realm_host, "trustSha256": args.realm_trust},
        "requiredBaseMpqs": REQUIRED_BASE_MPQS, "patch": patch,
    }
    if overlay is not None:
        manifest_obj["warlockOverlay"] = overlay
    manifest_obj["platforms"] = platforms
    manifest = dump(manifest_obj)
    manifest_path = f"{release}/manifest.json"

    if args.copy_artifacts:
        for source, target, sha in artifacts:
            copy_artifact(source, args.out_dir / target, sha)
        if overlay is not None and args.warlock_overlay_file is not None:
            copy_artifact(args.warlock_overlay_file, args.out_dir / overlay["path"],
                          overlay["sha256"], overlay["size"])
    write_atomic(args.out_dir / manifest_path, manifest)
    if args.copy_artifacts:
        sums = [(sha, Path(target).name) for _, target, sha in artifacts]
        sums.append((hashlib.sha256(manifest).hexdigest(), "manifest.json"))
        write_atomic(args.out_dir / release / "SHA256SUMS.txt",
                     "".join(f"{sha}  {name}\n" for sha, name in sums).encode("ascii"))

    # Feeds go last: they point at everything written above.
    for channel in channels:
        feed = {"schemaVersion": 1, "product": PRODUCT, "channel": channel, "version": args.version,
                "publishedAt": args.published_at, "manifest": manifest_path,
                "manifestSha256": hashlib.sha256(manifest).hexdigest(),
                "releaseNotesUrl": args.release_notes_url, "patch": patch}
        if overlay is not None:
            feed["warlockOverlay"] = overlay
        apk = platforms.get("android-universal")
        if apk:
            feed["android"] = {"versionCode": apk["versionCode"], "versionName": apk["versionName"],
                               "path": apk["apkPath"], "size": apk["size"], "sha256": apk["sha256"],
                               "downloadPageUrl": args.release_notes_url}
        write_atomic(args.out_dir / f"classic/channels/{channel}.json", dump(feed))
    return sorted(platforms), channels


def parser():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--version", required=True)
    ap.add_argument("--tag")
    ap.add_argument("--out-dir", type=Path, required=True)
    ap.add_argument("--channels", default="stable,test")
    ap.add_argument("--client-rev", required=True)
    ap.add_argument("--d2-proto-rev", required=True)
    ap.add_argument("--source-url", default=SOURCE_URL)
    ap.add_argument("--release-notes-url")
    ap.add_argument("--realm-host", default=os.environ.get("D2_REALM_HOST", ""), help="host:port (or D2_REALM_HOST)")
    ap.add_argument("--realm-trust", required=True)
    for name in ("windows-zip", "linux-zip", "android-apk", "macos-arm64-zip", "macos-x64-zip", "patch-file",
                 "warlock-overlay-file"):
        ap.add_argument(f"--{name}", type=Path)
    for name in ("windows-exe", "linux-exe", "macos-exe", "android-version-name",
                 "android-signing-cert-sha256", "android-abis", "published-at",
                 "warlock-overlay-id", "warlock-overlay-path", "warlock-overlay-sha256"):
        ap.add_argument(f"--{name}")
    ap.add_argument("--android-version-code", type=int)
    ap.add_argument("--patch-id", default=PATCH_ID)
    ap.add_argument("--patch-filename", default=PATCH_FILENAME)
    ap.add_argument("--patch-path", default=PATCH_PATH)
    ap.add_argument("--patch-size", type=int, default=PATCH_SIZE)
    ap.add_argument("--patch-sha256", default=PATCH_SHA256)
    ap.add_argument("--warlock-overlay-filename", default=OVERLAY_FILENAME)
    ap.add_argument("--warlock-overlay-size", type=int)
    ap.add_argument("--warlock-overlay-optional", action="store_true")
    ap.add_argument("--copy-artifacts", action="store_true")
    return ap


def main(argv=None):
    args = parser().parse_args(argv)
    try:
        platforms, channels = generate(args)
    except (FeedError, OSError) as e:
        print(f"gen-classic-feeds: {e}", file=sys.stderr)
        return 1
    print(f"gen-classic-feeds: {args.version}: platforms {', '.join(platforms)}; channels {', '.join(channels)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
