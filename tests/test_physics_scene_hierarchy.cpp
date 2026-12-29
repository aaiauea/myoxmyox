/* SPDX-License-Identifier: GPL-3.0-only */
/* test_physics_scene_hierarchy.cpp - rigidbody <-> Mini3 node transform
 * conversion for parented scene nodes.
 *
 * Physics bodies are world-space; Mini3 node transforms are local (T * R * S)
 * and compose as world = parent_world * local. These tests verify, in WORLD
 * space, that
 *   - bodies initialized from a node use that node's world transform,
 *   - synchronization writes a local transform whose world transform matches
 *     the body (translated, rotated, translated+rotated and uniformly scaled
 *     parents, at several depths),
 *   - the node's authored local scale is preserved,
 *   - root nodes keep the previous behaviour,
 *   - non-uniformly scaled parents are detected instead of silently producing a
 *     wrong rotation (position stays exact).
 */
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "myx_physics_scene.h"
#include "myx_runtime.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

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

constexpr float kEps = 1e-4f;
constexpr float kPi = 3.14159265358979323846f;

m3_quat yaw(float radians) {
    return m3_quat_from_euler(0.0f, radians, 0.0f);
}

m3_vec3 world_position(const m3_node* node) {
    return m3_mat4_translation_of(m3_node_world(node));
}

/* Normalized world-space basis column (axis 0 = x, 1 = y, 2 = z). */
m3_vec3 world_axis(const m3_node* node, int axis) {
    const m3_mat4 m = m3_node_world(node);
    m3_vec3 c = M3_VEC3(m.m[4 * axis + 0], m.m[4 * axis + 1], m.m[4 * axis + 2]);
    const float len = m3_vec3_len(c);
    return len > 1e-9f ? m3_vec3_scale(c, 1.0f / len) : c;
}

m3_vec3 unit_axis(int axis) {
    return M3_VEC3(axis == 0 ? 1.0f : 0.0f, axis == 1 ? 1.0f : 0.0f,
                   axis == 2 ? 1.0f : 0.0f);
}

/* Angle between two rotations, in radians (0 == same orientation). */
float quat_angle(m3_quat a, m3_quat b) {
    float d = std::fabs(a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w);
    if (d > 1.0f) d = 1.0f;
    return 2.0f * std::acos(d);
}

bool check_vec_near(m3_vec3 actual, m3_vec3 expected, float eps, const char* name) {
    const bool ok = std::fabs(actual.x - expected.x) <= eps &&
                    std::fabs(actual.y - expected.y) <= eps &&
                    std::fabs(actual.z - expected.z) <= eps;
    if (!ok) {
        std::printf("     got (%.5f, %.5f, %.5f) expected (%.5f, %.5f, %.5f)\n",
                    actual.x, actual.y, actual.z,
                    expected.x, expected.y, expected.z);
    }
    CHECK(ok, name);
    return ok;
}

/* Creates a node in `scene` and attaches it to `parent` (null = scene node). */
m3_node* add_node(m3_scene* scene, m3_node* parent, m3_vec3 position,
                  m3_quat rotation, m3_vec3 scale) {
    m3_node* node = m3_scene_add_node(scene, "node");
    if (parent) m3_node_add_child(parent, node);
    m3_node_set_transform(node, position, rotation, scale);
    return node;
}

/* The whole world transform of `node` must match the body's world pose. */
void check_node_matches_body(const m3_node* node, const myx::RigidBody& body,
                             const char* position_name, const char* rotation_name) {
    check_vec_near(world_position(node), body.position(), kEps, position_name);
    bool axes_ok = true;
    for (int i = 0; i < 3; ++i) {
        const m3_vec3 expected = m3_quat_rotate_vec3(body.rotation(), unit_axis(i));
        const m3_vec3 actual = world_axis(node, i);
        if (std::fabs(actual.x - expected.x) > 1e-3f ||
            std::fabs(actual.y - expected.y) > 1e-3f ||
            std::fabs(actual.z - expected.z) > 1e-3f) {
            axes_ok = false;
        }
    }
    CHECK(axes_ok, rotation_name);
}

myx::BodyDesc body_desc(m3_vec3 position, m3_quat rotation) {
    myx::BodyDesc desc;
    desc.shape = myx::Shape::box(0.5f, 0.5f, 0.5f);
    desc.mass = 1.0f;
    desc.position = position;
    desc.rotation = rotation;
    desc.linear_damping = 0.0f;
    desc.angular_damping = 0.0f;
    return desc;
}

