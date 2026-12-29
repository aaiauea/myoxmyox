/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_physics_scene.h - Bridge between the physics core and Mini3 scene nodes.
 *
 * The physics core deliberately knows nothing about scenes or rendering
 * (myx_physics.h includes only Mini3 math). This adapter keeps that separation
 * while providing the transform synchronization a game needs: a rigidbody can
 * be associated with an m3_node, and after each simulation step the node's
 * transform is updated from the body. Node scale is authored by the game and
 * left untouched.
 *
 * ---- spaces ----
 * Physics bodies live in WORLD space. Mini3 nodes store a LOCAL transform
 * relative to their parent (m3_node_world() = parent_world * local, local =
 * T * R * S). For a node with a translated/rotated/scaled parent the two spaces
 * differ, so this adapter converts explicitly:
 *   - node -> body (creation): node_world_pose()
 *   - body -> node (sync):     body_world_pose_to_node_local()
 * Root nodes (no parent) behave exactly as before: their local transform is
 * their world transform.
 *
 * ---- supported parent configurations ----
 * The conversion is exact whenever every ancestor contributes only rotation and
 * UNIFORM scale (identity, translation, rotation, and uniform scale in any
 * combination, at any depth). A non-uniformly scaled or mirrored ancestor
 * introduces shear that a T * R * S node transform cannot represent: the
 * position remains exact, the rotation is the best conforming approximation and
 * is reported (SceneSyncStats::approximate_rotation,
 * node_supports_exact_physics_sync()).
 */
#ifndef MYX_PHYSICS_SCENE_H
#define MYX_PHYSICS_SCENE_H

#include "myx_physics.h"


#ifdef __cplusplus
extern "C" {
#endif
#include "mini3/m3_scene.h"
#ifdef __cplusplus
}
#endif

#include <cstddef>

namespace myx {

/* Associates a body with a scene node (null unbinds). The node is not owned by
 * the physics world and must outlive the binding. Does not change either
 * transform; call sync_body_to_node() to push the body onto the node. */
void bind_body_to_node(RigidBody& body, m3_node* node);
m3_node* body_node(const RigidBody& body);

/* ---- world-space queries ---- */

/* World-space pose of a node: position from m3_node_world(), rotation composed
 * through the parent chain. A null node yields the identity pose. Use this to
 * initialize a rigidbody from a (possibly parented) scene node. */
void node_world_pose(const m3_node* node, m3_vec3* position, m3_quat* rotation);

/* True when the node's ancestors use only rotation and uniform scale, so a
 * body's world rotation maps exactly onto the node's local rotation. False for
 * non-uniformly scaled (or mirrored) ancestors, where the local T*R*S form
 * cannot express the shear the parent adds. Position is exact either way. */
bool node_supports_exact_physics_sync(const m3_node* node);

/* ---- body <-> node conversion ---- */

/* Local transform a node needs so that its world transform matches the body's
 * world transform. `scale` is the node's existing local scale, returned
 * unchanged; `exact_rotation` is node_supports_exact_physics_sync() for the
 * node. */
struct NodeLocalPose {
    m3_vec3 position = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_quat rotation = M3_QUAT_IDENTITY;
    m3_vec3 scale = M3_VEC3(1.0f, 1.0f, 1.0f);
    bool exact_rotation = true;
};

NodeLocalPose body_world_pose_to_node_local(const RigidBody& body, const m3_node* node);

/* Copies the body's world position and rotation onto the node as a local
 * transform (converted through the parent chain), preserving the node's local
 * scale and leaving every other node property alone. */
void sync_body_to_node(const RigidBody& body, m3_node* node);

/* Copies every bound body transform onto its node and reports how many nodes
 * were updated and how many needed an approximate (non-uniform parent)
 * rotation. */
struct SceneSyncStats {
    std::size_t synced = 0;
    std::size_t approximate_rotation = 0;
};
SceneSyncStats sync_scene_transforms_checked(PhysicsWorld& world);

/* Copies every bound body transform onto its node. Returns the number of nodes
 * updated (same as sync_scene_transforms_checked(world).synced). */
std::size_t sync_scene_transforms(PhysicsWorld& world);

} /* namespace myx */

#endif /* MYX_PHYSICS_SCENE_H */
