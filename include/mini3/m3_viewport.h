/*
 * m3_viewport.h - Mini3 resolution, aspect-ratio and DPI foundations
 *
 * Mini3 does not assume a fixed resolution or aspect ratio. A viewport
 * describes one drawable in two spaces that must never be mixed:
 *
 *   physical pixels  - the framebuffer / render target size. Cameras,
 *                      projections, clip-space mapping and rasterization use
 *                      ONLY these values.
 *   logical units    - device-independent UI coordinates (points, dp, CSS px).
 *                      An application maps its own UI policy onto these.
 *
 * `scale_x` / `scale_y` are physical pixels per logical unit (the display
 * density / DPI scale, for example 2.0 on a 2x Android screen). They affect
 * coordinate conversion only; they never scale the 3D rendering resolution.
 *
 * Any width or height that fits in a positive 32-bit integer is accepted.
 * Invalid dimensions (zero, negative, or absurd products that cannot be
 * allocated) are rejected and leave the viewport unchanged.
 */
#ifndef M3_VIEWPORT_H
#define M3_VIEWPORT_H

#include "mini3/m3_camera.h"
#include <stdint.h>

typedef struct m3_viewport {
    int32_t physical_width;   /* framebuffer width in pixels  */
    int32_t physical_height;  /* framebuffer height in pixels */
    int32_t logical_width;    /* UI width in logical units     */
    int32_t logical_height;   /* UI height in logical units    */
    float   scale_x;          /* physical pixels per logical unit (x) */
    float   scale_y;          /* physical pixels per logical unit (y) */
} m3_viewport;

/* Largest accepted framebuffer edge and total pixel count. These guard
 * against overflow and absurd allocations, not any particular device. */
#define M3_MAX_VIEWPORT_DIMENSION 32768
#define M3_MAX_VIEWPORT_PIXELS (64u * 1024u * 1024u)

/* Build a viewport for a framebuffer. `dpi_scale` must be finite and > 0
 * (use 1.0 for unscaled displays). Logical size is derived as
 * round(physical / dpi_scale) in each axis, at least 1. Returns 1 on
 * success, 0 on invalid input (out is zeroed). */
int m3_viewport_init(m3_viewport* out, int32_t fb_width, int32_t fb_height,
                     float dpi_scale);

/* Change the physical framebuffer size (for example on a window resize) and
 * keep logical coordinates consistent with the current scale. Returns 1 on
 * success; invalid sizes leave the viewport unchanged and return 0. */
int m3_viewport_set_framebuffer(m3_viewport* viewport, int32_t fb_width,
                                int32_t fb_height);

/* Change the logical UI size explicitly (for example when an application
 * chooses its own UI pixel layout independent of density). The scale is kept
 * unchanged. Returns 1 on success, 0 for non-positive or non-finite input. */
int m3_viewport_set_logical(m3_viewport* viewport, int32_t logical_width,
                            int32_t logical_height);

/* Change the display density (physical pixels per logical unit). Logical
 * dimensions are recomputed from the physical size. Returns 1 on success. */
int m3_viewport_set_density(m3_viewport* viewport, float dpi_scale);

/* Physical width / height. Returns 1.0 for an invalid viewport or zero
 * height, so an aspect ratio is always safe to feed to a projection. */
float m3_viewport_aspect(const m3_viewport* viewport);

/* 1 when the viewport holds a usable positive framebuffer size. */
int m3_viewport_valid(const m3_viewport* viewport);

/* Coordinate conversion. Inputs/outputs are pixel or logical positions with
 * a top-left origin. Returns 1 on success and 0 for NULL arguments or a
 * viewport without a usable scale. The inverse functions round to the
 * nearest integer coordinate. */
int m3_viewport_physical_to_logical(const m3_viewport* viewport, float px, float py,
                                    float* lx, float* ly);
int m3_viewport_logical_to_physical(const m3_viewport* viewport, float lx, float ly,
                                    float* px, float* py);

/* Normalize a device position to clip-like [-1, 1] coordinates (y up) using
 * logical units, for UI picking that must not depend on render resolution. */
int m3_viewport_logical_to_ndc(const m3_viewport* viewport, float lx, float ly,
                               float* ndc_x, float* ndc_y);

/* Set a camera's aspect ratio from the viewport's physical framebuffer size.
 * Returns 1 on success, 0 (camera untouched) for an invalid viewport/camera.
 * This is the supported way to keep the projection correct across portrait,
 * landscape, square and ultrawide targets. A custom projection override on
 * the camera is retained; the stored automatic aspect simply follows the
 * viewport. */
int m3_viewport_apply_camera(const m3_viewport* viewport, m3_camera* camera);

#endif /* M3_VIEWPORT_H */