/* Body created from the node's world pose, exactly like the runtime does. */
myx::RigidBody* create_body_on_node(myx::PhysicsWorld& world, m3_node* node) {
    m3_vec3 position;
    m3_quat rotation;
    myx::node_world_pose(node, &position, &rotation);
    myx::RigidBody* body = world.create_body(body_desc(position, rotation));
    if (body) myx::bind_body_to_node(*body, node);
    return body;
}

/* ---------------- root node ---------------- */

void test_root_node() {
    m3_scene* scene = m3_scene_create();
    m3_node* node = add_node(scene, nullptr, M3_VEC3(1.0f, 2.0f, 3.0f),
                             yaw(kPi * 0.5f), M3_VEC3(2.0f, 1.0f, 0.5f));
    myx::PhysicsWorld world;

    CHECK(myx::node_supports_exact_physics_sync(node), "root node supports exact sync");

    m3_vec3 pose;
    m3_quat rot;
    myx::node_world_pose(node, &pose, &rot);
    check_vec_near(pose, M3_VEC3(1.0f, 2.0f, 3.0f), kEps,
                   "root node world position equals its local position");
    CHECK(quat_angle(rot, yaw(kPi * 0.5f)) < 1e-4f,
          "root node world rotation equals its local rotation");

    myx::RigidBody* body = create_body_on_node(world, node);
    CHECK(pose.x == body->position().x && pose.y == body->position().y &&
              pose.z == body->position().z,
          "body initialized from the root node world pose");

    body->set_position(M3_VEC3(-2.0f, 0.5f, 4.0f));
    body->set_rotation(yaw(-kPi * 0.5f));
    myx::sync_scene_transforms(world);

    check_vec_near(world_position(node), M3_VEC3(-2.0f, 0.5f, 4.0f), kEps,
                   "root node world position follows the body");
    CHECK(quat_angle(m3_quat_from_euler(0.0f, 0.0f, 0.0f),
                     M3_QUAT_IDENTITY) >= 0.0f, "quaternion helper is sane");
    const m3_vec3 axis = world_axis(node, 0);
    const m3_vec3 expected = m3_quat_rotate_vec3(yaw(-kPi * 0.5f), unit_axis(0));
    check_vec_near(axis, expected, 1e-3f, "root node world rotation follows the body");

    m3_vec3 local_position, local_scale;
    m3_quat local_rotation;
    m3_node_get_transform(node, &local_position, &local_rotation, &local_scale);
    check_vec_near(local_scale, M3_VEC3(2.0f, 1.0f, 0.5f), 1e-6f,
                   "root node keeps its local scale");
    CHECK(std::fabs(local_position.x - (-2.0f)) < kEps,
          "root node local position equals its world position");

    m3_scene_destroy(scene);
}

/* ---------------- translated parent ---------------- */

void test_translated_parent() {
    m3_scene* scene = m3_scene_create();
    m3_node* parent = add_node(scene, nullptr, M3_VEC3(10.0f, 0.0f, -5.0f),
                               M3_QUAT_IDENTITY, M3_VEC3(1, 1, 1));
    m3_node* child = add_node(scene, parent, M3_VEC3(1.0f, 2.0f, 3.0f),
                              M3_QUAT_IDENTITY, M3_VEC3(1, 1, 1));
    myx::PhysicsWorld world;

    m3_vec3 pose;
    m3_quat rot;
    myx::node_world_pose(child, &pose, &rot);
    check_vec_near(pose, M3_VEC3(11.0f, 2.0f, -2.0f), kEps,
                   "child world position includes the parent translation");

    myx::RigidBody* body = create_body_on_node(world, child);
    check_vec_near(body->position(), M3_VEC3(11.0f, 2.0f, -2.0f), kEps,
                   "body initialized in world space under a translated parent");

    /* Move the body in world space; the node must follow in world space. */
    body->set_position(M3_VEC3(20.0f, 1.0f, 0.0f));
    myx::sync_scene_transforms(world);
    check_vec_near(world_position(child), M3_VEC3(20.0f, 1.0f, 0.0f), kEps,
                   "parented node world position follows the body");

    m3_vec3 local_position, local_scale;
    m3_quat local_rotation;
    m3_node_get_transform(child, &local_position, &local_rotation, &local_scale);
    check_vec_near(local_position, M3_VEC3(10.0f, 1.0f, 5.0f), kEps,
                   "local position is parent-relative, not the world position");

    m3_scene_destroy(scene);
}

/* ---------------- rotated parent ---------------- */

