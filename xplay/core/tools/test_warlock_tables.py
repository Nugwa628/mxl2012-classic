#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Tests of warlock_tables.py on small made-up tables."""
import copy
import hashlib
import json
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import warlock_tables as wt  # noqa: E402


def txt(header, *rows):
    return "".join("\t".join(r) + "\r\n" for r in (header, *rows)).encode("latin-1")


SKILLS_C = ["skill", "Id", "charclass", "srvmissile", "aurastate", "passivestat1", "passivecalc1", "summon", "dosound",
            "delay", "calc1"]
SKILLS_N = ["skill", "*Id", "charclass", "srvmissile", "aurastate", "passivestat1", "passivecalc1", "summon", "dosound",
            "globaldelay", "calc1", "calc5", "Param9", "passivestat6", "passivecalc6", "rightskill", "*eol"]
MISSILES_C = ["Missile", "Id", "Range", "LevRange", "CelFile", "Skill", "SubMissile1", "HitSound"]
MISSILES_N = ["Missile", "*ID", "Range", "Radius", "CelFile", "Skill", "SubMissile1", "HitSound", "OnDiedSound"]

CLASSIC = {
    "skills": txt(SKILLS_C, ["Attack", "0", "", "", "", "", "", "", "", "", ""]),
    "missiles": txt(MISSILES_C, ["arrow", "0", "40", "", "arrow", "", "", ""]),
    "overlay": txt(["overlay", "Filename"], ["spark", "spark"], ["Expansion", ""], ["glow", "glow"]),
    "states": txt(["state", "id"], ["none", "0"]),
    "itemstatcost": txt(["Stat", "ID"], ["strength", "0"], ["energy", "1"]),
    "monstats": txt(["Id", "hcIdx"], ["skeleton", "0"]),
    "sounds": txt(["Sound", "Index"], ["cast_1", "0"]),
    "skillcalc": txt(["code"], ["lvl"], ["par1"], ["par2"]),
    "misscalc": txt(["code"], ["lvl"], ["par1"]),
    "playerclass": txt(["Player Class", "Code"], ["Warlock", "war"]),
    "untouched": txt(["a"], ["1"]),
}

NATIVE = {
    "skills": txt(SKILLS_N,
                  ["Hex", "373", "war", "bolt", "none", "energy", "par1*lvl", "skeleton", "cast_1", "25",
                   "skill('Attack'.par1)+stat('energy'.accr)", "min(lvl,5)", "100", "strength", "lvl", "1", "0"],
                  ["Unused", "374", "war", "", "", "", "", "", "", "", "", "", "", "", "", "", "0"]),
    "missiles": txt(MISSILES_N,
                    ["bolt", "700", "100+(lvl*25)", "", "bolt_hd", "Hex", "puff", "Warlock_Hit", ""],
                    ["puff", "701", "par1", "min(lvl,4)", "arrow", "", "", "", "cast_1"]),
}

PLAN = {
    "rows": {"skills": ["Hex"], "missiles": ["bolt", "puff"]},
    "ignored": {"skills": {"rightskill": "classic has no such switch"}},
    "aliases": {"sounds": {"Warlock_Hit": "cast_1"}, "cels": {"bolt_hd": "arrow"}},
}


