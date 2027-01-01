#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Median XL 2012 authority for the Classic Warlock (SPEC 2.8, 2.10): checks the sources and the emitted rows, and
derives the plan entries that need Median's own text or formulas, so none of them is kept in git.

usage: warlock_authority.py check NATIVE_TABLES CLASSIC_TABLES --d2r-strings DIR
       warlock_authority.py plan  NATIVE_TABLES CLASSIC_TABLES --d2r-strings DIR OUT_DIR

`plan` writes OUT_DIR/derived.json (give it to warlock_tables.py after the plans in warlock_rows/) and
OUT_DIR/strings.new.json, the strings to append to patchstring.tbl, per language folder.
"""
import argparse
import copy
import json
import pathlib
import re
import struct
import sys

import warlock_tables as emitter

PLAN_DIR = pathlib.Path(__file__).resolve().parent / "warlock_rows"
PLAN_FILES = ("rows.json", "names.json", "ignored.json", "overrides.json", "aliases.json")
NATIVE_TABLES = ("skills", "skilldesc", "missiles", "overlay", "states", "itemstatcost", "monstats", "monstats2",
                 "pettype", "charstats", "playerclass", "experience",
                 "itemtypes", "properties", "armor", "uniqueitems", "magicprefix", "magicsuffix", "runes", "gamble", "cubemain")
M6_TAIL_TABLES = ("armor", "uniqueitems", "magicprefix", "magicsuffix", "runes", "gamble", "cubemain")
CLASSIC_TABLES = NATIVE_TABLES
EMITTED_TABLES = tuple(t for t in NATIVE_TABLES if t != "experience")
DESC_SECTIONS = (("desc", 6), ("dsc2", 5), ("dsc3", 7))
CLASSIC_SLOTS = {"desc": 6, "dsc2": 4, "dsc3": 7}
STRING_NAME_COLUMNS = ("str name", "str short", "str long", "str alt")
CLASSIC_MAX_COLORSHIFT = 109


class AuthorityError(Exception):
    pass


def require(condition, message):
    if not condition:
        raise AuthorityError(message)


def load_json(name):
    return json.loads((PLAN_DIR / name).read_text(encoding="utf-8"))


def static_plan():
    return emitter.merge_plans(*(load_json(name) for name in PLAN_FILES))


def cell(table, row, column):
    require(table.column(column) is not None, f"{table.name}: no column {column!r}")
    return table.get(row, column)


def row_at(table, number):
    records = table.records()
    require(number < len(records), f"{table.name}: no row {number}")
    return records[number]


def row_named(table, key):
    row = table.by_key().get(key.lower())
    require(row is not None, f"{table.name}: no row {key!r}")
    return row


# Strings.

def read_tbl(path):
    data = pathlib.Path(path).read_bytes()
    count = struct.unpack_from("<H", data, 2)[0]
    entries = 21 + 2 * count

    def text(at):
        raw = data[at:data.index(b"\0", at)]
        try:
            return raw.decode("utf-8")
        except UnicodeDecodeError:
            return raw.decode("latin-1")

    out = []
    for slot in struct.unpack_from(f"<{count}H", data, 21):
        _, _, _, key, value, _ = struct.unpack_from("<BHIIIH", data, entries + 17 * slot)
        out.append((text(key), text(value)))
    return out


def read_json_strings(path):
    return {entry["Key"]: entry for entry in json.loads(pathlib.Path(path).read_text(encoding="utf-8-sig"))}


class Strings:
    """classic: {folder: {key: text}}, patch_count: {folder: rows of patchstring.tbl}, source: {key: json entry}."""

    def __init__(self, config, classic, patch_count, source):
        self.config, self.classic, self.patch_count, self.source = config, classic, patch_count, source
        self.new = {folder: {} for folder in classic}

    @classmethod
    def load(cls, config, native_dir, classic_dir, d2r_dir):
        classic, patch_count = {}, {}
        lng = pathlib.Path(classic_dir).parents[1] / "local" / "lng"
        for folder in config["languages"]:
            merged = {}
            for name in config["classic_tables"]:
                # A translation overrides only some of the tables; patchstring.tbl is the one that is appended to.
                if name != "patchstring.tbl" and not (lng / folder / name).exists():
                    continue
                entries = read_tbl(lng / folder / name)
                merged.update(entries)
                if name == "patchstring.tbl":
                    patch_count[folder] = len(entries)
            classic[folder] = merged
        classic = {folder: {**classic["eng"], **table} for folder, table in classic.items()}
        strings_root = pathlib.Path(native_dir).parents[1] / "local" / "lng" / "strings"
        mod_dirs = [d for d in sorted(strings_root.iterdir())
                    if d.is_dir() and (d / config["median_files"][0]).exists()]
        require(len(mod_dirs) == 1, f"strings: expected 1 mod strings dir under {strings_root}, got {mod_dirs}")
        median = mod_dirs[0]
        source_prefix = config.get("source_prefix") or f"{median.name}:"
        source = {}
        for path in [median / name for name in config["median_files"]] + sorted(pathlib.Path(d2r_dir).glob("*.json")):
            for key, entry in read_json_strings(path).items():
                source.setdefault(key, entry)
        return cls({**config, "source_prefix": source_prefix}, classic, patch_count, source)

    def resolve(self, key, is_format, reverse_lines=False, strip_leading_format=False):
        """The key the classic tables use for Median's `key`, adding the text to `new` when classic lacks it."""
        prefix = self.config["source_prefix"]
        plain = key[len(prefix):] if key.startswith(prefix) else key
        entry = self.config.get("string_overrides", {}).get(plain) or self.source.get(key) or self.source.get(plain)
        if entry is None:
            require(all(plain in table for table in self.classic.values()), f"strings: {key!r} has no source")
            return plain
        english = entry[self.config["languages"]["eng"]]
        wanted = {folder: (entry.get(language) or english) for folder, language in self.config["languages"].items()}
        have = self.classic["eng"].get(plain)
        if have is None:
            out = plain
        elif have == english or ("%" in english and "%" not in have and not is_format):
            return plain
        else:
            out = self.config["new_key_prefix"] + plain
            require(out not in self.classic["eng"], f"strings: new key {out!r} is already in classic")
        for folder, text in wanted.items():
            self.new[folder][out] = self.rewrite(plain, text, reverse_lines=reverse_lines,
                                                 strip_leading_format=strip_leading_format)
        return out

    def rewrite(self, key, text, reverse_lines=False, strip_leading_format=False):
        if key in self.config["negative_values"]:
            text = re.sub(r"%\+([di])", r"%\1", text)
        text = emitter.rewrite_format(text)
        if strip_leading_format:
            text = re.sub(r"^\+?%[di]\s+", "", text)
        if reverse_lines and "\n" in text:
            text = "\n".join(line.strip() for line in reversed(text.split("\n")))
        return text