void test_rotated_parent() {
    m3_scene* scene = m3_scene_create();
    /* Parent yawed 90 degrees: local +x maps to world -z. */
    m3_node* parent = add_node(scene, nullptr, M3_VEC3(0, 0, 0), yaw(kPi * 0.5f),
                               M3_VEC3(1, 1, 1));
    m3_node* child = add_node(scene, parent, M3_VEC3(1.0f, 0.0f, 0.0f),
                              M3_QUAT_IDENTITY, M3_VEC3(1, 1, 1));
    myx::PhysicsWorld world;

    m3_vec3 pose;
    m3_quat rot;
    myx::node_world_pose(child, &pose, &rot);
    check_vec_near(pose, M3_VEC3(0.0f, 0.0f, -1.0f), kEps,
                   "child world position includes the parent rotation");
    CHECK(quat_angle(rot, yaw(kPi * 0.5f)) < 1e-4f,
          "child world rotation includes the parent rotation");

    myx::RigidBody* body = create_body_on_node(world, child);
    check_vec_near(body->position(), M3_VEC3(0.0f, 0.0f, -1.0f), kEps,
                   "body initialized in world space under a rotated parent");

    /* Give the body an arbitrary world pose and verify through the world
     * matrix, not the local node values. */
    body->set_position(M3_VEC3(-3.0f, 2.0f, 1.5f));
    body->set_rotation(yaw(-kPi * 0.5f));
    myx::sync_scene_transforms(world);

    check_node_matches_body(child, *body,
                            "rotated parent: world position matches the body",
                            "rotated parent: world rotation matches the body");

    /* The local rotation must be the parent-relative one (parent yaw +90,
     * body yaw -90 -> local yaw -180). */
    m3_vec3 local_position, local_scale;
    m3_quat local_rotation;
    m3_node_get_transform(child, &local_position, &local_rotation, &local_scale);
    CHECK(quat_angle(local_rotation, yaw(-kPi)) < 1e-3f,
          "rotated parent: local rotation is parent-relative");

    m3_scene_destroy(scene);
}

/* ---------------- translated + rotated parent ---------------- */

void test_translated_rotated_parent() {
    m3_scene* scene = m3_scene_create();
    m3_node* parent = add_node(scene, nullptr, M3_VEC3(4.0f, 1.0f, -2.0f),
                               yaw(kPi * 0.5f), M3_VEC3(1, 1, 1));
    m3_node* child = add_node(scene, parent, M3_VEC3(2.0f, 3.0f, 0.0f),
                              m3_quat_from_euler(kPi * 0.25f, 0.0f, 0.0f),
                              M3_VEC3(1.5f, 1.5f, 1.5f));
    myx::PhysicsWorld world;

    m3_vec3 pose;
    m3_quat rot;
    myx::node_world_pose(child, &pose, &rot);

    /* Expected world position computed independently: rotate the local
     * translation by the parent rotation, then add the parent translation. */
    const m3_vec3 rotated_local = m3_quat_rotate_vec3(yaw(kPi * 0.5f),
                                                      M3_VEC3(2.0f, 3.0f, 0.0f));
    const m3_vec3 expected = M3_VEC3(4.0f + rotated_local.x, 1.0f + rotated_local.y,
                                     -2.0f + rotated_local.z);
    check_vec_near(pose, expected, kEps,
                   "translated+rotated parent: world position composed correctly");

    myx::RigidBody* body = create_body_on_node(world, child);
    check_vec_near(body->position(), expected, kEps,
                   "body initialized with the composed world transform");
    /* Composed world rotation, compared through matrices so the check does not
     * depend on any quaternion product implementation. */
    {
        const m3_mat4 parent_rot = m3_mat4_rotation_quat(yaw(kPi * 0.5f));
        const m3_mat4 child_rot = m3_mat4_rotation_quat(m3_quat_from_euler(kPi * 0.25f, 0.0f, 0.0f));
        const m3_mat4 expected_rot = m3_mat4_multiply(parent_rot, child_rot);
        bool ok = true;
        for (int axis = 0; axis < 3; ++axis) {
            const m3_vec3 want = m3_mat4_transform_direction(expected_rot, unit_axis(axis));
            const m3_vec3 got = m3_quat_rotate_vec3(body->rotation(), unit_axis(axis));
            if (std::fabs(want.x - got.x) > 1e-4f || std::fabs(want.y - got.y) > 1e-4f ||
                std::fabs(want.z - got.z) > 1e-4f) {
                ok = false;
            }
        }
        CHECK(ok, "body initialized with the composed world rotation");
    }

    body->set_position(M3_VEC3(-6.0f, 0.25f, 7.5f));
    body->set_rotation(m3_quat_from_euler(0.3f, -1.1f, 0.7f));
    myx::sync_scene_transforms(world);
    check_node_matches_body(child, *body,
                            "translated+rotated parent: world position matches",
                            "translated+rotated parent: world rotation matches");

    m3_vec3 local_position, local_scale;
    m3_quat local_rotation;
    m3_node_get_transform(child, &local_position, &local_rotation, &local_scale);
    check_vec_near(local_scale, M3_VEC3(1.5f, 1.5f, 1.5f), 1e-6f,
                   "translated+rotated parent: local scale preserved");

    m3_scene_destroy(scene);
}

