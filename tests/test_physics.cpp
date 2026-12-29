/* SPDX-License-Identifier: GPL-3.0-only */
/* test_physics.cpp - rigidbody simulation, fixed timestep and rope constraints.
 *
 * Covers: gravity integration, force/impulse/torque application, static and
 * dynamic contacts, restitution and friction, kinematic bodies, frame-rate
 * independence of the fixed-timestep loop, transform synchronization with Mini3
 * scene nodes, and rope behaviour (slack, maximum distance, dynamic/dynamic,
 * static/dynamic, gravity, stability, intermediate segments).
 */
#ifdef NDEBUG
#undef NDEBUG /* keep helper assertions active in Release builds */
#endif

#include "myx_physics.h"
#include "myx_physics_scene.h"

#include <cmath>
#include <cstdio>
#include <vector>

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

using myx::BodyDesc;
using myx::PhysicsWorld;
using myx::RigidBody;
using myx::RopeDesc;
using myx::Shape;

float length3(m3_vec3 v) { return m3_vec3_len(v); }

/* A wide static box whose top face sits at y = 0. */
BodyDesc floor_desc() {
    BodyDesc d;
    d.shape = Shape::box(10.0f, 0.5f, 10.0f);
    d.position = M3_VEC3(0.0f, -0.5f, 0.0f);
    d.mass = 0.0f; /* static */
    d.friction = 1.0f;
    d.restitution = 0.0f;
    return d;
}

BodyDesc dynamic_box(float hx, float hy, float hz, m3_vec3 position, float mass) {
    BodyDesc d;
    d.shape = Shape::box(hx, hy, hz);
    d.position = position;
    d.mass = mass;
    return d;
}

BodyDesc dynamic_sphere(float radius, m3_vec3 position, float mass) {
    BodyDesc d;
    d.shape = Shape::sphere(radius);
    d.position = position;
    d.mass = mass;
    return d;
}

void step_for(PhysicsWorld& world, int fixed_steps) {
    for (int i = 0; i < fixed_steps; ++i) world.step_fixed();
}

/* ---------------- angular integration ---------------- */

/* A constant world-space angular velocity must integrate to an exponential map
 * rotation. The body starts from a non-axis-aligned orientation, so the update
 * has to compose rotations correctly: composing through a broken quaternion
 * product (see physics/myx_quat_math.h) rotates about the wrong axis and misses
 * this by more than 1.5 in basis-vector components. */
void test_angular_integration_matches_analytic_rotation() {
    PhysicsWorld world;
    world.set_gravity(M3_VEC3(0.0f, 0.0f, 0.0f));

    const m3_quat start_rotation = m3_quat_from_euler(0.4f, 0.7f, -0.3f);
    BodyDesc desc = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 0.0f, 0.0f), 1.0f);
    desc.angular_damping = 0.0f;
    desc.linear_damping = 0.0f;
    desc.rotation = start_rotation;
    RigidBody* body = world.create_body(desc);
    const m3_vec3 omega = M3_VEC3(1.0f, 2.0f, 3.0f);
    body->set_angular_velocity(omega);

    step_for(world, 60); /* 1 s */

    /* exp(omega * 1 s) applied to the starting rotation, as a matrix. */
    const float speed = m3_vec3_len(omega);
    const float half_angle = 0.5f * speed; /* |omega| * t / 2, t = 1 s */
    const m3_vec3 axis = M3_VEC3(omega.x / speed, omega.y / speed, omega.z / speed);
    const float s = sinf(half_angle);
    const m3_quat delta = M3_QUAT(axis.x * s, axis.y * s, axis.z * s, cosf(half_angle));
    const m3_mat4 expected = m3_mat4_multiply(m3_mat4_rotation_quat(delta),
                                              m3_mat4_rotation_quat(start_rotation));

    const m3_vec3 basis[3] = {M3_VEC3(1, 0, 0), M3_VEC3(0, 1, 0), M3_VEC3(0, 0, 1)};
    float worst = 0.0f;
    for (int i = 0; i < 3; ++i) {
        const m3_vec3 actual = m3_quat_rotate_vec3(body->rotation(), basis[i]);
        const m3_vec3 want = m3_mat4_transform_direction(expected, basis[i]);
        worst = fmaxf(worst, fabsf(actual.x - want.x));
        worst = fmaxf(worst, fabsf(actual.y - want.y));
        worst = fmaxf(worst, fabsf(actual.z - want.z));
    }
    CHECK(worst < 0.005f, "angular integration matches the analytic rotation");
    CHECK_NEAR(m3_quat_len(body->rotation()), 1.0f, 1e-5,
               "integrated rotation stays a unit quaternion");
    CHECK_NEAR(m3_vec3_len(body->angular_velocity()), speed, 1e-4,
               "angular velocity is unchanged without torque or damping");
}

/* ---------------- gravity and integration ---------------- */