# Derived plan.

def new_rows(plan, native, table):
    return [(key, row_named(native[table], key)) for key in plan["rows"][table]]


def inline_missile_calcs(formula, missiles):
    """miss('m'.rad) and a non-linear miss('m'.rang) become the missile's own formula: classic only has linear ranges."""
    def sub(match):
        row = row_named(missiles, match[1])
        source = cell(missiles, row, "Radius" if match[2] == "rad" else "Range")
        require(source != "", f"missiles[{match[1]}]: miss(.{match[2]}) of an empty formula")
        if match[2] == "rang" and emitter.linear(source):
            return match[0]
        source = source.replace("sksrc(", "skill(")
        return "(" + re.sub(r"(?<![.\w])(par\d)\b", lambda m: f"miss('{match[1]}'.{m[1]})", source) + ")"

    return re.sub(r"miss\('([^']+)'\.(rad|rang)\)", sub, formula)


def desc_lines(table, row, section, slots):
    """[(line type, texta, textb, calca, calcb)] of the used slots."""
    out = []
    for n in range(1, slots + 1):
        line = tuple(table.get(row, f"{section}{part}{n}") for part in ("line", "texta", "textb", "calca", "calcb"))
        if line[0]:
            out.append(line)
    return out


def fit_sections(table, row):
    """Median's three tooltip sections in classic's slots: D2R's fifth dsc2 line has no classic column."""
    sections = {name: desc_lines(table, row, name, count) for name, count in DESC_SECTIONS}
    overflow = sections["dsc2"][CLASSIC_SLOTS["dsc2"]:]
    sections["dsc2"] = sections["dsc2"][:CLASSIC_SLOTS["dsc2"]]
    sections["dsc3"] += overflow
    require(len(sections["dsc3"]) <= CLASSIC_SLOTS["dsc3"], f"skilldesc[{row[0]}]: no classic slot left")
    moved = bool(table.get(row, "dsc2line5"))
    return sections, moved


def derive_skilldesc(plan, native, strings):
    table, config, out = native["skilldesc"], strings.config, {}
    for key, row in new_rows(plan, native, "skilldesc"):
        changes = {}

        def put(column, value):
            if table.get(row, column) != value:
                changes[column] = value

        for column in STRING_NAME_COLUMNS:
            if table.get(row, column):
                put(column, strings.resolve(table.get(row, column), False,
                                            reverse_lines=column in ("str short", "str long")))
        sections, moved = fit_sections(table, row)
        for name, count in CLASSIC_SLOTS.items():
            lines = sections[name]
            if not moved:
                # Keep Median's slot positions; only the values change.
                lines = [tuple(table.get(row, f"{name}{part}{n}")
                               for part in ("line", "texta", "textb", "calca", "calcb")) for n in range(1, count + 1)]
            for n in range(1, count + 1):
                line, text_a, text_b, calc_a, calc_b = lines[n - 1] if n <= len(lines) else ("",) * 5
                line = config["line_types"].get(line, line)
                formats = config["format_lines"].get(line, [])
                if text_a:
                    text_a = strings.resolve(text_a, "texta" in formats)
                if text_b:
                    text_b = strings.resolve(text_b, "textb" in formats)
                calc_a, calc_b = (inline_missile_calcs(c, native["missiles"]) for c in (calc_a, calc_b))
                for part, value in zip(("line", "texta", "textb", "calca", "calcb"),
                                       (line, text_a, text_b, calc_a, calc_b)):
                    put(f"{name}{part}{n}", value)
        for column in table.header:
            if re.fullmatch(r"p\ddm(min|max)|desc(calc[ab]\d)|ddam calc\d", column, re.I) and column not in changes:
                value = table.get(row, column)
                put(column, inline_missile_calcs(value, native["missiles"]))
        if changes:
            out[key] = changes
    return out