/* ---------------- uniform scale is supported exactly ---------------- */

void test_uniformly_scaled_rotated_parent() {
    m3_scene* scene = m3_scene_create();
    m3_node* parent = add_node(scene, nullptr, M3_VEC3(1.0f, 0.0f, 0.0f),
                               m3_quat_from_euler(0.0f, 0.9f, 0.4f),
                               M3_VEC3(3.0f, 3.0f, 3.0f));
    m3_node* child = add_node(scene, parent, M3_VEC3(0.5f, 1.0f, -0.5f),
                              M3_QUAT_IDENTITY, M3_VEC3(1, 1, 1));
    myx::PhysicsWorld world;

    CHECK(myx::node_supports_exact_physics_sync(child),
          "uniformly scaled parent supports exact rotation conversion");

    myx::RigidBody* body = create_body_on_node(world, child);
    body->set_position(M3_VEC3(2.0f, -1.0f, 4.0f));
    body->set_rotation(m3_quat_from_euler(-0.4f, 1.2f, 0.2f));
    const myx::SceneSyncStats stats = myx::sync_scene_transforms_checked(world);
    CHECK(stats.synced == 1 && stats.approximate_rotation == 0,
          "uniformly scaled parent: sync is exact");

    check_node_matches_body(child, *body,
                            "uniformly scaled parent: world position matches",
                            "uniformly scaled parent: world rotation matches");

    m3_scene_destroy(scene);
}

/* ---------------- deep hierarchy, pre-transformed ---------------- */

void test_deep_pretransformed_hierarchy() {
    m3_scene* scene = m3_scene_create();
    m3_node* a = add_node(scene, nullptr, M3_VEC3(1.0f, 2.0f, 3.0f),
                          yaw(kPi * 0.25f), M3_VEC3(1, 1, 1));
    m3_node* b = add_node(scene, a, M3_VEC3(0.0f, 1.0f, 0.0f),
                          m3_quat_from_euler(0.4f, 0.0f, 0.0f), M3_VEC3(1, 1, 1));
    m3_node* c = add_node(scene, b, M3_VEC3(2.0f, 0.0f, 0.0f),
                          yaw(kPi * 0.5f), M3_VEC3(1, 1, 1));
    myx::PhysicsWorld world;

    /* Round trip: initialize from the hierarchy, sync back immediately, and the
     * node's local transform must be untouched (the conversion is the inverse
     * of the initialization). */
    m3_vec3 local_before, scale_before;
    m3_quat local_rot_before;
    m3_node_get_transform(c, &local_before, &local_rot_before, &scale_before);
    const m3_vec3 world_before = world_position(c);

    myx::RigidBody* body = create_body_on_node(world, c);
    myx::sync_scene_transforms(world);

    m3_vec3 local_after, scale_after;
    m3_quat local_rot_after;
    m3_node_get_transform(c, &local_after, &local_rot_after, &scale_after);
    check_vec_near(local_after, local_before, 1e-3f,
                   "deep hierarchy: local position round-trips unchanged");
    CHECK(quat_angle(local_rot_after, m3_quat_normalize(local_rot_before)) < 1e-3f,
          "deep hierarchy: local rotation round-trips unchanged");
    check_vec_near(scale_after, scale_before, 1e-6f,
                   "deep hierarchy: local scale round-trips unchanged");
    check_vec_near(world_position(c), world_before, 1e-3f,
                   "deep hierarchy: world position unchanged by the round trip");
    check_vec_near(body->position(), world_before, 1e-3f,
                   "deep hierarchy: body started at the node's world position");

    /* Moving the body must move the node in world space, through two parents. */
    body->set_position(M3_VEC3(-4.0f, 6.0f, 0.5f));
    body->set_rotation(yaw(-0.6f));
    myx::sync_scene_transforms(world);
    check_node_matches_body(c, *body,
                            "deep hierarchy: world position matches the body",
                            "deep hierarchy: world rotation matches the body");

    m3_scene_destroy(scene);
}

/* ---------------- simulation keeps the world pose ---------------- */

