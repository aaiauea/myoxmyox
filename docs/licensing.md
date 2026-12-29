# Licensing — Myoxmyox V0.1

This document explains how licensing applies to the Myoxmyox engine, to games
packaged as `.myxm`, and to third-party code. It is an engineering description of
what the project does and what it records. **It is not legal advice, and it does
not decide any legal question.** Where the law is unsettled, this document says so.

## 1. Two kinds of boundary

| | Technical isolation | Legal licensing |
|---|---|---|
| What it is | Separate packages, separate binaries, dynamic loading, a supervised child process, and a function-table C ABI | Copyright licenses that apply to code, and the obligations they impose on whoever copies, modifies, or distributes it |
| What it does here | Lets a game be built, tested, and distributed as its own file; limits what the game can call | Determines what a recipient may do and what a distributor must provide |
| What it does **not** do | It does not by itself decide whether a game is a derivative work, and it does not by itself avoid or satisfy any GPL obligation | — |

Packaging, dynamic linking and process isolation are **engineering choices**. They
make games separable and make the interface explicit. Whether separate
programs that communicate at arm's length form a single work under copyright
law depends on facts and on jurisdiction, and it is not settled by the file
format. Do not read the technical boundaries below as a legal conclusion.

Facts the project has verified (see `tests/test_package_schema.py`):

- The desktop host exports no `myx_*` or `m3_*` dynamic symbols to games.
- The example game (`examples/hello_character`) imports no engine symbols. Its
  only runtime dependency is the C library. It reaches the engine only through
  the `myx_game_api` function table passed at load time.

## 2. Engine licensing

- Myoxmyox (runtime, rendering wrapper, physics, character system, package tools,
  host launcher, Android app code) is licensed under **GNU GPL-3.0-only**. There is
  no dual license. Every source file carries
  `SPDX-License-Identifier: GPL-3.0-only`.
- The full license text is in [LICENSE](../LICENSE).
- The Game API headers in `game_api/` are also marked `GPL-3.0-only`. See
  section 3.2 — this is the most important open licensing question for game
  developers.

## 3. Game licensing

### 3.1 What a game package declares

A `.myxm` package with `meta_schema = "2"` declares its own license:

- `license` — an SPDX-style expression for the game's code.
- `license_file` — optionally, a resource holding the full license text.
- `deps` and `dep.<name>.{version,license,soname}` — each third-party native
  library the game ships, with its license.

