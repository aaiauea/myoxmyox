# Mini3 integration and upstream pin

Myoxmyox vendors Mini3 at upstream commit
`45e4569653ac35c8ee864de38dbd7ba422d0a3da` (`45e4569`, December 28 2026;
"Add smoothed normals and custom camera matrix overrides"). The vendored source,
public headers, upstream build files, docs and regression tests are migrated
from that commit; no local patch to the migrated Mini3 production sources is
carried.

This revision supersedes the previously pinned `d051bfb` and adds two upstream
features Myoxmyox now builds and tests against:

- **Smoothed normals** — `m3_mesh_compute_smooth_normals()` derives per-vertex
  normals from shared indices (opt-in; split vertices keep their hard edges).
  Upstream's `test_geometry_material.c` covers it.
- **Custom camera matrices** — `m3_camera_set_view_matrix()`,
  `m3_camera_set_projection_matrix()`, their reset functions and
  `m3_camera_has_custom_*_matrix()` queries, allowing independent
  automatic/custom view and projection combinations. Upstream's `test_camera.c`
  and `test_frame.c` cover them.

Both are additive API changes: no existing Mini3 symbol used by Myoxmyox changed
behaviour, so no integration adaptation was required beyond the pin update.
Myoxmyox's top-level CMake target compiles the required core/software sources
directly, including `src/m3_skybox.c`.

The software rasterizer now evaluates ambient and directional diffuse light,
attenuated point lights, and material emissive color. A frame can borrow a
skybox; solid, vertical-gradient and cubemap skyboxes are supported by the
software backend. The upstream frame, light, and material structures/APIs are
used as shipped. Their implementation remains in `third_party/mini3`.

## Myoxmyox use of migrated capabilities

- `physics/myx_raycast.cpp` reuses `m3_node_world`, `m3_mat4_inverse`,
  `m3_mat4_normal_matrix` and the mesh accessors for scene raycasting. The
  normal matrix (inverse transpose) is what keeps hit normals correct under
  non-uniform node scaling. Physics itself stays in Myoxmyox: Mini3 documents
  that it deliberately excludes physics/query systems.
- Physics bodies are synchronized onto Mini3 nodes through
  `m3_node_get_transform` / `m3_node_set_transform` (`physics/myx_physics_scene.cpp`),
  preserving authored node scale.

- `renderer/myx_renderer.cpp` attaches a skybox to each built Mini3 frame with
  `m3_frame_set_skybox`, and renders it through the migrated software backend.
- The append-only tail of `myx_game_api` exposes world ambient/directional/
  point-light configuration, emissive material color, solid/gradient skybox
  creation and world assignment. Skyboxes are world-owned; the game may destroy
  them early, in which case the world background is cleared.
- Lighting and skybox functionality are covered both by upstream's
  `mini3_lighting_skybox` regression test and by Myoxmyox's
  `renderer_features` test, which exercises the Game API through the renderer
  and checks the rendered framebuffer pixels.
- Software rendering remains the host and Android implementation. Mini3 does
  not provide an Android GLES backend; this migration does not claim otherwise.

## Build and regression coverage

The upstream Mini3 `CMakeLists.txt`, `Makefile`, README, architecture notes and
lighting/skybox guide are vendored. Myoxmyox intentionally does not call
`add_subdirectory(third_party/mini3)`: the engine builds only the core and
software backend that it uses, while the upstream test suite is selectively
built alongside Myoxmyox tests.

Run `ctest -R 'mini3|renderer_features'` after configuring the root project to
run the upstream software-render, camera/geometry (including the new smoothed
normal and custom camera matrix cases) and lighting/skybox tests, plus the
Myoxmyox renderer integration test. The updated pin is also reported by
`myx_runtime_diagnostics()` (`mini3 version: 0.1.0 (upstream 45e4569)`), so a
downstream consumer can verify which revision it is running against. The previous private clip-boundary fixture depended
on implementation details removed by the pinned upstream clipping rewrite; the
upstream software regression suite now covers homogeneous side/near/far plane
clipping, multi-plane polygons, depth, Gouraud color, UV interpolation and
invalid geometry. No local patch to the migrated Mini3 production sources is
carried.

## Renderer constraints

Mini3 remains a renderer core, not a platform UI or input package. Myoxmyox
owns presentation, input, overlays, audio and runtime texture replacement. The
native backend is still the CPU software rasterizer; performance/GPU backend
work is separate (see `docs/adr/0005-mini3-no-gpu-backend.md`).