void test_simulation_preserves_world_pose() {
    m3_scene* scene = m3_scene_create();
    m3_node* parent = add_node(scene, nullptr, M3_VEC3(-2.0f, 1.0f, 3.0f),
                               yaw(1.1f), M3_VEC3(1, 1, 1));
    m3_node* child = add_node(scene, parent, M3_VEC3(0.5f, 0.5f, 0.5f),
                              M3_QUAT_IDENTITY, M3_VEC3(2.0f, 2.0f, 2.0f));
    myx::PhysicsWorld world;
    world.set_gravity(M3_VEC3(0.0f, -9.81f, 0.0f));

    myx::RigidBody* body = create_body_on_node(world, child);
    body->set_angular_velocity(M3_VEC3(0.0f, 2.0f, 0.0f));

    bool position_ok = true;
    bool rotation_ok = true;
    bool scale_ok = true;
    for (int i = 0; i < 60; ++i) {
        world.step_fixed();
        myx::sync_scene_transforms(world);

        const m3_vec3 node_position = world_position(child);
        if (std::fabs(node_position.x - body->position().x) > 1e-3f ||
            std::fabs(node_position.y - body->position().y) > 1e-3f ||
            std::fabs(node_position.z - body->position().z) > 1e-3f) {
            position_ok = false;
        }
        for (int axis = 0; axis < 3; ++axis) {
            const m3_vec3 expected = m3_quat_rotate_vec3(body->rotation(), unit_axis(axis));
            const m3_vec3 actual = world_axis(child, axis);
            if (std::fabs(actual.x - expected.x) > 1e-3f ||
                std::fabs(actual.y - expected.y) > 1e-3f ||
                std::fabs(actual.z - expected.z) > 1e-3f) {
                rotation_ok = false;
            }
        }
        m3_vec3 local_position, scale;
        m3_quat local_rotation;
        m3_node_get_transform(child, &local_position, &local_rotation, &scale);
        if (std::fabs(scale.x - 2.0f) > 1e-6f || std::fabs(scale.y - 2.0f) > 1e-6f ||
            std::fabs(scale.z - 2.0f) > 1e-6f) {
            scale_ok = false;
        }
    }
    CHECK(position_ok, "60 physics steps: node world position tracks the body every step");
    CHECK(rotation_ok, "60 physics steps: node world rotation tracks the spinning body");
    CHECK(scale_ok, "60 physics steps: authored local scale is never modified");
    CHECK(body->position().y < 1.0f, "the body actually fell under gravity");

    m3_scene_destroy(scene);
}

/* ---------------- unsupported parent configurations ---------------- */

void test_non_uniform_parent_is_detected() {
    m3_scene* scene = m3_scene_create();
    /* Rotated parent with a non-uniform scale: shear the child cannot express. */
    m3_node* parent = add_node(scene, nullptr, M3_VEC3(1.0f, 0.0f, 0.0f),
                               yaw(kPi * 0.5f), M3_VEC3(2.0f, 1.0f, 1.0f));
    m3_node* child = add_node(scene, parent, M3_VEC3(0.0f, 0.0f, 0.0f),
                              M3_QUAT_IDENTITY, M3_VEC3(1, 1, 1));
    myx::PhysicsWorld world;

    CHECK(!myx::node_supports_exact_physics_sync(child),
          "non-uniformly scaled parent is reported as unsupported");

    myx::RigidBody* body = create_body_on_node(world, child);
    body->set_position(M3_VEC3(5.0f, 2.0f, -1.0f));
    body->set_rotation(yaw(0.5f));
    CHECK(!myx::node_has_singular_parent(child),
          "non-uniform parent is not reported as singular");

    const myx::SceneSyncStats stats = myx::sync_scene_transforms_checked(world);
    CHECK(stats.synced == 1 && stats.approximate_rotation == 1,
          "non-uniform parent is counted as an approximate rotation");
    CHECK(stats.unrepresentable_position == 0,
          "non-uniform parent keeps the position representable");

    /* Position is still exact even though the rotation cannot be. */
    check_vec_near(world_position(child), body->position(), 1e-3f,
                   "non-uniform parent: world position is still exact");

    m3_scene_destroy(scene);
}

void test_mirrored_parent_is_detected() {
    m3_scene* scene = m3_scene_create();
    m3_node* parent = add_node(scene, nullptr, M3_VEC3(0, 0, 0), M3_QUAT_IDENTITY,
                               M3_VEC3(-1.0f, 1.0f, 1.0f));
    m3_node* child = add_node(scene, parent, M3_VEC3(1.0f, 0.0f, 0.0f),
                              M3_QUAT_IDENTITY, M3_VEC3(1, 1, 1));
    CHECK(!myx::node_supports_exact_physics_sync(child),
          "mirrored (negative scale) parent is reported as unsupported");
    m3_scene_destroy(scene);

    m3_scene* uniform = m3_scene_create();
    m3_node* up = add_node(uniform, nullptr, M3_VEC3(0, 0, 0),
                           m3_quat_from_euler(0.2f, 0.4f, 0.6f),
                           M3_VEC3(2.5f, 2.5f, 2.5f));
    m3_node* uc = add_node(uniform, up, M3_VEC3(1.0f, 1.0f, 1.0f),
                           M3_QUAT_IDENTITY, M3_VEC3(1, 1, 1));
    CHECK(myx::node_supports_exact_physics_sync(uc),
          "uniformly scaled rotated parent is supported");
    m3_scene_destroy(uniform);
}

