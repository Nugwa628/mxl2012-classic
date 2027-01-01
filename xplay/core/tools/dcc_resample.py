#!/usr/bin/env python3
# SPDX-License-Identifier: AGPL-3.0-or-later
"""Pure-Python DCC v6 decoder, lossless frame-count resampler, and encoder for WK S3 grimoires."""
import struct

SIGNATURE = 0x74
VERSION = 6
BITS = (0, 1, 2, 4, 6, 8, 10, 12, 14, 16, 20, 24, 26, 28, 30, 32)


class BitReader:
    def __init__(self, data: bytes, pos: int = 0, end: int | None = None):
        self.data = data
        self.pos = pos
        self.end = len(data) * 8 if end is None else end

    def take(self, n: int) -> "BitReader":
        if self.pos + n > self.end:
            raise ValueError("DCC stream extends past data")
        sub = BitReader(self.data, self.pos, self.pos + n)
        self.pos += n
        return sub

    def read(self, n: int) -> int:
        if n == 0:
            return 0
        if self.pos + n > self.end:
            raise ValueError("DCC bit stream ended early")
        byte, shift = divmod(self.pos, 8)
        v = int.from_bytes(self.data[byte:byte + (shift + n + 7) // 8], "little")
        self.pos += n
        return (v >> shift) & ((1 << n) - 1)

    def read_signed(self, n: int) -> int:
        v = self.read(n)
        if n in (0, 32):
            return v - (1 << 32) if n == 32 and v >> 31 else v
        return (v ^ (1 << (n - 1))) - (1 << (n - 1))

    def remaining(self) -> int:
        return self.end - self.pos


class BitWriter:
    def __init__(self):
        self.buf = bytearray()
        self.cur = 0
        self.nbits = 0
        self.total_bits = 0

    def write(self, val: int, n: int) -> None:
        if n == 0:
            return
        val &= (1 << n) - 1
        self.cur |= val << self.nbits
        self.nbits += n
        self.total_bits += n
        while self.nbits >= 8:
            self.buf.append(self.cur & 0xFF)
            self.cur >>= 8
            self.nbits -= 8

    def write_signed(self, val: int, n: int) -> None:
        if n == 0:
            return
        if val < 0:
            val += 1 << n
        self.write(val, n)

    def write_bits(self, other: "BitWriter") -> None:
        for b in other.buf:
            self.write(b, 8)
        if other.nbits:
            self.write(other.cur, other.nbits)

    def to_bytes(self) -> bytes:
        out = bytearray(self.buf)
        if self.nbits:
            out.append(self.cur & 0xFF)
        return bytes(out)


def _axis_cells(offset: int, length: int) -> list[int]:
    first = 4 - offset % 4
    if length <= first + 1:
        return [length]
    rem = length - first
    r = rem % 4
    if r == 0:
        return [first] + [4] * (rem // 4)
    if r == 1:
        return [first] + [4] * (rem // 4 - 1) + [5]
    return [first] + [4] * (rem // 4) + [r]


def _bits_code_unsigned(max_val: int) -> int:
    for idx, width in enumerate(BITS):
        if width == 0:
            if max_val == 0:
                return idx
        elif max_val < (1 << width):
            return idx
    raise ValueError(f"unsigned value {max_val} out of DCC range")


def _bits_code_signed(vals: list[int]) -> int:
    if all(v == 0 for v in vals):
        return 0
    lo, hi = min(vals), max(vals)
    for idx, width in enumerate(BITS):
        if width == 0:
            continue
        half = 1 << (width - 1)
        if -half <= lo and hi < half:
            return idx
    raise ValueError(f"signed range [{lo}, {hi}] out of DCC range")


def _decode_direction(data: bytes, frame_count: int) -> tuple[int, int, list[tuple[int, int, int, int, bytes]]]:
    b = BitReader(data)
    b.read(32)
    flags = b.read(2)
    code = [BITS[b.read(4)] for _ in range(7)]
    heads = []
    for _ in range(frame_count):
        heads.append(dict(
            var0=b.read(code[0]), w=b.read(code[1]), h=b.read(code[2]),
            x=b.read_signed(code[3]), y=b.read_signed(code[4]),
            optional=b.read(code[5]), coded=b.read(code[6]), bottom_up=b.read(1),
        ))
    if any(h["optional"] for h in heads):
        b.pos = (b.pos + 7) // 8 * 8
        b.pos += 8 * sum(h["optional"] for h in heads)
    equal_size = b.read(20) if flags & 2 else 0
    mask_size = b.read(20)
    enc_size = raw_size = 0
    if flags & 1:
        enc_size, raw_size = b.read(20), b.read(20)
    values = [i for i in range(256) if b.read(1)]
    equal, mask, enc, raw = b.take(equal_size), b.take(mask_size), b.take(enc_size), b.take(raw_size)
    pcd = b.take(b.remaining())

    boxes = []
    for h in heads:
        if h["w"] == 0 or h["h"] == 0:
            raise ValueError("DCC frame has zero dimension")
        y = h["y"] if h["bottom_up"] else h["y"] - h["h"] + 1
        boxes.append((h["x"], y, h["w"], h["h"]))
    dx0 = min(x for x, _, _, _ in boxes)
    dy0 = min(y for _, y, _, _ in boxes)
    dw = max(x + w for x, _, w, _ in boxes) - dx0
    dh = max(y + h for _, y, _, h in boxes) - dy0
    cw = (dw + 3) // 4
    ch = (dh + 3) // 4

    layouts = []
    for x, y, w, h in boxes:
        fx, fy = x - dx0, y - dy0
        cells, cy = [], fy
        for j, hh in enumerate(_axis_cells(fy, h)):
            cx = fx
            for i, ww in enumerate(_axis_cells(fx, w)):
                cells.append((cx, cy, ww, hh, (fy // 4 + j) * cw + fx // 4 + i))
                cx += ww
            cy += hh
        layouts.append(cells)

    popcount = [bin(i).count("1") for i in range(16)]
    latest: list[tuple[int, int, int, int] | None] = [None] * (cw * ch)
    queue: dict[tuple[int, int], tuple[int, int, int, int]] = {}
    for f, cells in enumerate(layouts):
        for ci, (_, _, _, _, dcell) in enumerate(cells):
            prev = latest[dcell]
            if prev is not None:
                if equal_size and equal.read(1):
                    continue
                pm = mask.read(4)
            else:
                pm = 0xF
            n = popcount[pm]
            is_raw = n > 0 and enc_size > 0 and enc.read(1) == 1
            stack, last = [], 0
            for _ in range(n):
                if is_raw:
                    c = raw.read(8)
                else:
                    c = last
                    while True:
                        d = pcd.read(4)
                        c += d
                        if d != 15:
                            break
                    c &= 0xFF
                if c == last:
                    break
                stack.append(c)
                last = c
            old = prev or (0, 0, 0, 0)
            v = []
            for i in range(4):
                if pm & (1 << i):
                    v.append(stack.pop() if stack else 0)
                else:
                    v.append(old[i])
            tv = (v[0], v[1], v[2], v[3])
            latest[dcell] = tv
            queue[(f, ci)] = tv

    buf = bytearray(dw * dh)
    last_rect: list[tuple[int, int, int, int] | None] = [None] * (cw * ch)
    frames = []
    for f, cells in enumerate(layouts):
        bx, by, bw, bh = boxes[f]
        fx0, fy0 = bx - dx0, by - dy0
        out = bytearray(bw * bh)
        for ci, (cx, cy, w, h, dcell) in enumerate(cells):
            v = queue.get((f, ci))
            if v is not None:
                if v[0] == v[1]:
                    fill = bytes([v[0]]) * w
                    for y in range(cy, cy + h):
                        buf[y * dw + cx:y * dw + cx + w] = fill
                else:
                    nb = 1 if v[1] == v[2] else 2
                    for y in range(cy, cy + h):
                        row_off = y * dw + cx
                        for x in range(w):
                            buf[row_off + x] = v[pcd.read(nb)]
            else:
                lr = last_rect[dcell]
                if lr is not None and lr[2] == w and lr[3] == h:
                    lx, ly = lr[0], lr[1]
                    tmp = [bytes(buf[y * dw + lx:y * dw + lx + w]) for y in range(ly, ly + h)]
                    for row_i, y in enumerate(range(cy, cy + h)):
                        buf[y * dw + cx:y * dw + cx + w] = tmp[row_i]
                else:
                    zero = bytes(w)
                    for y in range(cy, cy + h):
                        buf[y * dw + cx:y * dw + cx + w] = zero
            last_rect[dcell] = (cx, cy, w, h)
            for y in range(cy, cy + h):
                dst_off = (y - fy0) * bw + (cx - fx0)
                src_off = y * dw + cx
                out[dst_off:dst_off + w] = bytes(values[p] for p in buf[src_off:src_off + w])
        frames.append((bx, by, bw, bh, bytes(out)))
    return dx0, dy0, frames


def decode_dcc(data: bytes) -> list[tuple[int, int, list[tuple[int, int, int, int, bytes]]]]:
    if len(data) < 15 or data[0] != SIGNATURE:
        raise ValueError("not a DCC file")
    dirs = data[2]
    fpd = struct.unpack_from("<I", data, 3)[0]
    offs = struct.unpack_from(f"<{dirs}I", data, 15)
    out = []
    for d in range(dirs):
        end = offs[d + 1] if d + 1 < dirs else len(data)
        out.append(_decode_direction(data[offs[d]:end], fpd))
    return out


def _pad_frame_origin(frame: tuple[int, int, int, int, bytes], pad_l: int, pad_t: int) -> tuple[int, int, int, int, bytes]:
    if pad_l == 0 and pad_t == 0:
        return frame
    x, y, w, h, pix = frame
    nw, nh = w + pad_l, h + pad_t
    out = bytearray(nw * nh)
    for row in range(h):
        dst = (row + pad_t) * nw + pad_l
        out[dst:dst + w] = pix[row * w:(row + 1) * w]
    return x - pad_l, y - pad_t, nw, nh, bytes(out)


def _rle_coded_size(w: int, h: int, pix: bytes) -> int:
    """Exact byte count produced by D2CMP EncodeRLE for an (w x h) frame."""
    total = 0
    for row in range(h):
        off = row * w
        x = 0
        while x < w:
            start = x
            while x < w and pix[off + x] == 0:
                x += 1
            if x >= w:
                break
            if x > start:
                rem = x - start
                total += (rem + 0x7E) // 0x7F
            start = x
            while x < w and pix[off + x] != 0:
                x += 1
            if x > start:
                rem = x - start
                total += (rem + 0x7E) // 0x7F + rem
        total += 1
    return total


def _encode_direction(frames: list[tuple[int, int, int, int, bytes]], align_x: int, align_y: int) -> tuple[bytes, int]:
    # Pad frame 0 by up to 3 transparent px if needed so decoder's min(x/y) stays mod-4 aligned with source cells.
    raw_dx0 = min(x for x, _, _, _, _ in frames)
    raw_dy0 = min(y for _, y, _, _, _ in frames)
    pad_l = (raw_dx0 - align_x) % 4
    pad_t = (raw_dy0 - align_y) % 4
    if pad_l or pad_t:
        frames = list(frames)
        # Apply left pad to a frame at raw_dx0 and top pad to a frame at raw_dy0 so min(x/y) shifts cleanly.
        for idx, fr in enumerate(frames):
            pl = pad_l if fr[0] == raw_dx0 else 0
            pt = pad_t if fr[1] == raw_dy0 else 0
            if pl or pt:
                frames[idx] = _pad_frame_origin(fr, pl, pt)
                if pl:
                    pad_l = 0
                if pt:
                    pad_t = 0
                if not pad_l and not pad_t:
                    break
    dx0 = min(x for x, _, _, _, _ in frames)
    dy0 = min(y for _, y, _, _, _ in frames)
    dw = max(x + w for x, _, w, _, _ in frames) - dx0
    dh = max(y + h for _, y, _, h, _ in frames) - dy0
    cw = (dw + 3) // 4
    ch = (dh + 3) // 4

    used_set = {0}
    for _, _, _, _, pix in frames:
        used_set.update(pix)
    palette = sorted(used_set)
    pal_to_idx = {c: i for i, c in enumerate(palette)}

    layouts = []
    for x, y, w, h, _ in frames:
        fx, fy = x - dx0, y - dy0
        cells, cy = [], fy
        for j, hh in enumerate(_axis_cells(fy, h)):
            cx = fx
            for i, ww in enumerate(_axis_cells(fx, w)):
                cells.append((cx, cy, ww, hh, (fy // 4 + j) * cw + fx // 4 + i))
                cx += ww
            cy += hh
        layouts.append(cells)

    mask_w = BitWriter()
    pcd_w = BitWriter()
    seen = [False] * (cw * ch)
    cell_palettes: list[list[tuple[int, ...]]] = []

    for f, cells in enumerate(layouts):
        bx, by, bw, _, pix = frames[f]
        fx0, fy0 = bx - dx0, by - dy0
        f_pals = []
        for cx, cy, w, h, dcell in cells:
            if seen[dcell]:
                mask_w.write(0xF, 4)
            seen[dcell] = True
            uniq_set = set()
            for y in range(cy, cy + h):
                row_off = (y - fy0) * bw + (cx - fx0)
                for p in pix[row_off:row_off + w]:
                    uniq_set.add(pal_to_idx[p])
            # Sort ascending so stack pop places largest index at v[0] and smallest at v[k-1].
            uniq = sorted(uniq_set)
            if len(uniq) > 4:
                raise ValueError(f"DCC cell has {len(uniq)} unique colors (>4)")
            # Emit ascending non-zero entries; pad with 0 if fewer than 4 colors.
            nonzero = [c for c in uniq if c != 0]
            last = 0
            for c in nonzero:
                delta = c - last
                while delta >= 15:
                    pcd_w.write(15, 4)
                    delta -= 15
                pcd_w.write(delta, 4)
                last = c
            if len(nonzero) < 4:
                pcd_w.write(0, 4)
            # Reconstruct exact decoder v[0..3] order.
            stack = list(nonzero)
            v = [stack.pop() if stack else 0 for _ in range(4)]
            f_pals.append(tuple(v))
        cell_palettes.append(f_pals)

    # Stage 2: pixel codes.
    for f, cells in enumerate(layouts):
        bx, by, bw, _, pix = frames[f]
        fx0, fy0 = bx - dx0, by - dy0
        for ci, (cx, cy, w, h, _) in enumerate(cells):
            v = cell_palettes[f][ci]
            if v[0] == v[1]:
                continue
            nb = 1 if v[1] == v[2] else 2
            cmap = {}
            for slot in range(1 << nb):
                cmap.setdefault(v[slot], slot)
            for y in range(cy, cy + h):
                row_off = (y - fy0) * bw + (cx - fx0)
                for p in pix[row_off:row_off + w]:
                    pcd_w.write(cmap[pal_to_idx[p]], nb)

    coded_vals = [_rle_coded_size(w, h, pix) for _, _, w, h, pix in frames]
    outsize_coded = sum(coded_vals)

    w_vals = [w for _, _, w, _, _ in frames]
    h_vals = [h for _, _, _, h, _ in frames]
    x_vals = [x for x, _, _, _, _ in frames]
    y_vals = [y + h - 1 for _, y, _, h, _ in frames]

    code = [
        0,
        _bits_code_unsigned(max(w_vals)),
        _bits_code_unsigned(max(h_vals)),
        _bits_code_signed(x_vals),
        _bits_code_signed(y_vals),
        0,
        _bits_code_unsigned(max(coded_vals)),
    ]
    bw_out = BitWriter()
    bw_out.write(outsize_coded, 32)
    bw_out.write(0, 2)  # flags = 0 (no equal_cells or raw_pixel streams)
    for c in code:
        bw_out.write(c, 4)
    for (x, y, w, h, _), yf, cbytes in zip(frames, y_vals, coded_vals):
        bw_out.write(0, BITS[code[0]])
        bw_out.write(w, BITS[code[1]])
        bw_out.write(h, BITS[code[2]])
        bw_out.write_signed(x, BITS[code[3]])
        bw_out.write_signed(yf, BITS[code[4]])
        bw_out.write(0, BITS[code[5]])
        bw_out.write(cbytes, BITS[code[6]])
        bw_out.write(0, 1)  # bottom_up = 0
    bw_out.write(mask_w.total_bits, 20)
    for i in range(256):
        bw_out.write(1 if i in used_set else 0, 1)
    bw_out.write_bits(mask_w)
    bw_out.write_bits(pcd_w)
    return bw_out.to_bytes(), outsize_coded


def resample_dcc(data: bytes, target_frames: int) -> bytes:
    """Losslessly resample a DCC file to `target_frames` frames per direction."""
    if target_frames <= 0:
        raise ValueError(f"invalid target_frames={target_frames}")
    decoded = decode_dcc(data)
    dirs = len(decoded)
    dir_blobs = []
    total_coded = 0
    for dx0, dy0, frames in decoded:
        src_n = len(frames)
        if src_n == target_frames:
            picked = frames
        elif target_frames == 1:
            picked = [frames[0]]
        else:
            picked = [frames[round(i * (src_n - 1) / (target_frames - 1))] for i in range(target_frames)]
        blob, coded = _encode_direction(picked, dx0, dy0)
        dir_blobs.append(blob)
        total_coded += coded

    header_len = 15 + 4 * dirs
    offs = []
    pos = header_len
    for blob in dir_blobs:
        offs.append(pos)
        pos += len(blob)
    header = struct.pack("<BBBI", SIGNATURE, VERSION, dirs, target_frames) + struct.pack("<II", 1, total_coded)
    off_table = struct.pack(f"<{dirs}I", *offs)
    return header + off_table + b"".join(dir_blobs)