See [docs/myxm-format.md](myxm-format.md#metadata-schema-schema-1--v01-schema-2--license-and-dependencies).
The validator checks that these declarations are well formed and consistent. It
**does not verify** that a license is the correct one, that it is compatible with
the engine, or that the declarations are complete. Those remain the publisher's
responsibility. Packages without schema 2 are reported as
`License: not declared`.

### 3.2 Open question: are games derivative works of the engine?

**This is unresolved. The project does not assert a conclusion.**

- A game is a separate native shared library, loaded at runtime, and it calls
  only through a versioned C function table. It does not link against, or
  `#include`, Myoxmyox runtime source.
- However, the public Game API headers (`game_api/myx_game_api.h`,
  `game_api/myx_2d.h`) are `GPL-3.0-only`, and the example game compiles against
  them. Whether that header license applies to a game that merely compiles against
  the headers is itself a question for the maintainers and counsel.

Options the maintainers have not yet decided between:

1. Keep the headers under GPL-3.0-only. Game authors should then assume their
   game must be GPL-compatible if they distribute it.
2. Release the headers under a separate, permissive license or with an explicit
   exception, so that game authors can choose their own license. This would be a
   licensing decision that requires maintainer and legal review. It has **not**
   been made in this change.

Until the question is resolved, game authors who need certainty should treat the
headers as GPL-3.0-only and seek their own legal advice before any commercial
distribution.

### 3.3 Game authors' choices

- A game author may choose the license of their own code, subject to the
  question in section 3.2.
- A game that bundles a copyleft dependency (for example a GPL library) takes on
  that dependency's obligations for the package as distributed. The package
  format records the declaration; it does not change the obligation.
- Keeping a game in a separate, dynamically loaded file is a design choice. It is
  not, by itself, a legal guarantee of any particular license outcome.

## 4. Third-party dependency licensing

### 4.1 Engine-vendored components

| Component | License | Where | Notes |
|-----------|---------|-------|-------|
| **mini3** (`aaiauea/mini3`) | MIT (`third_party/mini3/LICENSE`) | Vendored in `third_party/mini3`, with local patches (ADR 0006) | Used by the engine for 3D rendering, math, and physics helpers. MIT is permissive; its copyright and permission notice must be kept. Notice is in `THIRD_PARTY_NOTICES`. |
| **stb_image / stb_image_write** (`nothings/stb`) | Public domain or MIT (at the user's option; see the headers) | `third_party/stb/` | PNG decode and encode. |

### 4.2 Build and platform dependencies (not vendored)

| Component | License | Where | Notes |
|-----------|---------|-------|-------|
| Kotlin stdlib (`kotlin-bom` 2.1.21) | Apache-2.0 | Resolved by Gradle at build time for the Android app | Included in the APK. |
| AndroidX AppCompat 1.7.0 | Apache-2.0 | Resolved by Gradle at build time | Included in the APK. |
| CMake, GCC/Clang, Python, Android SDK/NDK | Various | Build tools, not distributed | Not part of the shipped product. |

These entries are listed in `THIRD_PARTY_NOTICES`. Apache-2.0 requires that a
NOTICE file from the upstream project be preserved where one exists. Confirm the
exact notice set for each distributed APK before release.

### 4.3 Game-declared dependencies

Each game declares its own bundled dependencies in its package (section 3.1).
The engine does not bundle or vet them, and it does not guarantee their
compatibility with GPL-3.0-only. The publisher must include each dependency's
license text and any source or notice its license requires.

## 5. Distribution responsibilities

### 5.1 Distributing Myoxmyox (engine, host or Android app)

- Provide the GPL-3.0-only license text and the corresponding source for the
  engine, as GPL-3.0 requires.
- Keep `THIRD_PARTY_NOTICES` current with every vendored component and its
  license text, and keep Apache-2.0 NOTICE files where they exist.
- Do not strip mini3's or stb's license notices.

### 5.2 Distributing a game package

- Set `license` truthfully and ship the full license text, through `license_file`
  or alongside the package.
- Declare each bundled dependency with its version and license, and ship that
  dependency's license text and any source or notice it requires.
- Check the obligations of anything the game links, bundles, or depends on. That
  includes the GPL question in section 3.2.
- Follow the rules of any platform that distributes the game. Store terms can
  impose requirements in addition to the licenses above.

### 5.3 Running a game

The launcher runs each game in a supervised child process (ADR 0003) and reports
its license and dependency declarations (`host_launcher --check`). The user
receives the declarations. Their accuracy is the publisher's responsibility.

## 6. What the metadata does and does not establish

The package metadata records what the publisher **states**. The validator checks
**form**: that a license expression is syntactically valid, that each declared
dependency has a version, license and soname, and that the bundled payloads match
the declarations. The validator does **not** check:

- whether a license identifier is an official SPDX identifier (it checks syntax only),
- whether a declared license is correct or complete,
- whether licenses are compatible with one another, or with GPL-3.0-only,
- whether the engine and a game form a single work,
- whether every native library a game needs is declared. The validators do not
  parse ELF files or audit `DT_NEEDED`. A missing library is detected only at
  launch (see [docs/myxm-format.md](myxm-format.md#what-schema-2-verifies-and-what-it-does-not)).
  Declaring a dependency therefore does not prove that the dependency set is
  complete, and does not establish what any bundled library is licensed under.

## 7. Summary of open items

1. Decide the license of the Game API headers (section 3.2).
2. Confirm the notice set for the Android APK (section 4.2).
3. Obtain legal review before any commercial game distribution (sections 3.2 and 5).

## 8. What we will not do

- We will not relicense Myoxmyox or offer a commercial or dual license.
- We will not strip or obscure mini3's or stb's license notices.
- We will not describe packaging, dynamic loading, or process isolation as
  removing GPL obligations.