/* A zero-scale ancestor collapses a world direction. A body moved along that
 * direction has no local transform that reproduces its world position; the sync
 * must report that and leave the node alone instead of pretending. */
void test_singular_parent_unrepresentable_position() {
    m3_scene* scene = m3_scene_create();
    m3_node* parent = add_node(scene, nullptr, M3_VEC3(0, 0, 0), M3_QUAT_IDENTITY,
                               M3_VEC3(0.0f, 1.0f, 1.0f)); /* x collapsed */
    m3_node* child = add_node(scene, parent, M3_VEC3(0, 0, 0), M3_QUAT_IDENTITY,
                              M3_VEC3(1, 1, 1));
    myx::PhysicsWorld world;
    myx::RigidBody* body = create_body_on_node(world, child);
    CHECK(myx::node_has_singular_parent(child),
          "zero-scale ancestor is reported as singular");
    CHECK(!myx::node_supports_exact_physics_sync(child),
          "singular ancestor never claims exact sync");

    /* Move the body along the collapsed (world x) axis. */
    body->set_position(M3_VEC3(3.0f, 1.0f, 2.0f));
    const myx::NodeLocalPose pose = myx::body_world_pose_to_node_local(*body, child);
    CHECK(!pose.position_exact,
          "body moved along the collapsed axis: position reported unrepresentable");
    CHECK_NEAR(pose.position_error, 3.0f, 1e-3,
               "reported position error is the unreachable world distance");
    CHECK(!pose.rotation_exact, "singular ancestor: rotation is not exact either");
    CHECK(std::isfinite(pose.position.x) && std::isfinite(pose.position.y) &&
              std::isfinite(pose.position.z),
          "unrepresentable conversion still yields finite coordinates");
    CHECK(std::isfinite(pose.rotation.x) && std::isfinite(pose.rotation.y) &&
              std::isfinite(pose.rotation.z) && std::isfinite(pose.rotation.w),
          "unrepresentable conversion still yields a finite quaternion");

    /* Synchronization must not write a wrong world position onto the node. */
    const myx::SceneSyncStats stats = myx::sync_scene_transforms_checked(world);
    CHECK(stats.synced == 0, "unrepresentable body is not counted as synced");
    CHECK(stats.unrepresentable_position == 1,
          "sync reports one unrepresentable position");
    CHECK(stats.approximate_rotation == 0,
          "an unreachable position is not mislabelled as an approximate rotation");
    CHECK(stats.singular_parent == 1, "sync reports one singular ancestor");
    CHECK(!stats.exact(), "sync statistics are not exact");
    CHECK(myx::sync_scene_transforms(world) == 0,
          "sync_scene_transforms reports zero updated nodes");

    check_vec_near(world_position(child), M3_VEC3(0, 0, 0), kEps,
                   "node keeps its previous world position when sync fails");

    /* The single-body path reports the same thing and also leaves the node. */
    const myx::NodeLocalPose direct = myx::sync_body_to_node(*body, child);
    CHECK(!direct.position_exact, "sync_body_to_node reports the failure");
    check_vec_near(world_position(child), M3_VEC3(0, 0, 0), kEps,
                   "sync_body_to_node leaves the node untouched on failure");

    /* Moving back into the representable plane resynchronizes the node. */
    body->set_position(M3_VEC3(0.0f, -2.0f, 4.0f));
    const myx::SceneSyncStats recovered = myx::sync_scene_transforms_checked(world);
    CHECK(recovered.synced == 1 && recovered.unrepresentable_position == 0,
          "representable position synchronizes again after a failure");
    check_vec_near(world_position(child), M3_VEC3(0.0f, -2.0f, 4.0f), 1e-3f,
                   "recovered node matches the body's world position");

    m3_vec3 local_position, scale;
    m3_quat local_rotation;
    m3_node_get_transform(child, &local_position, &local_rotation, &scale);
    CHECK(std::isfinite(local_position.x) && std::isfinite(local_position.y) &&
              std::isfinite(local_position.z),
          "singular parent: synchronization stays finite (no NaN)");
    m3_scene_destroy(scene);
}

