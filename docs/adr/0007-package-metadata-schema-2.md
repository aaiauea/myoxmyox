# ADR 0007: Package metadata schema 2 (license and dependency declarations)

- Status: Accepted
- Date: 2026-12-29
- Supersedes: nothing. Extends the METADATA section described in
  [docs/myxm-format.md](../myxm-format.md).

## Context

The `.myxm` format (V0.1) can carry exactly one native library per ABI and
nothing that describes the game's own license or the native code it depends on.
The audit for this change found:

1. Games cannot ship a second native library, so a game that needs a third-party
   shared library has no representation for it. Such a game could not be loaded
   at all, or would only work where the library happened to be installed.
2. Packages say nothing about the license of the game code, or of any
   third-party code inside the package. Distributors and players have no
   machine-readable answer.
3. `abis` is not checked against the BINARY table. The example game declares
   `x86_64,arm64-v8a` and ships only `x86_64`.
4. The Python packer and inspector apply fewer rules than the C parser.

The engine's own isolation (the host exports no engine symbols; games see only
the Game API table) is real but not enforced by any check. This ADR does not
change it; the new tests assert it.

## Decision

1. **No change to the binary layout.** The header, section table, METADATA TLV
   encoding, RESOURCES and BINARY bodies are byte-for-byte as in V0.1. A parser
   that understands V0.1 can still walk a schema-2 package.
2. **Schema is selected by a METADATA key.** `meta_schema = "2"` enables the new
   keys. Absence or `"1"` means V0.1 rules. Values above 2 are rejected with
   `MYX_PKG_E_VERSION`, the same code used for future format versions.
3. **New keys are reserved, not silently ignored.** `license`, `license_file`,
   `deps` and `dep.*` are rejected unless `meta_schema = "2"`. Without this rule
   a package could declare a dependency that the runtime quietly never loads.
4. **Dependencies are bundled resources.** Each declared dependency's shared
   library is a RESOURCES entry of type `binary` named `dep/<name>`, and its
   soname is declared explicitly. The launcher extracts and preloads it
   (`RTLD_GLOBAL`) before the game, so the game's `DT_NEEDED` resolves by soname.
   Only `bundled` is defined. System or fetched dependencies are deferred so the
   launcher never has to guess what the platform provides.
5. **Validation is strict and lives in the C parser.** The parser is the
   authority. `tools/myxm_meta.py` mirrors its rules for the packer and inspector,
   and the test suite checks parity on both valid and invalid input.
6. **The ABI list is checked in schema 2 only.** Applying it to V0.1 would reject
   packages that load today.
7. **Game API ABI is unchanged.** `MYX_API_VERSION` and
   `MYX_ENTRY_ABI_VERSION` stay at 1. The new accessors are host-side C functions
   in `package/myx_package.h`. The `myx_game_api` table is not touched.

## Versioning strategy

- `meta_schema` is the schema version. It is independent of `format_version`
  (the binary layout) and of `min_api` / `entry_abi` (the game-facing API).
- A new schema is added only with a new explicit `meta_schema` value. Existing
  values never change meaning.
- Readers reject any `meta_schema` they do not implement. A reader that
  implements schema N must accept every schema below N.
- `format_version` is bumped only if the binary layout changes. Schema 2 does
  not bump it.

## Amendment (2026-12-29, corrective review): API level for bundled dependencies

The original decision left V0.1 runtimes able to load a schema-2 package without
its dependencies. This amendment closes that gap using the existing `min_api`
field. No format change is needed.

Options considered:

1. **Refuse all schema-2 packages in V0.1 runtimes via `format_version` 2.**
   Rejected: breaks the V0.1 reader for all packages, including license-only ones
   that are safe to load.
2. **A new METADATA key such as `requires = bundled-deps`.** Rejected for now:
   it adds a format concept when `min_api` already expresses "minimum runtime
   capability".
3. **Use `min_api` with a new level.** Chosen. Level 2 means "the runtime loads
   bundled schema-2 dependencies". The rules:
   - A package with one or more dependencies must declare `min_api >= 2`. The
     packer and every validator enforce this (`MYX_PKG_E_DEPENDENCY`).
   - Level-1 runtimes already refuse `min_api` above 1 (`MYX_PKG_E_API`), so they
     refuse dependency packages instead of loading them without their dependencies.
   - The desktop host is built at level 2 (`MYX_RUNTIME_API_LEVEL=2`, applied to
     the `myx_package` target only). Android compiles `package/myx_package.c`
     itself and keeps level 1, so it refuses dependency packages until its
     launcher loads dependencies.
   - Existing values are not changed in meaning. Level 1 still means V0.1.
     Before this amendment, every runtime refused `min_api` 2, so no package that
     could load before changes behaviour.

Limits: the guarantee depends on runtimes enforcing `min_api`, as V0.1 runtimes
do. A reader that ignores `min_api` is outside the guarantee. License declarations
are not covered by the guarantee: a V0.1 runtime ignores them, and that is
harmless because no runtime behaviour depends on them.

Verification: `tests/test_package.c` (level-2 parser), and `tests/test_package_schema.py`
through `myxm_check_api1`, a parser built at level 1 from the same sources. The
latter shows that a level-1 runtime refuses a dependency package with `E_API`,
and accepts a license-only package.

## Alternatives rejected

- **Bump `format_version` to 2.** Breaks every V0.1 reader that checks
  `format_version > 1`, which is the entire installed base. Not necessary: the
  change is additive at the metadata level.
- **One BINARY entry per dependency.** Would conflict with the one-library-per-ABI
  rule that the loader and tests rely on.
- **Free-text `license` without validation.** Would make the license field
  decorative. The grammar check is syntax only; it does not decide whether a
  license is correct.

## Consequences

- Schema-2 packages are backward compatible for installed V0.1 runtimes at the
  byte level. Packages with bundled dependencies are refused by V0.1 runtimes
  (see the amendment). License-only schema-2 packages load unchanged.
- The packer refuses invalid manifests, so a bad package is not produced by the
  supported tool path.
- Tests: `tests/test_package.c` (C matrix), `tests/test_package_schema.py`
  (packer, inspector, launcher dependency loading, level-1 compatibility, parity,
  and isolation).
- Legal meaning of the declarations is out of scope. `docs/licensing.md`
  explains what the metadata does and does not establish.
