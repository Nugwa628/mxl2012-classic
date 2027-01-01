#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Appends Median XL 2012 Warlock rows to the classic v005 tables (SPEC 2.9, steps 1-3).

usage: warlock_tables.py NATIVE_TABLES CLASSIC_TABLES OUT PLAN.json [PLAN.json ...]

Writes OUT/data/global/excel/*.txt and OUT/MANIFEST.json. A plan is a JSON object with any of:
  "rows":             {table: [native key, ...]}               appended in this order
  "names":            {table: {native key: emitted key}}       when classic already has the name
  "ignored":          {table: {native column: reason}}
  "renames":          {table: {classic column: native column}}
  "native_overrides": {table: {key: {native column: value}}}   applied before translation
  "overrides":        {table: {key: {classic or sidecar column: value}}}
  "classic_overrides":{table: {key: {classic column: value}}}  patches existing classic rows
  "aliases":          {kind: {name: replacement}}              kind: a referenced table, or "cels"
Several plans are merged; the same entry twice is an error.
"""
import ast
import hashlib
import json
import pathlib
import re
import sys
from dataclasses import dataclass, field

EXCEL = "data/global/excel"
MANIFEST = "MANIFEST.json"
SHORT = range(-0x8000, 0x8000)


class EmitError(Exception):
    pass


ID_COLUMN = {"skills": "Id", "missiles": "Id", "states": "id", "itemstatcost": "ID", "monstats": "hcIdx",
             "pettype": "idx"}

# classic column <- native column, where only the name differs.
RENAMES = {
    "skills": {"delay": "globaldelay"},
    "monstats": {f"TreasureClass{n}{d}": f"TreasureClass{kind}{d}"
                 for d in ("", "(N)", "(H)") for n, kind in enumerate(("", "Champ", "Unique", "Quest"), 1)},
    "itemtypes": {"MaxSock1": "MaxSockets1", "MaxSock25": "MaxSockets2", "MaxSock40": "MaxSockets3"},
    "armor": {
        "HraltiMin": "HratliMin", "HraltiMax": "HratliMax",
        "HraltiMagicMin": "HratliMagicMin", "HraltiMagicMax": "HratliMagicMax",
        "DrehyaMin": "AnyaMin", "DrehyaMax": "AnyaMax",
        "DrehyaMagicMin": "AnyaMagicMin", "DrehyaMagicMax": "AnyaMagicMax",
        "DrehyaMagicLvl": "AnyaMagicLvl",
    },
}

# table -> sidecar file and {sidecar column: native column, or None when only a plan supplies it}.
SIDECARS = {
    "skills": ("skillsx", {
        **{f"Param{n}": f"Param{n}" for n in range(9, 21)},
        **{f"calc{n}": f"calc{n}" for n in range(5, 11)},
        **{f"passive{kind}{n}": f"passive{kind}{n}" for n in range(6, 15) for kind in ("stat", "calc")},
        **{c: c for c in ("requiresweapon", "passivereqweaponcount", "requirespettype", "localdelay")},
        "vfxweaponstate": None,
    }),
    "missiles": ("missilesx", {"Range": None, "Radius": None, "under": None, "beam": None, "beamstep": None,
                               "burn": None, "floor": None, "variants": None, "tiles": None, "diedsound": "OnDiedSound"}),
    "overlay": ("overlayx", {"pair": None, "variants": None}),
}
# Sidecar columns that a plan fills with a name and WarlockTbls reads as a row number.
ROW_NUMBERS = {"missilesx": {"under": "missiles", "beam": "missiles", "burn": "missiles", "diedsound": "sounds"},
               "overlayx": {"pair": "overlay"}}

# Missile formula columns: native column -> (classic base, classic per-level).
FORMULA_PAIRS = {"Range": ("Range", "LevRange"), "Radius": ("Radius", "LevRadius")}

_SKILL_REFS = {
    "skilldesc": r"skilldesc",
    "missiles": r"(srv|clt)missile[a-d]?",
    "overlay": r"srvoverlay|sumoverlay|tgtoverlay|prgoverlay|castoverlay|cltoverlay[ab]|itemcastoverlay",
    "states": r"aurastate|auratargetstate|passivestate|state[1-3]",
    "itemstatcost": r"(aura|passive)stat\d+",
    "monstats": r"summon",
    "pettype": r"pettype",
    "skills": r"(sumskill|reqskill)\d",
    "sounds": r"stsound|stsoundclass|dosound( [ab])?|tgtsound|prgsound|itemcastsound",
    "playerclass": r"charclass",
}
REFERENCES = {
    "skills": _SKILL_REFS,
    "skillsx": {"itemstatcost": r"passivestat\d+"},
    "missiles": {
        "missiles": r"(clt)?(hit)?submissile\d|explosionmissile",
        "overlay": r"progoverlay",
        "sounds": r"travelsound|hitsound|progsound",
        "skills": r"skill",
    },
    **{table: {target: "|".join(c for c, t in columns.items() if t == target) for target in set(columns.values())}
       for table, columns in ROW_NUMBERS.items()},
    "states": {
        "overlay": r"overlay\d|castoverlay|removerlay|pgsvoverlay",
        "sounds": r"onsound|offsound",
        "itemstatcost": r"stat",
        "skills": r"skill",
        "missiles": r"missile",
    },
    "itemstatcost": {"itemstatcost": r"op (base|stat\d)"},
    "monstats": {"skills": r"skill\d", "missiles": r"miss(a[12]|s[1-4]|c|sq)", "monstats2": r"monstatsex",
                 "monstats": r"baseid|nextinclass"},
    "charstats": {"skills": r"skill \d+|startskill"},
}
# A reference names the first column of its table, except here.
REFERENCE_KEY = {"playerclass": "Code"}

# table -> (compiler, formula columns).
FORMULAS = {
    "skills": ("skill", r"[^*]*calc.*|skpoints|petmax|delay|perdelay"),
    "skillsx": ("skill", r"calc\d+|passivecalc\d+|localdelay"),
    "skilldesc": ("skill", r"[^*]*calc.*|p\ddm(min|max)"),
    "missiles": ("missile", r"[^*]*calc.*"),
    "missilesx": ("missile", r"range|radius"),
}
# Functions the engine's two expression compilers know (DataTbls.cpp, MissileTbls.cpp).
FUNCTIONS = {"skill": {"min", "max", "rand", "skill", "miss", "stat", "sklvl"},
             "missile": {"min", "max", "rand", "skill", "miss"}}
CALC_TABLE = {"skill": "skillcalc", "missile": "misscalc"}
NAME_TABLES = {"skill": "skills", "sklvl": "skills", "miss": "missiles", "stat": "itemstatcost"}
QUOTED = re.compile(r"\b(skill|sklvl|miss|stat)(\s*\(\s*)'([^']*)'", re.I)
TOKEN = re.compile(r"\s*(?:(?P<quoted>'[^']*')|(?P<number>\d+)|(?P<name>[A-Za-z_]\w*)|(?P<op><=|>=|==|!=|[-+*/?:(),.<>]))")


