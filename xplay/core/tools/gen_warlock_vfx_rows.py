#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Deterministic Warlock VFX rows generator, asset stager, and gallery index emitter."""
import argparse
import hashlib
import json
import pathlib
import shutil
import struct
import sys

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(TOOLS_DIR))

from pack_warlock_overlay import check_blizzard_denylist  # noqa: E402

WEAPON_TO_BUCKET = {
    "sword": "sword",
    "axe": "axe",
    "mace": "mace",
    "club": "mace",
    "hammer": "mace",
    "scepter": "mace",
    "spear": "spear",
    "polearm": "spear",
    "javelin": "spear",
    "staff": "staff",
    "wand": "wand",
    "knife": "dagger",
    "other": "other",
}
HEX_KINDS = ("bane", "siphon", "purge")
CLEAVE_WCLASSES = ("", "1hs", "1ht", "2hs", "2ht", "stf")
CLEAVE_FRAMES = {"": "19", "1hs": "16", "1ht": "16", "2hs": "20", "2ht": "18", "stf": "22"}

# Zip overlays that must be renamed for stock 1.14d collision safety.
OVERLAY_RENAMES = {
    "fire_cast_1.dcc": "warlock_fire_cast_1.dcc",
    "fire_cast_1_scorch.dcc": "warlock_fire_cast_1_scorch.dcc",
    "shadow_cast_1.dcc": "warlock_shadow_cast_1.dcc",
    "shadow_cast_1_smoke.dcc": "warlock_shadow_cast_1_smoke.dcc",
    "shadow_cast_2.dcc": "warlock_shadow_cast_2.dcc",
    "shadow_cast_2_smoke.dcc": "warlock_shadow_cast_2_smoke.dcc",
    "psychic_cast_1.dcc": "warlock_psychic_cast_1.dcc",
    "psychic_cast_1_bane.dcc": "warlock_psychic_cast_1_bane.dcc",
    "psychic_cast_1_siphon.dcc": "warlock_psychic_cast_1_siphon.dcc",
    "psychic_cast_1_purge.dcc": "warlock_psychic_cast_1_purge.dcc",
    "psychic_cast_1_no_hex.dcc": "warlock_psychic_cast_1_no_hex.dcc",
    "psychic_cast_2.dcc": "warlock_psychic_cast_2.dcc",
    "psychic_cast_2_bane.dcc": "warlock_psychic_cast_2_bane.dcc",
    "psychic_cast_2_siphon.dcc": "warlock_psychic_cast_2_siphon.dcc",
    "psychic_cast_2_purge.dcc": "warlock_psychic_cast_2_purge.dcc",
}

# Zip files stored under overlays/ that WarlockGfx loads via UNIT_MISSILE (under/beam).
OVERLAY_TO_MISSILE_LAYER = frozenset({
    "abysscenter_void.dcc",
    "miasmabolt_smoke.dcc",
    "miasmaboltcloud_smoke.dcc",
    "binddemonlink.dcc",
    "miasmachainlink.dcc",
})

# Non-Warlock / pet-icon cel aliases preserved in aliases.json.
PRESERVED_CEL_ALIASES = frozenset({
    "lightningenchant",
    "coldenchant",
    "BindDemon",
    "Tainted",
    "Defiler",
    "Khazra",
})


def read_dcc_dims(path: pathlib.Path) -> tuple[int, int]:
    data = path.read_bytes()
    if len(data) < 15 or data[0] != 0x74:
        raise ValueError(f"{path}: invalid DCC header")
    return data[2], struct.unpack_from("<I", data, 3)[0]


def _stage_file(src: pathlib.Path, dst: pathlib.Path, mpq_path: str) -> bytes:
    raw = src.read_bytes()
    check_blizzard_denylist(mpq_path, raw)
    dst.parent.mkdir(parents=True, exist_ok=True)
    dst.write_bytes(raw)
    return raw


