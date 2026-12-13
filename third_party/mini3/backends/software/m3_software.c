/*
 * m3_software.c - Mini3 software reference backend (CPU rasterizer).
 *
 * Pipeline per draw:
 *   composite = proj * view * model (computed once per draw)
 *   per triangle: clip-space transform, view-space normal, flat/gouraud
 *   shading, rasterization with z-buffer
 *
 * Limitations (deliberate, for a reference backend):
 *   - no backface culling
 *   - no depth test precision beyond float32
 *   - fixed coordinate space: clip -> ndc -> screen (OpenGL-style, ndc z in [-1,1])
 */
#include "m3_software.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <float.h>
#include <stdio.h>

#define M3_MAX_VERTICES 65536

/* ------------------------------------------------------------------ */
/* Opaque resources                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    size_t vertex_count;
    size_t index_count;
    m3_vec3* positions;   /* local space */
    m3_vec3* normals;     /* local space, or NULL if none */
    float* colors;        /* 3 per vertex, or NULL if none */
    float* uvs;
    uint32_t* indices;
} sw_geometry;

typedef struct {
    m3_shading_mode mode;
} sw_shader;

/* ------------------------------------------------------------------ */
/* Backend                                                             */
/* ------------------------------------------------------------------ */

struct m3_software {
    int width;
    int height;
    float clear_r, clear_g, clear_b;
    float* buffer;       /* 3 floats per pixel */
    float* zbuffer;      /* 1 float per pixel; inf = empty */
    size_t nontrivial_count;
};

/* ------------------------------------------------------------------ */
/* Resource create/destroy                                             */
/* ------------------------------------------------------------------ */

static sw_geometry* sw_geometry_create(const m3_mesh* mesh) {
    if (!mesh) return NULL;
    size_t vc = m3_mesh_vertex_count(mesh);
    size_t ic = m3_mesh_index_count(mesh);
    if (vc == 0 || ic == 0 || vc > M3_MAX_VERTICES) return NULL;
    sw_geometry* g = malloc(sizeof(sw_geometry));
    if (!g) return NULL;
    g->vertex_count = vc;
    g->index_count = ic;
    g->positions = malloc(sizeof(m3_vec3) * vc);
    g->indices = malloc(sizeof(uint32_t) * ic);
    g->normals = NULL;
    g->colors = NULL;
    g->uvs = NULL;
    if (!g->positions || !g->indices) { free(g->positions); free(g->indices); free(g->normals); free(g->colors); free(g); return NULL; }
    memcpy(g->positions, m3_mesh_positions(mesh), sizeof(m3_vec3) * vc);
    memcpy(g->indices, m3_mesh_indices(mesh), sizeof(uint32_t) * ic);
    const m3_vec3* normals = m3_mesh_normals(mesh);
    if (normals) {
        g->normals = malloc(sizeof(m3_vec3) * vc);
        if (!g->normals) { free(g->positions); free(g->indices); free(g); return NULL; }
        memcpy(g->normals, normals, sizeof(m3_vec3) * vc);
    }
    const float* colors = m3_mesh_colors(mesh);
    if (colors) {
        g->colors = malloc(sizeof(float) * 3 * vc);
        if (!g->colors) { free(g->positions); free(g->normals); free(g->indices); free(g); return NULL; }
        memcpy(g->colors, colors, sizeof(float) * 3 * vc);
    }
    const float* uvs = m3_mesh_uvs(mesh);
    if (uvs) {
        g->uvs = malloc(sizeof(float) * 2 * vc);
        if (!g->uvs) {
            free(g->positions); free(g->normals); free(g->colors);
            free(g->indices); free(g); return NULL;
        }
        memcpy(g->uvs, uvs, sizeof(float) * 2 * vc);
    }
    return g;
}

static void sw_geometry_destroy(sw_geometry* g) {
    if (!g) return;
    free(g->positions);
    free(g->normals);
    free(g->colors);
    free(g->uvs);
    free(g->indices);
    free(g);
}

/* ------------------------------------------------------------------ */
/* Shading                                                             */
/* ------------------------------------------------------------------ */

/* Per-vertex / per-face lighting contribution: ambient + directional. */
static void sw_light_rgb(const m3_lighting* lights, m3_vec3 n, float* out) {
    float r = lights->ambient.x, g = lights->ambient.y, b = lights->ambient.z;
    for (size_t i = 0; i < lights->directional_count && i < M3_MAX_DIRECTIONAL_LIGHTS; i++) {
        float ndl = m3_vec3_dot(n, lights->directional[i].direction);
        if (ndl > 0.0f) {
            r += ndl * lights->directional[i].color.x;
            g += ndl * lights->directional[i].color.y;
            b += ndl * lights->directional[i].color.z;
        }
    }
    out[0] = r; out[1] = g; out[2] = b;
}

