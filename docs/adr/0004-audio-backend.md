# ADR 0004: Audio backend

- Status: Accepted (scope-limited)
- Date: 2026-12-06
- Context

  Section 5 requires a minimal sound API: load/play short SFX, loop music,
  volume control. Candidates: Oboe/AAudio (Android), miniaudio (portable,
  single-header). The sandbox cannot fetch Oboe/miniaudio over the network
  (only GitHub, npm, PyPI mirrors are reachable, and no `apt` access), so a
  fully working audio backend cannot be built and verified here.

- Decision

  - The Game API **declares** the audio surface (`myx_audio_*` functions) so the
    ABI is stable, but the V0.1 host/Android implementation is a **no-op
    backend** that returns success codes without producing sound. We do NOT
    stub fake "playing" behaviour beyond acknowledging the call.
  - The recommended backend for a real build is **miniaudio** (single-header,
    permissively licensed, works on Android + desktop). This is recorded as the
    next implementation step; it is NOT vendored or wired in V0.1.

- Consequences

  - Audio is present in the ABI/API contract but silent in V0.1. We state this
    honestly rather than fabricating playback. The example game calls the audio
    API and is forgiving when it is silent.
  - No extra dependency is added in V0.1, keeping the build minimal as required.

- References

  - API surface: `game_api/myx_game_api.h` (`audio_play_sfx`,
    `audio_play_music`, `audio_set_volume`; no-op implementations in
    `runtime/myx_runtime.cpp`).
  - Backend plan: documented in `docs/building.md` (future work).
