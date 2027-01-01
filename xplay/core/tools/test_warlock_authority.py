# SPDX-License-Identifier: AGPL-3.0-or-later
"""Each check of warlock_authority.py passes on the real sources and fails on one wrong value.

The sources are the owner's game files; where one is absent its tests are skipped (not run, not passed).
WARLOCK_NATIVE_TABLES, WARLOCK_CLASSIC_TABLES and WARLOCK_D2R_STRINGS name other copies.
"""
import os
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import warlock_authority as authority
import warlock_tables as emitter


def source(variable):
    val = os.environ.get(variable)
    return pathlib.Path(val) if val else pathlib.Path("/nonexistent/unset-" + variable)


NATIVE = source("WARLOCK_NATIVE_TABLES")
CLASSIC = source("WARLOCK_CLASSIC_TABLES")
D2R_STRINGS = source("WARLOCK_D2R_STRINGS")

# check -> [(side, table, row number or name, column, wrong value)]; every entry alone must fail the check.
WRONG_CELLS = {
    "skill_ids": [("native", "skills", 390, "charclass", "nec"), ("native", "skills", 404, "charclass", "war")],
    "casts": [("native", "skills", 382, "seqnum", "7"), ("native", "skills", 399, "anim", "SQ")],
    "skpoints": [("native", "skills", 384, "reqlevel", "30"),
                 ("native", "skills", 373, "skpoints", "stat('newskills'.accr)+1")],
    "hitshift": [("native", "skills", 394, "HitShift", "8"), ("native", "skills", 421, "HitShift", "8")],
    "synergy": [("native", "skills", 395, "EDmgSymPerCalc", "20*ulvl"),
                ("native", "skills", 380, "DmgSymPerCalc", "(100+(10*ulvl))*(100+stat('energy'.accr))/100-100"),
                ("classic", "skills", "DSK 2", "passivecalc2", "1")],
    "weapon_count": [("native", "skills", 383, "passivereqweaponcount", "2")],
    "client_functions": [("native", "skills", 10, "cltdofunc", "120"), ("native", "skills", 399, "cltdofunc", "76")],
    "summons": [("native", "monstats", 742, "maxHP", "2"), ("native", "monstats", 744, "MinHP(H)", "0"),
                ("native", "monstats", 743, "Code", "GM"), ("native", "monstats", 742, "AI", "NecroPet"),
                ("native", "monstats", 744, "noRatio", "")],
    "pettypes": [("native", "pettype", 20, "pet type", "demons"), ("native", "skills", 382, "pettype", "demon")],
    "hexes": [("native", "skills", 385, "aurastate", "hexpurge"), ("native", "states", "hexsiphon", "vfxweaponstate", "4")],
    "negative_values": [("native", "skills", 383, "passivecalc2", "min(ln78,50)"),
                        ("native", "skills", 385, "aurastatcalc2", "25")],
    "native_ids": [("native", "itemstatcost", 362, "Stat", "psychicwardmaximum")],
    "stat_widths": [("classic", "itemstatcost", "strength", "Send Bits", "33"),
                    ("out", "itemstatcost", "modifierlist_skill", "Send Bits", "10")],
    "missile_cels": [("native", "missiles", 724, "CelFile", "Firebolt")],
    "overlay_files": [("native", "overlay", 1, "Filename", "null"), ("classic", "overlay", 1, "Filename", "null")],
    "class_row": [("native", "charstats", "Warlock", "vit", "20"), ("native", "charstats", "Warlock", "ManaPerMagic", "8")],
    "experience": [("native", "experience", "1", "Warlock", "1"), ("classic", "experience", "MaxLvl", "Amazon", "99")],
    "playerclass": [("out", "playerclass", 7, "Code", "wrl")],
    "emitted_ids": [("out", "states", 255, "state", "cooldown2"), ("out", "itemstatcost", 509, "Stat", "psychicwardmax")],
    "emitted_skills": [("out", "skills", "Miasma Chains", "cltdofunc", ""), ("out", "skills", "Blood Boil", "HitShift", "8"),
                       ("out", "skills", "Warlock Abyss", "skpoints", "1")],
    "emitted_class_row": [("out", "charstats", "Warlock", "str", "25"), ("out", "charstats", "Warlock", "item1", "box")],
    "emitted_summons": [("out", "monstats", "warbighead", "maxHP", "200")],
    "emitted_tooltips": [("out", "skilldesc", "bind demon", "dsc3line3", ""),
                         ("out", "skilldesc", "warlock abyss", "dsc2calca1", "miss('abyssexplode'.rad)")],
    "strings": [("out", "skilldesc", "levitate", "desctexta1", "NoSuchString")],
    "state_colorshifts": [("out", "states", "bind_demon", "colorshift", "130")],
    "emitted_pettypes": [("out", "pettype", "demon", "mclass1", "743"),
                         ("out", "pettype", "demon", "baseicon", "BindDemon"),
                         ("out", "pettype", "binddemon", "baseicon", "BindDemon")],
}
# Checks that are not about one cell have their own test.
OTHER_TESTS = {"classic_counts", "emitted_counts"}