def derive(native, classic, strings, plan):
    """The plan entries that hold Median values. Fills strings.new."""
    overrides, native_overrides = {}, {"skilldesc": derive_skilldesc(plan, native, strings)}

    missiles = {}
    for key, row in new_rows(plan, native, "missiles"):
        radius = native["missiles"].get(row, "Radius")
        if "sksrc(" in radius:
            missiles[key] = {"Radius": radius.replace("sksrc(", "skill(")}
    native_overrides["missiles"] = missiles

    pet_strings = {}
    for table, column in (("charstats", r"Str.*"), ("monstats", "NameStr"), ("pettype", "name")):
        for key, row in new_rows(plan, native, table):
            for name in native[table].header:
                value = native[table].get(row, name)
                if value and re.fullmatch(column, name):
                    # Classic DescFunc 13 prepends "+<val> " before StrAllSkills without printf formatting.
                    resolved = strings.resolve(value, False,
                                               strip_leading_format=(table == "charstats" and name == "StrAllSkills"))
                    if resolved != value:
                        pet_strings.setdefault(table, {}).setdefault(key, {})[name] = resolved
    native_overrides.update(pet_strings)

    # Classic's animation frame counts and percentages have no Median column: M1's Warlock took the Amazon's.
    amazon = row_named(classic["charstats"], "Amazon")
    columns = ("PercentStr", "PercentDex", "PercentInt", "PercentVit", "#walk", "#run", "#swing", "#spell",
               "#gethit", "#bow")
    overrides["charstats"] = {key: {c: cell(classic["charstats"], amazon, c) for c in columns}
                              for key, _ in new_rows(plan, native, "charstats")}

    explicit_ov = plan.get("overrides", {}).get("overlay", {})
    overrides["overlay"] = {key: {"Frames": cell(native["overlay"], row, "*Frames")}
                            for key, row in new_rows(plan, native, "overlay")
                            if native["overlay"].get(row, "*Frames") and "Frames" not in explicit_ov.get(key, {})}

    appended_states = [row_at(native["states"], idx)[0] for idx in (*range(185, 232), *range(302, 314))]
    overlay_names = {r[0] for r in classic["overlay"].records()} | set(plan["rows"].get("overlay", []))
    state_overrides = {}
    for key in appended_states:
        row = row_named(native["states"], key)
        changes = {}
        ov1 = native["states"].get(row, "overlay1")
        if ov1 and ov1 not in overlay_names:
            changes["overlay1"] = ""
        shift = native["states"].get(row, "colorshift")
        if shift and int(shift) > CLASSIC_MAX_COLORSHIFT:
            changes["colorshift"] = ""
            changes["colorpri"] = ""
        if changes:
            state_overrides[key] = changes
    if state_overrides:
        native_overrides["states"] = state_overrides

    skills = {}
    for key, row in new_rows(plan, native, "skills"):
        state = native["skills"].get(row, "aurastate")
        if state:
            weapon = native["states"].get(row_named(native["states"], state), "vfxweaponstate")
            if weapon:
                skills[key] = {"vfxweaponstate": weapon}
    overrides["skills"] = skills

    appended_itemtypes = [k for k in ("Warlock Item", "Grimoire", "Grimoire (Sacred)")
                          if k.lower() in native["itemtypes"].by_key() and k.lower() not in classic["itemtypes"].keys()]

    tail_rows, tail_overrides = {}, {}
    tail_string_col = {"armor": "namestr", "uniqueitems": "index", "magicprefix": "Name", "magicsuffix": "Name", "runes": "Name"}
    for tname in M6_TAIL_TABLES:
        n_recs = native[tname].records()
        c_count = len(classic[tname].records())
        if len(n_recs) <= c_count:
            continue
        tail_rows[tname] = c_count
        t_over = {}
        scol = tail_string_col.get(tname)
        has_eol = classic[tname].column("eol") is not None
        for idx in range(c_count, len(n_recs)):
            row = n_recs[idx]
            changes = {}
            if scol:
                val = native[tname].get(row, scol)
                if val:
                    resolved = strings.resolve(val, False)
                    if resolved != val:
                        changes[scol] = resolved
                    if tname == "runes":
                        changes["Rune Name"] = resolved
            if tname == "uniqueitems":
                changes["enabled"] = "0" if native[tname].get(row, "disabled") == "1" else "1"
            if has_eol:
                changes["eol"] = "0"
            if changes:
                t_over[str(idx)] = changes
        if t_over:
            tail_overrides[tname] = t_over

    out_plan = {"rows": {"states": appended_states}, "native_overrides": native_overrides, "overrides": overrides}
    if appended_itemtypes:
        out_plan["rows"]["itemtypes"] = appended_itemtypes
    if tail_rows:
        out_plan["tail_rows"] = tail_rows
    if tail_overrides:
        out_plan["tail_overrides"] = tail_overrides
    return out_plan


