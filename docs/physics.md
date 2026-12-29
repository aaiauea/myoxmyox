# Physics and raycasting

Myoxmyox V0.1 ships its first foundational physics systems:

- **Rigidbodies** — box and sphere shapes, mass, position/rotation, linear and
  angular velocity, gravity scale, linear/angular damping, static and kinematic
  bodies, force/impulse/torque operations, fixed-timestep integration and
  impulse-based collision response with restitution and friction.
- **Raycasting** — against scene geometry (with or without rigidbodies),
  ray/AABB, ray/sphere and ray/triangle tests, indexed and non-indexed triangle
  lists, nearest-hit and all-hits queries, correct world-space normals and
  positions under rotation and non-uniform scaling.
- **Ropes** — maximum-distance constraints between two anchors (bodies or fixed
  world points), optional intermediate segments, tunable stiffness, damping and
  solver iterations.

Everything here is implemented in this repository. No third-party physics
engine is used. Mini3 remains a renderer core (it deliberately excludes
physics); Myoxmyox reuses Mini3's math, geometry and scene graph instead of
duplicating them. The generic math that ray/primitive tests need
(`m3_vec3_*`, `m3_mat4_inverse`, `m3_mat4_normal_matrix`, world matrices) comes
from Mini3.

## Source layout

| Path | Contents |
|------|----------|
| `physics/myx_physics.h/.cpp` | Rigidbody simulation, shapes, contacts, ropes |
| `physics/myx_physics_scene.h/.cpp` | Body ↔ Mini3 node transform synchronization (world ↔ local) |
| `physics/myx_quat_math.h` | Quaternion composition workaround for the vendored Mini3 defect |
| `physics/myx_raycast.h/.cpp` | Raycasting (scene queries + primitives) |
| `game_api/myx_game_api.h` | Append-only Game API tail: bodies, ropes, raycasts |
| `runtime/myx_runtime.cpp` | Game API implementation, world ownership, automatic per-frame stepping |
| `tests/test_physics.cpp` | Rigidbody + rope unit tests |
| `tests/test_raycast.cpp` | Raycast unit tests |
| `tests/test_physics_api.cpp` | Game API / runtime integration tests |
| `tests/test_physics_auto.cpp` | Automatic stepping, delta time, pause and no-double-step tests |
| `tests/test_physics_scene_hierarchy.cpp` | Parented-node world/local transform tests |

`myx_physics.h` includes only `mini3/m3_math.h`, so the simulation core is
independent of rendering: no scenes, meshes, materials, cameras or backends.

## Conventions