/* Same singular ancestor, but the requested world position is reachable (it has
 * no component along the collapsed axis): it must synchronize exactly. */
void test_singular_parent_representable_position() {
    m3_scene* scene = m3_scene_create();
    const m3_quat parent_rotation = m3_quat_from_euler(0.3f, 0.6f, -0.2f);
    m3_node* parent = add_node(scene, nullptr, M3_VEC3(1, 2, 3), parent_rotation,
                               M3_VEC3(0.0f, 2.0f, 0.5f)); /* x collapsed */
    m3_node* child = add_node(scene, parent, M3_VEC3(0, 0, 0), M3_QUAT_IDENTITY,
                              M3_VEC3(1, 1, 1));
    myx::PhysicsWorld world;
    myx::RigidBody* body = create_body_on_node(world, child);

    /* Point inside the collapsed plane: parent position plus any combination of
     * the two axes the parent still spans. */
    const m3_vec3 spread = m3_quat_rotate_vec3(
        parent_rotation, M3_VEC3(0.0f, 2.5f * 2.0f, -1.5f * 0.5f));
    const m3_vec3 reachable = m3_vec3_add(M3_VEC3(1, 2, 3), spread);
    body->set_position(reachable);

    const myx::NodeLocalPose pose = myx::body_world_pose_to_node_local(*body, child);
    CHECK(pose.position_exact,
          "reachable position under a singular ancestor is reported exact");
    CHECK_NEAR(pose.position_error, 0.0f, 1e-4,
               "reachable position has no error under a singular ancestor");
    CHECK(!pose.rotation_exact,
          "singular ancestor still reports a non-exact rotation");

    const myx::SceneSyncStats stats = myx::sync_scene_transforms_checked(world);
    CHECK(stats.synced == 1 && stats.unrepresentable_position == 0,
          "reachable position under a singular ancestor is synchronized");
    CHECK(stats.singular_parent == 1, "singular ancestor is still counted");
    CHECK(stats.approximate_rotation == 1,
          "rotation is reported as approximate for the singular ancestor");
    check_vec_near(world_position(child), body->position(), 1e-3f,
                   "singular ancestor: world position matches exactly");
    /* The collapsed axis has no world extent, which is exactly why the world
     * orientation cannot be reproduced - the node reports rotation_exact = false
     * rather than pretending. */
    {
        const m3_mat4 m = m3_node_world(child);
        const float collapsed_len =
            m3_vec3_len(M3_VEC3(m.m[0], m.m[1], m.m[2]));
        CHECK(collapsed_len < 1e-4f,
              "singular ancestor: world basis column of the collapsed axis is empty");
    }

    /* And one step along the collapsed axis is again unrepresentable. */
    const m3_vec3 collapsed = m3_quat_rotate_vec3(parent_rotation, unit_axis(0));
    body->set_position(m3_vec3_add(reachable, m3_vec3_scale(collapsed, 2.0f)));
    const myx::SceneSyncStats blocked = myx::sync_scene_transforms_checked(world);
    CHECK(blocked.unrepresentable_position == 1 && blocked.synced == 0,
          "offset along the collapsed axis is unrepresentable even when rotated");
    check_vec_near(world_position(child), reachable, 1e-3f,
                   "node is not moved onto the unreachable position");
    m3_scene_destroy(scene);
}

/* ---------------- sync statistics ---------------- */

void test_sync_statistics() {
    m3_scene* scene = m3_scene_create();
    m3_node* root_a = add_node(scene, nullptr, M3_VEC3(1, 0, 0), yaw(0.3f), M3_VEC3(1, 1, 1));
    m3_node* skewed = add_node(scene, nullptr, M3_VEC3(0, 1, 0), yaw(0.7f), M3_VEC3(3.0f, 1.0f, 1.0f));
    m3_node* child_a = add_node(scene, root_a, M3_VEC3(0, 0, 0), M3_QUAT_IDENTITY, M3_VEC3(1, 1, 1));
    m3_node* child_b = add_node(scene, root_a, M3_VEC3(0, 0, 1), M3_QUAT_IDENTITY, M3_VEC3(1, 1, 1));
    m3_node* child_c = add_node(scene, skewed, M3_VEC3(0, 0, 0), M3_QUAT_IDENTITY, M3_VEC3(1, 1, 1));

    myx::PhysicsWorld world;
    create_body_on_node(world, child_a);
    create_body_on_node(world, child_b);
    create_body_on_node(world, child_c);
    /* Unbound body (no node) must be ignored by the sync. */
    world.create_body(body_desc(M3_VEC3(0, 5, 0), M3_QUAT_IDENTITY));

    const myx::SceneSyncStats stats = myx::sync_scene_transforms_checked(world);
    CHECK(stats.synced == 3, "sync reports the three node-bound bodies");
    CHECK(stats.approximate_rotation == 1, "sync reports one approximate rotation");
    CHECK(myx::sync_scene_transforms(world) == 3,
          "sync_scene_transforms keeps returning the updated-node count");

    m3_scene_destroy(scene);
}