class Table:
    def __init__(self, name, data):
        self.name = name
        self.data = data
        text = data.decode("latin-1")
        self.eol = "\r\n" if "\r\n" in text else "\n"
        lines = text.split(self.eol)
        if lines[-1] == "":
            lines.pop()
        if not lines:
            raise EmitError(f"{name}: empty table")
        self.header = lines[0].split("\t")
        self.columns = {}
        for i, column in enumerate(self.header):
            self.columns.setdefault(column.lower(), i)
        self.rows = [line.split("\t") for line in lines[1:]]
        self.added = []
        self.modified = False

    def column(self, name):
        return self.columns.get(name.lower())

    def get(self, row, name):
        i = self.column(name)
        return row[i] if i is not None and i < len(row) else ""

    def records(self):
        """The rows the engine counts: the "Expansion" separator is not one."""
        return [r for r in self.rows + self.added if r[0].lower() != "expansion"]

    def keys(self, column=None):
        return {(self.get(r, column) if column else r[0]).lower() for r in self.records()}

    def by_key(self):
        out = {}
        for row in self.records():
            out.setdefault(row[0].lower(), row)
        return out

    def to_bytes(self):
        if not self.added and not self.modified:
            return self.data
        eol = self.eol.encode()
        if not self.modified:
            head = self.data if self.data.endswith(eol) else self.data + eol
            return head + b"".join("\t".join(r).encode("latin-1") + eol for r in self.added)
        lines = [self.header, *self.rows, *self.added]
        body = eol.join("\t".join(r).encode("latin-1") for r in lines)
        return body + eol if self.data.endswith(eol) or self.added else body