- Right-handed, **Y up** (Mini3's coordinate system), metres/kilograms/seconds.
- Default world gravity is `(0, -9.81, 0)`.
- Mass `<= 0` creates a **static** body.
- **Kinematic** bodies have infinite mass, ignore gravity/forces/contacts, and
  move with the velocity the game assigns. They push dynamic bodies but are
  never pushed back.
- **Static** bodies never move and have no velocity; forces, impulses and
  velocity assignments are ignored.
- Angular inertia is a single scalar per body (the mean of the shape's
  principal moments). This is a basic solver, not a full inertia-tensor
  simulation.

## Rigidbodies (C++ API)

```cpp
#include "myx_physics.h"
#include "myx_physics_scene.h"

myx::PhysicsWorld world;                       // gravity (0, -9.81, 0)
world.set_fixed_timestep(1.0f / 60.0f);

myx::BodyDesc floor_desc;
floor_desc.shape = myx::Shape::box(10.0f, 0.5f, 10.0f);
floor_desc.mass = 0.0f;                        // static floor
myx::RigidBody* floor = world.create_body(floor_desc);

myx::BodyDesc ball_desc;
ball_desc.shape = myx::Shape::sphere(0.5f);
ball_desc.position = M3_VEC3(0.0f, 5.0f, 0.0f);
ball_desc.mass = 1.0f;
ball_desc.restitution = 0.6f;
ball_desc.friction = 0.4f;
myx::RigidBody* ball = world.create_body(ball_desc);

ball->apply_force(M3_VEC3(0.0f, 10.0f, 0.0f));   // accumulated for one fixed step
ball->apply_impulse(M3_VEC3(0.0f, 5.0f, 0.0f));  // immediate velocity change
ball->apply_torque(M3_VEC3(0.0f, 1.0f, 0.0f));   // accumulated torque

world.advance(1.0f / 60.0f);                    // accumulator -> whole fixed steps
```

Available body properties/operations:

| Property | API |
|----------|-----|
| Mass | `mass()`, `inverse_mass()`, `set_mass()` |
| Position / rotation | `position()`, `rotation()`, `set_position()`, `set_rotation()`, `set_transform()`, `world_matrix()` |
| Linear velocity | `linear_velocity()`, `set_linear_velocity()` |
| Angular velocity | `angular_velocity()`, `set_angular_velocity()` |
| Gravity | `gravity_scale()`, `set_gravity_scale()` (per body) and `PhysicsWorld::set_gravity()` (world) |
| Damping | `linear_damping()`, `angular_damping()`, `set_damping(linear, angular)` (per-second rates) |
| Surface | `restitution()`, `friction()`, `set_restitution()`, `set_friction()` |
| Modes | `is_static()/set_static()`, `is_kinematic()/set_kinematic()`, `is_dynamic()` |
| Operations | `apply_force`, `apply_impulse`, `apply_torque`, `apply_angular_impulse`, `apply_force_at`, `apply_impulse_at` |

### Fixed timestep

`PhysicsWorld::advance(frame_dt)` accumulates the frame delta and runs whole
fixed steps (default `1/60 s`, clamped to `[1/240, 1/10] s`), up to
`max_substeps` (default 8) per call. Simulation therefore does not depend on the
rendering frame rate, and a long frame cannot spiral. `step_fixed()` runs one
step; `step_exact(dt)` runs one explicit step (tests/tools).

Forces and torques accumulate until the next fixed step consumes them (they are
not re-applied). Impulses change velocities immediately.

### Automatic stepping (default)

Games do not call `physics_step()`. The runtime advances the active world once
per frame, inside `myx_runtime_tick()`:

1. the frame delta arrives as the `dt` argument of `myx_runtime_tick()` (seconds,
   supplied by the host loop: wall-clock on Android, the fixed launcher delta in
   headless runs, arbitrary values in tests);
2. the delta is clamped to `[0, 0.25] s` and stored; the game's `on_update(dt)`
   and `get_delta_time()` see exactly that value;
3. `on_update()` runs — gameplay applies forces/impulses, spawns or destroys
   bodies, moves kinematic bodies;
4. the runtime calls `advance(dt)` on the world's physics (fixed substeps,
   including multiple substeps for slow frames) and synchronizes every bound
   node;
5. `on_render()` runs, so rendering, and any raycast issued while rendering, sees
   the current transforms;
6. the frame is presented.

Consequences:

- **Pause** — `myx_runtime_pause()` stops the loop before step 3, so physics
  does not advance. The accumulator and the frame delta are dropped on pause and
  on resume, so a paused interval never turns into catch-up substeps.
- **No debt** — a stalled frame is clamped to `0.25 s` and the substep cap bounds
  the work; any leftover backlog is discarded rather than accumulated, so the
  simulation cannot fall behind indefinitely.
- **Variable frame rate** — the fixed step is unaffected: 30, 60, 144 and 240 fps
  and jittered deltas all execute the same 1/60 s substeps (one accumulator
  remainder, i.e. at most one substep of divergence is possible at a given
  instant).
- **Configurable timestep** — `physics_set_fixed_timestep(w, dt, max_substeps)`
  applies to automatic stepping too.

### Manual stepping

`physics_step(w, dt)` remains fully supported for specialized games (custom
time control, replay/rollback, a second world, editor scrubbing, determinism
harnessing):

```c
/* inside on_update — manual control for this frame */
api->physics_step(world, (float)dt);
```

- A manual call made during the current frame **suppresses the automatic
  advance for that frame**, so the world is advanced exactly once with the game's
  own delta. Calling it every frame is therefore safe and produces the same
  motion as automatic stepping, only under game control.
- `physics_step()` returns the number of fixed substeps executed; `0` means
  "nothing consumed" (no physics yet, or a non-positive delta) and does not
  claim the frame.
- `physics_set_auto_step(w, 0)` disables automatic stepping for the world
  entirely and hands all stepping to the game. `physics_auto_step_enabled(w)`
  reports the current mode; automatic stepping is on by default.
- `physics_simulated_time(w)` returns the accumulated fixed-step time in
  seconds — a quick way to confirm automatic and manual stepping did not both
  run for the same frame.

### Collision detection and response

- Broadphase: world-space AABB overlap (rotation-aware box extents, sphere
  radius).