void test_gravity() {
    PhysicsWorld world;
    CHECK_NEAR(world.gravity().y, -9.81f, 1e-6, "gravity defaults to -9.81");

    BodyDesc desc = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 10.0f, 0.0f), 1.0f);
    myx::RigidBody* body = world.create_body(desc);
    CHECK(body != nullptr, "body created");
    CHECK(body->is_dynamic(), "body is dynamic");

    step_for(world, 60); /* 1 s at the default 1/60 s step */
    CHECK_NEAR(body->linear_velocity().y, -9.81f, 0.02, "gravity integrates linear velocity");
    /* Semi-implicit Euler: y = y0 - g*dt^2*n(n+1)/2. */
    CHECK_NEAR(body->position().y, 10.0f - 9.81f * (1.0f / 3600.0f) * 1830.0f, 0.01,
               "gravity integrates position");
    CHECK_NEAR(world.simulated_time(), 1.0, 1e-6, "simulated time accumulates");

    /* Zero gravity scale makes a body weightless. */
    BodyDesc floating = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(6.0f, 3.0f, 0.0f), 1.0f);
    floating.gravity_scale = 0.0f;
    myx::RigidBody* hover = world.create_body(floating);
    step_for(world, 30);
    CHECK_NEAR(hover->position().y, 3.0f, 1e-5, "gravity_scale 0 keeps a body in place");
    CHECK_NEAR(hover->linear_velocity().y, 0.0f, 1e-5, "gravity_scale 0 keeps no velocity");
}

/* ---------------- forces, impulses, torque ---------------- */

void test_forces_and_impulses() {
    PhysicsWorld world;
    world.set_gravity(M3_VEC3(0.0f, 0.0f, 0.0f));

    BodyDesc desc = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 0.0f, 0.0f), 2.0f);
    myx::RigidBody* body = world.create_body(desc);
    CHECK_NEAR(body->mass(), 2.0f, 1e-6, "body mass");
    CHECK_NEAR(body->inverse_mass(), 0.5f, 1e-6, "inverse mass");

    body->apply_impulse(M3_VEC3(0.0f, 5.0f, 0.0f));
    CHECK_NEAR(body->linear_velocity().y, 2.5f, 1e-6, "impulse changes velocity (J/m)");

    body->set_linear_velocity(M3_VEC3(0.0f, 0.0f, 0.0f));
    body->apply_force(M3_VEC3(0.0f, 10.0f, 0.0f));
    world.step_fixed();
    /* dv = F/m * dt = 10/2 * 1/60 */
    CHECK_NEAR(body->linear_velocity().y, 10.0f / 2.0f / 60.0f, 1e-6,
               "accumulated force accelerates over one fixed step");
    /* Forces are consumed by the step, not re-applied. */
    const float after_one_step = body->linear_velocity().y;
    world.step_fixed();
    CHECK_NEAR(body->linear_velocity().y, after_one_step, 1e-6,
               "force accumulator clears after the step");
    body->apply_force(M3_VEC3(0.0f, 10.0f, 0.0f));
    world.step_fixed();
    CHECK_NEAR(body->linear_velocity().y, 2.0f * after_one_step, 1e-5,
               "re-applied force accelerates again");

    /* Torque -> angular acceleration; angular impulse -> angular velocity. */
    BodyDesc box = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 0.0f, 0.0f), 1.0f);
    myx::RigidBody* spinner = world.create_body(box);
    const float inertia = spinner->inertia();
    CHECK(inertia > 0.0f, "body has positive inertia");
    spinner->apply_torque(M3_VEC3(0.0f, 1.0f, 0.0f));
    world.step_fixed();
    CHECK_NEAR(spinner->angular_velocity().y, 1.0f / inertia / 60.0f, 1e-6,
               "torque changes angular velocity");
    CHECK(std::fabs(spinner->rotation().y) > 0.0f, "rotation integrated from angular velocity");

    spinner->apply_angular_impulse(M3_VEC3(0.0f, 0.0f, 2.0f * inertia));
    CHECK_NEAR(spinner->angular_velocity().z, 2.0f, 1e-5, "angular impulse changes spin");

    /* Off-centre impulse both translates and spins. */
    myx::RigidBody* push = world.create_body(dynamic_box(0.5f, 0.5f, 0.5f,
                                                        M3_VEC3(0.0f, 5.0f, 0.0f), 1.0f));
    /* r = (0.5, 0, 0); a +y impulse there produces torque about z. */
    push->apply_impulse_at(M3_VEC3(0.0f, 1.0f, 0.0f), M3_VEC3(0.5f, 5.0f, 0.0f));
    CHECK_NEAR(push->linear_velocity().y, 1.0f, 1e-5, "off-centre impulse translates");
    CHECK(std::fabs(push->angular_velocity().z) > 0.0f, "off-centre impulse spins");

    /* Damping bleeds velocity. */
    BodyDesc damped = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 0.0f, 0.0f), 1.0f);
    damped.linear_damping = 2.0f;
    damped.angular_damping = 2.0f;
    myx::RigidBody* slow = world.create_body(damped);
    slow->set_linear_velocity(M3_VEC3(10.0f, 0.0f, 0.0f));
    slow->set_angular_velocity(M3_VEC3(0.0f, 10.0f, 0.0f));
    step_for(world, 30);
    CHECK(slow->linear_velocity().x < 10.0f && slow->linear_velocity().x > 0.0f,
          "linear damping reduces speed");
    CHECK(slow->angular_velocity().y < 10.0f, "angular damping reduces spin");
}

/* ---------------- contact response ---------------- */

