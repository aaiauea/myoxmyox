# Native 2D rendering

[`game_api/myx_2d.h`](../game_api/myx_2d.h) defines the C interface. The `myx_2d`
host target does not link Mini3. `renderer/myx_2d.cpp` owns state, textures and
a per-frame list of commands. `renderer/myx_2d_cpu.cpp` executes those commands
on both platforms. Only the private backend sees the rasterization details.

## A game overlay

Register once from `on_init` after setting up the 3D world and camera. Keep
using the existing update/render callbacks; the runtime presents after them.
No game link dependencies are added. Check the optional tail of the Game API
before reading it so the game can still run on an older host:

```c
#include "myx_game_api.h"

static void hud(void *user, const myx_2d_api *ui, myx_2d *c, int w, int h) {
    (void)user;
    float x = w / 2.f - 50, y = h - 24.f;
    ui->fill_rect(c, (myx_2d_rect){x, y, 100, 12}, 0x111827cc);
    ui->layer(c, 1);
    ui->fill_rect(c, (myx_2d_rect){x+2, y+2, 72, 8}, 0x55ffccff);
}

static void install_hud(const myx_game_api *api) {
    if (api->struct_size >= offsetof(myx_game_api, set_overlay) + sizeof(api->set_overlay)
        && api->set_overlay)
        api->set_overlay(hud, NULL);
}
```

See [Block Walker](../examples/hello_character/hello_character.c) for a runnable
example: the dot on its map tracks the 3D character's displacement. Build and
run the [host example](building.md) to capture the result.

`set_overlay` replaces the previous callback; pass `(NULL, NULL)` to disable it
on the next present. Keep user data alive until unregistered. The runtime calls
the overlay synchronously **once per successful 3D render**, not per readback.
Calling `present` manually in `on_render` would add another render that tick.
Do not reenter presentation, throw exceptions, or begin/end/destroy the borrowed
canvas. Both host and Android builds enable C++ exceptions. As a safeguard,
if the callback throws, the renderer closes the frame, returns `-1` from
presentation and exposes only the underlying 3D frame. The next present can
reuse the canvas. Texture changes are not rolled back. Cache texture IDs
across callbacks, not the borrowed canvas pointer.

## Standalone rendering

Link `myx_2d` and call `const myx_2d_api *ui = myx_2d_get_api();`. Allocate a
canvas with `myx_2d *c = ui->create();` (NULL on failure). Each frame:

1. Call `ui->begin(c, rgba, width, height, stride_bytes)`. Supply a writable
   top-down straight-alpha RGBA8 buffer with at least `height` rows of
   `stride_bytes >= 4 * width`. It is **not cleared**. Initialize the buffer
   before drawing, and keep it alive and exclusive through `end`.
2. Set state and submit draws as in `hud`. Each draw snapshots its own state.
3. Call `ui->end(c)` to execute draws and release the target. A different size,
   stride or pointer may be passed next frame. Textures survive frame changes.
4. On shutdown call `ui->destroy(c)`. This also cancels outstanding commands
   and frees all remaining textures. Serialize all access to a given canvas.

Status functions return 0 for success or -1 for failure (invalid arguments,
wrong frame state or allocation failure). Invalid draws do not enter the queue.
Texture creation returns 0 on failure. Check results in production code.

## Coordinates and order

- The origin is top left; +x right, +y down. Rectangles are `(x,y,width,height)`
  with exclusive right and bottom edges. Pixel centers are `(i+0.5,j+0.5)`;
  use half-integer positions for crisp one-pixel strokes. Outlines are inside
  their rectangle. Lines have round caps. Circles are filled.
- `begin` resets the viewport and clip to the whole target, transform to
  identity and layer to zero. `viewport` sets an in-bounds integer rectangle,
  moves the local origin and resets the clip. `clip` replaces the scissor in
  viewport coordinates, intersected with the viewport. Zero extent clips all.
- `transform(tx,ty,radians,sx,sy)` replaces the local transform: scale about
  the origin, rotate clockwise, then translate. Scales can be negative but
  not zero. The clip does not rotate or scale. The CPU backend inverse-maps
  pixel centers within the clipped transformed bounds, including for sprites.
- Signed layers execute lowest first; ties preserve submission order. Put UI
  on higher layers than game sprites. All draws use source-over blending in
  byte color space. Colors are numeric `0xRRGGBBAA`, not native-endian pixels.

