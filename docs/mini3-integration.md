# Mini3 integration and upstream pin

Myoxmyox vendors Mini3 at upstream commit
`d051bfb0ac26fde2714e91165975857dbb7dfa2d` (December 2026). The vendored
source and public headers, plus the upstream build files and lighting/skybox
documentation, are migrated from that commit. The tree includes Mini3's new
`m3_skybox` implementation and the upstream `test_lighting_skybox.c` regression
suite. Myoxmyox's top-level CMake target compiles the required core/software
sources directly, including `src/m3_skybox.c`.

The software rasterizer now evaluates ambient and directional diffuse light,
attenuated point lights, and material emissive color. A frame can borrow a
skybox; solid, vertical-gradient and cubemap skyboxes are supported by the
software backend. The upstream frame, light, and material structures/APIs are
used as shipped. Their implementation remains in `third_party/mini3`.

## Myoxmyox use of migrated capabilities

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
run the upstream software-render and lighting/skybox tests, plus the Myoxmyox
renderer integration test. The previous private clip-boundary fixture depended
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