# Formulas, for the values the checks need.

def evaluate(formula, value):
    """A skill formula with C integer division; value(name, args) supplies codes, stat() and skill()."""
    tokens = re.findall(r"\s*('[^']*'|\d+|[A-Za-z_]\w*|<=|>=|==|!=|\S)", formula.strip().strip('"'))
    at = 0

    def peek():
        return tokens[at] if at < len(tokens) else ""

    def take(expected=None):
        nonlocal at
        token = peek()
        require(token != "" and expected in (None, token), f"formula {formula!r}: bad token {token!r}")
        at += 1
        return token

    def divide(a, b):
        require(b != 0, f"formula {formula!r}: division by zero")
        return abs(a) // abs(b) * (1 if (a < 0) == (b < 0) else -1)

    def ternary():
        condition = compare()
        if peek() != "?":
            return condition
        take()
        yes = ternary()
        take(":")
        no = ternary()
        return yes if condition else no

    def compare():
        ops = {"<": int.__lt__, ">": int.__gt__, "<=": int.__le__, ">=": int.__ge__, "==": int.__eq__,
               "!=": int.__ne__}
        left = add()
        while peek() in ops:
            left = int(ops[take()](left, add()))
        return left

    def add():
        left = multiply()
        while peek() in ("+", "-"):
            left = left + multiply() if take() == "+" else left - multiply()
        return left

    def multiply():
        left = primary()
        while peek() in ("*", "/"):
            left = left * primary() if take() == "*" else divide(left, primary())
        return left

    def primary():
        token = take()
        if token == "-":
            return -primary()
        if token == "(":
            inner = ternary()
            take(")")
            return inner
        if token.isdigit():
            return int(token)
        if peek() != "(":
            return value(token, ())
        take("(")
        if token in ("min", "max"):
            first = ternary()
            take(",")
            second = ternary()
            take(")")
            return (min if token == "min" else max)(first, second)
        name = take()[1:-1]
        take(".")
        code = take()
        take(")")
        return value(token, (name, code))

    result = ternary()
    require(at == len(tokens), f"formula {formula!r}: text after the end")
    return result


# Checks. Each takes a Context.

class Context:
    def __init__(self, expected, native, classic, out, plan, strings):
        self.expected, self.native, self.classic = expected, native, classic
        self.out, self.plan, self.strings = out, plan, strings

    def source_skill(self, number):
        table = self.native["skills"]
        row = row_at(table, int(number))
        require(cell(table, row, "*Id") == str(number), f"skills: row {number} has Id {table.get(row, '*Id')!r}")
        return table, row

    def emitted_skill(self, number):
        """The emitted row of native skill `number`."""
        _, source = self.source_skill(number)
        name = self.plan["names"].get("skills", {}).get(source[0], source[0])
        return self.out["skills"], row_named(self.out["skills"], name)


def all_skills(expected):
    return range(expected["skills"]["first"], expected["skills"]["last"] + 1)


def check_skill_ids(ctx):
    expected = ctx.expected["skills"]
    table = ctx.native["skills"]
    owned = [int(table.get(r, "*Id")) for r in table.records() if table.get(r, "charclass") == expected["class"]]
    require(owned == list(all_skills(ctx.expected)), f"skills: the Warlock's ids are {owned}")
    for number in expected["helpers"]:
        _, row = ctx.source_skill(number)
        require(not table.get(row, "charclass"), f"skills[{row[0]}]: a helper with a class")


def check_casts(ctx):
    for number, expected in ctx.expected["casts"].items():
        table, row = ctx.source_skill(number)
        for column, value in expected.items():
            require(cell(table, row, column) == value, f"skills[{row[0]}].{column}: not {value}")


def check_skpoints(ctx):
    for number in all_skills(ctx.expected):
        table, row = ctx.source_skill(number)
        formula, level = cell(table, row, "skpoints"), int(cell(table, row, "reqlevel"))
        tier = 0 if level == 1 else level
        for ulvl, blvl, more, new in ((tier, 2, 0, 3), (tier + 5, 2, 0, 3), (tier + 6, 2, 0, 3),
                                      (tier - 1, 1, 0, 3), (tier + 6, 3, 0, 3), (tier, 2, 1, 3),
                                      (tier + 6, 3, 1, 3), (tier + 12, 3, 0, 3)):
            stats = {"skill_more": more, "newskills": new}
            got = evaluate(formula, lambda name, args: stats[args[0]] if name == "stat"
                           else {"ulvl": ulvl, "blvl": blvl}[name])
            want = new + 1 if ulvl - tier < (blvl - 1 - more) * 6 else 1
            require(got == want, f"skills[{row[0]}].skpoints: {got}, not {want}, at ulvl {ulvl}, blvl {blvl}")