## Images and fonts

`texture_create(c, bytes, w, h)` copies tightly packed RGBA8. `texture_png`
decodes in-memory PNG bytes with the existing vendored stb_image. Dimensions
are limited to 8192 per axis. IDs belong to one canvas. `texture_destroy`
invalidates an ID immediately; queued sprites retain the image through `end`.

`sprite` maps normalized UV edges to a destination rectangle. `(0,0,1,1)`
selects the whole image, `(0,0,.5,1)` its left half. Reverse endpoints to
flip. Use `MYX_2D_NEAREST` for pixel art or `MYX_2D_LINEAR` for alpha-weighted
bilinear interpolation. For atlases select whole texels by dividing cell edges
by image dimensions. White (`0xffffffff`) preserves RGBA; other tints multiply it.

Bitmap fonts are regular texture atlases. For example, pack ASCII 32–126 in
16 columns of 8×12 white glyphs on transparency in a 128×72 PNG:

```c
myx_2d_font font = {atlas_id, 8, 12, 32, 95};
int width, height;
ui->measure(c, &font, "Score", &width, &height); /* 40 x 12 before transform */
ui->text(c, &font, "Score", 160, 8, MYX_2D_CENTER, 0xffdf80ff);
```

Cells run left-to-right then down. Text uses nearest sampling and a fixed
advance per byte, including unsupported bytes (blank). Alignment anchors x at
the left, center or right; y is the top. This is single-line bitmap text, not
Unicode shaping. The descriptor borrows its atlas ID.

## Presentation and Android

Mini3's software framebuffer is **not** a mutable RGBA8 array. On the CPU path,
`MyxRenderer` reads RGB floats and converts them to opaque RGBA8. With a
callback installed it does this once into a reusable buffer at present,
executes the 2D frame, then retains the composite for readback and PNG export.
Without an overlay the original direct conversion path remains. Depth and the
reported count of visible 3D pixels are untouched.

On the optional GLES3 path, the scene renders into an offscreen RGBA8/depth
target. A CPU overlay or software-sky composite is read back, drawn by the 2D
renderer, uploaded to GLES, and then presented; a plain GPU frame can go
directly to the EGL surface without a bitmap readback. Android's adapter uses
nearest-neighbor blitting and centered letterboxing before `eglSwapBuffers`.
If GPU setup or presentation fails, the runtime selects software before EGL
is destroyed and the same overlay/readback path remains available.

The JNI session mutex serializes load, tick (including the callback), pause,
readback and teardown. No Java or surface pointer is held by the renderer.
`nativeReadFrame` checks the locked RGBA_8888 Bitmap's dimensions and respects
padded stride; it is used for CPU presentation and GPU-fallback presentation,
not for a plain direct-GPU frame. Source-over on an opaque scene stays opaque,
so Android's premultiplied Bitmap convention needs no extra conversion.
`GameActivity` scales the fixed 320×320 image to fit the current surface on
each CPU presentation, including after resize or rotation. It stops the render
thread on surface destruction and restarts when ready. Paused ticks retain the
last frame. CPU textures need no EGL context restoration. Runtime destruction
releases the canvas, textures and composite before unloading the game; a new
session must register its own callback and recreate textures.

## Tail primitives (0.4.0)

The append-only `myx_2d_api` tail adds three shapes. They are ordinary
commands in the same command list as the original primitives, so they follow
`viewport`, `clip`, `layer` and `transform` and are rasterized by the shared
CPU overlay path:

- `fill_rect_gradient(canvas, rect, top_color, bottom_color)` — vertical
  linear gradient from the top edge to the bottom edge. Alpha is interpolated
  as well, so a fading panel is one command.
- `fill_rounded_rect(canvas, rect, radius, color)` — filled rectangle with
  four circular corners. The radius is clamped to half the smaller side;
  corners use 1 px analytic antialiasing. Negative or non-finite radii are
  rejected.
- `ring(canvas, cx, cy, radius, thickness, color)` — stroked circle around
  the centre line `radius` with the given thickness, antialiased on both the
  inner and outer edge. `radius` or `thickness` ≤ 0 or non-finite returns -1.

All three return 0 on success and -1 for invalid input (zero-sized rects for
the rectangle shapes, non-finite values). See `tests/test_2d.c` for the pixel
checks. The Studio HUD (`docs/studio.md`) uses them for its panels, sliders
and accents.
