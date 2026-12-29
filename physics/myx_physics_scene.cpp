/* SPDX-License-Identifier: GPL-3.0-only */
/* myx_physics_scene.cpp - rigidbody <-> Mini3 node transform synchronization. */
#include "myx_physics_scene.h"

namespace myx {

void bind_body_to_node(RigidBody& body, m3_node* node) {
    body.set_user_object(static_cast<void*>(node));
}

m3_node* body_node(const RigidBody& body) {
    return static_cast<m3_node*>(body.user_object());
}

void sync_body_to_node(const RigidBody& body, m3_node* node) {
    if (!node) return;
    /* Keep the authored scale; physics only owns position and rotation. */
    m3_vec3 position;
    m3_quat rotation;
    m3_vec3 scale;
    m3_node_get_transform(node, &position, &rotation, &scale);
    m3_node_set_transform(node, body.position(), body.rotation(), scale);
}

std::size_t sync_scene_transforms(PhysicsWorld& world) {
    std::size_t updated = 0;
    for (const auto& body : world.bodies()) {
        m3_node* node = body_node(*body);
        if (!node) continue;
        sync_body_to_node(*body, node);
        ++updated;
    }
    return updated;
}

} /* namespace myx */
