# Surface decals

Decals in Myoxmyox are true projected surface decals
(`renderer/myx_decals.h/.cpp`), not floating quads. Creating a decal clips
the affected scene triangles against the decal rectangle and builds new
geometry that lies on the original surfaces. Source meshes and materials
are never modified, and the original geometry keeps rendering underneath
the decal.

## How projection works

`DecalSystem::create(scene, desc)`:

1. Every triangle of every drawable node in the scene is transformed to
   world space.
2. Each triangle is clipped (Sutherland–Hodgman) against the decal
   rectangle in the decal plane's coordinate system. Angle filtering:
   triangles whose face normal deviates from the decal normal by more
   than `max_angle_degrees` (when set) are skipped, so a decal does not
   smear around sharp corners unless you opt in.
3. Surviving fragments are lifted along the oriented geometric face
   normal by `depth_bias` (world units), which places the decal slightly
   above the surface to avoid z-fighting while depth testing still
   applies normally.
4. UVs come from the plane coordinates, so the texture maps in decal
   space across multiple triangles (`uv = (plane_xy / size) + 0.5`),
   with the decal `rotation` applied in-plane.

The result is a regular mesh with a Gouraud, alpha-blended material,
submitted through the normal renderer path on both the software and
GLES3 backends. Per-vertex alpha carries tint × opacity × fade.

`create_on_ray(scene, origin, direction, desc)` raycasts first
(`myx::scene_raycast`) and projects at the hit point with the hit normal.

## Configuration

`DecalDesc` / `myx_decal_desc` fields:

- `position` + `normal`: decal plane pose in **world space, always**
  (anchored or not; `create_on_ray` passes the world hit pose). When
  `anchor_node` is set, that world pose is captured in anchor-local space
  at creation and re-projected whenever the anchor's world matrix
  changes, so the decal follows the anchor from its creation pose. The
  scene passed to `create` must contain the anchor and stay alive while
  anchored decals exist.
- `anchor_node` (borrowed): the decal follows the node's world transform
  and re-projects when that matrix changes. If the anchor matrix is
  singular (or near-singular/non-finite enough that capture or the
  transformed pose is not finite), the decal stays a world-space snapshot
  at its last good pose — whether the anchor started singular or became
  singular later — it never teleports/collapses through a failed
  inverse, and following resumes deterministically from that snapshot
  pose once the anchor becomes invertible again.
- `width` / `height`: rectangle size in world units.
- `rotation`: in-plane rotation (radians).
- `texture` (borrowed; must outlive the decal), `tint_rgba`. The RGB tint
  is applied exactly once (projected vertex colors; the material diffuse
  stays white), and `tint_rgba.a` multiplies with `opacity`/fade once.
- `opacity`: overall opacity; also adjustable after creation with
  `set_opacity` / `decal_set_opacity`.
- `lifetime` (seconds; `<= 0` = persistent) and `fade_duration`: during
  the last `fade_duration` seconds the opacity ramps to zero, then the
  decal is destroyed and its geometry freed.
- `depth_bias`: lift along the face normal (default small positive).
- `max_angle_degrees`: `0` accepts all orientations; otherwise rejects
  fragments facing away from the decal normal beyond this angle.

Validation: non-finite or non-positive size, zero normal, and invalid
opacity/lifetime values are rejected (`nullptr`). A decal whose rectangle
intersects no triangle is also `nullptr` — callers can distinguish
"nothing hit" from a successful empty decal.

## Lifetime and cleanup

- `DecalSystem::update(dt)` ages decals, applies fades, destroys expired
  ones, and re-projects anchored decals whose anchor moved.
- `destroy_decal` / `decal_destroy` frees the generated mesh and material
  immediately. Destroy is not idempotent: a destroyed Game API handle is
  freed and must never be reused (passing `nullptr` is a safe no-op).
- The runtime advances decals with the effects clock (automatic per tick,
  or via `particle_system_update`); world reset destroys all decals and
  emitters.

## Overlapping decals

Multiple decals may overlap. Each is its own draw item in the transparent
(alpha-blended) pass, depth-tested against the opaque scene and each
other's lifted surfaces. Where two decal fragments are coplanar at the
same bias, draw order decides the visible result; give stacked decals
slightly different `depth_bias` values for deterministic layering.

## Limitations

- Projection is a snapshot: static decals are computed from the scene
  triangles at creation time. Moving or replacing the *source* geometry
  afterwards does not move a static decal (anchored decals follow their
  anchor node, including re-projection onto whatever triangles the
  rectangle then intersects). Recreate a decal after large scene changes.
- The rectangle is projected along the decal normal only; fragments are
  not extruded around occluders inside the rectangle (a decal can appear
  on a surface behind a thin obstacle if that surface lies inside the
  rectangle's footprint — use `max_angle_degrees` and tight sizes to
  control this).
- No per-fragment blending modes beyond the shared ALPHA material blend;
  tint and opacity are the controls.
- Decal geometry is not merged across decals; very large decal counts
  cost one draw item each.
