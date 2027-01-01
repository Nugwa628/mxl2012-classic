#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Deterministic builder and auditor for warlock-classic-vfx-shareback.zip."""
import argparse
import hashlib
import json
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import zipfile
from concurrent.futures import ThreadPoolExecutor

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_DIR))

from pack_warlock_overlay import (  # noqa: E402
    BLIZZARD_93847_DENY_NAMES,
    BLIZZARD_93847_DENY_SHA256,
    PackError,
    check_blizzard_denylist,
)

EXCLUDED_OVERSIZED_ZIP_MISSILES = frozenset({
    "data/global/missiles/apocalypse_missile.dcc",
    "data/global/missiles/abysscenter.dcc",
    "data/global/missiles/sigildeathlarge.dcc",
    "data/global/missiles/sigillethargylarge.dcc",
    "data/global/missiles/sigilrancorlarge.dcc",
})

ZIP_RENAMES = {
    "data/global/overlays/fire_cast_1.dcc": "data/global/overlays/warlock_fire_cast_1.dcc",
    "data/global/overlays/fire_cast_1_scorch.dcc": "data/global/overlays/warlock_fire_cast_1_scorch.dcc",
}

SPLIT_2X1_STEMS = (
    "warlock_sigildeathlarge",
    "warlock_sigillethargylarge",
    "warlock_sigilrancorlarge",
    "warlock_abysscenter",
)

README_MD = """# Warlock Classic 1.14d VFX & Art Share-Back Pack

Clean, 1.14d-safe drop-in art package combining CaptainLegbreak's open-source Warlock backport pack with newly HD-baked Classic 1.14d DCC tiles and optional 2x1 splits.

## Directory Layout
- `data/global/chars/WK/**` — Warlock character animations & COFs (CaptainLegbreak)
- `data/global/missiles/*.dcc` — All Warlock missile DCCs, including 57 newly HD-baked DCCs:
  - Apocalypse `r13` (`3x2`, 6 tiles, 50f) + burn (`3x2`, 6 tiles, 20f)
  - Apocalypse `r15` (`4x2`, 8 tiles, 50f) + burn (`4x2`, 8 tiles, 20f)
  - Apocalypse `r17` (`4x2`, 8 tiles, 50f) + burn (`4x2`, 8 tiles, 20f)
  - Abyss center (`warlock_abysscenter.dcc`, `1x1`, 50f; pair with `abysscenter_void.dcc` as `under`)
  - Large Sigils `R=8` (`warlock_sigil{death,lethargy,rancor}large_t0..t3.dcc`, `2x2`, 4 tiles, 24f)
- `data/global/overlays/*.dcc` — All Warlock overlays + 48 directional `cleave*.dcc` + `warlock_cleave_cast.dcc` (`fire_cast_1.dcc` renamed to `warlock_fire_cast_1.dcc` to avoid Sorceress row 29 collision)
- `data/global/items/*.dc6`, `data/global/ui/**`, `select screen/*.dc6`, `animdata/wk.txt` — Warlock item/UI/select-screen art
- `extras/legbreak-2x1-splits/data/global/missiles/` — Optional low-footprint `2x1` split tiles of Legbreak's original oversized `sigil*large` and `abysscenter` DCCs
- `docs/table_notes.md` — `missiles.txt` / `missilesx.txt` / `overlay.txt` / `overlayx.txt` wiring notes
- `MANIFEST.json` — Per-file SHA-256, byte size, DCC metadata, and provenance
- `CREDITS.md` — Attribution, upstream repos, and license notices

## Classic 1.14d Guarantees
- **Blizzard 93847 clean:** `coldenchant.dcc`, `lightningenchant.dcc`, and `MiniConvert.dc6` are permanently excluded (verified by filename and SHA-256).
- **Zero `>256x256` frames:** All 5 oversized original missiles are removed; replacements use disjoint `_t0.._tN` tiles (`<=256x256` per frame, `max_pixel_overlap <= 1`, `<=5625` cells, `<=120,000` box px).
- **`1x1` empty-frame anchoring:** Empty tile frames are encoded as `1x1` transparent frames anchored at the tile's opaque union origin so `D2CMP` never sees `0x0` boxes.
- **Zero `0x660` 5px trailing cell spill:** Every `.dcc` in this archive passes C++ `D2CMP` `EncodeRLE` round-trip verification (`d2_dcc_verify`).
- **Nearest-radius & burn conventions:** Multi-tile stems use `_t0.._t{N-1}` with `missilesx.tiles` (`CxR` or `N`); radius tiers use `<base>_r<N>` (`warlockapocalypse_r13/r15/r17` and `warlockapocalypseburn_r13/r15/r17`) with `missilesx.variants=8` and `missilesx.burn`.
"""

