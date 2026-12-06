# ADR 0003: Game process isolation and crash handling

- Status: Accepted
- Date: 2026-12-06
- Context

  A `.myxm` is untrusted native code. A game crash (segfault, abort, uncaught
  signal) must not take down the launcher, and the user must be returned to the
  launcher with a clear message and a way to share the crash log.

- Decision

  - Each game runs in its own Android process (separate `GameActivity`,
    `android:process=":game"`-style). The launcher starts the game process and
    waits; on process death (non-zero exit / signal) it shows a "Game crashed"
    screen.
  - On the host harness, the game `.so` is loaded in a dedicated **fork()ed
    child process** (`launcher/host_launcher.cpp`: `run_game` forks, the child
    dlopens the game and drives the loop, the parent `waitpid()`s). A crash in
    the child cannot take the harness down; the parent reports "GAME CRASHED
    (signal N)" and points at the crash log. The harness exit code 5
    distinguishes a crashed game from other failures.
  - The runtime installs a signal handler (`SIGSEGV`, `SIGABRT`, `SIGILL`,
    `SIGFPE`, `SIGBUS`) in the game process that writes a minimal crash report
    (signal, game id) to the per-game log directory before the process
    terminates.

- Consequences

  - True OS-level isolation on Android; on the host we approximate it with a
    child process. There is no in-process sandbox.
  - Crash reports are best-effort and cannot recover game state.

- References

  - Runtime signal handler: `runtime/myx_runtime.cpp`
    (`myx_runtime_install_crash_handler`).
  - Host supervision (fork + waitpid): `launcher/host_launcher.cpp`.
  - Android process split: `platform/android` (skeleton; see docs/building.md
    for its verification status).
