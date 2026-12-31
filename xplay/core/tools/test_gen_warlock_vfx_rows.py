#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Unit tests for gen_warlock_vfx_rows.py and tiled missile checks in check_warlock_anims.py."""
import json
import pathlib
import struct
import sys
import tempfile
import unittest

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_DIR))

import check_warlock_anims as anims  # noqa: E402
import gen_warlock_vfx_rows as gen  # noqa: E402
import pack_warlock_overlay as packer  # noqa: E402


def make_dcc(dirs: int, frames: int) -> bytes:
    header = bytearray(15)
    header[0] = 0x74
    header[1] = 6
    header[2] = dirs
    struct.pack_into("<I", header, 3, frames)
    offs_start = 15 + 4 * dirs
    offs = [offs_start + d for d in range(dirs)]
    return bytes(header) + struct.pack(f"<{dirs}I", *offs) + bytes(dirs)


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


class GenWarlockVfxRowsTest(unittest.TestCase):
    def test_plan_critical_invariants(self):
        m_over, m_extra, o_over, o_extra = gen.build_vfx_plan()

        # Critical overlay & missile fixes.
        self.assertEqual(o_over["psychicward"]["Trans"], "3")
        self.assertEqual(o_over["engorgestate"]["Filename"], "null")
        self.assertEqual(o_over["engorgestate"]["Trans"], "3")
        self.assertEqual(m_over["abyss"]["CelFile"], "null")

        # Naming collision hygiene: warlock_fire_cast_1, never fire_cast_1.
        self.assertEqual(o_over["warlock_fire_cast_1"]["Filename"], "warlock_fire_cast_1")
        self.assertEqual(o_over["warlock_fire_cast_1"]["pair"], "warlock_fire_cast_1_scorch")
        self.assertEqual(o_extra["warlock_fire_cast_1_scorch"]["Trans"], "4")

        # Wave 2 HD mode: 3 large sigils 2x2, abysscenter untiled 1x1 + abysscenter_void under, Apocalypse r13/r15/r17 + burns.
        for key in ("sigildeathlarge", "sigillethargylarge", "sigilrancorlarge"):
            self.assertEqual(m_over[key]["CelFile"], f"warlock_{key}")
            self.assertEqual(m_over[key]["tiles"], "2x2")
            self.assertEqual(m_over[key]["floor"], "1")
        self.assertEqual(m_over["abysscenter"]["CelFile"], "warlock_abysscenter")
        self.assertNotIn("tiles", m_over["abysscenter"])
        self.assertEqual(m_over["abysscenter"]["under"], "abysscenter_void")
        self.assertEqual(m_extra["abysscenter_void"]["Trans"], "2")
        self.assertEqual(m_extra["abysscenter_void"]["tiles"], "")

        # Apocalypse r13, r15, r17 + burns matching WarlockGfx::GetMissileRadiusTiers (<base>_r<N>).
        self.assertEqual(m_over["apocalypse"]["CelFile"], "warlock_apocalypse_r15")
        self.assertEqual(m_over["apocalypse"]["tiles"], "4x2")
        self.assertEqual(m_over["apocalypse"]["burn"], "warlockapocalypseburn")
        self.assertEqual(m_extra["warlockapocalypseburn"]["CelFile"], "warlock_apocalypse_burn_r15")
        self.assertEqual(m_extra["warlockapocalypse_r13"]["tiles"], "3x2")
        self.assertEqual(m_extra["warlockapocalypseburn_r13"]["tiles"], "3x2")
        self.assertEqual(m_extra["warlockapocalypse_r15"]["tiles"], "4x2")
        self.assertEqual(m_extra["warlockapocalypseburn_r15"]["tiles"], "4x2")
        self.assertEqual(m_extra["warlockapocalypse_r17"]["tiles"], "4x2")
        self.assertEqual(m_extra["warlockapocalypseburn_r17"]["tiles"], "4x2")

        # Wave 1 fallback (hd_wave2=False) uses 2x1 splits.
        m_w1, _, _, _ = gen.build_vfx_plan(hd_wave2=False)
        for key in ("sigildeathlarge", "sigillethargylarge", "sigilrancorlarge", "abysscenter"):
            self.assertEqual(m_w1[key]["tiles"], "2x1")

        # Echoing Strike & Blade Warp weapon x hex variants.
        self.assertEqual(m_over["echoingstrike"]["variants"], "3")
        self.assertEqual(m_extra["echoingstrike_knife"]["CelFile"], "es_none_dagger")
        self.assertEqual(m_extra["echoingstrike_bane_sword"]["CelFile"], "es_bane_sword")
        self.assertEqual(m_extra["echoingstrike_bane_sword"]["AnimLen"], "8")
        self.assertEqual(m_over["bladewarp"]["variants"], "3")
        self.assertEqual(m_extra["bladewarp_siphon_staff"]["CelFile"], "bw_siphon_staff")
        self.assertEqual(m_over["bladewarpexplode"]["variants"], "1")
        self.assertEqual(m_extra["bladewarpexplode_purge"]["CelFile"], "bwx_purge")

        # Beams.
        self.assertEqual(m_over["miasmachains"]["beam"], "miasmachainlink")
        self.assertEqual(m_over["binddemonchannel"]["beam"], "binddemonlink")

        # All 48 cleave overlays + warlock_cleave_cast.
        cleave_keys = [k for k in o_extra if k == "cleave" or k.startswith("cleave_")]
        self.assertEqual(len(cleave_keys), 48)
        self.assertEqual(o_extra["cleave"]["variants"], "3")
        self.assertEqual(o_extra["cleave"]["pair"], "cleave_back")
        self.assertEqual(o_extra["cleave_bane_2hs"]["Frames"], "20")
        self.assertEqual(o_extra["cleave_bane_2hs"]["NumDirections"], "16")
        self.assertIn("warlock_cleave_cast", o_extra)

    def test_stage_assets_renames_layers_and_hd_override(self):
        with tempfile.TemporaryDirectory() as tmp_str:
            tmp = pathlib.Path(tmp_str)
            raw = tmp / "raw"
            splits = tmp / "splits"
            r15 = tmp / "r15"
            hd = tmp / "hd"
            vfx_out = tmp / "vfx_out"

            (raw / "data/global/missiles").mkdir(parents=True)
            (raw / "data/global/overlays").mkdir(parents=True)
            splits.mkdir()
            r15.mkdir()
            (hd / "missiles").mkdir(parents=True)

            (raw / "data/global/missiles/ringoffire.dcc").write_bytes(make_dcc(16, 10))
            (raw / "data/global/missiles/abyss.dcc").write_bytes(make_dcc(1, 12))
            (raw / "data/global/overlays/fire_cast_1.dcc").write_bytes(make_dcc(1, 14))
            (raw / "data/global/overlays/abysscenter_void.dcc").write_bytes(make_dcc(1, 50))
            (raw / "data/global/overlays/EngorgeState.dcc").write_bytes(make_dcc(1, 16))
            (raw / "data/global/overlays/cleave.dcc").write_bytes(make_dcc(16, 19))

            for stem in ("warlock_sigildeathlarge", "warlock_sigillethargylarge",
                         "warlock_sigilrancorlarge", "warlock_abysscenter"):
                for t in (0, 1):
                    (splits / f"{stem}_t{t}.dcc").write_bytes(make_dcc(1, 24))
            for pref in ("warlock_apocalypse_r15", "warlock_apocalypse_burn_r15"):
                for t in range(8):
                    (r15 / f"{pref}_t{t}.dcc").write_bytes(make_dcc(1, 50))

            # Wave 2 HD override for ringoffire.dcc.
            (hd / "missiles/ringoffire.dcc").write_bytes(make_dcc(16, 12))

            entries = gen.stage_assets_and_index(raw, None, splits, r15, vfx_out, hd)
            by_name = {e["name"].lower(): e for e in entries}

            # abyss.dcc and EngorgeState.dcc are excluded.
            self.assertNotIn("missile/abyss", by_name)
            self.assertNotIn("overlay/engorgestate", by_name)
            # fire_cast_1 renamed to warlock_fire_cast_1.
            self.assertNotIn("overlay/fire_cast_1", by_name)
            self.assertIn("overlay/warlock_fire_cast_1", by_name)
            # abysscenter_void moved to missiles/ with DARK blend and attached as under to warlock_abysscenter.
            self.assertIn("missile/abysscenter_void", by_name)
            self.assertEqual(by_name["missile/abysscenter_void"]["blend"], "DARK")
            self.assertEqual(len(by_name["missile/warlock_abysscenter"]["tiles"]), 2)
            self.assertTrue(by_name["missile/warlock_abysscenter"]["under"].endswith("abysscenter_void.dcc"))
            # ringoffire picked up Wave 2 HD override.
            self.assertEqual(by_name["missile/ringoffire"]["provenance"], "d2r-hd-baked")
            self.assertEqual(by_name["missile/ringoffire"]["frames_per_dir"], 12)

    def test_denylist_rejected_during_staging(self):
        with tempfile.TemporaryDirectory() as tmp_str:
            tmp = pathlib.Path(tmp_str)
            raw = tmp / "raw"
            splits = tmp / "splits"
            r15 = tmp / "r15"
            (raw / "data/global/missiles").mkdir(parents=True)
            (raw / "data/global/overlays").mkdir(parents=True)
            splits.mkdir()
            r15.mkdir()
            for stem in ("warlock_sigildeathlarge", "warlock_sigillethargylarge",
                         "warlock_sigilrancorlarge", "warlock_abysscenter"):
                for t in (0, 1):
                    (splits / f"{stem}_t{t}.dcc").write_bytes(make_dcc(1, 24))
            for pref in ("warlock_apocalypse_r15", "warlock_apocalypse_burn_r15"):
                for t in range(8):
                    (r15 / f"{pref}_t{t}.dcc").write_bytes(make_dcc(1, 50))
            (raw / "data/global/overlays/coldenchant.dcc").write_bytes(make_dcc(1, 10))
            with self.assertRaises(packer.PackError):
                gen.stage_assets_and_index(raw, None, splits, r15, tmp / "out")

    def test_check_warlock_anims_supports_tiled_missiles(self):
        files = {
            r"data\global\missiles\warlock_abysscenter_t0.dcc": make_dcc(1, 50),
            r"data\global\missiles\warlock_abysscenter_t1.dcc": make_dcc(1, 50),
        }
        missiles = "Missile\tCelFile\tAnimLen\tNumDirections\nabysscenter\twarlock_abysscenter\t50\t1\n".encode("latin-1")
        missilesx = "Missile\ttiles\nabysscenter\t2x1\n".encode("latin-1")
        overlays = "overlay\tFilename\tFrames\n".encode("latin-1")
        stack = anims.ArchiveStack([MemReader(files)])
        self.assertEqual(anims.check_missiles_and_overlays(stack, missiles, overlays, 0, 0, missilesx), [])

        # Missing _t1 must fail.
        del files[r"data\global\missiles\warlock_abysscenter_t1.dcc"]
        stack_missing = anims.ArchiveStack([MemReader(files)])
        errs = anims.check_missiles_and_overlays(stack_missing, missiles, overlays, 0, 0, missilesx)
        self.assertTrue(errs and "warlock_abysscenter_t1.dcc" in errs[0])


if __name__ == "__main__":
    unittest.main()