- Narrowphase: sphere–sphere, box–box (oriented-box SAT over 15 axes) and
  sphere–box (closest point / nearest face).
- Response: iterative sequential impulses (default 8 iterations), with
  accumulated normal impulses, restitution above a 1 m/s approach threshold
  (so resting contacts do not jitter), Coulomb friction clamped by
  `μ · normalImpulse` (combined as `sqrt(fa * fb)`), and positional correction
  with slop.

Static floors/obstacles and static↔dynamic, dynamic↔dynamic and
kinematic↔dynamic pairs are all supported. Two infinite-mass bodies are never
solved against each other.

## Transform synchronization

**Spaces.** Rigidbody positions and rotations are world-space. Mini3 node
transforms are local to the parent (`m3_node_world()` = `parent_world * local`,
`local = T * R * S`, `m3_node_local()`/`m3_mat4_compose()`). The adapter converts
explicitly in both directions — it never copies world values into a local
transform:

| Direction | Function | Conversion |
|---|---|---|
| node → body (creation) | `myx::node_world_pose()` | world position from `m3_node_world()` + rotation composed through the ancestor chain (`world = parent * local`) |
| body → node (sync) | `myx::body_world_pose_to_node_local()` | `local_position = inverse(parent_world) · body_position`, `local_rotation = conj(parent_rotation) * body_rotation`, node's own local scale preserved |

`myx::bind_body_to_node(body, node)` associates a body with a Mini3 node and
`myx::sync_scene_transforms(world)` writes every bound body onto its node after
stepping. Root nodes (no parent) keep the previous behaviour: their local
transform is their world transform.

**What is exact.** Position is exact for any invertible parent (translation,
rotation and scale, including non-uniform scale, are all inverted through the
full parent matrix — not by subtracting the parent position). Rotation is exact
whenever every ancestor contributes rotation and *uniform* scale, at any depth:
translated parents, rotated parents, translation+rotation, uniform scale, and
combinations of those. This covers the parent hierarchies a game normally
builds.

**Known limitation.** A parent with **non-uniform scale** (or a mirrored,
negative-scale parent) adds shear, and a `T * R * S` node transform cannot
express shear. In that case the position is still exact, but the local rotation
is the best fitting one and the resulting world orientation can differ from the
body's. This is never silent:

- `myx::node_supports_exact_physics_sync(node)` returns `false`;
- `myx::sync_scene_transforms_checked(world)` reports the count in
  `SceneSyncStats::approximate_rotation` (`NodeLocalPose::exact_rotation` on the
  single-body path);
- creating a body on such a node through the Game API logs a runtime warning;
- a singular (zero-scale) parent cannot be inverted at all: the sync falls back
  to the world position, stays finite, and is flagged the same way.

Through the Game API the sync happens after **every** advance: automatically once
per frame (before `on_render()`), and after each manual `physics_step()` call.

## Raycasting

```cpp
#include "myx_raycast.h"

myx::Ray ray;
ray.origin = M3_VEC3(0.0f, 0.0f, 5.0f);
ray.direction = M3_VEC3(0.0f, 0.0f, -1.0f);
ray.max_distance = 100.0f;              // <= 0 means unlimited

myx::RaycastHit hit;
if (myx::scene_raycast(scene, ray, &hit)) {
    // hit.object        -> m3_node* that owns the mesh
    // hit.point         -> world-space hit position
    // hit.normal        -> world-space unit normal, facing the ray
    // hit.distance      -> world-space distance along the (normalized) direction
    // hit.triangle_index-> mesh triangle index (>= 0 for mesh hits)
}

std::vector<myx::RaycastHit> all = myx::scene_raycast_all(scene, ray); // nearest first
```

`scene_raycast()` returns `false` (and zeroes the hit) when the ray misses.

- **What is tested:** every scene node that owns a mesh, regardless of whether
  it has a rigidbody, using its current world transform (position, rotation,
  scale and hierarchy). Static/unlit objects are raycastable.
- **Primitives:** `ray_aabb()`, `ray_sphere()`, `ray_triangle_soup()` are public.
  The triangle-soup helper accepts an optional index array; when `indices` is
  null the positions are treated as `vertex_count / 3` sequential triangles
  (non-indexed geometry). Mini3 meshes are always indexed, so scene queries are
  indexed while the helper also covers non-indexed lists.
