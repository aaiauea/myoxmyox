/* SPDX-License-Identifier: GPL-3.0-only */
/* myx_physics_scene.cpp - rigidbody (world space) <-> Mini3 node (local TRS)
 * transform conversion and synchronization.
 *
 * The conversion is done ancestor by ancestor instead of with a composed matrix
 * inverse: each ancestor is T * R * S, so a world point is mapped into the
 * parent's local space with S^-1 R^-1 (v - T). That form stays well defined
 * when an ancestor collapses an axis (scale 0), where a matrix inverse does not
 * exist: the collapsed local component is simply unobservable in world space,
 * so the point is reachable only if that component is zero. Reachability is
 * then confirmed by mapping the solution forward again.
 */
#include "myx_physics_scene.h"
#include "myx_quat_math.h"

#include <cmath>

namespace myx {

namespace {

/* Scale components at or below this magnitude are treated as collapsed. */
constexpr float kScaleEpsilon = 1e-6f;
/* Relative tolerance for "the hierarchy reproduced the requested world point". */
constexpr float kPositionTolerance = 1e-4f;

float position_tolerance(m3_vec3 world_point) {
    return kPositionTolerance * fmaxf(1.0f, m3_vec3_len(world_point));
}

/* World matrix of the node's parent (identity for root nodes / null nodes). */
m3_mat4 parent_world_matrix(const m3_node* node) {
    const m3_node* parent = node ? m3_node_parent(node) : nullptr;
    return parent ? m3_node_world(parent) : m3_mat4_identity();
}

/* Node rotation in world space, composed through the parent chain the same way
 * m3_node_world() composes the matrices: world_rotation = parent * local. */
m3_quat node_world_rotation(const m3_node* node) {
    if (!node) return M3_QUAT_IDENTITY;
    m3_vec3 position;
    m3_quat local;
    m3_vec3 scale;
    m3_node_get_transform(node, &position, &local, &scale);
    local = m3_quat_normalize(local);
    const m3_node* parent = m3_node_parent(node);
    if (!parent) return local;
    return m3_quat_normalize(quat_mul(node_world_rotation(parent), local));
}

/* True when the matrix's upper 3x3 is a rotation times a single uniform scale:
 * orthogonal columns of equal length and a positive determinant. */
bool basis_is_conformal(m3_mat4 m) {
    const m3_vec3 c0 = M3_VEC3(m.m[0], m.m[1], m.m[2]);
    const m3_vec3 c1 = M3_VEC3(m.m[4], m.m[5], m.m[6]);
    const m3_vec3 c2 = M3_VEC3(m.m[8], m.m[9], m.m[10]);

    const float l0 = m3_vec3_len(c0);
    const float l1 = m3_vec3_len(c1);
    const float l2 = m3_vec3_len(c2);
    if (l0 < kScaleEpsilon || l1 < kScaleEpsilon || l2 < kScaleEpsilon) return false;

    const float longest = fmaxf(l0, fmaxf(l1, l2));
    const float shortest = fminf(l0, fminf(l1, l2));
    const float kUniformTolerance = 1e-4f;
    if (longest > shortest * (1.0f + kUniformTolerance)) return false;

    const float kOrthoTolerance = 1e-4f;
    if (fabsf(m3_vec3_dot(c0, c1)) > kOrthoTolerance * l0 * l1) return false;
    if (fabsf(m3_vec3_dot(c1, c2)) > kOrthoTolerance * l1 * l2) return false;
    if (fabsf(m3_vec3_dot(c0, c2)) > kOrthoTolerance * l0 * l2) return false;

    /* Mirrored (negative determinant) parents cannot be matched by a rotation. */
    if (m3_vec3_dot(c0, m3_vec3_cross(c1, c2)) <= 0.0f) return false;

    return true;
}

/* Maps a local point up to world space: world = A1 (A2 (... (Am (local)))),
 * i.e. the immediate parent's T*R*S first, then outwards to the root. */
m3_vec3 local_to_world_point(const m3_node* node, m3_vec3 local) {
    m3_vec3 v = local;
    for (const m3_node* ancestor = node ? m3_node_parent(node) : nullptr;
         ancestor; ancestor = m3_node_parent(ancestor)) {
        m3_vec3 position;
        m3_quat rotation;
        m3_vec3 scale;
        m3_node_get_transform(ancestor, &position, &rotation, &scale);
        v = M3_VEC3(v.x * scale.x, v.y * scale.y, v.z * scale.z);
        v = m3_quat_rotate_vec3(m3_quat_normalize(rotation), v);
        v = m3_vec3_add(v, position);
    }
    return v;
}

/* Inverts one ancestor transform: local = S^-1 R^-1 (v - T). Collapsed axes
 * cannot be recovered and are pinned to 0 (the incoming component along such an
 * axis is unobservable in world space; reachability is verified by the caller). */
m3_vec3 invert_ancestor(const m3_node* ancestor, m3_vec3 v) {
    m3_vec3 position;
    m3_quat rotation;
    m3_vec3 scale;
    m3_node_get_transform(ancestor, &position, &rotation, &scale);

    const m3_vec3 u = m3_quat_rotate_vec3(m3_quat_conj(m3_quat_normalize(rotation)),
                                          m3_vec3_sub(v, position));
    const float in[3] = {u.x, u.y, u.z};
    const float s[3] = {scale.x, scale.y, scale.z};
    float out[3];
    for (int k = 0; k < 3; ++k) {
        out[k] = fabsf(s[k]) > kScaleEpsilon ? in[k] / s[k] : 0.0f;
    }
    return M3_VEC3(out[0], out[1], out[2]);
}

/* `v` is expressed in the space of `ancestor`'s parent; returns it in
 * `ancestor`'s local space. Recursion depth equals the scene depth, exactly like
 * m3_node_world(). */
m3_vec3 apply_inverse_chain(const m3_node* ancestor, m3_vec3 v) {
    if (!ancestor) return v;
    return invert_ancestor(ancestor, apply_inverse_chain(m3_node_parent(ancestor), v));
}

/* Maps a world point down into the node's local space, outermost ancestor first. */
m3_vec3 world_to_local_point(const m3_node* node, m3_vec3 world_point) {
    return apply_inverse_chain(node ? m3_node_parent(node) : nullptr, world_point);
}

bool chain_is_singular(const m3_node* node) {
    for (const m3_node* ancestor = node ? m3_node_parent(node) : nullptr;
         ancestor; ancestor = m3_node_parent(ancestor)) {
        m3_vec3 position;
        m3_quat rotation;
        m3_vec3 scale;
        m3_node_get_transform(ancestor, &position, &rotation, &scale);
        if (fabsf(scale.x) <= kScaleEpsilon || fabsf(scale.y) <= kScaleEpsilon ||
            fabsf(scale.z) <= kScaleEpsilon) {
            return true;
        }
    }
    return false;
}

} /* namespace */

void bind_body_to_node(RigidBody& body, m3_node* node) {
    body.set_user_object(static_cast<void*>(node));
}

m3_node* body_node(const RigidBody& body) {
    return static_cast<m3_node*>(body.user_object());
}

void node_world_pose(const m3_node* node, m3_vec3* position, m3_quat* rotation) {
    if (position) {
        *position = node ? m3_mat4_translation_of(m3_node_world(node))
                         : M3_VEC3(0.0f, 0.0f, 0.0f);
    }
    if (rotation) {
        *rotation = node_world_rotation(node);
    }
}

bool node_supports_exact_physics_sync(const m3_node* node) {
    return basis_is_conformal(parent_world_matrix(node));
}

bool node_has_singular_parent(const m3_node* node) {
    return chain_is_singular(node);
}

NodeLocalPose body_world_pose_to_node_local(const RigidBody& body, const m3_node* node) {
    NodeLocalPose pose;
    if (!node) {
        pose.position = body.position();
        pose.rotation = body.rotation();
        return pose;
    }

    /* Keep the authored local scale and reproduce it exactly (never derived from
     * the parent, never overwritten). */
    m3_quat local_rotation_unused;
    m3_node_get_transform(node, &pose.position, &local_rotation_unused, &pose.scale);

    /* ---- position: invert the parent chain, then verify by mapping back ---- */
    const m3_vec3 local_candidate = world_to_local_point(node, body.position());
    const m3_vec3 achieved = local_to_world_point(node, local_candidate);
    pose.position_error = m3_vec3_len(m3_vec3_sub(achieved, body.position()));
    pose.position_exact = pose.position_error <= position_tolerance(body.position());
    pose.position = local_candidate;

    /* ---- rotation: chain-composed ancestor rotation (exact only if conformal) ---- */
    pose.rotation_exact = basis_is_conformal(parent_world_matrix(node));
    const m3_quat parent_rotation = node_world_rotation(m3_node_parent(node));
    pose.rotation = m3_quat_normalize(
        quat_mul(m3_quat_conj(parent_rotation), body.rotation()));
    return pose;
}

NodeLocalPose sync_body_to_node(const RigidBody& body, m3_node* node) {
    const NodeLocalPose pose = body_world_pose_to_node_local(body, node);
    /* A world position this hierarchy cannot produce is a synchronization
     * failure, not an approximation: leave the node untouched instead of
     * placing it where it does not match the body. */
    if (!node || !pose.position_exact) return pose;
    m3_node_set_transform(node, pose.position, pose.rotation, pose.scale);
    return pose;
}

SceneSyncStats sync_scene_transforms_checked(PhysicsWorld& world) {
    SceneSyncStats stats;
    for (const auto& body : world.bodies()) {
        m3_node* node = body_node(*body);
        if (!node) continue;
        const bool singular = chain_is_singular(node);
        if (singular) ++stats.singular_parent;

        const NodeLocalPose pose = body_world_pose_to_node_local(*body, node);
        if (!pose.position_exact) {
            ++stats.unrepresentable_position;
            continue;
        }
        m3_node_set_transform(node, pose.position, pose.rotation, pose.scale);
        ++stats.synced;
        if (!pose.rotation_exact) ++stats.approximate_rotation;
    }
    return stats;
}

std::size_t sync_scene_transforms(PhysicsWorld& world) {
    return sync_scene_transforms_checked(world).synced;
}

} /* namespace myx */