@unittest.skipUnless(NATIVE.is_dir() and CLASSIC.is_dir() and D2R_STRINGS.is_dir(), "no game files: not run")
class RealSourceTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.context, cls.derived = authority.build(NATIVE, CLASSIC, D2R_STRINGS)

    def fails(self, name):
        with self.assertRaises(authority.AuthorityError, msg=name):
            authority.CHECKS[name](self.context)

    def set_cell(self, side, table_name, row_key, column, value):
        table = getattr(self.context, side)[table_name]
        row = (authority.row_at(table, row_key) if isinstance(row_key, int)
               else authority.row_named(table, row_key))
        at = table.column(column)
        self.assertIsNotNone(at, f"{table_name}.{column}")
        before = list(row)
        row.extend([""] * (at + 1 - len(row)))
        self.assertNotEqual(row[at], value, f"{table_name}.{column} already is {value!r}")
        row[at] = value

        def restore():
            row[:] = before

        self.addCleanup(restore)
        return restore

    def test_the_real_sources_pass_every_check(self):
        self.assertEqual(authority.run_checks(self.context), {})

    def test_every_check_has_a_wrong_value_test(self):
        self.assertEqual(set(WRONG_CELLS) | OTHER_TESTS, set(authority.CHECKS))

    def test_one_wrong_value_fails_its_check(self):
        for name, cells in WRONG_CELLS.items():
            for wrong in cells:
                with self.subTest(check=name, cell=wrong):
                    restore = self.set_cell(*wrong)
                    self.fails(name)
                    restore()
                    authority.CHECKS[name](self.context)

    def test_a_row_too_many_fails_the_counts(self):
        for name, side in (("classic_counts", "classic"), ("emitted_counts", "out")):
            for table_name in ("states", "missiles"):
                with self.subTest(check=name, table=table_name):
                    table = getattr(self.context, side)[table_name]
                    table.added.append(["extra"])
                    try:
                        self.fails(name)
                    finally:
                        table.added.pop()

    def test_a_missing_ignored_reason_fails_the_class_row(self):
        ignored = self.context.plan["ignored"]["charstats"]
        reason = ignored.pop("HealthPotionPercent")
        self.addCleanup(ignored.__setitem__, "HealthPotionPercent", reason)
        self.fails("class_row")

    def test_a_plus_sign_on_a_negative_string_fails(self):
        new = self.context.strings.new["eng"]
        key = "StrSkillRequirements"
        self.addCleanup(new.__setitem__, key, new[key])
        new[key] = "Weapon Requirements +%d%%"
        self.fails("strings")

    def test_the_derived_plan_is_disjoint_from_the_static_one(self):
        emitter.merge_plans(authority.static_plan(), self.derived)


