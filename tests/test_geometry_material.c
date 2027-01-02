/*
 * test_geometry_material.c - geometry + material + lighting tests.
 */
#include <string.h>
#include "test.h"
#include "mini3/m3_geometry.h"
#include "mini3/m3_material.h"
#include "mini3/m3_light.h"

TEST(cube_geometry) {
    m3_mesh* cube = m3_mesh_cube(1.0f);
    CHECK(cube != NULL);
    CHECK(m3_mesh_vertex_count(cube) == 24);
    CHECK(m3_mesh_index_count(cube) == 36);
    CHECK(m3_mesh_triangle_count(cube) == 12);
    CHECK(m3_mesh_positions(cube) != NULL);
    CHECK(m3_mesh_normals(cube) != NULL);
    CHECK(m3_mesh_colors(cube) != NULL);

    /* check a known vertex: +X face corners have x = 0.5 */
    const m3_vec3* pos = m3_mesh_positions(cube);
    CHECK(fabsf(pos[0].x - 0.5f) < 1e-4f);
    /* normals: +X face all have normal (1,0,0) */
    const m3_vec3* normals = m3_mesh_normals(cube);
    for (int i = 0; i < 4; i++) {
        CHECK(fabsf(normals[i].x - 1.0f) < 1e-4f);
        CHECK(fabsf(normals[i].y) < 1e-4f);
        CHECK(fabsf(normals[i].z) < 1e-4f);
    }
    m3_mesh_destroy(cube);
}

TEST(sphere_geometry) {
    m3_mesh* sphere = m3_mesh_sphere(1.0f, 8, 12);
    CHECK(sphere != NULL);
    CHECK(m3_mesh_vertex_count(sphere) == 9 * 13);
    CHECK(m3_mesh_triangle_count(sphere) == 8 * 12 * 2);
    /* every vertex should be at radius 1 */
    const m3_vec3* pos = m3_mesh_positions(sphere);
    for (size_t i = 0; i < m3_mesh_vertex_count(sphere); i++) {
        CHECK(fabsf(m3_vec3_len(pos[i]) - 1.0f) < 1e-3f);
    }
    /* normals are unit vectors */
    const m3_vec3* normals = m3_mesh_normals(sphere);
    for (size_t i = 0; i < m3_mesh_vertex_count(sphere); i++) {
        CHECK(fabsf(m3_vec3_len(normals[i]) - 1.0f) < 1e-3f);
    }
    m3_mesh_destroy(sphere);
}

TEST(plane_geometry) {
    m3_mesh* plane = m3_mesh_plane(2.0f, 1.0f);
    CHECK(plane != NULL);
    CHECK(m3_mesh_vertex_count(plane) == 4);
    CHECK(m3_mesh_triangle_count(plane) == 2);
    m3_mesh_destroy(plane);
}

TEST(mesh_create_validation) {
    m3_mesh_desc bad = {
        .positions = NULL, .normals = NULL, .colors = NULL, .indices = NULL,
        .vertex_count = 0, .index_count = 0,
    };
    CHECK(m3_mesh_create(&bad) == NULL);

    m3_vec3 pos = M3_VEC3(0, 0, 0);
    m3_mesh_desc good = {
        .positions = &pos, .normals = NULL, .colors = NULL,
        .indices = NULL, .vertex_count = 1, .index_count = 0,
    };
    CHECK(m3_mesh_create(&good) == NULL); /* needs at least 3 indices */

    uint32_t indices[6] = { 0, 0, 0, 0, 0, 0 };
    m3_mesh_desc good_desc = {
        .positions = (m3_vec3[]){ {0,0,0}, {1,0,0}, {0,1,0}, {1,1,0} },
        .normals = NULL, .colors = NULL,
        .indices = indices, .vertex_count = 4, .index_count = 6,
    };
    m3_mesh* mesh = m3_mesh_create(&good_desc);
    CHECK(mesh != NULL);
    CHECK(m3_mesh_vertex_count(mesh) == 4);
    /* Degenerate triangles are accepted; indices must still be in range. */
    m3_mesh_destroy(mesh);
}

