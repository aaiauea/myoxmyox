/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_physics_scene.h - Bridge between the physics core and Mini3 scene nodes.
 *
 * The physics core deliberately knows nothing about scenes or rendering
 * (myx_physics.h includes only Mini3 math). This adapter keeps that separation
 * while providing the transform synchronization a game needs: a rigidbody can
 * be associated with an m3_node, and after each simulation step the node's
 * position/rotation are updated from the body. Node scale is authored by the
 * game and left untouched.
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

/* Copies the body's position and rotation onto the node, preserving scale. */
void sync_body_to_node(const RigidBody& body, m3_node* node);

/* Copies every bound body transform onto its node. Returns the number of nodes
 * updated. */
std::size_t sync_scene_transforms(PhysicsWorld& world);

} /* namespace myx */

#endif /* MYX_PHYSICS_SCENE_H */
