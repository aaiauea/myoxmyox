# Licensing — Myoxmyox V0.1

## Myoxmyox license

Myoxmyox is licensed under **GNU GPL-3.0-only**. There is no dual licensing.
Every source file carries an SPDX header:

```
SPDX-License-Identifier: GPL-3.0-only
```

A `THIRD_PARTY_NOTICES` file lists each bundled third-party component, its
license, and its upstream location.

## Bundled dependencies and their licenses

| Component | License | Compatibility with GPL-3.0-only | Notes |
|-----------|---------|----------------------------------|-------|
| **mini3** (`aaiauea/mini3`) | **MIT** (see `third_party/mini3/LICENSE`) | **Compatible.** MIT is a permissive license; combining MIT-licensed code into a GPL-3.0-only work is permitted, provided the MIT copyright + permission notice is preserved (it is, in `THIRD_PARTY_NOTICES`). | Vendored read-only. Myoxmyox **wraps** it and never modifies it (ADR 0005). GPL-3.0-only is preserved for the Myoxmyox work itself. |
| **stb_image / stb_image_write** (`nothings/stb`) | **Public Domain / MIT** (dual, see `third_party/stb/*.h`) | **Compatible** (public-domain dedication). | Used for 2D texture PNG decoding and screenshot export. |

### Are games built against the Game API derivative works? (open question)

**This is an open legal question; we do not assert a conclusion.** The honest
position:

- The Game API is a stable, versioned **C ABI** (a function-pointer table passed
  to the game at load time). A `.myxm` game is a separate native shared library
  that is *dynamically* loaded by the Myoxmyox runtime and only ever calls
  through that table; it does **not** link against, statically incorporate, or
  `#include` Myoxmyox runtime source.
- Under current copyleft analysis (e.g., the FSF's position on plugins and the
  "mere aggregation" vs. "derivative work" distinction), a program that merely
  communicates with a GPL'd program at runtime through an arm's-length interface
  is generally **not** considered a derivative work, and the GPL does not require
  such separate programs to be licensed under the GPL. The versioned,
  language-neutral function-pointer ABI described here is designed to keep games
  at that arm's length.
- However, this is **not legal advice**, and the determination can depend on
  jurisdiction, on how tightly coupled the game is to Myoxmyox internals, and on
  future changes to the interface. We therefore:
  1. State plainly that **whether a game is a derivative work is unresolved** and
     must be confirmed by counsel for any commercial distribution.
  2. Keep the ABI language-neutral and stable so games remain independent
     programs by construction.
  3. Recommend that game authors who want maximum clarity license their games
     under a GPL-compatible terms or keep them as separate, dynamically-loaded
     binaries.

We do **not** claim that games are automatically free of GPL obligations, nor
that they are automatically bound by them.

## What we will not do

- We will not relicense Myoxmyox or offer a commercial/dual license.
- We will not strip or obscure mini3's or stb's license notices.
