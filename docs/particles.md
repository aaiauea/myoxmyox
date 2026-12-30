# Particles

Myoxmyox has one particle system, owned by `MyxRenderer`
(`renderer/myx_particles.h`, `renderer/myx_renderer.cpp`). It is not a
second renderer: CPU particles are submitted as ordinary Mini3 draw items
(camera-facing billboards) through the active backend, and GPU particles
are drawn by the active backend inside its frame pass. The same emitters
work on the software backend, the GLES3 backend, and any future backend
that implements the neutral backend interface.

## Layers

| Layer | Entry points |
| --- | --- |
| C++ core | `myx::ParticleSystem`, `myx::ParticleEmitter`, `myx::ParticleEmitterDesc` in `renderer/myx_particles.h` |
| Renderer | `MyxRenderer::particles()`, `MyxRenderer::update_effects(dt)` |
| Game API | `particle_emitter_create` … `particle_system_set_paused` (appended tail of `game_api/myx_game_api.h`) |

Game API handles (`myx_particle_emitter`) are opaque and world-owned: the
runtime frees them when the world is reset or destroyed. A destroyed handle
must not be reused. Descriptors are `struct_size`-gated, so older modules
keep working against newer runtimes.

## Emitter configuration

`ParticleEmitterDesc` / `myx_particle_emitter_desc` fields:

