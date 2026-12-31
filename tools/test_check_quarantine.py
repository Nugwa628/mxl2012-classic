#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
import contextlib
import hashlib
import importlib.util
import io
import subprocess
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path
from unittest import mock

TOOL = Path(__file__).resolve().with_name("check-quarantine.py")
_spec = importlib.util.spec_from_file_location("check_quarantine", TOOL)
quarantine = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(quarantine)

BAD = b"a quarantined test payload\n"
GOOD = b"an ordinary file\n"


def zip_bytes(members: dict[str, bytes]) -> bytes:
    buffer = io.BytesIO()
    with zipfile.ZipFile(buffer, "w", zipfile.ZIP_DEFLATED) as archive:
        for name, data in members.items():
            archive.writestr(name, data)
    return buffer.getvalue()


class ScanTest(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.list = self.root / "list.txt"
        self.list.write_text(f"# comment\n# comment\n{hashlib.sha256(BAD).hexdigest()}\n", encoding="ascii")
        self.tree = self.root / "tree"
        self.tree.mkdir()

    def run_main(self, *args, expected=1):
        out, err = io.StringIO(), io.StringIO()
        with mock.patch.object(quarantine, "LIST_PATH", self.list), mock.patch.object(
            quarantine, "EXPECTED_HASHES", expected
        ), contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = quarantine.main([str(a) for a in args])
        return code, out.getvalue() + err.getvalue()

    def test_folder_hit(self):
        (self.tree / "sub").mkdir()
        (self.tree / "sub" / "renamed.bin").write_bytes(BAD)
        code, output = self.run_main(self.tree)
        self.assertEqual(code, 1)
        self.assertIn("renamed.bin", output)

    def test_zip_hit(self):
        for name in ("p.zip", "p.apk", "no-suffix"):
            with self.subTest(name):
                (self.root / name).write_bytes(zip_bytes({"a/ok": GOOD, "a/x.dcc": BAD}))
                code, output = self.run_main(self.root / name)
                self.assertEqual(code, 1)
                self.assertIn(f"{name}!a/x.dcc", output)

    def test_nested_zip_hit(self):
        inner = zip_bytes({"deep.dc6": BAD})
        (self.tree / "outer.zip").write_bytes(zip_bytes({"mid.zip": zip_bytes({"inner.zip": inner})}))
        code, output = self.run_main(self.tree)
        self.assertEqual(code, 1)
        self.assertIn("outer.zip!mid.zip!inner.zip!deep.dc6", output)

    def test_clean_pass(self):
        (self.tree / "ok.txt").write_bytes(GOOD)
        (self.tree / "ok.zip").write_bytes(zip_bytes({"ok": GOOD, "n.zip": zip_bytes({"ok": GOOD})}))
        code, output = self.run_main(self.tree)
        self.assertEqual(code, 0, output)
        self.assertIn("PASS", output)

    def test_zip_dir_entry_with_payload_hit(self):
        archive = self.root / "dir-payload.zip"
        archive.write_bytes(zip_bytes({"empty/": b"", "item/": BAD}))
        code, output = self.run_main(archive)
        self.assertEqual(code, 1)
        self.assertIn("dir-payload.zip!item/", output)

    def test_unreadable_archive_and_missing_path_fail_closed(self):
        (self.tree / "cut.zip").write_bytes(zip_bytes({"x": GOOD})[:20])
        self.assertEqual(self.run_main(self.tree)[0], 2)
        self.assertEqual(self.run_main(self.root / "absent")[0], 2)

    def test_corrupt_zip_without_extension_fails_closed(self):
        raw = bytearray(zip_bytes({"a.txt": b"x" * 200}))
        raw[35:45] = bytes(b ^ 0xFF for b in raw[35:45])
        sfx = self.root / "prefixed-corrupt"
        sfx.write_bytes(b"SFX-PREFIX!" + bytes(raw))
        self.assertTrue(zipfile.is_zipfile(sfx))
        self.assertEqual(self.run_main(sfx)[0], 2)
        cut = self.root / "cut-no-suffix"
        cut.write_bytes(zip_bytes({"x": GOOD})[:20])
        self.assertEqual(self.run_main(cut)[0], 2)

    def test_git_scans_staged_and_working_content(self):
        git = ["git", "-C", str(self.tree)]
        subprocess.run([*git, "init", "-q"], check=True)
        (self.tree / "f").write_bytes(BAD)
        (self.tree / "g").write_bytes(GOOD)
        subprocess.run([*git, "add", "f", "g"], check=True)
        (self.tree / "f").write_bytes(GOOD)
        (self.tree / "g").write_bytes(BAD)
        code, output = self.run_main("--git", self.tree)
        self.assertEqual(code, 1)
        self.assertIn("QUARANTINED: f\n", output)
        self.assertIn("QUARANTINED: g (working copy)", output)

    def test_wrong_list_is_refused(self):
        digest = hashlib.sha256(BAD).hexdigest()
        for text, expected in ((f"{digest}\n", 2), (f"{digest}\n{digest}\n", 2), ("xyz\n", 1), ("", 1)):
            with self.subTest(text=text):
                self.list.write_text(text, encoding="ascii")
                self.assertEqual(self.run_main(self.tree, expected=expected)[0], 2)


class ShippedListTest(unittest.TestCase):
    def test_list_has_4234_valid_different_hashes(self):
        self.assertEqual(quarantine.EXPECTED_HASHES, 4234)
        self.assertEqual(len(quarantine.load_hashes(quarantine.LIST_PATH, quarantine.EXPECTED_HASHES)), 4234)

    def test_command_line_passes_a_clean_file(self):
        proc = subprocess.run([sys.executable, "-B", str(TOOL), str(TOOL)], capture_output=True, text=True)
        self.assertEqual(proc.returncode, 0, proc.stderr)


class PackageListTest(unittest.TestCase):
    def test_every_package_takes_the_gpl_text_and_is_scanned(self):
        repo = TOOL.parent.parent
        for name in ("desktop/package-linux.sh", "desktop/package-windows.sh", "android/app/build.gradle"):
            with self.subTest(name):
                self.assertIn("LICENSE-GPL-3.0.txt", (repo / name).read_text(encoding="utf-8"))
        for name in ("desktop/package-linux.sh", "desktop/package-windows.sh", "tools/build-classic-release.sh"):
            with self.subTest(name):
                self.assertIn("check-quarantine.py", (repo / name).read_text(encoding="utf-8"))
        linux = (repo / "desktop/package-linux.sh").read_text(encoding="utf-8")
        zip_line = next(line for line in linux.splitlines() if "zip -q" in line)
        self.assertIn("LICENSE-GPL-3.0.txt", zip_line)


if __name__ == "__main__":
    unittest.main()