- **Non-uniform scaling:** the ray is transformed into the mesh's local space
  with the inverse world matrix *without* normalizing the local direction, so
  the ray parameter is identical in local and world space. Normals come back
  through Mini3's `m3_mat4_normal_matrix` (inverse transpose), then are
  normalized and flipped to face the ray — correct even when the node scale is
  not uniform, where a plain direction transform would be wrong.
- **Normals are geometric** (derived from the triangle); per-vertex smoothed
  normals are not interpolated.
- **All-hits** returns the nearest triangle hit per object, sorted by distance.

## Ropes

```cpp
myx::RopeDesc desc;
desc.body_a = body_a;              // or nullptr for a fixed world anchor
desc.body_b = body_b;              // or nullptr
desc.anchor_a = M3_VEC3(0.0f, 0.0f, 0.0f);  // body-local, or world if body is null
desc.anchor_b = M3_VEC3(0.0f, 0.0f, 0.0f);
desc.length = 3.0f;
desc.iterations = 8;
desc.segments = 1;                 // > 1 adds free intermediate points
myx::Rope* rope = world.create_rope(desc);
```

The rope is a **maximum-distance constraint, never a rigid rod**:

- While the endpoints are closer than `length` the rope is slack and applies no
  force (measured by `rope->taut()` / `rope->current_length()`).
- When the endpoints separate beyond `length`, the solver applies velocity
  impulses and positional projection split by inverse mass. `stiffness` (0..1)
  scales each positional correction; `damping` (0..1) is the fraction of
  relative tangential velocity removed per step while the rope is taut, so it
  bleeds swing energy without ever injecting it. Static and kinematic endpoints
  are treated as immovable.
- After the iterative segment solve the attachment points are projected onto
  the length constraint, so the maximum distance holds exactly (within `1e-3`)
  even with several segments and few iterations. The only residual is the
  optional intermediate-point spacing, which converges within a few percent.
- `segments > 1` splits the rope into equal maximum-length segments with free
  intermediate points; endpoints still attach to their bodies. This is still a
  distance-constraint chain, not a soft body or cloth simulation.
- `point_at(i)` exposes the chain positions so a game/editor can draw the rope;
  visualization is intentionally not part of the solver.

Destroying a body destroys every rope attached to it. Ropes reject bodies owned
by another world.

## Game API

The append-only tail of `myx_game_api` (`check struct_size` before use) exposes
the same operations as the C++ API. The C names mirror the proposed
`body.applyForce / applyImpulse / applyTorque`, `scene.raycast` and
`physics.createRope` shapes: `body_apply_force`, `body_apply_impulse`,
`body_apply_torque`, `world_raycast`, `physics_create_rope`.

```c
myx_world *w = api->world_create();

myx_node node = api->world_add_node(w, "ball");
api->node_set_mesh(node, api->mesh_cube(1.0f));
api->node_set_material(node, api->material_create(1, 0.5f, 0.2f, 1));

myx_body ball = api->body_create_sphere(w, node, 0.5f, 1.0f);
api->body_apply_impulse(ball, 0, 5, 0);           /* applyImpulse([0,5,0]) */
api->body_apply_force(ball, 0, 10, 0);            /* applyForce([0,10,0])   */
api->body_apply_torque(ball, 0, 1, 0);            /* applyTorque([0,1,0])   */

/* No physics_step() needed: the runtime advances this world every frame with
 * the frame delta, after on_update and before on_render. */

float p[3];
api->body_get_position(ball, p);

myx_ray ray = { sizeof(myx_ray), {0, 0, 5}, {0, 0, -1}, 100.0f };
myx_raycast_hit hit = { sizeof(myx_raycast_hit), 0 };
if (api->world_raycast(w, &ray, &hit) == 1) {
    /* hit.object, hit.point, hit.normal, hit.distance, hit.triangle_index */
}

myx_rope rope = api->physics_create_rope(w, NULL, ball, NULL, NULL, 3.0f, 8, 1);
```

Bodies and ropes are owned by the world; they are destroyed by
`body_destroy`/`rope_destroy`, by recreating the world, or when the runtime is
destroyed.

World configuration helpers: `physics_set_gravity`,
`physics_set_fixed_timestep(world, dt, max_substeps)`,
`physics_set_solver_iterations`.

Stepping and frame timing:

