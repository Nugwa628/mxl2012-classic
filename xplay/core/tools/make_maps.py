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
# A skill here must have no client function of its own but the attack's, and at most the one missile that the server flies.
STAND_INS = {
    "charstats": {7: 2},
    "monstats": {742: 53, 743: 11, 744: 546},
    "monstats2": {614: 53, 615: 11, 616: 546},
    "missiles": {
        **dict.fromkeys((699, 700, 701), 250),
        **dict.fromkeys((686, 687, 688), 253),
        **dict.fromkeys((702, 703, 704), 256),
        **dict.fromkeys((693, 705), 549),
    },
    "pettype": {20: 20, 21: 6},
    "skills": {
        **dict.fromkeys((391, 392, 416, 417, 418, 419, 422), 0),
        **dict.fromkeys((373, 376, 377), 401),
        **dict.fromkeys((379, 381, 382, 393, 399, 400, 402), 697),
        **dict.fromkeys((375, 380, 394, 396, 398, 401), 812),
        **dict.fromkeys((384, 385, 386, 387, 388, 389, 390), 447),
        395: 533,
        421: 36,
    },
}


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


def main():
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