void test_static_collision() {
    PhysicsWorld world;
    myx::RigidBody* floor = world.create_body(floor_desc());
    CHECK(floor->is_static(), "mass <= 0 creates a static body");

    BodyDesc box = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 3.0f, 0.0f), 1.0f);
    myx::RigidBody* body = world.create_body(box);
    step_for(world, 180); /* 3 s */

    /* The box rests with its bottom on the floor's top face (y = 0). */
    CHECK_NEAR(body->position().y, 0.5f, 0.05, "box falls and rests on the static floor");
    CHECK(std::fabs(body->linear_velocity().y) < 0.2f, "resting box is at rest");
    CHECK(std::fabs(body->position().x) < 0.01f, "resting box does not drift sideways");
    CHECK(floor->position().y == -0.5f, "static floor never moves");

    /* A sphere rests at its radius above the floor. */
    myx::RigidBody* ball = world.create_body(dynamic_sphere(0.3f, M3_VEC3(2.0f, 2.0f, 0.0f), 2.0f));
    step_for(world, 180);
    CHECK_NEAR(ball->position().y, 0.3f, 0.05, "sphere rests on the floor");

    /* Obstacles: a static wall stops horizontal motion. */
    BodyDesc wall_desc = dynamic_box(0.25f, 2.0f, 4.0f, M3_VEC3(2.0f, 1.0f, 0.0f), 0.0f);
    myx::RigidBody* wall = world.create_body(wall_desc);
    (void)wall;
    BodyDesc mover = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(-3.0f, 0.5f, 0.0f), 1.0f);
    mover.friction = 0.0f;
    myx::RigidBody* slider = world.create_body(mover);
    slider->set_linear_velocity(M3_VEC3(4.0f, 0.0f, 0.0f));
    step_for(world, 120);
    CHECK(slider->position().x < 2.0f - 0.25f - 0.5f + 0.1f,
          "static obstacle stops a moving box");
    CHECK(std::fabs(slider->linear_velocity().x) < 1.0f, "box is slowed by the wall");
}

void test_dynamic_collision() {
    PhysicsWorld world;
    world.set_gravity(M3_VEC3(0.0f, 0.0f, 0.0f));

    BodyDesc a_desc = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 1.2f, 0.0f), 1.0f);
    BodyDesc b_desc = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 0.0f, 0.0f), 1.0f);
    a_desc.friction = 0.0f;
    b_desc.friction = 0.0f;
    myx::RigidBody* a = world.create_body(a_desc);
    myx::RigidBody* b = world.create_body(b_desc);
    a->set_linear_velocity(M3_VEC3(0.0f, -2.0f, 0.0f));
    b->set_linear_velocity(M3_VEC3(0.0f, 2.0f, 0.0f));

    const float momentum_before = a->mass() * a->linear_velocity().y +
                                  b->mass() * b->linear_velocity().y;
    step_for(world, 120);

    const float separation = std::fabs(b->position().y - a->position().y);
    CHECK(separation >= 1.0f - 0.05f, "two dynamic boxes do not interpenetrate");
    CHECK_NEAR(a->mass() * a->linear_velocity().y + b->mass() * b->linear_velocity().y,
               momentum_before, 0.1, "dynamic collision conserves momentum");
    CHECK(a->linear_velocity().y >= -0.001f, "head-on collision reverses relative motion");

    /* Dynamic spheres also collide and separate. */
    myx::RigidBody* s1 = world.create_body(dynamic_sphere(0.5f, M3_VEC3(4.0f, 0.0f, 0.0f), 1.0f));
    myx::RigidBody* s2 = world.create_body(dynamic_sphere(0.5f, M3_VEC3(4.8f, 0.0f, 0.0f), 1.0f));
    step_for(world, 60);
    CHECK(length3(m3_vec3_sub(s2->position(), s1->position())) >= 0.95f,
          "sphere-sphere collision separates");
}

