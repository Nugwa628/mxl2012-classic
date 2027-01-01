#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Validate Classic Warlock animation, COF, DCC and animdata.d2 invariants (SPEC 2.10).

Checks:
  - Data overlay MPQ never contains animdata.d2 (T24).
  - Player cast animations (SC across the 8 weapon classes that have one) for NE against the game archives
    and for WK against the optional dev art archive: animdata.d2 record == COF == every layer's DCC
    (frames and directions), action frame exists, and Warlock sequences 24-26 (clamped to 15) stay in bounds.
  - Summon tokens GM (wargoatman, 2hs), BH (warbighead, hth), 45 (warputriddefiler, hth): every mode
    enabled in monstats2 has a COF, matching animdata.d2 record, and valid layer DCCs.
  - New missile and overlay rows: every CelFile / Filename DCC opens and matches NumDirections / AnimLen / Frames.
"""
import argparse
import ctypes
import os
import pathlib
import re
import struct
import sys
import zlib

COMPONENTS = ("HD", "TR", "LG", "RA", "LA", "RH", "LH", "SH", "S1", "S2", "S3", "S4", "S5", "S6", "S7", "S8")
WCLASSES = ("HTH", "BOW", "1HS", "1HT", "STF", "2HS", "2HT", "XBW", "1JS", "1JT", "1SS", "1ST", "HT1", "HT2")
CAST_WCLASSES = ("HTH", "BOW", "1HS", "1HT", "STF", "2HS", "2HT", "XBW")
MON_MODES = ("DT", "NU", "WL", "GH", "A1", "A2", "BL", "SC", "S1", "S2", "S3", "S4", "DD", "RN")
SUMMONS = (("wargoatman", "GM", "2HS"), ("warbighead", "BH", "HTH"), ("warputriddefiler", "45", "HTH"))
ANIM_PATH = r"data\global\animdata.d2"
WK_ANIM_TXT_PATH = r"data\global\animdata\wk.txt"
WARLOCK_MAX_SEQ_FRAME = 15
DCC_SIGNATURE = 0x74


class AnimError(Exception):
    pass


# --- Pure-Python MPQ v1 reader (uncompressed + zlib; fallback when StormLib is not loaded) ---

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


def _mpq_decrypt(data: bytes, key: int) -> list[int]:
    seed = 0xEEEEEEEE
    out = []
    for i in range(0, len(data) - (len(data) % 4), 4):
        seed = (seed + _CRYPT[0x400 + (key & 0xFF)]) & 0xFFFFFFFF
        val = (struct.unpack_from("<I", data, i)[0] ^ ((key + seed) & 0xFFFFFFFF)) & 0xFFFFFFFF
        out.append(val)
        key = (((((~key) & 0xFFFFFFFF) << 21) + 0x11111111) & 0xFFFFFFFF) | (key >> 11)
        seed = (val + seed + ((seed << 5) & 0xFFFFFFFF) + 3) & 0xFFFFFFFF
    return out


class PureMpqReader:
    """Minimal MPQ v1 reader for uncompressed and zlib-compressed archives."""

    def __init__(self, path: pathlib.Path):
        self.path = path
        self.data = path.read_bytes()
        if len(self.data) < 32 or self.data[:4] != b"MPQ\x1a":
            raise AnimError(f"{path}: not an MPQ archive")
        _, _, _, _, self.sector_shift, hash_pos, block_pos, self.hash_size, block_count = struct.unpack_from(
            "<4sIIHHIIII", self.data, 0
        )
        self.sector_size = 512 << self.sector_shift
        hw = _mpq_decrypt(self.data[hash_pos:hash_pos + self.hash_size * 16], _mpq_hash("(hash table)", 3))
        bw = _mpq_decrypt(self.data[block_pos:block_pos + block_count * 16], _mpq_hash("(block table)", 3))
        self.hashes = [tuple(hw[i:i + 4]) for i in range(0, len(hw), 4)]
        self.blocks = [tuple(bw[i:i + 4]) for i in range(0, len(bw), 4)]

    def _find_block(self, name: str):
        norm = name.replace("/", "\\")
        mask = self.hash_size - 1
        slot = _mpq_hash(norm, 0) & mask
        h1, h2 = _mpq_hash(norm, 1), _mpq_hash(norm, 2)
        for _ in range(self.hash_size):
            a, b, _, bidx = self.hashes[slot]
            if bidx == 0xFFFFFFFF:
                return None
            if bidx != 0xFFFFFFFE and a == h1 and b == h2:
                return self.blocks[bidx]
            slot = (slot + 1) & mask
        return None

    def has_file(self, name: str) -> bool:
        return self._find_block(name) is not None

    def read_file(self, name: str) -> bytes | None:
        blk = self._find_block(name)
        if blk is None:
            return None
        pos, comp_size, raw_size, flags = blk
        if raw_size == 0:
            return b""
        if flags & 0x00010000:
            raise AnimError(f"{self.path}!{name}: encrypted MPQ entry requires StormLib")
        chunk = self.data[pos:pos + comp_size]
        if not (flags & 0x00000200):
            return chunk[:raw_size]
        n_sec = (raw_size + self.sector_size - 1) // self.sector_size
        offs = struct.unpack_from(f"<{n_sec + 1}I", chunk, 0)
        out = bytearray()
        for i in range(n_sec):
            sec = chunk[offs[i]:offs[i + 1]]
            want = min(self.sector_size, raw_size - len(out))
            if len(sec) == want:
                out.extend(sec)
            elif sec[0] == 0x02:
                out.extend(zlib.decompress(sec[1:]))
            else:
                raise AnimError(f"{self.path}!{name}: compression 0x{sec[0]:02x} requires StormLib")
        return bytes(out)

    def list_files(self) -> list[str]:
        lf = self.read_file("(listfile)")
        if not lf:
            return []
        return [line.strip() for line in lf.decode("latin-1").splitlines() if line.strip()]

    def close(self) -> None:
        pass


class StormMpqReader:
    """MPQ reader backed by StormLib shared library (handles PKWARE/Huffman in Blizzard MPQs)."""

    def __init__(self, lib: ctypes.CDLL, path: pathlib.Path):
        self.lib = lib
        self.path = path
        self.handle = ctypes.c_void_p()
        if not lib.SFileOpenArchive(str(path).encode(), 0, 0x100, ctypes.byref(self.handle)):
            raise AnimError(f"StormLib cannot open {path}")

    def has_file(self, name: str) -> bool:
        return bool(self.lib.SFileHasFile(self.handle, name.replace("/", "\\").encode()))

    def read_file(self, name: str) -> bytes | None:
        fh = ctypes.c_void_p()
        if not self.lib.SFileOpenFileEx(self.handle, name.replace("/", "\\").encode(), 0, ctypes.byref(fh)):
            return None
        try:
            size = self.lib.SFileGetFileSize(fh, None)
            buf = ctypes.create_string_buffer(size)
            got = ctypes.c_uint32()
            if size and not self.lib.SFileReadFile(fh, buf, size, ctypes.byref(got), None):
                raise AnimError(f"StormLib cannot read {self.path}!{name}")
            return buf.raw[:size]
        finally:
            self.lib.SFileCloseFile(fh)

    def list_files(self) -> list[str]:
        lf = self.read_file("(listfile)")
        if not lf:
            return []
        return [line.strip() for line in lf.decode("latin-1").splitlines() if line.strip()]

    def close(self) -> None:
        if self.handle:
            self.lib.SFileCloseArchive(self.handle)
            self.handle = ctypes.c_void_p()


def load_stormlib(path_hint: str | None = None) -> ctypes.CDLL | None:
    candidates = []
    if path_hint:
        candidates.append(path_hint)
    env_path = os.environ.get("WARLOCK_STORMLIB")
    if env_path:
        candidates.append(env_path)
    candidates.extend(["libstorm.so", "libstorm.so.9"])
    for cand in candidates:
        try:
            lib = ctypes.CDLL(cand)
            lib.SFileOpenArchive.argtypes = [ctypes.c_char_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.POINTER(ctypes.c_void_p)]
            lib.SFileOpenArchive.restype = ctypes.c_bool
            lib.SFileCloseArchive.argtypes = [ctypes.c_void_p]
            lib.SFileHasFile.argtypes = [ctypes.c_void_p, ctypes.c_char_p]
            lib.SFileHasFile.restype = ctypes.c_bool
            lib.SFileOpenFileEx.argtypes = [ctypes.c_void_p, ctypes.c_char_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_void_p)]
            lib.SFileOpenFileEx.restype = ctypes.c_bool
            lib.SFileGetFileSize.argtypes = [ctypes.c_void_p, ctypes.POINTER(ctypes.c_uint32)]
            lib.SFileGetFileSize.restype = ctypes.c_uint32
            lib.SFileReadFile.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_uint32, ctypes.POINTER(ctypes.c_uint32), ctypes.c_void_p]
            lib.SFileReadFile.restype = ctypes.c_bool
            lib.SFileCloseFile.argtypes = [ctypes.c_void_p]
            return lib
        except OSError:
            continue
    return None


class DirReader:
    """Case-insensitive directory reader for tests or extracted trees."""

    def __init__(self, root: pathlib.Path):
        self.root = root
        self.index: dict[str, pathlib.Path] = {}
        for r, _, files in os.walk(root):
            for f in files:
                p = pathlib.Path(r) / f
                rel = "\\".join(p.relative_to(root).parts).lower()
                self.index[rel] = p

    def has_file(self, name: str) -> bool:
        return name.replace("/", "\\").lower() in self.index

    def read_file(self, name: str) -> bytes | None:
        p = self.index.get(name.replace("/", "\\").lower())
        return p.read_bytes() if p else None

    def list_files(self) -> list[str]:
        return sorted(self.index.keys())

    def close(self) -> None:
        pass


class ArchiveStack:
    """Priority-ordered archive stack (highest priority first)."""

    def __init__(self, readers: list):
        self.readers = readers

    def has_file(self, name: str) -> bool:
        return any(r.has_file(name) for r in self.readers)

    def read_file(self, name: str) -> bytes | None:
        for r in self.readers:
            data = r.read_file(name)
            if data is not None:
                return data
        return None

    def list_files(self) -> list[str]:
        seen = {}
        for r in self.readers:
            for name in r.list_files():
                seen.setdefault(name.lower(), name)
        return sorted(seen.values())

    def close(self) -> None:
        for r in self.readers:
            r.close()


def open_source(path: pathlib.Path, storm: ctypes.CDLL | None = None):
    if path.is_dir():
        return DirReader(path)
    if storm is not None:
        return StormMpqReader(storm, path)
    return PureMpqReader(path)


# --- Binary format parsers: COF, DCC, animdata.d2 ---

def parse_cof(data: bytes, label: str = "COF") -> tuple[int, int, list[tuple[str, str]], bytes]:
    """-> (frames_per_dir, directions, [(component, wclass)], event_bytes)."""
    if len(data) < 28:
        raise AnimError(f"{label}: truncated COF header ({len(data)} bytes)")
    layers, frames, dirs = data[0], data[1], data[2]
    expected = 28 + 9 * layers + frames + dirs * frames * layers
    if len(data) != expected:
        raise AnimError(f"{label}: COF size {len(data)} != expected {expected}")
    layer_list = []
    for i in range(layers):
        off = 28 + 9 * i
        comp_idx = data[off]
        if comp_idx >= len(COMPONENTS):
            raise AnimError(f"{label}: bad component index {comp_idx}")
        wclass = data[off + 5:off + 9].split(b"\0")[0].decode("ascii", errors="replace").upper()
        layer_list.append((COMPONENTS[comp_idx], wclass))
    events = data[28 + 9 * layers:28 + 9 * layers + frames]
    return frames, dirs, layer_list, events


def parse_dcc_header(data: bytes, label: str = "DCC") -> tuple[int, int]:
    """-> (directions, frames_per_dir), validating header and direction offset table."""
    if len(data) < 15:
        raise AnimError(f"{label}: truncated DCC header ({len(data)} bytes)")
    if data[0] != DCC_SIGNATURE:
        raise AnimError(f"{label}: bad DCC signature 0x{data[0]:02x}")
    dirs = data[2]
    fpd = struct.unpack_from("<I", data, 3)[0]
    if dirs == 0 or fpd == 0:
        raise AnimError(f"{label}: invalid DCC dirs={dirs} frames={fpd}")
    if len(data) < 15 + 4 * dirs:
        raise AnimError(f"{label}: truncated DCC direction offset table")
    offs = struct.unpack_from(f"<{dirs}I", data, 15)
    for d, off in enumerate(offs):
        if off >= len(data):
            raise AnimError(f"{label}: direction {d} offset {off} out of bounds ({len(data)})")
    return dirs, fpd


def parse_animdata(data: bytes) -> dict[str, tuple[int, int, int, bytes]]:
    """-> {UPPER_NAME: (bucket_index, frames, speed, events_144)}."""
    off = 0
    out: dict[str, tuple[int, int, int, bytes]] = {}
    for bucket in range(256):
        if off + 4 > len(data):
            raise AnimError("animdata.d2: truncated bucket count")
        count = struct.unpack_from("<I", data, off)[0]
        off += 4
        if off + 160 * count > len(data):
            raise AnimError(f"animdata.d2: truncated bucket {bucket}")
        for i in range(count):
            rec = data[off + 160 * i:off + 160 * (i + 1)]
            name = rec[:8].split(b"\0")[0].decode("latin-1").upper()
            frames, speed = struct.unpack_from("<II", rec, 8)
            events = rec[16:160]
            out[name] = (bucket, frames, speed, events)
        off += 160 * count
    if off != len(data):
        raise AnimError(f"animdata.d2: trailing bytes ({len(data) - off})")
    return out


def parse_wk_animdata_txt(data: bytes) -> dict[str, tuple[int, int, int, bytes]]:
    """Parse data\\global\\animdata\\wk.txt -> {UPPER_NAME: (bucket_index, frames, speed, events_144)}."""
    lines = [line.split("\t") for line in data.decode("ascii").splitlines() if line.strip()]
    if not lines or lines[0][0] != "CofName":
        raise AnimError("animdata/wk.txt: missing CofName header")
    out: dict[str, tuple[int, int, int, bytes]] = {}
    for row in lines[1:]:
        if len(row) != 147:
            raise AnimError(f"animdata/wk.txt: expected 147 columns, got {len(row)} in {row[0]!r}")
        name = row[0].upper()
        frames = int(row[1])
        speed = int(row[2])
        events = bytes(int(x) for x in row[3:])
        bucket = sum(name.encode("ascii")) & 0xFF
        out[name] = (bucket, frames, speed, events)
    return out


# --- Validation routines ---

def check_overlay_no_animdata(overlay_reader) -> list[str]:
    if overlay_reader.has_file(ANIM_PATH):
        return [f"data overlay must not contain {ANIM_PATH} (SPEC 2.10 / T24)"]
    return []


def check_player_cast_anims(
    stack: ArchiveStack,
    token: str,
    dcc_names: list[str],
    wclasses: tuple[str, ...] = CAST_WCLASSES,
    max_seq_frame: int = WARLOCK_MAX_SEQ_FRAME,
) -> list[str]:
    """Validate SC cast COF, animdata.d2 record, layer DCCs, action frame, and sequence bounds."""
    errors = []
    raw_anim = stack.read_file(ANIM_PATH)
    if raw_anim is None:
        return [f"{token}: missing {ANIM_PATH}"]
    try:
        anim = parse_animdata(raw_anim)
        if token.upper() == "WK":
            raw_wk_txt = stack.read_file(WK_ANIM_TXT_PATH)
            if raw_wk_txt is not None:
                anim.update(parse_wk_animdata_txt(raw_wk_txt))
    except AnimError as e:
        return [str(e)]

    tok_low = token.lower()
    dcc_idx: dict[tuple[str, str, str], list[str]] = {}
    pat = re.compile(rf"^{re.escape(tok_low)}(..)(...)(..)(...)\.dcc$")
    for name in dcc_names:
        base = name.replace("/", "\\").rsplit("\\", 1)[-1].lower()
        m = pat.match(base)
        if m:
            dcc_idx.setdefault((m[1].upper(), m[3].upper(), m[4].upper()), []).append(name)

    for wc in wclasses:
        cof_path = rf"data\global\chars\{token}\COF\{token}SC{wc}.cof"
        raw_cof = stack.read_file(cof_path)
        if raw_cof is None:
            errors.append(f"{token}SC{wc}: missing COF {cof_path}")
            continue
        try:
            frames, dirs, layers, events = parse_cof(raw_cof, f"{token}SC{wc}")
        except AnimError as e:
            errors.append(str(e))
            continue

        key = f"{token}SC{wc}"
        rec = anim.get(key)
        if rec is None:
            errors.append(f"{key}: missing animdata.d2 record")
        else:
            bucket, a_frames, speed, a_events = rec
            want_bucket = sum(key.encode("ascii")) & 0xFF
            if bucket != want_bucket:
                errors.append(f"{key}: animdata bucket {bucket} != expected {want_bucket}")
            if a_frames != frames:
                errors.append(f"{key}: animdata frames {a_frames} != COF frames {frames}")
            if speed == 0:
                errors.append(f"{key}: animdata speed is 0")
            if a_events[:frames] != events:
                errors.append(f"{key}: animdata event bytes disagree with COF")
            if not any(b != 0 for b in events):
                errors.append(f"{key}: no action frame event in SC animation")

        if max_seq_frame >= frames:
            errors.append(f"{key}: sequence frame {max_seq_frame} outside frame count {frames}")

        for comp, lw in layers:
            for dpath in dcc_idx.get((comp, "SC", lw), []):
                raw_dcc = stack.read_file(dpath)
                if raw_dcc is None:
                    errors.append(f"{key}: unreadable DCC {dpath}")
                    continue
                try:
                    d_dirs, d_fpd = parse_dcc_header(raw_dcc, dpath)
                except AnimError as e:
                    errors.append(str(e))
                    continue
                if d_fpd != frames:
                    errors.append(f"{key}: {dpath} has {d_fpd} frames, COF has {frames}")
                if d_dirs != dirs:
                    errors.append(f"{key}: {dpath} has {d_dirs} dirs, COF has {dirs}")
    return errors


WK_S3_LIVING_MODES = ("A1", "A2", "BL", "GH", "KK", "NU", "RN", "S1", "SC", "TH", "TN", "TW", "WL")
WK_S3_WCLASSES = ("HTH", "1HS", "1HT", "2HS", "2HT", "STF")
WK_S3_TOKENS = ("wa1", "wa2", "wa3", "wa4", "wa5")


def check_wk_s3_anims(stack: ArchiveStack) -> list[str]:
    """Validate that every living grimoire-capable WK COF declares S3 and all 5 wa1..5 S3 DCCs match frames/dirs."""
    errors = []
    for mode in WK_S3_LIVING_MODES:
        for wc in WK_S3_WCLASSES:
            if mode == "TH" and wc in ("2HS", "2HT", "STF"):
                continue
            cof_path = rf"data\global\chars\WK\COF\WK{mode}{wc}.cof"
            raw_cof = stack.read_file(cof_path)
            if raw_cof is None:
                errors.append(f"WK{mode}{wc}: missing COF {cof_path}")
                continue
            try:
                frames, dirs, layers, _ = parse_cof(raw_cof, f"WK{mode}{wc}")
            except AnimError as e:
                errors.append(str(e))
                continue
            s3_layers = [lw for comp, lw in layers if comp == "S3"]
            if not s3_layers:
                errors.append(f"WK{mode}{wc}: COF missing S3 layer")
                continue
            lw = s3_layers[0]
            for tok in WK_S3_TOKENS:
                dpath = rf"data\global\chars\WK\S3\wks3{tok}{mode.lower()}{lw.lower()}.dcc"
                raw_dcc = stack.read_file(dpath)
                if raw_dcc is None:
                    errors.append(f"WK{mode}{wc}: missing S3 DCC {dpath}")
                    continue
                try:
                    d_dirs, d_fpd = parse_dcc_header(raw_dcc, dpath)
                except AnimError as e:
                    errors.append(str(e))
                    continue
                if d_fpd != frames:
                    errors.append(f"WK{mode}{wc}: {dpath} has {d_fpd} frames, COF has {frames}")
                if d_dirs != dirs:
                    errors.append(f"WK{mode}{wc}: {dpath} has {d_dirs} dirs, COF has {dirs}")
    return errors


def _parse_tsv(data: bytes) -> tuple[list[str], list[list[str]]]:
    lines = data.decode("latin-1").splitlines()
    if not lines:
        return [], []
    header = lines[0].split("\t")
    rows = [line.split("\t") for line in lines[1:] if line and line.split("\t")[0].lower() != "expansion"]
    return header, rows


def check_summons(stack: ArchiveStack, monstats2_bytes: bytes) -> list[str]:
    errors = []
    raw_anim = stack.read_file(ANIM_PATH)
    if raw_anim is None:
        return [f"summons: missing {ANIM_PATH}"]
    try:
        anim = parse_animdata(raw_anim)
    except AnimError as e:
        return [str(e)]

    header, rows = _parse_tsv(monstats2_bytes)
    col = {h.lower(): i for i, h in enumerate(header)}
    by_id = {r[0].lower(): r for r in rows}

    def get(row, name):
        idx = col.get(name.lower())
        return row[idx] if idx is not None and idx < len(row) else ""

    for mon_id, token, wclass in SUMMONS:
        row = by_id.get(mon_id)
        if row is None:
            errors.append(f"monstats2: missing summon row {mon_id}")
            continue
        enabled_modes = [m for m in MON_MODES if get(row, f"m{m}") == "1"]
        if not enabled_modes:
            errors.append(f"monstats2[{mon_id}]: no modes enabled")
            continue
        for mode in enabled_modes:
            wc_used = wclass
            cof_path = rf"data\global\monsters\{token}\COF\{token}{mode}{wc_used}.cof"
            raw_cof = stack.read_file(cof_path)
            if raw_cof is None and wc_used != "HTH":
                wc_used = "HTH"
                cof_path = rf"data\global\monsters\{token}\COF\{token}{mode}{wc_used}.cof"
                raw_cof = stack.read_file(cof_path)
            if raw_cof is None:
                errors.append(f"summon {mon_id} ({token}): missing COF {cof_path}")
                continue
            try:
                frames, dirs, layers, _ = parse_cof(raw_cof, f"{token}{mode}{wc_used}")
            except AnimError as e:
                errors.append(str(e))
                continue
            key = f"{token}{mode}{wc_used}".upper()
            rec = anim.get(key)
            if rec is None:
                errors.append(f"summon {mon_id}: missing animdata.d2 record {key}")
            elif rec[1] != frames:
                errors.append(f"summon {mon_id}: {key} animdata frames {rec[1]} != COF {frames}")
            # Verify at least one variant DCC opens with matching frames/dirs per layer.
            for comp, lw in layers:
                var_col = get(row, f"{comp.lower()}v")
                variants = [v.strip() for v in var_col.strip('"').split(",") if v.strip()] or ["lit"]
                found_layer = False
                for var in variants:
                    dpath = rf"data\global\monsters\{token}\{comp}\{token}{comp}{var}{mode}{lw}.dcc"
                    raw_dcc = stack.read_file(dpath)
                    if raw_dcc is None:
                        continue
                    found_layer = True
                    try:
                        d_dirs, d_fpd = parse_dcc_header(raw_dcc, dpath)
                    except AnimError as e:
                        errors.append(str(e))
                        continue
                    if d_fpd != frames:
                        errors.append(f"summon {mon_id}: {dpath} has {d_fpd} frames, COF has {frames}")
                    if d_dirs != dirs:
                        errors.append(f"summon {mon_id}: {dpath} has {d_dirs} dirs, COF has {dirs}")
                if not found_layer:
                    errors.append(f"summon {mon_id}: no DCC found for {token} {comp} {mode} {lw}")
    return errors


def _parse_tiles_count(val: str) -> int:
    text = val.strip()
    if not text:
        return 0
    m = re.fullmatch(r"(\d+)(?:[xX](\d+))?", text)
    if not m:
        return 0
    return int(m[1]) * int(m[2]) if m[2] is not None else int(m[1])


def check_missiles_and_overlays(
    stack: ArchiveStack,
    missiles_bytes: bytes,
    overlay_bytes: bytes,
    first_missile_row: int = 2665,
    first_overlay_row: int = 524,
    missilesx_bytes: bytes | None = None,
) -> list[str]:
    errors = []

    tiles_by_row: dict[int, int] = {}
    if missilesx_bytes is not None:
        mx_hdr, mx_rows = _parse_tsv(missilesx_bytes)
        mx_col = {h.lower(): i for i, h in enumerate(mx_hdr)}
        if "tiles" in mx_col:
            ti = mx_col["tiles"]
            for idx, row in enumerate(mx_rows):
                if ti < len(row) and row[ti].strip():
                    tiles_by_row[idx] = _parse_tiles_count(row[ti])

    m_hdr, m_rows = _parse_tsv(missiles_bytes)
    m_col = {h.lower(): i for i, h in enumerate(m_hdr)}
    for idx, row in enumerate(m_rows[first_missile_row:], start=first_missile_row):
        cel = row[m_col["celfile"]] if m_col["celfile"] < len(row) else ""
        if not cel or cel.lower() == "null":
            continue
        anim_len = int(row[m_col["animlen"]] or 0)
        num_dirs = int(row[m_col["numdirections"]] or 0)
        n_tiles = tiles_by_row.get(idx, 0)
        cel_names = [f"{cel}_t{t}" for t in range(n_tiles)] if n_tiles > 1 else [cel]
        for cname in cel_names:
            dpath = rf"data\global\missiles\{cname}.dcc"
            raw = stack.read_file(dpath)
            if raw is None:
                errors.append(f"missiles[{idx}] ({row[0]}): missing {dpath}")
                continue
            try:
                d_dirs, d_fpd = parse_dcc_header(raw, dpath)
            except AnimError as e:
                errors.append(str(e))
                continue
            if num_dirs and d_dirs != num_dirs:
                errors.append(f"missiles[{idx}] ({row[0]}): {dpath} dirs {d_dirs} != NumDirections {num_dirs}")
            if anim_len and d_fpd < anim_len:
                errors.append(f"missiles[{idx}] ({row[0]}): {dpath} frames {d_fpd} < AnimLen {anim_len}")

    o_hdr, o_rows = _parse_tsv(overlay_bytes)
    o_col = {h.lower(): i for i, h in enumerate(o_hdr)}
    for idx, row in enumerate(o_rows[first_overlay_row:], start=first_overlay_row):
        fname = row[o_col["filename"]] if o_col["filename"] < len(row) else ""
        if not fname or fname.lower() == "null":
            continue
        frames_wanted = int(row[o_col["frames"]] or 0)
        dpath = rf"data\global\overlays\{fname}.dcc"
        raw = stack.read_file(dpath)
        if raw is None:
            errors.append(f"overlay[{idx}] ({row[0]}): missing {dpath}")
            continue
        try:
            _, d_fpd = parse_dcc_header(raw, dpath)
        except AnimError as e:
            errors.append(str(e))
            continue
        if frames_wanted and d_fpd < frames_wanted:
            errors.append(f"overlay[{idx}] ({row[0]}): {dpath} frames {d_fpd} < Frames {frames_wanted}")

    return errors


def open_game_stack(game_dir: pathlib.Path, storm: ctypes.CDLL | None) -> ArchiveStack:
    order = ("patch_d2.mpq", "d2exp.mpq", "d2char.mpq", "d2data.mpq")
    by_low = {p.name.lower(): p for p in game_dir.iterdir() if p.is_file() or p.is_symlink()}
    readers = [open_source(by_low[name], storm) for name in order if name in by_low]
    if not readers:
        raise AnimError(f"no game MPQs found in {game_dir}")
    return ArchiveStack(readers)


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--game-dir", type=pathlib.Path, default=os.environ.get("WARLOCK_GAME_DIR"))
    ap.add_argument("--overlay-mpq", type=pathlib.Path, default=os.environ.get("WARLOCK_OVERLAY_MPQ"))
    ap.add_argument("--dev-mpq", type=pathlib.Path, default=os.environ.get("WARLOCK_DEV_MPQ"))
    ap.add_argument("--stormlib", type=str, default=os.environ.get("WARLOCK_STORMLIB"))
    args = ap.parse_args(argv)

    if not args.game_dir or not args.game_dir.is_dir():
        print("NOT RUN: game files not provided (--game-dir / WARLOCK_GAME_DIR)")
        return 0

    storm = load_stormlib(args.stormlib)
    errors = []
    game = open_game_stack(args.game_dir, storm)
    overlay = None
    dev = None
    try:
        errors.extend(check_player_cast_anims(game, "NE", game.list_files()))

        if args.dev_mpq and args.dev_mpq.exists():
            dev = open_source(args.dev_mpq, storm)
            wk_stack = ArchiveStack([dev, *game.readers])
            errors.extend(check_player_cast_anims(wk_stack, "WK", dev.list_files()))

        if args.overlay_mpq and args.overlay_mpq.exists():
            overlay = open_source(args.overlay_mpq, storm)
            errors.extend(check_overlay_no_animdata(overlay))
            full_stack = ArchiveStack([overlay, *game.readers])
            if not dev and overlay.has_file(r"data\global\chars\WK\COF\WKNUHTH.cof"):
                errors.extend(check_player_cast_anims(full_stack, "WK", overlay.list_files()))
                if overlay.has_file(r"data\global\chars\WK\S3\wks3wa1nuhth.dcc"):
                    errors.extend(check_wk_s3_anims(full_stack))
            monstats2 = overlay.read_file(r"data\global\excel\monstats2.txt")
            missiles = overlay.read_file(r"data\global\excel\missiles.txt")
            missilesx = overlay.read_file(r"data\global\excel\missilesx.txt")
            overlays = overlay.read_file(r"data\global\excel\overlay.txt")
            if monstats2 is None or missiles is None or overlays is None:
                errors.append("overlay MPQ is missing monstats2.txt, missiles.txt, or overlay.txt")
            else:
                errors.extend(check_summons(full_stack, monstats2))
                errors.extend(check_missiles_and_overlays(full_stack, missiles, overlays, missilesx_bytes=missilesx))
    finally:
        if dev:
            dev.close()
        if overlay:
            overlay.close()
        game.close()

    if errors:
        for e in errors:
            print(f"FAIL: {e}", file=sys.stderr)
        print(f"FAILED: {len(errors)} animation error(s)", file=sys.stderr)
        return 1
    print("PASS: all Warlock animation, COF, DCC, summon, missile, and overlay checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
