#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""test_e2e.py - Python packer <-> C parser interop test.

Packs a package with tools/myxm-pack (including a resource with a non-empty
table so the data_offset convention is exercised), then validates it with
both tools/myxm-inspect and the C parser helper (myxm_check). Also corrupts
bytes and asserts both validators reject.
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)) + "/../tools")
import importlib.util

def load_pack_tool(path):
    spec = importlib.util.spec_from_file_location("myxm_pack", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pack", required=True, help="path to tools/myxm-pack")
    ap.add_argument("--inspect", required=True, help="path to tools/myxm-inspect")
    ap.add_argument("--check", required=True, help="path to myxm_check binary")
    ap.add_argument("--elf", required=True, help="path to a fake library file (any bytes)")
    args = ap.parse_args()

    failures = []

    def check(cond, name):
        print(("ok   " if cond else "FAIL ") + name)
        if not cond:
            failures.append(name)

    with tempfile.TemporaryDirectory() as td:
        # fake library bytes with recognizable content
        lib_path = os.path.join(td, "libfake.so")
        lib_bytes = bytes(range(256)) * 4  # 1024 bytes
        with open(lib_path, "wb") as f:
            f.write(lib_bytes)

        # resource with content that must survive the round trip exactly
        res_path = os.path.join(td, "res.bin")
        res_bytes = b"RESOURCE-PAYLOAD-" + bytes(range(200))
        with open(res_path, "wb") as f:
            f.write(res_bytes)

        icon_path = os.path.join(td, "icon.png")
        with open(icon_path, "wb") as f:
            f.write(b"\x89PNG\r\n\x1a\n-not-a-real-png")

        manifest = os.path.join(td, "myxm.json")
        with open(manifest, "w") as f:
            f.write("""{
  "metadata": {
    "id": "org.e2e.interop", "name": "Interop Test", "version": "1.0.0",
    "author": "e2e", "description": "python->C interop",
    "min_api": "1", "abis": "x86_64", "perms": "", "entry_abi": "1"
  },
  "icon": "%s",
  "resources": [
    {"name": "e2e_res", "path": "%s", "type": "binary"},
    {"name": "e2e_res2", "path": "%s", "type": "text"}
  ],
  "binaries": [
    {"abi": "x86_64", "path": "%s", "soname": "libfake.so", "entry_abi": 1}
  ]
}""" % (icon_path.replace("\\", "/"), res_path.replace("\\", "/"),
        res_path.replace("\\", "/"), lib_path.replace("\\", "/")))

        pkg = os.path.join(td, "test.myxm")
        r = subprocess.run([sys.executable, args.pack, "--manifest", manifest, "--out", pkg],
                           capture_output=True, text=True)
        check(r.returncode == 0, "myxm-pack succeeds (rc=%d %s)" % (r.returncode, r.stderr.strip()))

        # myxm-inspect accepts it
        r = subprocess.run([sys.executable, args.inspect, "--abi", "1", pkg],
                           capture_output=True, text=True)
        check(r.returncode == 0, "myxm-inspect validates the package")
        check("resources: present (2 entries)" in r.stdout, "myxm-inspect reports 2 resources")

        # the C parser accepts it and sees the EXACT bytes (offset convention!)
        r = subprocess.run([args.check, pkg, "1"], capture_output=True, text=True)
        check(r.returncode == 0, "C parser (myxm_check) validates the package")
        check("VALID id=org.e2e.interop" in r.stdout, "C parser reads correct metadata")
        check("first=00" in r.stdout, "C parser extracts binary bytes exactly (starts 0x00)")
        check("resource e2e_res: %d bytes" % len(res_bytes) in r.stdout,
              "C parser reads resource length exactly")

        # byte-exactness of the extracted library: rebuild from parse in Python
        # (cross-check the C reader's view by re-extracting via myxm_check's
        #  binary printout is coarse; instead verify by hand-parsing here)
        with open(pkg, "rb") as f:
            buf = f.read()
        hsize = struct.unpack_from("<H", buf, 6)[0]
        scount = struct.unpack_from("<H", buf, 10)[0]
        bin_off = bin_len = None
        for i in range(scount):
            e = 64 + i * 44
            t, off, ln = struct.unpack_from("<HII", buf, e)
            if t == 4:
                bin_off, bin_len = off, ln
                break
        body = buf[bin_off:bin_off + bin_len]
        n = struct.unpack_from("<H", body, 0)[0]
        p = 2
        ok_exact = True
        for i in range(n):
            abi = body[p]; p += 1
            nl = struct.unpack_from("<H", body, p)[0]; p += 2
            p += nl  # soname
            p += 2   # entry_abi
            doff, dln = struct.unpack_from("<II", body, p); p += 8
            extracted = body[doff:doff + dln]
            if extracted != lib_bytes:
                ok_exact = False
        check(ok_exact, "python-side re-extraction of library is byte-exact")

        # corrupt one payload byte -> both validators must reject
        with open(pkg, "r+b") as f:
            f.seek(len(buf) - 1)
            b = f.read(1)
            f.seek(len(buf) - 1)
            f.write(bytes([b[0] ^ 0xFF]))
        r = subprocess.run([args.check, pkg, "1"], capture_output=True, text=True)
        check(r.returncode == 1 and "REJECTED" in r.stdout, "C parser rejects corrupted package")
        r = subprocess.run([sys.executable, args.inspect, "--abi", "1", pkg],
                           capture_output=True, text=True)
        check(r.returncode == 1 and "REJECTED" in r.stdout, "myxm-inspect rejects corrupted package")

    if failures:
        print("%d FAILURES" % len(failures))
        return 1
    print("e2e: all tests passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
