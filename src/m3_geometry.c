/*
 * m3_geometry.c - Mini3 mesh construction (see m3_geometry.h).
 */
#include "mini3/m3_geometry.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>

struct m3_mesh {
    size_t vertex_count;
    size_t index_count;
    m3_vec3* positions;
    m3_vec3* normals;   /* NULL if not provided */
    float* colors;      /* 3 floats per vertex, NULL if not provided */
    float* uvs;
    float* alphas;      /* 1 float per vertex, NULL if not provided */
    uint32_t* indices;
};

static m3_mesh* mesh_create(const m3_mesh_desc* desc, const float* uvs, const float* alphas) {
    if (!desc || !desc->positions || !desc->indices || desc->vertex_count == 0 || desc->index_count == 0)
        return NULL;
    if (desc->index_count % 3 != 0) return NULL;

    if (desc->vertex_count > UINT32_MAX ||
        desc->vertex_count > SIZE_MAX / sizeof(m3_vec3) ||
        desc->vertex_count > SIZE_MAX / (3 * sizeof(float)) ||
        desc->index_count > SIZE_MAX / sizeof(uint32_t)) return NULL;
    for (size_t i = 0; i < desc->index_count; i++)
        if (desc->indices[i] >= desc->vertex_count) return NULL;
    for (size_t i = 0; i < desc->vertex_count; i++) {
        m3_vec3 p = desc->positions[i];
        if (!isfinite(p.x) || !isfinite(p.y) || !isfinite(p.z)) return NULL;
        if (desc->normals) {
            m3_vec3 n = desc->normals[i];
            if (!isfinite(n.x) || !isfinite(n.y) || !isfinite(n.z)) return NULL;
        }
        if (desc->colors) for (int c = 0; c < 3; c++)
            if (!isfinite(desc->colors[3*i+c])) return NULL;
        if (uvs && (!isfinite(uvs[2*i]) || !isfinite(uvs[2*i+1]))) return NULL;
        if (alphas && !isfinite(alphas[i])) return NULL;
    }

    m3_mesh* mesh = calloc(1, sizeof(m3_mesh));
    if (!mesh) return NULL;
    mesh->vertex_count = desc->vertex_count;
    mesh->index_count = desc->index_count;
    mesh->positions = malloc(sizeof(m3_vec3) * desc->vertex_count);
    mesh->indices = malloc(sizeof(uint32_t) * desc->index_count);
    mesh->normals = NULL;
    mesh->colors = NULL;
    if (!mesh->positions || !mesh->indices) { m3_mesh_destroy(mesh); return NULL; }
    memcpy(mesh->positions, desc->positions, sizeof(m3_vec3) * desc->vertex_count);
    memcpy(mesh->indices, desc->indices, sizeof(uint32_t) * desc->index_count);
    if (desc->normals) {
        mesh->normals = malloc(sizeof(m3_vec3) * desc->vertex_count);
        if (!mesh->normals) { m3_mesh_destroy(mesh); return NULL; }
        memcpy(mesh->normals, desc->normals, sizeof(m3_vec3) * desc->vertex_count);
    }
    if (desc->colors) {
        mesh->colors = malloc(sizeof(float) * 3 * desc->vertex_count);
        if (!mesh->colors) { m3_mesh_destroy(mesh); return NULL; }
        memcpy(mesh->colors, desc->colors, sizeof(float) * 3 * desc->vertex_count);
    }
    if (uvs) {
        mesh->uvs = malloc(sizeof(float) * 2 * desc->vertex_count);
        if (!mesh->uvs) { m3_mesh_destroy(mesh); return NULL; }
        memcpy(mesh->uvs, uvs, sizeof(float) * 2 * desc->vertex_count);
    }
    if (alphas) {
        mesh->alphas = malloc(sizeof(float) * desc->vertex_count);
        if (!mesh->alphas) { m3_mesh_destroy(mesh); return NULL; }
        memcpy(mesh->alphas, alphas, sizeof(float) * desc->vertex_count);
    }
    return mesh;
}

/* Never inspect the appended field on the legacy entry point: callers may
 * initialize only the original six members, leaving uvs indeterminate. */