CREDITS_MD = """# Credits & License Provenance

## CaptainLegbreak (Open-Source Warlock Art & Engine Reference)
- **Warlock backport graphics pack** (`legbreak-original`, `legbreak-reencoded-0x660`, `legbreak-split-tile` entries in `MANIFEST.json`)
- **Iblis-Engine** (`https://github.com/CaptainLegbreak/Iblis-Engine`, GPL-3.0; includes `NOTICE-D2MOO.txt` MIT, `NOTICE-IBLIS-CODEX.txt` MIT, `NOTICE-SDL.txt`, `NOTICE-ZLIB.txt`)
- **Iblis-2R** (`https://github.com/CaptainLegbreak/Iblis-2R`, MIT, Copyright (c) 2026 CaptainLegbreak)

## Offline HD-to-Classic VFX Baking Pipeline (`d2r-hd-baked` entries)
- **Capybara-d2-editor** (`d2-formats`, `capy-sprite`, `capy-paint` — MIT License)
- **skill-bake** (cross-act palette quantizer, disjoint tile splitter, 5px cell-spill guard, DCC encoder & gallery renderer — MIT License)
- **d2r-engine** (`vfx-stage` headless isometric HD VFX renderer — AGPL-3.0-or-later)
"""

TABLE_NOTES_MD = """# Classic 1.14d Warlock Table Wiring Notes

## Naming & Hygiene
- **Never overwrite stock 1.14d assets:** `fire_cast_1.dcc` collides with Sorceress row 29 and is renamed to `warlock_fire_cast_1.dcc` (+ `warlock_fire_cast_1_scorch.dcc`). All newly baked/split missiles use `warlock_`-scoped stems.
- **Excluded Blizzard 93847 duplicates:** `coldenchant.dcc`, `lightningenchant.dcc`, `MiniConvert.dc6` are permanently excluded.
- **Empty D2R effects:** `abyss` (missile `2689`) sets `CelFile=null`; `engorgestate` (overlay `534`) sets `Filename=null`, `Trans=3` (fixes invalid `Trans=8`).
- **Psychic Ward blend fix:** `psychicward` uses `Trans=3` (additive glow), not `Trans=5`.

## Missiles (`missiles.txt` + `missilesx.txt`)
- **Apocalypse nearest-radius tiers (`variants=8`, `floor=1`):**
  - Base row `warlockapocalypse`: `CelFile=warlock_apocalypse_r15`, `tiles=4x2`, `AnimLen=50`, `Range=50`, `Trans=1`, `burn=warlockapocalypseburn`.
  - Radius tier rows: `warlockapocalypse_r13` (`tiles=3x2`), `warlockapocalypse_r15` (`tiles=4x2`), `warlockapocalypse_r17` (`tiles=4x2`).
  - Burn base row `warlockapocalypseburn`: `CelFile=warlock_apocalypse_burn_r15`, `tiles=4x2`, `AnimLen=20`, `Range=20`, `variants=8`.
  - Burn tier rows: `warlockapocalypseburn_r13` (`tiles=3x2`), `warlockapocalypseburn_r15` (`tiles=4x2`), `warlockapocalypseburn_r17` (`tiles=4x2`).
- **Abyss Center (`floor=1`):** `abysscenter` uses `CelFile=warlock_abysscenter` (`1x1`, `50f`, `Trans=1`) with `under=abysscenter_void` (`Trans=2` DARK, untiled Legbreak DCC).
- **Large Sigils (`floor=1`):** `sigil{death,lethargy,rancor}large` use `CelFile=warlock_sigil*large` (`tiles=2x2`, `24f`, `Trans=1`). Optional `2x1` Legbreak splits are under `extras/legbreak-2x1-splits/`.
- **Beams & Under Layers:** `miasmachains` (`beam=miasmachainlink`, `beamstep=24`), `binddemonchannel` (`beam=binddemonlink`, `beamstep=24`), `miasmabolt` (`under=miasmabolt_smoke`, `Trans=2`), `miasmaboltcloud` (`under=miasmaboltcloud_smoke`, `Trans=2`). Note: Redivivus `WarlockGfx::DrawMissileCel` loads `under`/`beam` via `UNIT_MISSILE` (`data/global/missiles/`).
- **Echoing Strike & Blade Warp (`variants=3`):** `echoingstrike_<kind>` / `echoingstrike_<hex>_<kind>` (`es_*`, `AnimLen=8`, `16d`); `bladewarp_<kind>` / `bladewarp_<hex>_<kind>` (`bw_*`, `AnimLen=6`, `16d`); `bladewarpexplode` (`variants=1`, `bwx_{bane,siphon,purge}`).

## Overlays (`overlay.txt` + `overlayx.txt`)
- **Pairs (`pair`):** `warlock_fire_cast_1`+`_scorch` (`Trans=4`), `warlock_shadow_cast_{1,2}`+`_smoke` (`Trans=4`), `apocalypse`+`_front`, `surge_hex_explode`+`_back`, `engorgecast`+`_back`, `warlockdemon{ground,torso}`+`_back`, `warlockconsume`+`_front`, `death_mark`+`_front`, `warlock_death_mark_pet`+`_back`, `hex_enchant_{bane,siphon,purge}`+`_back`.
- **Hex Variants (`variants=1`):** `warlock_psychic_cast_1`, `warlock_psychic_cast_2`, `hex_enchant`.
- **Cleave (`48` directional `16d` overlays + `warlock_cleave_cast`):** `cleave[_<bane|siphon|purge>][_<1hs|1ht|2hs|2ht|stf>][_back].dcc` (24 front rows with `pair=<name>_back`, base `cleave` has `variants=3`; frames: default `19`, `1hs/1ht` `16`, `2hs` `20`, `2ht` `18`, `stf` `22`).
"""