def check_hitshift(ctx):
    expected = ctx.expected["hitshift"]
    special = {n: int(shift) for shift, numbers in expected.items() if shift != "others" for n in numbers}
    for number in [*all_skills(ctx.expected), *ctx.expected["skills"]["helpers"]]:
        table, row = ctx.source_skill(number)
        value = cell(table, row, "HitShift")
        if number in special or value:
            want = special.get(number, expected["others"])
            require(value == str(want), f"skills[{row[0]}].HitShift: {value!r}, not {want}")


def check_synergy(ctx):
    expected = ctx.expected["synergy"]
    percent, helper, code = expected["percent_per_level"], expected["helper"], expected["helper_code"]
    for number in expected["skills"]:
        table, row = ctx.source_skill(number)
        columns = ["EDmgSymPerCalc"] + (["DmgSymPerCalc"] if number in expected["also_physical"] else [])
        for column in columns:
            formula = cell(table, row, column)
            where = f"skills[{row[0]}].{column}"

            def at(clvl, energy, bonus):
                def value(name, args):
                    if name == "stat" and args == ("energy", "accr"):
                        return energy
                    if name == "skill" and args == (helper, code):
                        return bonus
                    require(name == "ulvl", f"{where}: unexpected input {name} {args}")
                    return clvl
                return evaluate(formula, value)

            for energy in expected["energies"]:
                for bonus in (0, 40):
                    base = at(0, energy, bonus) + 100
                    for clvl in (1, 30, 120):
                        got = at(clvl, energy, bonus)
                        require(got == (100 + percent * clvl) * base // 100 - 100,
                                f"{where}: not (100+{percent}*clvl)% at clvl {clvl}, energy {energy}")
                require(at(1, energy, 40) > at(1, energy, 0), f"{where}: ignores {helper}")
            low, middle, high = (at(1, energy, 0) for energy in expected["energies"])
            require(low < middle < high, f"{where}: does not grow with energy")
    mine = row_named(ctx.native["skills"], helper)
    theirs = row_named(ctx.classic["skills"], helper)
    require(ctx.native["skills"].get(mine, "passivecalc2") == ctx.classic["skills"].get(theirs, "passivecalc2"),
            f"skills[{helper}].passivecalc2: classic's differs from Median's")


def check_weapon_count(ctx):
    table = ctx.native["skills"]
    for number in [*all_skills(ctx.expected), *ctx.expected["skills"]["helpers"]]:
        _, row = ctx.source_skill(number)
        value = cell(table, row, "passivereqweaponcount")
        require(value in ("", "1"), f"skills[{row[0]}].passivereqweaponcount: {value!r}; only 1 can be left out")


def check_client_functions(ctx):
    table = ctx.native["skills"]
    taken = [r[0] for r in table.records() if table.get(r, "cltdofunc") in ctx.expected["client_do"].values()]
    require(not taken, f"skills: Median uses the emitter's cltdofunc in {taken}")
    for number in ctx.expected["client_do"]:
        _, row = ctx.source_skill(number)
        require(not table.get(row, "cltdofunc"), f"skills[{row[0]}].cltdofunc: Median now has one")


def check_summons(ctx):
    table = ctx.native["monstats"]
    for number, expected in ctx.expected["summons"].items():
        row = row_at(table, int(number))
        require(row[0] == expected["id"] and cell(table, row, "Code") == expected["code"],
                f"monstats[{number}]: not {expected['id']} ({expected['code']})")
        require(cell(table, row, "AI") == ctx.expected["summon_ai"], f"monstats[{row[0]}].AI: not GenericPet")
        for column in ("noRatio", *(f"{c}{d}" for c in ("MinHP", "MaxHP") for d in ("", "(N)", "(H)"))):
            require(cell(table, row, column) == "1", f"monstats[{row[0]}].{column}: not 1")


def check_pettypes(ctx):
    for number, name in ctx.expected["pettypes"].items():
        require(row_at(ctx.native["pettype"], int(number))[0] == name, f"pettype[{number}]: not {name}")
    for number, name in ctx.expected["summon_pettypes"].items():
        table, row = ctx.source_skill(number)
        require(cell(table, row, "pettype") == name, f"skills[{row[0]}].pettype: not {name}")


def check_hexes(ctx):
    states = ctx.native["states"]
    for number, expected in ctx.expected["hexes"].items():
        table, row = ctx.source_skill(number)
        state = expected["state"]
        require(cell(table, row, "aurastate") == state, f"skills[{row[0]}].aurastate: not {state}")
        require(cell(table, row, "auratargetstate") == state + "debuff",
                f"skills[{row[0]}].auratargetstate: not {state}debuff")
        for name in (state, state + "debuff"):
            require(cell(states, row_named(states, name), "vfxweaponstate") == expected["vfx"],
                    f"states[{name}].vfxweaponstate: not {expected['vfx']}")