| Function | Meaning |
|----------|---------|
| automatic (default) | the runtime calls `advance(frame_dt)` once per tick, after `on_update()` and before `on_render()` |
| `physics_step(w, dt)` | manual advance; returns substeps and suppresses the automatic advance for that frame |
| `physics_set_auto_step(w, 0/1)` | disable/enable automatic stepping (on by default) for a world |
| `physics_auto_step_enabled(w)` | current mode (1 = automatic) |
| `physics_simulated_time(w)` | simulated fixed-step time in seconds (double-step detector) |
| `get_delta_time()` | current frame delta in seconds, clamped to `[0, 0.25]`; `0` while paused |

A game that wants full control over time calls `physics_set_auto_step(w, 0)`
once and steps the world itself; a game that only needs manual stepping in
specific frames can call `physics_step()` within `on_update()` and rely on the
automatic path otherwise. Neither pattern advances a frame twice.

## Limitations

Deliberately out of scope for this first foundation:

- No soft bodies, cloth, fluids, character controllers, advanced joints, vehicle
  physics or mesh (trimesh) collision.
- Angular inertia is isotropic (scalar), so long thin boxes spin more
  symmetrically than reality.
- Box–box contacts use a single approximate manifold point; modest stacks
  settle and stay stable, but edge balancing is not production-grade and a pure
  yaw (twist) spin on the ground is not resisted by friction because the
  friction impulse acts through one central contact point. No warm starting or
  sleeping, so resting stacks keep micro-correcting.
- No continuous collision detection: very fast bodies can tunnel through thin
  static geometry.
- Rope positional corrections translate bodies (they do not rotate the attached
  bodies), and intermediate rope points are simple distance-chain particles
  whose spacing converges within a few percent. Rope visualization is not built
  in — `point_at()` exposes the data.
- Raycasting uses per-mesh local AABBs recomputed per query (no BVH); all-hits
  reports one hit per object, not per triangle.
- Automatic stepping simulates at most `max_substeps` fixed steps per frame
  (8 by default, `0.133 s` of simulation). A frame longer than that — or longer
  than the 0.25 s delta clamp — loses simulated time by design rather than
  accumulating debt, so a stall makes the world run slower for a frame instead
  of fast-forwarding.
- There is no sub-frame interpolation: rendering shows the state at the last
  executed fixed step, so very high refresh rates can show duplicate poses.
- The Game API does not yet expose smoothed-normal generation or custom camera
  matrices from the updated Mini3; they are available to engine code
  (`m3_mesh_compute_smooth_normals`, `m3_camera_set_view_matrix` /
  `m3_camera_set_projection_matrix`).

## Tests

```sh
ctest --test-dir build --output-on-failure -R 'physics|raycast|mini3'
```

- `physics`: gravity, forces/impulses/torques, damping, static and dynamic
  contacts, restitution, friction, kinematic and static behaviour, frame-rate
  independence (30/60/144/240 fps plus jitter), transform synchronization, rope
  slackness, maximum distance, two dynamic bodies, static→dynamic attachment,
  gravity on connected bodies, 1200-step stability, segmented ropes (exact
  maximum distance, damping removes swing energy), and world bookkeeping.
- `raycast`: ray/AABB and ray/sphere hits and misses, indexed and non-indexed
  triangle lists, cube hits/misses, rotated nodes, hierarchy, max-distance
  clipping, inside-the-mesh normals, all-hits ordering, mesh-only objects, and
  world-space normals/positions under non-uniform scaling.
- `physics_api`: the same systems through the Game API, including node
  transform synchronization verified by raycasting, rope lifecycle, world
  recreation, and the pre-existing API/renderer still working.
- `physics_scene_hierarchy`: rigidbodies on parented nodes — root, translated,
  rotated, translated+rotated, uniformly scaled and deep (grandparent) parents,
  bodies initialized from an already-transformed hierarchy, local scale preserved
  bit-for-bit, world position/rotation verified through `m3_node_world()` (not
  local values), a 60-step simulation tracking a spinning body, and the
  non-uniform / mirrored / singular parent cases being flagged instead of
  silently wrong.
- `physics_auto`: runtime-driven stepping — physics advances and gravity acts
  without any `physics_step()` call, `get_delta_time()` reports the clamped frame
  delta (negative/NaN/spike handling), `on_render` sees synchronized transforms
  (checked by raycasting the moved node), 30/60/144/240 fps and jittered deltas
  agree, a custom fixed timestep is honoured, pausing freezes the simulation and
  leaves no debt on resume, manual stepping and manual+automatic stepping never
  double-step, and a stalled frame is clamped and capped.

The suites also pass under `-fsanitize=address,undefined`.