TEST(material_lifecycle) {
    m3_material* material = m3_material_create(M3_VEC3(0.8f, 0.4f, 0.4f), M3_SHADING_FLAT);
    CHECK(material != NULL);
    CHECK(m3_material_shading(material) == M3_SHADING_FLAT);
    CHECK(m3_material_diffuse(material).x == 0.8f);

    m3_material_destroy(material);

    CHECK(m3_material_create(M3_VEC3(0, 0, 0), (m3_shading_mode)99) == NULL);

    CHECK(strcmp(m3_shading_mode_name(M3_SHADING_FLAT), "flat") == 0);
    CHECK(strcmp(m3_shading_mode_name(M3_SHADING_GOURAUD), "gouraud") == 0);
}

TEST(lighting_lifecycle) {
    m3_lighting lighting;
    m3_lighting_init(&lighting);
    CHECK(lighting.directional_count == 0);

    m3_lighting_set_ambient(&lighting, M3_VEC3(0.2f, 0.2f, 0.25f));
    CHECK(m3_vec3_dot(lighting.ambient, M3_VEC3(1, 1, 1)) == 0.65f);

    /* add a directional light; direction is normalized */
    m3_vec3 dir = M3_VEC3(10.0f, 1.0f, 5.0f);
    CHECK(m3_lighting_add_directional(&lighting, dir, M3_VEC3(1.0f, 1.0f, 0.9f)) == 0);
    CHECK(lighting.directional_count == 1);
    CHECK_NEAR(m3_vec3_len(lighting.directional[0].direction), 1.0f, 1e-4f);

    /* fill all slots */
    for (int i = 1; i < 4; i++) {
        CHECK(m3_lighting_add_directional(&lighting, M3_VEC3(0, 1, 0), M3_VEC3(0, 0, 0)) == 0);
    }
    CHECK(lighting.directional_count == 4);
    /* one more fails */
    CHECK(m3_lighting_add_directional(&lighting, M3_VEC3(0, 1, 0), M3_VEC3(0, 0, 0)) == -1);
    CHECK(lighting.directional_count == 4);
}

/* Planar quad in XY (z=0), two triangles sharing the 0-2 diagonal. */
static m3_mesh* planar_quad(void) {
    m3_vec3 positions[4] = { {0,0,0}, {1,0,0}, {1,1,0}, {0,1,0} };
    uint32_t indices[6] = { 0, 1, 2, 0, 2, 3 };
    m3_mesh_desc desc = {
        .positions = positions, .normals = NULL, .colors = NULL,
        .indices = indices, .vertex_count = 4, .index_count = 6,
    };
    return m3_mesh_create(&desc);
}

static void check_vec3_near(m3_vec3 v, float x, float y, float z, float eps) {
    CHECK_NEAR(v.x, x, eps);
    CHECK_NEAR(v.y, y, eps);
    CHECK_NEAR(v.z, z, eps);
}

TEST(smooth_normals_planar) {
    m3_mesh* mesh = planar_quad();
    CHECK(mesh != NULL);
    CHECK(m3_mesh_normals(mesh) == NULL); /* not enabled yet */
    CHECK(m3_mesh_compute_smooth_normals(mesh) == 1);
    const m3_vec3* normals = m3_mesh_normals(mesh);
    CHECK(normals != NULL);
    /* both faces have unit normal +Z, so every (shared) vertex does too */
    for (int i = 0; i < 4; i++) {
        check_vec3_near(normals[i], 0.0f, 0.0f, 1.0f, 1e-4f);
        CHECK_NEAR(m3_vec3_len(normals[i]), 1.0f, 1e-4f);
    }
    m3_mesh_destroy(mesh);
}

TEST(smooth_normals_matching_faces) {
    /* two triangles in the same plane sharing an edge: matching face
       normals, shared vertices keep that normal, unshared vertices get it */
    m3_vec3 positions[4] = { {0,0,0}, {1,0,0}, {1,1,0}, {0,1,0} };
    uint32_t indices[6] = { 0, 1, 2, 0, 2, 3 };
    m3_mesh_desc desc = {
        .positions = positions, .normals = NULL, .colors = NULL,
        .indices = indices, .vertex_count = 4, .index_count = 6,
    };
    m3_mesh* mesh = m3_mesh_create(&desc);
    CHECK(m3_mesh_compute_smooth_normals(mesh) == 1);
    const m3_vec3* n = m3_mesh_normals(mesh);
    check_vec3_near(n[0], 0, 0, 1, 1e-4f); /* on the shared diagonal */
    check_vec3_near(n[2], 0, 0, 1, 1e-4f);
    m3_mesh_destroy(mesh);
}

