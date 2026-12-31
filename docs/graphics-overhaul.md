# Graphics and API overhaul (0.4.0)

Myoxmyox 0.4.0 extends the append-only Game API tail, the 2D overlay API and
adds a graphical entry point (`myx_studio`). Everything here is built on the
existing Mini3 frame pipeline and the existing software/GLES3 backends; no
second renderer was added.

## Game API tail (`game_api/myx_game_api.h`)

All members below were appended at the end of `struct myx_game_api`. Existing
fields and offsets are unchanged. Check `api->struct_size` (or the pointer)
before calling them.

### Procedural meshes

| Function | Result |
| --- | --- |
| `mesh_sphere(radius, segments, rings)` | UV sphere centred at the origin, +Y pole |
| `mesh_cylinder(radius, height, segments)` | Capped cylinder centred at the origin |
| `mesh_cone(base_radius, height, segments)` | Capped cone, apex at +Y |
| `mesh_torus(major_radius, minor_radius, major_segments, minor_segments)` | Torus around the Y axis |

All four are built on the CPU once, with positions, outward normals, UVs and
counter-clockwise triangles, and are stored in the world like the existing
`mesh_box`/`mesh_plane` helpers. The same mesh feeds the software rasterizer
and the GLES3 backend. Segment counts are clamped (sphere: 3..170 segments,
2..128 rings; cylinder/cone: 3..256; torus: 3..256 by 3..128). Non-positive or
non-finite dimensions return `NULL` instead of building a broken mesh.

### Materials

- `material_create_ex(r, g, b, shading_mode, opacity)` — shading mode is
  `MYX_SHADING_FLAT`, `MYX_SHADING_GOURAUD` or `MYX_SHADING_UNLIT` (unknown
  values fall back to flat). An opacity below 1.0 enables alpha blending.
- `material_set_opacity(m, opacity)` — valid range [0, 1]; returns 1 on
  success. Opacity below 1 switches to `M3_BLEND_ALPHA`, 1.0 restores opaque.
- `material_set_blend(m, alpha_blend)` — explicit blend-mode control.

The software rasterizer and the GLES3 backend both read material opacity and
blend mode, so unlit colours, transparency and specular highlights behave the
same on CPU and GPU. Transparent draws test depth but do not write it (same
rule as decals and particles), so overlapping transparent surfaces blend in
submission order. For a predictable single-layer blend, avoid stacking
multiple transparent faces over the same pixel.

### Textures

- `texture_create_png(bytes, length)` — decodes PNG bytes in memory (RGBA8)
  and creates a world-owned texture. Decoding is shared with the 2D renderer
  through `renderer/myx_png.c` (`myx_png_decode`, backed by `stb_image` with
  PNG-only support). Invalid data returns `NULL`.
- `texture_size(t, &w, &h)` — reports the dimensions of a texture handle.

Textures are owned by the world: recreating the world (`world_create`)
invalidates old texture handles.

### Nodes and scene graph

- `node_set_position`, `node_get_position` (local transform),
  `node_set_scale`, `node_set_euler(pitch, yaw, roll)`.
- `node_set_parent(node, parent)` — pass `NULL` to reattach to the scene
  root.
- `world_find_node(world, name)` — lookup by node name, `NULL` if missing.

### Camera

- `camera_set_position`, `camera_get_position`, `camera_set_fov`.
- `camera_orbit(tx, ty, tz, distance, yaw, pitch)` — places the camera on a
  sphere around the target (`pitch` clamps to about ±89°), looks at the
  target and keeps the runtime input camera state in sync. Non-finite yaw or
  distance values are sanitised.

### Lighting

- `lighting_set_point(w, index, x, y, z, r, g, b)` — move/recolour an
  existing point light (attenuation is unchanged).
- `lighting_set_directional(w, index, dx, dy, dz, r, g, b)` — change the
  direction (surface → light, normalised) and colour of a directional light.
- `lighting_counts(w, &directional, &point)` — number of light slots.

A new world starts with two directional lights, so the first
`lighting_add_directional` lands in slot 2 and the first `lighting_add_point`
in point slot 0. Invalid indexes or non-finite values return 0.

### Frame timing and diagnostics

- `get_frame_stats(&stats)` — fill a `myx_frame_stats` struct (set
  `struct_size = sizeof(myx_frame_stats)` first). Fields: `frame_number`,
  `elapsed_seconds`, `delta_seconds`, `update_ms` (update + physics +
  effects), `render_ms` (on_render + present) and `visible_pixels` (the value
  the last present returned, or -1). Wrong `struct_size` returns 0.

## 2D overlay API tail (`game_api/myx_2d.h`)

- `fill_rect_gradient(canvas, rect, top_color, bottom_color)` — vertical
  gradient, alpha included.
- `fill_rounded_rect(canvas, rect, radius, color)` — radius clamps to half
  the smaller side; corners are antialiased.
- `ring(canvas, cx, cy, radius, thickness, color)` — stroked circle,
  antialiased on the inner and outer edge.

All three are ordinary commands in the shared 2D command list, so they honour
viewport, clip, layer and transform state and are available in the CPU
overlay path used by desktop and Android.

## Validation and known limits

- `tests/test_graphics_overhaul.cpp` builds each mesh, renders all four with
  the software backend, checks the lit side of the sphere, checks unlit
  rendering, half-opacity blending over a black skybox, PNG texture decoding
  and rendering, node/camera/light editing and frame statistics.
- `tests/test_2d.c` covers gradients, rounded rectangles and rings including
  antialiasing and rejected inputs.
- `tests/test_studio.py` runs the studio headless and decodes the PNG output.
- The GLES3 backend path for the new material/light/material flags is not
  exercised on a device here (no GPU or Android hardware in this
  environment); it shares the same material structs and uniform code as the
  existing specular/emissive features, and `renderer_gles` still passes with
  the recording driver.
- Alpha-blended scene materials write no depth, so a transparent box blends
  its front and back faces; this matches decals and particles.
