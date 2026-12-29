#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Generate or verify third-party Rust crate notices from `cargo metadata --locked` in client/NOTICE.

Re-run whenever xplay/Cargo.lock changes:
    python3 android/gen-rust-notices.py
Verify NOTICE (or an APK's extracted NOTICE.txt) matches xplay/Cargo.lock:
    python3 android/gen-rust-notices.py --check --offline [--notice path/to/NOTICE.txt]
"""
import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

from crate_licences import DESKTOP_FEATURES, licence, permission

BEGIN = "<!-- BEGIN RUST CRATE NOTICES -->"
END = "<!-- END RUST CRATE NOTICES -->"
EMAIL_RE = re.compile(r"\s*(?:<[^>]*@[^>]*>|[\w.+-]+@[\w.-]+\.[A-Za-z]{2,})")
SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent


def clean_authors(authors):
    cleaned = []
    for a in authors:
        s = EMAIL_RE.sub("", a).strip()
        if s:
            cleaned.append(s)
    return ", ".join(cleaned)


def render_notice_block(manifest_path: Path, cargo: str, toolchain: str, offline: bool):
    cmd = [cargo]
    if toolchain:
        cmd.append(f"+{toolchain}")
    cmd.extend(["metadata", "--format-version", "1", "--locked", *DESKTOP_FEATURES])
    if offline:
        cmd.append("--offline")
    cmd.extend(["--manifest-path", str(manifest_path)])
    proc = subprocess.run(cmd, check=True, capture_output=True, text=True)
    meta = json.loads(proc.stdout)

    packages = sorted(meta["packages"], key=lambda p: (p["name"].lower(), p["version"]))
    lines = []
    third_party = []
    local_crates = []
    for pkg in packages:
        name = pkg["name"]
        ver = pkg["version"]
        repo = pkg.get("repository") or pkg.get("homepage") or ""
        authors = clean_authors(pkg.get("authors") or [])
        is_local = pkg.get("source") is None
        entry = f"- `{name}` {ver} — {licence(pkg)}"
        if authors:
            entry += f" — {authors}"
        if repo:
            entry += f" ({repo})"
        if permission(pkg):
            entry += " — only in the Linux and Windows builds"
        if is_local:
            local_crates.append(entry)
        else:
            third_party.append(entry)

    lines.append(f"Total crates in dependency graph: {len(local_crates)} workspace/local, {len(third_party)} third-party.")
    lines.append("")
    if local_crates:
        lines.append("### Local / Realm Crates")
        lines.extend(local_crates)
        lines.append("")
    lines.append("### Third-Party Crates")
    lines.extend(third_party)

    block = f"{BEGIN}\n" + "\n".join(lines) + f"\n{END}"
    return block, len(local_crates), len(third_party)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--manifest-path",
        default=str(REPO_ROOT / "xplay" / "Cargo.toml"),
        help="Path to the Rust workspace Cargo.toml (default: xplay/Cargo.toml)",
    )
    ap.add_argument(
        "--notice",
        default=str(REPO_ROOT / "NOTICE"),
        help="Path to NOTICE file to update or check (default: NOTICE)",
    )
    ap.add_argument("--cargo", default="cargo", help="Cargo executable")
    ap.add_argument(
        "--toolchain",
        default=os.environ.get("D2_RUST_TOOLCHAIN", "1.99.1"),
        help="Rustup toolchain (pass '' to use default cargo)",
    )
    ap.add_argument("--offline", action="store_true", help="Pass --offline to cargo metadata")
    ap.add_argument(
        "--check",
        action="store_true",
        help="Check that NOTICE matches Cargo.lock without modifying it",
    )
    args = ap.parse_args()

    block, n_local, n_tp = render_notice_block(
        Path(args.manifest_path), args.cargo, args.toolchain, args.offline
    )
    notice_path = Path(args.notice)
    text = notice_path.read_text(encoding="utf-8")
    m = re.search(rf"{re.escape(BEGIN)}.*?{re.escape(END)}", text, flags=re.S)
    if not m:
        sys.exit(f"Missing {BEGIN} / {END} markers in {notice_path}")

    if args.check:
        if m.group(0) != block:
            old_lines = set(m.group(0).splitlines())
            new_lines = set(block.splitlines())
            missing = sorted(l for l in (new_lines - old_lines) if l.startswith("- `"))
            extra = sorted(l for l in (old_lines - new_lines) if l.startswith("- `"))
            print(
                f"FAIL: {notice_path} is out of date with {args.manifest_path} "
                f"(expected {n_local} local + {n_tp} third-party; "
                f"{len(missing)} missing, {len(extra)} extra). "
                f"Run: python3 android/gen-rust-notices.py",
                file=sys.stderr,
            )
            for l in missing[:10]:
                print(f"  missing: {l}", file=sys.stderr)
            for l in extra[:10]:
                print(f"  extra:   {l}", file=sys.stderr)
            sys.exit(1)
        print(f"OK: {notice_path} matches xplay/Cargo.lock ({n_local} local + {n_tp} third-party crates).")
        return

    updated = text[: m.start()] + block + text[m.end() :]
    notice_path.write_text(updated, encoding="utf-8")
    print(f"Updated {notice_path}: {n_local} local + {n_tp} third-party crates.")


if __name__ == "__main__":
    main()