- **Pose**: `position` + `rotation`, or `anchor_node` (borrowed scene
  node; the node's world pose wins and `position`/`rotation` are ignored).
  `set_position` / `set_rotation` move a free emitter at runtime.
- **Emission**: `emission_rate` (particles/second, fractional budget is
  carried between frames), `emitting` toggle, and `burst(n)` (returns
  the accepted count; when the pool is full the excess is dropped — the
  GPU is forwarded only accepted spawns, so GPU and shadow populations
  agree).
- **Lifetime**: per-particle lifetime drawn from
  [`lifetime_min`, `lifetime_max`].
- **Motion**: initial `velocity` ± `velocity_spread`, spawn offset
  ± `position_spread`, constant `acceleration`, `gravity_scale`
  (multiplies the system gravity, default `(0, -9.81, 0)`), and `damping`
  (1/s exponential velocity damping).
- **Appearance over life**: size, color (RGBA), and rotation are each
  interpolated from a begin range to an end range by age/lifetime;
  `angular_velocity` spins the billboard.
- **Capacity**: fixed-size pool, clamped to `[1, 1<<20]` on CPU. Overflow
  never evicts live particles; excess spawns are dropped and counted in
  `dropped_count()`.
- **Texture**: borrowed `m3_texture*` (or Game API texture handle). The
  texture must outlive the emitter. `nullptr` means vertex-color quads.
- **Space**: `World` (particles keep world positions when the emitter
  moves) or `Local` (particles follow the emitter transform).
- **Seed**: deterministic splitmix64 RNG. `reset(seed)` clears the pool
  and replays the same spawn sequence for a given seed.

Validation: non-finite values, negative ranges, and `min > max` ranges are
rejected at creation (`nullptr`), rather than producing a half-working
emitter.

## Pause, clear, manual vs automatic update

- Per emitter: `pause()` / `resume()` (freezes simulation and emission;
  rate budget does not accumulate while paused), `clear()` (kills all
  particles), `reset(seed)`. Clear semantics are identical on CPU and GPU
  emitters: live particles are destroyed, queued-but-unspawned GPU spawns
  (bursts/shadow spawns not yet forwarded) are discarded so nothing can
  respawn after the clear, and the renderer zeroes the GPU emitter's
  transform-feedback buffers in place at its next service point
  (buffers are reused, not recreated; backends without an in-place clear
  instead get their binding recreated). `reset(seed)` is clear + reseed.
  Bursts issued after the clear queue and spawn normally.
- The runtime advances effects automatically once per tick, after physics
  and before `on_render`. Calling `particle_system_update(world, dt)`
  manually advances immediately and suppresses that frame's automatic
  step, so effects are never simulated twice in one frame. Pausing the
  system (`particle_system_set_paused`) freezes everything with no
  catch-up debt when resumed.
- `particle_system_set_gravity` sets the shared gravity vector (existing
  GPU emitters are updated in place, not recreated).

## Simulation modes and honesty about the GPU path

`simulation` (`MYX_PARTICLE_SIM_AUTO/CPU/GPU`) is a *request*:

- **AUTO** uses GPU simulation when the active backend advertises it.
- **CPU** always uses the CPU pool.
- **GPU** uses GPU simulation when available; otherwise it falls back to
  CPU simulation. It never silently pretends.

The actual path is observable: `ParticleEmitter::gpu_simulated()` /
`particle_emitter_is_gpu_simulated` returns true **only** when a GPU
binding is live for that emitter on the active backend. The software
backend never reports GPU simulation.

When the active backend is switched (or resources are invalidated), GPU
bindings are destroyed first and the emitter continues on its CPU shadow
pool (below) — no stale handles survive a backend switch.

While an emitter is GPU-bound, its CPU pool keeps simulating as a shadow
(same emission budget and bursts; spawn counts are forwarded to the GPU
pass). The shadow is not bit-identical to the GPU pool (different RNG), so
it is an approximation, but it means a frame rendered by a fallback
backend (e.g. a skybox the GPU primary cannot draw) shows live particles
from the shadow instead of silently dropping the emitter, and switching
backends never empties a live emitter. Runtime gravity changes are pushed
to bound GPU emitters via the backend `set_gravity` op, so CPU and GPU
emitters follow the same gravity configuration.

### GLES3 transform-feedback path

The GLES3 backend (`renderer/gles/m3_gles_backend.c`) simulates particles
on the GPU with transform feedback (GLES 3.0; no compute shader or
GLES 3.1 requirement):

- Two interleaved state buffers ping-pong through a transform-feedback
  update shader written with an in-shader hash RNG seeded per emitter and
  per frame.
- Transform contract, applied exactly once: world-space emitters spawn
  through the emitter pose into world coordinates and render with an
  identity model; local-space emitters simulate in emitter-local
  coordinates and the render pass applies the emitter pose as the model
  matrix, so they follow emitter translation/rotation just like the CPU
  path.
- Spawning uses a rotating cursor window: each frame `spawn_count` slots
  starting at the cursor are respawned. If a slot in the window is still
  alive GPU-side, that spawn is dropped (the same drop semantics as CPU
  overflow, counted on the CPU side by `dropped_count()` when the emitter
  is GPU-driven).
- Rendering is instanced billboards with alpha blending and depth test,
  no depth write.
- GPU capacity is capped at 65536 particles per emitter.
- The capability flags (`MYX_RENDERER_BACKEND_GPU_PARTICLES`,
  `particle_ops`) are advertised **only** when the full transform-feedback
  function table is present in the GL function set.

Differences to be aware of: GPU and CPU paths share the descriptor and
spawn-budget accounting, but their random sequences are not bit-identical
(the GPU uses its shader hash RNG), and the GPU spawn-window drop described
above has no exact CPU equivalent. Deterministic replay (`reset(seed)`)
is guaranteed for the CPU path.

## Counting particles

`particle_emitter_count` is the CPU pool's alive count. For a
GPU-simulated emitter that pool is the shadow simulation, so the value is
an estimate of the GPU count (same spawns, different RNG/expiry timing),
never a silently-zero placeholder while shadow particles are alive.
`particle_emitter_gpu_count` returns the exact count for CPU emitters and
`-1` (unavailable) for GPU-simulated emitters, because an exact GPU count
would need a transform-feedback readback; it never fabricates a zero.

## CPU rendering

CPU particles are written into a per-emitter billboard mesh each frame it
changes (camera right/up from the active camera) and submitted as a normal
draw item with an unlit, alpha-blended material. Per-vertex alpha and
material opacity/blend mode are Mini3 features added for this subsystem
(see `docs/mini3-integration.md`).

## Limitations

- No per-particle collision, trails, sub-emitters, or attractors.
- One texture/material per emitter; emitters are drawn per emitter (no
  cross-emitter batching).
- Billboard particles have no depth sorting between particles of the same
  emitter; overlapping translucent particles may composite in pool order.
- GPU path: see spawn-window and RNG notes above. CPU fallback is
  automatic whenever the GPU path or its binding is unavailable.
- GPU resumption after fallback: GPU dt owed during fallback frames is
  replayed in bounded substeps of at most 0.05s (no single huge step)
  once the GPU pass runs again, up to a documented 2s debt cap; time
  beyond the cap is dropped explicitly (the CPU shadow always advances
  in full, so fallback rendering itself never lags — only GPU catch-up
  after very long fallback periods is bounded). Debt is tracked
  **per emitter binding**: it accrues only while that emitter's GPU
  binding exists and neither the system nor the emitter is paused, so a
  newly created GPU emitter never inherits time from before its
  creation, and destroying the last GPU emitter leaves no stale debt.