void test_restitution_and_friction() {
    /* Restitution: a bouncy sphere rebounds with (roughly) its impact speed. */
    PhysicsWorld world;
    world.set_gravity(M3_VEC3(0.0f, 0.0f, 0.0f));
    world.create_body(floor_desc());
    BodyDesc ball = dynamic_sphere(0.5f, M3_VEC3(0.0f, 2.0f, 0.0f), 1.0f);
    ball.restitution = 1.0f;
    ball.friction = 0.0f;
    myx::RigidBody* bouncy = world.create_body(ball);
    bouncy->set_linear_velocity(M3_VEC3(0.0f, -5.0f, 0.0f));

    float peak_vy = -100.0f;
    for (int i = 0; i < 90; ++i) {
        world.step_fixed();
        if (bouncy->linear_velocity().y > peak_vy) peak_vy = bouncy->linear_velocity().y;
    }
    CHECK(peak_vy > 3.0f, "restitution 1 rebounds");
    CHECK_NEAR(peak_vy, 5.0f, 1.5f, "restitution ~1 preserves rebound speed");
    CHECK(bouncy->position().y > 1.0f, "bounce carries the sphere back upward");

    /* A zero-restitution body does not bounce. */
    PhysicsWorld dead_world;
    dead_world.set_gravity(M3_VEC3(0.0f, 0.0f, 0.0f));
    dead_world.create_body(floor_desc());
    BodyDesc dull = dynamic_sphere(0.5f, M3_VEC3(0.0f, 2.0f, 0.0f), 1.0f);
    dull.restitution = 0.0f;
    myx::RigidBody* dull_ball = dead_world.create_body(dull);
    dull_ball->set_linear_velocity(M3_VEC3(0.0f, -5.0f, 0.0f));
    float tallest_after_impact = -100.0f;
    for (int i = 0; i < 90; ++i) {
        dead_world.step_fixed();
        if (dull_ball->linear_velocity().y > tallest_after_impact)
            tallest_after_impact = dull_ball->linear_velocity().y;
    }
    CHECK(tallest_after_impact < 1.0f, "restitution 0 does not bounce");

    /* Friction slows a sliding box; without friction it keeps sliding. */
    PhysicsWorld friction_world;
    friction_world.create_body(floor_desc());
    BodyDesc slider = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 0.5f, 0.0f), 1.0f);
    slider.friction = 1.0f;
    myx::RigidBody* rough = friction_world.create_body(slider);
    rough->set_linear_velocity(M3_VEC3(5.0f, 0.0f, 0.0f));
    step_for(friction_world, 60);
    CHECK(rough->linear_velocity().x < 4.0f, "friction slows a sliding box");
    CHECK(rough->linear_velocity().x >= -0.01f, "friction does not reverse motion");

    PhysicsWorld slick_world;
    slick_world.create_body(floor_desc());
    BodyDesc slick = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 0.5f, 0.0f), 1.0f);
    slick.friction = 0.0f;
    myx::RigidBody* slidey = slick_world.create_body(slick);
    slidey->set_linear_velocity(M3_VEC3(5.0f, 0.0f, 0.0f));
    step_for(slick_world, 60);
    CHECK_NEAR(slidey->linear_velocity().x, 5.0f, 0.05, "frictionless box keeps sliding");
}

void test_kinematic() {
    PhysicsWorld world;
    BodyDesc mover = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 1.0f, 0.0f), 0.0f);
    mover.kinematic = true;
    myx::RigidBody* platform = world.create_body(mover);
    CHECK(platform->is_kinematic(), "kinematic body flag");
    CHECK_NEAR(platform->inverse_mass(), 0.0f, 1e-9, "kinematic bodies have infinite mass");

    platform->set_linear_velocity(M3_VEC3(1.0f, 0.0f, 0.0f));
    step_for(world, 60);
    CHECK_NEAR(platform->position().x, 1.0f, 0.02, "kinematic body follows its velocity");
    CHECK_NEAR(platform->position().y, 1.0f, 1e-5, "kinematic body ignores gravity");

    /* Kinematic motion pushes a dynamic box; the pusher is not slowed. */
    PhysicsWorld push_world;
    BodyDesc kin = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 0.5f, 0.0f), 0.0f);
    kin.kinematic = true;
    myx::RigidBody* pusher = push_world.create_body(kin);
    pusher->set_linear_velocity(M3_VEC3(2.0f, 0.0f, 0.0f));
    BodyDesc target = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(1.4f, 0.5f, 0.0f), 1.0f);
    target.friction = 0.0f;
    myx::RigidBody* pushed = push_world.create_body(target);
    step_for(push_world, 90);
    CHECK(pushed->position().x > 1.4f, "kinematic body pushes a dynamic body");
    CHECK(pusher->linear_velocity().x >= 1.9f, "kinematic body keeps its velocity");

    /* Kinematic velocity set by the game is not changed by gravity or damping. */
    platform->set_gravity_scale(5.0f);
    platform->set_damping(10.0f, 10.0f);
    platform->set_linear_velocity(M3_VEC3(0.0f, 0.0f, -2.0f));
    step_for(world, 30);
    CHECK_NEAR(platform->linear_velocity().z, -2.0f, 1e-6, "kinematic velocity is game-owned");

    /* Static bodies never move even when a velocity is assigned. */
    myx::RigidBody* wall = world.create_body(dynamic_box(1.0f, 1.0f, 1.0f, M3_VEC3(9.0f, 0.0f, 0.0f), 0.0f));
    wall->set_linear_velocity(M3_VEC3(3.0f, 0.0f, 0.0f));
    step_for(world, 60);
    CHECK_NEAR(wall->position().x, 9.0f, 1e-6, "static body never integrates");
}