class DerivationTest(unittest.TestCase):
    def table(self, name, *lines):
        return emitter.Table(name, "".join("\t".join(line) + "\r\n" for line in lines).encode())

    def test_formulas_use_c_division_and_the_given_inputs(self):
        value = {"ulvl": 7, "energy": 20}
        self.assertEqual(authority.evaluate("(0-7)/2", None), -3)
        self.assertEqual(authority.evaluate("(ulvl<8)?min(ulvl,3):0", lambda name, args: value[name]), 3)
        self.assertEqual(authority.evaluate("stat('energy'.accr)+1", lambda name, args: value[args[0]]), 21)

    def test_missile_values_classic_lacks_become_formulas(self):
        missiles = self.table("missiles", ["Missile", "Range", "Radius"], ["a", "par2", "sksrc('S'.lvl)/par5"],
                              ["b", "100+(lvl*25)", "4"])
        self.assertEqual(authority.inline_missile_calcs("miss('a'.rang)+miss('a'.par1)", missiles),
                         "(miss('a'.par2))+miss('a'.par1)")
        self.assertEqual(authority.inline_missile_calcs("miss('a'.rad)", missiles),
                         "(skill('S'.lvl)/miss('a'.par5))")
        self.assertEqual(authority.inline_missile_calcs("miss('b'.rang)", missiles), "miss('b'.rang)")

    def test_a_fifth_dsc2_line_moves_to_a_free_dsc3_slot(self):
        header = ["skilldesc"] + [f"{s}{p}{n}" for s, count in authority.DESC_SECTIONS
                                  for p in ("line", "texta", "textb", "calca", "calcb") for n in range(1, count + 1)]
        values = {f"dsc2line{n}": str(n) for n in range(1, 6)}
        values["dsc3line1"] = "40"
        table = self.table("skilldesc", header, ["x", *(values.get(c, "") for c in header[1:])])
        sections, moved = authority.fit_sections(table, table.rows[0])
        self.assertTrue(moved)
        self.assertEqual([line[0] for line in sections["dsc2"]], ["1", "2", "3", "4"])
        self.assertEqual([line[0] for line in sections["dsc3"]], ["40", "5"])

    def test_a_string_is_reused_rekeyed_or_added(self):
        source = {key: {"enUS": text} for key, text in
                  {"same": "Fire", "label": "Cost: %d", "other": "New words", "new": "Up %+d"}.items()}
        classic = {"eng": {"same": "Fire", "label": "Cost: ", "other": "Old words"}}
        config = {"languages": {"eng": "enUS"}, "source_prefix": "m:", "new_key_prefix": "wl", "negative_values": []}
        strings = authority.Strings(config, classic, {"eng": 0}, source)
        self.assertEqual(strings.resolve("m:same", True), "same")
        self.assertEqual(strings.resolve("label", False), "label")
        self.assertEqual(strings.resolve("label", True), "wllabel")
        self.assertEqual(strings.resolve("other", False), "wlother")
        self.assertEqual(strings.resolve("new", True), "new")
        self.assertEqual(strings.new["eng"], {"wllabel": "Cost: %d", "wlother": "New words", "new": "Up +%d"})
        with self.assertRaises(authority.AuthorityError):
            strings.resolve("absent", False)

    def test_multiline_strings_reverse_lines_when_requested(self):
        source = {
            "long": {"enUS": "First line \n second line"},
            "three": {"enUS": "Line one\nLine two\nLine three"},
            "plain": {"enUS": "Keep\nOrder"},
        }
        config = {"languages": {"eng": "enUS"}, "source_prefix": "m:", "new_key_prefix": "wl", "negative_values": []}
        strings = authority.Strings(config, {"eng": {}}, {"eng": 0}, source)
        self.assertEqual(strings.resolve("long", False, reverse_lines=True), "long")
        self.assertEqual(strings.resolve("three", False, reverse_lines=True), "three")
        self.assertEqual(strings.resolve("plain", False, reverse_lines=False), "plain")
        self.assertEqual(strings.new["eng"]["long"], "second line\nFirst line")
        self.assertEqual(strings.new["eng"]["three"], "Line three\nLine two\nLine one")
        self.assertEqual(strings.new["eng"]["plain"], "Keep\nOrder")


if __name__ == "__main__":
    unittest.main()
