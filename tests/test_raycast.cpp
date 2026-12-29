/* SPDX-License-Identifier: GPL-3.0-only */
/* test_raycast.cpp - raycasting against Mini3 scene geometry.
 *
 * Covers: ray/AABB, ray/sphere and ray/triangle primitives, indexed and
 * non-indexed triangle lists, hits and misses on scene cubes, rotated nodes,
 * hierarchical transforms, max-distance clipping, backface normals, all-hits
 * queries, and correct world-space normals/positions under non-uniform scaling.
 * No object in this test owns a rigidbody: scene geometry alone is raycastable.
 */
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "myx_raycast.h"

#include <cmath>
#include <cstdio>
#include <vector>

static int g_failures = 0;

#define CHECK(cond, name) do { \
    if (cond) { std::printf("ok   %s\n", name); } \
    else { std::printf("FAIL %s (%s:%d)\n", name, __FILE__, __LINE__); ++g_failures; } \
} while (0)

#define CHECK_NEAR(actual, expected, eps, name) do { \
    const double _a = (double)(actual), _e = (double)(expected); \
    if (std::fabs(_a - _e) <= (eps)) { std::printf("ok   %s\n", name); } \
    else { \
        std::printf("FAIL %s: got %.6f expected %.6f (eps %.6f) (%s:%d)\n", \
                    name, _a, _e, (double)(eps), __FILE__, __LINE__); \
        ++g_failures; \
    } \
} while (0)