def read_tables(folder):
    out = {}
    for path in sorted(pathlib.Path(folder).iterdir(), key=lambda p: p.name):
        if path.suffix.lower() == ".txt":
            name = path.stem.lower()
            if name in out:
                raise EmitError(f"{name}: two files in {folder}")
            out[name] = (path, path.read_bytes())
    return out


PLAN_KEYS = ("rows", "extra_rows", "tail_rows", "tail_overrides", "names", "ignored", "renames", "native_overrides", "overrides", "classic_overrides", "aliases")


def merge_plans(*plans):
    def merge(into, new, where):
        for key, value in new.items():
            if key not in into:
                into[key] = value if not isinstance(value, dict) else merge({}, value, f"{where}.{key}")
            elif isinstance(value, dict) and isinstance(into[key], dict):
                merge(into[key], value, f"{where}.{key}")
            else:
                raise EmitError(f"plan: {where}.{key} is given twice")
        return into

    out = {}
    for plan in plans:
        unknown = set(plan) - set(PLAN_KEYS)
        if unknown:
            raise EmitError(f"plan: unknown entry {sorted(unknown)}")
        merge(out, plan, "plan")
    return {key: out.get(key, {}) for key in PLAN_KEYS}


def linear(formula):
    """(constant, per level) when the formula is linear in lvl, else None."""
    def walk(node):
        if isinstance(node, ast.Constant) and type(node.value) is int:
            return node.value, 0
        if isinstance(node, ast.Name) and node.id == "lvl":
            return 0, 1
        if isinstance(node, ast.UnaryOp) and isinstance(node.op, ast.USub):
            a = walk(node.operand)
            return a and (-a[0], -a[1])
        if isinstance(node, ast.BinOp):
            a, b = walk(node.left), walk(node.right)
            if a is None or b is None:
                return None
            if isinstance(node.op, ast.Add):
                return a[0] + b[0], a[1] + b[1]
            if isinstance(node.op, ast.Sub):
                return a[0] - b[0], a[1] - b[1]
            if isinstance(node.op, ast.Mult) and not (a[1] and b[1]):
                return a[0] * b[0], a[0] * b[1] + a[1] * b[0]
        return None

    try:
        return walk(ast.parse(formula.strip(), mode="eval").body)
    except SyntaxError:
        return None


def check_formula(formula, compiler, tables, where):
    """Fails on anything the classic compiler would drop without a word: functions, codes and names."""
    text = formula.strip()
    if len(text) > 1 and text[0] == text[-1] == '"':
        text = text[1:-1].strip()

    def fail(why):
        raise EmitError(f"{where}: {why} in formula {formula!r}")

    def codes(table):
        if table not in tables:
            fail(f"no {table}.txt to check")
        return tables[table].keys("code")

    tokens, at = [], 0
    while at < len(text):
        match = TOKEN.match(text, at)
        if not match:
            fail(f"bad text {text[at:]!r}")
        tokens.append((match.lastgroup, match.group(match.lastgroup)))
        at = match.end()
    depth, stack = 0, []
    for i, (kind, value) in enumerate(tokens):
        before = tokens[i - 1][1] if i else ""
        after = tokens[i + 1][1] if i + 1 < len(tokens) else ""
        if value == "(":
            depth += 1
            stack.append(before.lower() if i and tokens[i - 1][0] == "name" else "")
        elif value == ")":
            depth -= 1
            if depth < 0:
                fail("unbalanced parentheses")
            stack.pop()
        elif kind == "quoted":
            function = stack[-1] if stack else ""
            target = NAME_TABLES.get(function)
            if not target:
                fail("a name outside skill(), miss() or stat()")
            if target not in tables or value[1:-1].lower() not in tables[target].keys():
                fail(f"missing {target} {value}")
            if after != ".":
                fail(f"no code after {value}")
        elif kind == "name":
            name = value.lower()
            if after == "(":
                if name not in FUNCTIONS[compiler]:
                    fail(f"the {compiler} compiler has no function {value!r}")
            elif before == ".":
                function = stack[-1] if stack else ""
                if function == "stat":
                    known = {"base", "mod", "accr"}
                else:
                    known = codes("misscalc" if function == "miss" else "skillcalc")
                if name not in known:
                    fail(f"unknown code .{value}")
            elif name not in codes(CALC_TABLE[compiler]):
                fail(f"unknown code {value!r}")
    if depth:
        fail("unbalanced parentheses")