def check_negative_values(ctx):
    for number, columns in ctx.expected["negative_formulas"].items():
        table, row = ctx.source_skill(number)
        for column in columns:
            got = evaluate(cell(table, row, column), lambda name, args: 10)
            require(got < 0, f"skills[{row[0]}].{column}: {got}; strings.json expects a negative value")


def check_native_ids(ctx):
    states = ctx.native["states"].records()
    require(len(states) == ctx.expected["native_states"], f"states: Median has {len(states)}")
    for number, name in ctx.expected["native_stats"].items():
        require(row_at(ctx.native["itemstatcost"], int(number))[0] == name, f"itemstatcost[{number}]: not {name}")


def check_classic_counts(ctx):
    for name, count in ctx.expected["classic_counts"].items():
        got = len(ctx.classic[name].records())
        require(got == count, f"classic {name}: {got} rows, not {count}")


def check_stat_widths(ctx):
    native, classic, out = ctx.native["itemstatcost"], ctx.classic["itemstatcost"], ctx.out["itemstatcost"]
    mine = native.by_key()
    for side_name, table in (("classic", classic), ("emitted", out)):
        for key, row in table.by_key().items():
            if key in mine:
                for column in ("Send Bits", "Send Param Bits"):
                    old, new = int(cell(table, row, column) or 0), int(cell(native, mine[key], column) or 0)
                    require(old <= new, f"{side_name} itemstatcost[{key}].{column}: sends {old} bits, Median {new}")
    mod_skill = row_named(out, "modifierlist_skill")
    send_bits = int(cell(out, mod_skill, "Send Bits") or 0)
    skill_count = len(ctx.out["skills"].records())
    require((1 << send_bits) > skill_count,
            f"emitted itemstatcost[modifierlist_skill].Send Bits: {send_bits} cannot hold {skill_count} skills")


def check_missile_cels(ctx):
    for number, cel in ctx.expected["missile_cels"].items():
        table = ctx.native["missiles"]
        require(cell(table, row_at(table, int(number)), "CelFile") == cel, f"missiles[{number}].CelFile: not {cel}")


def check_overlay_files(ctx):
    for number, name in ctx.expected["overlay_files"].items():
        for side in (ctx.native, ctx.classic):
            table = side["overlay"]
            require(cell(table, row_at(table, int(number)), "Filename") == name,
                    f"overlay[{number}].Filename: not {name}")


def check_class_row(ctx):
    table = ctx.native["charstats"]
    row = row_named(table, ctx.expected["playerclass"]["name"])
    for column, value in {**ctx.expected["charstats"], **ctx.expected["charstats_native_only"]}.items():
        require(cell(table, row, column) == value, f"charstats[{row[0]}].{column}: not {value}")
    ignored = ctx.plan["ignored"].get("charstats", {})
    for column in ctx.expected["charstats_ignored"]:
        require(ignored.get(column), f"ignored.json: charstats.{column} is not listed with a reason")


def check_experience(ctx):
    table = ctx.native["experience"]
    name = ctx.expected["playerclass"]["name"]
    for row in table.records():
        require(cell(table, row, name) == cell(table, row, "Amazon"),
                f"experience[{row[0]}]: the {name}'s differs from the Amazon's")
    for side, column in ((ctx.native, name), (ctx.classic, "Amazon")):
        row = row_named(side["experience"], "MaxLvl")
        require(cell(side["experience"], row, column) == ctx.expected["max_level"], f"experience: {column} MaxLvl")


def check_playerclass(ctx):
    expected = ctx.expected["playerclass"]
    for side in (ctx.native, ctx.out):
        row = row_at(side["playerclass"], expected["index"])
        require(row[0] == expected["name"] and cell(side["playerclass"], row, "Code") == expected["code"],
                f"playerclass[{expected['index']}]: not {expected['code']}")


def check_emitted_counts(ctx):
    for name, count in ctx.expected["emitted_counts"].items():
        got = len(ctx.out[name].records())
        require(got == count, f"emitted {name}: {got} rows, not {count}")


def check_emitted_ids(ctx):
    for table, expected in (("states", "emitted_state_ids"), ("itemstatcost", "emitted_stat_ids")):
        for native, classic in ctx.expected[expected].items():
            want = row_at(ctx.native[table], int(native))[0]
            got = row_at(ctx.out[table], classic)[0]
            require(got == want, f"emitted {table}[{classic}]: {got!r}, not {want!r}")