/* Clamp to [0,1]. */
static inline float sw_clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

/* ------------------------------------------------------------------ */
/* Frame                                                               */
/* ------------------------------------------------------------------ */

static void sw_begin_frame(void* backend_ptr, const m3_frame* frame) {
    m3_software* backend = (m3_software*)backend_ptr;
    if (!backend || !backend->buffer) return;
    (void)frame;
    size_t n = (size_t)backend->width * (size_t)backend->height;
    backend->nontrivial_count = 0;
    if (backend->clear_r == 0.0f && backend->clear_g == 0.0f && backend->clear_b == 0.0f) {
        memset(backend->buffer, 0, n * 3 * sizeof(float));
    } else {
        for (size_t i = 0; i < n; i++) {
            backend->buffer[i * 3 + 0] = backend->clear_r;
            backend->buffer[i * 3 + 1] = backend->clear_g;
            backend->buffer[i * 3 + 2] = backend->clear_b;
        }
    }
    for (size_t i = 0; i < n; i++)
        backend->zbuffer[i] = 2.0f; /* farther than any ndc depth -> empty */
}

/* Clip-space transform via the composite matrix (point, w=1). */
static void sw_clip_transform(m3_mat4 composite, m3_vec3 local, float out[4]) {
    float x = composite.m[0] * local.x + composite.m[4] * local.y + composite.m[8] * local.z + composite.m[12];
    float y = composite.m[1] * local.x + composite.m[5] * local.y + composite.m[9] * local.z + composite.m[13];
    float z = composite.m[2] * local.x + composite.m[6] * local.y + composite.m[10] * local.z + composite.m[14];
    float w = composite.m[3] * local.x + composite.m[7] * local.y + composite.m[11] * local.z + composite.m[15];
    out[0] = x; out[1] = y; out[2] = z; out[3] = w;
}

typedef struct {
    float clip[4];
    double color[3]; /* straight RGB, or its homogeneous numerator at w == 0 */
    float uv[2];
} sw_vertex;

static int sw_vertex_is_finite(const sw_vertex* vertex) {
    for (int i = 0; i < 4; i++) if (!isfinite(vertex->clip[i])) return 0;
    for (int i = 0; i < 3; i++) if (!isfinite(vertex->color[i])) return 0;
    for (int i = 0; i < 2; i++) if (!isfinite(vertex->uv[i])) return 0;
    return 1;
}

static int sw_same_vertex(const sw_vertex* a, const sw_vertex* b) {
    for (int i = 0; i < 4; i++) if (a->clip[i] != b->clip[i]) return 0;
    for (int i = 0; i < 3; i++) if (a->color[i] != b->color[i]) return 0;
    for (int i = 0; i < 2; i++) if (a->uv[i] != b->uv[i]) return 0;
    return 1;
}

/* Screen-linear C(t) = ((1-t) wA CA + t wB CB) / w(t). At a temporary
   w == 0 intersection keep the numerator instead of dividing. It can be
   nonzero and must participate in subsequent clipping passes. */
static int sw_interpolate_vertex(const sw_vertex* a, const sw_vertex* b, double clip_t,
                                 sw_vertex* out) {
    if (clip_t <= 0.0) {
        *out = *a;
        return 1;
    }
    if (clip_t >= 1.0) {
        *out = *b;
        return 1;
    }
    for (int i = 0; i < 4; i++)
        out->clip[i] = (float)((1.0 - clip_t) * (double)a->clip[i] + clip_t * (double)b->clip[i]);

    double wa = a->clip[3], wb = b->clip[3], w = out->clip[3];
    if (w == 0.0) {
        for (int i = 0; i < 3; i++) {
            double na = wa == 0.0 ? a->color[i] : wa * a->color[i];
            double nb = wb == 0.0 ? b->color[i] : wb * b->color[i];
            out->color[i] = (1.0 - clip_t) * na + clip_t * nb;
        }
    } else {
        /* Retain the existing projected fraction and float rounding for
           ordinary edges. A zero-w endpoint already stores its numerator. */
        double fa, fb;
        if (wa == 0.0) {
            fa = (1.0 - clip_t) / w;
            fb = 1.0;
        } else if (wb == 0.0) {
            fa = 1.0;
            fb = clip_t / w;
        } else {
            fb = clip_t * wb / w;
            fa = 1.0 - fb;
        }
        for (int i = 0; i < 3; i++) {
            double color = fa * a->color[i] + fb * b->color[i];
            if (!isfinite(color) || fabs(color) > FLT_MAX) return 0;
            out->color[i] = (float)color;
        }
    }
    for (int i = 0; i < 2; i++)
        out->uv[i] = (float)((1.0 - clip_t) * (double)a->uv[i] + clip_t * (double)b->uv[i]);
    return sw_vertex_is_finite(out);
}