class Case(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = pathlib.Path(self.tmp.name)
        self.classic = dict(CLASSIC)
        self.native = dict(NATIVE)
        self.plan = copy.deepcopy(PLAN)

    def folder(self, name, tables):
        path = self.root / name
        path.mkdir(exist_ok=True)
        for table, data in tables.items():
            (path / f"{table}.txt").write_bytes(data)
        return path

    def emit(self, out="out"):
        return wt.emit(self.folder("native", self.native), self.folder("classic", self.classic), self.root / out,
                       self.plan)

    def row(self, emission, table, key):
        t = emission.tables[table]
        return dict(zip(t.header, t.by_key()[key.lower()]))

    def missile(self, column, value):
        lines = self.native["missiles"].decode().split("\r\n")
        cells = lines[1].split("\t")
        cells[MISSILES_N.index(column)] = value
        lines[1] = "\t".join(cells)
        self.native["missiles"] = "\r\n".join(lines).encode()

    def fails(self, pattern):
        with self.assertRaisesRegex(wt.EmitError, pattern):
            self.emit()
        self.assertFalse((self.root / "out").exists(), "a failed run must write nothing")


class Emission(Case):
    def test_rows_are_only_appended(self):
        self.emit()
        for name, data in CLASSIC.items():
            out = (self.root / "out" / wt.EXCEL / f"{name}.txt").read_bytes()
            self.assertTrue(out.startswith(data), name)
            if name not in PLAN["rows"]:
                self.assertEqual(out, data, name)

    def test_columns_ids_and_sidecars(self):
        out = self.emit()
        hex_ = self.row(out, "skills", "Hex")
        self.assertEqual((hex_["Id"], hex_["delay"], hex_["passivecalc1"]), ("1", "25", "par1*lvl"))
        x = self.row(out, "skillsx", "Hex")
        self.assertEqual((x["Param9"], x["calc5"], x["passivestat6"], x["passivecalc6"]),
                         ("100", "min(lvl,5)", "strength", "lvl"))
        self.assertEqual([r[0] for r in out.tables["skillsx"].records()], ["Attack", "Hex"])
        self.assertEqual([r[0] for r in out.tables["overlayx"].records()], ["spark", "glow"])

    def test_aliases(self):
        bolt = self.row(self.emit(), "missiles", "bolt")
        self.assertEqual((bolt["HitSound"], bolt["CelFile"]), ("cast_1", "arrow"))

    def test_linear_formula_goes_to_the_base_columns_and_the_rest_to_the_sidecar(self):
        out = self.emit()
        bolt, bolt_x = self.row(out, "missiles", "bolt"), self.row(out, "missilesx", "bolt")
        self.assertEqual((bolt["Range"], bolt["LevRange"], bolt_x["Range"]), ("100", "25", ""))
        puff, puff_x = self.row(out, "missiles", "puff"), self.row(out, "missilesx", "puff")
        self.assertEqual((puff["Range"], puff["LevRange"]), ("", ""))
        self.assertEqual((puff_x["Range"], puff_x["Radius"], puff_x["diedsound"]), ("par1", "min(lvl,4)", "0"))
        self.assertEqual((puff["Id"], self.row(out, "missiles", "arrow")["Id"]), ("2", "0"))

    def test_a_renamed_row_takes_its_references_and_formulas_with_it(self):
        self.classic["skills"] += b"\t".join([b"Hex", b"1"] + [b""] * 9) + b"\r\n"
        self.missile("Radius", "skill('Hex'.lvl)")
        with self.assertRaisesRegex(wt.EmitError, "'Hex' is already"):
            self.emit("clash")
        self.plan["names"] = {"skills": {"Hex": "Hex W"}}
        out = self.emit()
        self.assertEqual(self.row(out, "skills", "Hex W")["Id"], "2")
        self.assertEqual(self.row(out, "missiles", "bolt")["Skill"], "Hex W")
        self.assertEqual(self.row(out, "missilesx", "bolt")["Radius"], "skill('Hex W'.lvl)")

    def test_linear(self):
        for text, parts in (("6", (6, 0)), ("7+(lvl*2)", (7, 2)), ("128+128*lvl", (128, 128)), ("lvl", (0, 1)),
                            ("(lvl+1)*3-lvl", (3, 2)), ("lvl*lvl", None), ("lvl/2", None), ("par1", None),
                            ("(lvl>5)?1:2", None), ("skill('A'.len)", None)):
            self.assertEqual(wt.linear(text), parts, text)

    def test_two_runs_are_equal(self):
        def tree(out):
            self.emit(out)
            base = self.root / out
            return {str(p.relative_to(base)): p.read_bytes() for p in sorted(base.rglob("*")) if p.is_file()}

        first, second = tree("one"), tree("two")
        self.assertEqual(first, second)
        self.assertEqual(tree("one"), first)
        manifest = json.loads(first[wt.MANIFEST])
        self.assertEqual(set(manifest["outputs"]), set(first) - {wt.MANIFEST})
        for name, digest in manifest["outputs"].items():
            self.assertEqual(digest, hashlib.sha256(first[name]).hexdigest())
        self.assertEqual(manifest["inputs"]["classic/untouched.txt"], hashlib.sha256(CLASSIC["untouched"]).hexdigest())
        self.assertIn("native/skills.txt", manifest["inputs"])
        self.assertIn("plan", manifest["inputs"])

    def test_classic_overrides_patch_existing_row(self):
        self.classic["itemstatcost"] = txt(["Stat", "ID", "Send Bits"], ["strength", "0", "8"], ["energy", "1", "8"],
                                           ["modifierlist_skill", "2", "9"])
        self.plan["classic_overrides"] = {"itemstatcost": {"modifierlist_skill": {"Send Bits": "11"}}}
        out = self.emit()
        self.assertEqual(self.row(out, "itemstatcost", "modifierlist_skill")["Send Bits"], "11")
        self.assertEqual(self.row(out, "itemstatcost", "strength")["Send Bits"], "8")
        raw = (self.root / "out" / wt.EXCEL / "itemstatcost.txt").read_bytes()
        self.assertIn(b"modifierlist_skill\t2\t11\r\n", raw)

    def test_pettype_mclass_remaps_and_icons_alias(self):
        self.classic["monstats"] = txt(["Id", "hcIdx"], ["skeleton", "0"], ["zombie", "1"])
        self.classic["pettype"] = txt(["pet type", "idx", "baseicon", "mclass1", "micon1"],
                                      ["golem", "0", "earthgolumicon", "", ""])
        self.native["monstats"] = txt(["Id", "hcIdx"], ["skeleton", "0"], ["wargoatman", "1"])
        self.native["pettype"] = txt(["pet type", "idx", "baseicon", "mclass1", "micon1"],
                                     ["demon", "1", "BindDemon", "1", "Khazra"])
        self.plan["rows"]["monstats"] = ["wargoatman"]
        self.plan["rows"]["pettype"] = ["demon"]
        self.plan["aliases"]["cels"].update({"BindDemon": "bloodgolumicon", "Khazra": "earthgolumicon"})
        out = self.emit()
        demon = self.row(out, "pettype", "demon")
        self.assertEqual((demon["baseicon"], demon["mclass1"], demon["micon1"]),
                         ("bloodgolumicon", "2", "earthgolumicon"))

    def test_extra_rows_tiles_burn_and_overlay_pair_by_name(self):
        self.native["overlay"] = txt(["overlay", "Filename"], ["apocalypse", "apocalypse"])
        self.plan["rows"]["overlay"] = ["apocalypse"]
        self.plan["overrides"] = {
            "missiles": {"bolt": {"floor": "1", "tiles": "4x2", "burn": "boltburn"}},
            "overlay": {"apocalypse": {"pair": "apocalypse_front"}},
        }
        self.plan["extra_rows"] = {
            "missiles": {"boltburn": {"_copy": "bolt", "CelFile": "null", "floor": "1", "tiles": "2x2"}},
            "overlay": {"apocalypse_front": {"_copy": "apocalypse", "Filename": "apocalypse_front"}},
        }
        out = self.emit()
        burn = self.row(out, "missiles", "boltburn")
        bolt_x = self.row(out, "missilesx", "bolt")
        burn_x = self.row(out, "missilesx", "boltburn")
        self.assertEqual(bolt_x["tiles"], "4x2")
        self.assertEqual(bolt_x["burn"], burn["Id"])
        self.assertEqual((burn["CelFile"], burn_x["tiles"], burn_x["floor"]), ("null", "2x2", "1"))
        apoc_x = self.row(out, "overlayx", "apocalypse")
        front_idx = [r[0].lower() for r in out.tables["overlay"].records()].index("apocalypse_front")
        self.assertEqual(apoc_x["pair"], str(front_idx))

    def test_bad_tiles_rejected(self):
        self.plan["overrides"] = {"missiles": {"bolt": {"tiles": "5x4"}}}
        self.fails("bad tiles value")


class Failures(Case):
    def test_unknown_column(self):
        del self.plan["ignored"]
        self.fails("unknown column 'rightskill'")

    def test_unknown_column_even_when_empty(self):
        self.native["missiles"] = self.native["missiles"].replace(b"\r\n", b"\tNewThing\r\n", 1)
        self.fails("unknown column 'NewThing'")

    def test_missing_references(self):
        for column, value, pattern in (("Skill", "Nope", "missing skills 'Nope'"),
                                       ("SubMissile1", "Nope", "missing missiles 'Nope'"),
                                       ("HitSound", "Nope", "missing sounds 'Nope'")):
            with self.subTest(column):
                self.native = dict(NATIVE)
                self.missile(column, value)
                self.fails(pattern)

    def test_missing_skill_references(self):
        for column, pattern in (("aurastate", "missing states"), ("passivestat1", "missing itemstatcost"),
                                ("summon", "missing monstats"), ("charclass", "missing playerclass"),
                                ("srvmissile", "missing missiles"), ("passivestat6", "missing itemstatcost")):
            with self.subTest(column):
                self.plan["native_overrides"] = {"skills": {"Hex": {column: "Nope"}}}
                self.fails(pattern)

    def test_sidecar_values_from_a_plan_are_placed_and_checked(self):
        self.native["overlay"] = txt(["overlay", "Filename"], ["flame", "flame"])
        self.plan["rows"]["overlay"] = ["flame"]
        self.plan["overrides"] = {"overlay": {"flame": {"pair": "glow", "variants": "3"}}}
        x = self.row(self.emit("ok"), "overlayx", "flame")
        self.assertEqual((x["pair"], x["variants"]), ("1", "3"))
        self.plan["overrides"]["overlay"]["flame"]["pair"] = "Nope"
        self.fails("missing overlay 'Nope'")

    def test_unplaceable_formula(self):
        for value, pattern in (("sksrc('Hex'.lvl)", "no function 'sksrc'"),
                               ("stat('energy'.accr)", "no function 'stat'"),
                               ("skill('Nope'.lvl)", "missing skills"),
                               ("lvl+nonsense", "unknown code 'nonsense'"),
                               ("skill('Hex'.zzz)", r"unknown code \.zzz"),
                               ("min(lvl,4", "unbalanced"),
                               ("lvl$", "bad text")):
            with self.subTest(value):
                self.native = dict(NATIVE)
                self.missile("Radius", value)
                self.fails(pattern)

    def test_native_override_places_a_formula(self):
        self.missile("Radius", "sksrc('Hex'.lvl)")
        self.plan["native_overrides"] = {"missiles": {"bolt": {"Radius": "skill('Hex'.lvl)"}}}
        self.assertEqual(self.row(self.emit(), "missilesx", "bolt")["Radius"], "skill('Hex'.lvl)")

    def test_bad_rows_and_plans(self):
        for change, pattern in (({"rows": {"skills": ["Nope"]}}, "no native row"),
                                ({"rows": {"skills": ["Hex", "Hex"]}}, "already in the classic table"),
                                ({"ignored": {"skills": {"nothing": "x"}}}, "no native column"),
                                ({"ignored": {"skills": {"rightskill": ""}}}, "no reason"),
                                ({"overrides": {"skills": {"Hex": {"nothing": "1"}}}}, "has no column"),
                                ({"classic_overrides": {"itemstatcost": {"nope": {"ID": "1"}}}}, "no classic row"),
                                ({"classic_overrides": {"itemstatcost": {"strength": {"nothing": "1"}}}}, "has no column")):
            with self.subTest(pattern):
                self.plan = copy.deepcopy(PLAN)
                for key, value in change.items():
                    self.plan[key].update(value) if key in self.plan else self.plan.update({key: value})
                self.fails(pattern)

    def test_output_may_not_overlap_an_input(self):
        with self.assertRaisesRegex(wt.EmitError, "overlaps"):
            self.emit("classic/sub")

    def test_plans_do_not_overwrite_each_other(self):
        with self.assertRaisesRegex(wt.EmitError, "given twice"):
            wt.merge_plans({"rows": {"skills": ["a"]}}, {"rows": {"skills": ["b"]}})


class Formats(unittest.TestCase):
    def test_rewrite(self):
        self.assertEqual(wt.rewrite_format("%+d%% %i %s %u %+i"), "+%d%% %d %s %u +%d")
        for bad in ("%.1f", "%5d", "%x", "100%"):
            with self.subTest(bad), self.assertRaises(wt.EmitError):
                wt.rewrite_format(bad)


if __name__ == "__main__":
    unittest.main()