void test_fixed_timestep_and_frame_rates() {
    auto simulate = [](float frame_dt, int frames) {
        PhysicsWorld world;
        myx::RigidBody* body = world.create_body(
            dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 5.0f, 0.0f), 1.0f));
        for (int i = 0; i < frames; ++i) world.advance(frame_dt);
        return body->position().y;
    };

    const float at_30 = simulate(1.0f / 30.0f, 30);
    const float at_60 = simulate(1.0f / 60.0f, 60);
    const float at_144 = simulate(1.0f / 144.0f, 144);
    const float at_240 = simulate(1.0f / 240.0f, 240);

    CHECK_NEAR(at_30, at_60, 1e-3, "30 fps and 60 fps agree after one second");
    CHECK_NEAR(at_144, at_60, 1e-3, "144 fps and 60 fps agree after one second");
    CHECK_NEAR(at_240, at_60, 1e-3, "240 fps and 60 fps agree after one second");

    /* A jittery frame cadence still advances the same fixed steps. */
    PhysicsWorld jitter;
    myx::RigidBody* body = jitter.create_body(
        dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 5.0f, 0.0f), 1.0f));
    const float cadence[6] = {1.0f / 144.0f, 1.0f / 30.0f, 1.0f / 90.0f,
                              1.0f / 45.0f, 1.0f / 120.0f, 1.0f / 60.0f};
    int steps = 0;
    double elapsed = 0.0;
    for (int i = 0; i < 60; ++i) {
        const float dt = cadence[i % 6];
        steps += jitter.advance(dt);
        elapsed += dt;
    }
    CHECK(steps >= (int)(elapsed * 60.0) - 1, "jittery frames run the expected fixed steps");
    /* Compare against a steady 60 Hz world that consumed the same elapsed
     * time: identical fixed steps must give the same trajectory. */
    PhysicsWorld reference;
    myx::RigidBody* reference_body = reference.create_body(
        dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 5.0f, 0.0f), 1.0f));
    const int reference_steps = (int)(elapsed * 60.0);
    for (int i = 0; i < reference_steps; ++i) reference.step_fixed();
    CHECK_NEAR(body->position().y, reference_body->position().y, 0.01,
               "jittery frames match a steady fixed-step trajectory");

    /* Substep cap: a huge frame delta does not run unbounded steps. */
    PhysicsWorld capped;
    capped.set_max_substeps(4);
    capped.create_body(dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 5.0f, 0.0f), 1.0f));
    CHECK(capped.advance(1.0f) == 4, "max_substeps bounds a long frame");

    /* Explicit step control. */
    PhysicsWorld exact;
    exact.set_fixed_timestep(1.0f / 120.0f);
    CHECK_NEAR(exact.fixed_timestep(), 1.0f / 120.0f, 1e-9, "fixed timestep configurable");
    exact.step_exact(0.5f);
    CHECK_NEAR(exact.simulated_time(), 0.5, 1e-9, "step_exact runs one explicit step");
}

void test_scene_transform_sync() {
    m3_scene* scene = m3_scene_create();
    CHECK(scene != nullptr, "scene created");
    m3_node* node = m3_scene_add_node(scene, "falling");
    m3_node_set_transform(node, M3_VEC3(1.0f, 4.0f, 2.0f), M3_QUAT_IDENTITY,
                          M3_VEC3(2.0f, 2.0f, 2.0f));

    PhysicsWorld world;
    BodyDesc desc = dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(1.0f, 4.0f, 2.0f), 1.0f);
    myx::RigidBody* body = world.create_body(desc);
    myx::bind_body_to_node(*body, node);
    CHECK(myx::body_node(*body) == node, "body bound to node");

    step_for(world, 30);
    CHECK(myx::sync_scene_transforms(world) == 1, "one bound node synchronized");

    m3_vec3 position;
    m3_quat rotation;
    m3_vec3 scale;
    m3_node_get_transform(node, &position, &rotation, &scale);
    CHECK_NEAR(position.y, body->position().y, 1e-6, "node position synced from body");
    CHECK_NEAR(scale.x, 2.0f, 1e-6, "node scale preserved by synchronization");
    CHECK(position.y < 4.0f, "synced node fell with the body");

    /* Unbound bodies do not error during synchronization. */
    myx::RigidBody* free_body = world.create_body(desc);
    (void)free_body;
    CHECK(myx::sync_scene_transforms(world) == 1, "unbound bodies are skipped");

    m3_scene_destroy(scene);
}

/* ---------------- ropes ---------------- */

void test_rope_slack() {
    PhysicsWorld world; /* gravity applies to both bodies equally */
    BodyDesc a = dynamic_sphere(0.25f, M3_VEC3(0.0f, 5.0f, 0.0f), 1.0f);
    BodyDesc b = dynamic_sphere(0.25f, M3_VEC3(1.0f, 5.0f, 0.0f), 1.0f);
    myx::RigidBody* body_a = world.create_body(a);
    myx::RigidBody* body_b = world.create_body(b);

    RopeDesc rope_desc;
    rope_desc.body_a = body_a;
    rope_desc.body_b = body_b;
    rope_desc.length = 3.0f;
    rope_desc.iterations = 8;
    myx::Rope* rope = world.create_rope(rope_desc);
    CHECK(rope != nullptr, "rope created");
    CHECK(!rope->taut(), "rope is slack when endpoints are closer than its length");
    CHECK_NEAR(rope->current_length(), 1.0f, 1e-5, "slack rope reports its endpoint distance");

    const m3_vec3 a_start = body_a->position();
    const m3_vec3 b_start = body_b->position();
    step_for(world, 120);

    /* A slack rope exerts no constraint: both bodies fall exactly like free
     * bodies and keep their distance. */
    CHECK_NEAR(body_a->position().y, a_start.y - 9.81f * (1.0f / 3600.0f) * (120.0f * 121.0f / 2.0f),
               0.02, "slack rope does not hold body A");
    CHECK_NEAR(m3_vec3_len(m3_vec3_sub(body_b->position(), body_a->position())), 1.0f, 0.01,
               "slack rope keeps endpoints at their own distance");
    CHECK_NEAR(body_b->position().y - b_start.y, body_a->position().y - a_start.y, 0.01,
               "slack rope does not pull either body");
    CHECK(!rope->taut(), "rope stays slack while falling free");
}