def rewrite_format(text):
    """%i and %+d/%+i in forms the classic formatter knows; it has only %d %u %s %%. "+%d" suits values >= 0."""
    def sub(match):
        spec = match.group(0)
        if spec in ("%d", "%u", "%s", "%%"):
            return spec
        if spec == "%i":
            return "%d"
        if spec in ("%+d", "%+i"):
            return "+%d"
        raise EmitError(f"format {spec!r} can't be rewritten in {text!r}")

    return re.sub(r"%(?:%|[-+ #0]*(?:\d+|\*)?(?:\.(?:\d+|\*))?[hlL]*[A-Za-z]?)", sub, text)


@dataclass
class Emission:
    tables: dict
    inputs: dict
    appended: dict = field(default_factory=dict)

    def files(self):
        return {f"{EXCEL}/{t.name}.txt": t.to_bytes() for t in self.tables.values()}


def _translate_row(name, native, classic, row, plan):
    """One native row as ({classic column index: value}, {sidecar column: value})."""
    sidecar = SIDECARS.get(name, (None, {}))[1]
    from_sidecar = {src.lower(): col for col, src in sidecar.items() if src}
    ignored = {c.lower(): reason for c, reason in plan["ignored"].get(name, {}).items()}
    renames = {**RENAMES.get(name, {}), **plan["renames"].get(name, {})}
    renamed = {src.lower(): classic.column(dst) for dst, src in renames.items() if classic.column(dst) is not None}
    pairs = {c.lower(): c for c in FORMULA_PAIRS} if name == "missiles" else {}

    out, extra = {}, {}
    for i, column in enumerate(native.header):
        low = column.lower()
        value = row[i] if i < len(row) else ""
        if low in ignored:
            continue
        if low in pairs:
            _place_formula(pairs[low], value, classic, out, extra)
        elif low in from_sidecar:
            extra[from_sidecar[low]] = value
        elif low in renamed:
            out[renamed[low]] = value
        elif classic.column(column) is not None:
            out[classic.column(column)] = value
        elif not column.startswith("*"):
            raise EmitError(f"{name}: unknown column {column!r}")
    return out, extra


def _place_formula(column, value, classic, out, extra):
    base, step = (classic.column(c) for c in FORMULA_PAIRS[column])
    if not value.strip():
        return
    parts = linear(value)
    if parts and base is not None and step is not None and parts[0] in SHORT and parts[1] in SHORT:
        out[base] = str(parts[0])
        out[step] = str(parts[1]) if parts[1] else ""
    else:
        extra[column] = value


def _check_plan(plan, natives, classics):
    emitted = set(plan["rows"]) | set(plan["tail_rows"])
    for key in ("rows", "tail_rows", "tail_overrides", "names", "ignored", "renames", "native_overrides", "overrides"):
        for name in plan[key]:
            if key == "ignored" and name not in emitted:
                continue
            if name not in natives or name not in classics:
                raise EmitError(f"plan {key}: no table {name!r} on both sides")
            if key not in ("rows", "tail_rows") and name not in emitted:
                raise EmitError(f"plan {key}: {name} has no appended rows")
    for name in plan["classic_overrides"]:
        if name not in classics:
            raise EmitError(f"plan classic_overrides: no classic table {name!r}")
    for name in plan["extra_rows"]:
        if name not in classics:
            raise EmitError(f"plan extra_rows: no classic table {name!r}")
    for name in emitted:
        native, classic = natives[name], classics[name]
        for column, reason in plan["ignored"].get(name, {}).items():
            if native.column(column) is None:
                raise EmitError(f"plan ignored: {name} has no native column {column!r}")
            if not reason:
                raise EmitError(f"plan ignored: {name}.{column} has no reason")
        for dst, src in plan["renames"].get(name, {}).items():
            if classic.column(dst) is None or native.column(src) is None:
                raise EmitError(f"plan renames: {name} {dst!r} <- {src!r} names a missing column")


def _reference_names(plan):
    """{kind: {old name: emitted name}} from the plan's renamed rows and aliases."""
    out = {}
    for source in (plan["names"], plan["aliases"]):
        for kind, pairs in source.items():
            for old, new in pairs.items():
                if out.setdefault(kind, {}).setdefault(old.lower(), new) != new:
                    raise EmitError(f"plan: {kind} {old!r} is renamed two ways")
    return out


