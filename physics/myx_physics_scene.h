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
 * ---- what is exact, what is reported ----
 * POSITION and ROTATION success are tracked separately (NodeLocalPose): they
 * fail for different reasons and must not be conflated.
 *
 *   position_exact
 *     The parent chain is inverted ancestor by ancestor (S^-1 R^-1 (v - T)) and
 *     the result is re-mapped forward, then compared with the requested world
 *     point within a small relative tolerance (1e-4, floored at 1 unit), so the
 *     verdict does not depend on the inversion's rounding. Position is exact whenever
 *     the requested world point is reachable: always for invertible ancestors,
 *     and for singular ancestors (a zero scale axis) only when the requested
 *     point has no component along a collapsed direction. A position that cannot
 *     be produced by the hierarchy is reported (position_exact == false with the
 *     world-space distance in position_error) and the node is NOT updated, so a
 *     node is never silently placed somewhere that does not match its body.
 *
 *   rotation_exact
 *     True when every ancestor contributes rotation and UNIFORM scale (identity,
 *     translation, rotation and uniform scale in any combination, at any depth).
 *     A non-uniformly scaled or mirrored ancestor makes the world basis
 *     non-conformal; a T * R * S node transform cannot express the shear, so the
 *     local rotation is the body rotation conjugated by the product of the
 *     ancestors' own quaternions (their scale, i.e. the shear, is ignored). That
 *     value is well defined but does NOT reproduce the body's world orientation;
 *     it is not a best-fit / polar-decomposition rotation (none is computed) and
 *     its angular error is not bounded here. Reported through
 *     (NodeLocalPose::rotation_exact, SceneSyncStats::approximate_rotation,
 *     node_supports_exact_physics_sync()). Position stays exact in this case as
 *     long as no axis is collapsed.
 *
 * A singular (zero-scale) ancestor makes the rendered basis degenerate and the
 * world orientation meaningless; it is reported as rotation_exact == false as
 * well as potentially position_exact == false.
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
 * body's world position AND rotation map exactly onto the node's local
 * transform. False for non-uniformly scaled, mirrored or singular (zero-scale)
 * ancestors, where at least one of the two is approximate or impossible. */
bool node_supports_exact_physics_sync(const m3_node* node);

/* True when the node has an ancestor with a collapsed (zero-scale) axis, i.e.
 * world positions may be unreachable for this node. */
bool node_has_singular_parent(const m3_node* node);

/* ---- body <-> node conversion ---- */

/* Local transform for a node whose world transform should match the body, plus
 * the outcome of the conversion. `scale` is the node's existing local scale,
 * returned unchanged. */
struct NodeLocalPose {
    m3_vec3 position = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_quat rotation = M3_QUAT_IDENTITY;
    m3_vec3 scale = M3_VEC3(1.0f, 1.0f, 1.0f);
    /* False when the hierarchy cannot produce the body's world position.
     * `position` is then the reachable part (collapsed axes zeroed) and must not
     * be written as if it matched the body. */
    bool position_exact = true;
    /* False when the ancestors are non-conformal (shear/mirror) or singular, so
     * the composed local rotation does not reproduce the body's world rotation. */
    bool rotation_exact = true;
    /* World-space distance between the body position and the position this
     * hierarchy can produce (0 when position_exact). */
    float position_error = 0.0f;
};

NodeLocalPose body_world_pose_to_node_local(const RigidBody& body, const m3_node* node);

/* Writes the body's world transform onto the node as a local transform when the
 * hierarchy can represent it, preserving the node's local scale and leaving
 * every other node property alone. Returns the conversion outcome: when
 * `position_exact` is false the node is left untouched (the sync failed rather
 * than placing the node at a wrong world position). */
NodeLocalPose sync_body_to_node(const RigidBody& body, m3_node* node);

/* Result of synchronizing every bound body of a world. */
struct SceneSyncStats {
    /* Nodes whose transform was written (position representable). */
    std::size_t synced = 0;
    /* Of those, the ones whose rotation is only the composed ancestor rotation
     * because the ancestors are non-conformal. */
    std::size_t approximate_rotation = 0;
    /* Bound bodies whose world position the hierarchy cannot represent: the node
     * was NOT updated for those frames. */
    std::size_t unrepresentable_position = 0;
    /* Bound bodies whose ancestor chain has a collapsed (zero-scale) axis. */
    std::size_t singular_parent = 0;
    /* Convenience: true when every bound body synchronized exactly. */
    bool exact() const {
        return approximate_rotation == 0 && unrepresentable_position == 0;
    }
};
SceneSyncStats sync_scene_transforms_checked(PhysicsWorld& world);

/* Copies every representable body transform onto its node. Returns the number of
 * nodes actually updated, i.e. sync_scene_transforms_checked(world).synced
 * (bodies whose world position is unreachable are skipped and counted there). */
std::size_t sync_scene_transforms(PhysicsWorld& world);

} /* namespace myx */

#endif /* MYX_PHYSICS_SCENE_H */
