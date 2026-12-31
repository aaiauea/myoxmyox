# Display, resolution, DPI and input coordinates

Myoxmyox uses Mini3 0.2.0's `m3_viewport` foundations and adds its own
application policy in `runtime/myx_display.h` (`myx::MyxDisplay`).

## Two spaces, never mixed

| Space | What it is | Where it is used |
|---|---|---|
| Physical pixels | Real framebuffer / surface size (`myx_runtime_width/height`) | 3D render target, backend viewports, camera aspect ratio, `myx_runtime_read_pixels`, PNG screenshots |
| Logical units | Device-independent UI coordinates | UI layout and pointer/touch picking |
| Density | Physical pixels per logical unit (Android `displayMetrics.density`, desktop DPI scale) | Coordinate conversion only — never the render resolution |

`myx_display_info` reports `physical_width/height`, `logical_width/height`,
`density`, and `aspect`.

## Runtime API

```c
myx_runtime_resize(rt, w, h);            /* physical pixels; any practical size */
myx_runtime_set_display_density(rt, d);  /* e.g. 2.0 or 3.5 */
myx_runtime_set_logical_size(rt, w, h);  /* optional explicit UI size */
myx_runtime_display_info_get(rt, &info);

float lx, ly, nx, ny;
myx_runtime_pointer_to_logical(rt, surface_x, surface_y, &lx, &ly);
myx_runtime_pointer_to_ndc(rt, surface_x, surface_y, &nx, &ny);
```

- `myx_runtime_resize` resizes every installed backend viewport (primary and
  fallback), updates the display model, and sets the current camera's aspect
  ratio from the **physical** size (`m3_viewport_apply_camera`). A camera
  projection override set by the game is retained.
- Invalid sizes (zero/negative/over limit) and invalid densities are rejected
  and change nothing.
- Pointer helpers take framebuffer pixels with a top-left origin (Android
  `MotionEvent.getX/getY`; a browser would use `clientX * devicePixelRatio`).
  Conversion applies density exactly once. NDC is computed from the logical
  size, so UI picking is independent of the 3D render resolution.

## Platform behaviour

- **Desktop host**: `host_launcher --run game.myxm --width W --height H
  --density F` resizes the framebuffer and sets the density; it prints the
  display model. The host is headless (no window/mouse adapter exists in this
  repository); mouse mapping uses the same runtime pointer helpers when a
  window adapter is added.
- **Android**: `SurfaceHolder.Callback.surfaceChanged` sends the physical
  surface size and `displayMetrics.density` through
  `MyxNative.nativeSurfaceChanged`. The UI thread only queues the request; the
  render thread applies it in `nativeTick` (`myx_runtime_resize` plus
  `myx_android_gles_resize`, which reallocates renderbuffer storage while
  keeping the GL framebuffer name so cached GL state stays valid). Touch
  positions on the surface view are mapped with
  `nativePointerToLogical` / `nativePointerToNdc`.
- **Web**: there is no web build target in this repository. A web host should
  size the canvas in physical pixels (`clientWidth * devicePixelRatio`), call
  `myx_runtime_resize`, and map pointer events with the physical-pixel helpers.

## Camera projection

Vertical FOV is preserved; horizontal FOV follows the aspect ratio derived
from physical pixels. Portrait, landscape, square and ultrawide framebuffers
therefore show the correct projection without stretching. If a game wants a
fixed aspect it can still call `camera_perspective(fov, aspect, near, far)`
through the Game API; that explicit value overrides the runtime default.
