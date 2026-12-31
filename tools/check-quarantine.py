#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Refuse quarantined files, by SHA-256, in folders, files, zip/APK archives (nested too) and git trees.

    check-quarantine.py PATH...       files, folders and archives
    check-quarantine.py --git REPO    every tracked file of a repository

Exit status: 0 clean, 1 quarantined content found, 2 the scan could not be completed.
"""
import argparse
import hashlib
import io
import os
import re
import subprocess
import sys
import zipfile
from pathlib import Path

LIST_PATH = Path(__file__).resolve().with_name("quarantine-sha256.txt")
EXPECTED_HASHES = 4234
MAX_DEPTH = 8
ARCHIVE_SUFFIXES = (".zip", ".apk", ".jar", ".aab")


class ScanError(Exception):
    pass


def load_hashes(path: Path, expected: int) -> frozenset[str]:
    try:
        text = path.read_text(encoding="ascii")
    except (OSError, UnicodeDecodeError) as e:
        raise ScanError(f"cannot read the hash list {path.name}: {e}") from e
    entries = [line for line in text.splitlines() if line and not line.startswith("#")]
    bad = [line for line in entries if not re.fullmatch(r"[0-9a-f]{64}", line)]
    unique = frozenset(entries)
    if bad or len(entries) != expected or len(unique) != expected:
        raise ScanError(
            f"{path.name} must hold exactly {expected} different SHA-256 hashes "
            f"(lines: {len(entries)}, different: {len(unique)}, malformed: {len(bad)})"
        )
    return unique


class Scanner:
    def __init__(self, hashes: frozenset[str]):
        self.hashes = hashes
        self.hits: list[str] = []
        self.count = 0

    def scan_bytes(self, data: bytes, label: str, depth: int = 0) -> None:
        self.count += 1
        if hashlib.sha256(data).hexdigest() in self.hashes:
            self.hits.append(label)
        source = io.BytesIO(data)
        claims_zip = data[:4] == b"PK\x03\x04" or label.lower().endswith(ARCHIVE_SUFFIXES)
        if not claims_zip and not zipfile.is_zipfile(source):
            return
        if depth >= MAX_DEPTH:
            raise ScanError(f"{label}: archives nested deeper than {MAX_DEPTH}")
        source.seek(0)
        try:
            with zipfile.ZipFile(source) as archive:
                for info in archive.infolist():
                    member = archive.read(info)
                    if not info.is_dir() or member or info.file_size > 0 or info.compress_size > 0:
                        self.scan_bytes(member, f"{label}!{info.filename}", depth + 1)
        except ScanError:
            raise
        except Exception as e:  # damaged, encrypted or unsupported: an unread member is not a clean one
            raise ScanError(f"{label}: cannot read the archive: {e}") from e

    def scan_file(self, path: Path, label: str) -> None:
        try:
            data = path.read_bytes()
        except OSError as e:
            raise ScanError(f"{label}: cannot read: {e.strerror}") from e
        self.scan_bytes(data, label)

    def scan_path(self, path: Path) -> None:
        if path.is_file():
            self.scan_file(path, str(path))
        elif path.is_dir():

            def fail(e: OSError):
                raise ScanError(f"cannot list {e.filename}: {e.strerror}")

            for root, dirs, files in os.walk(path, onerror=fail):
                dirs.sort()
                linked = [d for d in dirs if os.path.islink(os.path.join(root, d))]
                if linked:
                    raise ScanError(f"{os.path.join(root, linked[0])}: a linked folder is not scanned; give its target")
                for name in sorted(files):
                    item = Path(root) / name
                    self.scan_file(item, str(item))
        else:
            raise ScanError(f"{path}: no such file or folder")

    def scan_git(self, repo: Path) -> None:
        proc = subprocess.run(
            ["git", "--no-optional-locks", "-C", str(repo), "ls-files", "-z", "--stage", "--full-name", "--", ":/"],
            capture_output=True,
        )
        if proc.returncode != 0:
            raise ScanError(f"git ls-files failed: {proc.stderr.decode(errors='replace').strip()}")
        entries = [entry for entry in proc.stdout.split(b"\0") if entry]
        if not entries:
            raise ScanError(f"{repo}: no tracked files")
        top = subprocess.run(
            ["git", "--no-optional-locks", "-C", str(repo), "rev-parse", "--show-toplevel"],
            capture_output=True,
            check=True,
        ).stdout.rstrip(b"\n")
        blobs = subprocess.Popen(
            ["git", "-C", str(repo), "cat-file", "--batch"], stdin=subprocess.PIPE, stdout=subprocess.PIPE
        )
        try:
            for entry in entries:
                meta, raw_name = entry.split(b"\t", 1)
                mode, oid, _stage = meta.split()
                name = os.fsdecode(raw_name)
                if mode == b"160000":
                    raise ScanError(f"{name}: a submodule is not scanned")
                # The staged content is what a commit takes; the working file is what a package takes.
                blobs.stdin.write(oid + b"\n")
                blobs.stdin.flush()
                header = blobs.stdout.readline().split()
                if len(header) != 3:
                    raise ScanError(f"{name}: cannot read the staged content")
                staged = blobs.stdout.read(int(header[2]) + 1)[:-1]
                self.scan_bytes(staged, name)
                working = Path(os.fsdecode(top)) / name
                if mode != b"120000" and working.is_file():
                    data = working.read_bytes()
                    if data != staged:
                        self.scan_bytes(data, f"{name} (working copy)")
        finally:
            blobs.stdin.close()
            blobs.stdout.close()
            blobs.wait()


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--git", action="store_true", help="scan the tracked files of each PATH repository")
    parser.add_argument("paths", nargs="+", type=Path, metavar="PATH")
    args = parser.parse_args(argv)
    try:
        scanner = Scanner(load_hashes(LIST_PATH, EXPECTED_HASHES))
        for path in args.paths:
            if args.git:
                scanner.scan_git(path)
            else:
                scanner.scan_path(path)
    except (ScanError, OSError, subprocess.CalledProcessError) as e:
        print(f"ERROR: quarantine scan incomplete: {e}", file=sys.stderr)
        return 2
    for hit in scanner.hits:
        print(f"QUARANTINED: {hit}", file=sys.stderr)
    if scanner.hits:
        print(f"FAIL: {len(scanner.hits)} quarantined item(s)", file=sys.stderr)
        return 1
    print(f"PASS: {scanner.count} item(s) scanned, none quarantined")
    return 0


if __name__ == "__main__":
    sys.exit(main())