namespace {

m3_vec3 v3(float x, float y, float z) { return M3_VEC3(x, y, z); }
float dot3(m3_vec3 a, m3_vec3 b) { return m3_vec3_dot(a, b); }

/* Builds a single-triangle mesh in local space. */
m3_mesh* make_triangle(m3_vec3 a, m3_vec3 b, m3_vec3 c) {
    const m3_vec3 positions[3] = {a, b, c};
    const uint32_t indices[3] = {0, 1, 2};
    m3_mesh_desc desc = {};
    desc.positions = positions;
    desc.indices = indices;
    desc.vertex_count = 3;
    desc.index_count = 3;
    return m3_mesh_create(&desc);
}

m3_vec3 normalized(m3_vec3 v) {
    m3_vec3 out;
    if (!m3_vec3_normalize(v, &out)) return v3(0, 0, 0);
    return out;
}

/* ---------------- primitives ---------------- */

void test_ray_aabb() {
    float t = -1.0f;
    const m3_vec3 dir = v3(0, 0, -1);
    CHECK(myx::ray_aabb(v3(0, 0, 5), dir, v3(-1, -1, -1), v3(1, 1, 1), 0.0f, &t),
          "ray/AABB hit");
    CHECK_NEAR(t, 4.0f, 1e-5, "ray/AABB hit distance");

    CHECK(!myx::ray_aabb(v3(5, 0, 5), dir, v3(-1, -1, -1), v3(1, 1, 1), 0.0f, &t),
          "ray/AABB miss (ray passes beside the box)");
    CHECK(!myx::ray_aabb(v3(0, 0, -5), dir, v3(-1, -1, -1), v3(1, 1, 1), 0.0f, &t),
          "ray/AABB miss (box behind the ray)");
    CHECK(!myx::ray_aabb(v3(0, 0, 5), dir, v3(-1, -1, -1), v3(1, 1, 1), 3.0f, &t),
          "ray/AABB respects max_distance");
    CHECK(myx::ray_aabb(v3(0, 0, 5), dir, v3(-1, -1, -1), v3(1, 1, 1), 4.5f, &t),
          "ray/AABB within max_distance");
    CHECK(myx::ray_aabb(v3(0, 0, 0), dir, v3(-1, -1, -1), v3(1, 1, 1), 0.0f, &t),
          "ray/AABB from inside the box");
    CHECK_NEAR(t, 0.0f, 1e-6, "ray/AABB inside hit starts at the origin");
}

void test_ray_sphere() {
    float t = -1.0f;
    const m3_vec3 dir = v3(0, 0, -1);
    CHECK(myx::ray_sphere(v3(0, 0, 5), dir, v3(0, 0, 0), 1.0f, 0.0f, &t),
          "ray/sphere hit");
    CHECK_NEAR(t, 4.0f, 1e-5, "ray/sphere hit distance");
    CHECK(!myx::ray_sphere(v3(3, 0, 5), dir, v3(0, 0, 0), 1.0f, 0.0f, &t),
          "ray/sphere miss");
    CHECK(!myx::ray_sphere(v3(0, 0, 5), dir, v3(0, 0, 0), 1.0f, 3.0f, &t),
          "ray/sphere respects max_distance");
    CHECK(myx::ray_sphere(v3(0, 0, 0), v3(0, 0, 1), v3(0, 0, 0), 1.0f, 0.0f, &t),
          "ray/sphere from inside returns the exit hit");
    CHECK_NEAR(t, 1.0f, 1e-5, "ray/sphere exit distance");
}

void test_triangle_soup() {
    /* Non-indexed triangle soup (no index array). */
    const m3_vec3 positions[3] = {v3(-1, -1, 0), v3(1, -1, 0), v3(0, 1, 0)};
    myx::TriangleSoup soup;
    soup.positions = positions;
    soup.vertex_count = 3;
    soup.indices = nullptr;
    soup.index_count = 0;

    myx::TriangleHit hit;
    CHECK(myx::ray_triangle_soup(soup, v3(0, 0, 2), v3(0, 0, -1), 0.0f, &hit),
          "non-indexed triangle soup hit");
    CHECK_NEAR(hit.distance, 2.0f, 1e-5, "non-indexed triangle hit distance");
    CHECK(hit.triangle_index == 0, "non-indexed triangle index");
    CHECK_NEAR(hit.normal.z, 1.0f, 1e-5, "non-indexed triangle normal");

    CHECK(!myx::ray_triangle_soup(soup, v3(3, 3, 2), v3(0, 0, -1), 0.0f, &hit),
          "non-indexed triangle soup miss");
    CHECK(!myx::ray_triangle_soup(soup, v3(0, 0, 2), v3(0, 0, -1), 1.0f, &hit),
          "triangle soup respects max_distance");

    /* Indexed soup with the same geometry, plus a second triangle behind. */
    const m3_vec3 indexed_positions[6] = {v3(-1, -1, 0), v3(1, -1, 0), v3(0, 1, 0),
                                          v3(-1, -1, -2), v3(1, -1, -2), v3(0, 1, -2)};
    const uint32_t indices[6] = {0, 1, 2, 3, 4, 5};
    myx::TriangleSoup indexed;
    indexed.positions = indexed_positions;
    indexed.vertex_count = 6;
    indexed.indices = indices;
    indexed.index_count = 6;
    CHECK(myx::ray_triangle_soup(indexed, v3(0, 0, 2), v3(0, 0, -1), 0.0f, &hit),
          "indexed soup hit");
    CHECK_NEAR(hit.distance, 2.0f, 1e-5, "indexed soup returns the nearest triangle");
    CHECK(hit.triangle_index == 0, "indexed soup triangle index");
    CHECK(myx::ray_triangle_soup(indexed, v3(0, 0, 2), v3(0, 0, -1), 10.0f, &hit),
          "indexed soup hit within a large max_distance");
}

/* ---------------- scene queries ---------------- */

struct SceneFixture {
    m3_scene* scene = nullptr;
    m3_mesh* cube = nullptr;
    m3_node* cube_node = nullptr;

