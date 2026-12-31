/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef MYX_2D_H
#define MYX_2D_H
#include <stddef.h>
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif

typedef struct myx_2d myx_2d;
typedef uint32_t myx_2d_texture; /* renderer-local; zero is invalid */
typedef uint32_t myx_2d_color;   /* 0xRRGGBBAA, straight alpha */
typedef struct {
    float x, y, w, h;
} myx_2d_rect;
typedef struct {
    float u0, v0, u1, v1;
} myx_2d_uv;
enum { MYX_2D_NEAREST, MYX_2D_LINEAR };
enum { MYX_2D_LEFT, MYX_2D_CENTER, MYX_2D_RIGHT };
/* Fixed cells packed left to right from the atlas origin, then down. */
typedef struct {
    myx_2d_texture atlas;
    int cell_w, cell_h, first_byte, count;
} myx_2d_font;

/* Append-only C dispatch table. Status: 0 success, -1 invalid input or failure.
 * One thread at a time. Standalone callers own create/destroy and begin/end.
 * Game overlays borrow an already active context; do not end or destroy it. */
typedef struct myx_2d_api {
    uint32_t struct_size;
    myx_2d *(*create)(void);
    void (*destroy)(myx_2d *);
    /* Borrow a top-down straight RGBA8 buffer through end. No clear. */
    int (*begin)(myx_2d *, uint8_t *pixels, int w, int h, size_t stride_bytes);
    int (*end)(myx_2d *);
    /* Viewport in framebuffer pixels resets clip. Clip is viewport-local,
     * independent of transform. Both use half-open integer bounds. */
    int (*viewport)(myx_2d *, int x, int y, int w, int h);
    int (*clip)(myx_2d *, int x, int y, int w, int h);
    int (*layer)(myx_2d *, int index);
    /* Local point -> scale, clockwise rotation in radians, translation.
     * Replaces previous transform. Identity: (0,0,0,1,1). */
    int (*transform)(myx_2d *, float tx, float ty, float radians, float sx, float sy);
    int (*fill_rect)(myx_2d *, myx_2d_rect, myx_2d_color);
    int (*outline_rect)(myx_2d *, myx_2d_rect, float thickness, myx_2d_color);
    int (*line)(myx_2d *, float x0, float y0, float x1, float y1, float thickness, myx_2d_color);
    int (*circle)(myx_2d *, float cx, float cy, float radius, myx_2d_color);
    /* Copy tightly packed RGBA8 or decode PNG bytes. Already queued draws
     * retain their pixels even if the texture is destroyed before end. */
    myx_2d_texture (*texture_create)(myx_2d *, const uint8_t *, int w, int h);
    myx_2d_texture (*texture_png)(myx_2d *, const void *, size_t length);
    int (*texture_destroy)(myx_2d *, myx_2d_texture);
    int (*sprite)(myx_2d *, myx_2d_texture, myx_2d_rect dst, myx_2d_uv, int filter,
                  myx_2d_color tint);
    /* Single line, byte indexed. y is the top; alignment anchors x. */
    int (*measure)(myx_2d *, const myx_2d_font *, const char *, int *w, int *h);
    int (*text)(myx_2d *, const myx_2d_font *, const char *, float x, float y, int alignment,
                myx_2d_color tint);

    /* ---- append-only tail (check struct_size; Myoxmyox 0.4.0) ----
     * fill_rect_gradient: vertical gradient from top_color to bottom_color.
     * fill_rounded_rect: filled rectangle with rounded corners; radius is
     *   clamped to half the smaller side. Corners are antialiased.
     * ring: stroked circle at (cx, cy) with centre-line radius and thickness,
     *   antialiased on both edges. */
    int (*fill_rect_gradient)(myx_2d *, myx_2d_rect, myx_2d_color top_color,
                              myx_2d_color bottom_color);
    int (*fill_rounded_rect)(myx_2d *, myx_2d_rect, float radius, myx_2d_color);
    int (*ring)(myx_2d *, float cx, float cy, float radius, float thickness, myx_2d_color);
} myx_2d_api;

const myx_2d_api *myx_2d_get_api(void);
typedef void (*myx_overlay_fn)(void *user, const myx_2d_api *, myx_2d *, int w, int h);
#ifdef __cplusplus
}
#endif
#endif
