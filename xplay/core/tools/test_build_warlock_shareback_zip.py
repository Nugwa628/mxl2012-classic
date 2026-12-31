#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Unit tests for build_warlock_shareback_zip.py."""
import json
import pathlib
import struct
import sys
import tempfile
import unittest
import zipfile

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_DIR))

import build_warlock_shareback_zip as sb  # noqa: E402


def make_dcc(dirs: int, frames: int) -> bytes:
    header = bytearray(15)
    header[0] = 0x74
    header[1] = 6
    header[2] = dirs
    struct.pack_into("<I", header, 3, frames)
    offs_start = 15 + 4 * dirs
    offs = [offs_start + d for d in range(dirs)]
    return bytes(header) + struct.pack(f"<{dirs}I", *offs) + bytes(dirs)


class SharebackZipTest(unittest.TestCase):
    def test_excludes_denylist_and_oversized_renames_fire_cast_and_tracks_provenance(self):
        with tempfile.TemporaryDirectory() as tmp_str:
            tmp = pathlib.Path(tmp_str)
            in_zip = tmp / "input.zip"
            hd_dir = tmp / "hd"
            r15_dir = tmp / "r15"
            splits_dir = tmp / "splits"
            out_zip = tmp / "shareback.zip"
            hd_dir.mkdir(); r15_dir.mkdir(); splits_dir.mkdir()

            with zipfile.ZipFile(in_zip, "w") as zf:
                zf.writestr("data/global/overlays/coldenchant.dcc", make_dcc(1, 5))
                zf.writestr("data/global/overlays/lightningenchant.dcc", make_dcc(1, 5))
                zf.writestr("data/global/ui/panel/MiniConvert.dc6", b"dc6")
                zf.writestr("data/global/missiles/apocalypse_missile.dcc", make_dcc(1, 25))
                zf.writestr("data/global/missiles/abysscenter.dcc", make_dcc(1, 50))
                zf.writestr("data/global/missiles/ringoffire.dcc", make_dcc(16, 10))
                zf.writestr("data/global/overlays/fire_cast_1.dcc", make_dcc(1, 14))
                zf.writestr("data/global/overlays/fire_cast_1_scorch.dcc", make_dcc(1, 14))

            (hd_dir / "warlock_abysscenter.dcc").write_bytes(make_dcc(1, 50))
            (hd_dir / "batch_report.json").write_text(
                json.dumps([{"stem": "warlock_abysscenter", "grid": [1, 1], "tiles": ["warlock_abysscenter.dcc"]}]),
                encoding="utf-8",
            )
            for pref in ("warlock_apocalypse_r15", "warlock_apocalypse_burn_r15"):
                for t in range(8):
                    (r15_dir / f"{pref}_t{t}.dcc").write_bytes(make_dcc(1, 50))
            for stem in sb.SPLIT_2X1_STEMS:
                for t in (0, 1):
                    (splits_dir / f"{stem}_t{t}.dcc").write_bytes(make_dcc(1, 24))

            summary = sb.build_shareback_zip(in_zip, hd_dir, r15_dir, splits_dir, out_zip)
            self.assertEqual(summary["hd_baked_count"], 17)
            with zipfile.ZipFile(out_zip) as zf:
                names = set(zf.namelist())
                self.assertNotIn("data/global/overlays/coldenchant.dcc", names)
                self.assertNotIn("data/global/overlays/lightningenchant.dcc", names)
                self.assertNotIn("data/global/ui/panel/MiniConvert.dc6", names)
                self.assertNotIn("data/global/missiles/apocalypse_missile.dcc", names)
                self.assertNotIn("data/global/missiles/abysscenter.dcc", names)
                self.assertNotIn("data/global/overlays/fire_cast_1.dcc", names)
                self.assertIn("data/global/overlays/warlock_fire_cast_1.dcc", names)
                self.assertIn("data/global/overlays/warlock_fire_cast_1_scorch.dcc", names)
                self.assertIn("data/global/missiles/warlock_abysscenter.dcc", names)
                self.assertIn("extras/legbreak-2x1-splits/data/global/missiles/warlock_abysscenter_t0.dcc", names)
                self.assertIn("MANIFEST.json", names)
                self.assertIn("README.md", names)
                self.assertIn("CREDITS.md", names)
                self.assertIn("docs/table_notes.md", names)
                manifest = json.loads(zf.read("MANIFEST.json").decode("utf-8"))
                self.assertEqual(manifest["total_files"], len(names))

    def test_rejects_path_traversal_and_absolute_members(self):
        with tempfile.TemporaryDirectory() as tmp_str:
            tmp = pathlib.Path(tmp_str)
            hd_dir = tmp / "hd"
            r15_dir = tmp / "r15"
            splits_dir = tmp / "splits"
            out_zip = tmp / "shareback.zip"
            hd_dir.mkdir(); r15_dir.mkdir(); splits_dir.mkdir()
            (hd_dir / "batch_report.json").write_text("[]", encoding="utf-8")

            for bad_name in ("../escape.dcc", "data/../../escape.dcc", "/etc/passwd", "C:/windows/evil.dcc"):
                in_zip = tmp / "bad.zip"
                with zipfile.ZipFile(in_zip, "w") as zf:
                    zf.writestr(bad_name, make_dcc(1, 1))
                with self.assertRaises(sb.PackError):
                    sb.build_shareback_zip(in_zip, hd_dir, r15_dir, splits_dir, out_zip)

            good_zip = tmp / "good.zip"
            with zipfile.ZipFile(good_zip, "w") as zf:
                zf.writestr("data/global/missiles/ringoffire.dcc", make_dcc(16, 10))
            (hd_dir / "batch_report.json").write_text(
                json.dumps([{"stem": "bad", "grid": [1, 1], "tiles": ["../escape.dcc"]}]),
                encoding="utf-8",
            )
            with self.assertRaises(sb.PackError):
                sb.build_shareback_zip(good_zip, hd_dir, r15_dir, splits_dir, out_zip)


if __name__ == "__main__":
    unittest.main()