void test_rope_max_distance() {
    PhysicsWorld world;
    world.set_gravity(M3_VEC3(0.0f, 0.0f, 0.0f));
    myx::RigidBody* body_a = world.create_body(dynamic_sphere(0.25f, M3_VEC3(-2.5f, 0.0f, 0.0f), 1.0f));
    myx::RigidBody* body_b = world.create_body(dynamic_sphere(0.25f, M3_VEC3(2.5f, 0.0f, 0.0f), 1.0f));

    RopeDesc rope_desc;
    rope_desc.body_a = body_a;
    rope_desc.body_b = body_b;
    rope_desc.length = 3.0f;
    rope_desc.stiffness = 1.0f;
    rope_desc.damping = 0.2f;
    rope_desc.iterations = 8;
    myx::Rope* rope = world.create_rope(rope_desc);

    step_for(world, 30);
    CHECK(rope->taut(), "over-stretched rope is taut");
    const float distance = m3_vec3_len(m3_vec3_sub(body_b->position(), body_a->position()));
    CHECK(distance <= 3.0f + 0.02f, "rope enforces its maximum length");
    CHECK(distance >= 3.0f - 0.35f, "rope pulls together without collapsing");

    /* A rope never pushes endpoints apart when they are inside the length. */
    body_a->set_position(M3_VEC3(-1.0f, 0.0f, 0.0f));
    body_b->set_position(M3_VEC3(1.0f, 0.0f, 0.0f));
    body_a->set_linear_velocity(M3_VEC3(0.0f, 0.0f, 0.0f));
    body_b->set_linear_velocity(M3_VEC3(0.0f, 0.0f, 0.0f));
    step_for(world, 30);
    CHECK_NEAR(m3_vec3_len(m3_vec3_sub(body_b->position(), body_a->position())), 2.0f, 0.01,
               "slack rope leaves inside-length endpoints untouched");
    CHECK_NEAR(body_a->position().x, -1.0f, 0.01, "slack rope does not move body A");
    CHECK_NEAR(body_b->position().x, 1.0f, 0.01, "slack rope does not move body B");

    /* Pulling the endpoints apart with velocity is resisted. */
    body_a->set_position(M3_VEC3(-1.0f, 0.0f, 0.0f));
    body_b->set_position(M3_VEC3(1.0f, 0.0f, 0.0f));
    body_a->set_linear_velocity(M3_VEC3(-6.0f, 0.0f, 0.0f));
    body_b->set_linear_velocity(M3_VEC3(6.0f, 0.0f, 0.0f));
    step_for(world, 60);
    CHECK(m3_vec3_len(m3_vec3_sub(body_b->position(), body_a->position())) <= 3.05f,
          "separating velocities are clamped to the rope length");
}

void test_rope_static_to_dynamic() {
    PhysicsWorld world;
    myx::RigidBody* bob = world.create_body(dynamic_sphere(0.25f, M3_VEC3(0.0f, 2.0f, 0.0f), 1.0f));

    RopeDesc rope_desc; /* body_a null => static world anchor */
    rope_desc.body_a = nullptr;
    rope_desc.anchor_a = M3_VEC3(0.0f, 5.0f, 0.0f);
    rope_desc.body_b = bob;
    rope_desc.length = 2.0f;
    rope_desc.iterations = 8;
    myx::Rope* rope = world.create_rope(rope_desc);
    CHECK(rope != nullptr, "static-to-dynamic rope created");

    step_for(world, 300); /* 5 s */
    const float dist = rope->current_length();
    CHECK(dist <= 2.0f + 0.05f, "hanging bob stays within the rope length");
    CHECK(dist >= 2.0f - 0.3f, "hanging bob hangs from the anchor");
    CHECK(std::fabs(bob->position().x) < 0.2f && std::fabs(bob->position().z) < 0.2f,
          "hanging bob stays below the anchor");

    /* A slack static rope does not affect a body inside the radius. */
    PhysicsWorld slack_world;
    myx::RigidBody* free_bob = slack_world.create_body(
        dynamic_sphere(0.25f, M3_VEC3(0.0f, 4.5f, 0.0f), 1.0f));
    RopeDesc slack_desc;
    slack_desc.anchor_a = M3_VEC3(0.0f, 5.0f, 0.0f);
    slack_desc.body_b = free_bob;
    slack_desc.length = 2.0f;
    myx::Rope* slack_rope = slack_world.create_rope(slack_desc);
    CHECK(!slack_rope->taut(), "static rope starts slack");
    step_for(slack_world, 30);
    CHECK_NEAR(free_bob->linear_velocity().y, -9.81f * 0.5f, 0.05,
               "slack static rope leaves the body in free fall");
}

/* Endpoint maximum-distance enforcement with intermediate segments, plus the
 * axial damping behaviour of a swinging rope. */
