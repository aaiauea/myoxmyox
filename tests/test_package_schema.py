#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""test_package_schema.py - schema 1 / schema 2 package regression suite.

Covers:
  * V0.1 packages keep packing, inspecting, validating and launching unchanged.
  * Schema-2 declarations: license, license_file (must be a TEXT resource),
    dependencies, and the min_api >= 2 rule for packages with dependencies.
  * Packer refusals, and parity: malformed packages are assembled directly
    (bypassing the packer) and must be rejected by the C parser AND the Python
    inspector with the same verdict.
  * Compatibility: a parser built at API level 1 (what a V0.1 runtime does)
    refuses packages with bundled dependencies and accepts license-only ones.
  * Launcher dependency loading: multiple dependencies, a dependency with its
    own DT_NEEDED, declaration-order loading, failure reporting, a failed load
    preventing the game from starting, undeclared DT_NEEDED (not audited),
    and stale extracted files from earlier runs.
  * Engine isolation (host symbol and game DT_NEEDED checks; skipped if the
    tools are missing).

Fixture libraries are built by CMake (tests/CMakeLists.txt). Every artifact
path is made absolute, because the packer resolves relative paths against the
manifest directory.
"""
import argparse
import hashlib
import importlib.machinery
import importlib.util
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile

failures = []
checks = 0


def check(cond, name):
    global checks
    checks += 1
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


def sha256_of(path):
    with open(path, "rb") as f:
        return hashlib.sha256(f.read()).hexdigest()


V1_META = {
    "id": "org.t.v1", "name": "V1", "version": "1.0.0", "author": "T",
    "description": "v1", "min_api": "1", "abis": "x86_64", "perms": "", "entry_abi": "1",
}

# One-dependency schema-2 defaults (dependency "testdep", fixture libmyx_test_dep.so).
V2_META = dict(V1_META, **{
    "id": "org.t.v2", "name": "V2", "version": "2.0.0", "min_api": "2",
    "meta_schema": "2", "license": "GPL-3.0-only",
    "license_file": "LICENSE.txt",
    "deps": "testdep",
    "dep.testdep.version": "1.0.0",
    "dep.testdep.license": "MIT",
    "dep.testdep.soname": "libmyx_test_dep.so",
})


def v2_meta(**over):
    m = dict(V2_META)
    for k, v in over.items():
        if v is None:
            m.pop(k, None)
        else:
            m[k] = v
    return m


def dep_decl(name, soname, version="1.0.0", license_="MIT"):
    return {"name": name, "soname": soname, "version": version, "license": license_}


def deps_meta(decls, min_api="2", license_="GPL-3.0-only", **extra):
    """Schema-2 metadata with an arbitrary dependency list (declaration order kept)."""
    m = dict(V1_META, id="org.t.multi", name="Multi", version="3.0.0",
             min_api=min_api, meta_schema="2", license=license_,
             deps=",".join(d["name"] for d in decls))
    for d in decls:
        m["dep.%s.version" % d["name"]] = d["version"]
        m["dep.%s.license" % d["name"]] = d["license"]
        m["dep.%s.soname" % d["name"]] = d["soname"]
    m.update(extra)
    return m


class Fixture:
    def __init__(self, td, game_so, lib_paths):
        self.td = td
        self.game_so = game_so
        self.libs = lib_paths          # name -> absolute path of fixture .so
        self.lic = write(os.path.join(td, "LICENSE.txt"), "GPL-3.0-only full text\n")

    def manifest(self, metadata, resources, name="myxm.json"):
        m = {"metadata": metadata,
             "binaries": [{"abi": "x86_64", "path": self.game_so,
                           "soname": "libgame.so", "entry_abi": 1}],
             "resources": resources}
        path = os.path.join(self.td, name)
        with open(path, "w") as f:
            json.dump(m, f)
        return path

    def dep_res(self, name, path=None, rtype="binary"):
        return {"name": "dep/" + name, "path": path or self.libs[name], "type": rtype}

    def lic_res(self, rtype="text"):
        return {"name": "LICENSE.txt", "path": self.lic, "type": rtype}


def pack(pack_tool, manifest, out):
    return run([sys.executable, pack_tool, "--manifest", manifest, "--out", out])


def raw_package(pack_mod, game_so, metadata, resources, out):
    """Assemble a package WITHOUT the packer's validation (for parity tests)."""
    sections = [(1, pack_mod.build_metadata(metadata))]
    if resources:
        sections.append((3, pack_mod.build_resources(resources)))
    sections.append((4, pack_mod.build_binaries(
        [{"abi": "x86_64", "path": game_so, "soname": "libgame.so", "entry_abi": 1}])))
    write(out, pack_mod.assemble(sections))
    return out


