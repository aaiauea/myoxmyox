# MINI3 Architecture

MINI3 is a renderer-agnostic 3D engine. The core knows nothing about any
backend — it only knows the `m3_renderer_interface` vtable. Each backend
(native software rasterizer, (mock test backend), WebGL 2 browser, and later
OpenGL/Vulkan/WebGPU) implements that one contract.

## Layer diagram

```
┌───────────────────────────────────────────────────┐
│  Application (examples, demos, tests, future games) │
└──────────────┬───────────────────────────────────────┘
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
│  - future: OpenGL / Vulkan / WebGPU wtsuper                    │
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
- `m3_quat_mul` now implements the Hamilton product, matching the matrix
  convention.

## Shadow mapping (0.3.0)

- Optional directional shadow maps: render scene depth from one directional
  light through an orthographic light-space projection, fit to caster bounds.
- `m3_shadow_settings` controls enabled, light_index, map_size, bias, and
  pcf_samples (1 = hard shadows, >1 = NxN PCF). Disabled by default; legacy
  output is unchanged.
- `m3_frame_set_shadows()` enables/updates shadows for a frame and computes
  light-space matrices. Returns 0 when disabled, no directional light, or no
  caster.
- Materials and nodes independently control cast/receive; both must allow.
- Software backend exposes `m3_software_shadow_map_size()` /
  `m3_software_read_shadow_map()` for inspection.
- WebGL2 backend renders a depth pass into a framebuffer and samples it with
  PCF in the shader. Mock backend records shadow state for tests.
- Limitations: single directional light per frame; orthographic projection
  only; no cascaded/point/spot shadows; no softness beyond box PCF; WebGL2
  shadow pass creates temporary geometry per caster draw.

## Deliberately excluded (non-goals)

- PBR, post-processing, physics, audio, animation
- Backend-specific code in the core (not allowed)
- An opinionated scene-graph format, engine-wide singletons, threading

## Testing model

- Core unit tests (`tests/test_math.c`, `test_scene.c`, …) run without any backend.
- Renderer-interface test (`tests/test_mock_backend.c`) drives the core
  through the mock backend with a synthetic frame and asserts the call
  sequence — this proves the contract without needing GPUs.
- Real backend test (`tests/test_software_render.c`) renders a rotating, lit
  cube via the software reference backend end-to-end and checks pixels.

## Smoothed normals and custom camera matrices

### Smoothed vertex normals

`m3_mesh_compute_smooth_normals(mesh)` (opt-in, `m3_geometry.h`) generates
per-vertex normals from the mesh's positions and indices: each triangle's
unit face normal `cross(b-a, c-a)` is accumulated into its three vertices
(each adjacent face contributes equally, regardless of area), and each
vertex's accumulated average is normalized. It replaces any existing normals
and returns 0 (leaving the mesh untouched) for a NULL mesh or allocation
failure.

```c
m3_mesh* mesh = m3_mesh_create(&desc);   /* desc.normals may be NULL */
m3_mesh_compute_smooth_normals(mesh);    /* opt in to smooth shading */
```

Flat vs. smooth shading: flat shading (`M3_SHADING_FLAT`) derives one
per-face normal from positions at draw time and ignores the normals array,
so it is unchanged whether or not smoothing was computed. Smooth shading is
per-vertex lighting (`M3_SHADING_GOURAUD`): the backend interpolates the
per-vertex normals, so adjacent faces sharing a vertex blend across their
edge. A mesh created without normals keeps `m3_mesh_normals() == NULL`.

Limitation: smoothing follows shared *indices* only. Geometrically
coincident split vertices (the cube's 24 per-face vertices, UV seams, sphere
pole rows) are not welded, so they stay faceted — duplicate vertices to keep
a hard edge, share indices to smooth it. Degenerate triangles contribute
nothing; vertices touched by no non-degenerate triangle get the zero normal.

### Custom camera matrices

`m3_camera_set_view_matrix()` / `m3_camera_set_projection_matrix()` override
the automatically derived view (position/rotation) and projection
(fov/aspect/near/far) matrices independently — all four auto/custom
combinations work. While an override is set, the matching getter
(`m3_camera_view()` / `m3_camera_projection()`, and therefore
`m3_camera_view_projection()` = `projection * view` and frame building)
returns it verbatim. `m3_camera_reset_view_matrix()` /
`m3_camera_reset_projection_matrix()` clear each override independently.

```c
m3_camera_set_projection_matrix(camera, my_orthographic_projection);
m3_camera_reset_projection_matrix(camera);  /* back to perspective fov/aspect */
```

Parameter changes (`set_position`, `set_rotation`, `look_at`, `set_fov`, …)
never discard an override; they update the stored automatic parameters,
which take effect again on reset — so a reset reflects any changes made
while the override was active. `m3_camera_has_custom_*_matrix()` reports
whether an override is active. Override values are stored by value and, like
the other camera setters, are not validated.

## UVs and textures

Meshes own copied optional interleaved `float` UV pairs, exposed to every
backend by `m3_mesh_uvs()`. The `uvs` field is appended to `m3_mesh_desc` to keep
old aggregate field order. **`m3_mesh_create()` remains the legacy, no-UV
constructor and never reads the appended field**, even when it is non-NULL.
This keeps callers that assign only the original six fields safe; portable C
cannot infer whether an appended pointer was initialized. UV input requires
explicit opt-in via **`m3_mesh_create_with_uvs()`**, with all descriptor fields
initialized (prefer zero or designated initialization). That constructor
copies `uvs`, or creates a no-UV mesh if it is NULL. PR-era callers that used
`m3_mesh_create()` with `.uvs` must change the constructor call. No original
fields are reordered and the original entry point/ownership rules are unchanged.
The descriptor is still larger than before this feature; rebuild consumers
rather than assuming general binary compatibility for the extended struct.
Creation rejects invalid index ranges, nonfinite attributes, and size overflow.
As with other C arrays, callers must supply buffers large enough for the counts.

Cube UVs cover each face independently without adding vertices (24 total).
Planes cover [0,1] on X/Z with four vertices. Spheres use lat-long UVs:
U follows longitude, V goes south to north. Each elevation row now contains
`segments + 1` vertices, including identical seam positions at U=0 and U=1.
Indices never bridge the discontinuity. The existing pole rows/degenerate cap
triangles are retained; geometry is not expanded into per-triangle vertices.
Lat-long mapping necessarily has a singularity/distortion at each pole, where
different U values share the same position. These cap rows and their near-zero
areas already existed before UV support. Both wrap axes currently share one
setting: repeat identifies V=0 with V=1 as well as joining the longitude seam;
clamp keeps north/south texture rows distinct. Independent U/V wrap is not exposed.

`m3_texture` is a CPU resource independent of any renderer, accepting tightly
packed RGB8 or RGBA8 pixels. It copies input storage and exposes an immutable
pixel view for upload. Dimensions, multiplication overflow, enum values, and
allocation failures are checked. Pixels do not change after creation; filter
and wrap settings can change. No loader, GPU types, shader source, or image
library is added to the core. Renderer vtables remain unchanged, preserving
existing backends; a backend reads the material texture via the public API.

Materials **borrow** a `const m3_texture*`; assignment does not transfer
ownership or increment a reference count. Multiple materials can share it.
Destroying or replacing a material never frees a texture. Detach it from all
materials and finish all draws using it before destroying the texture. Scene
and frame ownership rules are unchanged. None of these resources is thread-safe.

### Sampling contract

- UVs are normalized; U increases across a row and V increases across rows.
  The first raw pixel row is V=0, matching WebGL typed-array uploads without
  a vertical flip. Image decoders with top-first images may need flipped rows/UVs.
- Default: nearest filter, repeat wrapping on both axes. Linear is bilinear
  without mipmaps; wrapping can be repeat or clamp-to-edge, shared by both axes.
- Nearest selects `floor(u * width)` after wrap/clamp. Linear uses texel centers
  at `(i + 0.5) / width`, wrapping/clamping each neighbor. Repeat at U=1 equals
  U=0; linear repeat blends opposite edges at integer UVs. Clamp U=1 selects
  the last texel. Single-pixel textures are valid.
- `m3_texture_sample()` returns normalized RGBA, alpha=1 for RGB8. Invalid
  pointers/nonfinite UVs return 0 (white output if possible). No allocation,
  gamma/sRGB conversion, or premultiplication occurs.
- Rendered RGB is texture × diffuse × vertex color × lighting. The CPU uses
  perspective-correct UV interpolation, `(sum(lambda * uv / w)) /
  sum(lambda / w)`, with no new per-pixel or per-triangle allocation. Its
  pre-existing screen-space Gouraud color and depth behavior are preserved.
- Missing UVs or missing texture uses the original untextured path. In particular,
  legacy flat shading ignores vertex colors; textured flat shading includes
  them. RGBA alpha is available to samplers but both opaque backends ignore it:
  **no transparency, blending, or alpha testing** is implemented.

The standalone JS WebGL2 mirror uses attribute location 3 for UVs, raw RGB8/RGBA8
GPU textures, normalized smooth UV varyings, and fragment sampling in both modes.
It is not a C/wasm binding. JavaScript materials borrow backend texture handles,
which must belong to that backend. GPU resources are explicitly deleted or
released when the backend is destroyed. It still supports only the first
directional light (an existing limitation); C/software supports up to four.
