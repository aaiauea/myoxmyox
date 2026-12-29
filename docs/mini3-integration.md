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

## Known upstream defect: `m3_quat_mul` (vendored `45e4569`)

`m3_quat_mul()` in the vendored revision is not a valid quaternion product: the
x component's cross terms are negated.

```c
/* shipped (wrong) */                 /* correct Hamilton product */
b.y * a.z - a.y * b.z                 a.y * b.z - a.z * b.y
```

Consequences, verified against Mini3's own matrix code:

- the product of two unit quaternions is not unit (`|a*b| = 0.9869` for
  `a = from_euler(0.3, -1.1, 0.7)`, `b = from_euler(0.9, 0.4, -0.2)`);
- `m3_mat4_rotation_quat(m3_quat_mul(a, b))` differs from
  `m3_mat4_multiply(m3_mat4_rotation_quat(a), m3_mat4_rotation_quat(b))`
  (sum of absolute component differences `0.142` for that pair).

Any consumer that composes rotations through quaternions gets a wrong
orientation as soon as neither input is axis-aligned. Bodies spinning about a
fixed axis from identity happen to be unaffected (the error term is
`ω × q_v`, which is zero while `q_v ∥ ω`), which is why the defect is easy to
miss.

**Verified upstream patch** (built and tested against
`aaiauea/mini3@45e4569`; the remote rejected the push from this workspace, so
this is recorded here instead of being merged upstream):

```diff
 m3_quat m3_quat_mul(m3_quat a, m3_quat b) {
-    /* a * b: b applied first. */
+    /* Hamilton product a * b: b applied first. Mirrors the matrix convention:
+     * m3_mat4_rotation_quat(m3_quat_mul(a, b)) ==
+     * m3_mat4_multiply(m3_mat4_rotation_quat(a), m3_mat4_rotation_quat(b)),
+     * and the product of two unit quaternions is a unit quaternion. */
     return M3_QUAT(
-        b.x * a.w + a.x * b.w + b.y * a.z - a.y * b.z,
-        a.y * b.w + b.y * a.w + a.z * b.x - b.z * a.x,
-        a.z * b.w + b.z * a.w + a.x * b.y - b.x * a.y,
+        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
+        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
+        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
         a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z);
 }
```

with this upstream regression test (`tests/test_math.c`):

```c
TEST(quat_mul_composition) {
    m3_quat a = m3_quat_from_euler_deg(17.0f, -64.0f, 41.0f);
    m3_quat b = m3_quat_from_euler_deg(-52.0f, 23.0f, 12.0f);
    m3_quat ab = m3_quat_mul(a, b);
    CHECK_NEAR(m3_quat_len(ab), 1.0f, 1e-5f);                 /* unit in, unit out */
    m3_mat4 m_product = m3_mat4_multiply(m3_mat4_rotation_quat(a),
                                         m3_mat4_rotation_quat(b));
    m3_mat4 m_quat = m3_mat4_rotation_quat(ab);
    for (int i = 0; i < 16; ++i) CHECK_NEAR(m_quat.m[i], m_product.m[i], 1e-5f);
    /* plus rotate_vec3(a*b, v) == rotate_vec3(a, rotate_vec3(b, v)) for the
     * three basis directions and q * conj(q) == identity */
}
```

With that patch all native Mini3 suites pass (`make test`: math 109, scene 34,
geometry/material 398, camera 633, frame 116, mock backend 31, software render
18568, texture 2789, texture render 358, lighting/skybox 42 — 0 failures).

**Until Mini3 ships the fix**, Myoxmyox composes rotations through
`physics/myx_quat_math.h` (`myx::quat_mul`, a drop-in Hamilton product with the
same contract as the fixed function). It is used by rigidbody angular
integration (`physics/myx_physics.cpp`) and by the physics/scene transform
conversion (`physics/myx_physics_scene.cpp`). Deleting that header and calling
`m3_quat_mul()` directly is the only change needed once the pin contains the
fix; the regression tests do not depend on which implementation is used
(`tests/test_physics.cpp` angular integration, `tests/test_physics_scene_hierarchy.cpp`
parent/child conversions).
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