void test_rope_segmented_max_distance() {
    PhysicsWorld world;
    myx::RigidBody* anchor = world.create_body(
        dynamic_sphere(0.2f, M3_VEC3(0.0f, 6.0f, 0.0f), 0.0f)); /* static */
    myx::RigidBody* bob = world.create_body(
        dynamic_sphere(0.25f, M3_VEC3(3.0f, 6.0f, 0.0f), 1.0f));

    RopeDesc desc;
    desc.body_a = anchor;
    desc.body_b = bob;
    desc.length = 2.0f;
    desc.segments = 6;
    desc.iterations = 6;
    desc.damping = 0.0f;
    myx::Rope* rope = world.create_rope(desc);

    float max_distance = 0.0f;
    bool finite = true;
    for (int i = 0; i < 900; ++i) { /* 15 s: several full swings */
        world.step_fixed();
        const float dist = rope->current_length();
        if (!std::isfinite(dist)) { finite = false; break; }
        if (dist > max_distance) max_distance = dist;
    }
    CHECK(finite, "segmented rope stays finite while swinging");
    CHECK(max_distance <= 2.0f + 1e-3f,
          "segmented rope never exceeds its maximum length");
    CHECK(max_distance >= 2.0f - 0.05f,
          "segmented rope actually reaches its maximum length");
    CHECK(rope->point_at(0).y == anchor->position().y,
          "first rope point follows anchor A");

    /* Damping bleeds swing energy: the damped bob moves slower than the
     * undamped one after the same amount of time. */
    auto swing_speed = [](float damping) {
        PhysicsWorld w;
        myx::RigidBody* ball = w.create_body(dynamic_sphere(0.25f, M3_VEC3(2.0f, 6.0f, 0.0f), 1.0f));
        RopeDesc d;
        d.body_a = nullptr;
        d.anchor_a = M3_VEC3(0.0f, 6.0f, 0.0f);
        d.body_b = ball;
        d.length = 2.0f;
        d.iterations = 8;
        d.damping = damping;
        w.create_rope(d);
        step_for(w, 240); /* 4 s */
        return ball->speed();
    };
    const float undamped = swing_speed(0.0f);
    const float damped = swing_speed(0.6f);
    CHECK(undamped > 0.5f, "undamped rope keeps swinging");
    CHECK(damped < undamped, "rope damping removes swing energy");
}

void test_rope_two_dynamic_bodies() {
    PhysicsWorld world;
    myx::RigidBody* a = world.create_body(dynamic_sphere(0.25f, M3_VEC3(-1.5f, 3.0f, 0.0f), 1.0f));
    myx::RigidBody* b = world.create_body(dynamic_sphere(0.25f, M3_VEC3(1.5f, 3.0f, 0.0f), 2.0f));

    RopeDesc desc;
    desc.body_a = a;
    desc.body_b = b;
    desc.length = 3.0f;
    myx::Rope* rope = world.create_rope(desc);

    for (int i = 0; i < 600; ++i) {
        world.step_fixed();
        const float dist = rope->current_length();
        if (dist > 3.0f + 0.1f) {
            CHECK(false, "two-body rope exceeded its length during simulation");
            break;
        }
    }
    CHECK_NEAR(rope->current_length(), 3.0f, 0.05, "two-body rope settles at its length");
    /* With no external anchor both endpoints free-fall together: the constraint
     * keeps them apart at the maximum length and they remain level. */
    CHECK_NEAR(a->position().y, b->position().y, 0.05, "two-body rope endpoints fall together");
    CHECK(a->position().y < 3.0f, "gravity acts on both connected bodies");
    CHECK(std::isfinite(a->position().x) && std::isfinite(b->position().y),
          "two-body rope stays numerically stable");
}

void test_rope_stability_and_segments() {
    PhysicsWorld world;
    myx::RigidBody* anchor_body = world.create_body(
        dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 8.0f, 0.0f), 0.0f)); /* static */
    myx::RigidBody* load = world.create_body(dynamic_sphere(0.3f, M3_VEC3(0.0f, 3.0f, 0.0f), 2.0f));

    RopeDesc desc;
    desc.body_a = anchor_body;
    desc.body_b = load;
    desc.length = 4.0f;
    desc.iterations = 12;
    desc.damping = 0.4f;
    myx::Rope* rope = world.create_rope(desc);

    bool stable = true;
    float max_length = 0.0f;
    float max_speed = 0.0f;
    for (int i = 0; i < 1200; ++i) { /* 20 s of simulation */
        world.step_fixed();
        const float dist = rope->current_length();
        const float speed = load->speed();
        if (!std::isfinite(dist) || !std::isfinite(speed)) { stable = false; break; }
        if (dist > max_length) max_length = dist;
        if (speed > max_speed) max_speed = speed;
    }
    CHECK(stable, "rope simulation is numerically stable over 1200 steps");
    CHECK(max_length <= 4.0f + 0.1f, "rope never meaningfully exceeds its length");
    CHECK(max_speed < 25.0f, "rope does not produce runaway velocities");

    /* Intermediate segments still behave as a maximum-distance rope. */
    PhysicsWorld segmented;
    segmented.set_gravity(M3_VEC3(0.0f, 0.0f, 0.0f));
    myx::RigidBody* sa = segmented.create_body(dynamic_sphere(0.2f, M3_VEC3(-1.0f, 0.0f, 0.0f), 1.0f));
    myx::RigidBody* sb = segmented.create_body(dynamic_sphere(0.2f, M3_VEC3(1.0f, 0.0f, 0.0f), 1.0f));
    RopeDesc seg_desc;
    seg_desc.body_a = sa;
    seg_desc.body_b = sb;
    seg_desc.length = 2.0f;
    seg_desc.segments = 4;
    seg_desc.iterations = 10;
    myx::Rope* segmented_rope = segmented.create_rope(seg_desc);
    CHECK(segmented_rope->point_count() == 5, "segmented rope exposes its chain points");
    const m3_vec3 middle = segmented_rope->point_at(2);
    CHECK_NEAR(middle.x, 0.0f, 0.05, "intermediate rope point starts on the chain");

    step_for(segmented, 30);
    CHECK(segmented_rope->current_length() <= 2.05f, "segmented rope keeps its length");
    const m3_vec3 mid_after = segmented_rope->point_at(2);
    CHECK(std::isfinite(mid_after.y), "segmented rope points stay finite");

    /* Length / iteration / damping setters. */
    rope->set_length(2.0f);
    CHECK_NEAR(rope->length(), 2.0f, 1e-6, "rope length setter");
    rope->set_iterations(4);
    CHECK(rope->iterations() == 4, "rope iteration setter");
    rope->set_damping(0.5f);
    CHECK_NEAR(rope->damping(), 0.5f, 1e-6, "rope damping setter");
    rope->set_stiffness(0.5f);
    CHECK_NEAR(rope->stiffness(), 0.5f, 1e-6, "rope stiffness setter");

    /* Destroying a body removes its rope instead of leaving a dangling one. */
    const size_t before = world.rope_count();
    world.destroy_body(load);
    CHECK(world.rope_count() == before - 1, "destroying a body destroys its ropes");
}

