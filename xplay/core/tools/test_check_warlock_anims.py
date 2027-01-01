#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Unit tests for check_warlock_anims.py using synthetic valid and mutated/broken fixtures."""
import pathlib
import struct
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import check_warlock_anims as anims
import pack_warlock_overlay as packer


def make_cof(frames: int, dirs: int, layers: list[tuple[str, str]], action_frame: int | None = 8) -> bytes:
    header = bytearray(28)
    header[0] = len(layers)
    header[1] = frames
    header[2] = dirs
    layer_bytes = bytearray()
    for comp, wc in layers:
        entry = bytearray(9)
        entry[0] = anims.COMPONENTS.index(comp)
        entry[5:5 + len(wc)] = wc.lower().encode("ascii")
        layer_bytes.extend(entry)
    events = bytearray(frames)
    if action_frame is not None and 0 <= action_frame < frames:
        events[action_frame] = 1
    prio = bytes(dirs * frames * len(layers))
    return bytes(header) + bytes(layer_bytes) + bytes(events) + prio


def make_dcc(dirs: int, frames: int) -> bytes:
    header = bytearray(15)
    header[0] = anims.DCC_SIGNATURE
    header[1] = 6
    header[2] = dirs
    struct.pack_into("<I", header, 3, frames)
    offs_start = 15 + 4 * dirs
    offs = [offs_start + d for d in range(dirs)]
    return bytes(header) + struct.pack(f"<{dirs}I", *offs) + bytes(dirs)


def make_animdata(records: dict[str, tuple[int, int, bytes]], wrong_bucket: str | None = None) -> bytes:
    buckets: list[list[bytes]] = [[] for _ in range(256)]
    for name, (frames, speed, events) in records.items():
        b_idx = sum(name.encode("ascii")) & 0xFF
        if name == wrong_bucket:
            b_idx = (b_idx + 1) & 0xFF
        ev = (events + bytes(144))[:144]
        rec = struct.pack("<8sII144s", name.encode("ascii"), frames, speed, ev)
        buckets[b_idx].append(rec)
    return b"".join(struct.pack("<I", len(b)) + b"".join(b) for b in buckets)


class MemReader:
    def __init__(self, files: dict[str, bytes]):
        self.files = {k.replace("/", "\\").lower(): v for k, v in files.items()}

    def has_file(self, name: str) -> bool:
        return name.replace("/", "\\").lower() in self.files

    def read_file(self, name: str) -> bytes | None:
        return self.files.get(name.replace("/", "\\").lower())

    def list_files(self) -> list[str]:
        return sorted(self.files.keys())

    def close(self) -> None:
        pass