/* A convex triangle clipped by one half-space gains at most one vertex.
   Thus three initial vertices plus six clip planes require at most nine. */
#define SW_CLIP_MAX_VERTICES (3 + 6)

typedef enum {
    SW_CLIP_LEFT,
    SW_CLIP_RIGHT,
    SW_CLIP_BOTTOM,
    SW_CLIP_TOP,
    SW_CLIP_NEAR,
    SW_CLIP_FAR
} sw_clip_plane;

static double sw_clip_distance(const sw_vertex* vertex, sw_clip_plane plane) {
    const double x = vertex->clip[0], y = vertex->clip[1];
    const double z = vertex->clip[2], w = vertex->clip[3];
    switch (plane) {
        case SW_CLIP_LEFT:   return x + w;
        case SW_CLIP_RIGHT:  return w - x;
        case SW_CLIP_BOTTOM: return y + w;
        case SW_CLIP_TOP:    return w - y;
        case SW_CLIP_NEAR:   return z + w;
        case SW_CLIP_FAR:    return w - z;
    }
    return -1.0;
}

static void sw_clip_snap_to_plane(sw_vertex* vertex, sw_clip_plane plane) {
    /* Make generated vertices exactly satisfy the active plane, avoiding
       round-off excursions that could reappear in later clipping passes. */
    switch (plane) {
        case SW_CLIP_LEFT:   vertex->clip[0] = -vertex->clip[3]; break;
        case SW_CLIP_RIGHT:  vertex->clip[0] =  vertex->clip[3]; break;
        case SW_CLIP_BOTTOM: vertex->clip[1] = -vertex->clip[3]; break;
        case SW_CLIP_TOP:    vertex->clip[1] =  vertex->clip[3]; break;
        case SW_CLIP_NEAR:   vertex->clip[2] = -vertex->clip[3]; break;
        case SW_CLIP_FAR:    vertex->clip[2] =  vertex->clip[3]; break;
    }
}

static int sw_clip_append(sw_vertex polygon[SW_CLIP_MAX_VERTICES], size_t* count,
                          const sw_vertex* vertex) {
    if (*count > 0 && sw_same_vertex(&polygon[*count - 1], vertex)) return 1;
    if (*count >= SW_CLIP_MAX_VERTICES) return 0;
    polygon[(*count)++] = *vertex;
    return 1;
}

/* One Sutherland-Hodgman pass, including points on the plane. */
static size_t sw_clip_polygon_plane(const sw_vertex* input, size_t input_count,
                                    sw_vertex output[SW_CLIP_MAX_VERTICES],
                                    sw_clip_plane plane) {
    if (input_count == 0) return 0;
    size_t output_count = 0;
    size_t previous = input_count - 1;
    double previous_distance = sw_clip_distance(&input[previous], plane);
    if (!isfinite(previous_distance)) return 0;
    int previous_inside = previous_distance >= 0.0;

    for (size_t current = 0; current < input_count; current++) {
        double current_distance = sw_clip_distance(&input[current], plane);
        if (!isfinite(current_distance)) return 0;
        int current_inside = current_distance >= 0.0;
        if (previous_inside != current_inside) {
            double denominator = previous_distance - current_distance;
            if (!isfinite(denominator) || denominator == 0.0) return 0;
            double clip_t = previous_distance / denominator;
            if (!isfinite(clip_t)) return 0;
            if (clip_t < 0.0) clip_t = 0.0;
            if (clip_t > 1.0) clip_t = 1.0;
            sw_vertex intersection;
            if (!sw_interpolate_vertex(&input[previous], &input[current], clip_t,
                                       &intersection)) return 0;
            sw_clip_snap_to_plane(&intersection, plane);
            if (!sw_vertex_is_finite(&intersection) ||
                !sw_clip_append(output, &output_count, &intersection)) return 0;
        }
        if (current_inside &&
            !sw_clip_append(output, &output_count, &input[current])) return 0;
        previous = current;
        previous_distance = current_distance;
        previous_inside = current_inside;
    }
    if (output_count > 1 && sw_same_vertex(&output[0], &output[output_count - 1]))
        output_count--;
    return output_count;
}