def _dcc_basic_info(data: bytes) -> dict:
    if len(data) < 15 or data[0] != 0x74:
        return {}
    return {"dirs": data[2], "frames_per_dir": struct.unpack_from("<I", data, 3)[0]}


def _sha256(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def _verify_dcc_batch(verify_bin: pathlib.Path, paths: list[pathlib.Path], workers: int = 8) -> dict[pathlib.Path, tuple[bool, str]]:
    results: dict[pathlib.Path, tuple[bool, str]] = {}
    if not paths:
        return results
    chunk_size = 64
    chunks = [paths[i:i + chunk_size] for i in range(0, len(paths), chunk_size)]

    def run_chunk(chunk: list[pathlib.Path]) -> list[tuple[pathlib.Path, bool, str]]:
        proc = subprocess.run([str(verify_bin), *(str(p) for p in chunk)], capture_output=True, text=True)
        lines = [l for l in (proc.stdout + "\n" + proc.stderr).splitlines() if l.strip()]
        by_path: dict[str, str] = {}
        for line in lines:
            if ": " in line:
                key = line.split(": ", 1)[0]
                by_path[key] = line
        out = []
        for p in chunk:
            line = by_path.get(str(p), "")
            ok = line.endswith("PASS")
            if not line and proc.returncode != 0:
                # Fallback single-file check if batch exited early.
                s = subprocess.run([str(verify_bin), str(p)], capture_output=True, text=True)
                line = (s.stdout + s.stderr).strip()
                ok = s.returncode == 0
            out.append((p, ok, line))
        return out

    with ThreadPoolExecutor(max_workers=workers) as ex:
        for chunk_res in ex.map(run_chunk, chunks):
            for p, ok, line in chunk_res:
                results[p] = (ok, line)
    return results


def _safe_relpath(raw: str, label: str) -> str:
    if not raw or "\x00" in raw:
        raise PackError(f"{label}: empty or NUL path {raw!r}")
    norm = raw.replace("\\", "/")
    if norm.startswith("/") or (len(norm) >= 2 and norm[1] == ":"):
        raise PackError(f"{label}: absolute or drive-prefixed path {raw!r}")
    parts = [p for p in norm.split("/") if p]
    if not parts or any(p in (".", "..") or ":" in p for p in parts):
        raise PackError(f"{label}: unsafe traversal path {raw!r}")
    return "/".join(parts)


def _safe_basename(raw: str, label: str) -> str:
    norm = _safe_relpath(raw, label)
    if "/" in norm:
        raise PackError(f"{label}: expected basename without subdirectories, got {raw!r}")
    return norm


def _safe_join(root: pathlib.Path, rel: str, label: str) -> pathlib.Path:
    clean = _safe_relpath(rel, label)
    root_res = root.resolve()
    target = (root_res / clean).resolve()
    if not target.is_relative_to(root_res):
        raise PackError(f"{label}: path escapes root {root_res}: {rel!r}")
    return target


def build_shareback_zip(
    input_zip: pathlib.Path,
    hd_baked_dir: pathlib.Path,
    r15_dir: pathlib.Path,
    splits_dir: pathlib.Path,
    out_zip: pathlib.Path,
    verify_bin: pathlib.Path | None = None,
    skill_bake_bin: pathlib.Path | None = None,
    pal_dir: pathlib.Path | None = None,
    audit_dir: pathlib.Path | None = None,
) -> dict:
    files: dict[str, tuple[bytes, str]] = {}

    # 1. Clean entries from CaptainLegbreak's input.zip.
    with zipfile.ZipFile(input_zip) as zf:
        for info in sorted(zf.infolist(), key=lambda i: i.filename.lower()):
            if info.is_dir():
                continue
            norm = _safe_relpath(info.filename, "input.zip member")
            low = norm.lower()
            base = low.rsplit("/", 1)[-1]
            raw = zf.read(info.filename)
            sha = _sha256(raw)
            if base in BLIZZARD_93847_DENY_NAMES or sha in BLIZZARD_93847_DENY_SHA256:
                continue
            if low in EXCLUDED_OVERSIZED_ZIP_MISSILES:
                continue
            dst_name = _safe_relpath(ZIP_RENAMES.get(low, norm), "shareback member")
            files[dst_name] = (raw, "legbreak-original")

    # 2. All 57 newly HD-baked Warlock VFX DCCs under data/global/missiles/.
    batch = json.loads((hd_baked_dir / "batch_report.json").read_text(encoding="utf-8"))
    hd_count = 0
    for item in batch:
        for fn in item["tiles"]:
            safe_fn = _safe_basename(fn, "batch_report.json tile")
            p = _safe_join(hd_baked_dir, safe_fn, "hd_baked tile")
            raw = p.read_bytes()
            check_blizzard_denylist(safe_fn, raw)
            files[f"data/global/missiles/{safe_fn}"] = (raw, "d2r-hd-baked")
            hd_count += 1
    for dst_pref, alt_pref in (("warlock_apocalypse_r15", "warlock_apocalypse_r15"),
                               ("warlock_apocalypse_burn_r15", "warlock_apocalypse_r15_burn")):
        for t in range(8):
            p = r15_dir / f"{dst_pref}_t{t}.dcc"
            if not p.is_file():
                p = r15_dir / f"{alt_pref}_t{t}.dcc"
            raw = p.read_bytes()
            check_blizzard_denylist(p.name, raw)
            files[f"data/global/missiles/{dst_pref}_t{t}.dcc"] = (raw, "d2r-hd-baked")
            hd_count += 1

    # 3. Optional 8 2x1 Legbreak split tiles under extras/legbreak-2x1-splits/.
    for stem in SPLIT_2X1_STEMS:
        for t in (0, 1):
            p = splits_dir / f"{stem}_t{t}.dcc"
            raw = p.read_bytes()
            check_blizzard_denylist(p.name, raw)
            files[f"extras/legbreak-2x1-splits/data/global/missiles/{p.name}"] = (raw, "legbreak-split-tile")

    # 4. Documentation files.
    files["README.md"] = (README_MD.encode("utf-8"), "docs")
    files["CREDITS.md"] = (CREDITS_MD.encode("utf-8"), "docs")
    files["docs/table_notes.md"] = (TABLE_NOTES_MD.encode("utf-8"), "docs")

    # 5. Optional pre-pack verification + 1x1 re-encode for any failing DCC (e.g. 0x660 spill).
    reencoded_count = 0
    repaired_notes: dict[str, str] = {}
    verify_dims: dict[str, tuple[int, int]] = {}
    if verify_bin is not None:
        work_dir = audit_dir or (out_zip.parent / ".shareback-verify-tmp")
        if work_dir.exists():
            shutil.rmtree(work_dir)
        work_dir.mkdir(parents=True, exist_ok=True)
        dcc_paths: list[pathlib.Path] = []
        path_to_key: dict[pathlib.Path, str] = {}
        for key, (raw, _) in sorted(files.items()):
            if key.lower().endswith(".dcc"):
                p = _safe_join(work_dir, key, "verify target")
                p.parent.mkdir(parents=True, exist_ok=True)
                p.write_bytes(raw)
                dcc_paths.append(p)
                path_to_key[p] = key
        res = _verify_dcc_batch(verify_bin, dcc_paths)
        failed = [(path_to_key[p], p, line) for p, (ok, line) in res.items() if not ok]
        if failed:
            if not (skill_bake_bin and pal_dir):
                raise PackError(f"{len(failed)} DCCs failed d2_dcc_verify (first: {failed[0][0]}: {failed[0][2]})")
            reenc_dir = work_dir / "_reencoded"
            reenc_dir.mkdir(parents=True, exist_ok=True)
            for idx, (key, p, err_line) in enumerate(failed):
                stem = f"reenc_{idx:04d}"
                sub = subprocess.run(
                    [str(skill_bake_bin), "split-dcc", "--input", str(p), "--pal-dir", str(pal_dir),
                     "--out-dir", str(reenc_dir), "--grid", "1x1", "--stem", stem],
                    capture_output=True, text=True,
                )
                if sub.returncode != 0:
                    raise PackError(f"failed to re-encode {key} ({err_line}): {sub.stderr}")
                out_dcc = reenc_dir / f"{stem}_t0.dcc"
                if not out_dcc.is_file():
                    out_dcc = reenc_dir / f"{stem}.dcc"
                new_raw = out_dcc.read_bytes()
                v = subprocess.run([str(verify_bin), str(out_dcc)], capture_output=True, text=True)
                if v.returncode != 0:
                    raise PackError(f"re-encoded {key} still failed d2_dcc_verify: {v.stdout} {v.stderr}")
                _, orig_prov = files[key]
                new_prov = "legbreak-reencoded-0x660" if (orig_prov == "legbreak-original" and "0x660" in err_line.lower()) else orig_prov
                files[key] = (new_raw, new_prov)
                repaired_notes[key] = "reencoded-1x1:0x660" if "0x660" in err_line.lower() else "reencoded-1x1"
                reencoded_count += 1
                res[p] = (True, (v.stdout + v.stderr).strip())
        for p, (ok, line) in res.items():
            m = re.search(r"max=(\d+)x(\d+)", line)
            if m:
                verify_dims[path_to_key[p]] = (int(m.group(1)), int(m.group(2)))

    # 6. Build deterministic MANIFEST.json.
    manifest_entries = []
    prov_counts: dict[str, int] = {}
    for key in sorted(files.keys(), key=str.lower):
        raw, prov = files[key]
        check_blizzard_denylist(key, raw)
        prov_counts[prov] = prov_counts.get(prov, 0) + 1
        entry = {"path": key, "sha256": _sha256(raw), "bytes": len(raw), "provenance": prov}
        if key in repaired_notes:
            entry["repair"] = repaired_notes[key]
        if key.lower().endswith(".dcc"):
            entry.update(_dcc_basic_info(raw))
            if key in verify_dims:
                entry["max_width"], entry["max_height"] = verify_dims[key]
        manifest_entries.append(entry)

    manifest_obj = {
        "archive": out_zip.name,
        "total_files": len(manifest_entries) + 1,
        "provenance_counts": {**prov_counts, "docs": prov_counts.get("docs", 0) + 1},
        "files": manifest_entries,
    }
    manifest_bytes = (json.dumps(manifest_obj, indent=1) + "\n").encode("utf-8")
    files["MANIFEST.json"] = (manifest_bytes, "docs")

    # 7. Write deterministic zip (fixed timestamp).
    out_zip.parent.mkdir(parents=True, exist_ok=True)
    tmp_zip = out_zip.with_name(out_zip.name + ".tmp")
    with zipfile.ZipFile(tmp_zip, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=6) as zf:
        for key in sorted(files.keys(), key=str.lower):
            zi = zipfile.ZipInfo(key, date_time=(2026, 1, 1, 0, 0, 0))
            zi.compress_type = zipfile.ZIP_DEFLATED
            zf.writestr(zi, files[key][0])
    tmp_zip.replace(out_zip)

    return {
        "zip_path": str(out_zip),
        "zip_bytes": out_zip.stat().st_size,
        "zip_sha256": _sha256(out_zip.read_bytes()),
        "total_files": len(files),
        "hd_baked_count": hd_count,
        "reencoded_count": reencoded_count,
        "provenance_counts": manifest_obj["provenance_counts"],
    }


def audit_shareback_zip(zip_path: pathlib.Path, audit_dir: pathlib.Path, verify_bin: pathlib.Path) -> dict:
    if audit_dir.exists():
        shutil.rmtree(audit_dir)
    audit_dir.mkdir(parents=True, exist_ok=True)

    with zipfile.ZipFile(zip_path) as zf:
        zf.extractall(audit_dir)
        names = zf.namelist()

    manifest = json.loads((audit_dir / "MANIFEST.json").read_text(encoding="utf-8"))
    by_path = {e["path"]: e for e in manifest["files"]}

    dcc_paths: list[pathlib.Path] = []
    checked_files = 0
    for name in sorted(names):
        if name.endswith("/"):
            continue
        p = audit_dir / name
        raw = p.read_bytes()
        check_blizzard_denylist(name, raw)
        checked_files += 1
        if name != "MANIFEST.json":
            if name not in by_path:
                raise PackError(f"audit: {name} missing from MANIFEST.json")
            if _sha256(raw) != by_path[name]["sha256"]:
                raise PackError(f"audit: SHA-256 mismatch for {name}")
        if name.lower().endswith(".dcc"):
            dcc_paths.append(p)

    if len(by_path) + 1 != checked_files:
        raise PackError(f"audit: MANIFEST has {len(by_path)} entries, zip has {checked_files} files")

    res = _verify_dcc_batch(verify_bin, dcc_paths)
    failures = [line for ok, line in res.values() if not ok]
    if failures:
        raise PackError(f"audit: {len(failures)} DCCs failed d2_dcc_verify (first: {failures[0]})")

    return {
        "checked_files": checked_files,
        "dcc_verified": len(dcc_paths),
        "dcc_failures": 0,
        "blizzard_denylist_hits": 0,
    }


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--input-zip", type=pathlib.Path, required=True)
    ap.add_argument("--hd-baked-dir", type=pathlib.Path, required=True)
    ap.add_argument("--r15-dir", type=pathlib.Path, required=True)
    ap.add_argument("--splits-dir", type=pathlib.Path, required=True)
    ap.add_argument("--out-zip", type=pathlib.Path, required=True)
    ap.add_argument("--verify-bin", type=pathlib.Path, required=True)
    ap.add_argument("--skill-bake-bin", type=pathlib.Path, required=True)
    ap.add_argument("--pal-dir", type=pathlib.Path, required=True)
    ap.add_argument("--audit-dir", type=pathlib.Path, required=True)
    args = ap.parse_args(argv)

    summary = build_shareback_zip(
        args.input_zip, args.hd_baked_dir, args.r15_dir, args.splits_dir, args.out_zip,
        verify_bin=args.verify_bin, skill_bake_bin=args.skill_bake_bin, pal_dir=args.pal_dir,
        audit_dir=args.audit_dir / "_build_verify",
    )
    audit = audit_shareback_zip(args.out_zip, args.audit_dir / "extracted", args.verify_bin)
    print(json.dumps({"build": summary, "audit": audit}, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
