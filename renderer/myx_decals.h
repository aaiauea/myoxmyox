/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_decals.h - surface-projected decals.
 *
 * A decal is not a floating quad: its geometry is produced by intersecting
 * the decal rectangle (in its own plane) with the actual scene triangles.
 * Every scene triangle is clipped against the decal rectangle in plane
 * coordinates (Sutherland-Hodgman, interpolating 3D positions along edges),
 * and the surviving polygon - which lies exactly on the underlying surface -
 * becomes decal geometry offset along the surface normal by `depth_bias`.
 * UVs are derived from the plane coordinates, so they interpolate
 * continuously across triangle edges and shared borders line up. The
 * underlying meshes/materials are never modified.
 *
 * Multiple overlapping decals each render their own projected mesh with
 * alpha blending and depth testing (but no depth writes), composited in
 * creation order. Depth bias (a small world-space lift along the surface
 * normal) prevents z-fighting on both the software and GLES paths without
 * needing platform polygon-offset extensions.
 *
 * Lifetimes: lifetime <= 0 means persistent. Otherwise the decal ages in
 * DecalSystem::update and is removed (mesh + material destroyed, backend
 * geometry invalidated through the mesh callback) when its lifetime ends;
 * when fade_duration > 0 the opacity ramps linearly to 0 over the final
 * fade_duration seconds.
 *
 * Anchoring: with anchor_node set (borrowed), the decal center/normal are
 * captured in anchor-local space at creation and re-projected whenever the
 * anchor's world pose changes, so the decal follows a moving surface. The
 * scene passed to create() must stay alive and contain the anchor; the
 * system keeps a borrowed scene pointer (set_scene) for re-projection.
 * Without an anchor the projection is a snapshot of the surface at creation.
 *
 * Angle cutoff: max_angle_degrees == 0 accepts every intersecting triangle.
 * When > 0, only triangles whose (oriented) geometric normal is within that
 * angle of the decal normal are projected, which avoids smearing a decal
 * around sharp silhouette edges.
 */
#ifndef MYX_DECALS_H
#define MYX_DECALS_H

#ifdef __cplusplus
extern "C" {
#endif
#include "mini3/m3_geometry.h"
#include "mini3/m3_material.h"
#include "mini3/m3_math.h"
#include "mini3/m3_scene.h"
#include "mini3/m3_texture.h"
#ifdef __cplusplus
}
#endif

#include <cstdint>
#include <functional>
#include <vector>

namespace myx {

struct DecalDesc {
    m3_vec3 position = M3_VEC3(0.0f, 0.0f, 0.0f); /* world space, always (anchored or not) */
    m3_vec3 normal = M3_VEC3(0.0f, 1.0f, 0.0f);
    float rotation = 0.0f;          /* radians around the normal */
    float width = 1.0f;
    float height = 1.0f;
    const m3_texture* texture = nullptr; /* borrowed */
    float tint_r = 1.0f, tint_g = 1.0f, tint_b = 1.0f, tint_a = 1.0f;
    float opacity = 1.0f;
    float lifetime = 0.0f;          /* seconds; <= 0 = persistent */
    float fade_duration = 0.0f;     /* seconds of fade-out at end of life */
    float depth_bias = 0.01f;       /* world units along the surface normal */
    float max_angle_degrees = 0.0f; /* 0 = accept all facing triangles */
    m3_node* anchor_node = nullptr; /* borrowed; NULL = snapshot projection.
                                       When set, the world pose above is captured
                                       anchor-locally at creation and followed. */
};

class DecalSystem;

class Decal {
public:
    ~Decal();
    Decal(const Decal&) = delete;
    Decal& operator=(const Decal&) = delete;

