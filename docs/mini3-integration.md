# Mini3 integration and upstream pin

Myoxmyox vendors Mini3 at **v0.2.0**, commit
`21f60e978a38bcaaf573472b6f9cd772c29feb24` ("Mini3 0.2.0: resolution/DPI
foundations, Blinn-Phong specular, backend consistency").

## Vendoring workflow

`third_party/mini3` is now a **verbatim sync** of the Mini3 v0.2.0 source tree
(public headers, core sources, software/mock/WebGL2 backends, upstream tests,
examples, docs and build files). There are **no Myoxmyox-local patches** to
Mini3 any more. The features that used to be local patches were contributed
upstream in 0.2.0, so vendored files are byte-identical to the upstream commit:

- per-vertex mesh alpha (`m3_mesh_create_full`, `m3_mesh_alphas`),
- `M3_SHADING_UNLIT`, material blend mode and opacity,
- skybox introspection (`m3_skybox_describe`),
- software backend bulk readback (`m3_software_read_rgba`), reusable clip
  storage and solid-sky fast path.

The upstream tree is copied with `cp -r` over `third_party/mini3` on each
update. Myoxmyox builds the Mini3 core and software backend into the
`myxmini3` target directly (its own CMake target list), because the vendored
tree's own build files are kept unmodified. `src/m3_viewport.c` is included in
that target.

Synchronization is checked by:

```sh
diff -rq ../mini3 third_party/mini3 -x .git -x build -x build-cmake -x out
```

When updating Mini3 again, sync the whole tree and only add a local patch if
an upstream fix is genuinely blocked; record it here if that happens.

## What 0.2.0 brings to Myoxmyox

- **Resolution / aspect / DPI foundations**: `mini3/m3_viewport.h` (physical
  framebuffer pixels vs logical UI units, density scale, coordinate mapping,
  `m3_viewport_apply_camera`), `m3_camera_set_viewport_size()`, validated
  camera setters, validated `m3_renderer_set_viewport()` / new
  `m3_renderer_resize()`, `M3_RENDERER_CAP_*` capability bits. The software
  backend accepts sizes up to 32768 per edge (64M pixels), skips reallocation
  when the size is unchanged, and initializes new buffers.
- **Blinn-Phong specular**: `m3_material_set_specular()`,
  `m3_material_set_specular_strength()`, `m3_material_set_shininess()`,
  camera-dependent highlights, directional and attenuated point-light
  highlights. Defaults (black color, strength 0) keep the old look.
- **Unlit shading, alpha blending, point lights, emissive** — previously the
  local patch set — are now upstream in the software, WebGL2 and mock
  backends. The Myoxmyox GLES3 backend implements the same model, including
  specular (it is a Myoxmyox-owned backend; Mini3 has no GLES backend).
- **`m3_quat_mul` fixed** to the Hamilton product. The old
  `physics/myx_quat_math.h` workaround was deleted; physics now calls
  `m3_quat_mul()` directly.

## Myoxmyox application layer built on Mini3 0.2.0

- `runtime/myx_display.h`: `myx::MyxDisplay` wraps `m3_viewport` for the
  runtime's display model (physical vs logical size, density, pointer
  mapping). UI scaling policy stays in Myoxmyox, not in Mini3.
- `MyxRenderer::resize(w, h)` resizes every installed backend viewport and
  drops the cached composite buffer.
- `myx_runtime_resize()`, `myx_runtime_set_display_density()`,
  `myx_runtime_set_logical_size()`, `myx_runtime_display_info_get()`,
  `myx_runtime_pointer_to_logical()` / `_to_ndc()`.
- Game API specular tail: `material_set_specular`,
  `material_set_specular_strength`, `material_set_shininess`.
- Android: `surfaceChanged` queues physical size + density; the render thread
  applies them in `nativeTick` (`myx_runtime_resize` +
  `myx_android_gles_resize`, which reallocates renderbuffer storage while
  keeping the framebuffer name so cached GL state stays valid). Touch
  coordinates map through the native display model.
- Host launcher: `--width/--height/--density` resize the framebuffer and set
  the density, and print the display model.

## Upstream tests vendored and built

`tests/CMakeLists.txt` builds the upstream regression suites from
`third_party/mini3/tests`: math, scene, geometry_material, camera, frame,
mock_backend, texture, texture_render, lighting_skybox, resolution_specular,
plus `test_software_render` (`mini3_software`). Myoxmyox's own
`display_specular` test covers runtime resize, DPI mapping and specular
through the Game API.

`myx_runtime_diagnostics()` reports `mini3 version: 0.2.0 (vendored commit
21f60e9, no local patches)`.

## Known backend differences (documented, not accidental)

- Mini3's WebGL2 JS backend is a standalone browser mirror; Myoxmyox has no
  web build target in this repository, so it is not exercised here.
- Mini3's GLES3 backend does not exist upstream; Myoxmyox's
  `renderer/gles/m3_gles_backend.c` is an application-owned backend that
  implements the same contract, including specular, point lights, unlit and
  alpha blending. Its shaders are only compiled on a real GLES3 device; the
  host test suite uses a function-table mock.
