#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Makes src/native.rs: the bit widths of the realm's messages where they differ from the 1.14d ones, nothing else.

usage: make_native.py MEDIAN.map NATIVE_TABLES CLASSIC_TABLES > src/native.rs

MEDIAN.map is core/maps/median.map. The tables are the folders with the .txt files. Read are, of itemstatcost, the columns
Send Bits, Send Param Bits and Signed; of monstats MonStatsEx; of monstats2 Id and how many choices HDv to S8v have.
"""
import pathlib
import sys

PARTS = ["hd", "tr", "lg", "ra", "la", "rh", "lh", "sh", "s1", "s2", "s3", "s4", "s5", "s6", "s7", "s8"]


def table(folder, name):
    lines = (pathlib.Path(folder) / f"{name}.txt").read_text("latin-1").replace("\r", "").split("\n")
    head = [column.lower() for column in lines[0].split("\t")]
    rows = [line.split("\t") for line in lines[1:] if line.strip()]
    return [dict(zip(head, row)) for row in rows if row[0] != "Expansion"]


def shown(path, name):
    """Native row to 1.14d row, stand-ins too."""
    out, current = {}, None
    for words in map(str.split, pathlib.Path(path).read_text().splitlines()):
        if words[:1] == ["table"]:
            current = words[1]
        elif current == name and words and words[0] in "=>":
            native, classic, count = map(int, words[1:])
            out.update((native + i, classic + i) for i in range(count))
    return out


def widths(rows):
    return [tuple(int(row[c] or 0) for c in ("send bits", "send param bits", "signed")) for row in rows]


def choices(folder):
    """For each monster the number of choices of its 16 parts."""
    looks = {}
    for row in table(folder, "monstats2"):
        looks.setdefault(row["id"].lower(), [sum(1 for c in (row[f"{p}v"] or "").strip('"').split(",") if c) for p in PARTS])
    return [looks.get(row["monstatsex"].lower()) for row in table(folder, "monstats")]


def bits(count):
    return max(1, (count - 1).bit_length()) if count else 1


def main():
    path, native, classic = sys.argv[1:]
    print("//! Made by tools/make_native.py: widths of the realm's messages where they are not those of the same 1.14d row.")
    print("// SPDX-License-Identifier: AGPL-3.0-or-later")
    print("\n/// Native stat, bits of its value, bits of its parameter, signed.")
    print("pub(crate) const STATS: &[(u16, u8, u8, bool)] = &[")
    rows, here = shown(path, "itemstatcost"), widths(table(classic, "itemstatcost"))
    for n, row in enumerate(widths(table(native, "itemstatcost"))):
        if row[0] and (n not in rows or here[rows[n]] != row):
            print(f"    ({n}, {row[0]}, {row[1]}, {'true' if row[2] else 'false'}),")
    print("];\n\n/// Native monster, number of choices of each part.")
    print("pub(crate) const LOOKS: &[(u16, [u8; 16])] = &[")
    rows, here = shown(path, "monstats"), choices(classic)
    for n, row in enumerate(choices(native)):
        if row is None:
            sys.exit(f"monster {n} has no look")
        same = here[rows[n]] if n in rows else None
        if same is None or list(map(bits, same)) != list(map(bits, row)):
            print(f"    ({n}, {row}),")
    print("];")


main()