/* After all six planes, |x|, |y|, |z| <= w. A vertex with w == 0
   can only be the origin: it contributes no projected extent. Remove it
   before choosing the fan anchor, never during intermediate passes. */
static size_t sw_finish_polygon(sw_vertex* polygon, size_t count) {
    size_t kept = 0;
    for (size_t i = 0; i < count; i++) {
        if (polygon[i].clip[3] > 0.0f) polygon[kept++] = polygon[i];
    }
    return kept;
}

static size_t sw_clip_triangle(const sw_vertex triangle[3],
                               sw_vertex polygon[SW_CLIP_MAX_VERTICES]) {
    sw_vertex scratch[SW_CLIP_MAX_VERTICES];
    for (int i = 0; i < 3; i++) {
        if (!sw_vertex_is_finite(&triangle[i])) return 0;
        polygon[i] = triangle[i];
        /* An original eye-plane vertex has finite color, hence w*C = 0. */
        if (polygon[i].clip[3] == 0.0f)
            memset(polygon[i].color, 0, sizeof(polygon[i].color));
    }
    size_t count = 3;
    for (int plane = SW_CLIP_LEFT; plane <= SW_CLIP_FAR && count; plane++) {
        count = sw_clip_polygon_plane(polygon, count, scratch, (sw_clip_plane)plane);
        memcpy(polygon, scratch, sizeof(sw_vertex) * count);
    }
    return sw_finish_polygon(polygon, count);
}