def build_vfx_plan(hd_wave2: bool = True) -> tuple[dict, dict, dict, dict]:
    """Return (missile_overrides, missile_extras, overlay_overrides, overlay_extras)."""
    m_over: dict[str, dict[str, str]] = {}
    m_extra: dict[str, dict[str, str]] = {}
    o_over: dict[str, dict[str, str]] = {}
    o_extra: dict[str, dict[str, str]] = {}

    large_sigil_tiles = "2x2" if hd_wave2 else "2x1"
    # Small & medium sigils (direct zip).
    for kind in ("lethargy", "rancor", "death"):
        for size in ("small", "medium"):
            key = f"sigil{kind}{size}"
            m_over[key] = {
                "CelFile": key, "AnimLen": "24", "NumDirections": "1",
                "Trans": "1", "LoopAnim": "1", "floor": "1",
            }
        # Large sigils (HD 2x2 in Wave 2, or 2x1 split fallback).
        lkey = f"sigil{kind}large"
        m_over[lkey] = {
            "CelFile": f"warlock_{lkey}", "AnimLen": "24", "NumDirections": "1",
            "Trans": "1", "LoopAnim": "1", "floor": "1", "tiles": large_sigil_tiles,
        }

    abyss_entry = {
        "CelFile": "warlock_abysscenter", "AnimLen": "50", "NumDirections": "1",
        "Trans": "1", "LoopAnim": "1", "floor": "1", "under": "abysscenter_void",
    }
    if not hd_wave2:
        abyss_entry["tiles"] = "2x1"

    # Direct missiles.
    m_over.update({
        "ringoffire": {"CelFile": "ringoffire", "AnimLen": "10", "NumDirections": "16", "Trans": "1", "LoopAnim": "1"},
        "ringoffireexplode": {"CelFile": "ringoffireexplode", "AnimLen": "16", "NumDirections": "1", "Trans": "1", "LoopAnim": "0"},
        "flamewave": {"CelFile": "flamewave", "AnimLen": "37", "NumDirections": "16", "Trans": "1", "LoopAnim": "1"},
        "flamewavelingerfire": {"CelFile": "flamewavelingerfire", "AnimLen": "37", "NumDirections": "1", "Trans": "1", "LoopAnim": "1"},
        "miasmabolt": {"CelFile": "miasmabolt", "AnimLen": "16", "NumDirections": "16", "Trans": "1", "LoopAnim": "1", "under": "miasmabolt_smoke"},
        "miasmaboltcloud": {"CelFile": "miasmaboltcloud", "AnimLen": "37", "NumDirections": "1", "Trans": "1", "LoopAnim": "1", "under": "miasmaboltcloud_smoke"},
        "miasmachains": {"CelFile": "miasmachains", "AnimLen": "8", "NumDirections": "32", "Trans": "1", "LoopAnim": "1", "beam": "miasmachainlink", "beamstep": "24"},
        "miasmachainscloud": {"CelFile": "miasmachainscloud", "AnimLen": "37", "NumDirections": "1", "Trans": "1", "LoopAnim": "1"},
        "echoingstrike": {"CelFile": "echoingstrike", "AnimLen": "6", "NumDirections": "16", "Trans": "0", "LoopAnim": "1", "variants": "3"},
        "echoingstrike_detonate": {"CelFile": "echoingstrike_detonate", "AnimLen": "7", "NumDirections": "1", "Trans": "1", "LoopAnim": "0"},
        "bladewarp": {"CelFile": "bladewarp", "AnimLen": "6", "NumDirections": "16", "Trans": "0", "LoopAnim": "1", "variants": "3"},
        "bladewarpexplode": {"CelFile": "bladewarpexplode", "AnimLen": "16", "NumDirections": "1", "Trans": "1", "LoopAnim": "0", "variants": "1"},
        "eldritchblastnova": {"CelFile": "eldritchblastnova", "AnimLen": "16", "NumDirections": "1", "Trans": "1", "LoopAnim": "0"},
        "engorge": {"CelFile": "engorge", "AnimLen": "6", "NumDirections": "16", "Trans": "1", "LoopAnim": "1"},
        "engorgecorpseeffect": {"CelFile": "engorgecorpseeffect", "AnimLen": "7", "NumDirections": "1", "Trans": "0", "LoopAnim": "0"},
        "bloodboilexplode": {"CelFile": "bloodboilexplode", "AnimLen": "16", "NumDirections": "1", "Trans": "1", "LoopAnim": "0"},
        "binddemonchannel": {"CelFile": "binddemonchannel", "AnimLen": "8", "NumDirections": "1", "Trans": "1", "LoopAnim": "1", "beam": "binddemonlink", "beamstep": "24"},
        "abysscenter": abyss_entry,
        "abyss": {"CelFile": "null"},
        "abyssexplode": {"CelFile": "abyssexplode", "AnimLen": "16", "NumDirections": "1", "Trans": "1", "LoopAnim": "0"},
        "apocalypse": {
            "CelFile": "warlock_apocalypse_r15", "Range": "50", "NumDirections": "1",
            "AnimLen": "50", "AnimSpeed": "16", "Trans": "1", "Light": "6",
            "Red": "255", "Green": "178", "Blue": "64", "floor": "1",
            "variants": "8", "tiles": "4x2", "burn": "warlockapocalypseburn",
        },
    })

    # Extra missiles: under/beam layers + Apocalypse burn + nearest-radius tiers.
    m_extra.update({
        "abysscenter_void": {"_copy": "abysscenter", "CelFile": "abysscenter_void", "AnimLen": "50", "NumDirections": "1", "Trans": "2", "LoopAnim": "1", "floor": "1", "tiles": "", "under": ""},
        "miasmabolt_smoke": {"_copy": "miasmabolt", "CelFile": "miasmabolt_smoke", "AnimLen": "16", "NumDirections": "16", "Trans": "2", "LoopAnim": "1", "under": ""},
        "miasmaboltcloud_smoke": {"_copy": "miasmaboltcloud", "CelFile": "miasmaboltcloud_smoke", "AnimLen": "37", "NumDirections": "1", "Trans": "2", "LoopAnim": "1", "under": ""},
        "miasmachainlink": {"_copy": "miasmachains", "CelFile": "miasmachainlink", "AnimLen": "8", "NumDirections": "32", "Trans": "1", "LoopAnim": "1", "beam": "", "beamstep": ""},
        "binddemonlink": {"_copy": "binddemonchannel", "CelFile": "binddemonlink", "AnimLen": "8", "NumDirections": "32", "Trans": "1", "LoopAnim": "1", "beam": "", "beamstep": ""},
        "warlockapocalypseburn": {
            "_copy": "warlockapocalypse", "CelFile": "warlock_apocalypse_burn_r15",
            "pCltDoFunc": "1", "pCltHitFunc": "", "pSrvDoFunc": "", "pSrvHitFunc": "",
            "sHitPar1": "", "AlwaysExplode": "0", "Range": "20", "LevRange": "",
            "AnimLen": "20", "AnimSpeed": "16", "LoopAnim": "0", "NumDirections": "1",
            "Trans": "1", "Light": "8", "Red": "255", "Green": "160", "Blue": "48",
            "floor": "1", "variants": "8", "tiles": "4x2", "burn": "",
        },
    })
    if hd_wave2:
        for tier, grid in (("r13", "3x2"), ("r15", "4x2"), ("r17", "4x2")):
            m_extra[f"warlockapocalypse_{tier}"] = {
                "_copy": "warlockapocalypse",
                "CelFile": f"warlock_apocalypse_{tier}",
                "tiles": grid, "floor": "1", "variants": "", "burn": "",
            }
            m_extra[f"warlockapocalypseburn_{tier}"] = {
                "_copy": "warlockapocalypseburn",
                "CelFile": f"warlock_apocalypse_burn_{tier}",
                "tiles": grid, "floor": "1", "variants": "", "burn": "",
            }

    # Echoing Strike (32 es_*) and Blade Warp (32 bw_*) weapon x hex variants.
    for base, prefix, alen in (("echoingstrike", "es", "8"), ("bladewarp", "bw", "6")):
        for wkind, bucket in WEAPON_TO_BUCKET.items():
            m_extra[f"{base}_{wkind}"] = {
                "_copy": base, "CelFile": f"{prefix}_none_{bucket}", "AnimLen": alen,
                "NumDirections": "16", "Trans": "0", "LoopAnim": "1", "variants": "",
            }
            for h in HEX_KINDS:
                m_extra[f"{base}_{h}_{wkind}"] = {
                    "_copy": base, "CelFile": f"{prefix}_{h}_{bucket}", "AnimLen": alen,
                    "NumDirections": "16", "Trans": "1", "LoopAnim": "1", "variants": "",
                }
    for h in HEX_KINDS:
        m_extra[f"bladewarpexplode_{h}"] = {
            "_copy": "bladewarpexplode", "CelFile": f"bwx_{h}", "AnimLen": "16",
            "NumDirections": "1", "Trans": "1", "LoopAnim": "0", "variants": "",
        }

    # Overlays (all 34 Warlock overlays; non-Warlock RotW rows keep Open/Beta=1 only).
    def ov(fname: str, frames: str, pre: str | None = None, trans: str = "3",
           pair: str | None = None, variants: str | None = None) -> dict[str, str]:
        d = {"Open": "1", "Beta": "1", "Filename": fname, "Frames": frames, "Trans": trans}
        if pre is not None:
            d["PreDraw"] = pre
        if pair is not None:
            d["pair"] = pair
        if variants is not None:
            d["variants"] = variants
        return d

    o_over.update({
        "warlock_fire_cast_1": ov("warlock_fire_cast_1", "14", "1", "3", pair="warlock_fire_cast_1_scorch"),
        "warlock_shadow_cast_1": ov("warlock_shadow_cast_1", "15", "1", "3", pair="warlock_shadow_cast_1_smoke"),
        "warlock_shadow_cast_2": ov("warlock_shadow_cast_2", "15", "1", "3", pair="warlock_shadow_cast_2_smoke"),
        "warlock_psychic_cast_1": ov("warlock_psychic_cast_1", "10", "1", "3", variants="1"),
        "warlock_psychic_cast_1_no_hex": ov("warlock_psychic_cast_1_no_hex", "10", "1", "3"),
        "warlock_psychic_cast_2": ov("warlock_psychic_cast_2", "16", "0", "3", variants="1"),
        "apocalypse": ov("apocalypse", "14", "1", "3", pair="apocalypse_front"),
        "psychicward": ov("psychicward", "16", "0", "3"),
        "hexbanedebuff": ov("hexbanedebuff", "24", "0", "3"),
        "hexsyphondebuff": ov("hexsyphondebuff", "24", "0", "3"),
        "hexpurgedebuff": ov("hexpurgedebuff", "24", "0", "3"),
        "surge_hex_explode": ov("surge_hex_explode", "14", "0", "3", pair="surge_hex_explode_back"),
        "engorgecast": ov("EngorgeCast", "20", "0", "3", pair="engorgecast_back"),
        "engorgestate": {"Open": "1", "Beta": "1", "Filename": "null", "Trans": "3"},
        "warlockdemonground": ov("warlockdemonground", "20", "0", "3", pair="warlockdemonground_back"),
        "warlockdemontorso": ov("warlockdemontorso", "24", "0", "3", pair="warlockdemontorso_back"),
        "warlockconsume": ov("warlockconsume", "20", "1", "3", pair="warlockconsume_front"),
        "death_mark": ov("death_mark", "20", "1", "3", pair="death_mark_front"),
        "warlock_death_mark_pet": ov("warlock_death_mark_pet", "14", "0", "3", pair="warlock_death_mark_pet_back"),
        "hex_enchant": ov("hex_enchant", "17", "0", "3", variants="1"),
        "psychic_hit": ov("psychic_hit", "8", "0", "3"),
        "shadow_hit": ov("shadow_hit", "8", "0", "3"),
        "healthlink": ov("healthlink", "10", "1", "3"),
        "hex_purge_explosion": ov("hex_purge_explosion", "24", "1", "3"),
        "eldritchblastperiodic": ov("eldritchblastperiodic", "19", "1", "3"),
    })
    for i in range(8):
        o_over[f"psychicward_hit{i}"] = ov(f"psychicward_hit{i}", "9", None, "3")
    for non_warlock in (
        "chronicle_backlight", "lightningenchant", "coldenchant",
        "talicfirepierce", "madawclightpierce", "korliccoldpierce",
        "colossal_lightning", "herald",
    ):
        o_over[non_warlock] = {"Open": "1", "Beta": "1"}

    # Extra overlays: pairs, hex variants, psychicward aux, cleave cast + 48 cleave overlays.
    o_extra.update({
        "warlock_fire_cast_1_scorch": {"_copy": "warlock_fire_cast_1", "Filename": "warlock_fire_cast_1_scorch", "Frames": "14", "PreDraw": "1", "Trans": "4", "pair": ""},
        "warlock_shadow_cast_1_smoke": {"_copy": "warlock_shadow_cast_1", "Filename": "warlock_shadow_cast_1_smoke", "Frames": "15", "PreDraw": "1", "Trans": "4", "pair": ""},
        "warlock_shadow_cast_2_smoke": {"_copy": "warlock_shadow_cast_2", "Filename": "warlock_shadow_cast_2_smoke", "Frames": "15", "PreDraw": "1", "Trans": "4", "pair": ""},
        "apocalypse_front": {"_copy": "apocalypse", "Filename": "apocalypse_front", "Frames": "14", "PreDraw": "0", "Trans": "3", "pair": ""},
        "surge_hex_explode_back": {"_copy": "surge_hex_explode", "Filename": "surge_hex_explode_back", "Frames": "14", "PreDraw": "1", "Trans": "3", "pair": ""},
        "engorgecast_back": {"_copy": "engorgecast", "Filename": "engorgecast_back", "Frames": "20", "PreDraw": "1", "Trans": "3", "pair": ""},
        "warlockdemonground_back": {"_copy": "warlockdemonground", "Filename": "warlockdemonground_back", "Frames": "20", "PreDraw": "1", "Trans": "3", "pair": ""},
        "warlockdemontorso_back": {"_copy": "warlockdemontorso", "Filename": "warlockdemontorso_back", "Frames": "24", "PreDraw": "1", "Trans": "3", "pair": ""},
        "warlockconsume_front": {"_copy": "warlockconsume", "Filename": "warlockconsume_front", "Frames": "20", "PreDraw": "0", "Trans": "3", "pair": ""},
        "death_mark_front": {"_copy": "death_mark", "Filename": "death_mark_front", "Frames": "20", "PreDraw": "0", "Trans": "3", "pair": ""},
        "warlock_death_mark_pet_back": {"_copy": "warlock_death_mark_pet", "Filename": "warlock_death_mark_pet_back", "Frames": "14", "PreDraw": "1", "Trans": "3", "pair": ""},
        "psychicward_cast": {"_copy": "psychicward", "Filename": "psychicward_cast", "Frames": "22", "PreDraw": "0", "Trans": "3"},
        "psychicward_end": {"_copy": "psychicward", "Filename": "psychicward_end", "Frames": "12", "PreDraw": "0", "Trans": "3"},
        "psychicward_hit_back": {"_copy": "psychicward_hit0", "Filename": "psychicward_hit_back", "Frames": "9", "PreDraw": "1", "Trans": "3"},
        "psychicward_hit_front": {"_copy": "psychicward_hit0", "Filename": "psychicward_hit_front", "Frames": "9", "PreDraw": "0", "Trans": "3"},
        "warlock_cleave_cast": {"_copy": "warlock_psychic_cast_1", "Filename": "warlock_cleave_cast", "Frames": "10", "PreDraw": "1", "Trans": "3", "variants": ""},
    })
    for h in HEX_KINDS:
        o_extra[f"warlock_psychic_cast_1_{h}"] = {
            "_copy": "warlock_psychic_cast_1", "Filename": f"warlock_psychic_cast_1_{h}",
            "Frames": "10", "PreDraw": "1", "Trans": "3", "variants": "",
        }
        o_extra[f"warlock_psychic_cast_2_{h}"] = {
            "_copy": "warlock_psychic_cast_2", "Filename": f"warlock_psychic_cast_2_{h}",
            "Frames": "16", "PreDraw": "0", "Trans": "3", "variants": "",
        }
        o_extra[f"hex_enchant_{h}"] = {
            "_copy": "hex_enchant", "Filename": f"hex_enchant_{h}", "Frames": "17",
            "PreDraw": "0", "Trans": "3", "pair": f"hex_enchant_{h}_back", "variants": "",
        }
        o_extra[f"hex_enchant_{h}_back"] = {
            "_copy": "hex_enchant", "Filename": f"hex_enchant_{h}_back", "Frames": "17",
            "PreDraw": "1", "Trans": "3", "pair": "", "variants": "",
        }

    # All 48 cleave overlays (24 front + 24 back pairs, 16 directions).
    for h in ("",) + HEX_KINDS:
        for wc in CLEAVE_WCLASSES:
            parts = ["cleave"] + ([h] if h else []) + ([wc] if wc else [])
            name = "_".join(parts)
            frm = CLEAVE_FRAMES[wc]
            front = {
                "_copy": "warlock_psychic_cast_1", "Filename": name, "Frames": frm,
                "PreDraw": "0", "Trans": "3", "NumDirections": "16",
                "pair": f"{name}_back", "variants": "3" if name == "cleave" else "",
            }
            back = {
                "_copy": "warlock_psychic_cast_1", "Filename": f"{name}_back", "Frames": frm,
                "PreDraw": "1", "Trans": "3", "NumDirections": "16",
                "pair": "", "variants": "",
            }
            o_extra[name] = front
            o_extra[f"{name}_back"] = back

    return m_over, m_extra, o_over, o_extra


