/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_raycast.h - Raycasting against Mini3 scene geometry.
 *
 * Queries hit exactly what is drawn: every scene node that has a mesh is
 * tested, with or without a rigidbody attached, using the node's current world
 * transform (position + rotation + scale, including hierarchy). Unlit, static
 * and dynamic objects are all raycastable.
 *
 * Supported tests:
 *   - ray/AABB (broadphase + standalone primitive)
 *   - ray/sphere (standalone primitive)
 *   - ray/triangle (Möller–Trumbore, indexed and non-indexed triangle lists)
 *
 * Hit normals are transformed with Mini3's normal matrix (inverse transpose of
 * the world matrix), so they stay correct under non-uniform scaling, and are
 * flipped to face the incoming ray. The normal is the triangle's geometric
 * normal; Mini3's per-vertex (smoothed) normals are not interpolated.
 *
 * Distances are measured in units of the supplied direction vector: the public
 * API normalizes `Ray::direction`, so `RaycastHit::distance` is a world-space
 * distance. `Ray::max_distance <= 0` means unlimited. `triangle_index` is the
 * triangle index within the mesh, or -1 for non-mesh primitive hits.
 *
 * Raycasting lives in Myoxmyox rather than Mini3 on purpose: Mini3 is a
 * renderer core and explicitly excludes physics/query systems. The generic
 * math it needs (vectors, matrices, inverse-transpose normals) is reused from
 * Mini3 rather than reimplemented.
 */
#ifndef MYX_RAYCAST_H
#define MYX_RAYCAST_H

#ifdef __cplusplus
extern "C" {
#endif
#include "mini3/m3_geometry.h"
#include "mini3/m3_math.h"
#include "mini3/m3_scene.h"
#ifdef __cplusplus
}
#endif

#include <cstddef>
#include <vector>

namespace myx {

/* ---------------- query ---------------- */

struct Ray {
    m3_vec3 origin = M3_VEC3(0.0f, 0.0f, 0.0f);
    /* Normalized internally; a zero vector yields no hits. */
    m3_vec3 direction = M3_VEC3(0.0f, 0.0f, -1.0f);
    /* Maximum hit distance; <= 0 means unlimited. */
    float max_distance = 0.0f;
};

struct RaycastHit {
    /* Scene node whose mesh was hit (never null for scene hits). */
    m3_node* object = nullptr;
    /* World-space hit position. */
    m3_vec3 point = M3_VEC3(0.0f, 0.0f, 0.0f);
    /* World-space unit normal, flipped to face the ray. */
    m3_vec3 normal = M3_VEC3(0.0f, 1.0f, 0.0f);
    float distance = 0.0f;
    /* Triangle index inside the mesh, or -1 for primitive hits. */
    int triangle_index = -1;
};

/* ---------------- primitives ---------------- */

/* Ray/AABB slab test. `direction` must be unit length; `t` receives the entry
 * distance. Returns false when the box is behind the ray or farther than
 * max_distance (<= 0 means unlimited). */
bool ray_aabb(m3_vec3 origin, m3_vec3 direction, m3_vec3 min, m3_vec3 max,
              float max_distance, float* t);

/* Ray/sphere test. `direction` must be unit length. When the origin is inside
 * the sphere the exit distance is returned. */
bool ray_sphere(m3_vec3 origin, m3_vec3 direction, m3_vec3 center, float radius,
                float max_distance, float* t);

/* A triangle list in some local space. `indices` may be null when positions
 * form `vertex_count / 3` sequential triangles (non-indexed geometry). */
struct TriangleSoup {
    const m3_vec3* positions = nullptr;
    size_t vertex_count = 0;
    const uint32_t* indices = nullptr; /* optional */
    size_t index_count = 0;            /* 0 == non-indexed */
};

struct TriangleHit {
    float distance = 0.0f;  /* in units of the direction passed to the test */
    m3_vec3 normal = M3_VEC3(0.0f, 1.0f, 0.0f);
    int triangle_index = -1;
};

/* Nearest ray/triangle intersection within max_distance (<= 0 unlimited).
 * `direction` need not be unit length; `distance` is in |direction| units. */
bool ray_triangle_soup(const TriangleSoup& soup, m3_vec3 origin, m3_vec3 direction,
                       float max_distance, TriangleHit* out);

/* ---------------- scene queries ---------------- */

/* Nearest hit against the scene, or false (and *hit zeroed) when the ray misses.
 * `hit` may be null. */
bool scene_raycast(m3_scene* scene, const Ray& ray, RaycastHit* hit);

/* All object hits along the ray (the nearest triangle hit per scene node that
 * owns a mesh), sorted by ascending distance. scene_raycast() returns the first
 * entry of this list. */
std::vector<RaycastHit> scene_raycast_all(m3_scene* scene, const Ray& ray);

} /* namespace myx */

#endif /* MYX_RAYCAST_H */
