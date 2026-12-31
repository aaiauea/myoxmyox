/*
 * m3_viewport.c - Mini3 resolution, aspect-ratio and DPI helpers.
 */
#include "mini3/m3_viewport.h"
#include <math.h>
#include <string.h>

static int viewport_dimension_ok(int32_t w, int32_t h) {
    if (w <= 0 || h <= 0) return 0;
    if (w > M3_MAX_VIEWPORT_DIMENSION || h > M3_MAX_VIEWPORT_DIMENSION) return 0;
    if ((uint64_t)w * (uint64_t)h > (uint64_t)M3_MAX_VIEWPORT_PIXELS) return 0;
    return 1;
}

static int32_t derive_logical(int32_t physical, float scale) {
    if (physical <= 0) return 1;
    double v = (double)physical / (double)scale;
    if (!(v >= 1.0)) return 1;
    if (v > 2147483647.0) return 2147483647;
    return (int32_t)(v + 0.5);
}

int m3_viewport_valid(const m3_viewport* viewport) {
    if (!viewport) return 0;
    if (!viewport_dimension_ok(viewport->physical_width, viewport->physical_height))
        return 0;
    return isfinite(viewport->scale_x) && isfinite(viewport->scale_y) &&
           viewport->scale_x > 0.0f && viewport->scale_y > 0.0f;
}

int m3_viewport_init(m3_viewport* out, int32_t fb_width, int32_t fb_height,
                     float dpi_scale) {
    if (!out) return 0;
    memset(out, 0, sizeof(*out));
    if (!viewport_dimension_ok(fb_width, fb_height)) return 0;
    if (!isfinite(dpi_scale) || dpi_scale <= 0.0f) return 0;
    out->physical_width = fb_width;
    out->physical_height = fb_height;
    out->scale_x = dpi_scale;
    out->scale_y = dpi_scale;
    out->logical_width = derive_logical(fb_width, dpi_scale);
    out->logical_height = derive_logical(fb_height, dpi_scale);
    return 1;
}

int m3_viewport_set_framebuffer(m3_viewport* viewport, int32_t fb_width,
                                int32_t fb_height) {
    if (!m3_viewport_valid(viewport)) return 0;
    if (!viewport_dimension_ok(fb_width, fb_height)) return 0;
    viewport->physical_width = fb_width;
    viewport->physical_height = fb_height;
    viewport->logical_width = derive_logical(fb_width, viewport->scale_x);
    viewport->logical_height = derive_logical(fb_height, viewport->scale_y);
    return 1;
}

int m3_viewport_set_logical(m3_viewport* viewport, int32_t logical_width,
                            int32_t logical_height) {
    if (!m3_viewport_valid(viewport)) return 0;
    if (logical_width <= 0 || logical_height <= 0) return 0;
    viewport->logical_width = logical_width;
    viewport->logical_height = logical_height;
    return 1;
}

int m3_viewport_set_density(m3_viewport* viewport, float dpi_scale) {
    if (!m3_viewport_valid(viewport)) return 0;
    if (!isfinite(dpi_scale) || dpi_scale <= 0.0f) return 0;
    viewport->scale_x = dpi_scale;
    viewport->scale_y = dpi_scale;
    viewport->logical_width = derive_logical(viewport->physical_width, dpi_scale);
    viewport->logical_height = derive_logical(viewport->physical_height, dpi_scale);
    return 1;
}

float m3_viewport_aspect(const m3_viewport* viewport) {
    if (!m3_viewport_valid(viewport)) return 1.0f;
    return (float)viewport->physical_width / (float)viewport->physical_height;
}

int m3_viewport_physical_to_logical(const m3_viewport* viewport, float px, float py,
                                    float* lx, float* ly) {
    if (!m3_viewport_valid(viewport) || !lx || !ly) return 0;
    if (!isfinite(px) || !isfinite(py)) return 0;
    *lx = px / viewport->scale_x;
    *ly = py / viewport->scale_y;
    return 1;
}

int m3_viewport_logical_to_physical(const m3_viewport* viewport, float lx, float ly,
                                    float* px, float* py) {
    if (!m3_viewport_valid(viewport) || !px || !py) return 0;
    if (!isfinite(lx) || !isfinite(ly)) return 0;
    *px = lx * viewport->scale_x;
    *py = ly * viewport->scale_y;
    return 1;
}

int m3_viewport_logical_to_ndc(const m3_viewport* viewport, float lx, float ly,
                               float* ndc_x, float* ndc_y) {
    if (!m3_viewport_valid(viewport) || !ndc_x || !ndc_y) return 0;
    if (!isfinite(lx) || !isfinite(ly)) return 0;
    if (viewport->logical_width <= 0 || viewport->logical_height <= 0) return 0;
    *ndc_x = 2.0f * (lx / (float)viewport->logical_width) - 1.0f;
    *ndc_y = 1.0f - 2.0f * (ly / (float)viewport->logical_height);
    return 1;
}

int m3_viewport_apply_camera(const m3_viewport* viewport, m3_camera* camera) {
    if (!m3_viewport_valid(viewport) || !camera) return 0;
    m3_camera_set_aspect(camera, m3_viewport_aspect(viewport));
    return 1;
}