def stage_assets_and_index(
    raw_dir: pathlib.Path,
    reencoded_dir: pathlib.Path | None,
    splits_dir: pathlib.Path,
    r15_dir: pathlib.Path,
    vfx_out: pathlib.Path,
    hd_baked_dir: pathlib.Path | None = None,
) -> list[dict]:
    """Stage all wired Warlock VFX .dcc files into vfx_out and return gallery index entries."""
    if vfx_out.exists():
        shutil.rmtree(vfx_out)
    vfx_out.mkdir(parents=True, exist_ok=True)

    reenc_map: dict[str, pathlib.Path] = {}
    if reencoded_dir and reencoded_dir.is_dir():
        for p in sorted(reencoded_dir.rglob("*.dcc")):
            reenc_map[p.name.lower()] = p

    hd_map: dict[tuple[str, str], pathlib.Path] = {}
    if hd_baked_dir and hd_baked_dir.is_dir():
        for p in sorted(hd_baked_dir.rglob("*.dcc")):
            low_parts = [x.lower() for x in p.parts]
            kind = "overlay" if "overlays" in low_parts else "missile"
            hd_map[(kind, p.name.lower())] = p

    entries: list[dict] = []
    staged_mpq_paths: set[str] = set()
    staged_disk_by_name: dict[tuple[str, str], str] = {}

    def stage_one(src: pathlib.Path, kind: str, dst_name: str, provenance: str) -> tuple[pathlib.Path, str, str, int, int]:
        folder = "missiles" if kind == "missile" else "overlays"
        override = hd_map.get((kind, dst_name.lower()))
        if override is not None:
            src = override
            provenance = "d2r-hd-baked"
        dst = vfx_out / "data" / "global" / folder / dst_name
        mpq_path = f"data\\global\\{folder}\\{dst_name}"
        if mpq_path.lower() not in staged_mpq_paths:
            _stage_file(src, dst, mpq_path)
            staged_mpq_paths.add(mpq_path.lower())
        staged_disk_by_name[(kind, dst_name.lower())] = str(dst.resolve())
        dirs, fpd = read_dcc_dims(dst)
        return dst, mpq_path, provenance, dirs, fpd

    def add_single(src: pathlib.Path, kind: str, dst_name: str, blend: str, group: str,
                   provenance: str, under_name: str | None = None) -> None:
        dst, mpq_path, prov, dirs, fpd = stage_one(src, kind, dst_name, provenance)
        entry = {
            "name": f"{kind}/{pathlib.Path(dst_name).stem}",
            "path": str(dst.resolve()),
            "mpq_path": mpq_path,
            "kind": kind,
            "blend": blend,
            "group": group,
            "provenance": prov,
            "dirs": dirs,
            "frames_per_dir": fpd,
        }
        if under_name:
            entry["_under_key"] = ("missile", under_name.lower())
        entries.append(entry)

    def add_tiled(tile_paths: list[pathlib.Path], stem: str, blend: str, group: str,
                  provenance: str, grid_label: str, under_name: str | None = None) -> None:
        disk_tiles = []
        mpq_tiles = []
        prov = provenance
        dirs, fpd = 1, 1
        for tp in tile_paths:
            dst, mpq_path, prov, dirs, fpd = stage_one(tp, "missile", tp.name, prov)
            disk_tiles.append(str(dst.resolve()))
            mpq_tiles.append(mpq_path)
        entry = {
            "name": f"missile/{stem}",
            "tiles": disk_tiles,
            "mpq_paths": mpq_tiles,
            "kind": "missile",
            "blend": blend,
            "group": group,
            "provenance": prov,
            "dirs": dirs,
            "frames_per_dir": fpd,
            "tile_grid": grid_label,
        }
        if under_name:
            entry["_under_key"] = ("missile", under_name.lower())
        entries.append(entry)

    def pick_raw(src: pathlib.Path) -> tuple[pathlib.Path, str]:
        reenc = reenc_map.get(src.name.lower())
        if reenc is not None:
            return reenc, "legbreak-reencoded-0x660"
        return src, "legbreak-original"

    # 1. Direct zip overlays first (so under/beam layers in OVERLAY_TO_MISSILE_LAYER are staged before missiles).
    raw_overlays = raw_dir / "data" / "global" / "overlays"
    for p in sorted(raw_overlays.glob("*.dcc"), key=lambda x: x.name.lower()):
        low = p.name.lower()
        if low == "engorgestate.dcc":
            continue
        src, prov = pick_raw(p)
        if low in OVERLAY_TO_MISSILE_LAYER:
            blend = "DARK" if ("void" in low or "smoke" in low) else "ADD"
            add_single(src, "missile", p.name, blend, p.stem.lower(), prov)
            continue
        dst_name = OVERLAY_RENAMES.get(low, p.name)
        blend = "DARK" if dst_name.lower().endswith(("_scorch.dcc", "_smoke.dcc")) else "ADD"
        grp = "cleave" if dst_name.lower().startswith(("cleave", "warlock_cleave")) else pathlib.Path(dst_name).stem.lower()
        add_single(src, "overlay", dst_name, blend, grp, prov)

    # 2. Direct zip missiles (excluding unused/oversized/null-replaced).
    skip_raw_missiles = {
        "abyss.dcc", "abysscenter.dcc", "apocalypse_missile.dcc",
        "sigildeathlarge.dcc", "sigillethargylarge.dcc", "sigilrancorlarge.dcc",
        "hexpurgeexplode.dcc", "miasmasmoke.dcc",
    }
    missile_under = {
        "miasmabolt.dcc": "miasmabolt_smoke.dcc",
        "miasmaboltcloud.dcc": "miasmaboltcloud_smoke.dcc",
    }
    raw_missiles = raw_dir / "data" / "global" / "missiles"
    for p in sorted(raw_missiles.glob("*.dcc"), key=lambda x: x.name.lower()):
        low = p.name.lower()
        if low in skip_raw_missiles:
            continue
        src, prov = pick_raw(p)
        if low.startswith(("es_none_", "bw_none_")) or low in ("echoingstrike.dcc", "bladewarp.dcc", "engorgecorpseeffect.dcc"):
            blend = "SOLID"
        else:
            blend = "ADD"
        if low.startswith("es_"):
            grp = "echoingstrike"
        elif low.startswith("bw_"):
            grp = "bladewarp"
        elif low.startswith("bwx_"):
            grp = "bladewarpexplode"
        else:
            grp = p.stem.lower()
        add_single(src, "missile", p.name, blend, grp, prov, under_name=missile_under.get(low))

    # 3. Large sigils + abysscenter: prefer Wave 2 HD-baked assets when present, else 2x1 Legbreak splits.
    hd_batch_path = (hd_baked_dir / "batch_report.json") if (hd_baked_dir and hd_baked_dir.is_dir()) else None
    hd_batch: dict[str, dict] = {}
    if hd_batch_path and hd_batch_path.is_file():
        for item in json.loads(hd_batch_path.read_text(encoding="utf-8")):
            hd_batch[item["stem"]] = item

    for stem in ("warlock_sigildeathlarge", "warlock_sigillethargylarge", "warlock_sigilrancorlarge", "warlock_abysscenter"):
        grp = stem.removeprefix("warlock_")
        under = "abysscenter_void.dcc" if stem == "warlock_abysscenter" else None
        if stem in hd_batch:
            item = hd_batch[stem]
            tps = [hd_baked_dir / fn for fn in item["tiles"]]
            for tp in tps:
                if not tp.is_file():
                    raise FileNotFoundError(f"missing HD-baked file: {tp}")
            if len(tps) == 1:
                add_single(tps[0], "missile", tps[0].name, "ADD", grp, "d2r-hd-baked", under_name=under)
            else:
                g = item["grid"]
                add_tiled(tps, stem, "ADD", grp, "d2r-hd-baked", f"{g[0]}x{g[1]}", under_name=under)
        else:
            tps = [splits_dir / f"{stem}_t{t}.dcc" for t in (0, 1)]
            for tp in tps:
                if not tp.is_file():
                    raise FileNotFoundError(f"missing split tile: {tp}")
            add_tiled(tps, stem, "ADD", grp, "legbreak-split-tile", "2x1", under_name=under)

    # 4. HD-baked Apocalypse r13, r15, r17 + burns (grouped gallery entries).
    for stem in ("warlock_apocalypse_r13", "warlock_apocalypse_burn_r13",
                 "warlock_apocalypse_r17", "warlock_apocalypse_burn_r17"):
        if stem not in hd_batch:
            continue
        item = hd_batch[stem]
        tps = [hd_baked_dir / fn for fn in item["tiles"]]
        for tp in tps:
            if not tp.is_file():
                raise FileNotFoundError(f"missing HD-baked Apocalypse tile: {tp}")
        g = item["grid"]
        grp = "apocalypse_burn" if "_burn_" in stem else "apocalypse"
        add_tiled(tps, stem, "ADD", grp, "d2r-hd-baked", f"{g[0]}x{g[1]}")

    r15_specs = (
        ("warlock_apocalypse_r15", "warlock_apocalypse_r15", "apocalypse"),
        ("warlock_apocalypse_burn_r15", "warlock_apocalypse_r15_burn", "apocalypse_burn"),
    )
    for dst_prefix, alt_src_prefix, grp in r15_specs:
        disk_tiles = []
        mpq_tiles = []
        prov = "d2r-hd-baked"
        dirs, fpd = 1, 1
        for t in range(8):
            tp = r15_dir / f"{dst_prefix}_t{t}.dcc"
            if not tp.is_file():
                tp = r15_dir / f"{alt_src_prefix}_t{t}.dcc"
            if not tp.is_file():
                raise FileNotFoundError(f"missing r15 baked tile: {dst_prefix}_t{t}.dcc in {r15_dir}")
            dst, mpq_path, prov, dirs, fpd = stage_one(tp, "missile", f"{dst_prefix}_t{t}.dcc", prov)
            disk_tiles.append(str(dst.resolve()))
            mpq_tiles.append(mpq_path)
        entries.append({
            "name": f"missile/{dst_prefix}",
            "tiles": disk_tiles,
            "mpq_paths": mpq_tiles,
            "kind": "missile",
            "blend": "ADD",
            "group": grp,
            "provenance": prov,
            "dirs": dirs,
            "frames_per_dir": fpd,
            "tile_grid": "4x2",
        })

    # Resolve _under_key -> concrete absolute path for skill-bake gallery.
    for e in entries:
        ukey = e.pop("_under_key", None)
        if ukey and ukey in staged_disk_by_name:
            e["under"] = staged_disk_by_name[ukey]

    entries.sort(key=lambda e: e["name"].lower())
    return entries