m3_mesh* m3_mesh_create(const m3_mesh_desc* desc) {
    return mesh_create(desc, NULL, NULL);
}

m3_mesh* m3_mesh_create_with_uvs(const m3_mesh_desc* desc) {
    return desc ? mesh_create(desc, desc->uvs, NULL) : NULL;
}

m3_mesh* m3_mesh_create_full(const m3_mesh_desc* desc) {
    return desc ? mesh_create(desc, desc->uvs, desc->alphas) : NULL;
}

void m3_mesh_destroy(m3_mesh* mesh) {
    if (!mesh) return;
    free(mesh->positions);
    free(mesh->normals);
    free(mesh->colors);
    free(mesh->uvs);
    free(mesh->alphas);
    free(mesh->indices);
    free(mesh);
}

size_t m3_mesh_vertex_count(const m3_mesh* mesh) { return mesh ? mesh->vertex_count : 0; }
size_t m3_mesh_index_count(const m3_mesh* mesh) { return mesh ? mesh->index_count : 0; }
size_t m3_mesh_triangle_count(const m3_mesh* mesh) { return mesh ? mesh->index_count / 3 : 0; }
const m3_vec3* m3_mesh_positions(const m3_mesh* mesh) { return mesh ? mesh->positions : NULL; }
const m3_vec3* m3_mesh_normals(const m3_mesh* mesh) { return mesh ? mesh->normals : NULL; }
const float* m3_mesh_colors(const m3_mesh* mesh) { return mesh ? mesh->colors : NULL; }
const float* m3_mesh_uvs(const m3_mesh* mesh) { return mesh ? mesh->uvs : NULL; }
const float*       m3_mesh_alphas(const m3_mesh* mesh) { return mesh ? mesh->alphas : NULL; }
const uint32_t* m3_mesh_indices(const m3_mesh* mesh) { return mesh ? mesh->indices : NULL; }

int m3_mesh_compute_smooth_normals(m3_mesh* mesh) {
    if (!mesh) return 0;
    m3_vec3* smoothed = calloc(mesh->vertex_count, sizeof(m3_vec3));
    if (!smoothed) return 0;
    for (size_t t = 0; t + 2 < mesh->index_count; t += 3) {
        uint32_t ia = mesh->indices[t], ib = mesh->indices[t + 1], ic = mesh->indices[t + 2];
        m3_vec3 edge_b = m3_vec3_sub(mesh->positions[ib], mesh->positions[ia]);
        m3_vec3 edge_c = m3_vec3_sub(mesh->positions[ic], mesh->positions[ia]);
        m3_vec3 face;
        if (!m3_vec3_normalize(m3_vec3_cross(edge_b, edge_c), &face)) continue; /* degenerate */
        smoothed[ia] = m3_vec3_add(smoothed[ia], face);
        smoothed[ib] = m3_vec3_add(smoothed[ib], face);
        smoothed[ic] = m3_vec3_add(smoothed[ic], face);
    }
    for (size_t i = 0; i < mesh->vertex_count; i++) {
        m3_vec3 n;
        m3_vec3_normalize(smoothed[i], &n); /* writes zero if unreferenced/cancelled */
        smoothed[i] = n;
    }
    free(mesh->normals);
    mesh->normals = smoothed;
    return 1;
}

/* ---------------- built-in primitives ---------------- */

/*
 * A cube with 24 vertices (4 per face, per-face duplicated), normals equal to
 * the face normal, per-vertex color = white. 36 indices.
 */