def check_emitted_skills(ctx):
    names = ctx.plan["names"].get("skills", {})

    def renamed(formula):
        return emitter.QUOTED.sub(lambda m: f"{m[1]}{m[2]}'{names.get(m[3], m[3])}'", formula)

    for number in [*all_skills(ctx.expected), *ctx.expected["skills"]["helpers"]]:
        source, mine = ctx.source_skill(number)
        table, row = ctx.emitted_skill(number)
        require(cell(table, row, "Id") == str(table.records().index(row)), f"emitted skills[{row[0]}]: wrong Id")
        for column in ("skpoints", "HitShift", "EDmgSymPerCalc", "DmgSymPerCalc", "anim", "seqnum"):
            require(cell(table, row, column) == renamed(source.get(mine, column)),
                    f"emitted skills[{row[0]}].{column}: not Median's")
    for number, function in ctx.expected["client_do"].items():
        table, row = ctx.emitted_skill(number)
        require(cell(table, row, "cltdofunc") == function, f"emitted skills[{row[0]}].cltdofunc: not {function}")


def check_emitted_class_row(ctx):
    table = ctx.out["charstats"]
    row = row_named(table, ctx.expected["playerclass"]["name"])
    for column, value in ctx.expected["charstats"].items():
        require(cell(table, row, column) == value, f"emitted charstats[{row[0]}].{column}: not {value}")
    for i, column in enumerate(table.header):
        if re.fullmatch(r"item\d+(loc|count)?", column):
            require(not row[i], f"emitted charstats[{row[0]}].{column}: start items stay empty")


def check_emitted_summons(ctx):
    table = ctx.out["monstats"]
    for expected in ctx.expected["summons"].values():
        row = row_named(table, expected["id"])
        for column in ("noRatio", *(f"{c}{d}" for c in ("minHP", "maxHP") for d in ("", "(N)", "(H)"))):
            require(cell(table, row, column) == "1", f"emitted monstats[{row[0]}].{column}: not 1")


def check_emitted_tooltips(ctx):
    """Every Median tooltip line reaches a classic slot, with no formula that classic answers with 0."""
    native, out = ctx.native["skilldesc"], ctx.out["skilldesc"]
    names = ctx.plan["names"].get("skilldesc", {})
    for key in ctx.plan["rows"]["skilldesc"]:
        source = row_named(native, key)
        row = row_named(out, names.get(key, key))
        want = sum(len(desc_lines(native, source, name, count)) for name, count in DESC_SECTIONS)
        got = sum(len(desc_lines(out, row, name, count)) for name, count in CLASSIC_SLOTS.items())
        require(got == want, f"emitted skilldesc[{row[0]}]: {got} tooltip lines, Median has {want}")
        require(not any(".rad)" in v for v in row), f"emitted skilldesc[{row[0]}]: miss(.rad) has no classic value")


def used_string_keys(ctx):
    for table, pattern in (("skilldesc", r"str (name|short|long|alt)|(desc|dsc2|dsc3)text[ab]\d"),
                           ("charstats", r"Str.*"), ("monstats", "NameStr"), ("pettype", "name"),
                           ("itemstatcost", r"descstr(pos|neg|2)")):
        names = ctx.plan["names"].get(table, {})
        out = ctx.out[table]
        for key in ctx.plan["rows"][table]:
            row = row_named(out, names.get(key, key))
            for i, column in enumerate(out.header):
                if re.fullmatch(pattern, column) and i < len(row) and row[i]:
                    yield f"{table}[{row[0]}].{column}", row[i]


    for table, col in (("armor", "namestr"), ("uniqueitems", "index"), ("magicprefix", "Name"), ("magicsuffix", "Name"), ("runes", "Name")):
        start = ctx.plan.get("tail_rows", {}).get(table)
        if start is None:
            continue
        out = ctx.out[table]
        for idx, row in enumerate(out.records()[start:], start=start):
            val = out.get(row, col)
            if val:
                yield f"{table}[{idx}].{col}", val


def check_strings(ctx):
    strings, config = ctx.strings, ctx.strings.config
    used = list(used_string_keys(ctx))
    for folder, classic in strings.classic.items():
        new = strings.new[folder]
        for where, key in used:
            require(key in classic or key in new, f"{where}: no {folder} string {key!r}")
            text = new.get(key, classic.get(key, ""))
            require(bool(text.strip()), f"{where}: empty {folder} string {key!r}")
            require("[PH]" not in text, f"{where}: placeholder {folder} string {key!r}: {text!r}")
        require(not set(new) & set(classic), f"strings: {folder} adds keys classic has")
        for key in config["negative_values"]:
            text = new.get(key)
            require(text is None or ("%d" in text and "+%d" not in text), f"strings: {folder} {key} keeps a plus sign")
        for row in ctx.out["charstats"].records():
            all_skills = ctx.out["charstats"].get(row, "StrAllSkills")
            if all_skills:
                text = new.get(all_skills, classic.get(all_skills, ""))
                require("%" not in text, f"strings: {folder} StrAllSkills {all_skills!r} keeps format specifier: {text!r}")
        last = config["patch_first_id"] + strings.patch_count[folder] + len(new) - 1
        require(last <= config["patch_last_id"], f"strings: {folder} patchstring.tbl would reach id {last}")


