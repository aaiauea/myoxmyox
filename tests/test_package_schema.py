#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""test_package_schema.py - schema 1 / schema 2 package regression suite.

Covers:
  * V0.1 packages keep packing, inspecting, validating and launching unchanged.
  * Schema-2 license and dependency declarations: packing, inspection output,
    C parser view (myxm_check), and launcher dependency loading.
  * Malformed / contradictory declarations are refused by the packer and
    rejected by BOTH the C parser and the Python inspector (parity). Malformed
    packages are assembled directly, bypassing the packer, to exercise the
    readers themselves.
  * Isolation: the host exports no engine symbols and the example game links
    only the C runtime (skipped when nm/readelf are unavailable).
"""
import argparse
import importlib.machinery
import importlib.util
import json
import os
import shutil
import subprocess
import sys
import tempfile

failures = []


def check(cond, name):
    print(("ok   " if cond else "FAIL ") + name)
    if not cond:
        failures.append(name)


def load_tool(path, name):
    loader = importlib.machinery.SourceFileLoader(name, path)
    spec = importlib.util.spec_from_loader(name, loader)
    mod = importlib.util.module_from_spec(spec)
    loader.exec_module(mod)
    return mod


def run(cmd, timeout=120):
    return subprocess.run(cmd, capture_output=True, text=True, timeout=timeout)


def write(path, data):
    with open(path, "wb") as f:
        f.write(data if isinstance(data, bytes) else data.encode("utf-8"))
    return path


V1_META = {
    "id": "org.t.v1", "name": "V1", "version": "1.0.0", "author": "T",
    "description": "v1", "min_api": "1", "abis": "x86_64", "perms": "", "entry_abi": "1",
}


def v2_meta(**over):
    m = dict(V1_META)
    m.update({
        "id": "org.t.v2", "name": "V2", "version": "2.0.0",
        "meta_schema": "2", "license": "GPL-3.0-only",
        "license_file": "LICENSE.txt",
        "deps": "testdep",
        "dep.testdep.version": "1.0.0",
        "dep.testdep.license": "MIT",
        "dep.testdep.soname": "libmyx_test_dep.so",
    })
    for k, v in over.items():
        if v is None:
            m.pop(k, None)
        else:
            m[k] = v
    return m


class Fixture:
    """Manifest-level package inputs written under a temp directory."""

    def __init__(self, td, game_so, dep_so):
        self.td = td
        self.game_so = game_so
        self.dep_so = dep_so
        self.lic = write(os.path.join(td, "LICENSE.txt"), "GPL-3.0-only full text\n")

    def manifest(self, metadata, binaries=None, resources=None, name="myxm.json"):
        if binaries is None:
            binaries = [{"abi": "x86_64", "path": self.game_so,
                         "soname": "libgame.so", "entry_abi": 1}]
        if resources is None:
            resources = []
        m = {"metadata": metadata, "binaries": binaries, "resources": resources}
        path = os.path.join(self.td, name)
        with open(path, "w") as f:
            json.dump(m, f)
        return path

    def dep_resource(self):
        return {"name": "dep/testdep", "path": self.dep_so, "type": "binary"}

    def license_resource(self):
        return {"name": "LICENSE.txt", "path": self.lic, "type": "text"}


def pack(pack_tool, manifest, out):
    return run([sys.executable, pack_tool, "--manifest", manifest, "--out", out])


def raw_package(pack_mod, fx, metadata, resources, binaries_abi_names=("x86_64",), out=None):
    """Assemble a package WITHOUT the packer's validation (for parity tests)."""
    sections = [(1, pack_mod.build_metadata(metadata))]
    res_list = []
    for r in resources:
        res_list.append(r)
    if res_list:
        sections.append((3, pack_mod.build_resources(res_list)))
    bins = []
    for abi in binaries_abi_names:
        bins.append({"abi": abi, "path": fx.game_so, "soname": "libgame.so", "entry_abi": 1})
    sections.append((4, pack_mod.build_binaries(bins)))
    write(out, pack_mod.assemble(sections))
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--launcher", required=True)
    ap.add_argument("--pack", required=True)
    ap.add_argument("--inspect", required=True)
    ap.add_argument("--check", required=True, help="myxm_check (C parser CLI)")
    ap.add_argument("--game-so", required=True)
    ap.add_argument("--dep-so", required=True)
    args = ap.parse_args()
    # The packer resolves relative paths against the manifest directory, so
    # every artifact path must be absolute.
    for name in ("launcher", "pack", "inspect", "check", "game_so", "dep_so"):
        setattr(args, name, os.path.abspath(getattr(args, name)))

    pack_mod = load_tool(args.pack, "myxm_pack")

    with tempfile.TemporaryDirectory() as td:
        fx = Fixture(td, args.game_so, args.dep_so)
        bad_dep = write(os.path.join(td, "garbage.so"), b"not an ELF object")

        # ------------------------------------------------ V0.1 compatibility
        v1 = fx.manifest(dict(V1_META), name="v1.json")
        v1_out = os.path.join(td, "v1.myxm")
        r = pack(args.pack, v1, v1_out)
        check(r.returncode == 0, "V0.1 manifest packs unchanged")
        r = run([sys.executable, args.inspect, v1_out])
        check(r.returncode == 0 and "schema: 1 (V0.1 package" in r.stdout,
              "V0.1 package inspects as schema 1 with no declarations")
        r = run([args.check, v1_out, "1"])
        check(r.returncode == 0 and "schema=1 license=- deps=0" in r.stdout,
              "C parser reports V0.1 package as schema 1 (no license, no deps)")
        r = run([args.launcher, "--check", v1_out])
        check(r.returncode == 0 and "License: not declared (V0.1 package)" in r.stdout,
              "launcher --check accepts V0.1 package and reports no license")

        # V0.1 manifests may list an ABI without a binary (the example game does)
        v1_abi = fx.manifest(dict(V1_META, abis="x86_64,arm64-v8a"), name="v1abi.json")
        v1_abi_out = os.path.join(td, "v1abi.myxm")
        check(pack(args.pack, v1_abi, v1_abi_out).returncode == 0,
              "V0.1 manifest with unbacked ABI in abis still packs")
        check(run([args.check, v1_abi_out, "1"]).returncode == 0,
              "V0.1 package with unbacked ABI in abis still opens in C")

        # ------------------------------------------------ valid schema 2
        v2 = fx.manifest(v2_meta(), resources=[fx.dep_resource(), fx.license_resource()],
                         name="v2.json")
        v2_out = os.path.join(td, "v2.myxm")
        r = pack(args.pack, v2, v2_out)
        check(r.returncode == 0, "valid schema-2 manifest packs (%s)" % r.stderr.strip())

        r = run([sys.executable, args.inspect, v2_out])
        check(r.returncode == 0, "schema-2 package passes myxm-inspect")
        check("  schema: 2" in r.stdout, "inspector reports schema 2")
        check("  license: GPL-3.0-only" in r.stdout, "inspector prints license")
        check("  license_file: LICENSE.txt (resource" in r.stdout,
              "inspector prints license_file")
        check("  dependency: testdep version=1.0.0 license=MIT "
              "soname=libmyx_test_dep.so (bundled, resource dep/testdep" in r.stdout,
              "inspector prints each declared dependency with its license and soname")

        r = run([args.check, v2_out, "1"])
        check(r.returncode == 0 and "schema=2 license=GPL-3.0-only deps=1" in r.stdout,
              "C parser reports schema 2 license and dependency count")

        r = run([args.launcher, "--check", v2_out])
        check(r.returncode == 0 and "License: GPL-3.0-only" in r.stdout and
              "dependency testdep 1.0.0 license=MIT" in r.stdout,
              "launcher --check prints license and dependency declarations")

        # ------------------------------------------------ launcher loads deps
        save = os.path.join(td, "save")
        chars = os.path.join(td, "chars")
        r = run([args.launcher, "--run", v2_out, "--frames", "5",
                 "--save-root", save, "--char-dir", chars])
        check(r.returncode == 0 and "Loaded dependency 'testdep' 1.0.0" in r.stdout
              and "RESULT ok" in r.stdout,
              "launcher preloads bundled dependency, then runs the game")
        check(os.path.isfile(os.path.join(save, "deps", "libmyx_test_dep.so")),
              "bundled dependency extracted under save-root/deps/<soname>")

        # bundled payload that is not a loadable object fails at launch, not silently
        bad_fx_meta = v2_meta(name="bad")
        bad_res = {"name": "dep/testdep", "path": bad_dep, "type": "binary"}
        bad_manifest = fx.manifest(bad_fx_meta, resources=[bad_res, fx.license_resource()],
                                   name="bad.json")
        bad_out = os.path.join(td, "bad.myxm")
        check(pack(args.pack, bad_manifest, bad_out).returncode == 0,
              "packer accepts bundled payload bytes (ELF validity is checked at launch)")
        r = run([args.launcher, "--run", bad_out, "--frames", "5",
                 "--save-root", os.path.join(td, "save2"), "--char-dir", chars])
        check(r.returncode == 6 and "failed to load" in r.stderr and
              "Launching" not in r.stdout,
              "launcher refuses to start a game whose dependency cannot load (GAME FAILED, rc 6)")

        # ------------------------------------------------ packer refuses bad declarations
        base_res = [fx.dep_resource(), fx.license_resource()]
        refusals = [
            ("missing license", v2_meta(license=None), base_res),
            ("malformed license expression", v2_meta(license="GPL-3.0-only AND"), base_res),
            ("license with stray parenthesis", v2_meta(license="(MIT"), base_res),
            ("undeclared dependency key", v2_meta(**{"dep.ghost.version": "1.0.0"}), base_res),
            ("unknown dependency field", v2_meta(**{"dep.testdep.source": "bundled"}), base_res),
            ("duplicate dependency", v2_meta(deps="testdep,testdep"), base_res),
            ("invalid dependency name", v2_meta(deps="Test_Dep"), base_res),
            ("dependency soname with path", v2_meta(**{"dep.testdep.soname": "../x.so"}), base_res),
            ("dependency missing version", v2_meta(**{"dep.testdep.version": None}), base_res),
            ("dependency missing license", v2_meta(**{"dep.testdep.license": None}), base_res),
            ("missing bundled resource", v2_meta(), [fx.license_resource()]),
            ("schema-2 keys without meta_schema", v2_meta(meta_schema=None), base_res),
            ("unknown meta_schema", v2_meta(meta_schema="3"), base_res),
            ("abis lists ABI without binary", v2_meta(abis="x86_64,arm64-v8a"), base_res),
            ("license_file naming no resource", v2_meta(license_file="NOPE.txt"), base_res),
        ]
        for label, meta, res in refusals:
            man = fx.manifest(meta, resources=res, name="refuse.json")
            out = os.path.join(td, "refuse.myxm")
            if os.path.exists(out):
                os.remove(out)
            r = pack(args.pack, man, out)
            check(r.returncode != 0 and not os.path.exists(out) and "invalid metadata" in r.stderr,
                  "packer refuses: %s" % label)

        # ------------------------------------------------ parity: readers reject raw packages
        parity = [
            ("missing bundled resource", v2_meta(), [fx.license_resource()]),
            ("abis lists ABI without binary", v2_meta(abis="x86_64,arm64-v8a"), base_res),
            ("undeclared dependency key", v2_meta(**{"dep.ghost.version": "1.0.0"}), base_res),
            ("malformed license", v2_meta(license="GPL-3.0-only AND"), base_res),
        ]
        for label, meta, res in parity:
            out = os.path.join(td, "raw.myxm")
            raw_package(pack_mod, fx, meta, res, out=out)
            r_c = run([args.check, out, "1"])
            r_py = run([sys.executable, args.inspect, out])
            check(r_c.returncode == 1 and "REJECTED" in r_c.stdout,
                  "C parser rejects raw package: %s" % label)
            check(r_py.returncode == 1 and "REJECTED" in r_py.stdout,
                  "inspector rejects raw package: %s" % label)

        # schema-2 keys without meta_schema are refused by both readers
        out = os.path.join(td, "raw_noschema.myxm")
        raw_package(pack_mod, fx, v2_meta(meta_schema=None), base_res, out=out)
        check(run([args.check, out, "1"]).returncode == 1 and
              run([sys.executable, args.inspect, out]).returncode == 1,
              "readers reject schema-2 keys without meta_schema (both implementations)")

        # schema 1 declared explicitly with schema-2 keys is contradictory
        out = os.path.join(td, "raw_contra.myxm")
        raw_package(pack_mod, fx, v2_meta(meta_schema="1"), base_res, out=out)
        check(run([args.check, out, "1"]).returncode == 1 and
              run([sys.executable, args.inspect, out]).returncode == 1,
              "readers reject meta_schema 1 contradicting schema-2 keys")

    # ------------------------------------------------ license grammar parity
    # The Python rules (tools/myxm_meta.py) and the C parser must agree on every
    # input; each string is packed raw and checked by both readers.
    meta_mod = load_tool(os.path.join(os.path.dirname(args.pack), "myxm_meta.py"), "myxm_meta")
    with tempfile.TemporaryDirectory() as td:
        fx = Fixture(td, args.game_so, args.dep_so)
        base_res = [fx.dep_resource(), fx.license_resource()]
        lic_cases = [
            "MIT", "GPL-3.0-only", "LicenseRef-Proprietary", "MIT OR Apache-2.0", "(MIT)",
            "GPL-2.0+ WITH Classpath-exception-2.0", "MIT  OR  X", "MIT\tOR X",
            "((MIT))", "(((((((((MIT)))))))))", "MIT AND(MIT)", "(MIT)AND(MIT)", "(MIT)AND MIT",
            "MIT AND ORX", "ANDX", "OR", "MIT OR", "MIT AND", "AND", "MIT WITH", "MIT WITH (X)",
            "MIT WITH X", "MIT WITH X WITH Y", "(MIT", "MIT)", "MIT/X", "A,B", "", " ",
            "MIT XOR X", "MIT(", "MIT WITH(X)", "MIT OR OR X",
        ]
        for lic in lic_cases:
            py_ok = meta_mod.license_expr_valid(lic)
            meta = v2_meta(license=lic)
            out = os.path.join(td, "lic.myxm")
            raw_package(pack_mod, fx, meta, base_res, out=out)
            c_ok = run([args.check, out, "1"]).returncode == 0
            check(py_ok == c_ok, "license grammar parity: %r (python=%s, C=%s)" % (lic, py_ok, c_ok))

    # ------------------------------------------------ isolation (host tools)
    nm = shutil.which("nm")
    if nm:
        r = run([nm, "-D", "--defined-only", args.launcher])
        exported = [l.split()[-1] for l in r.stdout.splitlines()
                    if l.split() and (l.split()[-1].startswith("myx_") or
                                      l.split()[-1].startswith("m3_"))]
        check(r.returncode == 0 and not exported,
              "host launcher exports no engine (myx_*/m3_*) symbols to games")
        r = run([nm, "-D", "--undefined-only", args.game_so])
        leaked = [l for l in r.stdout.splitlines()
                  if ("myx_" in l or "m3_" in l)]
        check(r.returncode == 0 and not leaked,
              "example game imports no engine symbols (only the Game API table)")
    else:
        print("skip host symbol isolation (nm not installed)")

    readelf = shutil.which("readelf")
    if readelf:
        r = run([readelf, "-d", args.game_so])
        needed = [l for l in r.stdout.splitlines() if "(NEEDED)" in l]
        engine = [l for l in needed if "myx" in l or "mini3" in l or "m3" in l]
        check(r.returncode == 0 and not engine,
              "example game has no engine DT_NEEDED entries (%d runtime deps)" % len(needed))
    else:
        print("skip DT_NEEDED isolation (readelf not installed)")

    if failures:
        print("%d FAILURE(S)" % len(failures))
        sys.exit(1)
    print("package_schema: all tests passed")


if __name__ == "__main__":
    main()