m3_mesh* m3_mesh_cube(float side) {
    if (!isfinite(side) || side <= 0) return NULL;
    float h = side * 0.5f;
    float y = h; /* shorthand */

    /* Face definitions: normal + the 4 corner verts (in local coords). */
    m3_vec3 face_normals[6] = {
        { 1.0f, 0.0f, 0.0f }, { -1.0f, 0.0f, 0.0f },
        { 0.0f, 1.0f, 0.0f }, { 0.0f, -1.0f, 0.0f },
        { 0.0f, 0.0f, 1.0f }, { 0.0f, 0.0f, -1.0f }
    };
    /* corners per axis of the face, all unit signs */
    m3_vec3 corners[6][4] = {
        /* +X face */ { { h, -y, -y }, { h, y, -y }, { h, y, y }, { h, -y, y } },
        /* -X face */ { { -h, -y, y }, { -h, y, y }, { -h, y, -y }, { -h, -y, -y } },
        /* +Y face */ { { -h, y, -y }, { -h, y, y }, { h, y, y }, { h, y, -y } },
        /* -Y face */ { { -h, -y, y }, { -h, -y, -y }, { h, -y, -y }, { h, -y, y } },
        /* +Z face */ { { -h, -y, y }, { h, -y, y }, { h, y, y }, { -h, y, y } },
        /* -Z face */ { { h, -y, -y }, { -h, -y, -y }, { -h, y, -y }, { h, y, -y } }
    };

    m3_vec3 positions[24];
    m3_vec3 normals[24];
    float colors[24 * 3];
    float uvs[24 * 2];
    const float face_uvs[8] = {0,0, 1,0, 1,1, 0,1};
    for (int f = 0; f < 6; f++) {
        for (int c = 0; c < 4; c++) {
            int v = f * 4 + c;
            uvs[2*v] = face_uvs[2*c];
            uvs[2*v+1] = face_uvs[2*c+1];
            positions[v] = corners[f][c];
            normals[v] = face_normals[f];
            colors[v * 3 + 0] = 1.0f;
            colors[v * 3 + 1] = 1.0f;
            colors[v * 3 + 2] = 1.0f;
        }
    }
    uint32_t indices[36];
    for (int f = 0; f < 6; f++) {
        int base = f * 4;
        int i = f * 6;
        indices[i + 0] = base + 0;
        indices[i + 1] = base + 1;
        indices[i + 2] = base + 2;
        indices[i + 3] = base + 0;
        indices[i + 4] = base + 2;
        indices[i + 5] = base + 3;
    }
    m3_mesh_desc desc = {
        .uvs = uvs,
        .positions = positions,
        .normals = normals,
        .colors = colors,
        .indices = indices,
        .vertex_count = 24,
        .index_count = 36,
    };
    return m3_mesh_create_with_uvs(&desc);
}

m3_mesh* m3_mesh_sphere(float radius, uint32_t rings, uint32_t segments) {
    if (!isfinite(radius) || radius <= 0 || rings < 2 || segments < 3 ||
        rings == UINT32_MAX || segments == UINT32_MAX) return NULL;
    uint64_t vc = ((uint64_t)rings + 1) * ((uint64_t)segments + 1);
    if (vc > UINT32_MAX || vc > SIZE_MAX / sizeof(m3_vec3) ||
        vc > SIZE_MAX / (3 * sizeof(float))) return NULL;
    uint64_t ic = (uint64_t)rings * segments * 6;
    if (ic > SIZE_MAX / sizeof(uint32_t)) return NULL;
    size_t vcount = (size_t)vc, icount = (size_t)ic;
    uint32_t stride = segments + 1;
    m3_vec3* positions = malloc(sizeof(m3_vec3) * vcount);
    m3_vec3* normals = malloc(sizeof(m3_vec3) * vcount);
    float* colors = malloc(sizeof(float) * 3 * vcount);
    uint32_t* indices = malloc(sizeof(uint32_t) * icount);
    float* uvs = malloc(sizeof(float) * 2 * vcount);
    if (!positions || !normals || !colors || !indices || !uvs) {
        free(positions); free(normals); free(colors); free(indices); free(uvs);
        return NULL;
    }
    for (uint32_t r = 0; r <= rings; r++) {
        float phi = -M3_PI * 0.5f + (M3_PI * (float)r / (float)rings);
        for (uint32_t s = 0; s <= segments; s++) {
            float theta = s == segments ? 0.0f : 2.0f * M3_PI * (float)s / (float)segments;
            float sp = sinf(phi), cp = cosf(phi);
            float st = sinf(theta), ct = cosf(theta);
            m3_vec3 p = M3_VEC3(radius * cp * st, radius * sp, radius * cp * ct);
            size_t v = (size_t)r * stride + s;
            uvs[2*v] = (float)s / segments;
            uvs[2*v+1] = (float)r / rings;
            positions[v] = p;
            m3_vec3 n = { p.x / radius, p.y / radius, p.z / radius };
            if (!m3_vec3_normalize(n, &normals[v])) normals[v] = M3_VEC3(0.0f, 1.0f, 0.0f);
            colors[v * 3 + 0] = 1.0f;
            colors[v * 3 + 1] = 1.0f;
            colors[v * 3 + 2] = 1.0f;
        }
    }
    size_t i = 0;
    for (uint32_t r = 0; r < rings; r++) {
        for (uint32_t s = 0; s < segments; s++) {
            uint32_t s2 = s + 1;
            uint32_t v0 = r * stride + s;
            uint32_t v1 = r * stride + s2;
            uint32_t v2 = (r + 1) * stride + s;
            uint32_t v3 = (r + 1) * stride + s2;
            indices[i++] = v0; indices[i++] = v2; indices[i++] = v1;
            indices[i++] = v1; indices[i++] = v2; indices[i++] = v3;
        }
    }
    m3_mesh_desc desc = {
        .uvs = uvs,
        .positions = positions,
        .normals = normals,
        .colors = colors,
        .indices = indices,
        .vertex_count = vcount,
        .index_count = icount,
    };
    m3_mesh* mesh = m3_mesh_create_with_uvs(&desc);
    free(positions); free(normals); free(colors); free(indices); free(uvs);
    return mesh;
}

