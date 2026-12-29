#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Generate third-party Rust crate notices from `cargo metadata --locked` into client/NOTICE."""
import argparse
import json
import re
import subprocess
import sys
from pathlib import Path

BEGIN = "<!-- BEGIN RUST CRATE NOTICES -->"
END = "<!-- END RUST CRATE NOTICES -->"
EMAIL_RE = re.compile(r"\s*(?:<[^>]*@[^>]*>|[\w.+-]+@[\w.-]+\.[A-Za-z]{2,})")


def clean_authors(authors):
    cleaned = []
    for a in authors:
        s = EMAIL_RE.sub("", a).strip()
        if s:
            cleaned.append(s)
    return ", ".join(cleaned)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--manifest-path", required=True, help="Path to the Rust crate Cargo.toml")
    ap.add_argument("--notice", required=True, help="Path to client/NOTICE")
    ap.add_argument("--cargo", default="cargo", help="Cargo executable (or toolchain via RUSTUP_TOOLCHAIN)")
    args = ap.parse_args()

    cmd = [args.cargo, "metadata", "--format-version", "1", "--locked", "--manifest-path", args.manifest_path]
    proc = subprocess.run(cmd, check=True, capture_output=True, text=True)
    meta = json.loads(proc.stdout)

    packages = sorted(meta["packages"], key=lambda p: (p["name"].lower(), p["version"]))
    lines = []
    third_party = []
    local_crates = []
    for pkg in packages:
        name = pkg["name"]
        ver = pkg["version"]
        lic = pkg.get("license") or pkg.get("license_file") or "UNSPECIFIED"
        repo = pkg.get("repository") or pkg.get("homepage") or ""
        authors = clean_authors(pkg.get("authors") or [])
        is_local = pkg.get("source") is None
        entry = f"- `{name}` {ver} — {lic}"
        if authors:
            entry += f" — {authors}"
        if repo:
            entry += f" ({repo})"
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
    lines.append("### Third-Party Crates (crates.io)")
    lines.extend(third_party)

    block = f"{BEGIN}\n" + "\n".join(lines) + f"\n{END}"
    notice_path = Path(args.notice)
    text = notice_path.read_text(encoding="utf-8")
    if BEGIN not in text or END not in text:
        sys.exit(f"Missing {BEGIN} / {END} markers in {notice_path}")
    updated = re.sub(rf"{re.escape(BEGIN)}.*?{re.escape(END)}", block, text, flags=re.S)
    notice_path.write_text(updated, encoding="utf-8")
    print(f"Updated {notice_path}: {len(local_crates)} local + {len(third_party)} third-party crates.")


if __name__ == "__main__":
    main()
