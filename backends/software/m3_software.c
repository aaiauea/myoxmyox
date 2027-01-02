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
#include "mini3/m3_viewport.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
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
    float* alphas;        /* 1 per vertex, or NULL if none */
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
    float (*clips)[4];   /* reusable clip-space transform storage */
    size_t clips_capacity;
    float* shadow_map;   /* normalized light-space depth 0..1, row 0 = top */
    int shadow_size;     /* allocated square shadow-map size, 0 when none */
};

/* Shadow map sampling state for one main-pass draw. */
typedef struct {
    const float* map;
    int size;
    m3_mat4 view_proj;
    float bias;
    int pcf_samples;
} sw_shadow_ctx;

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
    g->alphas = NULL;
    if (!g->positions || !g->indices) { free(g->positions); free(g->indices); free(g->normals); free(g->colors); free(g->uvs); free(g->alphas); free(g); return NULL; }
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
    const float* alphas = m3_mesh_alphas(mesh);
    if (alphas) {
        g->alphas = malloc(sizeof(float) * vc);
        if (!g->alphas) {
            free(g->positions); free(g->normals); free(g->colors); free(g->uvs);
            free(g->indices); free(g); return NULL;
        }
        memcpy(g->alphas, alphas, sizeof(float) * vc);
    }
    return g;
}

static void sw_geometry_destroy(sw_geometry* g) {
    if (!g) return;
    free(g->positions);
    free(g->normals);
    free(g->colors);
    free(g->uvs);
    free(g->alphas);
    free(g->indices);
    free(g);
}

/* ------------------------------------------------------------------ */
/* Shading                                                             */
/* ------------------------------------------------------------------ */

/* Blinn-Phong highlight for one light. `l` is the unit vector from the
 * surface toward the light, `view` the unit vector from the surface toward
 * the camera, `attenuation` the light's distance falloff (1 for directional
 * lights). Half vector H = normalize(L + V); highl