def update_plan_files(plan_dir: pathlib.Path, hd_wave2: bool = True) -> None:
    """Update warlock_rows/overrides.json and warlock_rows/aliases.json in place."""
    m_over, m_extra, o_over, o_extra = build_vfx_plan(hd_wave2=hd_wave2)

    ov_path = plan_dir / "overrides.json"
    ov_data = json.loads(ov_path.read_text(encoding="utf-8"))
    ov_data["overrides"]["missiles"] = m_over
    ov_data["overrides"]["overlay"] = o_over
    ov_data["extra_rows"] = {"missiles": m_extra, "overlay": o_extra}
    ov_path.write_text(json.dumps(ov_data, indent=1) + "\n", encoding="utf-8")

    al_path = plan_dir / "aliases.json"
    al_data = json.loads(al_path.read_text(encoding="utf-8"))
    cels = al_data.get("aliases", {}).get("cels", {})
    al_data["aliases"]["cels"] = {k: v for k, v in cels.items() if k in PRESERVED_CEL_ALIASES}
    al_path.write_text(json.dumps(al_data, indent=1) + "\n", encoding="utf-8")

    auth_path = plan_dir / "authority.json"
    rows_path = plan_dir / "rows.json"
    if auth_path.is_file() and rows_path.is_file():
        auth_data = json.loads(auth_path.read_text(encoding="utf-8"))
        rows_data = json.loads(rows_path.read_text(encoding="utf-8")).get("rows", {})
        base = auth_data.get("classic_counts", {})
        emitted = auth_data.get("emitted_counts", {})
        if "missiles" in base and "missiles" in emitted:
            emitted["missiles"] = base["missiles"] + len(rows_data.get("missiles", [])) + len(m_extra)
        if "overlay" in base and "overlay" in emitted:
            emitted["overlay"] = base["overlay"] + len(rows_data.get("overlay", [])) + len(o_extra)
        auth_path.write_text(json.dumps(auth_data, indent=1) + "\n", encoding="utf-8")


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--raw-dir", type=pathlib.Path, required=True)
    ap.add_argument("--reencoded-dir", type=pathlib.Path, default=None)
    ap.add_argument("--splits-dir", type=pathlib.Path, required=True)
    ap.add_argument("--r15-dir", type=pathlib.Path, required=True)
    ap.add_argument("--hd-baked-dir", type=pathlib.Path, default=None)
    ap.add_argument("--plan-dir", type=pathlib.Path, default=TOOLS_DIR / "warlock_rows")
    ap.add_argument("--vfx-out", type=pathlib.Path, required=True)
    ap.add_argument("--gallery-index", type=pathlib.Path, required=True)
    ap.add_argument("--no-update-plan", action="store_true")
    args = ap.parse_args(argv)

    hd_wave2 = bool(args.hd_baked_dir and (args.hd_baked_dir / "batch_report.json").is_file())
    if not args.no_update_plan:
        update_plan_files(args.plan_dir, hd_wave2=hd_wave2)
    entries = stage_assets_and_index(
        args.raw_dir, args.reencoded_dir, args.splits_dir, args.r15_dir, args.vfx_out, args.hd_baked_dir
    )
    args.gallery_index.parent.mkdir(parents=True, exist_ok=True)
    payload = {
        "count": len(entries),
        "missiles": sum(1 for e in entries if e["kind"] == "missile"),
        "overlays": sum(1 for e in entries if e["kind"] == "overlay"),
        "assets": entries,
    }
    args.gallery_index.write_text(json.dumps(payload, indent=1) + "\n", encoding="utf-8")
    print(f"GENERATED {len(entries)} VFX assets ({payload['missiles']} missiles, {payload['overlays']} overlays) -> {args.vfx_out}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