static void sw_rasterize_triangle(m3_software* backend, int width, int height,
                                  const m3_texture* texture, const sw_vertex triangle[3]) {
    double inv_w[3];
    float ndc_x[3], ndc_y[3], ndc_z[3], sx[3], sy[3];
    for (int i = 0; i < 3; i++) {
        if (!sw_vertex_is_finite(&triangle[i]) || !(triangle[i].clip[3] > 0.0f)) return;
        /* Keep ordinary float rounding; tiny positive w may need a wider
           reciprocal. Do not move the clip boundary to a fixed epsilon. */
        float w = triangle[i].clip[3];
        inv_w[i] = w < FLT_MIN ? 1.0 / (double)w : 1.0f / w;
        if (!isfinite(inv_w[i])) return;
        ndc_x[i] = triangle[i].clip[0] * inv_w[i];
        ndc_y[i] = triangle[i].clip[1] * inv_w[i];
        ndc_z[i] = triangle[i].clip[2] * inv_w[i];
        if (!isfinite(ndc_x[i]) || !isfinite(ndc_y[i]) || !isfinite(ndc_z[i])) return;
        sx[i] = (ndc_x[i] * 0.5f + 0.5f) * (float)width;
        sy[i] = (1.0f - (ndc_y[i] * 0.5f + 0.5f)) * (float)height;
        if (!isfinite(sx[i]) || !isfinite(sy[i])) return;
    }

    /* Reject wholly offscreen bounds before converting to int, then clamp the
       finite bounds so even extreme but valid projected coordinates are safe. */
    float min_screen_x = fminf(fminf(sx[0], sx[1]), sx[2]);
    float max_screen_x = fmaxf(fmaxf(sx[0], sx[1]), sx[2]);
    float min_screen_y = fminf(fminf(sy[0], sy[1]), sy[2]);
    float max_screen_y = fmaxf(fmaxf(sy[0], sy[1]), sy[2]);
    if (max_screen_x < 0.0f || min_screen_x >= (float)width ||
        max_screen_y < 0.0f || min_screen_y >= (float)height) return;
    int minx = (int)floorf(fmaxf(min_screen_x, 0.0f));
    int maxx = (int)ceilf(fminf(max_screen_x, (float)(width - 1)));
    int miny = (int)floorf(fmaxf(min_screen_y, 0.0f));
    int maxy = (int)ceilf(fminf(max_screen_y, (float)(height - 1)));
    if (minx > maxx || miny > maxy) return;

    /* Compute screen-space barycentrics in double precision; the denominator
       is proportional to squared area and also rejects degenerate triangles. */
    double v0x = (double)sx[1] - sx[0], v0y = (double)sy[1] - sy[0];
    double v1x = (double)sx[2] - sx[0], v1y = (double)sy[2] - sy[0];
    double dot00 = v0x * v0x + v0y * v0y;
    double dot01 = v0x * v1x + v0y * v1y;
    double dot11 = v1x * v1x + v1y * v1y;
    double denominator = dot00 * dot11 - dot01 * dot01;
    if (!isfinite(denominator) || fabs(denominator) < 1e-12) return;

    /* Barycentric coordinates are affine over screen space. Compute one
       coordinate at the first pixel center and step them across rows; this
       removes four dot products and two divisions from every candidate pixel.
       Per-row starts are evaluated directly to limit accumulated drift. */
    const double dx1 = (dot11 * v0x - dot01 * v1x) / denominator;
    const double dy1 = (dot11 * v0y - dot01 * v1y) / denominator;
    const double dx2 = (dot00 * v1x - dot01 * v0x) / denominator;
    const double dy2 = (dot00 * v1y - dot01 * v0y) / denominator;
    const double first_px = (double)minx + 0.5 - sx[0];
    const double first_py = (double)miny + 0.5 - sy[0];
    const double first_dot02 = v0x * first_px + v0y * first_py;
    const double first_dot12 = v1x * first_px + v1y * first_py;
    const double first_lw1 = (dot11 * first_dot02 - dot01 * first_dot12) / denominator;
    const double first_lw2 = (dot00 * first_dot12 - dot01 * first_dot02) / denominator;
    const double dxp = dx1 * inv_w[1] + dx2 * inv_w[2] - (dx1 + dx2) * inv_w[0];
    const double dyp = dy1 * inv_w[1] + dy2 * inv_w[2] - (dy1 + dy2) * inv_w[0];
    const double first_perspective = first_lw1 * (inv_w[1] - inv_w[0]) +
                                     first_lw2 * (inv_w[2] - inv_w[0]) + inv_w[0];
    const double first_u = first_lw1 * (inv_w[1] * triangle[1].uv[0] - inv_w[0] * triangle[0].uv[0]) +
                           first_lw2 * (inv_w[2] * triangle[2].uv[0] - inv_w[0] * triangle[0].uv[0]) +
                           inv_w[0] * triangle[0].uv[0];
    const double first_v = first_lw1 * (inv_w[1] * triangle[1].uv[1] - inv_w[0] * triangle[0].uv[1]) +
                           first_lw2 * (inv_w[2] * triangle[2].uv[1] - inv_w[0] * triangle[0].uv[1]) +
                           inv_w[0] * triangle[0].uv[1];
    const double dup = dx1 * (inv_w[1] * triangle[1].uv[0] - inv_w[0] * triangle[0].uv[0]) +
                       dx2 * (inv_w[2] * triangle[2].uv[0] - inv_w[0] * triangle[0].uv[0]);
    const double dvp = dx1 * (inv_w[1] * triangle[1].uv[1] - inv_w[0] * triangle[0].uv[1]) +
                       dx2 * (inv_w[2] * triangle[2].uv[1] - inv_w[0] * triangle[0].uv[1]);
    const double dupy = dy1 * (inv_w[1] * triangle[1].uv[0] - inv_w[0] * triangle[0].uv[0]) +
                        dy2 * (inv_w[2] * triangle[2].uv[0] - inv_w[0] * triangle[0].uv[0]);
    const double dvpy = dy1 * (inv_w[1] * triangle[1].uv[1] - inv_w[0] * triangle[0].uv[1]) +
                        dy2 * (inv_w[2] * triangle[2].uv[1] - inv_w[0] * triangle[0].uv[1]);

    for (int y = miny; y <= maxy; y++) {
        const double row_lw1 = first_lw1 + dy1 * (double)(y - miny);
        const double row_lw2 = first_lw2 + dy2 * (double)(y - miny);
        double lw1 = row_lw1, lw2 = row_lw2;
        double perspective_denominator = first_perspective + dyp * (double)(y - miny);
        double u_numerator = first_u + dupy * (double)(y - miny);
        double v_numerator = first_v + dvpy * (double)(y - miny);
        double depth = (double)ndc_z[0] + row_lw1 * ((double)ndc_z[1] - ndc_z[0]) +
                       row_lw2 * ((double)ndc_z[2] - ndc_z[0]);
        for (int x = minx; x <= maxx; x++) {
            const double lw0 = 1.0 - lw1 - lw2;
            if (isfinite(lw0) && isfinite(lw1) && isfinite(lw2) &&
                lw0 >= -0.001 && lw1 >= -0.001 && lw2 >= -0.001) {
                float cr = (float)(triangle[0].color[0] * lw0 + triangle[1].color[0] * lw1 + triangle[2].color[0] * lw2);
                float cg = (float)(triangle[0].color[1] * lw0 + triangle[1].color[1] * lw1 + triangle[2].color[1] * lw2);
                float cb = (float)(triangle[0].color[2] * lw0 + triangle[1].color[2] * lw1 + triangle[2].color[2] * lw2);
                float z = (float)depth;
                if (isfinite(cr) && isfinite(cg) && isfinite(cb) && isfinite(z)) {
                    const int pixel_idx = y * width + x;
                    if (z < backend->zbuffer[pixel_idx]) {
                        if (texture && perspective_denominator > 1e-12) {
                            const float u = (float)(u_numerator / perspective_denominator);
                            const float v = (float)(v_numerator / perspective_denominator);
                            if (!isfinite(u) || !isfinite(v)) goto step_pixel;
                            float rgba[4];
                            m3_texture_sample(texture, u, v, rgba);
                            cr *= rgba[0]; cg *= rgba[1]; cb *= rgba[2];
                        }
                        if (isfinite(cr) && isfinite(cg) && isfinite(cb)) {
                            const size_t ci = (size_t)pixel_idx * 3;
                            const int was_nontrivial = fabsf(backend->buffer[ci] - backend->clear_r) > 0.02f ||
                                fabsf(backend->buffer[ci + 1] - backend->clear_g) > 0.02f ||
                                fabsf(backend->buffer[ci + 2] - backend->clear_b) > 0.02f;
                            const float nr = sw_clamp01(cr), ng = sw_clamp01(cg), nb = sw_clamp01(cb);
                            const int is_nontrivial = fabsf(nr - backend->clear_r) > 0.02f ||
                                fabsf(ng - backend->clear_g) > 0.02f || fabsf(nb - backend->clear_b) > 0.02f;
                            if (!was_nontrivial && is_nontrivial) backend->nontrivial_count++;
                            else if (was_nontrivial && !is_nontrivial) backend->nontrivial_count--;
                            backend->zbuffer[pixel_idx] = z;
                            backend->buffer[ci] = nr;
                            backend->buffer[ci + 1] = ng;
                            backend->buffer[ci + 2] = nb;
                        }
                    }
                }
            }
step_pixel:
            lw1 += dx1; lw2 += dx2;
            depth += (double)ndc_z[1] * dx1 + (double)ndc_z[2] * dx2 -
                     (double)ndc_z[0] * (dx1 + dx2);
            perspective_denominator += dxp;
            u_numerator += dup; v_numerator += dvp;
        }
    }
}

