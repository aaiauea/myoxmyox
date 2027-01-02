# MINI3

**Renderer-agnostic 3D engine.** The core knows nothing about any backend;
each backend implements a small vtable. Built to plug in: native (OpenGL /
Vulkan / WebGPU), browser (WebGL 2), or test doubles — without touching the
core.

- **Core:** math, scene graph, transforms, cameras, geometry, materials,
  lighting (ambient, directional diffuse, point lights with attenuation,
  Blinn-Phong specular, emissive), skybox descriptions, viewport/DPI helpers,
  frame builder — portable C11, no browser APIs, no renderer dependency.
- **One renderer interface** (`include/mini3/m3_renderer.h`): create/destroy,
  viewport/resize, geometry/shader resources, begin/submit/end frame.
- **Flat, Gouraud and unlit shading**, optional alpha blending, and
  optional directional shadow maps (PCF, configurable bias/resolution) — no
  PBR, post-processing, or physics. Deliberately lightweight.
- **Any practical resolution and aspect ratio** — portrait, landscape, square,
  ultrawide, runtime resize, and DPI/logical coordinate helpers
  ([docs/RESOLUTION_DPI.md](docs/RESOLUTION_DPI.md)).
- **Specular lighting** — material specular color/strength/shininess, light
  attenuation, camera-dependent highlights ([docs/SPECULAR.md](docs/SPECULAR.md)).

Lighting and software skybox APIs, usage examples, and upstream compatibility
notes: [docs/LIGHTING_SKYBOX.md](docs/LIGHTING_SKYBOX.md).

## Quick start

```sh
# build & run the full native test suite
make test

# native demo: rotating, lit cube (software reference backend)
make demo
#   -> out/cube_frame_000.ppm, out/cube_frame_001.ppm, out/cube_frame_002.ppm

# native demo: specular lighting at 640x360 with 2x DPI
make specular-demo
#   -> build/specular.ppm
```

With CMake (optional):

```sh
cmake -B build -G "Unix Makefiles"
cmake --build build
ctest --test-dir build --output-on-failure
./build/cube_native 3 30 128 128 out
```

The WebGL 2 demo is static HTML/JS (see `docs/WEBGL2_DEMO.md`):

```sh
python3 -m http.server 8080 --directory demo/webgl2
# open http://localhost:8080/
```

Requirements: a C11 compiler and `make` (or CMake 3.20+). No required
dependencies beyond the C library. No renderer is required — the mock backend
plus the reference software rasterizer cover the full pipeline natively.

## Repository layout

```
include/mini3/       core public headers
src/                 core implementation (renderer-agnostic)
backends/mock/       mock backend (test-only, call-sequence recording)
backends/software/   CPU reference rasterizer (PPM export)
backends/webgl2/     JavaScript WebGL 2 backend (browser demo)
demo/webgl2/         static browser demo (rotating, lit cube + spheres)
examples/cube_native/  native end-to-end demo (software backend)
examples/specular_native/ specular lighting + arbitrary viewport demo
tests/               per-module native test suites
docs/                architecture + future-backend guide + demo docs
```

## Architecture

```
      Application
           |
   m3_renderer_interface (vtable)
           |
   +----------------------+
   |  Core (portable C)   |
   |  math, scene,        |
   |  geometry, light,    |
   |  camera, frame       |
   +----------+-----------+
              | vtable
   +----------+----------+
   |  Backends (no core   |
   |  header dependencies)|
   |  mock/software/webgl2|
   +----------------------+
```

See `docs/ARCHITECTURE.md` and `docs/SHADOWS.md` for the full picture, `docs/NATIVE_BACKENDS.md`
for the recipe to add a native backend, and `docs/WEBGL2_DEMO.md` for the
browser demo.

## Testing

- `make test` builds and runs all native suites: math, scene, geometry+material,
  camera, frame, mock backend, software rendering.
- `tests/test_software_render.c` exercises the full pipeline end-to-end
  (scene → frame → software backend → pixels) for flat and Gouraud shading.
- `tests/test_mock_backend.c` proves the renderer contract without GPUs.

## License

MIT — see `LICENSE`.

## Status

Active development. See `docs/ARCHITECTURE.md` for what is deliberately
excluded (no shadows, PBR, post, physics) and what to build next.

### Textures and UV mapping

`m3_mesh_create_with_uvs()` accepts optional interleaved UV pairs via
`m3_mesh_desc.uvs` and exposes them through `m3_mesh_uvs()`. The legacy
`m3_mesh_create()` reads only the original six fields and creates an untextured
mesh, so old field-by-field initialization remains safe. Cube, plane, and
sphere primitives include UVs.
`mini3/m3_texture.h` provides copied raw RGB8/RGBA8 texture storage, nearest or
bilinear sampling, and repeat or clamp wrapping. Materials borrow a texture
with `m3_material_set_texture()`; untextured materials continue working.

Run `make texture-demo` (or CMake's `texture_native`) to write a textured quad to
`texture.ppm`. See [`examples/texture_native/main.c`](examples/texture_native/main.c)
for mesh UVs, raw RGBA creation, assignment, rendering, and explicit cleanup.
See [architecture and ownership](docs/ARCHITECTURE.md#uvs-and-textures) and
[WebGL2 setup/testing](docs/WEBGL2_DEMO.md#texture-support).

### Smoothed normals and custom camera matrices

Call `m3_mesh_compute_smooth_normals(mesh)` to generate smooth per-vertex
normals (averaged adjacent face normals, normalized) for Gouraud shading;
flat shading is unchanged, and vertices that only share a position — not an
index — are not welded, so split-vertex meshes like the cube stay faceted.
Cameras can override their view and/or projection matrices independently
with `m3_camera_set_view_matrix()` / `m3_camera_set_projection_matrix()` and
restore the automatic matrices with the matching `m3_camera_reset_*_matrix()`;
parameter changes never discard an active override. See
[Smoothed normals and custom camera matrices](docs/ARCHITECTURE.md#smoothed-normals-and-custom-camera-matrices).
