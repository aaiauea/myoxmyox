/* SPDX-License-Identifier: GPL-3.0-only */
/* myx_physics_scene.cpp - rigidbody (world space) <-> Mini3 node (local TRS)
 * transform conversion and synchronization.
 */
#include "myx_physics_scene.h"
#include "myx_quat_math.h"

#include <cmath>

namespace myx {

namespace {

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
 * orthogonal columns of equal length and a positive determinant. That is
 * exactly the set of parent transforms whose effect on a child's TRS transform
 * can be undone with a rotation and a translation. */
bool basis_is_conformal(m3_mat4 m) {
    const m3_vec3 c0 = M3_VEC3(m.m[0], m.m[1], m.m[2]);
    const m3_vec3 c1 = M3_VEC3(m.m[4], m.m[5], m.m[6]);
    const m3_vec3 c2 = M3_VEC3(m.m[8], m.m[9], m.m[10]);

    const float l0 = m3_vec3_len(c0);
    const float l1 = m3_vec3_len(c1);
    const float l2 = m3_vec3_len(c2);
    const float kMinLength = 1e-6f;   /* degenerate (zero) scale is unsupported */
    if (l0 < kMinLength || l1 < kMinLength || l2 < kMinLength) return false;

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

NodeLocalPose body_world_pose_to_node_local(const RigidBody& body, const m3_node* node) {
    NodeLocalPose pose;
    if (!node) {
        pose.position = body.position();
        pose.rotation = body.rotation();
        return pose;
    }

    /* Keep the authored local scale and reproduce it exactly (never derived
     * from the parent, never overwritten). */
    m3_vec3 local_position;
    m3_quat local_rotation;
    m3_node_get_transform(node, &local_position, &local_rotation, &pose.scale);

    const m3_mat4 parent = parent_world_matrix(node);
    pose.exact_rotation = basis_is_conformal(parent);

    /* Position: the node's world position is parent_world * (local, 1), so the
     * local translation is inverse(parent_world) * body_position. Exact for any
     * invertible parent (translation, rotation and scale are all accounted for,
     * including non-uniform scale). */
    m3_mat4 inverse_parent;
    if (m3_mat4_inverse(parent, &inverse_parent)) {
        pose.position = m3_mat4_transform_point(inverse_parent, body.position());
    } else {
        /* Singular parent (zero scale): no valid local position exists. Fall
         * back to the world position and flag the transform as approximate. */
        pose.position = body.position();
        pose.exact_rotation = false;
    }

    /* Rotation: world_rotation = parent_rotation * local_rotation. */
    const m3_node* parent_node = m3_node_parent(node);
    const m3_quat parent_rotation = node_world_rotation(parent_node);
    pose.rotation = m3_quat_normalize(
        quat_mul(m3_quat_conj(parent_rotation), body.rotation()));
    return pose;
}

void sync_body_to_node(const RigidBody& body, m3_node* node) {
    if (!node) return;
    const NodeLocalPose pose = body_world_pose_to_node_local(body, node);
    m3_node_set_transform(node, pose.position, pose.rotation, pose.scale);
}

SceneSyncStats sync_scene_transforms_checked(PhysicsWorld& world) {
    SceneSyncStats stats;
    for (const auto& body : world.bodies()) {
        m3_node* node = body_node(*body);
        if (!node) continue;
        const NodeLocalPose pose = body_world_pose_to_node_local(*body, node);
        m3_node_set_transform(node, pose.position, pose.rotation, pose.scale);
        ++stats.synced;
        if (!pose.exact_rotation) ++stats.approximate_rotation;
    }
    return stats;
}

std::size_t sync_scene_transforms(PhysicsWorld& world) {
    return sync_scene_transforms_checked(world).synced;
}

} /* namespace myx */
