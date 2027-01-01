#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Collect full third-party licence texts for vendored 3rdparty/ libraries and linked Rust crates
into a single bundled file (THIRD_PARTY_LICENSES.txt) shipped inside the APK.

Re-run whenever xplay/Cargo.lock or 3rdparty/ changes:
    python3 android/gen-third-party-licenses.py --offline
Verify THIRD_PARTY_LICENSES.txt (or an APK's extracted asset) matches current sources:
    python3 android/gen-third-party-licenses.py --check --offline [--output path/to/file]
"""
import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
from pathlib import Path

from crate_licences import licence

SCRIPT_DIR = Path(__file__).resolve().parent
REPO_ROOT = SCRIPT_DIR.parent

TARGETS = (
    "aarch64-linux-android",
    "x86_64-linux-android",
    "x86_64-unknown-linux-gnu",
    "x86_64-pc-windows-msvc",
)

EMAIL_RE = re.compile(r"\s*(?:<[^>]*@[^>]*>|[\w.+-]+@[\w.-]+\.[A-Za-z]{2,})")

THIRDPARTY_SPECS = [
    ("blast (zlib contrib/blast 1.2)", "3rdparty/blast/LICENSE", "zlib"),
    ("doctest", "3rdparty/doctest/LICENSE.txt", "MIT"),
    ("Iblis-Engine (adapted portions)", "LICENSE-GPL-3.0.txt", "GPL-3.0-only"),
    ("Iblis-Engine notice: D2MOO", "3rdparty/iblis-engine/NOTICE-D2MOO.txt", "MIT"),
    ("Iblis-Engine notice: Iblis-Codex", "3rdparty/iblis-engine/NOTICE-IBLIS-CODEX.txt", "MIT"),
    ("Iblis-Engine notice: SDL", "3rdparty/iblis-engine/NOTICE-SDL.txt", "Zlib"),
    ("Iblis-Engine notice: zlib", "3rdparty/iblis-engine/NOTICE-ZLIB.txt", "Zlib"),
    ("Iblis-2R-Debug (adapted portions)", "3rdparty/iblis-2r-debug/LICENSE", "MIT"),
    ("Iblis-2R-Debug notice: D2MOO", "3rdparty/iblis-2r-debug/NOTICE-D2MOO.txt", "MIT"),
    ("libbacktrace", "3rdparty/libbacktrace/LICENSE", "BSD-3-Clause"),
    ("MoreFiles", "3rdparty/MoreFiles/LICENSE", "Apple-MoreFiles"),
    ("stb_image_write", "3rdparty/stb/stb_image_write.h", "MIT OR Unlicense"),
    ("zlib", "3rdparty/zlib/LICENSE", "Zlib"),
    ("zstd", "3rdparty/zstd/LICENSE", "BSD-3-Clause"),
]


def normalize_text(raw: str) -> str:
    text = raw.replace("\r\n", "\n").replace("\r", "\n").strip()
    # Strip raw e-mail addresses so public-repo checks stay clean while keeping names/copyright lines intact.
    text = EMAIL_RE.sub("", text)
    return text


def extract_stb_license(path: Path) -> str:
    text = path.read_text(encoding="utf-8", errors="replace")
    marker = "This software is available under 2 licenses"
    idx = text.rfind(marker)
    if idx < 0:
        raise RuntimeError(f"Could not locate license block in {path}")
    block = text[idx:]
    end = block.rfind("*/")
    if end >= 0:
        block = block[:end]
    return normalize_text(block)


def collect_linked_crates(manifest_path: Path, cargo: str, toolchain: str, offline: bool):
    by_id = {}
    for target in TARGETS:
        cmd = [cargo]
        if toolchain:
            cmd.append(f"+{toolchain}")
        cmd.extend(["metadata", "--format-version", "1", "--locked"])
        if offline:
            cmd.append("--offline")
        cmd.extend(["--filter-platform", target, "--manifest-path", str(manifest_path)])
        proc = subprocess.run(cmd, check=True, capture_output=True, text=True)
        meta = json.loads(proc.stdout)
        pkgs = {p["id"]: p for p in meta["packages"]}
        nodes = {n["id"]: n for n in meta["resolve"]["nodes"]}
        root_id = next(p["id"] for p in meta["packages"] if p["name"] == "xplay-ffi")
        visited = set()
        stack = [root_id]
        while stack:
            nid = stack.pop()
            if nid in visited:
                continue
            visited.add(nid)
            for dep in nodes[nid].get("deps", []):
                kinds = [dk.get("kind") for dk in dep.get("dep_kinds", [])]
                if None in kinds or not kinds:
                    stack.append(dep["pkg"])
        for pid in visited:
            pkg = pkgs[pid]
            if pkg.get("source") is not None:
                by_id[pid] = pkg
    return sorted(by_id.values(), key=lambda p: (p["name"].lower(), p["version"]))


def find_crate_license_files(pkg: dict):
    crate_dir = Path(pkg["manifest_path"]).parent
    lic_file_field = pkg.get("license_file")
    files = []
    for entry in sorted(crate_dir.iterdir(), key=lambda p: p.name.lower()):
        if not entry.is_file():
            continue
        upper = entry.name.upper()
        if (
            upper.startswith(("LICENSE", "LICENCE", "COPYING", "NOTICE", "COPYRIGHT", "UNLICENSE"))
            or (lic_file_field and entry.name == lic_file_field)
        ):
            files.append(entry)
    return files


def is_boilerplate_standard_license(text: str) -> str | None:
    """Identify identical verbatim standard license texts without crate-specific copyright notices
    so we can store one full canonical copy in the appendix instead of repeating 11 KB 60 times.
    Any file with a copyright line or custom header is NEVER deduplicated.
    """
    head_norm = re.sub(r"\s+", " ", text[:300]).strip()
    if head_norm.startswith("Apache License Version 2.0, January 2004"):
        # Only deduplicate if the crate didn't include a bespoke copyright notice.
        custom = [
            l.strip()
            for l in text.splitlines()
            if re.search(r"copyright\s+(?:\(c\)|©|\d{4})", l, re.I)
            and "yyyy" not in l.lower()
            and "name of copyright owner" not in l.lower()
        ]
        if not custom:
            return "Apache-2.0"
    if head_norm.startswith("This is free and unencumbered software released into the public domain."):
        return "Unlicense"
    return None


def generate_bundle(manifest_path: Path, cargo: str, toolchain: str, offline: bool):
    linked = collect_linked_crates(manifest_path, cargo, toolchain, offline)

    out = []
    out.append("mxl2012-pocket — Third-Party Full Licence Texts")
    out.append("===============================================")
    out.append("")
    out.append(
        "This file collects the full copyright notices and licence texts of the vendored "
        "C/C++ libraries under 3rdparty/, of the sources that portions are adapted from, "
        "and of the third-party Rust crates linked into "
        "mxl2012-pocket (xplay-ffi across Android, Linux, and Windows targets). "
        "See LICENSE-AGPL-3.0.txt for the project licence, LICENSE-GPL-3.0.txt for the "
        "GPL-3.0-only portions, and NOTICE.txt for D2Pocket, "
        "Redivivus, SDL3, Mbed TLS, and the complete Cargo.lock crate inventory."
    )
    out.append("")

    # Section 1: Vendored 3rdparty/ C/C++ libraries
    out.append("========================================================================")
    out.append(f"PART 1: VENDORED LIBRARIES AND ADAPTED SOURCES ({len(THIRDPARTY_SPECS)} texts)")
    out.append("========================================================================")
    out.append("")
    for name, rel_path, spdx in THIRDPARTY_SPECS:
        src = REPO_ROOT / rel_path
        if not src.is_file():
            raise RuntimeError(f"Missing vendored library license source: {src}")
        if rel_path.endswith(".h"):
            body = extract_stb_license(src)
        else:
            body = normalize_text(src.read_text(encoding="utf-8", errors="replace"))
        out.append(f"--- {name} ({spdx}) [{rel_path}] ---")
        out.append(body)
        out.append("")

    # Section 2: Linked third-party Rust crates
    out.append("========================================================================")
    out.append(f"PART 2: LINKED THIRD-PARTY RUST CRATES ({len(linked)} crates)")
    out.append("========================================================================")
    out.append("")

    standard_texts: dict[str, str] = {}
    for pkg in linked:
        name = pkg["name"]
        ver = pkg["version"]
        lic = licence(pkg)
        repo = pkg.get("repository") or pkg.get("homepage") or ""
        lfiles = find_crate_license_files(pkg)
        header = f"--- {name} {ver} ({lic})"
        if repo:
            header += f" — {repo}"
        header += " ---"
        out.append(header)
        if not lfiles:
            out.append(
                f"No standalone LICENSE file packaged in crate archive; declared Cargo.toml license: {lic}. "
                "See Standard License Texts appendix below."
            )
            out.append("")
            continue
        for lf in lfiles:
            body = normalize_text(lf.read_text(encoding="utf-8", errors="replace"))
            std_key = is_boilerplate_standard_license(body)
            if std_key is not None:
                standard_texts.setdefault(std_key, body)
                out.append(f"[{lf.name}]: Standard {std_key} licence text (included in full in Part 3 below).")
            else:
                out.append(f"[{lf.name}]:")
                out.append(body)
        out.append("")

    # Section 3: Standard boilerplate licence texts referenced above
    if standard_texts:
        out.append("========================================================================")
        out.append("PART 3: STANDARD LICENCE TEXTS REFERENCED ABOVE")
        out.append("========================================================================")
        out.append("")
        for key in sorted(standard_texts):
            out.append(f"=== STANDARD LICENCE TEXT: {key} ===")
            out.append(standard_texts[key])
            out.append("")

    return "\n".join(out).rstrip() + "\n", len(THIRDPARTY_SPECS), len(linked)


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument(
        "--manifest-path",
        default=str(REPO_ROOT / "xplay" / "Cargo.toml"),
        help="Path to xplay/Cargo.toml",
    )
    ap.add_argument(
        "--output",
        default=str(REPO_ROOT / "THIRD_PARTY_LICENSES.txt"),
        help="Output/check path (default: THIRD_PARTY_LICENSES.txt)",
    )
    ap.add_argument("--cargo", default="cargo")
    ap.add_argument("--toolchain", default=os.environ.get("D2_RUST_TOOLCHAIN", "1.99.1"))
    ap.add_argument("--offline", action="store_true")
    ap.add_argument("--check", action="store_true", help="Verify file matches current 3rdparty/ and Cargo.lock")
    args = ap.parse_args()

    expected, n_3p, n_crates = generate_bundle(
        Path(args.manifest_path), args.cargo, args.toolchain, args.offline
    )
    out_path = Path(args.output)
    if args.check:
        if not out_path.is_file():
            sys.exit(f"FAIL: missing {out_path}; run python3 android/gen-third-party-licenses.py --offline")
        actual = out_path.read_text(encoding="utf-8")
        if actual != expected:
            exp_h = hashlib.sha256(expected.encode("utf-8")).hexdigest()[:12]
            act_h = hashlib.sha256(actual.encode("utf-8")).hexdigest()[:12]
            sys.exit(
                f"FAIL: {out_path} ({act_h}) is out of date with 3rdparty/ and xplay/Cargo.lock "
                f"(expected {exp_h}: {n_3p} vendored/adapted texts + {n_crates} linked crates). "
                "Run: python3 android/gen-third-party-licenses.py --offline"
            )
        print(f"OK: {out_path} matches {n_3p} vendored/adapted texts + {n_crates} linked crates.")
        return

    out_path.write_text(expected, encoding="utf-8")
    print(f"Wrote {out_path}: {n_3p} vendored/adapted texts + {n_crates} linked crates ({len(expected)} bytes).")


if __name__ == "__main__":
    main()
