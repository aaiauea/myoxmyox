# ADR 0001: Native code loading mechanism for `.myxm` games

- Status: Accepted
- Date: 2026-12-06
- Context

  `.myxm` packages contain untrusted native shared libraries. We must choose how
  the Android app loads and executes them, respecting Android's restrictions on
  executing downloaded/imported native code (executable mappings from
  app-writable locations, `dlopen` behaviour by target SDK, and Play Store
  policy).

- Decision

  On Android, game shared libraries are extracted into the app's internal,
  private storage (`getCodeCacheDir()` / a private subdirectory) and loaded with
  `dlopen()` via the NDK. Internal private storage is not world-writable and is
  treated by Android as a trusted location for the app's own code, which avoids
  the `execmem` / `W^X` problems of mapping code from a generic writable path.
  Each game runs in its **own Android process** (a dedicated `GameActivity`/
  process) so a crash in game code is isolated from the launcher; the launcher
  shows a "game crashed" screen and offers to share the log.

  On the host (desktop Linux) build used for development and CI, game binaries
  are plain `.so` files loaded with POSIX `dlopen()` into a separate harness
  process, matching the Android isolation model as closely as the host allows.

- Consequences

  - We do NOT claim any sandbox beyond process isolation + the Android app
    sandbox. V0.1 offers no real sandboxing; this is stated in the UI on first
    import and in the docs.
  - The `permissions` field in a package is **declarative only**: the runtime
    grants nothing the API does not already provide (no network, no arbitrary
    filesystem access). This is documented and enforced by a minimal API surface.
  - Forward-compatible: the loader validates ABI, API level, and that a valid
    entry point is present *before* `dlopen`/`dlsym`.

- References

  - See `docs/mini3-integration.md` (rendering) and the package loader in
    `launcher/` + `runtime/`.
