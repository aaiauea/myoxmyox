/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_raycast.cpp - Raycasting against Mini3 scene geometry.
 *
 * The ray is transformed into each mesh's local space with the inverse world
 * matrix. The local direction is deliberately left un-normalized: the ray
 * parameter t is then identical in local and world space, so a single
 * max_distance works for arbitrarily (non-uniformly) scaled nodes. Normals are
 * brought back to world space through Mini3's normal matrix.
 */
#include "myx_raycast.h"

#include <algorithm>
#include <cfloat>
#include <cmath>

namespace myx {
namespace {

inline m3_vec3 vadd(m3_vec3 a, m3_vec3 b) { return m3_vec3_add(a, b); }
inline m3_vec3 vsub(m3_vec3 a, m3_vec3 b) { return m3_vec3_sub(a, b); }
inline m3_vec3 vscale(m3_vec3 a, float s) { return m3_vec3_scale(a, s); }
inline float vdot(m3_vec3 a, m3_vec3 b) { return m3_vec3_dot(a, b); }
inline m3_vec3 vcross(m3_vec3 a, m3_vec3 b) { return m3_vec3_cross(a, b); }

float max_distance_or_unlimited(float max_distance) {
    return max_distance > 0.0f ? max_distance : FLT_MAX;
}

/* Non-indexed soups address triangle i through vertices 3i, 3i+1, 3i+2. */
size_t soup_triangle_count(const TriangleSoup& soup) {
    if (!soup.positions) return 0;
    if (soup.indices) return soup.index_count / 3;
    return soup.vertex_count / 3;
}

bool soup_triangle(const TriangleSoup& soup, size_t tri, uint32_t idx[3]) {
    if (soup.indices) {
        idx[0] = soup.indices[tri * 3 + 0];
        idx[1] = soup.indices[tri * 3 + 1];
        idx[2] = soup.indices[tri * 3 + 2];
        return idx[0] < soup.vertex_count && idx[1] < soup.vertex_count &&
               idx[2] < soup.vertex_count;
    }
    idx[0] = (uint32_t)(tri * 3 + 0);
    idx[1] = (uint32_t)(tri * 3 + 1);
    idx[2] = (uint32_t)(tri * 3 + 2);
    return (size_t)idx[2] < soup.vertex_count;
}

/* Nearest triangle along the ray; both faces are tested (no backface culling). */
bool intersect_soup(const TriangleSoup& soup, m3_vec3 origin, m3_vec3 direction,
                    float max_distance, TriangleHit* best) {
    const size_t tri_count = soup_triangle_count(soup);
    if (tri_count == 0) return false;
    const float limit = max_distance_or_unlimited(max_distance);
    bool found = false;
    float best_t = limit;

    for (size_t tri = 0; tri < tri_count; ++tri) {
        uint32_t idx[3];
        if (!soup_triangle(soup, tri, idx)) continue;
        const m3_vec3 a = soup.positions[idx[0]];
        const m3_vec3 b = soup.positions[idx[1]];
        const m3_vec3 c = soup.positions[idx[2]];

        const m3_vec3 edge1 = vsub(b, a);
        const m3_vec3 edge2 = vsub(c, a);
        const m3_vec3 pvec = vcross(direction, edge2);
        const float det = vdot(edge1, pvec);
        if (fabsf(det) < 1e-12f) continue; /* ray parallel to the triangle */

        const float inv_det = 1.0f / det;
        const m3_vec3 tvec = vsub(origin, a);
        const float u = vdot(tvec, pvec) * inv_det;
        if (u < -1e-5f || u > 1.0f + 1e-5f) continue;
        const m3_vec3 qvec = vcross(tvec, edge1);
        const float v = vdot(direction, qvec) * inv_det;
        if (v < -1e-5f || u + v > 1.0f + 1e-5f) continue;

        const float t = vdot(edge2, qvec) * inv_det;
        if (t < 0.0f || t > best_t) continue;

        m3_vec3 normal;
        if (!m3_vec3_normalize(vcross(edge1, edge2), &normal)) continue; /* degenerate */

        best_t = t;
        best->distance = t;
        best->normal = normal;
        best->triangle_index = (int)tri;
        found = true;
    }
    return found;
}

void mesh_triangle_soup(const m3_mesh* mesh, TriangleSoup* soup) {
    soup->positions = m3_mesh_positions(mesh);
    soup->vertex_count = m3_mesh_vertex_count(mesh);
    soup->indices = m3_mesh_indices(mesh);
    soup->index_count = soup->indices ? m3_mesh_index_count(mesh) : 0;
}

void mesh_local_bounds(const m3_mesh* mesh, m3_vec3* min_out, m3_vec3* max_out) {
    const m3_vec3* positions = m3_mesh_positions(mesh);
    const size_t count = m3_mesh_vertex_count(mesh);
    if (!positions || count == 0) {
        *min_out = M3_VEC3(0.0f, 0.0f, 0.0f);
        *max_out = M3_VEC3(0.0f, 0.0f, 0.0f);
        return;
    }
    m3_vec3 mn = positions[0];
    m3_vec3 mx = positions[0];
    for (size_t i = 1; i < count; ++i) {
        const m3_vec3 p = positions[i];
        if (p.x < mn.x) mn.x = p.x;
        if (p.y < mn.y) mn.y = p.y;
        if (p.z < mn.z) mn.z = p.z;
        if (p.x > mx.x) mx.x = p.x;
        if (p.y > mx.y) mx.y = p.y;
        if (p.z > mx.z) mx.z = p.z;
    }
    *min_out = mn;
    *max_out = mx;
}

struct SceneQuery {
    m3_vec3 origin = M3_VEC3(0.0f, 0.0f, 0.0f); /* normalized direction */
    m3_vec3 direction = M3_VEC3(0.0f, 0.0f, -1.0f);
    float max_distance = FLT_MAX;
    RaycastHit* nearest = nullptr;
    std::vector<RaycastHit>* all = nullptr;
};

/* Tests one node's mesh; records the hit as needed. */
void test_node(m3_node* node, SceneQuery& query) {
    const m3_mesh* mesh = m3_node_mesh(node);
    if (!mesh) return;

    m3_mat4 inverse;
    if (!m3_mat4_inverse(m3_node_world(node), &inverse)) return;

    const m3_vec3 local_origin = m3_mat4_transform_point(inverse, query.origin);
    const m3_vec3 local_direction = m3_mat4_transform_direction(inverse, query.direction);

    m3_vec3 local_min, local_max;
    mesh_local_bounds(mesh, &local_min, &local_max);
    float aabb_t = 0.0f;
    if (!ray_aabb(local_origin, local_direction, local_min, local_max,
                  query.max_distance, &aabb_t))
        return;

    TriangleSoup soup;
    mesh_triangle_soup(mesh, &soup);
    TriangleHit local_hit;
    if (!intersect_soup(soup, local_origin, local_direction, query.max_distance, &local_hit))
        return;

    RaycastHit hit;
    hit.object = node;
    hit.distance = local_hit.distance;
    hit.point = vadd(query.origin, vscale(query.direction, local_hit.distance));
    hit.triangle_index = local_hit.triangle_index;

    /* Normals: inverse-transpose of the world matrix (correct under
     * non-uniform scaling), then normalized and oriented against the ray. */
    const m3_mat4 normal_matrix = m3_mat4_normal_matrix(m3_node_world(node));
    m3_vec3 world_normal;
    if (!m3_vec3_normalize(m3_mat4_transform_direction(normal_matrix, local_hit.normal),
                           &world_normal))
        world_normal = vscale(query.direction, -1.0f);
    if (vdot(world_normal, query.direction) > 0.0f) world_normal = vscale(world_normal, -1.0f);
    hit.normal = world_normal;

    if (query.all) {
        /* One nearest hit per object; scene_raycast_all sorts by distance. */
        query.all->push_back(hit);
    }
    if (query.nearest) {
        if (hit.distance < query.nearest->distance) *query.nearest = hit;
    }
}

void walk_visitor(m3_node* node, void* user) {
    test_node(node, *static_cast<SceneQuery*>(user));
}

bool prepare_query(const Ray& ray, m3_vec3* origin, m3_vec3* direction, float* max_distance) {
    m3_vec3 dir;
    if (!m3_vec3_normalize(ray.direction, &dir)) return false;
    *origin = ray.origin;
    *direction = dir;
    *max_distance = max_distance_or_unlimited(ray.max_distance);
    return true;
}

} /* namespace */

/* ---------------- primitives ---------------- */

bool ray_aabb(m3_vec3 origin, m3_vec3 direction, m3_vec3 min, m3_vec3 max,
              float max_distance, float* t) {
    const float limit = max_distance_or_unlimited(max_distance);
    float tmin = 0.0f;
    float tmax = limit;
    const float o[3] = {origin.x, origin.y, origin.z};
    const float d[3] = {direction.x, direction.y, direction.z};
    const float lo[3] = {min.x, min.y, min.z};
    const float hi[3] = {max.x, max.y, max.z};

    for (int i = 0; i < 3; ++i) {
        if (fabsf(d[i]) < 1e-9f) {
            if (o[i] < lo[i] || o[i] > hi[i]) return false; /* parallel, outside */
            continue;
        }
        const float inv = 1.0f / d[i];
        float near_t = (lo[i] - o[i]) * inv;
        float far_t = (hi[i] - o[i]) * inv;
        if (near_t > far_t) {
            const float tmp = near_t;
            near_t = far_t;
            far_t = tmp;
        }
        if (near_t > tmin) tmin = near_t;
        if (far_t < tmax) tmax = far_t;
        if (tmin > tmax) return false;
    }
    if (t != nullptr) *t = tmin;
    return true;
}

bool ray_sphere(m3_vec3 origin, m3_vec3 direction, m3_vec3 center, float radius,
                float max_distance, float* t) {
    const float limit = max_distance_or_unlimited(max_distance);
    const m3_vec3 oc = vsub(origin, center);
    const float b = vdot(oc, direction);
    const float c = vdot(oc, oc) - radius * radius;
    const float disc = b * b - c;
    if (disc < 0.0f) return false;
    const float sqrt_disc = sqrtf(disc);
    float hit = -b - sqrt_disc;
    if (hit < 0.0f) hit = -b + sqrt_disc; /* origin inside: exit point */
    if (hit < 0.0f || hit > limit) return false;
    if (t != nullptr) *t = hit;
    return true;
}

bool ray_triangle_soup(const TriangleSoup& soup, m3_vec3 origin, m3_vec3 direction,
                       float max_distance, TriangleHit* out) {
    if (!out) return false;
    TriangleHit hit;
    if (!intersect_soup(soup, origin, direction, max_distance, &hit)) return false;
    *out = hit;
    return true;
}

/* ---------------- scene queries ---------------- */

bool scene_raycast(m3_scene* scene, const Ray& ray, RaycastHit* hit) {
    if (hit) *hit = RaycastHit{};
    if (!scene) return false;

    m3_vec3 origin, direction;
    float max_distance;
    if (!prepare_query(ray, &origin, &direction, &max_distance)) return false;

    RaycastHit nearest;
    nearest.distance = max_distance;
    SceneQuery query;
    query.origin = origin;
    query.direction = direction;
    query.max_distance = max_distance;
    query.nearest = &nearest;

    m3_scene_walk(scene, walk_visitor, &query);

    if (!nearest.object) return false;
    if (hit) *hit = nearest;
    return true;
}

std::vector<RaycastHit> scene_raycast_all(m3_scene* scene, const Ray& ray) {
    std::vector<RaycastHit> hits;
    if (!scene) return hits;

    m3_vec3 origin, direction;
    float max_distance;
    if (!prepare_query(ray, &origin, &direction, &max_distance)) return hits;

    SceneQuery query;
    query.origin = origin;
    query.direction = direction;
    query.max_distance = max_distance;
    query.all = &hits;

    m3_scene_walk(scene, walk_visitor, &query);

    std::sort(hits.begin(), hits.end(),
              [](const RaycastHit& a, const RaycastHit& b) { return a.distance < b.distance; });
    return hits;
}

} /* namespace myx */
