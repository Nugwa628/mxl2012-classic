#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Makes maps/median.map: row numbers of the D2R mod's tables and the 1.14d mod's, nothing else from them.

usage: make_maps.py IDMAP.json REST.json NATIVE_TABLES CLASSIC_TABLES > maps/median.map

IDMAP: {table: {classic row: native row}}. REST: {table: {"d2r_only": [[row, _]], "no_counterpart": [[row, _]]}}.
The tables are folders with the .txt files; only their hash is used, to tell which edition a map is for.
"""
import hashlib
import json
import pathlib
import sys

# Rows that only the D2R mod has and that players see: shown as this 1.14d row. The rest is left out.
# A skill here must have no client function of its own but the attack's, at most the one missile that the server flies, no
# limit (line of sight, town) that the D2R one does not have, and an animation that its monster has.
# A missile here must do nothing but stand or fly, and leave nothing behind.
STAND_INS = {
    "monstats": {742: 53, 743: 11, 744: 546},
    "monstats2": {614: 53, 615: 11, 616: 546},
    "missiles": {
        **dict.fromkeys((686, 687, 688, 699, 700, 701, 702, 703, 704), 620),
        **dict.fromkeys((693, 705), 464),
    },
    "pettype": {20: 20, 21: 6},
    "skills": {
        **dict.fromkeys((391, 416, 417, 418, 419), 0),
        392: 242,
        **dict.fromkeys((373, 376, 377), 401),
        **dict.fromkeys((379, 382, 393, 399, 400, 402), 697),
        381: 685,
        **dict.fromkeys((396, 401), 812),
        **dict.fromkeys((375, 380, 394, 398), 429),
        **dict.fromkeys((384, 385, 386, 387, 388, 389, 390), 447),
        395: 533,
        **dict.fromkeys((421, 422), 239),
    },
}


# Classic row counts of rows that the client makes at load, which the 1.14d tables do not have.
SYNTHESIZED = {"charstats": 8}


def digest(folder, tables):
    h = hashlib.sha256()
    for table in tables:
        data = (pathlib.Path(folder) / f"{table}.txt").read_bytes()
        h.update(f"{table} {len(data)}\n".encode() + data)
    return h.hexdigest()


def runs(pairs):
    """Consecutive (native, classic) pairs as (native, classic, count)."""
    out = []
    for native, classic in pairs:
        if out and native == out[-1][0] + out[-1][2] and classic == out[-1][1] + out[-1][2]:
            out[-1][2] += 1
        else:
            out.append([native, classic, 1])
    return out


def lines(table, to_native, rest):
    only = {row for row, _ in rest["d2r_only"]}
    alone = {row for row, _ in rest["no_counterpart"]}
    native_rows = max(only | set(to_native.values())) + 1
    classic_rows = max(alone | set(to_native)) + 1
    if classic_rows == SYNTHESIZED.get(table, 0) - 1:
        to_native = {**to_native, classic_rows: classic_rows}
        only.remove(classic_rows)
        classic_rows += 1
    first = {}
    for classic, native in sorted(to_native.items()):
        first.setdefault(native, classic)
    shown = STAND_INS.get(table, {})
    if not set(shown) <= only:
        sys.exit(f"{table}: a stand-in for a row that has a counterpart")
    yield f"table {table} {native_rows} {classic_rows}"
    for n, c, count in runs(sorted(first.items())):
        yield f"= {n} {c} {count}"
    for n, c, count in runs((n, c) for c, n in sorted(to_native.items()) if first[n] != c):
        yield f"< {n} {c} {count}"
    for n, c, count in runs(sorted(shown.items())):
        yield f"> {n} {c} {count}"
    for n, _, count in runs((n, n) for n in sorted(only - set(shown))):
        yield f"! {n} {count}"


def parse_map(path):
    """Parse an existing .map file into {table: {native_rows, classic_rows, eq, lt, gt, bang}}."""
    tables = {}
    cur = None
    for raw in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
        line = raw.strip()
        if not line or line.startswith("#") or line.startswith(("schema ", "source ")):
            continue
        parts = line.split()
        op = parts[0]
        if op == "table":
            name, n_rows, c_rows = parts[1], int(parts[2]), int(parts[3])
            cur = {"native_rows": n_rows, "classic_rows": c_rows, "eq": {}, "lt": [], "gt": {}, "bang": set()}
            tables[name] = cur
        elif op == "=":
            n, c, count = map(int, parts[1:4])
            for i in range(count):
                cur["eq"][n + i] = c + i
        elif op == "<":
            n, c, count = map(int, parts[1:4])
            for i in range(count):
                cur["lt"].append((c + i, n + i))
        elif op == ">":
            n, c, count = map(int, parts[1:4])
            for i in range(count):
                cur["gt"][n + i] = c + i
        elif op == "!":
            n, count = map(int, parts[1:3])
            for i in range(count):
                cur["bang"].add(n + i)
        else:
            sys.exit(f"{path}: unknown map op {op!r}")
    return tables


def table_records(folder, name):
    lines = (pathlib.Path(folder) / f"{name}.txt").read_text(encoding="latin-1").splitlines()
    return [line.split("\t")[0] for line in lines[1:] if line and line.split("\t")[0].lower() != "expansion"]


WARLOCK_EXTENDED = {"states", "itemstatcost", "skills", "missiles", "overlay", "monstats", "monstats2", "pettype", "itemtypes", "properties"}


def emit_warlock_map(base_map, native, emitted, names_json):
    tables = parse_map(base_map)
    names_path = pathlib.Path(names_json)
    names_data = json.loads(names_path.read_text(encoding="utf-8")).get("names", {})
    overrides_path = names_path.parent / "overrides.json"
    extra_rows = json.loads(overrides_path.read_text(encoding="utf-8")).get("extra_rows", {}) if overrides_path.is_file() else {}
    print("# SPDX-License-Identifier: AGPL-3.0-or-later")
    print("# Made by tools/make_maps.py --warlock: row numbers only. The format is in contracts/ABI.md, section 10.")
    print("schema 1")
    print("source", digest(native, sorted(tables)), digest(emitted, sorted(tables)))
    for name in sorted(tables):
        t = tables[name]
        eq = dict(t["eq"])
        lt = list(t["lt"])
        gt = dict(t["gt"])
        bang = set(t["bang"])
        native_rows = t["native_rows"]
        classic_rows = t["classic_rows"]
        if name in WARLOCK_EXTENDED:
            emitted_keys = table_records(emitted, name)
            if len(emitted_keys) <= classic_rows:
                sys.exit(f"{name}: emitted has {len(emitted_keys)} rows, expected > {classic_rows}")
            native_keys = table_records(native, name)
            native_rows = max(native_rows, len(native_keys))
            native_idx = {}
            for idx, key in enumerate(native_keys):
                native_idx.setdefault(key.lower(), idx)
            # Reverse map emitted key -> native key when names.json renamed a colliding key.
            rev_names = {v.lower(): k.lower() for k, v in names_data.get(name, {}).items()}
            client_only = {k.lower() for k in extra_rows.get(name, {})}
            for c_row in range(classic_rows, len(emitted_keys)):
                e_key = emitted_keys[c_row].lower()
                if e_key in client_only:
                    continue
                n_key = rev_names.get(e_key, e_key)
                n_row = native_idx.get(n_key)
                if n_row is None:
                    sys.exit(f"{name}: appended key {emitted_keys[c_row]!r} not in native table")
                if n_row in eq:
                    sys.exit(f"{name}: native row {n_row} ({emitted_keys[c_row]}) already mapped in base map")
                eq[n_row] = c_row
                gt.pop(n_row, None)
                bang.discard(n_row)
            classic_rows = len(emitted_keys)
        out = [f"table {name} {native_rows} {classic_rows}"]
        for n, c, count in runs(sorted(eq.items())):
            out.append(f"= {n} {c} {count}")
        for n, c, count in runs((n, c) for c, n in sorted(lt)):
            out.append(f"< {n} {c} {count}")
        for n, c, count in runs(sorted(gt.items())):
            out.append(f"> {n} {c} {count}")
        for n, _, count in runs((n, n) for n in sorted(bang)):
            out.append(f"! {n} {count}")
        print("\n".join(out))


def main():
    if len(sys.argv) >= 2 and sys.argv[1] == "--warlock":
        if len(sys.argv) != 6:
            sys.exit("usage: make_maps.py --warlock BASE_MAP NATIVE_TABLES EMITTED_TABLES NAMES.json")
        emit_warlock_map(*sys.argv[2:])
        return
    idmap, rest, native, classic = sys.argv[1:]
    idmap = json.loads(pathlib.Path(idmap).read_text())
    rest = json.loads(pathlib.Path(rest).read_text())
    print("# SPDX-License-Identifier: AGPL-3.0-or-later")
    print("# Made by tools/make_maps.py: row numbers only. The format is in contracts/ABI.md, section 10.")
    print("schema 1")
    print("source", digest(native, sorted(idmap)), digest(classic, sorted(idmap)))
    for table in sorted(idmap):
        print("\n".join(lines(table, {int(k): v for k, v in idmap[table].items()}, rest[table])))


main()
