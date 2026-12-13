#!/usr/bin/env python3
"""Draws the app and tray icons (res/*.ico): a white microphone on a coloured disc.

Standard library only. Run it again after changing the geometry or the colours:
    python3 scripts/make-icons.py
States: app/idle (slate), recording (red), busy (amber: recognizing or reading aloud).
"""
import math
import os
import struct
import zlib

STATES = {
    "app": (0x33, 0x41, 0x55),
    "idle": (0x33, 0x41, 0x55),
    "recording": (0xD3, 0x2F, 0x2F),
    "busy": (0xE0, 0x8A, 0x00),
}
SIZES = [16, 20, 24, 32, 40, 48, 64, 256]
SS = 4  # supersampling per axis


def seg_dist(px, py, ax, ay, bx, by):
    dx, dy = bx - ax, by - ay
    t = max(0.0, min(1.0, ((px - ax) * dx + (py - ay) * dy) / (dx * dx + dy * dy)))
    return math.hypot(px - (ax + t * dx), py - (ay + t * dy))


def coverage(x, y):
    """(disc, glyph) membership of a point in a 1x1 unit square (0..1)."""
    disc = math.hypot(x - 0.5, y - 0.5) <= 0.49
    # capsule (mic head)
    head = seg_dist(x, y, 0.5, 0.26, 0.5, 0.46) <= 0.115
    # U-shaped holder: ring around the head's lower centre, lower half only
    r = math.hypot(x - 0.5, y - 0.47)
    holder = abs(r - 0.205) <= 0.035 and y >= 0.47
    # stem and base
    stem = abs(x - 0.5) <= 0.035 and 0.66 <= y <= 0.77
    base = abs(x - 0.5) <= 0.13 and 0.745 <= y <= 0.80
    return disc, head or holder or stem or base


def render(size, rgb):
    px = []  # rows top-down, RGBA
    for j in range(size):
        row = []
        for i in range(size):
            d = g = 0
            for sj in range(SS):
                for si in range(SS):
                    x = (i + (si + 0.5) / SS) / size
                    y = (j + (sj + 0.5) / SS) / size
                    dd, gg = coverage(x, y)
                    d += dd
                    g += dd and gg
            n = SS * SS
            a = d / n
            w = g / max(d, 1)  # share of white inside the disc
            r = rgb[0] * (1 - w) + 255 * w
            gr = rgb[1] * (1 - w) + 255 * w
            b = rgb[2] * (1 - w) + 255 * w
            row.append((int(r + 0.5), int(gr + 0.5), int(b + 0.5), int(a * 255 + 0.5)))
        px.append(row)
    return px


def bmp_entry(size, px):
    # BITMAPINFOHEADER with doubled height (XOR + AND masks), 32 bpp BGRA bottom-up, then an all-zero AND mask.
    header = struct.pack("<IiiHHIIiiII", 40, size, size * 2, 1, 32, 0, 0, 0, 0, 0, 0)
    data = bytearray()
    for row in reversed(px):
        for r, g, b, a in row:
            data += bytes((b, g, r, a))
    mask_row = ((size + 31) // 32) * 4
    data += bytes(mask_row * size)
    return header + bytes(data)


def png_entry(size, px):
    raw = bytearray()
    for row in px:
        raw.append(0)
        for r, g, b, a in row:
            raw += bytes((r, g, b, a))

    def chunk(tag, body):
        c = struct.pack(">I", len(body)) + tag + body
        return c + struct.pack(">I", zlib.crc32(tag + body) & 0xFFFFFFFF)

    ihdr = struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0)
    return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", ihdr) + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b"")


def write_ico(path, rgb):
    images = []
    for s in SIZES:
        px = render(s, rgb)
        images.append((s, png_entry(s, px) if s >= 256 else bmp_entry(s, px)))
    out = bytearray(struct.pack("<HHH", 0, 1, len(images)))
    offset = 6 + 16 * len(images)
    for s, blob in images:
        dim = 0 if s >= 256 else s
        out += struct.pack("<BBBBHHII", dim, dim, 0, 0, 1, 32, len(blob), offset)
        offset += len(blob)
    for _, blob in images:
        out += blob
    with open(path, "wb") as f:
        f.write(out)


if __name__ == "__main__":
    res = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "res")
    for name, rgb in STATES.items():
        write_ico(os.path.join(res, name + ".ico"), rgb)
        print("wrote", os.path.normpath(os.path.join(res, name + ".ico")))