static void sw_submit(void* backend_ptr, const m3_frame* frame, const m3_draw_item* draw,
                      void* geometry_ptr, void* shader_ptr) {
    m3_software* backend = (m3_software*)backend_ptr;
    sw_geometry* geometry = (sw_geometry*)geometry_ptr;
    sw_shader* shader = (sw_shader*)shader_ptr;
    if (!backend || !backend->buffer || !backend->zbuffer || !frame || !draw ||
        !geometry || !shader) return;
    const m3_material* material = draw->material;
    if (!material) return;
    m3_vec3 diffuse = m3_material_diffuse(material);
    const m3_texture* texture = geometry->uvs ? m3_material_texture(material) : NULL;

    /* composite = proj * view * model */
    m3_mat4 view_model = m3_mat4_multiply(frame->view, draw->model);
    m3_mat4 composite = m3_mat4_multiply(frame->proj, view_model);
    m3_mat4 normal_mat = m3_mat4_normal_matrix(draw->model);

    int width = backend->width, height = backend->height;
    if (width <= 0 || height <= 0) return;

    size_t vertex_count = geometry->vertex_count;
    float (*clips)[4] = malloc(sizeof(float[4]) * vertex_count);
    if (!clips) return;
    for (size_t i = 0; i < vertex_count; i++)
        sw_clip_transform(composite, geometry->positions[i], clips[i]);

    for (size_t t = 0; t + 2 < geometry->index_count; t += 3) {
        uint32_t indices[3] = {
            geometry->indices[t], geometry->indices[t + 1], geometry->indices[t + 2]
        };
        if (indices[0] >= vertex_count || indices[1] >= vertex_count ||
            indices[2] >= vertex_count) continue;

        sw_vertex triangle[3] = {0};
        int valid = 1;
        for (int k = 0; k < 3; k++) {
            uint32_t index = indices[k];
            memcpy(triangle[k].clip, clips[index], sizeof(triangle[k].clip));
            if (geometry->uvs) {
                triangle[k].uv[0] = geometry->uvs[(size_t)index * 2];
                triangle[k].uv[1] = geometry->uvs[(size_t)index * 2 + 1];
            }
            for (int c = 0; c < 4; c++)
                if (!isfinite(triangle[k].clip[c])) valid = 0;
            if (!isfinite(triangle[k].uv[0]) || !isfinite(triangle[k].uv[1])) valid = 0;
        }
        if (!valid) continue;

        /* Shade original vertices first. The clipping stage then interpolates
           these varyings at each generated near-plane vertex. */
        if (shader->mode == M3_SHADING_FLAT) {
            m3_vec3 local_pos[3] = {
                geometry->positions[indices[0]],
                geometry->positions[indices[1]],
                geometry->positions[indices[2]]
            };
            m3_vec3 edge1 = m3_vec3_sub(local_pos[1], local_pos[0]);
            m3_vec3 edge2 = m3_vec3_sub(local_pos[2], local_pos[0]);
            m3_vec3 local_normal = m3_vec3_cross(edge1, edge2);
            m3_vec3 world_normal = m3_mat4_transform_direction(normal_mat, local_normal);
            m3_vec3 n;
            if (!m3_vec3_normalize(world_normal, &n)) n = M3_VEC3(0.0f, 1.0f, 0.0f);
            float intensity[3];
            sw_light_rgb(&frame->lights, n, intensity);
            for (int k = 0; k < 3; k++) {
                triangle[k].color[0] = diffuse.x * intensity[0];
                triangle[k].color[1] = diffuse.y * intensity[1];
                triangle[k].color[2] = diffuse.z * intensity[2];
            }
        } else {
            for (int k = 0; k < 3; k++) {
                uint32_t index = indices[k];
                const m3_vec3* local_normal_s = geometry->normals ? &geometry->normals[index] : NULL;
                m3_vec3 local_normal;
                if (local_normal_s) {
                    local_normal = *local_normal_s;
                } else {
                    m3_vec3 edge1 = m3_vec3_sub(geometry->positions[indices[1]],
                                                geometry->positions[indices[0]]);
                    m3_vec3 edge2 = m3_vec3_sub(geometry->positions[indices[2]],
                                                geometry->positions[indices[0]]);
                    local_normal = m3_vec3_cross(edge1, edge2);
                }
                m3_vec3 world_normal = m3_mat4_transform_direction(normal_mat, local_normal);
                m3_vec3 n;
                if (!m3_vec3_normalize(world_normal, &n)) n = M3_VEC3(0.0f, 1.0f, 0.0f);
                float intensity[3];
                sw_light_rgb(&frame->lights, n, intensity);
                float vertex_color[3] = {1.0f, 1.0f, 1.0f};
                if (geometry->colors) {
                    vertex_color[0] = geometry->colors[(size_t)index * 3];
                    vertex_color[1] = geometry->colors[(size_t)index * 3 + 1];
                    vertex_color[2] = geometry->colors[(size_t)index * 3 + 2];
                }
                triangle[k].color[0] = diffuse.x * intensity[0] * vertex_color[0];
                triangle[k].color[1] = diffuse.y * intensity[1] * vertex_color[1];
                triangle[k].color[2] = diffuse.z * intensity[2] * vertex_color[2];
            }
        }

        /* Preserve legacy flat shading: vertex colors only modulate flat draws
           when a texture is present. */
        if (texture && shader->mode == M3_SHADING_FLAT && geometry->colors) {
            for (int k = 0; k < 3; k++) {
                size_t color_index = (size_t)indices[k] * 3;
                for (int c = 0; c < 3; c++)
                    triangle[k].color[c] = (float)triangle[k].color[c] *
                                           geometry->colors[color_index + (size_t)c];
            }
        }

        sw_vertex polygon[SW_CLIP_MAX_VERTICES];
        size_t polygon_count = sw_clip_triangle(triangle, polygon);
        if (polygon_count < 3) continue;

        /* The clipped convex polygon is triangulated as a fan. */
        for (size_t i = 1; i + 1 < polygon_count; i++) {
            sw_vertex clipped_triangle[3] = {polygon[0], polygon[i], polygon[i + 1]};
            sw_rasterize_triangle(backend, width, height, texture, clipped_triangle);
        }
    }
    free(clips);
}