def launch(launcher, pkg, save, chars, frames=5, out=None):
    cmd = [launcher, "--run", pkg, "--frames", str(frames),
           "--save-root", save, "--char-dir", chars]
    if out:
        cmd += ["--out", out]
    return run(cmd)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--launcher", required=True)
    ap.add_argument("--pack", required=True)
    ap.add_argument("--inspect", required=True)
    ap.add_argument("--check", required=True, help="myxm_check (C parser, host API level)")
    ap.add_argument("--check-api1", required=True, help="myxm_check built at API level 1 (V0.1 runtime)")
    ap.add_argument("--game-so", required=True)
    ap.add_argument("--dep-so", required=True, help="libmyx_test_dep.so (no dependencies)")
    ap.add_argument("--dep-a-so", required=True, help="libmyx_test_dep_a.so (no dependencies)")
    ap.add_argument("--dep-b-so", required=True, help="libmyx_test_dep_b.so (DT_NEEDED libmyx_test_dep_a.so)")
    args = ap.parse_args()
    for name in ("launcher", "pack", "inspect", "check", "check_api1", "game_so",
                 "dep_so", "dep_a_so", "dep_b_so"):
        setattr(args, name, os.path.abspath(getattr(args, name)))

    pack_mod = load_tool(args.pack, "myxm_pack")
    meta_mod = load_tool(os.path.join(os.path.dirname(args.pack), "myxm_meta.py"), "myxm_meta")

    libs = {"testdep": args.dep_so, "depa": args.dep_a_so, "depb": args.dep_b_so}
    soname = {"testdep": "libmyx_test_dep.so", "depa": "libmyx_test_dep_a.so",
              "depb": "libmyx_test_dep_b.so"}

    # Fixture precondition: depb must really depend on depa, and carry no RUNPATH
    # (otherwise the order tests could pass for the wrong reason).
    readelf = shutil.which("readelf")
    if readelf:
        r = run([readelf, "-d", args.dep_b_so])
        check("Shared library: [libmyx_test_dep_a.so]" in r.stdout and
              "RUNPATH" not in r.stdout and "RPATH" not in r.stdout,
              "fixture: libmyx_test_dep_b.so has DT_NEEDED libmyx_test_dep_a.so and no RUNPATH")
    else:
        print("skip fixture DT_NEEDED precondition (readelf not installed)")

    with tempfile.TemporaryDirectory() as td:
        fx = Fixture(td, args.game_so, libs)
        bad_dep = write(os.path.join(td, "garbage.so"), b"not an ELF object")
        chars = os.path.join(td, "chars")

        # ================================================ V0.1 compatibility
        v1 = fx.manifest(dict(V1_META), [], name="v1.json")
        v1_out = os.path.join(td, "v1.myxm")
        check(pack(args.pack, v1, v1_out).returncode == 0, "V0.1 manifest packs unchanged")
        r = run([sys.executable, args.inspect, v1_out])
        check(r.returncode == 0 and "schema: 1 (V0.1 package" in r.stdout,
              "V0.1 package inspects as schema 1 with no declarations")
        r = run([args.check, v1_out, "1"])
        check(r.returncode == 0 and "schema=1 license=- deps=0" in r.stdout,
              "C parser reports V0.1 package as schema 1 (no license, no deps)")
        r = run([args.launcher, "--check", v1_out])
        check(r.returncode == 0 and "License: not declared (V0.1 package)" in r.stdout,
              "launcher --check accepts V0.1 package and reports no license")
        r = run([args.check_api1, v1_out, "1"])
        check(r.returncode == 0, "API-level-1 parser accepts V0.1 package (compatibility)")

        # V0.1 manifests may list an ABI without a binary (the example game does)
        v1_abi = fx.manifest(dict(V1_META, abis="x86_64,arm64-v8a"), [], name="v1abi.json")
        v1_abi_out = os.path.join(td, "v1abi.myxm")
        check(pack(args.pack, v1_abi, v1_abi_out).returncode == 0,
              "V0.1 manifest with unbacked ABI in abis still packs")
        check(run([args.check, v1_abi_out, "1"]).returncode == 0,
              "V0.1 package with unbacked ABI in abis still opens in C")

        # ================================================ valid schema 2
        v2_out = os.path.join(td, "v2.myxm")
        r = pack(args.pack, fx.manifest(v2_meta(), [fx.dep_res("testdep"), fx.lic_res()],
                                        name="v2.json"), v2_out)
        check(r.returncode == 0, "valid schema-2 manifest packs (%s)" % r.stderr.strip())
        r = run([sys.executable, args.inspect, v2_out])
        check(r.returncode == 0, "schema-2 package passes myxm-inspect")
        check("  schema: 2" in r.stdout, "inspector reports schema 2")
        check("  license: GPL-3.0-only" in r.stdout, "inspector prints license")
        check("  license_file: LICENSE.txt (resource type text" in r.stdout,
              "inspector prints license_file with its resource type")
        check("  dependency: testdep version=1.0.0 license=MIT "
              "soname=libmyx_test_dep.so (bundled, resource dep/testdep" in r.stdout,
              "inspector prints each declared dependency with license and soname")
        r = run([args.check, v2_out, "1"])
        check(r.returncode == 0 and "schema=2 license=GPL-3.0-only deps=1" in r.stdout,
              "C parser reports schema 2 license and dependency count")
        r = run([args.check_api1, v2_out, "1"])
        check(r.returncode == 1 and "REJECTED code=11" in r.stdout,
              "API-level-1 parser refuses schema-2 package with bundled dependency (E_API)")
        r = run([args.launcher, "--check", v2_out])
        check(r.returncode == 0 and "License: GPL-3.0-only" in r.stdout and
              "dependency testdep 1.0.0 license=MIT" in r.stdout,
              "launcher --check prints license and dependency declarations")

        # ================================================ license_file type
        # Positive: a text resource is accepted by the packer and both readers.
        check(pack(args.pack, fx.manifest(v2_meta(), [fx.dep_res("testdep"), fx.lic_res("text")],
                                          name="lic_ok.json"),
                   os.path.join(td, "lic_ok.myxm")).returncode == 0,
              "license_file naming a TEXT resource packs")
        # Negative: every other type is refused by the packer...
        for tname in ("binary", "png", "other"):
            man = fx.manifest(v2_meta(), [fx.dep_res("testdep"), fx.lic_res(tname)],
                              name="lic_%s.json" % tname)
            out = os.path.join(td, "lic_%s.myxm" % tname)
            r = pack(args.pack, man, out)
            check(r.returncode != 0 and not os.path.exists(out) and
                  "must be a text resource" in r.stderr,
                  "packer refuses license_file of type %s" % tname)
        # ...and by both readers when assembled directly (parity).
        for tname, rtype in (("binary", 3), ("png", 1), ("other", 0)):
            out = os.path.join(td, "raw_lic_%s.myxm" % tname)
            meta = v2_meta()
            res = [{"name": "dep/testdep", "path": libs["testdep"], "type": "binary"},
                   {"name": "LICENSE.txt", "path": fx.lic, "type": tname}]
            raw_package(pack_mod, args.game_so, meta, res, out)
            r_c = run([args.check, out, "1"])
            r_py = run([sys.executable, args.inspect, out])
            check(r_c.returncode == 1 and "REJECTED" in r_c.stdout and
                  r_py.returncode == 1 and "REJECTED" in r_py.stdout,
                  "license_file of type %s rejected by C and inspector alike" % tname)
        out = os.path.join(td, "raw_lic_ok.myxm")
        raw_package(pack_mod, args.game_so, v2_meta(),
                    [{"name": "dep/testdep", "path": libs["testdep"], "type": "binary"},
                     {"name": "LICENSE.txt", "path": fx.lic, "type": "text"}], out)
        check(run([args.check, out, "1"]).returncode == 0 and
              run([sys.executable, args.inspect, out]).returncode == 0,
              "text license_file accepted by C and inspector alike")

        # ================================================ min_api rule
        r = pack(args.pack, fx.manifest(v2_meta(min_api="1"),
                                        [fx.dep_res("testdep"), fx.lic_res()], name="minapi1.json"),
                 os.path.join(td, "minapi1.myxm"))
        check(r.returncode != 0 and "require min_api >= 2" in r.stderr,
              "packer refuses bundled dependencies with min_api 1")
        out = os.path.join(td, "raw_minapi1.myxm")
        raw_package(pack_mod, args.game_so, v2_meta(min_api="1"),
                    [{"name": "dep/testdep", "path": libs["testdep"], "type": "binary"},
                     {"name": "LICENSE.txt", "path": fx.lic, "type": "text"}], out)
        check(run([args.check, out, "1"]).returncode == 1 and
              run([sys.executable, args.inspect, out]).returncode == 1,
              "readers reject bundled dependencies with min_api 1 (parity)")
        out = os.path.join(td, "raw_minapi3.myxm")
        raw_package(pack_mod, args.game_so, v2_meta(min_api="3"),
                    [{"name": "dep/testdep", "path": libs["testdep"], "type": "binary"},
                     {"name": "LICENSE.txt", "path": fx.lic, "type": "text"}], out)
        r_c = run([args.check, out, "1"])
        check(r_c.returncode == 1 and "code=11" in r_c.stdout and
              run([sys.executable, args.inspect, out]).returncode == 1,
              "min_api above the host level rejected by C (E_API) and inspector alike")
        # license-only schema 2 has no dependencies, so min_api 1 stays valid
        out = os.path.join(td, "license_only.myxm")
        raw_package(pack_mod, args.game_so, v2_meta(min_api="1", deps="", **{
            "dep.testdep.version": None, "dep.testdep.license": None,
            "dep.testdep.soname": None}),
                    [{"name": "LICENSE.txt", "path": fx.lic, "type": "text"}], out)
        check(run([args.check, out, "1"]).returncode == 0 and
              run([sys.executable, args.inspect, out]).returncode == 0,
              "license-only schema-2 package with min_api 1 accepted by C and inspector")
        r = run([args.check_api1, out, "1"])
        check(r.returncode == 0 and "schema=2 license=GPL-3.0-only deps=0" in r.stdout,
              "API-level-1 parser accepts license-only schema-2 package (declarations ignored)")

        # ================================================ packer refusals
        base_res = [fx.dep_res("testdep"), fx.lic_res()]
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
            ("missing bundled resource", v2_meta(), [fx.lic_res()]),
            ("schema-2 keys without meta_schema", v2_meta(meta_schema=None), base_res),
            ("unknown meta_schema", v2_meta(meta_schema="3"), base_res),
            ("abis lists ABI without binary", v2_meta(abis="x86_64,arm64-v8a"), base_res),
            ("license_file naming no resource", v2_meta(license_file="NOPE.txt"), base_res),
        ]
        for label, meta, res in refusals:
            man = fx.manifest(meta, res, name="refuse.json")
            out = os.path.join(td, "refuse.myxm")
            if os.path.exists(out):
                os.remove(out)
            r = pack(args.pack, man, out)
            check(r.returncode != 0 and not os.path.exists(out) and "invalid metadata" in r.stderr,
                  "packer refuses: %s" % label)

        # ================================================ parity: raw packages
        parity = [
            ("missing bundled resource", v2_meta(), [fx.lic_res()]),
            ("abis lists ABI without binary", v2_meta(abis="x86_64,arm64-v8a"), base_res),
            ("undeclared dependency key", v2_meta(**{"dep.ghost.version": "1.0.0"}), base_res),
            ("malformed license", v2_meta(license="GPL-3.0-only AND"), base_res),
        ]
        for label, meta, res in parity:
            out = os.path.join(td, "raw.myxm")
            res_dicts = [{"name": r_["name"], "path": r_["path"], "type": r_["type"]} for r_ in res]
            raw_package(pack_mod, args.game_so, meta, res_dicts, out)
            r_c = run([args.check, out, "1"])
            r_py = run([sys.executable, args.inspect, out])
            check(r_c.returncode == 1 and "REJECTED" in r_c.stdout,
                  "C parser rejects raw package: %s" % label)
            check(r_py.returncode == 1 and "REJECTED" in r_py.stdout,
                  "inspector rejects raw package: %s" % label)

        out = os.path.join(td, "raw_noschema.myxm")
        raw_package(pack_mod, args.game_so, v2_meta(meta_schema=None), base_res, out)
        check(run([args.check, out, "1"]).returncode == 1 and
              run([sys.executable, args.inspect, out]).returncode == 1,
              "readers reject schema-2 keys without meta_schema (both implementations)")
        out = os.path.join(td, "raw_contra.myxm")
        raw_package(pack_mod, args.game_so, v2_meta(meta_schema="1"), base_res, out)
        check(run([args.check, out, "1"]).returncode == 1 and
              run([sys.executable, args.inspect, out]).returncode == 1,
              "readers reject meta_schema 1 contradicting schema-2 keys")

        # ================================================ launcher: dependencies
        # Three bundled dependencies. depb needs depa, so depa is declared first.
        multi = deps_meta([dep_decl("depa", soname["depa"]),
                           dep_decl("depb", soname["depb"]),
                           dep_decl("testdep", soname["testdep"])],
                          name="Multi")
        multi_res = [fx.dep_res("depa"), fx.dep_res("depb"), fx.dep_res("testdep"), fx.lic_res()]
        multi_out = os.path.join(td, "multi.myxm")
        check(pack(args.pack, fx.manifest(multi, multi_res, name="multi.json"),
                   multi_out).returncode == 0, "package with three bundled dependencies packs")
        r = run([sys.executable, args.inspect, multi_out])
        check(r.returncode == 0 and r.stdout.count("  dependency: ") == 3,
              "inspector lists all three bundled dependencies")
        r = run([args.launcher, "--check", multi_out])
        check(r.returncode == 0 and r.stdout.count("  dependency ") == 3,
              "launcher --check lists all three dependencies")

        save = os.path.join(td, "save")
        r = launch(args.launcher, multi_out, save, chars, out=os.path.join(td, "multi.png"))
        check(r.returncode == 0 and "RESULT ok" in r.stdout,
              "multiple dependencies in declaration order: game starts (rc %d)" % r.returncode)
        loaded = re.findall(r"Loaded dependency '(\w+)' .*sha256 ([0-9a-f]{64})", r.stdout)
        order = [n for n, _ in loaded]
        check(order == ["depa", "depb", "testdep"],
              "dependencies loaded in declared order (%s)" % ", ".join(order))
        digests_ok = all(d == sha256_of(libs[n]) for n, d in loaded)
        check(digests_ok and len(loaded) == 3,
              "each loaded dependency is byte-identical to its bundled payload")
        check(os.path.isfile(os.path.join(save, "deps", soname["depb"])),
              "dependency depb extracted to save-root/deps/<soname>")

        # Declaration order is the only order: depb before depa fails to load.
        wrong = deps_meta([dep_decl("depb", soname["depb"]), dep_decl("depa", soname["depa"])],
                          name="Wrong")
        wrong_out = os.path.join(td, "wrong.myxm")
        check(pack(args.pack, fx.manifest(wrong, [fx.dep_res("depa"), fx.dep_res("depb"),
                                                  fx.lic_res()], name="wrong.json"),
                   wrong_out).returncode == 0,
              "packer accepts dependencies in any order (no dependency graph is validated)")
        png = os.path.join(td, "wrong.png")
        r = launch(args.launcher, wrong_out, os.path.join(td, "save_wrong"), chars, out=png)
        check(r.returncode == 6 and "dependency 'depb'" in r.stderr and
              "libmyx_test_dep_a.so" in r.stderr and "failed to load" in r.stderr,
              "depb listed before its dependency depa fails with a clear message (rc 6)")
        check("Launching" not in r.stdout and not os.path.exists(png),
              "failed dependency load: game does not start and writes no screenshot")

        # DT_NEEDED is not audited: depb declared alone (depa missing) packs and then fails.
        alone = deps_meta([dep_decl("depb", soname["depb"])], name="Alone")
        alone_out = os.path.join(td, "alone.myxm")
        check(pack(args.pack, fx.manifest(alone, [fx.dep_res("depb"), fx.lic_res()],
                                          name="alone.json"),
                   alone_out).returncode == 0,
              "undeclared DT_NEEDED: package still validates (DT_NEEDED is not audited)")
        r = launch(args.launcher, alone_out, os.path.join(td, "save_alone"), chars)
        check(r.returncode == 6 and "libmyx_test_dep_a.so" in r.stderr and
              "Launching" not in r.stdout,
              "undeclared DT_NEEDED: launch fails with the missing soname, game not started")

        # A corrupt bundled payload stops the launch before the game is loaded.
        corrupt = deps_meta([dep_decl("testdep", soname["testdep"])], name="Corrupt")
        corrupt_out = os.path.join(td, "corrupt.myxm")
        check(pack(args.pack, fx.manifest(corrupt, [fx.dep_res("testdep", path=bad_dep),
                                                    fx.lic_res()], name="corrupt.json"),
                   corrupt_out).returncode == 0,
              "packer accepts a non-ELF payload (ELF validity is checked at launch)")
        png = os.path.join(td, "corrupt.png")
        r = launch(args.launcher, corrupt_out, os.path.join(td, "save_corrupt"), chars, out=png)
        check(r.returncode == 6 and "failed to load" in r.stderr and
              "Launching" not in r.stdout and not os.path.exists(png),
              "corrupt dependency: launch refused, game not started, no screenshot")

        # Stale extracted files from an earlier run must not be loaded.
        stale_save = os.path.join(td, "save_stale")
        r = launch(args.launcher, multi_out, stale_save, chars)
        check(r.returncode == 0, "baseline run for stale-file test succeeds")
        deps_dir = os.path.join(stale_save, "deps")
        write(os.path.join(deps_dir, soname["testdep"]), b"stale garbage, not a library")
        write(os.path.join(deps_dir, "libmyx_test_stale.so"), b"left over from a removed package")
        r = launch(args.launcher, multi_out, stale_save, chars)
        loaded = re.findall(r"Loaded dependency '(\w+)' .*sha256 ([0-9a-f]{64})", r.stdout)
        check(r.returncode == 0 and [n for n, _ in loaded] == ["depa", "depb", "testdep"] and
              loaded[2][1] == sha256_of(libs["testdep"]),
              "stale dependency file overwritten: fresh bytes are the ones loaded")
        check(not os.path.exists(os.path.join(deps_dir, "libmyx_test_stale.so")),
              "stale file from a removed package deleted before extraction")

        # Symlinks in deps/ are removed, never followed: a link at a declared
        # dependency path must not let the launcher write outside deps/.
        link_save = os.path.join(td, "save_link")
        r = launch(args.launcher, multi_out, link_save, chars)
        check(r.returncode == 0, "baseline run for symlink test succeeds")
        link_deps = os.path.join(link_save, "deps")
        sentinel = write(os.path.join(td, "sentinel.txt"), "must not change")
        os.remove(os.path.join(link_deps, soname["testdep"]))
        os.symlink(sentinel, os.path.join(link_deps, soname["testdep"]))
        os.symlink(sentinel, os.path.join(link_deps, "libmyx_test_stale_link.so"))
        os.mkdir(os.path.join(link_deps, "leftover_dir"))
        r = launch(args.launcher, multi_out, link_save, chars)
        loaded = re.findall(r"Loaded dependency '(\w+)' .*sha256 ([0-9a-f]{64})", r.stdout)
        check(r.returncode == 0 and len(loaded) == 3 and loaded[2][1] == sha256_of(libs["testdep"]),
              "symlink at a declared dependency path: launch succeeds with the bundled bytes")
        with open(sentinel, "r") as f:
            check(f.read() == "must not change",
                  "symlink target outside deps/ is not written through")
        check(not os.path.islink(os.path.join(link_deps, soname["testdep"])) and
              not os.path.islink(os.path.join(link_deps, "libmyx_test_stale_link.so")),
              "symlinks in deps/ are removed")
        check(os.path.isdir(os.path.join(link_deps, "leftover_dir")),
              "subdirectories in deps/ are left alone (documented)")

        # Hidden (dot-prefixed) entries are stale too: they are removed, and a
        # hidden symlink must not let the launcher write outside deps/.
        hid_save = os.path.join(td, "save_hidden")
        r = launch(args.launcher, multi_out, hid_save, chars)
        check(r.returncode == 0, "baseline run for hidden-entry test succeeds")
        hid_deps = os.path.join(hid_save, "deps")
        hid_sentinel = write(os.path.join(td, "hidden_sentinel.txt"), "outside deps, untouched")
        hidden_file = os.path.join(hid_deps, ".stale_hidden_file")
        hidden_link = os.path.join(hid_deps, ".stale_hidden_link")
        write(hidden_file, b"hidden stale regular file")
        os.symlink(hid_sentinel, hidden_link)
        r = launch(args.launcher, multi_out, hid_save, chars)
        loaded = re.findall(r"Loaded dependency '(\w+)' .*sha256 ([0-9a-f]{64})", r.stdout)
        check(r.returncode == 0 and len(loaded) == 3,
              "hidden stale entries present: launch still succeeds")
        check(not os.path.lexists(hidden_file),
              "hidden stale regular file is removed from deps/")
        check(not os.path.lexists(hidden_link),
              "hidden stale symlink is removed from deps/")
        with open(hid_sentinel, "r") as f:
            check(f.read() == "outside deps, untouched",
                  "hidden symlink target outside deps/ is not written or removed")

        # A package without dependencies clears everything left in deps/.
        plain = os.path.join(td, "plain.myxm")
        raw_package(pack_mod, args.game_so, v2_meta(min_api="1", deps="", **{
            "dep.testdep.version": None, "dep.testdep.license": None,
            "dep.testdep.soname": None}),
                    [{"name": "LICENSE.txt", "path": fx.lic, "type": "text"}], plain)
        r = launch(args.launcher, plain, stale_save, chars)
        remaining = [f for f in os.listdir(deps_dir) if os.path.isfile(os.path.join(deps_dir, f))]
        check(r.returncode == 0 and "Dependencies: 0" in r.stdout and remaining == [],
              "dependency-free package runs and leaves no stale dependency files loaded")

        # ================================================ isolation (host tools)
        nm = shutil.which("nm")
        if nm:
            r = run([nm, "-D", "--defined-only", args.launcher])
            exported = [l.split()[-1] for l in r.stdout.splitlines()
                        if l.split() and (l.split()[-1].startswith("myx_") or
                                          l.split()[-1].startswith("m3_"))]
            check(r.returncode == 0 and not exported,
                  "host launcher exports no engine (myx_*/m3_*) symbols to games")
            r = run([nm, "-D", "--undefined-only", args.game_so])
            leaked = [l for l in r.stdout.splitlines() if "myx_" in l or "m3_" in l]
            check(r.returncode == 0 and not leaked,
                  "example game imports no engine symbols (only the Game API table)")
        else:
            print("skip host symbol isolation (nm not installed)")
        if readelf:
            r = run([readelf, "-d", args.game_so])
            needed = [l for l in r.stdout.splitlines() if "(NEEDED)" in l]
            engine = [l for l in needed if "myx" in l or "mini3" in l or "m3" in l]
            check(r.returncode == 0 and not engine,
                  "example game has no engine DT_NEEDED entries (%d runtime deps)" % len(needed))
        else:
            print("skip DT_NEEDED isolation (readelf not installed)")

    # ------------------------------------------------ license grammar parity
    # The Python rules (tools/myxm_meta.py) and the C parser must agree on every
    # input; each string is packed raw and checked by both readers.
    with tempfile.TemporaryDirectory() as td:
        fx = Fixture(td, args.game_so, libs)
        base_res = [{"name": "dep/testdep", "path": libs["testdep"], "type": "binary"},
                    {"name": "LICENSE.txt", "path": fx.lic, "type": "text"}]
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
            out = os.path.join(td, "lic.myxm")
            raw_package(pack_mod, args.game_so, v2_meta(license=lic), base_res, out)
            c_ok = run([args.check, out, "1"]).returncode == 0
            check(py_ok == c_ok, "license grammar parity: %r (python=%s, C=%s)" % (lic, py_ok, c_ok))

    print("checks run: %d" % checks)
    if failures:
        print("%d FAILURE(S)" % len(failures))
        sys.exit(1)
    print("package_schema: all tests passed")


if __name__ == "__main__":
    main()