/* ---------------- runtime path (Game API) ---------------- */

bool has_hierarchy_support(const myx_game_api* api) {
    return api && api->struct_size >= offsetof(myx_game_api, world_raycast_all) +
                                         sizeof(api->world_raycast_all);
}

void test_runtime_body_init_uses_world_pose() {
    myx_runtime* rt = myx_runtime_create("/tmp/myx-hierarchy-saves",
                                         "/tmp/myx-hierarchy-chars");
    CHECK(rt != nullptr, "runtime created");
    if (!rt) return;
    const myx_game_api* api = myx_runtime_api(rt);
    if (!api || !has_hierarchy_support(api)) { myx_runtime_destroy(rt); return; }

    myx_world* world = api->world_create();
    CHECK(world != nullptr, "world created for the hierarchy test");
    myx_node node = api->world_add_node(world, "moved");
    api->node_set_mesh(node, api->mesh_box(1.0f, 1.0f, 1.0f));
    api->node_set_material(node, api->material_create(0.5f, 0.5f, 0.5f, 1));

    /* Root-level node with a non-identity TRS: local == world here. */
    const float yaw_90 = 1.57079632679f;
    const float qw = std::cos(yaw_90 * 0.5f), qy = std::sin(yaw_90 * 0.5f);
    api->node_set_transform(node, 3.0f, 2.0f, 1.0f, 0.0f, qy, 0.0f, qw, 2.0f, 2.0f, 2.0f);

    myx_body body = api->body_create_box(world, node, 0.5f, 0.5f, 0.5f, 1.0f);
    CHECK(body != nullptr, "body created on a transformed node");
    float p[3] = {0, 0, 0};
    float q[4] = {0, 0, 0, 1};
    api->body_get_position(body, p);
    api->body_get_rotation(body, q);
    CHECK_NEAR(p[0], 3.0f, 1e-5, "body position initialized from the node world position (x)");
    CHECK_NEAR(p[1], 2.0f, 1e-5, "body position initialized from the node world position (y)");
    CHECK_NEAR(p[2], 1.0f, 1e-5, "body position initialized from the node world position (z)");
    CHECK_NEAR(std::fabs(q[1]), std::fabs(qy), 1e-5,
               "body rotation initialized from the node world rotation");

    /* Simulation + automatic sync keeps the node on the body. */
    for (int i = 0; i < 30; ++i) api->physics_step(world, 1.0f / 60.0f);
    api->body_get_position(body, p);

    myx_ray ray;
    std::memset(&ray, 0, sizeof(ray));
    ray.struct_size = sizeof(ray);
    ray.origin[0] = p[0];
    ray.origin[1] = 50.0f;
    ray.origin[2] = p[2];
    ray.direction[1] = -1.0f;
    myx_raycast_hit hit;
    std::memset(&hit, 0, sizeof(hit));
    hit.struct_size = sizeof(hit);
    const int ray_hit = api->world_raycast(world, &ray, &hit);
    CHECK(ray_hit == 1 && hit.object == node,
          "raycast finds the synced node at the body's world position");
    if (ray_hit == 1) {
        /* The node was authored with a uniform scale of 2 and sync must not
         * touch it, so the unit cube's top face sits 0.5 * 2 above the body. */
        CHECK_NEAR(hit.point[1], p[1] + 1.0f, 1e-3,
                   "synced node's world height matches the body (via raycast)");
        CHECK_NEAR(hit.point[0], p[0], 1e-3,
                   "synced node's world x matches the body (via raycast)");
    }

    myx_runtime_destroy(rt);
}

} /* namespace */

int main() {
    test_root_node();
    test_translated_parent();
    test_rotated_parent();
    test_translated_rotated_parent();
    test_uniformly_scaled_rotated_parent();
    test_deep_pretransformed_hierarchy();
    test_simulation_preserves_world_pose();
    test_non_uniform_parent_is_detected();
    test_mirrored_parent_is_detected();
    test_singular_parent_unrepresentable_position();
    test_singular_parent_representable_position();
    test_sync_statistics();
    test_runtime_body_init_uses_world_pose();

    if (g_failures == 0) {
        std::printf("physics_scene_hierarchy: all checks passed\n");
        return 0;
    }
    std::printf("physics_scene_hierarchy: %d check(s) failed\n", g_failures);
    return 1;
}