/* ------------------------------------------------------------------ */
/* Frame management                                                    */
/* ------------------------------------------------------------------ */

static void sw_end_frame(void* backend_ptr, const m3_frame* frame) {
    (void)backend_ptr;
    (void)frame;
    /* nothing to finalize: the framebuffer is valid for inspection/export */
    (void)0;
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

static void* sw_create(void* user, const m3_renderer_caps* caps) {
    (void)user; (void)caps;
    m3_software* backend = calloc(1, sizeof(m3_software));
    if (!backend) return NULL;
    backend->width = 0;
    backend->height = 0;
    backend->clear_r = 0.03f;
    backend->clear_g = 0.03f;
    backend->clear_b = 0.04f;
    backend->buffer = NULL;
    backend->zbuffer = NULL;
    return (void*)backend;
}

static void sw_destroy(void* backend_ptr) {
    m3_software* backend = (m3_software*)backend_ptr;
    if (!backend) return;
    free(backend->buffer);
    free(backend->zbuffer);
    free(backend);
}

static bool sw_set_viewport(void* backend_ptr, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)x; (void)y;
    if (w <= 0 || h <= 0 || w > 8192 || h > 8192) return false;
    m3_software* backend = (m3_software*)backend_ptr;
    if (!backend) return false;
    int n = w * h;
    float* buffer = malloc(sizeof(float) * 3 * n);
    float* zbuffer = malloc(sizeof(float) * n);
    if (!buffer || !zbuffer) { free(buffer); free(zbuffer); return false; }
    free(backend->buffer);
    free(backend->zbuffer);
    backend->buffer = buffer;
    backend->zbuffer = zbuffer;
    backend->width = w;
    backend->height = h;
    return true;
}

