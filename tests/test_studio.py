#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Headless checks for the myx_studio graphical entry point.

Runs myx_studio in headless mode, verifies the PNG screenshots exist with the
requested dimensions, and decodes the PNG (8-bit RGBA, all filter types) to
confirm the frames are not blank and contain varied colour. Also checks that
scripted keys reach the scene (character edit rebuild, decal stamp).
"""
import os
import struct
import subprocess
import sys
import zlib

STUDIO = sys.argv[1]
WORK = sys.argv[2]


def decode_png(path):
    data = open(path, "rb").read()
    assert data[:8] == b"\x89PNG\r\n\x1a\n", "bad PNG signature"
    pos = 8
    idat = b""
    w = h = 0
    bit_depth = color_type = 0
    while pos < len(data):
        (length,) = struct.unpack(">I", data[pos:pos + 4])
        ctype = data[pos + 4:pos + 8]
        chunk = data[pos + 8:pos + 8 + length]
        crc = struct.unpack(">I", data[pos + 8 + length:pos + 12 + length])[0]
        assert zlib.crc32(ctype + chunk) & 0xFFFFFFFF == crc, "bad PNG CRC"
        if ctype == b"IHDR":
            w, h, bit_depth, color_type, _c, _f, _i = struct.unpack(">IIBBBBB", chunk)
            assert bit_depth == 8 and color_type == 6, "expected RGBA8 PNG"
        elif ctype == b"IDAT":
            idat += chunk
        elif ctype == b"IEND":
            break
        pos += 12 + length
    raw = zlib.decompress(idat)
    bpp = 4
    stride = w * bpp
    out = bytearray(h * stride)
    prev = bytearray(stride)
    p = 0
    for y in range(h):
        ft = raw[p]
        p += 1
        line = bytearray(raw[p:p + stride])
        p += stride
        for i in range(stride):
            a = line[i - bpp] if i >= bpp else 0
            b = prev[i]
            c = prev[i - bpp] if i >= bpp else 0
            if ft == 1:
                line[i] = (line[i] + a) & 0xFF
            elif ft == 2:
                line[i] = (line[i] + b) & 0xFF
            elif ft == 3:
                line[i] = (line[i] + ((a + b) >> 1)) & 0xFF
            elif ft == 4:
                pa = abs(b - c)
                pb = abs(a - c)
                pc = abs(a + b - 2 * c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                line[i] = (line[i] + pr) & 0xFF
            elif ft != 0:
                raise AssertionError("bad PNG filter %d" % ft)
        out[y * stride:(y + 1) * stride] = line
        prev = line
    return w, h, bytes(out)


def stats(rgba):
    pixels = len(rgba) // 4
    colours = set()
    bright = 0
    for i in range(0, len(rgba), 4 * 7):  # sample every 7th pixel
        r, g, b, a = rgba[i], rgba[i + 1], rgba[i + 2], rgba[i + 3]
        colours.add((r, g, b))
        if a == 255 and r + g + b > 360:
            bright += 1
    return len(colours), bright


def run(extra, expect_rc=0):
    cmd = [STUDIO, "--save-root", os.path.join(WORK, "saves"),
           "--char-dir", os.path.join(WORK, "chars")] + extra
    res = subprocess.run(cmd, capture_output=True, text=True, timeout=120)
    assert res.returncode == expect_rc, "rc=%d stdout=%s stderr=%s" % (
        res.returncode, res.stdout, res.stderr)
    return res


def main():
    os.makedirs(WORK, exist_ok=True)
    # --help works and lists the main modes
    res = run(["--help"])
    assert "--frames" in res.stdout and "--out" in res.stdout

    # unknown option is rejected
    run(["--bogus"], expect_rc=2)

    # wide layout, 6 frames, with scripted edits: T (height), N (next hat),
    # B (stamp decal) => 4 decals (3 start decals + 1 stamped)
    out1 = os.path.join(WORK, "studio_wide.png")
    res = run(["--frames", "6", "--out", out1, "--width", "480", "--height", "300",
               "--keys", "TNB"])
    assert "visible_pixels=144000" in res.stdout, res.stdout
    assert "decals=4" in res.stdout, res.stdout
    w, h, rgba = decode_png(out1)
    assert (w, h) == (480, 300), (w, h)
    ncolours, bright = stats(rgba)
    assert ncolours > 200, "wide frame too uniform (%d colours)" % ncolours
    assert bright > 100, "wide frame too dark (%d bright samples)" % bright

    # compact HUD layout at terminal-like size
    out2 = os.path.join(WORK, "studio_compact.png")
    res = run(["--frames", "2", "--out", out2, "--width", "120", "--height", "64"])
    assert "visible_pixels=7680" in res.stdout, res.stdout
    w, h, rgba = decode_png(out2)
    assert (w, h) == (120, 64), (w, h)
    ncolours, _ = stats(rgba)
    assert ncolours > 50, "compact frame too uniform (%d colours)" % ncolours

    # command-line character configuration is applied
    res = run(["--frames", "2", "--out", os.path.join(WORK, "studio_tall.png"),
               "--width", "320", "--height", "200", "--hat", "crown",
               "--char-height", "1.7", "--char-width", "1.3"])
    assert "visible_pixels=64000" in res.stdout, res.stdout
    w, h, _ = decode_png(os.path.join(WORK, "studio_tall.png"))
    assert (w, h) == (320, 200), (w, h)

    # bad hat name is rejected
    run(["--frames", "1", "--hat", "sombrero"], expect_rc=2)

    print("test_studio: all checks passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
