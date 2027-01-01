# SPDX-License-Identifier: AGPL-3.0-or-later
"""Automated audio & string audits for Classic Warlock (Wave 1 Lane 1)."""
import json
import os
import pathlib
import re
import sys
import unittest

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIR.parents[2]
PLAN_DIR = TOOLS_DIR / "warlock_rows"
sys.path.insert(0, str(TOOLS_DIR))

import check_warlock_anims as anims  # noqa: E402
import warlock_authority as authority  # noqa: E402
import warlock_tables as emitter  # noqa: E402


def _env_path(var: str) -> pathlib.Path:
    val = os.environ.get(var)
    return pathlib.Path(val) if val else pathlib.Path("/nonexistent/unset-" + var)


NATIVE = _env_path("WARLOCK_NATIVE_TABLES")
CLASSIC = _env_path("WARLOCK_CLASSIC_TABLES")
D2R_STRINGS = _env_path("WARLOCK_D2R_STRINGS")
GAME_DIR = _env_path("WARLOCK_GAME_DIR")

HAS_REAL_SOURCES = NATIVE.is_dir() and CLASSIC.is_dir() and D2R_STRINGS.is_dir() and GAME_DIR.is_dir()


class WarlockAudioStringsUnitTest(unittest.TestCase):
    def test_empty_non_english_string_falls_back_to_english(self):
        source = {"StrFoo": {"enUS": "Max Chains: %d", "esES": ""}}
        config = {"languages": {"eng": "enUS", "esp": "esES"}, "source_prefix": "m:", "new_key_prefix": "wl",
                  "negative_values": []}
        strings = authority.Strings(config, {"eng": {}, "esp": {}}, {"eng": 0, "esp": 0}, source)
        self.assertEqual(strings.resolve("StrFoo", True), "StrFoo")
        self.assertEqual(strings.new["eng"]["StrFoo"], "Max Chains: %d")
        self.assertEqual(strings.new["esp"]["StrFoo"], "Max Chains: %d")

    def test_string_override_removes_placeholder_and_fills_spanish(self):
        source = {"StrSkillEffectLength": {"enUS": "[PH]Effect Length: %d seconds", "esES": ""}}
        config = {
            "languages": {"eng": "enUS", "esp": "esES"},
            "source_prefix": "m:",
            "new_key_prefix": "wl",
            "negative_values": [],
            "string_overrides": {
                "StrSkillEffectLength": {
                    "enUS": "Effect Length: %d seconds",
                    "esES": "Duración del efecto: %d segundos",
                }
            },
        }
        strings = authority.Strings(config, {"eng": {}, "esp": {}}, {"eng": 0, "esp": 0}, source)
        self.assertEqual(strings.resolve("StrSkillEffectLength", True), "StrSkillEffectLength")
        self.assertNotIn("[PH]", strings.new["eng"]["StrSkillEffectLength"])
        self.assertEqual(strings.new["esp"]["StrSkillEffectLength"], "Duración del efecto: %d segundos")

    def test_str_all_skills_strips_leading_format_specifier(self):
        source = {"ModStrge9": {"enUS": "+%d to Warlock Skills", "esES": "%+d a las habilidades de brujo"}}
        config = {"languages": {"eng": "enUS", "esp": "esES"}, "source_prefix": "m:", "new_key_prefix": "wl",
                  "negative_values": []}
        strings = authority.Strings(config, {"eng": {}, "esp": {}}, {"eng": 0, "esp": 0}, source)
        self.assertEqual(strings.resolve("ModStrge9", False, strip_leading_format=True), "ModStrge9")
        self.assertEqual(strings.new["eng"]["ModStrge9"], "to Warlock Skills")
        self.assertEqual(strings.new["esp"]["ModStrge9"], "a las habilidades de brujo")
        for lang in ("eng", "esp"):
            self.assertNotIn("%d", strings.new[lang]["ModStrge9"])

    def test_modstrge9_override_has_no_format_specifier(self):
        cfg = json.loads((PLAN_DIR / "strings.json").read_text(encoding="utf-8"))
        override = cfg["string_overrides"]["ModStrge9"]
        self.assertEqual(override["enUS"], "to Warlock Skill Levels")
        for lang, text in override.items():
            self.assertNotIn("%d", text, f"ModStrge9 override ({lang}) must not contain %d: {text!r}")


