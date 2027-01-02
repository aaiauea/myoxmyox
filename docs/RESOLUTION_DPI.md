# Resolution, aspect ratio and DPI

Mini3 has no fixed-resolution assumption. Any practical framebuffer size is
valid: portrait, landscape, square, ultrawide and unusual aspect ratios. A
render target can be resized at runtime without stale dimensions or stretching.

## Two coordinate spaces

| Space | Used by | Notes |
|---|---|---|
| Physical pixels (`physical_width/height`) | Camera projection, framebuffer, viewport, rasterization | Always the actual drawable size. Rendering resolution depends only on this. |
| Logical units (`logical_width/height`) | Application UI layout and pointer/touch picking | Device-independent. `scale_x`/`scale_y` are physical pixels per logical unit (display density). |

Rendering resolution and display scaling are separate. Density never changes
how many pixels the 3D scene renders into. An application decides its own UI
scaling policy; Mini3 only offers the conversion helpers.

## Viewport API (`include/mini3/m3_viewport.h`)

```c
m3_viewport vp;
m3_viewport_init(&vp, 1440, 3120, 3.5f);   /* Android phone, portrait */
float aspect = m3_viewport_aspect(&vp);    /* 1440 / 3120, never zero/NaN */

m3_viewport_set_framebuffer(&vp, 3120, 1440); /* rotate to landscape */
m3_viewport_set_density(&vp, 2.0f);           /* desktop high-DPI change */
m3_viewport_set_logical(&vp, 960, 540);       /* app-defined UI size */

/* Camera aspect always comes from physical pixels. */
m3_viewport_apply_camera(&vp, camera);

/* Pointer/touch mapping (top-left origin). */
m3_viewport_physical_to_logical(&vp, px, py, &lx, &ly);
m3_viewport_logical_to_ndc(&vp, lx, ly, &ndc_x, &ndc_y);
```

Invalid sizes (zero, negative, over `M3_MAX_VIEWPORT_DIMENSION`, or over the
`M3_MAX_VIEWPORT_PIXELS` budget) are rejected and leave the viewport unchanged.

## Camera

- `m3_camera_set_viewport_size(camera, w, h)` sets the aspect ratio from a
  framebuffer size and rejects invalid dimensions.
- `m3_camera_set_aspect`, `m3_camera_set_fov` and `m3_camera_set_near_far`
  ignore non-finite or out-of-range values.
- Vertical FOV is preserved; the horizontal FOV follows the aspect ratio, so
  portrait and ultrawide targets show the correct projection without
  stretching. A custom projection override is retained and the stored
  automatic aspect is used again after `m3_camera_reset_projection_matrix`.

## Backends

- Software: `set_viewport` accepts any size in the limits above. A resize to
  the same size keeps existing buffers (no allocation, no flicker). A new
  size replaces the color and depth buffers and initializes them to the clear
  color/depth, so a readback never sees stale or uninitialized pixels.
- WebGL2: `setViewport(x, y, w, h)` and `resize(w, h)` validate the same rules.
  The drawing buffer belongs to the canvas; size the canvas in physical pixels
  and then call `setViewport`.
- Core helpers `m3_renderer_set_viewport` / `m3_renderer_resize` validate sizes
  before calling the backend, so every backend gets the same guarantees.

## Capabilities

`m3_renderer_caps.flags` uses `M3_RENDERER_CAP_*` bits (`SPECULAR`,
`POINT_LIGHTS`, `UNLIT`, `ALPHA_BLEND`, `ARBITRARY_RES`, `RUNTIME_RESIZE`).
`m3_renderer_capabilities(&caps)` returns them.
