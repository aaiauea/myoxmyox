/*
 * m3_geometry.h - Mini3 geometry (meshes)
 *
 * A mesh is a dumb container of vertex data, ownership side: the mesh owns
 * its internal arrays. Meshes carry vertex attribute layers
 * (positions, per-vertex normals, per-vertex colors, UVs, indices). Backends are
 * handed m3_mesh directly -- the core never knows what a backend will do
 * with it.
 *
 * Shading modes consume: positions always, normals & colors when present.
 * Faceted ("flat") shading in a backend typically re-derives the face normal
 * from positions and ignores per-vertex normals; Gouraud uses normals and
 * colors for per-vertex lighting.
 *
 * Smoothed normals: m3_mesh_compute_smooth_normals() derives per-vertex
 * normals from the geometry so adjacent faces shade smoothly under
 * per-vertex (Gouraud) shading. It only smooths across vertices that share
 * an index -- split vertices (e.g. the cube's 24 per-face vertices) keep
 * their per-face normals. See the function documentation below.
 */
#ifndef M3_GEOMETRY_H
#define M3_GEOMETRY_H

#include "mini3/m3_math.h"
#include <stdint.h>
#include <stddef.h>

typedef struct m3_mesh m3_mesh;

/* Metadata descriptor; the mesh copies the arrays. All layers are optional
 * except positions and indices. */
typedef struct {
    const m3_vec3* positions;    /* vertex positions; required */
    const float* colors;         /* per-vertex rgb (3 per vertex); optional */
    const m3_vec3* normals;      /* per-vertex normals; optional */
    const uint32_t* indices;     /* triangle indices; required */
    size_t vertex_count;
    size_t index_count;          /* should be a multiple of 3 */
    const float* uvs;            /* optional interleaved U,V; 2 per vertex;
                                 * used ONLY by m3_mesh_create_with_uvs() */
    const float* alphas;         /* optional per-vertex alpha, 1 per vertex;
                                 * used ONLY by m3_mesh_create_full() */
} m3_mesh_desc;

/* Legacy constructor: reads only the original six descriptor fields and
 * creates a mesh WITHOUT UVs, regardless of desc->uvs. This keeps old callers
 * that assign only those fields safe even if the appended field is uninitialized.
 * Invalid indices, nonfinite attributes, size overflow and allocation failures
 * are rejected with NULL. */
m3_mesh* m3_mesh_create(const m3_mesh_desc* desc);
/* Explicit UV opt-in: also reads and copies desc->uvs (NULL means no UVs).
 * Initialize ALL fields, preferably with {0} or designated initializers.
 * Nonfinite UVs are rejected; finite UVs outside [0,1] allow wrapping.
 * Like m3_mesh_create(), returns NULL on invalid input/allocation failure. */
m3_mesh* m3_mesh_create_with_uvs(const m3_mesh_desc* desc);
/* Full constructor: like create_with_uvs, plus desc->alphas (NULL = none;
 * backends then treat every vertex alpha as 1). Local Myoxmyox extension
 * for particles/decals. Initialize ALL fields with {0}/designated init. */
m3_mesh* m3_mesh_create_full(const m3_mesh_desc* desc);
void     m3_mesh_destroy(m3_mesh* mesh); /* accepts NULL */

/* Accessors (const views into the mesh — do not free or mutate). */
size_t   m3_mesh_vertex_count(const m3_mesh* mesh);
size_t   m3_mesh_index_count(const m3_mesh* mesh);
size_t   m3_mesh_triangle_count(const m3_mesh* mesh);
const m3_vec3*      m3_mesh_positions(const m3_mesh* mesh);
const m3_vec3*      m3_mesh_normals(const m3_mesh* mesh); /* NULL if none */
const float*        m3_mesh_colors(const m3_mesh* mesh);  /* NULL if none */
const float*       m3_mesh_uvs(const m3_mesh* mesh); /* NULL if none */
const float*       m3_mesh_alphas(const m3_mesh* mesh); /* NULL if none */
const uint32_t*     m3_mesh_indices(const m3_mesh* mesh);

/* ---- smoothed normals ---- */

/* (Re)generate per-vertex normals from positions and indices, replacing any
 * normals the mesh already had. For each triangle the (unit) face normal is
 * cross(b - a, c - a); every vertex accumulates the unit face normals of its
 * adjacent triangles (each adjacent face contributes equally, regardless of
 * its area), and the accumulated average is normalized.
 *
 * Returns 1 on success, 0 if `mesh` is NULL or allocation fails (in which
 * case any existing normals are left untouched).
 *
 * This is opt-in: meshes created without normals keep `m3_mesh_normals()`
 * returning NULL and faceted shading is unchanged. Smoothing only affects
 * shading that consumes per-vertex normals (e.g. Gouraud); flat shading
 * re-derives per-face normals and ignores this array.
 *
 * Limitations:
 *   - Smoothing follows index sharing only. Geometrically coincident but
 *     distinct vertices (split vertices, UV seams, pole rows) are NOT
 *     welded, so a hard edge can be kept by duplicating vertices, and the
 *     built-in cube stays faceted. Weld or share indices to smooth.
 *   - Degenerate (zero-area) triangles contribute nothing, and a vertex
 *     touched by no non-degenerate triangle (unreferenced, or only touched
 *     by faces whose normals cancel exactly) gets the zero normal (0,0,0).
 *
 * Example:
 *   m3_mesh_desc desc = { .positions = ..., .indices = ..., .normals = NULL, ... };
 *   m3_mesh* mesh = m3_mesh_create(&desc);
 *   m3_mesh_compute_smooth_normals(mesh);   // now smooth-shaded under Gouraud
 */
int m3_mesh_compute_smooth_normals(m3_mesh* mesh);

/* ---- built-in primitives ----
 * These build the mesh via the same m3_mesh machinery so backends treat
 * them like user geometry. */

/* Cube, side length `side` centered on origin, per-face split vertices
 * (24 verts / 36 indices) so flat shading works per face and per-vertex
 * normals are exact per face. */
m3_mesh* m3_mesh_cube(float side);

/* Sphere with `rings` elevation bands x `segments` radial segments,
 * per-vertex normals, white per-vertex color. Lat-long UVs; each row has
 * segments+1 vertices, with coincident U=0/U=1 seam endpoints. */
m3_mesh* m3_mesh_sphere(float radius, uint32_t rings, uint32_t segments);

/* Triangulated flat plane in the XZ plane (centered at origin), `width` x `depth`. */
m3_mesh* m3_mesh_plane(float width, float depth);

/* Wedge ramp rising along +X: height 0 at x=-width/2, height at x=+width/2.
 * Solid wedge occupying x in [-width/2,width/2], z in [-depth/2,depth/2],
 * y in [0, height*(x+width/2)/width]. Centered on the origin in XZ; base at y=0. */
m3_mesh* m3_mesh_ramp(float width, float height, float depth);

#endif /* M3_GEOMETRY_H */
