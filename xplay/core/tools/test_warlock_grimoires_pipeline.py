# SPDX-License-Identifier: AGPL-3.0-or-later
"""Unit tests for M6 Warlock grimoire pipeline: DCC resampling, S3 COF injection, tail_rows, and itemtypes map."""
import json
import os
import pathlib
import struct
import subprocess
import sys
import tempfile
import unittest
import zipfile

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_DIR))

import check_warlock_anims as anims
import dcc_resample
import pack_warlock_overlay as packer
import warlock_tables as emitter

ART_ZIP = pathlib.Path(os.environ["WARLOCK_ART_ZIP"]) if os.environ.get("WARLOCK_ART_ZIP") else None


def _make_minimal_cof(layers: list[tuple[int, str]], frames: int, dirs: int = 16) -> bytes:
    hdr = bytearray(28)
    hdr[0] = len(layers)
    hdr[1] = frames
    hdr[2] = dirs
    lbytes = bytearray()
    for comp, wc in layers:
        lbytes.extend(bytes([comp, 1, 1, 0, 0]) + wc.lower().encode("ascii").ljust(4, b"\0")[:4])
    events = bytes([0] * frames)
    prio = bytearray()
    order = [comp for comp, _ in layers]
    for _ in range(dirs * frames):
        prio.extend(order)
    return bytes(hdr) + bytes(lbytes) + events + bytes(prio)


class GrimoirePipelineTest(unittest.TestCase):
    def test_inject_s3_cof_layer_inserts_beside_sh_and_is_idempotent(self):
        cof = _make_minimal_cof([(0, "1hs"), (1, "1hs"), (5, "1hs"), (7, "1hs")], frames=8, dirs=4)
        patched = packer._inject_s3_cof_layer(cof, "1hs")
        frames, dirs, layers, events = anims.parse_cof(patched, "WKTEST")
        self.assertEqual((frames, dirs), (8, 4))
        self.assertEqual(layers[-1], ("S3", "1HS"))
        self.assertEqual(len(layers), 5)
        # Verify S3 (10) was placed right after SH (7) in priority table.
        prio_off = 28 + 9 * 5 + frames
        self.assertEqual(list(patched[prio_off:prio_off + 5]), [0, 1, 5, 7, 10])
        # Idempotent.
        self.assertEqual(packer._inject_s3_cof_layer(patched, "1hs"), patched)

    def test_inject_s3_cof_layer_without_sh_appends_to_prio(self):
        cof = _make_minimal_cof([(0, "2hs"), (1, "2hs"), (5, "2hs")], frames=19, dirs=4)
        patched = packer._inject_s3_cof_layer(cof, "2hs")
        _, _, layers, _ = anims.parse_cof(patched, "WKA12HS")
        self.assertEqual(layers[-1], ("S3", "2HS"))
        prio_off = 28 + 9 * 4 + 19
        self.assertEqual(list(patched[prio_off:prio_off + 4]), [0, 1, 5, 10])

    def test_tail_rows_preserves_duplicate_names_and_overrides(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            nat = root / "native"
            cls = root / "classic"
            nat.mkdir()
            cls.mkdir()
            (cls / "uniqueitems.txt").write_text("index\tenabled\tcode\teol\r\nBaseU\t1\tcap\t0\r\n", encoding="latin-1")
            (nat / "uniqueitems.txt").write_text(
                "index\tdisabled\tcode\r\nBaseU\t\tcap\r\nmod:GrimoireOfCinders\t\tv11\r\nmod:GrimoireOfCinders\t\tv21\r\n",
                encoding="latin-1",
            )
            plan = {
                "tail_rows": {"uniqueitems": 1},
                "tail_overrides": {
                    "uniqueitems": {
                        "1": {"index": "GrimoireOfCinders", "enabled": "1", "eol": "0"},
                        "2": {"index": "GrimoireOfCinders", "enabled": "1", "eol": "0"},
                    }
                },
                "ignored": {"uniqueitems": {"disabled": "mapped"}},
            }
            em = emitter.translate(nat, cls, plan)
            recs = em.tables["uniqueitems"].records()
            self.assertEqual(len(recs), 3)
            self.assertEqual(recs[1], ["GrimoireOfCinders", "1", "v11", "0"])
            self.assertEqual(recs[2], ["GrimoireOfCinders", "1", "v21", "0"])

    def test_make_maps_extends_itemtypes_and_grows_native_rows(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            nat = root / "native"
            em = root / "emitted"
            nat.mkdir()
            em.mkdir()
            base_map = root / "base.map"
            base_map.write_text(
                "schema 1\nsource aaa bbb\ntable itemtypes 4 2\n= 0 0 1\n= 2 1 1\n! 1 1\n! 3 1\n",
                encoding="utf-8",
            )
            names_json = root / "names.json"
            names_json.write_text(json.dumps({"names": {}}), encoding="utf-8")
            (nat / "itemtypes.txt").write_text(
                "ItemType\tCode\nAny\tnone\nWarlock Item\twarl\nShield\tshld\nGrimoire\tgrim\nGrimoire (Sacred)\tqgrm\n",
                encoding="latin-1",
            )
            (em / "itemtypes.txt").write_text(
                "ItemType\tCode\nNone\tnone\nShield\tshld\nWarlock Item\twarl\nGrimoire\tgrim\nGrimoire (Sacred)\tqgrm\n",
                encoding="latin-1",
            )
            proc = subprocess.run(
                [sys.executable, "-B", str(TOOLS_DIR / "make_maps.py"), "--warlock",
                 str(base_map), str(nat), str(em), str(names_json)],
                capture_output=True, text=True, check=True,
            )
            self.assertIn("table itemtypes 5 5", proc.stdout)
            self.assertIn("= 1 2 1", proc.stdout)
            self.assertIn("= 3 3 2", proc.stdout)
            self.assertNotIn("!", proc.stdout)

    @unittest.skipUnless(ART_ZIP is not None and ART_ZIP.is_file(), "set WARLOCK_ART_ZIP to run real art zip test")
    def test_stage_real_art_zip_passes_wk_s3_anims(self):
        with tempfile.TemporaryDirectory() as tmp:
            stage = pathlib.Path(tmp) / "stage"
            stage.mkdir()
            packer.stage_art_zip(ART_ZIP, stage)
            stack = anims.ArchiveStack([anims.DirReader(stage)])
            errs = anims.check_wk_s3_anims(stack)
            self.assertEqual(errs, [], f"S3 anim errors: {errs[:10]}")


if __name__ == "__main__":
    unittest.main()