def check_state_colorshifts(ctx):
    table = ctx.out["states"]
    for row in table.records():
        shift = table.get(row, "colorshift")
        if shift:
            require(int(shift) <= CLASSIC_MAX_COLORSHIFT,
                    f"emitted states[{row[0]}].colorshift: {shift} exceeds classic max {CLASSIC_MAX_COLORSHIFT}")


def check_emitted_pettypes(ctx):
    classic_pt, out_pt = ctx.classic["pettype"], ctx.out["pettype"]
    valid_icons = {
        classic_pt.get(r, col).lower()
        for r in classic_pt.records()
        for col in ("baseicon", "micon1", "micon2", "micon3", "micon4")
        if classic_pt.get(r, col)
    }
    mon_records = ctx.out["monstats"].records()
    mon_idx = {r[0].lower(): str(i) for i, r in enumerate(mon_records)}
    for key in ctx.plan["rows"]["pettype"]:
        row = row_named(out_pt, key)
        for col in ("baseicon", "micon1", "micon2", "micon3", "micon4"):
            icon = out_pt.get(row, col)
            if icon:
                require(icon.lower() in valid_icons, f"emitted pettype[{key}].{col}: {icon!r} not in classic icons")
    demon = row_named(out_pt, "demon")
    for n, mon_key in ((1, "warbighead"), (2, "warputriddefiler"), (3, "wargoatman")):
        want = mon_idx[mon_key]
        got = cell(out_pt, demon, f"mclass{n}")
        require(got == want, f"emitted pettype[demon].mclass{n}: {got!r}, not classic {mon_key} ({want})")


CHECKS = {f.__name__[len("check_"):]: f for f in (
    check_skill_ids, check_casts, check_skpoints, check_hitshift, check_synergy, check_weapon_count,
    check_client_functions, check_summons, check_pettypes, check_hexes, check_negative_values, check_native_ids,
    check_classic_counts, check_stat_widths, check_missile_cels, check_overlay_files, check_class_row,
    check_experience, check_playerclass, check_emitted_counts, check_emitted_ids, check_emitted_skills,
    check_emitted_class_row, check_emitted_summons, check_emitted_tooltips, check_strings,
    check_state_colorshifts, check_emitted_pettypes)}


def read(folder, names):
    raw = emitter.read_tables(folder)
    missing = [n for n in names if n not in raw]
    require(not missing, f"{folder}: no {missing}")
    return {n: emitter.Table(n, raw[n][1]) for n in names}


def build(native_dir, classic_dir, d2r_dir):
    """Reads the sources, derives the plan and emits the tables in memory."""
    native = read(native_dir, NATIVE_TABLES)
    classic = read(classic_dir, CLASSIC_TABLES)
    strings = Strings.load(load_json("strings.json"), native_dir, classic_dir, d2r_dir)
    fixed = static_plan()
    derived = derive(native, classic, strings, fixed)
    plan = emitter.merge_plans(*(load_json(name) for name in PLAN_FILES), derived)
    out = emitter.translate(native_dir, classic_dir, plan).tables
    context = Context(load_json("authority.json"), native, classic, {n: out[n] for n in EMITTED_TABLES}, plan, strings)
    return context, derived


def run_checks(context):
    """{check name: message} of the checks that fail."""
    failures = {}
    for name, check in CHECKS.items():
        try:
            check(context)
        except AuthorityError as error:
            failures[name] = str(error)
    return failures


def main(argv):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("command", choices=("check", "plan"))
    parser.add_argument("native")
    parser.add_argument("classic")
    parser.add_argument("out", nargs="?")
    parser.add_argument("--d2r-strings", required=True, help="D2R's data/local/lng/strings")
    args = parser.parse_args(argv)
    if (args.command == "plan") != bool(args.out):
        parser.error("plan takes OUT_DIR, check does not")
    try:
        context, derived = build(args.native, args.classic, args.d2r_strings)
    except (AuthorityError, emitter.EmitError) as error:
        sys.exit(f"warlock_authority: {error}")
    failures = run_checks(context)
    for name, message in failures.items():
        print(f"FAIL {name}: {message}", file=sys.stderr)
    if failures:
        sys.exit(f"warlock_authority: {len(failures)} of {len(CHECKS)} checks failed")
    if args.command == "plan":
        out = pathlib.Path(args.out).resolve()
        for source in (args.native, args.classic):
            source = pathlib.Path(source).resolve()
            require(out != source and source not in out.parents, f"the output folder {out} is inside {source}")
        out.mkdir(parents=True, exist_ok=True)
        for name, data in (("derived.json", derived), ("strings.new.json", context.strings.new)):
            (out / name).write_text(json.dumps(data, indent=1, ensure_ascii=False) + "\n", encoding="utf-8")
    counts = {folder: len(new) for folder, new in context.strings.new.items()}
    print(f"warlock_authority: {len(CHECKS)} checks passed; new strings {counts}")


if __name__ == "__main__":
    main(sys.argv[1:])