static void* sw_create_geometry(void* backend_ptr, const m3_mesh* mesh) {
    (void)backend_ptr;
    return sw_geometry_create(mesh);
}

static void sw_destroy_geometry(void* backend_ptr, void* geometry) {
    (void)backend_ptr;
    sw_geometry_destroy((sw_geometry*)geometry);
}

static void* sw_create_shader(void* backend_ptr, m3_shading_mode mode) {
    (void)backend_ptr;
    if (mode != M3_SHADING_FLAT && mode != M3_SHADING_GOURAUD) return NULL;
    sw_shader* shader = malloc(sizeof(sw_shader));
    if (!shader) return NULL;
    shader->mode = mode;
    return shader;
}

static void sw_destroy_shader(void* backend_ptr, void* shader) {
    (void)backend_ptr;
    free(shader);
}

/* ------------------------------------------------------------------ */
/* Interface                                                           */
/* ------------------------------------------------------------------ */

const m3_renderer_interface m3_software_renderer = {
    .create = sw_create,
    .destroy = sw_destroy,
    .set_viewport = sw_set_viewport,
    .create_geometry = sw_create_geometry,
    .destroy_geometry = sw_destroy_geometry,
    .create_shader = sw_create_shader,
    .destroy_shader = sw_destroy_shader,
    .begin_frame = sw_begin_frame,
    .submit = sw_submit,
    .end_frame = sw_end_frame,
};

const m3_renderer_interface* m3_software_renderer_get_interface(void) {
    return &m3_software_renderer;
}

/* ------------------------------------------------------------------ */
/* Public helpers                                                      */
/* ------------------------------------------------------------------ */

m3_software* m3_software_create(void) { return (m3_software*)sw_create(NULL, NULL); }
void m3_software_destroy(m3_software* backend) { sw_destroy(backend); }

size_t m3_software_viewport_size(const m3_software* backend, int* w, int* h) {
    if (!backend) return 0;
    if (w) *w = backend->width;
    if (h) *h = backend->height;
    return (size_t)backend->width * backend->height;
}

const float* m3_software_pixels(const m3_software* backend) {
    return backend ? backend->buffer : NULL;
}

int m3_software_get_pixel(const m3_software* backend, int x, int y, float rgb[3]) {
    if (!backend || x < 0 || y < 0 || x >= backend->width || y >= backend->height) return 0;
    int idx = y * backend->width + x;
    rgb[0] = backend->buffer[idx * 3 + 0];
    rgb[1] = backend->buffer[idx * 3 + 1];
    rgb[2] = backend->buffer[idx * 3 + 2];
    return 1;
}

size_t m3_software_nontrivial_pixel_count(const m3_software* backend) {
    return backend && backend->buffer ? backend->nontrivial_count : 0;
}

int m3_software_write_ppm(const m3_software* backend, const char* path) {
    if (!backend || !path || !backend->buffer) return 0;
    FILE* f = fopen(path, "wb");
    if (!f) return 0;
    fprintf(f, "P6\n%d %d\n255\n", backend->width, backend->height);
    int n = backend->width * backend->height;
    for (int i = 0; i < n; i++) {
        uint8_t r = (uint8_t)(sw_clamp01(backend->buffer[i * 3 + 0]) * 255.0f);
        uint8_t g = (uint8_t)(sw_clamp01(backend->buffer[i * 3 + 1]) * 255.0f);
        uint8_t b = (uint8_t)(sw_clamp01(backend->buffer[i * 3 + 2]) * 255.0f);
        fwrite(&r, 1, 1, f);
        fwrite(&g, 1, 1, f);
        fwrite(&b, 1, 1, f);
    }
    fclose(f);
    return 1;
}
