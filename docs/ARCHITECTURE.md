# MINI3 Architecture

MINI3 is a renderer-agnostic 3D engine. The core knows nothing about any
backend — it only knows the `m3_renderer_interface` vtable. Each backend
(native software rasterizer, (mock test backend), WebGL 2 browser, and later
OpenGL/Vulkan/WebGPU) implements that one contract.

## Layer diagram

```
┌────────────────────────────────────────────────────┐
│  Application (examples, demos, tests, future games) │
└──────────────┬─────────────────────────────────────┘
               │ m3_renderer_interface (vtable)
┌──────────────▼─────────────────────────────────────┐
│  Core (renderer-agnostic, portable C)               │
│                                                      │
│  math ── scene graph ── geometry ── material ──     │
│  lighting ── camera ── frame ── renderer contract    │
└──────────────┬─────────────────────────────────────┘
               │ vtable (create/destroy/setViewport/…)
┌──────────────▼─────────────────────────────────────┐
│  Backends (never linked into the core)              │
│  - mock    (unit tests)                             │
│  - software (CPU reference rasterizer, PPM out)      │
│  - webgl2  (browser)                                 │
│  - future: OpenGL / Vulkan / WebGPU                   │
└────────────────────────────────────────────────────┘
```

## Core modules (`include/mini3/`, `src/`)

| Module | Header / Source | What it does |
|---|---|---|
| Math | `m3_math.h/.c` | `m3_vec3`, `m3_quat`, `m3_mat4` (column-major), compose/inverse/perspective/look_at, normal matrices |
| Scene graph | `m3_scene.h/.c` | Flat node list, parent/child links, live world-matrix walks, `m3_scene_walk`, drawable set |
| Geometry | `m3_geometry.h/.c` | `m3_mesh` (positions/indices/normals/colors/UVs), `m3_mesh_cube`, `m3_mesh_sphere`, `m3_mesh_plane`, `m3_mesh_compute_smooth_normals` |
| Texture | `m3_texture.h/.c` | Copied RGB8/RGBA8 storage, filtering/wrapping, CPU sampler |
| Material | `m3_material.h/.c` | Diffuse, emissive, Blinn-Phong specular (color/strength/shininess), blend mode + opacity, borrowed texture, `M3_SHADING_FLAT` / `GOURAUD` / `UNLIT` |
| Lighting | `m3_light.h/.c` | Ambient + up to 4 directional and 8 attenuated point lights (diffuse + specular) |
| Skybox | `m3_skybox.h/.c` | Solid, gradient, or borrowed-texture cubemap environment with rotation |
| Camera | `m3_camera.h/.c` | Perspective camera; `m3_camera_view`, `m3_camera_projection`, `m3_camera_view_projection`, `m3_camera_look_at`, independent custom view/projection matrix overrides |
| Renderer contract | `m3_renderer.h/.c` | Capabilities (`M3_RENDERER_CAP_*`) + vtable + validated wrappers (`set_viewport`, `resize`) — the ONLY core↔backend coupling |
| Viewport / DPI | `m3_viewport.h/.c` | Physical vs logical dimensions, density scale, aspect ratio, coordinate conversion, camera aspect application |
| Frame | `m3_frame.h/.c` | `m3_frame` (view/proj/lights/draws) built by `m3_frame_build` |

## Ownership rules

- `m3_frame` owns its draw-list array, reclaimed by `m3_frame_free`; the
  meshes, materials, and textures referenced by draws remain borrowed.
- Resources created by `m3_renderer_interface::create_geometry` /
  `create_shader` are caller-owned; destroy with the matching `destroy_*`.
- The core never includes a backend header. The core NEVER branches on a
  backend's capabilities; it reports the requested shading mode via the
  `create_shader` argument, and a backend that can't honor it returns NULL.

## The one vtable

`include/mini3/m3_renderer.h` defines `m3_renderer_interface`:

```
create / destroy
set_viewport
create_geometry / destroy_geometry
create_shader  / destroy_shader
begin_frame / submit / end_frame
```

Everything else — a backend's internal data layout, shader caching, program
compilation — is backend-private. See `docs/NATIVE_BACKENDS.md` for the
recipe for adding a future real backend.

## Resolution, DPI and lighting (0.2.0)

- Any practical framebuffer size is valid (portrait, landscape, square,
  ultrawide, unusual ratios, runtime resize). The core validates dimensions in
  `m3_renderer_set_viewport` / `m3_renderer_resize`; the software backend skips
  reallocation when the size is unchanged and initializes new buffers.
- `m3_viewport` separates physical pixels (rendering) from logical UI units
  (density-scaled coordinates); camera aspect always comes from physical
  pixels. See [RESOLUTION_DPI.md](RESOLUTION_DPI.md).
- Blinn-Phong specular is a core material/lighting feature implemented in the
  software and WebGL2 backends; defaults (strength 0) keep the old diffuse
  output. See [SPECULAR.md](SPECULAR.md).
- `m3_quat_mul` now implements the Hamilton product, matchin