TEST(smooth_normals_different_faces) {
    /* Bent pair: face A (0,1,2) has normal +Z; face B (1,0,3) has normal
       +Y but twice the area. Vertices 0 and 1 are shared, so they get the
       normalized average of the two unit face normals -- equal weight per
       face regardless of area -- while 2 and 3 keep their face normals. */
    m3_vec3 positions[4] = { {0,0,0}, {1,0,0}, {0,1,0}, {0,0,2} };
    uint32_t indices[6] = { 0, 1, 2, 1, 0, 3 };
    m3_mesh_desc desc = {
        .positions = positions, .normals = NULL, .colors = NULL,
        .indices = indices, .vertex_count = 4, .index_count = 6,
    };
    m3_mesh* mesh = m3_mesh_create(&desc);
    CHECK(mesh != NULL);
    CHECK(m3_mesh_compute_smooth_normals(mesh) == 1);
    const m3_vec3* n = m3_mesh_normals(mesh);
    const float d = 0.70710678f; /* 1/sqrt(2) */
    check_vec3_near(n[0], 0.0f, d, d, 1e-4f);
    check_vec3_near(n[1], 0.0f, d, d, 1e-4f);
    check_vec3_near(n[2], 0.0f, 0.0f, 1.0f, 1e-4f);
    check_vec3_near(n[3], 0.0f, 1.0f, 0.0f, 1e-4f);
    for (int i = 0; i < 4; i++) CHECK_NEAR(m3_vec3_len(n[i]), 1.0f, 1e-4f);
    m3_mesh_destroy(mesh);
}

TEST(smooth_normals_normalization_and_recompute) {
    /* Pre-existing (wrong) normals are replaced, and results are unit length
       even when adjacent face normals nearly cancel after averaging. */
    m3_vec3 positions[3] = { {0,0,0}, {3,0,0}, {0,3,0} }; /* big triangle */
    m3_vec3 wrong[3] = { {9,0,0}, {0,9,0}, {0,0,9} };
    uint32_t indices[3] = { 0, 1, 2 };
    m3_mesh_desc desc = {
        .positions = positions, .normals = wrong, .colors = NULL,
        .indices = indices, .vertex_count = 3, .index_count = 3,
    };
    m3_mesh* mesh = m3_mesh_create(&desc);
    CHECK(mesh != NULL);
    CHECK(m3_mesh_compute_smooth_normals(mesh) == 1);
    const m3_vec3* n = m3_mesh_normals(mesh);
    for (int i = 0; i < 3; i++) {
        check_vec3_near(n[i], 0.0f, 0.0f, 1.0f, 1e-4f);
        CHECK_NEAR(m3_vec3_len(n[i]), 1.0f, 1e-4f);
    }
    /* recomputing is idempotent */
    CHECK(m3_mesh_compute_smooth_normals(mesh) == 1);
    check_vec3_near(m3_mesh_normals(mesh)[0], 0.0f, 0.0f, 1.0f, 1e-4f);
    CHECK(m3_mesh_compute_smooth_normals(NULL) == 0);
    m3_mesh_destroy(mesh);
}

TEST(smooth_normals_degenerate_and_unreferenced) {
    /* vertex 3 is unreferenced; triangle (0,1,4) is degenerate (collinear)
       and must neither NaN nor skew the real triangle's normals */
    m3_vec3 positions[5] = { {0,0,0}, {1,0,0}, {0,1,0}, {5,5,5}, {2,0,0} };
    uint32_t indices[6] = { 0, 1, 2, 0, 1, 4 };
    m3_mesh_desc desc = {
        .positions = positions, .normals = NULL, .colors = NULL,
        .indices = indices, .vertex_count = 5, .index_count = 6,
    };
    m3_mesh* mesh = m3_mesh_create(&desc);
    CHECK(mesh != NULL);
    CHECK(m3_mesh_compute_smooth_normals(mesh) == 1);
    const m3_vec3* n = m3_mesh_normals(mesh);
    check_vec3_near(n[0], 0, 0, 1, 1e-4f);
    check_vec3_near(n[1], 0, 0, 1, 1e-4f);
    check_vec3_near(n[2], 0, 0, 1, 1e-4f);
    check_vec3_near(n[3], 0, 0, 0, 1e-4f); /* unreferenced: zero normal */
    check_vec3_near(n[4], 0, 0, 0, 1e-4f); /* only in degenerate triangle */
    m3_mesh_destroy(mesh);
}