def _rename_references(table, rows, names):
    refs = REFERENCES.get(table.name, {})
    formulas = FORMULAS.get(table.name)
    for i, column in enumerate(table.header):
        kinds = [kind for kind, pattern in refs.items() if re.fullmatch(pattern, column, re.I)]
        if ((table.name, column.lower()) in (("missiles", "celfile"), ("overlay", "filename"))
                or (table.name == "pettype" and re.fullmatch(r"baseicon|micon[1-4]", column, re.I))):
            kinds.append("cels")
        for kind in kinds:
            for row in rows:
                row[i] = names.get(kind, {}).get(row[i].lower(), row[i])
        if formulas and re.fullmatch(formulas[1], column, re.I):
            for row in rows:
                row[i] = QUOTED.sub(
                    lambda m: "{}{}'{}'".format(
                        m[1], m[2], names.get(NAME_TABLES[m[1].lower()], {}).get(m[3].lower(), m[3])), row[i])


def _check_rows(table, rows, tables):
    refs = REFERENCES.get(table.name, {})
    compiler, formula_columns = FORMULAS.get(table.name, (None, None))
    keys = {}
    for i, column in enumerate(table.header):
        targets = [t for t, pattern in refs.items() if re.fullmatch(pattern, column, re.I)]
        is_formula = compiler and re.fullmatch(formula_columns, column, re.I)
        for row in rows:
            value = row[i]
            where = f"{table.name}[{row[0]}].{column}"
            if not value:
                continue
            for target in targets:
                if target not in keys:
                    if target not in tables:
                        raise EmitError(f"{where}: no {target}.txt to find {value!r} in")
                    keys[target] = tables[target].keys(REFERENCE_KEY.get(target))
                if value.lower() not in keys[target]:
                    raise EmitError(f"{where}: missing {target} {value!r}")
            if is_formula:
                check_formula(value, compiler, tables, where)
            if table.name == "missilesx" and column.lower() == "tiles":
                m = re.fullmatch(r"(\d+)(?:[xX](\d+))?", value.strip())
                total = (int(m[1]) * int(m[2]) if m[2] is not None else int(m[1])) if m else -1
                if not m or total < 0 or total > 16 or (m[2] is not None and (int(m[1]) <= 0 or int(m[2]) <= 0)):
                    raise EmitError(f"{where}: bad tiles value {value!r}")


def _resolve_row_numbers(table, rows, tables):
    for column, target in ROW_NUMBERS.get(table.name, {}).items():
        i = table.column(column)
        numbers = {}
        for number, row in enumerate(tables[target].records() if target in tables else []):
            numbers.setdefault(row[0].lower(), str(number))
        for row in rows:
            if row[i]:
                row[i] = numbers[row[i].lower()]


def _remap_pettype_mclass(table, rows, natives, tables, plan):
    if table.name != "pettype" or "monstats" not in natives or "monstats" not in tables:
        return
    native_mons = natives["monstats"].records()
    mon_names = {k.lower(): v for k, v in plan["names"].get("monstats", {}).items()}
    emitted_idx = {}
    for number, row in enumerate(tables["monstats"].records()):
        emitted_idx.setdefault(row[0].lower(), str(number))
    for n in range(1, 5):
        i = table.column(f"mclass{n}")
        if i is None:
            continue
        for row in rows:
            val = row[i]
            if not val:
                continue
            idx = int(val)
            if idx < 0 or idx >= len(native_mons):
                raise EmitError(f"pettype[{row[0]}].mclass{n}: native monstats index {val!r} out of range")
            key = native_mons[idx][0].lower()
            emitted_key = mon_names.get(key, key).lower()
            if emitted_key not in emitted_idx:
                raise EmitError(f"pettype[{row[0]}].mclass{n}: missing classic monstats {emitted_key!r}")
            row[i] = emitted_idx[emitted_key]