    const DecalDesc& desc() const { return desc_; }
    float age() const { return age_; }
    bool expired() const { return desc_.lifetime > 0.0f && age_ >= desc_.lifetime; }
    /* Current effective opacity (desc opacity * tint alpha is in the vertex
     * alphas; this is the material opacity including lifetime fade). */
    float opacity() const { return opacity_; }
    /* Set base opacity (lifetime fade still applies on top). */
    bool set_opacity(float o);
    const m3_mesh* mesh() const { return mesh_; }
    const m3_material* material() const { return material_; }
    uint64_t mesh_version() const { return mesh_version_; }
    uint32_t triangle_count() const {
        return mesh_ ? (uint32_t)m3_mesh_triangle_count(mesh_) : 0;
    }
    m3_vec3 center() const { return center_; }
    m3_vec3 normal() const { return normal_; }

    using MeshCallback = std::function<void(const m3_mesh*)>;
    void set_mesh_callback(MeshCallback cb) { mesh_callback_ = std::move(cb); }

private:
    friend class DecalSystem;
    Decal() = default;
    /* (Re)build projected geometry against `scene`. Returns false when the
     * projection is empty. Fires the mesh callback before replacing mesh_. */
    bool project(m3_scene* scene, m3_vec3 center, m3_vec3 normal);
    void destroy_mesh();
    void apply_opacity();

    DecalDesc desc_;
    m3_mesh* mesh_ = nullptr;
    m3_material* material_ = nullptr;
    float age_ = 0.0f;
    float opacity_ = 1.0f;
    uint64_t mesh_version_ = 0;
    m3_vec3 center_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_vec3 normal_ = M3_VEC3(0.0f, 1.0f, 0.0f);
    /* Anchor-local capture (valid only when anchor_captured_). Policy for
     * non-invertible anchors: the decal stays a world-space snapshot at
     * its last good pose — at creation if the anchor started singular, or
     * at the last followed pose if it becomes singular later — until the
     * anchor matrix is invertible again, then the local pose is captured
     * from the snapshot pose and following resumes deterministically.
     * Never teleports/collapses through a singular or non-finite matrix. */
    bool anchor_captured_ = false;
    m3_vec3 local_center_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_vec3 local_normal_ = M3_VEC3(0.0f, 1.0f, 0.0f);
    m3_mat4 last_anchor_world_ = m3_mat4_identity();
    MeshCallback mesh_callback_;
};

/* Owns decals. The scene pointer is borrowed (for anchor re-projection) and
 * must outlive the system or be reset with set_scene(nullptr). */
class DecalSystem {
public:
    DecalSystem();
    ~DecalSystem();

    DecalSystem(const DecalSystem&) = delete;
    DecalSystem& operator=(const DecalSystem&) = delete;

    void set_scene(m3_scene* scene) { scene_ = scene; }
    m3_scene* scene() const { return scene_; }

    /* Project a decal onto `scene` (also remembered for re-projection).
     * Returns nullptr for invalid desc, allocation failure, or when the
     * decal rectangle touches no scene triangle. */
    Decal* create(m3_scene* scene, const DecalDesc& desc);
    /* Raycast first (existing scene raycast), then project at the hit with
     * the hit normal. desc.position/normal are overridden. */
    Decal* create_on_ray(m3_scene* scene, m3_vec3 origin, m3_vec3 direction,
                         float max_distance, const DecalDesc& desc);
    bool destroy_decal(Decal* decal);
    void clear_all();

    std::vector<Decal*>& decals() { return decals_; }
    const std::vector<Decal*>& decals() const { return decals_; }
    size_t size() const { return decals_.size(); }

    /* Age/fade decals, drop expired ones (mesh callback fires), and
     * re-project anchored decals whose anchor moved. */
    void update(float dt);

    void set_mesh_callback(Decal::MeshCallback cb) {
        mesh_callback_ = std::move(cb);
        for (Decal* d : decals_) d->set_mesh_callback(mesh_callback_);
    }

private:
    std::vector<Decal*> decals_;
    m3_scene* scene_ = nullptr;
    Decal::MeshCallback mesh_callback_;
};

} /* namespace myx */

#endif /* MYX_DECALS_H */