void test_world_bookkeeping() {
    PhysicsWorld world;
    CHECK(world.body_count() == 0, "world starts empty");
    myx::RigidBody* body = world.create_body(dynamic_box(0.5f, 0.5f, 0.5f,
                                                        M3_VEC3(0.0f, 0.0f, 0.0f), 1.0f));
    CHECK(world.body_count() == 1, "body counted");
    CHECK(world.body_at(0) == body, "body_at returns the body");

    /* Ropes reject bodies from another world. */
    PhysicsWorld other;
    myx::RigidBody* stranger = other.create_body(dynamic_box(0.5f, 0.5f, 0.5f,
                                                             M3_VEC3(0.0f, 0.0f, 0.0f), 1.0f));
    RopeDesc desc;
    desc.body_a = body;
    desc.body_b = stranger;
    desc.length = 1.0f;
    CHECK(world.create_rope(desc) == nullptr, "rope rejects a foreign body");

    /* Static bodies ignore velocity assignments entirely (they have none). */
    myx::RigidBody* static_body = world.create_body(
        dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 3.0f, 0.0f), 0.0f));
    static_body->set_linear_velocity(M3_VEC3(5.0f, 0.0f, 0.0f));
    static_body->set_angular_velocity(M3_VEC3(0.0f, 5.0f, 0.0f));
    CHECK_NEAR(m3_vec3_len(static_body->point_velocity(static_body->position())), 0.0f, 1e-9,
               "static bodies have no velocity");
    /* Turning kinematic off on a body that was never kinematic is a no-op. */
    static_body->set_kinematic(false);
    CHECK(static_body->is_static(), "set_kinematic(false) leaves static bodies static");

    /* Mass transitions. */
    myx::RigidBody* mutable_body = world.create_body(
        dynamic_box(0.5f, 0.5f, 0.5f, M3_VEC3(0.0f, 1.0f, 0.0f), 4.0f));
    mutable_body->set_static(true);
    CHECK(mutable_body->is_static() && mutable_body->inverse_mass() == 0.0f,
          "set_static makes a body immovable");
    mutable_body->set_static(false);
    CHECK(mutable_body->is_dynamic() && std::fabs(mutable_body->inverse_mass() - 0.25f) < 1e-6,
          "set_static(false) restores dynamic mass");
    mutable_body->set_mass(0.0f);
    CHECK(mutable_body->is_static(), "set_mass(0) makes a body static");
    mutable_body->set_mass(2.0f);
    CHECK_NEAR(mutable_body->inverse_mass(), 0.5f, 1e-6, "set_mass restores inverse mass");

    world.destroy_body(body);
    CHECK(world.body_count() == 2, "destroy_body removes one body");
    world.clear();
    CHECK(world.body_count() == 0 && world.rope_count() == 0, "clear empties the world");
    CHECK_NEAR(world.accumulator(), 0.0, 1e-12, "clear resets the accumulator");
}

} /* namespace */

int main() {
    test_gravity();
    test_angular_integration_matches_analytic_rotation();
    test_forces_and_impulses();
    test_static_collision();
    test_dynamic_collision();
    test_restitution_and_friction();
    test_kinematic();
    test_fixed_timestep_and_frame_rates();
    test_scene_transform_sync();
    test_rope_slack();
    test_rope_max_distance();
    test_rope_static_to_dynamic();
    test_rope_segmented_max_distance();
    test_rope_two_dynamic_bodies();
    test_rope_stability_and_segments();
    test_world_bookkeeping();

    if (g_failures == 0) {
        std::printf("\nphysics: all checks passed\n");
        return 0;
    }
    std::printf("\nphysics: %d check(s) failed\n", g_failures);
    return 1;
}