def translate(native_dir, classic_dir, plan):
    """Steps 1-3 in memory. Writes nothing."""
    plan = merge_plans(plan)
    natives_raw, classics_raw = read_tables(native_dir), read_tables(classic_dir)
    inputs = {f"{side}/{path.name}": _sha(data)
              for side, raw in (("native", natives_raw), ("classic", classics_raw)) for path, data in raw.values()}
    needed = (set(plan["rows"]) | set(plan["tail_rows"]) | set(plan["extra_rows"]) | set(plan["classic_overrides"])
              | {"skills", "missiles", "overlay", "itemstatcost", "skillcalc", "misscalc", "states",
                 "monstats", "monstats2", "pettype", "skilldesc", "sounds", "playerclass"})
    classics = {n: Table(n, data) for n, (_, data) in classics_raw.items() if n in needed}
    natives = {n: Table(n, data) for n, (_, data) in natives_raw.items() if n in set(plan["rows"]) | set(plan["tail_rows"])}
    _check_plan(plan, natives, classics)

    for name, entries in plan["classic_overrides"].items():
        classic = classics[name]
        existing = classic.by_key()
        for key, cols in entries.items():
            if key.lower() not in existing:
                raise EmitError(f"plan classic_overrides: {name} has no classic row {key!r}")
            row = existing[key.lower()]
            for column, value in cols.items():
                ci = classic.column(column)
                if ci is None:
                    raise EmitError(f"plan classic_overrides: {name} has no column {column!r}")
                _reject_separators(name, key, [value])
                if ci >= len(row):
                    row.extend([""] * (ci + 1 - len(row)))
                row[ci] = value
                classic.modified = True

    sidecar_values, appended = {}, {}
    for name in sorted(plan["rows"]):
        native, classic = natives[name], classics[name]
        source, present = native.by_key(), classic.keys()
        native_over, over = plan["native_overrides"].get(name, {}), plan["overrides"].get(name, {})
        renamed = plan["names"].get(name, {})
        stray = (set(native_over) | set(over) | set(renamed)) - set(plan["rows"][name])
        if stray:
            raise EmitError(f"plan: {name} rows {sorted(stray)} are not appended")
        sidecar = SIDECARS.get(name, (None, {}))[1]
        for key in plan["rows"][name]:
            if key.lower() not in source:
                raise EmitError(f"{name}: no native row {key!r}")
            emitted = renamed.get(key, key)
            if emitted.lower() in present:
                raise EmitError(f"{name}: row {emitted!r} is already in the classic table")
            present.add(emitted.lower())
            row = list(source[key.lower()])
            row += [""] * (len(native.header) - len(row))
            for column, value in native_over.get(key, {}).items():
                if native.column(column) is None:
                    raise EmitError(f"plan native_overrides: {name} has no column {column!r}")
                row[native.column(column)] = value
            values, extra = _translate_row(name, native, classic, row, plan)
            for column, value in over.get(key, {}).items():
                known = {c.lower(): c for c in sidecar}
                if column.lower() in known:
                    extra[known[column.lower()]] = value
                elif classic.column(column) is not None:
                    values[classic.column(column)] = value
                else:
                    raise EmitError(f"plan overrides: {name} has no column {column!r}")
            new = [values.get(i, "") for i in range(len(classic.header))]
            new[0] = emitted
            if name in ID_COLUMN and classic.column(ID_COLUMN[name]) is not None:
                new[classic.column(ID_COLUMN[name])] = str(len(classic.records()))
            _reject_separators(name, key, new + list(extra.values()))
            sidecar_values.setdefault(name, {})[len(classic.records())] = extra
            classic.added.append(new)
        appended[name] = classic.added

    for name in sorted(plan["tail_rows"]):
        native, classic = natives[name], classics[name]
        native_recs = native.records()
        start = int(plan["tail_rows"][name])
        if start < 0 or start > len(native_recs):
            raise EmitError(f"plan tail_rows: {name} start {start} out of range ({len(native_recs)})")
        over = plan["tail_overrides"].get(name, {})
        for idx in range(start, len(native_recs)):
            row = list(native_recs[idx])
            row += [""] * (len(native.header) - len(row))
            values, _ = _translate_row(name, native, classic, row, plan)
            for column, value in over.get(str(idx), {}).items():
                ci = classic.column(column)
                if ci is None:
                    raise EmitError(f"plan tail_overrides: {name} has no column {column!r}")
                values[ci] = value
            new = [values.get(i, "") for i in range(len(classic.header))]
            _reject_separators(name, f"row[{idx}]", new)
            classic.added.append(new)
        appended[name] = classic.added

    for name in sorted(plan["extra_rows"]):
        classic = classics[name]
        present = classic.keys()
        sidecar = SIDECARS.get(name, (None, {}))[1]
        known_sidecar = {c.lower(): c for c in sidecar}
        for emitted, spec in plan["extra_rows"][name].items():
            if emitted.lower() in present:
                raise EmitError(f"{name}: extra row {emitted!r} is already in the classic table")
            present.add(emitted.lower())
            copy_from = spec.get("_copy")
            if copy_from is not None:
                existing = classic.by_key()
                if copy_from.lower() not in existing:
                    raise EmitError(f"plan extra_rows: {name}[{emitted}] _copy {copy_from!r} not found")
                new = list(existing[copy_from.lower()])
                new += [""] * (len(classic.header) - len(new))
            else:
                new = [""] * len(classic.header)
            extra = {}
            for column, value in spec.items():
                if column == "_copy":
                    continue
                if column.lower() in known_sidecar:
                    extra[known_sidecar[column.lower()]] = value
                elif classic.column(column) is not None:
                    new[classic.column(column)] = value
                else:
                    raise EmitError(f"plan extra_rows: {name} has no column {column!r}")
            new[0] = emitted
            if name in ID_COLUMN and classic.column(ID_COLUMN[name]) is not None:
                new[classic.column(ID_COLUMN[name])] = str(len(classic.records()))
            _reject_separators(name, emitted, new + list(extra.values()))
            sidecar_values.setdefault(name, {})[len(classic.records())] = extra
            classic.added.append(new)
        appended[name] = classic.added

    names = _reference_names(plan)
    for table in classics.values():
        _rename_references(table, table.added, names)

    sidecars = {}
    for name, (file, columns) in SIDECARS.items():
        if name not in classics:
            continue
        base = classics[name]
        extras = sidecar_values.get(name, {})
        header = [base.header[0], *columns]
        table = Table(file, ("\t".join(header) + "\r\n").encode("latin-1"))
        table.added = [[row[0], *(extras.get(i, {}).get(c, "") for c in columns)]
                       for i, row in enumerate(base.records())]
        _rename_references(table, [table.added[i] for i in extras], names)
        sidecars[file] = table
        appended[file] = [table.added[i] for i in sorted(extras)]

    everything = {**classics, **sidecars}
    for name, rows in appended.items():
        _check_rows(everything[name], rows, everything)
    for name, rows in appended.items():
        _resolve_row_numbers(everything[name], rows, everything)
        _remap_pettype_mclass(everything[name], rows, natives, everything, plan)

    for name, (path, data) in classics_raw.items():
        everything.setdefault(name, Table(name, data))
    return Emission(everything, inputs, appended)