class WarlockAnimChecksTest(unittest.TestCase):
    def _build_valid_fixtures(self):
        files: dict[str, bytes] = {}
        anim_recs: dict[str, tuple[int, int, bytes]] = {}
        for wc in anims.CAST_WCLASSES:
            cof = make_cof(16, 8, [("TR", wc)], action_frame=9)
            files[rf"data\global\chars\WK\COF\WKSC{wc}.cof"] = cof
            files[rf"data\global\chars\WK\TR\wktrlitsc{wc.lower()}.dcc"] = make_dcc(8, 16)
            anim_recs[f"WKSC{wc}"] = (16, 256, cof[28 + 9:28 + 9 + 16])
        for _, tok, wc in anims.SUMMONS:
            cof = make_cof(12, 8, [("TR", wc)], action_frame=5)
            files[rf"data\global\monsters\{tok}\COF\{tok}NU{wc}.cof"] = cof
            files[rf"data\global\monsters\{tok}\TR\{tok}trlitnu{wc.lower()}.dcc"] = make_dcc(8, 12)
            anim_recs[f"{tok}NU{wc}"] = (12, 256, cof[28 + 9:28 + 9 + 12])
        files[r"data\global\missiles\testbolt.dcc"] = make_dcc(16, 10)
        files[r"data\global\overlays\testovl.dcc"] = make_dcc(1, 14)
        files[anims.ANIM_PATH] = make_animdata(anim_recs)

        monstats2 = (
            "Id\tmNU\tTRv\n"
            "wargoatman\t1\tlit\n"
            "warbighead\t1\tlit\n"
            "warputriddefiler\t1\tlit\n"
        ).encode("latin-1")
        missiles = "Missile\tCelFile\tAnimLen\tNumDirections\ntestm\ttestbolt\t10\t16\n".encode("latin-1")
        overlays = "overlay\tFilename\tFrames\ntesto\ttestovl\t14\n".encode("latin-1")
        return files, anim_recs, monstats2, missiles, overlays

    def test_valid_fixtures_pass(self):
        files, _, monstats2, missiles, overlays = self._build_valid_fixtures()
        stack = anims.ArchiveStack([MemReader(files)])
        self.assertEqual(anims.check_player_cast_anims(stack, "WK", stack.list_files()), [])
        self.assertEqual(anims.check_summons(stack, monstats2), [])
        self.assertEqual(anims.check_missiles_and_overlays(stack, missiles, overlays, 0, 0), [])

    def test_overlay_with_animdata_fails(self):
        with tempfile.TemporaryDirectory() as tmp:
            mpq = pathlib.Path(tmp) / "bad.mpq"
            with self.assertRaises(packer.PackError):
                packer.write_deterministic_mpq(mpq, {anims.ANIM_PATH: b"bad"})
        reader = MemReader({anims.ANIM_PATH: b"x"})
        errs = anims.check_overlay_no_animdata(reader)
        self.assertTrue(errs and "animdata.d2" in errs[0])

    def test_truncated_cof_fails(self):
        files, _, _, _, _ = self._build_valid_fixtures()
        files[r"data\global\chars\WK\COF\WKSCHTH.cof"] = b"\x01\x10\x08"
        stack = anims.ArchiveStack([MemReader(files)])
        errs = anims.check_player_cast_anims(stack, "WK", stack.list_files())
        self.assertTrue(any("truncated COF" in e for e in errs), errs)

    def test_cof_dcc_frame_mismatch_fails(self):
        files, _, _, _, _ = self._build_valid_fixtures()
        files[r"data\global\chars\WK\TR\wktrlitscbow.dcc"] = make_dcc(8, 12)
        stack = anims.ArchiveStack([MemReader(files)])
        errs = anims.check_player_cast_anims(stack, "WK", stack.list_files())
        self.assertTrue(any("12 frames, COF has 16" in e for e in errs), errs)

    def test_cof_dcc_direction_mismatch_fails(self):
        files, _, _, _, _ = self._build_valid_fixtures()
        files[r"data\global\chars\WK\TR\wktrlitscstf.dcc"] = make_dcc(4, 16)
        stack = anims.ArchiveStack([MemReader(files)])
        errs = anims.check_player_cast_anims(stack, "WK", stack.list_files())
        self.assertTrue(any("4 dirs, COF has 8" in e for e in errs), errs)

    def test_animdata_frame_mismatch_fails(self):
        files, anim_recs, _, _, _ = self._build_valid_fixtures()
        anim_recs["WKSCHTH"] = (15, 256, anim_recs["WKSCHTH"][2])
        files[anims.ANIM_PATH] = make_animdata(anim_recs)
        stack = anims.ArchiveStack([MemReader(files)])
        errs = anims.check_player_cast_anims(stack, "WK", stack.list_files())
        self.assertTrue(any("animdata frames 15 != COF frames 16" in e for e in errs), errs)

    def test_animdata_wrong_bucket_fails(self):
        files, anim_recs, _, _, _ = self._build_valid_fixtures()
        files[anims.ANIM_PATH] = make_animdata(anim_recs, wrong_bucket="WKSC1HS")
        stack = anims.ArchiveStack([MemReader(files)])
        errs = anims.check_player_cast_anims(stack, "WK", stack.list_files())
        self.assertTrue(any("animdata bucket" in e for e in errs), errs)

    def test_missing_action_frame_fails(self):
        files, anim_recs, _, _, _ = self._build_valid_fixtures()
        cof = make_cof(16, 8, [("TR", "HTH")], action_frame=None)
        files[r"data\global\chars\WK\COF\WKSC2HS.cof"] = cof
        anim_recs["WKSC2HS"] = (16, 256, bytes(16))
        files[anims.ANIM_PATH] = make_animdata(anim_recs)
        stack = anims.ArchiveStack([MemReader(files)])
        errs = anims.check_player_cast_anims(stack, "WK", stack.list_files())
        self.assertTrue(any("no action frame" in e for e in errs), errs)

    def test_sequence_frame_out_of_bounds_fails(self):
        files, anim_recs, _, _, _ = self._build_valid_fixtures()
        cof = make_cof(12, 8, [("TR", "HTH")], action_frame=6)
        files[r"data\global\chars\WK\COF\WKSCHTH.cof"] = cof
        files[r"data\global\chars\WK\TR\wktrlitsc1ht.dcc"] = make_dcc(8, 16)
        files[r"data\global\chars\WK\TR\wktrlitsc1hs.dcc"] = make_dcc(8, 16)
        files[r"data\global\chars\WK\TR\wktrlitschth.dcc"] = make_dcc(8, 12)
        anim_recs["WKSCHTH"] = (12, 256, cof[28 + 9:28 + 9 + 12])
        files[anims.ANIM_PATH] = make_animdata(anim_recs)
        stack = anims.ArchiveStack([MemReader(files)])
        errs = anims.check_player_cast_anims(stack, "WK", stack.list_files())
        self.assertTrue(any("sequence frame 15 outside frame count 12" in e for e in errs), errs)

    def test_summon_missing_cof_and_dcc_mismatch_fail(self):
        files, _, monstats2, _, _ = self._build_valid_fixtures()
        del files[r"data\global\monsters\GM\COF\GMNU2HS.cof"]
        files[r"data\global\monsters\BH\TR\BHtrlitnuhth.dcc"] = make_dcc(8, 9)
        stack = anims.ArchiveStack([MemReader(files)])
        errs = anims.check_summons(stack, monstats2)
        self.assertTrue(any("wargoatman" in e and "missing COF" in e for e in errs), errs)
        self.assertTrue(any("warbighead" in e and "9 frames, COF has 12" in e for e in errs), errs)

    def test_missile_and_overlay_mismatch_fail(self):
        files, _, _, missiles, overlays = self._build_valid_fixtures()
        files[r"data\global\missiles\testbolt.dcc"] = make_dcc(8, 6)
        files[r"data\global\overlays\testovl.dcc"] = make_dcc(1, 5)
        stack = anims.ArchiveStack([MemReader(files)])
        errs = anims.check_missiles_and_overlays(stack, missiles, overlays, 0, 0)
        self.assertTrue(any("dirs 8 != NumDirections 16" in e for e in errs), errs)
        self.assertTrue(any("frames 6 < AnimLen 10" in e for e in errs), errs)
        self.assertTrue(any("frames 5 < Frames 14" in e for e in errs), errs)

    def test_packer_vfx_dir_and_blizzard_denylist(self):
        with tempfile.TemporaryDirectory() as td:
            root = pathlib.Path(td)
            vfx = root / "vfx"
            stage = root / "stage"
            (vfx / "missiles").mkdir(parents=True)
            (vfx / "overlays").mkdir(parents=True)
            (vfx / "missiles" / "warlock_apocalypse_t0.dcc").write_bytes(make_dcc(1, 25))
            (vfx / "overlays" / "apocalypse.dcc").write_bytes(make_dcc(1, 14))
            staged = packer.stage_vfx_dirs([vfx], stage)
            self.assertEqual(staged, [
                r"data\global\missiles\warlock_apocalypse_t0.dcc",
                r"data\global\overlays\apocalypse.dcc",
            ])
            for denied in ("coldenchant.dcc", "LightningEnchant.DCC", "MiniConvert.dc6"):
                with self.subTest(denied=denied):
                    with self.assertRaisesRegex(packer.PackError, "Blizzard 93847 denylist filename"):
                        packer.write_deterministic_mpq(
                            root / "bad.mpq", {rf"data\global\overlays\{denied}": b"dummy"}
                        )
            # Also verify SHA-256 rejection even under an innocent filename.
            orig = packer.BLIZZARD_93847_DENY_SHA256
            try:
                import hashlib
                payload = b"blizzard-93847-canary"
                packer.BLIZZARD_93847_DENY_SHA256 = orig | {hashlib.sha256(payload).hexdigest()}
                with self.assertRaisesRegex(packer.PackError, "Blizzard 93847 denylist SHA-256"):
                    packer.write_deterministic_mpq(
                        root / "bad_sha.mpq", {r"data\global\overlays\innocent.dcc": payload}
                    )
            finally:
                packer.BLIZZARD_93847_DENY_SHA256 = orig

    def test_stage_art_zip_and_wk_txt_single_mpq_validation(self):
        with tempfile.TemporaryDirectory() as tmp:
            root = pathlib.Path(tmp)
            art_zip = root / "art.zip"
            cof_sc = make_cof(frames=16, dirs=8, layers=[("TR", "1HS")], action_frame=10)
            cof_bl = make_cof(frames=8, dirs=8, layers=[("TR", "1HS")], action_frame=4)
            cof_bl_1ht = make_cof(frames=8, dirs=8, layers=[("TR", "1HT")], action_frame=4)
            cof_bl_hth = make_cof(frames=8, dirs=8, layers=[("TR", "HTH")], action_frame=4)
            dcc_sc = make_dcc(dirs=8, frames=16)
            events_sc = ["0"] * 144
            events_sc[10] = "1"
            events_bl = ["0"] * 144
            events_bl[4] = "1"
            wk_lines = [
                "\t".join(packer.WK_ANIM_HEADER),
                "\t".join(["WKSC1HS", "16", "256", *events_sc]),
                "\t".join(["WKBL1HS", "8", "256", *events_bl]),
                "\t".join(["WKBL1HT", "8", "256", *events_bl]),
                "\t".join(["WKBLHTH", "8", "256", *events_bl]),
            ]
            with zipfile.ZipFile(art_zip, "w") as zf:
                zf.writestr("data/global/chars/WK/COF/WKSC1HS.cof", cof_sc)
                zf.writestr("data/global/chars/WK/COF/WKBL1HS.cof", cof_bl)
                zf.writestr("data/global/chars/WK/COF/WKBL1HT.cof", cof_bl_1ht)
                zf.writestr("data/global/chars/WK/COF/WKBLHTH.cof", cof_bl_hth)
                zf.writestr("data/global/chars/WK/TR/wktrlitsc1hs.dcc", dcc_sc)
                zf.writestr("data/global/ui/panel/MiniConvert.dc6", b"banned-blizzard")
                zf.writestr("data/global/ui/spells/waskillicon.dc6", b"clean-ui")
                zf.writestr("data/global/missiles/apocalypse_missile.dcc", b"oversized-skip")
                zf.writestr("animdata/wk.txt", "\r\n".join(wk_lines) + "\r\n")

            stage = root / "stage"
            stage.mkdir()
            staged = packer.stage_art_zip(art_zip, stage)
            self.assertIn(r"data\global\chars\WK\COF\WKBL2HS.cof", staged)
            self.assertIn(r"data\global\chars\WK\COF\WKBL2HT.cof", staged)
            self.assertIn(r"data\global\chars\WK\COF\WKBLSTF.cof", staged)
            self.assertIn(r"data\global\animdata\wk.txt", staged)
            self.assertFalse(any("miniconvert" in s.lower() for s in staged))
            self.assertFalse(any("apocalypse_missile" in s.lower() for s in staged))

            # Pack single overlay MPQ (no animdata.d2) and verify WK cast anim via wk.txt merge.
            members = {}
            for rel in staged:
                members[rel] = (stage / pathlib.Path(*rel.split("\\"))).read_bytes()
            mpq_path = root / "warlock_overlay.mpq"
            packer.write_deterministic_mpq(mpq_path, members)
            overlay = anims.PureMpqReader(mpq_path)
            self.assertEqual(anims.check_overlay_no_animdata(overlay), [])

            base_dir = root / "base"
            (base_dir / "data" / "global").mkdir(parents=True)
            (base_dir / "data" / "global" / "animdata.d2").write_bytes(make_animdata({}))
            stack = anims.ArchiveStack([overlay, anims.DirReader(base_dir)])
            errs = anims.check_player_cast_anims(stack, "WK", overlay.list_files(), wclasses=("1HS",))
            self.assertEqual(errs, [])


if __name__ == "__main__":
    unittest.main()