@unittest.skipUnless(HAS_REAL_SOURCES, "no real game sources: set WARLOCK_* env vars")
class WarlockAudioStringsRealSourceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.ctx, cls.derived = authority.build(NATIVE, CLASSIC, D2R_STRINGS)
        full_plan = emitter.merge_plans(
            *[json.loads((PLAN_DIR / f).read_text(encoding="utf-8"))
              for f in ("rows.json", "names.json", "ignored.json", "overrides.json", "aliases.json")],
            cls.derived,
        )
        cls.emission = emitter.translate(NATIVE, CLASSIC, full_plan)
        cls.tables = cls.emission.tables
        cls.sounds = cls.tables["sounds"]
        cls.sound_recs = cls.sounds.records()
        cls.sound_by_key = {r[0].lower(): idx for idx, r in enumerate(cls.sound_recs)}

        mpq_order = ("patch_d2.mpq", "d2exp.mpq", "d2sfx.mpq", "d2speech.mpq", "d2xtalk.mpq", "d2data.mpq", "d2char.mpq")
        cls.readers = [anims.open_source(GAME_DIR / name, None) for name in mpq_order if (GAME_DIR / name).exists()]
        cls.stack = anims.ArchiveStack(cls.readers)

    @classmethod
    def tearDownClass(cls):
        cls.stack.close()

    def _has_wav(self, filename: str) -> bool:
        if not filename or filename.lower() in ("none", "null"):
            return False
        fn = filename.lstrip("\\/")
        return any(self.stack.has_file(p + fn) for p in ("data\\global\\sfx\\", "data\\local\\sfx\\", ""))

    def _assert_sound_valid(self, where: str, sound_name: str):
        key = sound_name.strip().lower()
        self.assertIn(key, self.sound_by_key, f"{where}: sound {sound_name!r} missing from sounds.txt")
        idx = self.sound_by_key[key]
        rec = self.sound_recs[idx]
        gsz = max(1, int(self.sounds.get(rec, "Group Size") or 1))
        for g in range(gsz):
            gr = self.sound_recs[idx + g]
            fn = self.sounds.get(gr, "FileName")
            vol = self.sounds.get(gr, "Volume")
            self.assertFalse(vol and vol.isdigit() and int(vol) == 0,
                             f"{where}: sound {gr[0]!r} has Volume=0")
            self.assertTrue(self._has_wav(fn),
                            f"{where}: sound {gr[0]!r} WAV {fn!r} missing from base MPQs")

    def test_all_warlock_sound_aliases_resolve_to_base_wavs(self):
        aliases = json.loads((PLAN_DIR / "aliases.json").read_text(encoding="utf-8"))["aliases"]["sounds"]
        self.assertGreaterEqual(len(aliases), 63)
        for src, dst in aliases.items():
            self._assert_sound_valid(f"aliases.sounds[{src}]", dst)

    def test_all_active_warlock_skills_have_valid_audio(self):
        sk = self.tables["skills"]
        scols = ("stsound", "stsoundclass", "dosound", "dosound a", "dosound b", "tgtsound", "prgsound", "ItemCastSound")
        passives = {"Demonic Mastery", "Levitate", "Enhanced Entropy"}
        monster_only = {"Goatman Stun", "Goatman Frenzy", "Goatman Berserk", "Goatman Cleave", "Tainted Resist Fire"}
        for idx in range(1038, len(sk.records())):
            r = sk.records()[idx]
            name = r[0]
            refs = [(c, sk.get(r, c).strip()) for c in scols if sk.get(r, c).strip()]
            if name not in passives and name not in monster_only:
                self.assertTrue(refs, f"skills[{idx}] ({name}) has no sound cues")
            for c, val in refs:
                self._assert_sound_valid(f"skills[{name}].{c}", val)

    def test_all_visible_warlock_missiles_and_diedsound_have_valid_audio(self):
        mt = self.tables["missiles"]
        mxt = self.tables["missilesx"]
        for idx in range(2665, len(mt.records())):
            r = mt.records()[idx]
            rx = mxt.records()[idx]
            cel = mt.get(r, "CelFile").strip().lower()
            refs = [(c, mt.get(r, c).strip()) for c in ("TravelSound", "HitSound", "ProgSound") if mt.get(r, c).strip()]
            ds = mxt.get(rx, "diedsound").strip()
            if ds:
                srec = self.sound_recs[int(ds)]
                refs.append(("diedsound", srec[0]))
            if cel and cel != "null":
                self.assertTrue(refs, f"missiles[{idx}] ({r[0]}) is visible (CelFile={cel!r}) but silent")
            for c, val in refs:
                self._assert_sound_valid(f"missiles[{r[0]}].{c}", val)

    def test_all_warlock_summons_and_hero_audio_resolve_to_base_wavs(self):
        mon = self.tables["monstats"]
        ms = self.tables["monsounds"]
        ms_by_key = ms.by_key()
        for idx in range(1822, 1825):
            r = mon.records()[idx]
            for col in ("MonSound", "UMonSound"):
                mk = mon.get(r, col).strip()
                self.assertIn(mk.lower(), ms_by_key, f"monstats[{r[0]}].{col}={mk!r} missing in monsounds.txt")
                mrow = ms_by_key[mk.lower()]
                found = 0
                for c in ms.header[1:]:
                    val = ms.get(mrow, c).strip()
                    if not val or val.isdigit() or val == "0":
                        continue
                    self._assert_sound_valid(f"monsounds[{mk}].{c}", val)
                    found += 1
                self.assertGreater(found, 0, f"monsounds[{mk}] has no sounds")

        for wav in ("data\\global\\sfx\\cursor\\intro\\necromancer select.wav",
                    "data\\global\\sfx\\cursor\\intro\\necromancer deselect.wav"):
            self.assertTrue(self.stack.has_file(wav), f"campfire WAV missing: {wav}")

        unit_snd = (REPO_ROOT / "Source" / "D2Client" / "Unit" / "UnitSnd.cpp").read_text(encoding="utf-8")
        m = re.search(r"gaUnitSoundIdsNecromancer\[[^\]]+\]\s*=\s*\{([^}]+)\}", unit_snd, re.S)
        self.assertIsNotNone(m)
        ids = [int(x, 0) for x in re.findall(r"0x[0-9a-fA-F]+|\b\d+\b", m.group(1)) if int(x, 0) > 0]
        self.assertEqual(len(ids), 11)
        for sid in ids:
            self._assert_sound_valid(f"UnitSnd.gaUnitSoundIdsNecromancer[{sid}]", self.sound_recs[sid][0])

    def test_zero_missing_empty_or_placeholder_warlock_strings(self):
        self.assertEqual(authority.run_checks(self.ctx), {})
        for lang, new_map in self.ctx.strings.new.items():
            for key, text in new_map.items():
                self.assertTrue(text.strip(), f"empty new string ({lang}): {key}")
                self.assertNotIn("[PH]", text, f"placeholder new string ({lang}): {key}={text!r}")
            self.assertIn("ModStrge9", new_map)
            self.assertNotIn("%d", new_map["ModStrge9"], f"ModStrge9 ({lang}) must not contain %d")
        self.assertEqual(self.ctx.strings.new["eng"]["ModStrge9"], "to Warlock Skill Levels")


if __name__ == "__main__":
    unittest.main()
