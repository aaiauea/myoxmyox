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
| `physics/myx_physics_scene.h/.cpp` | Body ↔ Mini3 node transform synchronization |
| `physics/myx_raycast.h/.cpp` | Raycasting (scene queries + primitives) |
| `game_api/myx_game_api.h` | Append-only Game API tail: bodies, ropes, raycasts |
| `runtime/myx_runtime.cpp` | Game API implementation and world ownership |
| `tests/test_physics.cpp` | Rigidbody + rope unit tests |
| `tests/test_raycast.cpp` | Raycast unit tests |
| `tests/test_physics_api.cpp` | Game API / runtime integration tests |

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

`myx::bind_body_to_node(body, node)` associates a body with a Mini3 node;
`myx::sync_scene_transforms(world)` copies each bound body's position and
rotation onto its node after stepping, leaving the authored node **scale**
untouched. The physics core itself has no scene dependency — the adapter is
`physics/myx_physics_scene.*`.

Through the Game API this happens automatically after every `physics_step()`.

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
api->physics_step(w, 1.0 / 60.0);                  /* fixed-step + node sync */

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
destroyed. `physics_step()` returns the number of fixed substeps that ran and
synchronizes attached nodes. The runtime does not step physics implicitly: a
game drives it from `on_update` (typically `physics_step(world, dt)`).

World configuration helpers: `physics_set_gravity`,
`physics_set_fixed_timestep(world, dt, max_substeps)`,
`physics_set_solver_iterations`.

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

The suites also pass under `-fsanitize=address,undefined`.
