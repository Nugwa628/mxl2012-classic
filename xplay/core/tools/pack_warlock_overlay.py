#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""End-to-end Classic Warlock data overlay builder (SPEC 2.9, steps 4-7).

Runs warlock_authority.py + warlock_tables.py, appends new strings to classic patchstring.tbl,
compiles real .bin tables with d2_warlock_compile_test --compile, packs deterministic warlock_overlay.mpq
(without animdata.d2), writes MANIFEST.json, optionally updates median-warlock.map, and runs
tools/check-quarantine.py on the staging folder and packed archive.
"""
import argparse
import hashlib
import json
import os
import pathlib
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import zipfile
import zlib

TOOLS_DIR = pathlib.Path(__file__).resolve().parent
REPO_ROOT = TOOLS_DIR.parents[2]
PLAN_DIR = TOOLS_DIR / "warlock_rows"
PLAN_FILES = ("rows.json", "names.json", "ignored.json", "overrides.json", "aliases.json")
PATCH_FIRST_ID = 10000
PATCH_LAST_ID = 19999
SECTOR_SHIFT = 3
SECTOR_SIZE = 512 << SECTOR_SHIFT  # 4096 bytes
MPQ_FILE_COMPRESS = 0x00000200
MPQ_FILE_EXISTS = 0x80000000
MPQ_COMP_ZLIB = 0x02

BLIZZARD_93847_DENY_NAMES = frozenset({
    "coldenchant.dcc",
    "lightningenchant.dcc",
    "miniconvert.dc6",
})
BLIZZARD_93847_DENY_SHA256 = frozenset({
    "8dd978d28ab149ca86953dd9e479ba0f83ba8dd08833b0f59c3e4eb9e11bde9d",
    "c2ee8558719e81ffa9500925720f60431fa78191ae54010a3c3dbb667acdb162",
})
VFX_EXTENSIONS = (".dcc", ".dc6")
WK_COMPONENTS = ("HD", "TR", "LG", "RA", "LA", "RH", "LH", "SH", "S1", "S2", "S3", "S4", "S5", "S6", "S7", "S8")
WK_BLOCK_SOURCES = {"2HS": "1HS", "2HT": "1HT", "STF": "HTH"}
WK_S3_WCLASSES = frozenset({"HTH", "1HS", "1HT", "2HS", "2HT", "STF"})
WK_S3_TOKENS = ("wa1", "wa2", "wa3", "wa4", "wa5")
WK_ANIM_HEADER = ["CofName", "FramesPerDirection", "AnimationSpeed", *(f"FrameData{i:03d}" for i in range(144))]


def _inject_s3_cof_layer(data: bytes, s3_wclass: str) -> bytes:
    """Append S3 (component 10) layer to a WK COF if absent, inserting it beside SH (7) in draw priority."""
    frames, dirs, layer_list, events = _parse_cof_layers(data)
    if any(comp == "S3" for comp, _ in layer_list):
        return data
    old_layers = len(layer_list)
    new_layers = old_layers + 1
    header = bytearray(data[:28])
    header[0] = new_layers
    old_layer_bytes = data[28:28 + 9 * old_layers]
    s3_entry = bytes([10, 1, 1, 0, 0]) + s3_wclass.lower().encode("ascii").ljust(4, b"\0")[:4]
    prio_off = 28 + 9 * old_layers + frames
    old_prio = data[prio_off:]
    new_prio = bytearray()
    for i in range(dirs * frames):
        block = list(old_prio[i * old_layers:(i + 1) * old_layers])
        if 7 in block:
            block.insert(block.index(7) + 1, 10)
        else:
            block.append(10)
        new_prio.extend(block)
    return bytes(header) + old_layer_bytes + s3_entry + events + bytes(new_prio)


def _normalize_wk_s3_assets(cofs: dict[tuple[str, str], bytes], stage: pathlib.Path, staged: list[str]) -> None:
    """Normalize S3 attack DCC frame counts and inject S3 layer into living grimoire-capable WK COFs."""
    if str(TOOLS_DIR) not in sys.path:
        sys.path.insert(0, str(TOOLS_DIR))
    import dcc_resample

    s3_dir = stage / "data" / "global" / "chars" / "WK" / "S3"
    if not s3_dir.is_dir():
        return

    # Save pristine 19f 1hs A1/A2 bytes before resampling 1hs/1ht to 16f, then derive 2hs/stf/2ht attack DCCs.
    for tok in WK_S3_TOKENS:
        for mode in ("A1", "A2"):
            m_low = mode.lower()
            p_1hs = s3_dir / f"wks3{tok}{m_low}1hs.dcc"
            p_1ht = s3_dir / f"wks3{tok}{m_low}1ht.dcc"
            p_hth = s3_dir / f"wks3{tok}{m_low}hth.dcc"
            if not p_1hs.is_file():
                continue
            raw_1hs = p_1hs.read_bytes()
            # 2HS A1/A2 = 19f (matches pristine 1hs directly).
            for dst_wc, target_f in (("2hs", 19), ("stf", 17), ("2ht", 21 if mode == "A1" else 23)):
                dst_rel = pathlib.Path("data", "global", "chars", "WK", "S3", f"wks3{tok}{m_low}{dst_wc}.dcc")
                dst_path = stage / dst_rel
                out_bytes = raw_1hs if target_f == 19 else dcc_resample.resample_dcc(raw_1hs, target_f)
                dst_path.write_bytes(out_bytes)
                mpq_name = "\\".join(dst_rel.parts)
                if mpq_name not in staged:
                    staged.append(mpq_name)
            # Normalize 1hs/1ht 19f -> 16f and hth 15f -> 16f.
            p_1hs.write_bytes(dcc_resample.resample_dcc(raw_1hs, 16))
            if p_1ht.is_file():
                p_1ht.write_bytes(dcc_resample.resample_dcc(p_1ht.read_bytes(), 16))
            if p_hth.is_file():
                p_hth.write_bytes(dcc_resample.resample_dcc(p_hth.read_bytes(), 16))

    for (mode, wclass), cof_bytes in sorted(cofs.items()):
        if mode in ("DT", "DD") or wclass not in WK_S3_WCLASSES:
            continue
        s3_wc = wclass if (wclass in ("HTH", "1HS", "1HT") or mode in ("A1", "A2")) else "HTH"
        patched = _inject_s3_cof_layer(cof_bytes, s3_wc)
        if patched != cof_bytes:
            cofs[(mode, wclass)] = patched
            dst_rel = pathlib.Path("data", "global", "chars", "WK", "COF", f"WK{mode}{wclass}.cof")
            (stage / dst_rel).write_bytes(patched)


def _parse_cof_layers(data: bytes) -> tuple[int, int, list[tuple[str, str]], bytes]:
    if len(data) < 28:
        raise PackError(f"truncated COF ({len(data)} bytes)")
    layers, frames, dirs = data[0], data[1], data[2]
    expected = 28 + 9 * layers + frames + dirs * frames * layers
    if len(data) != expected:
        raise PackError(f"COF size {len(data)} != expected {expected}")
    layer_list = []
    for i in range(layers):
        off = 28 + 9 * i
        comp_idx = data[off]
        if comp_idx >= len(WK_COMPONENTS):
            raise PackError(f"bad COF component index {comp_idx}")
        wclass = data[off + 5:off + 9].split(b"\0")[0].decode("ascii", errors="replace").upper()
        layer_list.append((WK_COMPONENTS[comp_idx], wclass))
    events = data[28 + 9 * layers:28 + 9 * layers + frames]
    return frames, dirs, layer_list, events


def _synth_wk_block_cof(cofs: dict[tuple[str, str], bytes], wclass: str, dcc_keys: set[tuple[str, str, str]]) -> bytes:
    donor = WK_BLOCK_SOURCES[wclass]
    if ("BL", donor) not in cofs:
        raise PackError(f"missing WKBL{donor}.cof needed to synthesize WKBL{wclass}.cof")
    data = bytearray(cofs[("BL", donor)])
    for i, (comp, _) in enumerate(_parse_cof_layers(data)[2]):
        if (comp, "BL", wclass) in dcc_keys:
            data[28 + 9 * i + 5:28 + 9 * i + 9] = wclass.lower().encode("ascii") + b"\0"
    return bytes(data)


def stage_art_zip(art_zip: pathlib.Path, stage: pathlib.Path) -> list[str]:
    """Stage clean Legbreak WK chars/COFs/UI/items/animdata from input.zip into stage (no VFX, no Blizzard dupes)."""
    if not art_zip.is_file():
        raise PackError(f"art zip not found: {art_zip}")
    staged: list[str] = []
    cofs: dict[tuple[str, str], bytes] = {}
    dcc_keys: set[tuple[str, str, str]] = set()
    wk_txt_raw: bytes | None = None

    with zipfile.ZipFile(art_zip) as zf:
        for info in sorted(zf.infolist(), key=lambda item: item.filename.lower()):
            if info.is_dir():
                continue
            raw_name = info.filename.replace("\\", "/")
            if raw_name.startswith("/") or ".." in pathlib.PurePosixPath(raw_name).parts:
                raise PackError(f"unsafe path in art zip: {info.filename}")
            low = raw_name.lower()
            base = low.rsplit("/", 1)[-1]
            if base in BLIZZARD_93847_DENY_NAMES:
                continue
            if low == "animdata/wk.txt":
                wk_txt_raw = zf.read(info)
                continue
            # Raw missiles/overlays come from --vfx-dir (P1 verified/renamed/HD-baked); select screen duplicates FrontEnd/warlock.
            if low.startswith(("data/global/missiles/", "data/global/overlays/", "select screen/")):
                continue
            if not low.startswith(("data/global/chars/wk/", "data/global/ui/", "data/global/items/")):
                continue
            data = zf.read(info)
            check_blizzard_denylist(raw_name, data)

            parts = list(pathlib.PurePosixPath(raw_name).parts)
            if low.startswith("data/global/chars/wk/"):
                m_cof = re.fullmatch(r"wk(..)(...)\.cof", base)
                m_dcc = re.fullmatch(r"wk(..)...(..)(...)\.dcc", base)
                if m_cof:
                    cofs[(m_cof[1].upper(), m_cof[2].upper())] = data
                    dst_rel = pathlib.Path("data", "global", "chars", "WK", "COF", f"WK{m_cof[1].upper()}{m_cof[2].upper()}.cof")
                elif m_dcc:
                    comp = m_dcc[1].upper()
                    dcc_keys.add((comp, m_dcc[2].upper(), m_dcc[3].upper()))
                    dst_rel = pathlib.Path("data", "global", "chars", "WK", comp, base)
                else:
                    continue
            else:
                dst_rel = pathlib.Path(*parts)

            dst_path = stage / dst_rel
            dst_path.parent.mkdir(parents=True, exist_ok=True)
            dst_path.write_bytes(data)
            staged.append("\\".join(dst_rel.parts))

    if wk_txt_raw is None:
        raise PackError(f"{art_zip}: missing animdata/wk.txt")

    # Synthesize missing 2H/staff block COFs and matching wk.txt rows so all 97 WK COFs have animdata.
    synth_rows: dict[str, str] = {}
    for wclass in sorted(WK_BLOCK_SOURCES):
        if ("BL", wclass) not in cofs:
            cof_bytes = _synth_wk_block_cof(cofs, wclass, dcc_keys)
            cofs[("BL", wclass)] = cof_bytes
            dst_rel = pathlib.Path("data", "global", "chars", "WK", "COF", f"WKBL{wclass}.cof")
            dst_path = stage / dst_rel
            dst_path.parent.mkdir(parents=True, exist_ok=True)
            dst_path.write_bytes(cof_bytes)
            staged.append("\\".join(dst_rel.parts))
            synth_rows[f"WKBL{wclass}"] = f"WKBL{WK_BLOCK_SOURCES[wclass]}"

    _normalize_wk_s3_assets(cofs, stage, staged)

    rows = [line.split("\t") for line in wk_txt_raw.decode("ascii").splitlines() if line.strip()]
    if not rows or rows[0] != WK_ANIM_HEADER:
        raise PackError(f"{art_zip}: animdata/wk.txt has unexpected header")
    expected_cofs = {f"WK{mode}{wclass}": data for (mode, wclass), data in cofs.items()}
    parsed_rows: dict[str, list[str]] = {}
    for row in rows[1:]:
        name = row[0].upper()
        if len(row) != len(WK_ANIM_HEADER) or name not in expected_cofs or name in parsed_rows:
            raise PackError(f"animdata/wk.txt: invalid or duplicate row {row[0]!r}")
        frames, _, _, want_events = _parse_cof_layers(expected_cofs[name])
        got_frames = int(row[1])
        got_events = bytes(int(x) for x in row[3:])
        if got_frames != frames or got_events != want_events + bytes(144 - frames):
            raise PackError(f"animdata/wk.txt: {name} disagrees with its COF")
        parsed_rows[name] = [name, *row[1:]]
    for new_name, donor_name in sorted(synth_rows.items()):
        if donor_name not in parsed_rows:
            raise PackError(f"animdata/wk.txt: missing donor row {donor_name!r} for {new_name!r}")
        parsed_rows[new_name] = [new_name, *parsed_rows[donor_name][1:]]
    missing = set(expected_cofs) - set(parsed_rows)
    if missing:
        raise PackError(f"animdata/wk.txt: missing rows for {sorted(missing)}")

    out_lines = ["\t".join(WK_ANIM_HEADER), *("\t".join(parsed_rows[k]) for k in sorted(parsed_rows))]
    wk_dst_rel = pathlib.Path("data", "global", "animdata", "wk.txt")
    wk_dst = stage / wk_dst_rel
    wk_dst.parent.mkdir(parents=True, exist_ok=True)
    wk_dst.write_bytes(("\r\n".join(out_lines) + "\r\n").encode("ascii"))
    staged.append("\\".join(wk_dst_rel.parts))
    return sorted(staged)


def check_blizzard_denylist(member_name: str, data: bytes) -> None:
    base = member_name.replace("\\", "/").rsplit("/", 1)[-1].lower()
    if base in BLIZZARD_93847_DENY_NAMES:
        raise PackError(f"REFUSED (Blizzard 93847 denylist filename): {member_name}")
    digest = hashlib.sha256(data).hexdigest()
    if digest in BLIZZARD_93847_DENY_SHA256:
        raise PackError(f"REFUSED (Blizzard 93847 denylist SHA-256 {digest}): {member_name}")


def stage_vfx_dirs(vfx_dirs: list[pathlib.Path], stage: pathlib.Path) -> list[str]:
    staged: list[str] = []
    for raw_dir in vfx_dirs:
        vfx_dir = pathlib.Path(raw_dir)
        if not vfx_dir.is_dir():
            raise PackError(f"vfx dir not found: {vfx_dir}")
        for root, _, files in os.walk(vfx_dir):
            for fname in sorted(files):
                fpath = pathlib.Path(root) / fname
                if fpath.suffix.lower() not in VFX_EXTENSIONS:
                    continue
                rel = fpath.relative_to(vfx_dir)
                parts_low = [p.lower() for p in rel.parts]
                if len(parts_low) >= 3 and parts_low[0] == "data" and parts_low[1] == "global":
                    dst_rel = rel
                elif len(parts_low) >= 2 and parts_low[0] in ("missiles", "overlays"):
                    dst_rel = pathlib.Path("data", "global", *rel.parts)
                else:
                    raise PackError(f"vfx asset {fpath} must live under data/global/... or missiles|overlays/...")
                data = fpath.read_bytes()
                mpq_name = "\\".join(dst_rel.parts)
                check_blizzard_denylist(mpq_name, data)
                dst_path = stage / dst_rel
                dst_path.parent.mkdir(parents=True, exist_ok=True)
                dst_path.write_bytes(data)
                staged.append(mpq_name)
    return sorted(staged)


class PackError(Exception):
    pass


# --- .tbl reader and deterministic appender (matches D2Lang/StrTable/strtable.cpp) ---

def _crc16_table():
    table = []
    for i in range(256):
        crc = i << 8
        for _ in range(8):
            crc = ((crc << 1) ^ 0x1021) & 0xFFFF if (crc & 0x8000) else (crc << 1) & 0xFFFF
        table.append(crc)
    return table


_CRC16 = _crc16_table()


def tbl_crc16(data: bytes) -> int:
    crc = 0xFFFF
    for b in data:
        crc = ((crc << 8) & 0xFFFF) ^ _CRC16[((crc >> 8) ^ b) & 0xFF]
    return crc


def tbl_hash(key_bytes: bytes, buckets: int) -> int:
    h = 0
    for b in key_bytes:
        sb = b - 256 if b >= 128 else b
        h = ((h << 4) + sb) & 0xFFFFFFFF
        hi = h & 0xF0000000
        if hi:
            h = ((hi >> 24) ^ h) & 0x0FFFFFFF
    return h % buckets


def _is_prime(n: int) -> bool:
    if n < 2:
        return False
    if n % 2 == 0:
        return n == 2
    d = 3
    while d * d <= n:
        if n % d == 0:
            return False
        d += 2
    return True


def _next_prime(n: int) -> int:
    cand = max(3, n | 1)
    while not _is_prime(cand):
        cand += 2
    return cand


def read_tbl_raw(path: pathlib.Path) -> list[tuple[bytes, bytes]]:
    """Read (key_bytes, val_bytes) in exact index order, preserving raw bytes."""
    data = path.read_bytes()
    count = struct.unpack_from("<H", data, 2)[0]
    entries_off = 21 + 2 * count
    out = []
    for slot in struct.unpack_from(f"<{count}H", data, 21):
        _, _, _, key_off, val_off, _ = struct.unpack_from("<BHIIIH", data, entries_off + 17 * slot)
        key = data[key_off:data.index(b"\0", key_off)]
        val = data[val_off:data.index(b"\0", val_off)]
        out.append((key, val))
    return out


def build_tbl(entries: list[tuple[bytes, bytes]]) -> bytes:
    """Serialize a D2 1.14d .tbl file preserving exact index order and valid CRC16."""
    count = len(entries)
    if count == 0:
        raise PackError("patchstring.tbl cannot be empty")
    if PATCH_FIRST_ID + count - 1 > PATCH_LAST_ID:
        raise PackError(f"patchstring.tbl overflow: {count} entries exceeds max ID {PATCH_LAST_ID}")

    buckets = _next_prime(count * 2 + 1)
    nodes = [None] * buckets
    index_array = [0] * count
    max_tries = 1

    data_start = 21 + 2 * count + 17 * buckets
    blob = bytearray()
    key_offsets = []
    val_offsets = []
    for key_b, val_b in entries:
        key_offsets.append(data_start + len(blob))
        blob.extend(key_b)
        blob.append(0)
        val_offsets.append(data_start + len(blob))
        blob.extend(val_b)
        blob.append(0)

    for idx, (key_b, val_b) in enumerate(entries):
        slot = tbl_hash(key_b, buckets)
        tries = 1
        while nodes[slot] is not None:
            slot = (slot + 1) % buckets
            tries += 1
        if tries > max_tries:
            max_tries = tries
        index_array[idx] = slot
        nodes[slot] = (1, idx, 1, key_offsets[idx], val_offsets[idx], len(val_b) + 1)

    node_bytes = bytearray()
    for node in nodes:
        if node is None:
            node_bytes.extend(b"\0" * 17)
        else:
            node_bytes.extend(struct.pack("<BHIIIH", *node))

    index_bytes = struct.pack(f"<{count}H", *index_array)
    file_size = data_start + len(blob)
    crc = tbl_crc16(bytes(blob))
    header = struct.pack("<HHIBIII", crc, count, buckets, 1, data_start, max_tries, file_size)
    return header + index_bytes + bytes(node_bytes) + bytes(blob)


def append_patchstring(classic_tbl: pathlib.Path, new_strings: dict[str, str], out_tbl: pathlib.Path) -> tuple[int, int]:
    entries = read_tbl_raw(classic_tbl)
    base_count = len(entries)
    existing_keys = {k.decode("utf-8", errors="replace") for k, _ in entries}
    for key, text in new_strings.items():
        if key in existing_keys:
            raise PackError(f"{classic_tbl}: key {key!r} already exists in patchstring.tbl")
        entries.append((key.encode("utf-8"), text.encode("utf-8")))
    out_tbl.parent.mkdir(parents=True, exist_ok=True)
    out_tbl.write_bytes(build_tbl(entries))
    return base_count, len(entries)


# --- Pure-Python deterministic MPQ v1 packer ---

def _mpq_crypt_table() -> list[int]:
    table = [0] * 0x500
    seed = 0x00100001
    for i in range(0x100):
        idx = i
        for _ in range(5):
            seed = (seed * 125 + 3) % 0x2AAAAB
            t1 = (seed & 0xFFFF) << 16
            seed = (seed * 125 + 3) % 0x2AAAAB
            t2 = seed & 0xFFFF
            table[idx] = t1 | t2
            idx += 0x100
    return table


_CRYPT = _mpq_crypt_table()


def _mpq_hash(name: str, hash_type: int) -> int:
    s1 = 0x7FED7FED
    s2 = 0xEEEEEEEE
    for ch in name.upper().encode("ascii"):
        s1 = (_CRYPT[(hash_type << 8) + ch] ^ ((s1 + s2) & 0xFFFFFFFF)) & 0xFFFFFFFF
        s2 = (ch + s1 + s2 + ((s2 << 5) & 0xFFFFFFFF) + 3) & 0xFFFFFFFF
    return s1


def _mpq_encrypt(words: list[int], key: int) -> bytes:
    seed = 0xEEEEEEEE
    out = bytearray()
    for val in words:
        seed = (seed + _CRYPT[0x400 + (key & 0xFF)]) & 0xFFFFFFFF
        enc = (val ^ ((key + seed) & 0xFFFFFFFF)) & 0xFFFFFFFF
        out.extend(struct.pack("<I", enc))
        key = (((((~key) & 0xFFFFFFFF) << 21) + 0x11111111) & 0xFFFFFFFF) | (key >> 11)
        seed = (val + seed + ((seed << 5) & 0xFFFFFFFF) + 3) & 0xFFFFFFFF
    return bytes(out)


def _compress_sectors(data: bytes) -> tuple[bytes, int]:
    if not data:
        return b"", MPQ_FILE_EXISTS
    n_sectors = (len(data) + SECTOR_SIZE - 1) // SECTOR_SIZE
    offsets = [(n_sectors + 1) * 4]
    chunks = []
    for i in range(n_sectors):
        raw = data[i * SECTOR_SIZE:(i + 1) * SECTOR_SIZE]
        comp = zlib.compress(raw, 9)
        if len(comp) + 1 < len(raw):
            chunk = bytes([MPQ_COMP_ZLIB]) + comp
        else:
            chunk = raw
        chunks.append(chunk)
        offsets.append(offsets[-1] + len(chunk))
    payload = struct.pack(f"<{len(offsets)}I", *offsets) + b"".join(chunks)
    if len(payload) < len(data):
        return payload, MPQ_FILE_EXISTS | MPQ_FILE_COMPRESS
    return data, MPQ_FILE_EXISTS


def write_deterministic_mpq(out_path: pathlib.Path, members: dict[str, bytes]) -> None:
    """Pack {mpq_backslash_path: bytes} into a deterministic MPQ v1 archive with (listfile)."""
    for name, raw in members.items():
        if name.replace("/", "\\").lower().endswith("animdata.d2"):
            raise PackError(f"REFUSED: animdata.d2 must never enter {out_path.name} (SPEC 2.10 / T24)")
        check_blizzard_denylist(name, raw)

    all_members = dict(sorted(members.items(), key=lambda kv: kv[0].lower()))
    listfile = ("\r\n".join(all_members.keys()) + "\r\n").encode("ascii")
    all_members["(listfile)"] = listfile

    n_files = len(all_members)
    hash_size = 16
    while hash_size < n_files * 2:
        hash_size *= 2

    header_size = 32
    payloads = bytearray()
    block_words = []
    hash_entries = [[0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF, 0xFFFFFFFF] for _ in range(hash_size)]

    for block_idx, (name, raw) in enumerate(all_members.items()):
        packed, flags = _compress_sectors(raw)
        file_pos = header_size + len(payloads)
        payloads.extend(packed)
        block_words.extend([file_pos, len(packed), len(raw), flags])

        slot = _mpq_hash(name, 0) & (hash_size - 1)
        while hash_entries[slot][3] != 0xFFFFFFFF:
            slot = (slot + 1) & (hash_size - 1)
        hash_entries[slot] = [_mpq_hash(name, 1), _mpq_hash(name, 2), 0, block_idx]

    hash_words = [w for entry in hash_entries for w in entry]
    hash_pos = header_size + len(payloads)
    hash_enc = _mpq_encrypt(hash_words, _mpq_hash("(hash table)", 3))
    block_pos = hash_pos + len(hash_enc)
    block_enc = _mpq_encrypt(block_words, _mpq_hash("(block table)", 3))
    archive_size = block_pos + len(block_enc)

    header = struct.pack(
        "<4sIIHHIIII",
        b"MPQ\x1a",
        header_size,
        archive_size,
        0,
        SECTOR_SHIFT,
        hash_pos,
        block_pos,
        hash_size,
        n_files,
    )
    out_path.parent.mkdir(parents=True, exist_ok=True)
    tmp = out_path.with_name(out_path.name + ".tmp")
    tmp.write_bytes(header + bytes(payloads) + hash_enc + block_enc)
    os.replace(tmp, out_path)


def sha256_bytes(data: bytes) -> str:
    return hashlib.sha256(data).hexdigest()


def run_cmd(cmd: list[str], cwd: pathlib.Path | None = None, env: dict[str, str] | None = None) -> None:
    proc = subprocess.run(cmd, cwd=cwd, env=env, capture_output=True, text=True)
    if proc.returncode != 0:
        raise PackError(f"command failed ({proc.returncode}): {' '.join(cmd)}\n{proc.stdout}\n{proc.stderr}")


def symlink_base_mpqs(game_dir: pathlib.Path, work_dir: pathlib.Path) -> None:
    wanted = {"d2data.mpq", "d2exp.mpq", "d2char.mpq", "d2sfx.mpq", "d2speech.mpq", "patch_d2.mpq"}
    found = set()
    for entry in sorted(game_dir.iterdir(), key=lambda p: p.name.lower()):
        low = entry.name.lower()
        if low in wanted:
            dst = work_dir / low
            if dst.exists() or dst.is_symlink():
                dst.unlink()
            dst.symlink_to(entry.resolve())
            found.add(low)
    missing = wanted - found
    if missing:
        raise PackError(f"missing base MPQs in {game_dir}: {sorted(missing)}")


def pack_overlay(
    native_tables: pathlib.Path,
    classic_tables: pathlib.Path,
    d2r_strings: pathlib.Path,
    game_dir: pathlib.Path,
    compile_bin: pathlib.Path,
    out_dir: pathlib.Path,
    update_map: pathlib.Path | None = None,
    vfx_dirs: list[pathlib.Path] | None = None,
    art_zip: pathlib.Path | None = None,
) -> dict:
    out_dir.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="warlock-overlay-stage-") as tmp_str:
        tmp = pathlib.Path(tmp_str)
        plan_out = tmp / "plan"
        stage = tmp / "stage"
        plan_out.mkdir()
        stage.mkdir()

        # Step 1: D1 authority derivation + checks.
        run_cmd([
            sys.executable, "-B", str(TOOLS_DIR / "warlock_authority.py"),
            "--d2r-strings", str(d2r_strings),
            "plan", str(native_tables), str(classic_tables), str(plan_out),
        ])

        # Step 2: Emit .txt tables and sidecar .txt files.
        plan_paths = [str(PLAN_DIR / name) for name in PLAN_FILES] + [str(plan_out / "derived.json")]
        run_cmd([
            sys.executable, "-B", str(TOOLS_DIR / "warlock_tables.py"),
            str(native_tables), str(classic_tables), str(stage), *plan_paths,
        ])

        # Step 3: Append new strings per language onto classic patchstring.tbl before -txt compile.
        strings_new = json.loads((plan_out / "strings.new.json").read_text(encoding="utf-8"))
        classic_lng = classic_tables.parents[1] / "local" / "lng"
        tbl_counts = {}
        for lang, new_map in sorted(strings_new.items()):
            src_tbl = classic_lng / lang / "patchstring.tbl"
            dst_tbl = stage / "data" / "local" / "lng" / lang / "patchstring.tbl"
            before, after = append_patchstring(src_tbl, new_map, dst_tbl)
            tbl_counts[lang] = {"before": before, "added": after - before, "after": after}

        # Step 4: Compile .txt -> .bin with the engine's own -txt compiler.
        symlink_base_mpqs(game_dir, stage)
        iso_home = tmp / "home"
        iso_home.mkdir()
        compile_env = {
            **os.environ,
            "HOME": str(iso_home),
            "XDG_DATA_HOME": str(iso_home / "data"),
            "XDG_CONFIG_HOME": str(iso_home / "config"),
            "XDG_CACHE_HOME": str(iso_home / "cache"),
            "D2_INSTALL_DIR": str(stage),
            "D2_MPQ_DIR": str(stage),
        }
        compile_env.pop("D2_DEV_OVERLAY_MPQ", None)
        run_cmd([str(compile_bin), "--compile", str(stage)], cwd=stage, env=compile_env)

        # Remove base MPQ symlinks before quarantine scan and MPQ packing.
        for p in stage.iterdir():
            if p.is_symlink():
                p.unlink()

        excel_dir = stage / "data" / "global" / "excel"
        bins = sorted(p.name for p in excel_dir.glob("*.bin"))
        if not bins:
            raise PackError("compiler produced no .bin files")

        # Step 4b: Stage optional Legbreak art zip (chars/WK, COFs, UI, items, animdata/wk.txt) and VFX dirs.
        if art_zip is not None:
            stage_art_zip(art_zip, stage)
        if vfx_dirs:
            stage_vfx_dirs(vfx_dirs, stage)

        # Step 5: Quarantine scan on staging folder.
        quarantine_script = REPO_ROOT / "tools" / "check-quarantine.py"
        run_cmd([sys.executable, "-B", str(quarantine_script), str(stage)])

        # Step 6: Collect all .txt, .bin, .tbl, .dcc, .dc6, .cof into deterministic warlock_overlay.mpq (no animdata.d2).
        members: dict[str, bytes] = {}
        for root, _, files in os.walk(stage):
            for fname in sorted(files):
                fpath = pathlib.Path(root) / fname
                rel = fpath.relative_to(stage)
                if rel.parts[0] != "data":
                    continue
                if fpath.suffix.lower() not in (".txt", ".bin", ".tbl", ".dcc", ".dc6", ".cof"):
                    continue
                mpq_name = "\\".join(rel.parts)
                members[mpq_name] = fpath.read_bytes()

        mpq_path = out_dir / "warlock_overlay.mpq"
        write_deterministic_mpq(mpq_path, members)

        # Quarantine scan on packed MPQ as well.
        run_cmd([sys.executable, "-B", str(quarantine_script), str(mpq_path)])

        # Step 7: Optionally regenerate median-warlock.map via make_maps.py.
        if update_map is not None:
            base_map = REPO_ROOT / "xplay" / "core" / "maps" / "median.map"
            proc = subprocess.run(
                [
                    sys.executable, "-B", str(TOOLS_DIR / "make_maps.py"),
                    "--warlock", str(base_map), str(native_tables), str(excel_dir),
                    str(PLAN_DIR / "names.json"),
                ],
                capture_output=True, text=True, check=True,
            )
            update_map.write_text(proc.stdout, encoding="utf-8")

        # Write deterministic MANIFEST.json.
        table_manifest = json.loads((stage / "MANIFEST.json").read_text(encoding="utf-8"))
        mpq_sha = sha256_bytes(mpq_path.read_bytes())
        manifest = {
            "archive": mpq_path.name,
            "archive_sha256": mpq_sha,
            "member_count": len(members),
            "bin_count": len(bins),
            "strings": tbl_counts,
            "inputs": table_manifest.get("inputs", {}),
            "members": {name: sha256_bytes(data) for name, data in sorted(members.items())},
        }
        (out_dir / "MANIFEST.json").write_text(json.dumps(manifest, indent=1, sort_keys=True) + "\n", encoding="utf-8")
        return manifest


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--native", type=pathlib.Path, default=os.environ.get("WARLOCK_NATIVE_TABLES"), required=False)
    ap.add_argument("--classic", type=pathlib.Path, default=os.environ.get("WARLOCK_CLASSIC_TABLES"), required=False)
    ap.add_argument("--d2r-strings", type=pathlib.Path, default=os.environ.get("WARLOCK_D2R_STRINGS"), required=False)
    ap.add_argument("--game-dir", type=pathlib.Path, default=os.environ.get("WARLOCK_GAME_DIR"), required=False)
    ap.add_argument("--compile-bin", type=pathlib.Path, required=True, help="path to d2_warlock_compile_test binary")
    ap.add_argument("--out", type=pathlib.Path, required=True, help="output directory for warlock_overlay.mpq and MANIFEST.json")
    ap.add_argument("--update-map", type=pathlib.Path, default=None, help="optional path to write regenerated median-warlock.map")
    ap.add_argument("--vfx-dir", type=pathlib.Path, action="append", default=[], help="optional directory of .dcc/.dc6 VFX assets to stage into data/global/{missiles,overlays}/...")
    ap.add_argument("--art-zip", type=pathlib.Path, default=None, help="optional Legbreak art zip (chars/WK, COFs, UI, items, animdata/wk.txt)")
    args = ap.parse_args(argv)
    for flag, val in (("--native", args.native), ("--classic", args.classic),
                      ("--d2r-strings", args.d2r_strings), ("--game-dir", args.game_dir)):
        if not val:
            ap.error(f"{flag} is required (or set the corresponding WARLOCK_* env var)")
    try:
        manifest = pack_overlay(args.native, args.classic, args.d2r_strings, args.game_dir,
                                args.compile_bin, args.out, args.update_map, args.vfx_dir, args.art_zip)
    except (PackError, OSError, subprocess.CalledProcessError) as e:
        print(f"ERROR: {e}", file=sys.stderr)
        return 1
    print(f"PACKED {args.out / 'warlock_overlay.mpq'} ({manifest['member_count']} members, {manifest['bin_count']} .bins)")
    print(f"SHA256 {manifest['archive_sha256']}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