m3_mesh* m3_mesh_plane(float width, float depth) {
    if (!isfinite(width) || !isfinite(depth) || width <= 0 || depth <= 0) return NULL;
    float uvs[8] = {0,0, 1,0, 1,1, 0,1};
    float hw = width * 0.5f, hd = depth * 0.5f;
    m3_vec3 positions[4] = {
        { -hw, 0.0f, -hd }, { hw, 0.0f, -hd }, { hw, 0.0f, hd }, { -hw, 0.0f, hd }
    };
    m3_vec3 normals[4] = {
        { 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }, { 0.0f, 1.0f, 0.0f }
    };
    float colors[4 * 3] = {
        1.0f, 1.0f, 1.0f,  1.0f, 1.0f, 1.0f,  1.0f, 1.0f, 1.0f,  1.0f, 1.0f, 1.0f
    };
    uint32_t indices[6] = { 0, 2, 1, 0, 3, 2 };
    m3_mesh_desc desc = {
        .uvs = uvs,
        .positions = positions,
        .normals = normals,
        .colors = colors,
        .indices = indices,
        .vertex_count = 4,
        .index_count = 6,
    };
    return m3_mesh_create_with_uvs(&desc);
}

m3_mesh* m3_mesh_ramp(float width, float height, float depth) {
    if (!isfinite(width) || !isfinite(height) || !isfinite(depth) ||
        width <= 0 || height <= 0 || depth <= 0) return NULL;
    float hw = width * 0.5f, hd = depth * 0.5f;
    /* 8 vertices: bottom 4 (y=0) + top 4 (sloped). */
    m3_vec3 positions[8] = {
        { -hw, 0.0f, -hd }, {  hw, 0.0f, -hd }, {  hw, 0.0f,  hd }, { -hw, 0.0f,  hd },
        { -hw, 0.0f, -hd }, {  hw, height, -hd }, {  hw, height,  hd }, { -hw, 0.0f,  hd }
    };
    /* Per-vertex normals are optional (flat shading re-derives face normals). */
    uint32_t indices[] = {
        /* bottom */ 0, 2, 1,  0, 3, 2,
        /* top slope */ 4, 5, 6,  4, 6, 7,
        /* back (z=-hd) */ 0, 1, 5,  0, 5, 4,
        /* front (z=+hd) */ 3, 7, 6,  3, 6, 2,
        /* right (x=+hw) */ 1, 2, 6,  1, 6, 5,
    };
    size_t icount = sizeof(indices) / sizeof(indices[0]);
    float colors[8 * 3];
    for (int i = 0; i < 8 * 3; i++) colors[i] = 1.0f;
    m3_mesh_desc desc = {
        .positions = positions,
        .indices = indices,
        .colors = colors,
        .vertex_count = 8,
        .index_count = icount,
    };
    return m3_mesh_create(&desc);
}
