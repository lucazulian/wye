#!/usr/bin/env python3
"""Writes the PNG files the decoder is tested with: one 13x9 checkered picture
in several color types, bit depths and filters, plain and interlaced."""
import struct, zlib
from pathlib import Path

W, H = 13, 9
on = lambda x, y: (x // 3 + y // 2) % 2

def chunk(t, d):
    return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))

def rows(pixels, depth):
    """Packs rows of samples and filters them, a different filter for each row."""
    out, prev = b"", None
    bpp = max(1, len(pixels[0][0]) * depth // 8) if pixels and pixels[0] else 1
    for n, row in enumerate(pixels):
        bits = "".join(format(s, f"0{depth}b") for p in row for s in p)
        bits += "0" * (-len(bits) % 8)
        cur = bytes(int(bits[i:i + 8], 2) for i in range(0, len(bits), 8))
        prev = prev or bytes(len(cur))
        f, enc = n % 5, bytearray()
        for i, v in enumerate(cur):
            a = cur[i - bpp] if i >= bpp else 0
            b, c = prev[i], prev[i - bpp] if i >= bpp else 0
            pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
            paeth = a if pa <= pb and pa <= pc else b if pb <= pc else c
            enc.append((v - (0, a, b, (a + b) // 2, paeth)[f]) & 255)
        out += bytes([f]) + bytes(enc)
        prev = cur
    return out

def write(name, color, depth, pixel, extra=b"", interlace=0):
    if interlace:
        data = b""
        for x0, y0, dx, dy in ((0, 0, 8, 8), (4, 0, 8, 8), (0, 4, 4, 8), (2, 0, 4, 4),
                               (0, 2, 2, 4), (1, 0, 2, 2), (0, 1, 1, 2)):
            part = [[pixel(on(x, y)) for x in range(x0, W, dx)] for y in range(y0, H, dy)]
            if part and part[0]:
                data += rows(part, depth)
    else:
        data = rows([[pixel(on(x, y)) for x in range(W)] for y in range(H)], depth)
    z = zlib.compress(data, 9)
    Path(__file__).with_name(name + ".png").write_bytes(
        b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", W, H, depth, color, 0, 0, interlace))
        + extra + chunk(b"IDAT", z[:20]) + chunk(b"IDAT", z[20:]) + chunk(b"IEND", b""))

write("gray1", 0, 1, lambda v: (v,))
write("gray8", 0, 8, lambda v: (v * 255,))
write("gray16", 0, 16, lambda v: (v * 65535,))
write("rgb8", 2, 8, lambda v: (v * 255, 10, 200))
write("rgb16i", 2, 16, lambda v: (v * 65535, 9, 9), interlace=1)
write("rgba8", 6, 8, lambda v: (255, 1, 2, v * 255))
write("rgba8i", 6, 8, lambda v: (255, 1, 2, v * 255), interlace=1)
write("graya8", 4, 8, lambda v: (255, v * 255))
write("pal2", 3, 2, lambda v: (v * 3,), chunk(b"PLTE", bytes([0, 0, 0] * 3 + [255, 0, 0])))
