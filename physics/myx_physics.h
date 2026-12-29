/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_physics.h - Myoxmyox rigidbody simulation and rope constraints.
 *
 * A small, dependency-free (mini3 math only) physics core:
 *
 *   - RigidBody: mass, position, rotation, linear/angular velocity, gravity
 *     scale, linear/angular damping, static and kinematic modes, plus the
 *     standard force/impulse/torque operations.
 *   - Shape: box (half extents) and sphere (radius) collision shapes.
 *   - PhysicsWorld: fixed-timestep simulation with an internal accumulator,
 *     gravity, impulse-based collision response with restitution and friction,
 *     box-box / sphere-sphere / sphere-box contact generation, and ropes.
 *   - Rope: a maximum-distance constraint between two anchors (local to a
 *     body, or fixed world points) with optional intermediate segments.
 *
 * Deliberately independent of rendering: this header includes only Mini3's
 * math types (m3_vec3 / m3_quat / m3_mat4). Nothing here knows about scenes,
 * meshes, materials, cameras or backends. `myx_physics_scene.h` is the small
 * adapter that binds bodies to Mini3 scene nodes for transform sync.
 *
 * Conventions:
 *   - Right-handed, Y up (Mini3's coordinate system).
 *   - All positions, velocities, impulses and torques are world-space; anchors
 *     passed to create_rope() are body-local when the matching body is set and
 *     world-space when it is null (a static anchor point).
 *   - Mass <= 0 creates a static body. Kinematic bodies have infinite mass,
 *     are unaffected by gravity/forces/contacts, and move with the velocity the
 *     game assigns them (they push dynamic bodies but are never pushed back).
 *   - Angular inertia is a single scalar per body (isotropic approximation of
 *     the shape's principal moments). This is a basic rigidbody system, not a
 *     full tensor solver.
 */
#ifndef MYX_PHYSICS_H
#define MYX_PHYSICS_H

#ifdef __cplusplus
extern "C" {
#endif
#include "mini3/m3_math.h"
#ifdef __cplusplus
}
#endif

#include <cstddef>
#include <memory>
#include <vector>

namespace myx {

/* ---------------- shapes ---------------- */

enum class ShapeType { BOX, SPHERE };

struct Shape {
    ShapeType type = ShapeType::BOX;
    /* Half extents for BOX; radius is ignored for boxes. */
    m3_vec3 half_extents = M3_VEC3(0.5f, 0.5f, 0.5f);
    /* Radius for SPHERE; half extents are ignored for spheres. */
    float radius = 0.5f;

    static Shape box(float hx, float hy, float hz);
    static Shape sphere(float radius);

    /* Axis-aligned half extents of the shape in its own local space. */
    m3_vec3 local_extents() const;
    /* Half extents of the world-space AABB once the shape is rotated. */
    m3_vec3 world_extents(m3_quat rotation) const;
    /* Sphere radius that encloses the shape (used by broadphase helpers). */
    float bounding_radius() const;
    float volume() const;
};

/* ---------------- rigidbody ---------------- */

/* All fields have sane defaults; bodies are normally created through
 * PhysicsWorld::create_body(). */
struct BodyDesc {
    Shape shape = Shape::box(0.5f, 0.5f, 0.5f);
    /* kg. <= 0 creates a static body. */
    float mass = 1.0f;
    m3_vec3 position = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_quat rotation = M3_QUAT_IDENTITY;
    m3_vec3 linear_velocity = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_vec3 angular_velocity = M3_VEC3(0.0f, 0.0f, 0.0f);
    /* Multiplier on world gravity (0 = weightless, 1 = normal). */
    float gravity_scale = 1.0f;
    float linear_damping = 0.0f;
    float angular_damping = 0.0f;
    /* Bounciness of the body's surface, clamped to [0, 1]. */
    float restitution = 0.0f;
    /* Coulomb friction coefficient, clamped to [0, 1]. */
    float friction = 0.5f;
    /* Kinematic bodies have infinite mass and follow their velocity. */
    bool kinematic = false;
};

class PhysicsWorld;
class Rope;

class RigidBody {
public:
    RigidBody() = default;

    /* ---- shape and mass ---- */
    ShapeType shape_type() const noexcept { return shape_.type; }
    const Shape& shape() const noexcept { return shape_; }
    float mass() const noexcept { return mass_; }
    float inverse_mass() const noexcept { return inv_mass_; }
    float inertia() const noexcept { return inertia_; }
    float inverse_inertia() const noexcept { return inv_inertia_; }

    /* Change the mass. A mass <= 0 makes the body static. Static and kinematic
     * bodies keep an inverse mass of 0 regardless of the stored mass. */
    void set_mass(float mass);

    /* Static bodies never move. Turning static off restores dynamic behaviour
     * (using the stored mass; a non-positive stored mass is treated as 1). */
    void set_static(bool is_static);
    /* Kinematic bodies follow their velocity with infinite mass. */
    void set_kinematic(bool is_kinematic);
    bool is_static() const noexcept { return static_; }
    bool is_kinematic() const noexcept { return kinematic_; }
    bool is_dynamic() const noexcept { return !static_ && !kinematic_; }

    /* ---- transform ---- */
    const m3_vec3& position() const noexcept { return position_; }
    const m3_quat& rotation() const noexcept { return rotation_; }
    void set_position(m3_vec3 position);
    void set_rotation(m3_quat rotation);
    void set_transform(m3_vec3 position, m3_quat rotation);
    m3_mat4 world_matrix() const;

    /* ---- velocities ---- */
    const m3_vec3& linear_velocity() const noexcept { return linear_velocity_; }
    const m3_vec3& angular_velocity() const noexcept { return angular_velocity_; }
    void set_linear_velocity(m3_vec3 velocity);
    void set_angular_velocity(m3_vec3 velocity);

    /* ---- material / environment properties ---- */
    float gravity_scale() const noexcept { return gravity_scale_; }
    void set_gravity_scale(float scale) { gravity_scale_ = scale; }
    float linear_damping() const noexcept { return linear_damping_; }
    float angular_damping() const noexcept { return angular_damping_; }
    /* Damping coefficients are non-negative per-second rates. */
    void set_damping(float linear, float angular);
    float restitution() const noexcept { return restitution_; }
    float friction() const noexcept { return friction_; }
    void set_restitution(float restitution);
    void set_friction(float friction);

    /* ---- operations ----
     * Forces and torques accumulate and are consumed by the next fixed step.
     * Impulses are applied to the velocities immediately. Static and kinematic
     * bodies ignore all of them (infinite mass). */
    void apply_force(m3_vec3 force);
    void apply_impulse(m3_vec3 impulse);
    void apply_torque(m3_vec3 torque);
    void apply_angular_impulse(m3_vec3 impulse);
    /* Point variants take a world-space application point and add the
     * corresponding torque / angular velocity change. */
    void apply_force_at(m3_vec3 force, m3_vec3 world_point);
    void apply_impulse_at(m3_vec3 impulse, m3_vec3 world_point);

    /* ---- derived helpers ---- */
    /* Velocity of the body's material point at `world_point`
     * (linear velocity + angular velocity x (point - position)). */
    m3_vec3 point_velocity(m3_vec3 world_point) const;
    float speed() const;

    /* ---- scene binding (opaque; see myx_physics_scene.h) ----
     * The physics core never interprets this pointer. The scene adapter uses it
     * to associate a body with a Mini3 node for transform synchronization. */
    void* user_object() const noexcept { return user_object_; }
    void set_user_object(void* object) noexcept { user_object_ = object; }

private:
    friend class PhysicsWorld;

    void recompute_mass_properties();
    void clear_accumulators();
    void integrate(float dt, m3_vec3 gravity);

    Shape shape_{};
    float mass_ = 1.0f;
    float inv_mass_ = 1.0f;
    float inertia_ = 1.0f;
    float inv_inertia_ = 1.0f;
    float gravity_scale_ = 1.0f;
    float linear_damping_ = 0.0f;
    float angular_damping_ = 0.0f;
    float restitution_ = 0.0f;
    float friction_ = 0.5f;
    bool static_ = false;
    bool kinematic_ = false;
    m3_vec3 position_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_quat rotation_ = M3_QUAT_IDENTITY;
    m3_vec3 linear_velocity_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_vec3 angular_velocity_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_vec3 force_accum_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_vec3 torque_accum_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    void* user_object_ = nullptr;
};

/* ---------------- ropes ---------------- */

struct RopeDesc {
    /* Dynamic endpoints. A null body means a fixed world anchor at the
     * corresponding anchor point. */
    RigidBody* body_a = nullptr;
    RigidBody* body_b = nullptr;
    /* Body-local attachment points when the body is set; world-space anchor
     * positions when it is null. */
    m3_vec3 anchor_a = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_vec3 anchor_b = M3_VEC3(0.0f, 0.0f, 0.0f);
    /* Maximum total length. The rope is slack while its endpoints are closer. */
    float length = 1.0f;
    /* Constraint solver iterations per fixed step. */
    int iterations = 8;
    /* 1 = a single maximum-distance constraint between the anchors.
     * > 1 = the rope is split into that many equal maximum-length segments
     * with free intermediate points (still a distance-constraint chain, not a
     * soft body). */
    int segments = 1;
    /* Fraction of the remaining separation removed per iteration, in (0, 1]. */
    float stiffness = 1.0f;
    /* Extra relative-velocity damping along the rope axis, in [0, 1]. */
    float damping = 0.1f;
    /* Mass of each intermediate point when segments > 1. */
    float segment_mass = 0.1f;
};

class Rope {
public:
    Rope() = default;

    RigidBody* body_a() const noexcept { return body_a_; }
    RigidBody* body_b() const noexcept { return body_b_; }
    const m3_vec3& anchor_a() const noexcept { return anchor_a_; }
    const m3_vec3& anchor_b() const noexcept { return anchor_b_; }

    float length() const noexcept { return length_; }
    void set_length(float length);
    int iterations() const noexcept { return iterations_; }
    void set_iterations(int iterations);
    int segments() const noexcept { return segments_; }
    float stiffness() const noexcept { return stiffness_; }
    void set_stiffness(float stiffness);
    float damping() const noexcept { return damping_; }
    void set_damping(float damping);

    /* True while the endpoints are at (or beyond) the maximum length. */
    bool taut() const;
    /* Straight-line distance between the two endpoint anchors. */
    float current_length() const;
    /* Number of points along the rope: 2 for a direct constraint, or
     * segments + 1 when intermediate segments are used. */
    int point_count() const { return segments_ + 1; }
    /* World position of a rope point (0 = anchor A, point_count()-1 = anchor
     * B). Intermediate points are solver state; this accessor exists so a
     * game/editor can draw the rope without touching the solver. Returns the
     * anchor position for out-of-range indices. */
    m3_vec3 point_at(int index) const;

private:
    friend class PhysicsWorld;

    struct Point {
        m3_vec3 position = M3_VEC3(0.0f, 0.0f, 0.0f);
        m3_vec3 velocity = M3_VEC3(0.0f, 0.0f, 0.0f);
        float inv_mass = 0.0f;
    };

    void initialize();
    m3_vec3 anchor_world(const RigidBody* body, m3_vec3 anchor) const;
    m3_vec3 anchor_velocity(const RigidBody* body, m3_vec3 anchor) const;
    void solve(float dt, m3_vec3 gravity);
    /* Projects the attachment points onto the maximum-length constraint after
     * the iterative segment solve (see Rope::solve). */
    void project_max_length();
    void sync_anchors() const;

    RigidBody* body_a_ = nullptr;
    RigidBody* body_b_ = nullptr;
    m3_vec3 anchor_a_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_vec3 anchor_b_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    float length_ = 1.0f;
    int iterations_ = 8;
    int segments_ = 1;
    float stiffness_ = 1.0f;
    float damping_ = 0.1f;
    float segment_mass_ = 0.1f;

    /* Cached endpoint positions; refreshed by the const query helpers. */
    mutable m3_vec3 endpoint_a_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    mutable m3_vec3 endpoint_b_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    std::vector<Point> particles_;  /* segments - 1 intermediate points */
    std::vector<Point> chain_;      /* scratch chain used while solving */
};

/* ---------------- world ---------------- */

/* Internal contact representation (public only because PhysicsWorld stores it
 * by value; games do not construct contacts). */
struct Contact {
    RigidBody* a = nullptr;
    RigidBody* b = nullptr;
    m3_vec3 point = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_vec3 normal = M3_VEC3(0.0f, 1.0f, 0.0f); /* unit, from a toward b */
    float penetration = 0.0f;
    float restitution = 0.0f;
    float friction = 0.0f;
    float normal_mass = 0.0f;
    float normal_impulse = 0.0f;
    m3_vec3 tangent_impulse = M3_VEC3(0.0f, 0.0f, 0.0f);
};

class PhysicsWorld {
public:
    PhysicsWorld();
    explicit PhysicsWorld(m3_vec3 gravity);
    ~PhysicsWorld();

    PhysicsWorld(const PhysicsWorld&) = delete;
    PhysicsWorld& operator=(const PhysicsWorld&) = delete;

    /* ---- configuration ---- */
    /* Default gravity is (0, -9.81, 0). */
    void set_gravity(m3_vec3 gravity) noexcept { gravity_ = gravity; }
    const m3_vec3& gravity() const noexcept { return gravity_; }
    /* Fixed simulation step, clamped to [1/240, 1/10] seconds. Default 1/60. */
    void set_fixed_timestep(float dt);
    float fixed_timestep() const noexcept { return fixed_dt_; }
    /* Upper bound on fixed steps executed by one advance() call. Default 8. */
    void set_max_substeps(int max_substeps);
    int max_substeps() const noexcept { return max_substeps_; }
    /* Velocity solver iterations per fixed step. Default 8. */
    void set_solver_iterations(int iterations);
    int solver_iterations() const noexcept { return solver_iterations_; }

    /* ---- bodies ---- */
    RigidBody* create_body(const BodyDesc& desc);
    /* Destroys a body and every rope attached to it. Passing a body that is
     * not owned by this world is a no-op. */
    void destroy_body(RigidBody* body);
    /* Destroys all bodies and ropes and resets the accumulator. */
    void clear();
    size_t body_count() const noexcept { return bodies_.size(); }
    RigidBody* body_at(size_t index) const;

    /* ---- ropes ---- */
    Rope* create_rope(const RopeDesc& desc);
    void destroy_rope(Rope* rope);
    size_t rope_count() const noexcept { return ropes_.size(); }
    Rope* rope_at(size_t index) const;

    /* ---- simulation ----
     * advance() accumulates the frame delta and runs as many fixed steps as
     * fit (bounded by max_substeps). This keeps simulation independent of the
     * rendering frame rate. step_fixed() runs exactly one fixed step.
     * Returns the number of fixed steps executed. */
    int advance(float frame_dt);
    void step_fixed();
    /* Runs one step with an explicit delta (bypasses the accumulator). Used by
     * tests and by tools that drive the world themselves. */
    void step_exact(float dt);
    double accumulator() const noexcept { return accumulator_; }
    void reset_accumulator() noexcept { accumulator_ = 0.0; }
    double simulated_time() const noexcept { return simulated_time_; }
    size_t contact_count() const noexcept { return contacts_.size(); }

    const std::vector<std::unique_ptr<RigidBody>>& bodies() const noexcept { return bodies_; }
    const std::vector<std::unique_ptr<Rope>>& ropes() const noexcept { return ropes_; }

private:
    m3_vec3 gravity_ = M3_VEC3(0.0f, -9.81f, 0.0f);
    float fixed_dt_ = 1.0f / 60.0f;
    int max_substeps_ = 8;
    int solver_iterations_ = 8;
    double accumulator_ = 0.0;
    double simulated_time_ = 0.0;
    std::vector<std::unique_ptr<RigidBody>> bodies_;
    std::vector<std::unique_ptr<Rope>> ropes_;
    std::vector<Contact> contacts_;
};

} /* namespace myx */

#endif /* MYX_PHYSICS_H */
