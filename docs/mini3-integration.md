# mini3 integration report — Myoxmyox V0.1

This document reports what mini3 (`aaiauea/mini3`, version `0.1.0`) actually
provides, what it does **not** provide, and how Myoxmyox wraps it. It is based on
a direct read of mini3's public headers
(`third_party/mini3/include/mini3/*.h`) and a successful headless render of a lit
cube through the `software` backend.

mini3 is vendored read-only under `third_party/mini3` (see `THIRD_PARTY_NOTICES`).
Myoxmyox **wraps** it and never modifies it.

## What exists (used by Myoxmyox)

| Capability            | API                                                                 | Notes |
|-----------------------|---------------------------------------------------------------------|-------|
| Math                  | `m3_vec3`, `m3_quat`, `m3_mat4` (compose, inverse, perspective, look_at, normal matrix) | Right-handed, column-major. Solid. |
| Scene graph           | `m3_scene_*`, `m3_node_*` (parent/child, TRS transforms, drawables, depth-first walk) | World matrices computed lazily and correctly. |
| Geometry              | `m3_mesh_*`; built-ins `m3_mesh_cube`, `m3_mesh_sphere`, `m3_mesh_plane`; custom meshes via `m3_mesh_create_with_uvs` | Cube is per-face split (24 verts/36 idx) → correct flat shading. UVs supported. |
| Materials             | `m3_material_*`; modes `M3_SHADING_FLAT` (faceted) and `M3_SHADING_GOURAUD` (per-vertex lit) | Diffuse color + borrowed texture. No shader source in the core. |
| Textures (immutable)  | `m3_texture_create`, `m3_texture_sample`, filter/wrap, width/height/format accessors | **Immutable**: no runtime pixel update. See ADR 0002. |
| Cameras               | `m3_camera_*` (perspective + look_at, view/proj/view_proj matrices) | Perspective only. |
| Lighting              | `m3_lighting_*` (ambient + up to 4 directional lights) | No point lights, shadows, or PBR. |
| Frame                 | `m3_frame_build(scene, camera, lighting)` → draw list with world matrices | `m3_frame_append` for manual scenes. |
| Renderer contract     | `m3_renderer_interface` vtable (create/destroy/set_viewport/geometry/shader/begin/submit/end) | The **only** coupling between core and backends. |
| Backends              | `mock` (call recorder, tests), `software` (CPU rasterizer → in-memory framebuffer, PPM export), `webgl2` (JavaScript, browser only) | **No native GL/GLES backend.** See below. |

### Software backend (what we use on host/CI)

`backends/software/m3_software.*`: a zero-dependency CPU rasterizer implementing
the full renderer contract — perspective-correct interpolation, z-buffer,
flat + Gouraud shading. It writes into an in-memory framebuffer and exposes:
- `m3_software_viewport_size`
- `m3_software_get_pixel(backend, x, y, rgb[3])`
- `m3_software_nontrivial_pixel_count` (pixels differing from clear color)
- `m3_software_write_ppm(backend, path)` (P6 binary PPM export)

Myoxmyox reads the framebuffer and converts RGB floats → 8-bit → PNG (via stb)
for the desktop harness and for test assertions.

## What does NOT exist (gaps Myoxmyox must own)

mini3 is a **renderer core only**. The following are out of mini3's scope and are
implemented by Myoxmyox:

1. **Windowing / presentation.** No `GLSurfaceView`, no SDL, no swapchain.
   Myoxmyox owns the window (Android `GLSurfaceView`/`Surface`; host framebuffer
   + PNG). mini3 never presents.
2. **Input.** None. Myoxmyox owns touch/gamepad/keyboard and feeds the game via
   the Game API input callback + pollable state (see `game_api`).
3. **Audio.** None. Myoxmyox owns the (silent in V0.1) audio backend (ADR 0004).
4. **Text / fonts / GUI.** None. All launcher UI, skin-editor canvas, and
   settings are Myoxmyox + Android framework code.
5. **Runtime texture upload.** Textures are immutable (ADR 0002). Myoxmyox's
   `TextureWrap` layer (in `runtime/myx_runtime.cpp`) recreates the `m3_texture`
   on update and re-attaches it to the material. Cost is trivial at 32×32 per
   part.
6. **Native GPU backend.** **Critical gap**: mini3 ships only a CPU `software`
   backend for native targets and a JS `webgl2` backend. There is **no OpenGL/
   Vulkan/AGL backend for Android or desktop.** See ADR 0005.

## The critical gap: no native GPU backend

For the V0.1 prototype, Myoxmyox uses the **software backend** on the host and
in CI. It is a genuine, working rasterizer — the whole pipeline
(scene → frame → render → pixels) executes and is verifiable without a GPU, which
is exactly what lets the acceptance criteria be demonstrated on host. It is,
however, **not fast enough for the 60 FPS target**; that target is an aspiration
for a future mini3 GLES backend.

### Recommended Android path (next step, not in V0.1)

Implement a new mini3 backend (`backends/gles/m3_gles.c`) that satisfies
`m3_renderer_interface` using OpenGL ES 3.x against an Android `Surface`, and
select it in `renderer/myx_renderer.cpp` via a `MYX_BACKEND_GLES` build flag. The
rest of Myoxmyox (scene building, game API, character model) is unchanged because
it only talks to mini3 through the renderer contract.

## How Myoxmyox wraps mini3

- `renderer/myx_renderer.*` — owns one software-backend instance and a geometry
  cache, and renders an externally-owned `m3_scene`/`m3_camera`/`m3_lighting`
  through the `m3_renderer_interface` contract (backend selection is isolated
  behind this wrapper; a `MYX_BACKEND_GLES` selection can be added later).
  Exposes `render`, `read_pixels`, and `write_png` to the runtime.
- `runtime/myx_runtime.cpp` (`TextureWrap` + `api_texture_update`) — texture
  wrapper with recreate-and-reattach on pixel change (ADR 0002), bridging the
  live skin editor to mini3.
- `runtime/myx_runtime.cpp` (`api_build_character_model`) — builds the six-box
  humanoid + hat as mini3 nodes from a `myx_character`, applying per-part skin
  textures and hat tint.
- `game_api` — the Game API scene/object/camera/texture calls are thin wrappers
  over the same `m3_scene`/`m3_camera`/texture wrapper (`TextureWrap`). Games
  never see mini3 types directly.

## Capability summary for the diagnostics screen

The runtime reports (see `runtime/myx_runtime.cpp` → `myx_runtime_diagnostics`):
`mini3 version 0.1.0`, backends available = `{mock, software}` (+ `webgl2` JS),
**native GPU backend: absent**, shading modes = `{flat, gouraud}`, max
directional lights = 4, texture update = recreate-only.