def _reject_separators(table, key, values):
    if any(c in v for v in values for c in "\t\r\n"):
        raise EmitError(f"{table}[{key}]: a value holds a tab or a line break")


def _sha(data):
    return hashlib.sha256(data).hexdigest()


def write_manifest(out_dir, inputs, outputs):
    """outputs: relative paths under out_dir. D2 calls this again with the compiled files and the archive."""
    out = pathlib.Path(out_dir)
    manifest = {"inputs": inputs, "outputs": {name: _sha((out / name).read_bytes()) for name in outputs}}
    (out / MANIFEST).write_bytes((json.dumps(manifest, indent=1, sort_keys=True) + "\n").encode())
    return manifest


def emit(native_dir, classic_dir, out_dir, plan, plan_inputs=None):
    out = pathlib.Path(out_dir).resolve()
    for source in (native_dir, classic_dir):
        source = pathlib.Path(source).resolve()
        if out == source or out in source.parents or source in out.parents:
            raise EmitError(f"the output folder {out} overlaps the input {source}")
    emission = translate(native_dir, classic_dir, plan)
    emission.inputs.update(plan_inputs or {"plan": _sha(json.dumps(plan, sort_keys=True).encode())})
    files = emission.files()
    (out / EXCEL).mkdir(parents=True, exist_ok=True)
    for name, data in files.items():
        (out / name).write_bytes(data)
    write_manifest(out, emission.inputs, files)
    return emission


def main(argv):
    if len(argv) < 4:
        sys.exit(__doc__)
    native, classic, out, *paths = argv
    try:
        raw = {pathlib.Path(p).name: pathlib.Path(p).read_bytes() for p in paths}
        if len(raw) != len(paths):
            raise EmitError("two plans have the same file name")
        plan = merge_plans(*(json.loads(data) for data in raw.values()))
        emit(native, classic, out, plan, {f"plan/{name}": _sha(data) for name, data in raw.items()})
    except EmitError as error:
        sys.exit(f"warlock_tables: {error}")


if __name__ == "__main__":
    main(sys.argv[1:])