TEST(smooth_normals_split_vertices_stay_flat) {
    /* Limitation, by design: smoothing follows shared indices, not shared
       positions. Two triangles that only touch at coincident positions
       (distinct vertices) keep their own face normals. */
    m3_vec3 positions[6] = {
        {0,0,0}, {1,0,0}, {0,1,0},   /* face A, normal +Z */
        {1,0,0}, {0,0,0}, {0,0,1},   /* face B, normal +Y; positions repeat 0/1 */
    };
    uint32_t indices[6] = { 0, 1, 2, 3, 4, 5 };
    m3_mesh_desc desc = {
        .positions = positions, .normals = NULL, .colors = NULL,
        .indices = indices, .vertex_count = 6, .index_count = 6,
    };
    m3_mesh* mesh = m3_mesh_create(&desc);
    CHECK(mesh != NULL);
    CHECK(m3_mesh_compute_smooth_normals(mesh) == 1);
    const m3_vec3* n = m3_mesh_normals(mesh);
    check_vec3_near(n[0], 0, 0, 1, 1e-4f);
    check_vec3_near(n[1], 0, 0, 1, 1e-4f);
    check_vec3_near(n[3], 0, 1, 0, 1e-4f);
    check_vec3_near(n[4], 0, 1, 0, 1e-4f);
    m3_mesh_destroy(mesh);
}

TEST(flat_shading_unchanged_without_smoothing) {
    /* Without opt-in, existing behavior is untouched: a mesh created with
       explicit per-vertex normals keeps them verbatim, and a mesh created
       without normals still has none (flat backends derive face normals). */
    m3_vec3 positions[4] = { {0,0,0}, {1,0,0}, {1,1,0}, {0,1,0} };
    m3_vec3 explicit[4] = { {1,0,0}, {0,1,0}, {0,0,1}, {1,1,1} };
    uint32_t indices[6] = { 0, 1, 2, 0, 2, 3 };
    m3_mesh_desc desc = {
        .positions = positions, .normals = explicit, .colors = NULL,
        .indices = indices, .vertex_count = 4, .index_count = 6,
    };
    m3_mesh* mesh = m3_mesh_create(&desc);
    CHECK(mesh != NULL);
    const m3_vec3* n = m3_mesh_normals(mesh);
    for (int i = 0; i < 4; i++)
        check_vec3_near(n[i], explicit[i].x, explicit[i].y, explicit[i].z, 0.0f);
    m3_mesh_destroy(mesh);

    m3_mesh* plain = planar_quad();
    CHECK(plain != NULL);
    CHECK(m3_mesh_normals(plain) == NULL);
    m3_mesh_destroy(plain);

    /* Built-in cube: per-face split vertices keep exact per-face normals. */
    m3_mesh* cube = m3_mesh_cube(1.0f);
    CHECK(cube != NULL);
    const m3_vec3* cn = m3_mesh_normals(cube);
    check_vec3_near(cn[0], 1, 0, 0, 1e-4f);   /* +X face */
    check_vec3_near(cn[16], 0, 0, 1, 1e-4f);  /* +Z face */
    m3_mesh_destroy(cube);
}

TEST_MAIN(RUN(cube_geometry), RUN(sphere_geometry), RUN(plane_geometry),
          RUN(mesh_create_validation), RUN(material_lifecycle), RUN(lighting_lifecycle),
          RUN(smooth_normals_planar), RUN(smooth_normals_matching_faces),
          RUN(smooth_normals_different_faces), RUN(smooth_normals_normalization_and_recompute),
          RUN(smooth_normals_degenerate_and_unreferenced), RUN(smooth_normals_split_vertices_stay_flat),
          RUN(flat_shading_unchanged_without_smoothing));