    SceneFixture() {
        scene = m3_scene_create();
        cube = m3_mesh_cube(2.0f); /* [-1, 1] on every axis */
        cube_node = m3_scene_add_node(scene, "cube");
        m3_node_set_drawable(cube_node, cube, nullptr);
    }
    ~SceneFixture() {
        m3_scene_destroy(scene);
        m3_mesh_destroy(cube);
    }
};

void test_scene_hits_and_misses() {
    SceneFixture fixture;
    myx::Ray ray;
    ray.origin = v3(0, 0, 5);
    ray.direction = v3(0, 0, -1);

    myx::RaycastHit hit;
    CHECK(myx::scene_raycast(fixture.scene, ray, &hit), "ray hits a cube in the scene");
    CHECK(hit.object == fixture.cube_node, "hit reports the mesh-owning node");
    CHECK_NEAR(hit.distance, 4.0f, 1e-5, "cube hit distance");
    CHECK_NEAR(hit.point.x, 0.0f, 1e-5, "cube hit point x");
    CHECK_NEAR(hit.point.z, 1.0f, 1e-5, "cube hit point z");
    CHECK_NEAR(hit.normal.z, 1.0f, 1e-5, "cube hit normal faces the ray");
    CHECK(hit.triangle_index >= 0 && hit.triangle_index < 12,
          "cube hit reports a triangle index");

    /* Miss: reset and report no object. */
    myx::Ray miss;
    miss.origin = v3(5, 0, 5);
    miss.direction = v3(0, 0, -1);
    hit.object = fixture.cube_node;
    CHECK(!myx::scene_raycast(fixture.scene, miss, &hit), "ray misses a cube off-axis");
    CHECK(hit.object == nullptr, "a miss clears the hit object");
    CHECK_NEAR(hit.distance, 0.0f, 1e-6, "a miss reports zero distance");

    /* Rays pointing away, degenerate directions and max_distance clipping. */
    myx::Ray backwards;
    backwards.origin = v3(0, 0, 5);
    backwards.direction = v3(0, 0, 1);
    CHECK(!myx::scene_raycast(fixture.scene, backwards, &hit), "ray pointing away misses");

    myx::Ray degenerate;
    degenerate.origin = v3(0, 0, 5);
    degenerate.direction = v3(0, 0, 0);
    CHECK(!myx::scene_raycast(fixture.scene, degenerate, &hit), "zero direction misses");

    myx::Ray near_ray = ray;
    near_ray.max_distance = 3.9f;
    CHECK(!myx::scene_raycast(fixture.scene, near_ray, &hit), "max_distance clips a cube hit");
    near_ray.max_distance = 4.5f;
    CHECK(myx::scene_raycast(fixture.scene, near_ray, &hit), "max_distance admits a cube hit");

    /* Non-normalized direction still yields a world-space distance. */
    myx::Ray long_dir;
    long_dir.origin = v3(0, 0, 5);
    long_dir.direction = v3(0, 0, -10);
    CHECK(myx::scene_raycast(fixture.scene, long_dir, &hit), "non-unit direction hits");
    CHECK_NEAR(hit.distance, 4.0f, 1e-5, "non-unit direction distance is world-space");

    /* A ray from inside the cube hits the far face with a normal facing back. */
    myx::Ray inside;
    inside.origin = v3(0, 0, 0);
    inside.direction = v3(0, 0, -1);
    CHECK(myx::scene_raycast(fixture.scene, inside, &hit), "ray from inside the cube hits");
    CHECK_NEAR(hit.distance, 1.0f, 1e-5, "inside hit is on the far face");
    CHECK_NEAR(hit.normal.z, 1.0f, 1e-5, "backface normal is flipped toward the ray");
}

void test_rotated_and_hierarchical_nodes() {
    SceneFixture fixture;
    const float yaw45 = (float)(M3_PI / 4.0);
    m3_node_set_rotation(fixture.cube_node, m3_quat_from_euler(0.0f, yaw45, 0.0f));

    myx::Ray ray;
    ray.origin = v3(0, 0, 5);
    ray.direction = v3(0, 0, -1);
    myx::RaycastHit hit;
    CHECK(myx::scene_raycast(fixture.scene, ray, &hit), "ray hits rotated geometry");
    const float expected_z = sqrtf(2.0f); /* rotated half extent along z */
    CHECK_NEAR(hit.distance, 5.0f - expected_z, 1e-4, "rotated cube hit distance");
    CHECK_NEAR(hit.point.z, expected_z, 1e-4, "rotated cube world-space hit point");
    const m3_vec3 expected_normal = v3(sinf(yaw45), 0.0f, cosf(yaw45));
    CHECK(dot3(hit.normal, expected_normal) > 0.9999f, "rotated cube world-space normal");

    /* Hierarchy: the parent's transform moves the child's mesh. */
    m3_scene* scene = m3_scene_create();
    m3_node* parent = m3_scene_add_node(scene, "parent");
    m3_node_set_position(parent, v3(0, 0, 2));
    m3_mesh* cube = m3_mesh_cube(2.0f);
    m3_node* child = m3_scene_add_node(scene, "child");
    m3_node_add_child(parent, child);
    m3_node_set_drawable(child, cube, nullptr);

    myx::RaycastHit child_hit;
    const myx::Ray down_z = ray;
    CHECK(myx::scene_raycast(scene, down_z, &child_hit), "ray hits a nested child node");
    CHECK(child_hit.object == child, "nested hit reports the child node");
    CHECK_NEAR(child_hit.distance, 2.0f, 1e-5, "parent transform offsets the hit distance");
    CHECK_NEAR(child_hit.point.z, 3.0f, 1e-5, "parent transform offsets the hit point");

    m3_scene_destroy(scene);
    m3_mesh_destroy(cube);
}

void test_non_uniform_scaling_normals() {
    /* A slanted triangle: its local normal is not aligned with any scale axis,
     * which is exactly the case where direction transforms give the wrong
     * normal and the inverse-transpose normal matrix is required. */
    const m3_vec3 a = v3(0, 0, 0);
    const m3_vec3 b = v3(1, 0, 1);
    const m3_vec3 c = v3(0, 1, -1);
    m3_mesh* mesh = make_triangle(a, b, c);
    CHECK(mesh != nullptr, "slanted triangle mesh created");

    m3_scene* scene = m3_scene_create();
    m3_node* node = m3_scene_add_node(scene, "slanted");
    m3_node_set_drawable(node, mesh, nullptr);
    m3_node_set_transform(node, v3(1.0f, -2.0f, 0.5f),
                          m3_quat_from_euler(0.0f, 0.35f, 0.0f), /* yaw */
                          v3(4.0f, 0.5f, 1.0f));                   /* non-uniform */

    const m3_mat4 world = m3_node_world(node);
    const m3_vec3 local_normal = normalized(m3_vec3_cross(m3_vec3_sub(b, a),
                                                          m3_vec3_sub(c, a)));
    const m3_vec3 world_normal =
        normalized(m3_mat4_transform_direction(m3_mat4_normal_matrix(world), local_normal));
    const m3_vec3 naive_normal = normalized(m3_mat4_transform_direction(world, local_normal));
    CHECK(dot3(world_normal, naive_normal) < 0.98f,
          "test geometry distinguishes normals from direction transforms");

    const m3_vec3 local_centroid =
        m3_vec3_scale(m3_vec3_add(m3_vec3_add(a, b), c), 1.0f / 3.0f);
    const m3_vec3 world_centroid = m3_mat4_transform_point(world, local_centroid);

    myx::Ray ray;
    ray.origin = m3_vec3_add(world_centroid, m3_vec3_scale(world_normal, 5.0f));
    ray.direction = m3_vec3_scale(world_normal, -1.0f);

    myx::RaycastHit hit;
    CHECK(myx::scene_raycast(scene, ray, &hit), "ray hits non-uniformly scaled geometry");
    CHECK_NEAR(hit.distance, 5.0f, 1e-3, "non-uniform scale hit distance in world units");
    CHECK_NEAR(hit.point.x, world_centroid.x, 1e-4, "non-uniform scale hit point x");
    CHECK_NEAR(hit.point.y, world_centroid.y, 1e-4, "non-uniform scale hit point y");
    CHECK_NEAR(hit.point.z, world_centroid.z, 1e-4, "non-uniform scale hit point z");
    CHECK(dot3(hit.normal, world_normal) > 0.9999f,
          "non-uniform scale normal matches the inverse-transpose transform");
    CHECK(dot3(hit.normal, naive_normal) < 0.98f,
          "non-uniform scale normal is not the naive direction transform");

    /* The returned point must lie on the surface plane. */
    const m3_vec3 world_a = m3_mat4_transform_point(world, a);
    CHECK(std::fabs(dot3(m3_vec3_sub(hit.point, world_a), world_normal)) < 1e-4f,
          "hit point lies on the transformed surface plane");

    m3_scene_destroy(scene);
    m3_mesh_destroy(mesh);
}

void test_all_hits() {
    SceneFixture fixture;
    m3_mesh* far_cube = m3_mesh_cube(2.0f);
    m3_node* far_node = m3_scene_add_node(fixture.scene, "far");
    m3_node_set_position(far_node, v3(0, 0, -4));
    m3_node_set_drawable(far_node, far_cube, nullptr);

    myx::Ray ray;
    ray.origin = v3(0, 0, 5);
    ray.direction = v3(0, 0, -1);

    myx::RaycastHit nearest;
    CHECK(myx::scene_raycast(fixture.scene, ray, &nearest), "nearest-hit query hits the front cube");
    CHECK(nearest.object == fixture.cube_node, "nearest hit is the closest object");
    CHECK_NEAR(nearest.distance, 4.0f, 1e-5, "nearest hit distance");

    const std::vector<myx::RaycastHit> hits = myx::scene_raycast_all(fixture.scene, ray);
    CHECK(hits.size() == 2, "all-hits returns one hit per object along the ray");
    bool sorted = true;
    for (size_t i = 1; i < hits.size(); ++i)
        if (hits[i].distance < hits[i - 1].distance) sorted = false;
    CHECK(sorted, "all-hits results are sorted by distance");
    CHECK(hits.front().object == fixture.cube_node, "all-hits starts at the nearest object");
    CHECK_NEAR(hits.front().distance, 4.0f, 1e-5, "all-hits nearest distance");
    CHECK(hits.back().object == far_node, "all-hits includes the far object");
    CHECK_NEAR(hits.back().distance, 8.0f, 1e-5, "all-hits far distance");

    myx::Ray clipped = ray;
    clipped.max_distance = 7.0f;
    CHECK(myx::scene_raycast_all(fixture.scene, clipped).size() == 1,
          "all-hits respects max_distance");

    /* An empty scene yields no hits. */
    m3_scene* empty = m3_scene_create();
    CHECK(myx::scene_raycast(empty, ray, &nearest) == false, "empty scene has no hits");
    CHECK(myx::scene_raycast_all(empty, ray).empty(), "empty scene all-hits is empty");
    m3_scene_destroy(empty);

    m3_scene_destroy(fixture.scene);
    fixture.scene = nullptr;
    m3_mesh_destroy(fixture.cube);
    fixture.cube = nullptr;
    m3_mesh_destroy(far_cube);
}

void test_static_geometry_without_bodies() {
    /* Documents the requirement explicitly: a node with a mesh but no
     * rigidbody (nothing in this file creates one) is raycastable. */
    SceneFixture fixture;
    CHECK(m3_node_mesh(fixture.cube_node) == fixture.cube, "node has a mesh, no rigidbody");
    myx::Ray ray;
    ray.origin = v3(0, 0.5f, 5);
    ray.direction = v3(0, 0, -1);
    myx::RaycastHit hit;
    CHECK(myx::scene_raycast(fixture.scene, ray, &hit), "mesh-only object is raycastable");
    CHECK(hit.object == fixture.cube_node, "mesh-only hit reports its node");

    /* Mini3's built-in sphere primitive is raycastable too. */
    m3_mesh* sphere = m3_mesh_sphere(0.75f, 12, 16);
    m3_node* sphere_node = m3_scene_add_node(fixture.scene, "sphere");
    m3_node_set_position(sphere_node, v3(4, 0, 0));
    m3_node_set_drawable(sphere_node, sphere, nullptr);
    myx::Ray sphere_ray;
    sphere_ray.origin = v3(4, 0, 4);
    sphere_ray.direction = v3(0, 0, -1);
    CHECK(myx::scene_raycast(fixture.scene, sphere_ray, &hit), "sphere mesh is raycastable");
    CHECK(hit.object == sphere_node, "sphere hit reports its node");
    CHECK(std::fabs(hit.distance - 3.25f) < 0.02f, "sphere mesh hit distance");
    m3_mesh_destroy(sphere);
}

} /* namespace */

int main() {
    test_ray_aabb();
    test_ray_sphere();
    test_triangle_soup();
    test_scene_hits_and_misses();
    test_rotated_and_hierarchical_nodes();
    test_non_uniform_scaling_normals();
    test_all_hits();
    test_static_geometry_without_bodies();

    if (g_failures == 0) {
        std::printf("\nraycast: all checks passed\n");
        return 0;
    }
    std::printf("\nraycast: %d check(s) failed\n", g_failures);
    return 1;
}
