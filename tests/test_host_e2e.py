#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""test_host_e2e.py - full host Install -> Launch -> Play -> Quit flow.

1. Packs the REAL example game (build tree .so) with tools/myxm-pack.
2. host_launcher --check validates it.
3. host_launcher --run drives 120 fixed-timestep frames in the supervised
   child process and writes a PNG screenshot; asserts exit 0, "RESULT ok",
   visible pixels > 0, and a valid non-blank PNG.
4. Packs the deliberately-crashing game and asserts the harness SURVIVES the
   crash: exit code 5, "GAME CRASHED" in stderr, and a crash.log written.
5. Verifies a corrupted package is rejected with exit code 3.
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile
import zlib


def png_dimensions_and_variance(path):
    """Parse a PNG (IHDR + raw IDAT inflate) to prove it decodes and is not blank."""
    with open(path, "rb") as f:
        data = f.read()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        return None, None, None, b""
    w = h = None
    idat = b""
    p = 8
    while p < len(data):
        ln = struct.unpack(">I", data[p:p + 4])[0]
        ctype = data[p + 4:p + 8]
        payload = data[p + 8:p + 8 + ln]
        if ctype == b"IHDR":
            w, h = struct.unpack(">II", payload[:8])
        elif ctype == b"IDAT":
            idat += payload
        p += 12 + ln
    raw = zlib.decompress(idat)
    # un-filter (only need variance, handle filters 0-4 generically per row)
    stride = w * 4
    pixels = []
    prev = bytearray(stride)
    q = 0
    for _ in range(h):
        ft = raw[q]; q += 1
        row = bytearray(raw[q:q + stride]); q += stride
        if ft == 1:
            for i in range(4, stride):
                row[i] = (row[i] + row[i - 4]) & 0xFF
        elif ft == 2:
            for i in range(stride):
                row[i] = (row[i] + prev[i]) & 0xFF
        elif ft == 3:
            for i in range(stride):
                a = row[i - 4] if i >= 4 else 0
                row[i] = (row[i] + ((a + prev[i]) >> 1)) & 0xFF
        elif ft == 4:
            for i in range(stride):
                a = row[i - 4] if i >= 4 else 0
                b = prev[i]
                c = prev[i - 4] if i >= 4 else 0
                pa, pb, pc = abs(b - c), abs(a - c), abs(a + b - 2 * c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                row[i] = (row[i] + pr) & 0xFF
        pixels.append(bytes(row))
        prev = row
    flat = b"".join(pixels)
    vals = set(flat)
    return w, h, len(vals), flat


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--launcher", required=True)
    ap.add_argument("--pack", required=True)
    ap.add_argument("--game-so", required=True, help="libhello_character.so from the build tree")
    ap.add_argument("--crash-so", required=True, help="libcrash_game.so from the build tree")
    args = ap.parse_args()

    failures = []

    def check(cond, name):
        print(("ok   " if cond else "FAIL ") + name)
        if not cond:
            failures.append(name)

    with tempfile.TemporaryDirectory() as td:
        saves = os.path.join(td, "saves")
        chars = os.path.join(td, "chars")
        os.makedirs(saves); os.makedirs(chars)

        # --- 1. pack the real example game ---
        manifest = os.path.join(td, "myxm.json")
        with open(manifest, "w") as f:
            f.write("""{
  "metadata": {
    "id": "org.myoxmyox.helloc", "name": "Block Walker", "version": "1.0.0",
    "author": "Myoxmyox", "description": "Walk your character.",
    "min_api": "1", "abis": "x86_64", "perms": "", "entry_abi": "1"
  },
  "binaries": [ {"abi": "x86_64", "path": "%s", "soname": "libhello_character.so", "entry_abi": 1} ]
}""" % os.path.abspath(args.game_so))
        pkg = os.path.join(td, "hello.myxm")
        r = subprocess.run([sys.executable, args.pack, "--manifest", manifest, "--out", pkg],
                           capture_output=True, text=True)
        check(r.returncode == 0, "pack example game (rc=%d %s)" % (r.returncode, r.stderr.strip()))

        # --- 2. check ---
        r = subprocess.run([args.launcher, "--check", pkg], capture_output=True, text=True)
        check(r.returncode == 0 and "VALID package" in r.stdout, "--check accepts example game")

        # --- 3. run (install -> launch -> play -> quit) ---
        shot = os.path.join(td, "shot.png")
        r = subprocess.run([args.launcher, "--run", pkg, "--frames", "120",
                            "--out", shot, "--save-root", saves, "--char-dir", chars],
                           capture_output=True, text=True, timeout=120)
        check(r.returncode == 0, "--run exits 0 (rc=%d)" % r.returncode)
        check("Installed 'Block Walker'" in r.stdout, "install step reported")
        check("Launching 'Block Walker' (org.myoxmyox.helloc) v1.0.0" in r.stdout, "launch step reported")
        check("RESULT ok frames=120" in r.stdout, "play loop completed")
        check("Game finished cleanly" in r.stdout, "quit step reported")
        m = [l for l in r.stdout.splitlines() if l.startswith("RESULT")]
        vis = int(m[0].split("visible_pixels=")[1].split()[0]) if m else 0
        check(vis > 500, "character rendered (visible pixels = %d)" % vis)

        w, h, variance, rgba = png_dimensions_and_variance(shot)
        check(bytes.fromhex('55ffccff') in rgba, "displacement indicator composited into PNG")
        check(w == 320 and h == 320, "screenshot is 320x320")
        check(variance is not None and variance > 16,
              "screenshot decodes and is not blank (%d distinct byte values)" % (variance or 0))

        # save data was written by the game through the runtime save API
        progress = os.path.join(saves, "org.myoxmyox.helloc", "progress", "lastpos")
        check(os.path.isfile(progress), "game save data persisted in per-game dir")

        # character store auto-seeded by the launcher
        check(os.path.isfile(os.path.join(chars, "slot_0.myxc")), "launcher seeded character slot")

        # rerun: lastpos save exists -> position restored path also works
        r = subprocess.run([args.launcher, "--run", pkg, "--frames", "10",
                            "--out", os.path.join(td, "shot2.png"),
                            "--save-root", saves, "--char-dir", chars],
                           capture_output=True, text=True, timeout=120)
        check(r.returncode == 0, "second run (save present) exits 0")

        # --- 4. crash isolation ---
        manifest = os.path.join(td, "crash.json")
        with open(manifest, "w") as f:
            f.write("""{
  "metadata": {
    "id": "org.test.crashgame", "name": "Crash Test", "version": "1.0.0",
    "author": "test", "description": "crashes on purpose",
    "min_api": "1", "abis": "x86_64", "perms": "", "entry_abi": "1"
  },
  "binaries": [ {"abi": "x86_64", "path": "%s", "soname": "libcrash_game.so", "entry_abi": 1} ]
}""" % os.path.abspath(args.crash_so))
        crash_pkg = os.path.join(td, "crash.myxm")
        subprocess.run([sys.executable, args.pack, "--manifest", manifest, "--out", crash_pkg],
                       capture_output=True, text=True, check=True)
        r = subprocess.run([args.launcher, "--run", crash_pkg, "--frames", "30",
                            "--save-root", saves, "--char-dir", chars],
                           capture_output=True, text=True, timeout=120)
        check(r.returncode == 5, "crashed game -> harness exit code 5 (rc=%d)" % r.returncode)
        check("GAME CRASHED" in r.stderr, "harness reports GAME CRASHED and survives")
        check(os.path.isfile(os.path.join(saves, "crash.log")), "crash log written")

        # --- 5. corrupted package rejected ---
        with open(pkg, "r+b") as f:
            f.seek(200)
            b = f.read(1)
            f.seek(200)
            f.write(bytes([b[0] ^ 0xFF]))
        r = subprocess.run([args.launcher, "--run", pkg, "--frames", "1",
                            "--save-root", saves, "--char-dir", chars],
                           capture_output=True, text=True, timeout=120)
        check(r.returncode == 3 and "PACKAGE REJECTED" in r.stderr,
              "corrupted package rejected before launch (exit 3)")

    if failures:
        print("%d FAILURES" % len(failures))
        return 1
    print("host_e2e: all tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
