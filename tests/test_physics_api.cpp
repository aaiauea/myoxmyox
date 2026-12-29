/* SPDX-License-Identifier: GPL-3.0-only */
/* test_physics_api.cpp - physics, ropes and raycasting through the Game API.
 *
 * Exercises the append-only Game API tail exactly as a game would: rigidbody
 * creation and property access, forces/impulses/torques, fixed-timestep
 * stepping, rigidbody -> scene-node transform synchronization (verified by
 * raycasting the moved geometry), ropes, and scene raycasting (nearest and
 * all-hits) - while confirming the pre-existing API and renderer still work.
 */
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "myx_runtime.h"
#include "myx_game_api.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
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

/* Game API tail availability: older runtimes simply have a smaller table. */
bool has_physics_tail(const myx_game_api* api) {
    return api && api->struct_size >= offsetof(myx_game_api, world_raycast_all) +
                                         sizeof(api->world_raycast_all);
}

myx_ray make_ray(float ox, float oy, float oz, float dx, float dy, float dz,
                 float max_distance) {
    myx_ray ray;
    std::memset(&ray, 0, sizeof(ray));
    ray.struct_size = sizeof(ray);
    ray.origin[0] = ox; ray.origin[1] = oy; ray.origin[2] = oz;
    ray.direction[0] = dx; ray.direction[1] = dy; ray.direction[2] = dz;
    ray.max_distance = max_distance;
    return ray;
}

myx_raycast_hit make_hit() {
    myx_raycast_hit hit;
    std::memset(&hit, 0, sizeof(hit));
    hit.struct_size = sizeof(hit);
    return hit;
}

void test_physics_game_api() {
    myx_runtime* rt = myx_runtime_create("/tmp/myx-physics-api-saves", "/tmp/myx-physics-api-chars");
    CHECK(rt != nullptr, "runtime created");
    if (!rt) return;
    myx_runtime_load_active_character(rt);
    const myx_game_api* api = myx_runtime_api(rt);
    CHECK(api != nullptr, "game api available");
    if (!api) return;
    CHECK(has_physics_tail(api), "game api exposes the physics/raycast tail");
    CHECK(api->body_create_box && api->body_create_sphere && api->physics_step &&
              api->physics_create_rope && api->world_raycast && api->world_raycast_all,
          "physics tail functions are populated");

    myx_world* world = api->world_create();
    CHECK(world != nullptr, "world created");
    api->camera_perspective(55.0f, 1.0f, 0.1f, 100.0f);
    api->camera_look_at(0.0f, 4.0f, 8.0f, 0.0f, 0.5f, 0.0f, 0.0f, 1.0f, 0.0f);

    /* ---- ground and a falling sphere ---- */
    myx_node floor_node = api->world_add_node(world, "floor");
    myx_mesh floor_mesh = api->mesh_box(12.0f, 1.0f, 12.0f); /* top face at y = +0.5 */
    myx_material mat = api->material_create(0.4f, 0.6f, 0.4f, 1);
    api->node_set_mesh(floor_node, floor_mesh);
    api->node_set_material(floor_node, mat);
    myx_body floor = api->body_create_box(world, floor_node, 6.0f, 0.5f, 6.0f, 0.0f);
    CHECK(floor != nullptr, "static floor body created from a node");

    myx_node ball_node = api->world_add_node(world, "ball");
    myx_mesh ball_mesh = api->mesh_cube(1.0f); /* visual only; shape is the sphere */
    api->node_set_mesh(ball_node, ball_mesh);
    api->node_set_material(ball_node, api->material_create(0.9f, 0.4f, 0.2f, 1));
    myx_body ball = api->body_create_sphere(world, ball_node, 0.5f, 1.0f);
    CHECK(ball != nullptr, "dynamic sphere body created from a node");
    api->body_set_position(ball, 0.0f, 4.0f, 0.0f);
    api->body_set_damping(ball, 0.1f, 0.1f);

    /* ---- fixed timestep accumulation (first step on a fresh world) ---- */
    const int substeps = api->physics_step(world, 1.0f / 30.0f);
    CHECK(substeps == 2, "physics_step runs two 1/60 substeps for a 1/30 frame");
    CHECK(api->physics_step(world, 0.0f) == 0, "physics_step with a zero delta does nothing");

    /* Static bodies reject forces and stay put. */
    api->body_apply_impulse(floor, 0.0f, 100.0f, 0.0f);
    api->body_set_linear_velocity(floor, 0.0f, 5.0f, 0.0f);
    float floor_pos[3] = {1, 1, 1};
    for (int i = 0; i < 10; ++i) api->physics_step(world, 1.0f / 60.0f);
    api->body_get_position(floor, floor_pos);
    CHECK_NEAR(floor_pos[1], 0.0f, 1e-6, "static body ignores impulses and never moves");

    /* Simulate two seconds: the sphere settles on the floor. */
    for (int i = 0; i < 120; ++i) api->physics_step(world, 1.0f / 60.0f);
    float ball_pos[3];
    api->body_get_position(ball, ball_pos);
    CHECK_NEAR(ball_pos[1], 1.0f, 0.06, "sphere rests one radius above the floor top");
    float ball_vel[3];
    api->body_get_linear_velocity(ball, ball_vel);
    CHECK(std::fabs(ball_vel[1]) < 0.2f, "resting sphere has no residual velocity");

    /* ---- transform synchronization verified by raycasting ---- */
    myx_ray down = make_ray(0.0f, 6.0f, 0.0f, 0.0f, -1.0f, 0.0f, 0.0f);
    myx_raycast_hit hit = make_hit();
    CHECK(api->world_raycast(world, &down, &hit) == 1, "downward raycast hits the sphere");
    CHECK(hit.object == ball_node, "raycast reports the sphere's scene node");
    CHECK_NEAR(hit.distance, 6.0f - (ball_pos[1] + 0.5f), 0.08,
               "raycast sees the physics-synchronized node transform");
    CHECK(hit.triangle_index >= 0, "mesh hit reports a triangle index");
    CHECK_NEAR(std::sqrt(hit.normal[0] * hit.normal[0] + hit.normal[1] * hit.normal[1] +
                         hit.normal[2] * hit.normal[2]),
               1.0f, 1e-5, "hit normal is unit length");

    /* A ray beyond the scene misses and clears the result. */
    myx_ray sideways = make_ray(0.0f, 6.0f, 0.0f, 1.0f, 0.0f, 0.0f, 2.0f);
    hit = make_hit();
    CHECK(api->world_raycast(world, &sideways, &hit) == 0, "raycast miss returns 0");
    CHECK(hit.object == nullptr, "raycast miss clears the object handle");

    /* Floor-only: the floor is a static mesh *with* a body, but nodes without
     * bodies (the sphere's visual cube) are equally raycastable. */
    myx_ray to_floor = make_ray(5.0f, 6.0f, 5.0f, 0.0f, -1.0f, 0.0f, 0.0f);
    hit = make_hit();
    CHECK(api->world_raycast(world, &to_floor, &hit) == 1, "raycast hits the static floor");
    CHECK(hit.object == floor_node, "floor raycast reports the floor node");
    CHECK_NEAR(hit.distance, 5.5f, 0.06, "floor raycast distance is the top face");

    /* All-hits: two blocks along a clear ray line (above the floor surface and
     * above the resting sphere) must both be reported, nearest first. */
    myx_node block_node = api->world_add_node(world, "block");
    api->node_set_mesh(block_node, api->mesh_box(1.0f, 1.0f, 1.0f));
    api->node_set_material(block_node, api->material_create(0.2f, 0.3f, 0.8f, 0));
    api->node_set_transform(block_node, 3.0f, 2.0f, 0.0f, 0, 0, 0, 1, 1, 1, 1);
    myx_node near_block_node = api->world_add_node(world, "near_block");
    api->node_set_mesh(near_block_node, api->mesh_box(1.0f, 1.0f, 1.0f));
    api->node_set_material(near_block_node, api->material_create(0.8f, 0.3f, 0.2f, 0));
    api->node_set_transform(near_block_node, -3.0f, 2.0f, 0.0f, 0, 0, 0, 1, 1, 1, 1);
    myx_ray across = make_ray(-6.0f, 2.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f);
    myx_raycast_hit hits[4];
    for (auto& h : hits) h = make_hit();
    const int written = api->world_raycast_all(world, &across, hits, 4);
    CHECK(written >= 2, "all-hits raycast returns several objects");
    CHECK(hits[0].distance <= hits[1].distance, "all-hits results are nearest first");
    CHECK(hits[0].object == near_block_node, "all-hits nearest object is the near block");
    CHECK(hits[1].object == block_node, "all-hits lists the farther block second");
    CHECK(api->world_raycast_all(world, &across, hits, 1) == 1, "all-hits honours max_hits");

    /* ---- impulses, forces, torque ---- */
    api->body_apply_impulse(ball, 0.0f, 6.0f, 0.0f);
    api->physics_step(world, 1.0f / 60.0f);
    api->body_get_linear_velocity(ball, ball_vel);
    CHECK(ball_vel[1] > 4.0f, "apply_impulse increases velocity");
    api->body_get_position(ball, ball_pos);
    CHECK(ball_pos[1] > 1.0f, "impulse lifts the sphere off the floor");

    /* Forces accumulate for exactly one fixed step. A weightless free body
     * isolates that behaviour from ground contact. */
    myx_body probe = api->body_create_box(world, nullptr, 0.25f, 0.25f, 0.25f, 2.0f);
    CHECK(probe != nullptr, "headless (node-less) body can be created");
    api->body_set_gravity_scale(probe, 0.0f);
    api->body_set_position(probe, -6.0f, 3.0f, 0.0f);
    api->body_apply_force(probe, 0.0f, 4.0f, 0.0f);
    api->physics_step(world, 1.0f / 60.0f);
    api->body_get_linear_velocity(probe, ball_vel);
    CHECK_NEAR(ball_vel[1], 4.0f / 2.0f / 60.0f, 1e-5, "apply_force accelerates the body");
    const float after_force = ball_vel[1];
    api->physics_step(world, 1.0f / 60.0f);
    api->body_get_linear_velocity(probe, ball_vel);
    CHECK_NEAR(ball_vel[1], after_force, 1e-6, "forces are not re-applied on the next step");

    /* Torque spins a free box. */
    myx_node spinner_node = api->world_add_node(world, "spinner");
    api->node_set_mesh(spinner_node, api->mesh_box(1.0f, 1.0f, 1.0f));
    api->node_set_material(spinner_node, mat);
    myx_body spinner = api->body_create_box(world, spinner_node, 0.5f, 0.5f, 0.5f, 1.0f);
    api->body_set_gravity_scale(spinner, 0.0f);
    api->body_set_position(spinner, 6.0f, 5.0f, 0.0f);
    api->body_apply_torque(spinner, 0.0f, 2.0f, 0.0f);
    api->body_set_angular_velocity(spinner, 0.0f, 0.0f, 0.0f);
    for (int i = 0; i < 30; ++i) api->physics_step(world, 1.0f / 60.0f);
    float spinner_rot[4];
    api->body_get_rotation(spinner, spinner_rot);
    CHECK(std::fabs(spinner_rot[1]) > 1e-4f && std::fabs(spinner_rot[3]) < 1.0f,
          "apply_torque changes the body rotation");

    /* Kinematic bodies follow game-driven velocity, unaffected by gravity. */
    myx_node kinematic_node = api->world_add_node(world, "lift");
    api->node_set_mesh(kinematic_node, api->mesh_box(2.0f, 0.2f, 2.0f));
    api->node_set_material(kinematic_node, mat);
    myx_body lift = api->body_create_box(world, kinematic_node, 1.0f, 0.1f, 1.0f, 0.0f);
    CHECK(lift != nullptr, "kinematic body created");
    api->body_set_kinematic(lift, 1);
    api->body_set_position(lift, 0.0f, 2.0f, 0.0f);
    api->body_set_linear_velocity(lift, 1.0f, 0.0f, 0.0f);
    for (int i = 0; i < 60; ++i) api->physics_step(world, 1.0f / 60.0f);
    float lift_pos[3];
    api->body_get_position(lift, lift_pos);
    CHECK_NEAR(lift_pos[0], 1.0f, 0.05, "kinematic body moved with its velocity");
    CHECK_NEAR(lift_pos[1], 2.0f, 0.01, "kinematic body ignores gravity");

    /* Turning static / dynamic / mass changes still work. */
    myx_node toggle_node = api->world_add_node(world, "toggle");
    api->node_set_mesh(toggle_node, api->mesh_box(0.5f, 0.5f, 0.5f));
    api->node_set_material(toggle_node, mat);
    myx_body toggle = api->body_create_box(world, toggle_node, 0.25f, 0.25f, 0.25f, 1.0f);
    api->body_set_position(toggle, 8.0f, 4.0f, 0.0f);
    api->body_set_static(toggle, 1);
    for (int i = 0; i < 60; ++i) api->physics_step(world, 1.0f / 60.0f);
    api->body_get_position(toggle, ball_pos);
    CHECK_NEAR(ball_pos[1], 4.0f, 1e-5, "body_set_static freezes a body");
    api->body_set_static(toggle, 0);
    api->body_set_mass(toggle, 2.0f);
    api->body_set_restitution(toggle, 0.5f);
    api->body_set_friction(toggle, 0.25f);
    for (int i = 0; i < 30; ++i) api->physics_step(world, 1.0f / 60.0f);
    api->body_get_position(toggle, ball_pos);
    CHECK(ball_pos[1] < 4.0f, "body_set_static(0) makes the body fall again");

    /* ---- ropes ---- */
    myx_node bob_node_a = api->world_add_node(world, "bob_a");
    api->node_set_mesh(bob_node_a, api->mesh_cube(0.4f));
    api->node_set_material(bob_node_a, mat);
    myx_body bob_a = api->body_create_sphere(world, bob_node_a, 0.2f, 1.0f);
    api->body_set_position(bob_a, -0.5f, 7.0f, 0.0f);

    myx_node bob_node_b = api->world_add_node(world, "bob_b");
    api->node_set_mesh(bob_node_b, api->mesh_cube(0.4f));
    api->node_set_material(bob_node_b, mat);
    myx_body bob_b = api->body_create_sphere(world, bob_node_b, 0.2f, 1.0f);
    api->body_set_position(bob_b, 4.5f, 7.0f, 0.0f);

    const float anchor_origin[3] = {0.0f, 0.0f, 0.0f};
    myx_rope rope = api->physics_create_rope(world, bob_a, bob_b, anchor_origin, anchor_origin,
                                             2.5f, 8, 1);
    CHECK(rope != nullptr, "rope created through the game api");
    CHECK(api->rope_is_taut(rope) == 1, "rope over its length is taut");
    for (int i = 0; i < 120; ++i) api->physics_step(world, 1.0f / 60.0f);
    float pa[3], pb[3];
    api->body_get_position(bob_a, pa);
    api->body_get_position(bob_b, pb);
    const float dist = std::sqrt((pb[0] - pa[0]) * (pb[0] - pa[0]) +
                                 (pb[1] - pa[1]) * (pb[1] - pa[1]) +
                                 (pb[2] - pa[2]) * (pb[2] - pa[2]));
    CHECK(dist <= 2.55f, "rope enforces its maximum length through the game api");
    /* A rope is not a rod: once the endpoints are inside the length it is
     * slack and stops influencing them, so they may end up closer together. */
    CHECK(api->rope_is_taut(rope) == (dist >= 2.5f ? 1 : 0),
          "slack rope reports its taut state honestly");

    api->rope_set_length(rope, 5.0f);
    api->rope_set_iterations(rope, 4);
    api->rope_set_damping(rope, 0.2f);
    api->rope_set_stiffness(rope, 0.8f);
    for (int i = 0; i < 60; ++i) api->physics_step(world, 1.0f / 60.0f);
    api->body_get_position(bob_a, pa);
    api->body_get_position(bob_b, pb);
    const float looser = std::sqrt((pb[0] - pa[0]) * (pb[0] - pa[0]) +
                                   (pb[1] - pa[1]) * (pb[1] - pa[1]) +
                                   (pb[2] - pa[2]) * (pb[2] - pa[2]));
    CHECK(looser <= 5.05f, "rope length setter relaxes the constraint");

    /* A rope to a static point, then rope_destroy. */
    myx_rope anchored = api->physics_create_rope(world, nullptr, bob_a, nullptr, nullptr,
                                                 3.0f, 8, 1);
    CHECK(anchored != nullptr, "rope with a static end created");
    api->rope_destroy(anchored);

    /* Destroying a body removes its ropes safely; stepping still works. */
    api->body_destroy(bob_b);
    api->physics_step(world, 1.0f / 60.0f);
    CHECK(true, "destroying a roped body is safe");

    /* ---- gravity configuration ---- */
    api->physics_set_gravity(world, 0.0f, 0.0f, 0.0f);
    api->body_set_position(ball, 0.0f, 3.0f, 0.0f);
    api->body_set_linear_velocity(ball, 0.0f, 0.0f, 0.0f);
    for (int i = 0; i < 30; ++i) api->physics_step(world, 1.0f / 60.0f);
    api->body_get_position(ball, ball_pos);
    CHECK_NEAR(ball_pos[1], 3.0f, 1e-4, "physics_set_gravity(0) disables gravity");
    api->physics_set_gravity(world, 0.0f, -9.81f, 0.0f);
    api->physics_set_fixed_timestep(world, 1.0f / 120.0f, 8);
    CHECK(api->physics_step(world, 1.0f / 30.0f) == 4, "fixed timestep reconfiguration applies");

    /* ---- pre-existing API still works alongside physics ---- */
    const myx_character* character = api->get_active_character();
    CHECK(character != nullptr, "active character still available");
    if (character) {
        myx_node model = api->build_character_model(world, character, 1.8f);
        CHECK(model != nullptr, "character model still builds");
    }
    CHECK(api->lighting_add_point(world, 0.0f, 6.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f, 0.0f, 0.0f) == 0,
          "lighting API still works");
    CHECK(api->present() >= 0, "present() renders the world with physics bodies");

    const int w = myx_runtime_width(rt), h = myx_runtime_height(rt);
    CHECK(w > 0 && h > 0, "render target size available");
    std::vector<uint8_t> pixels((size_t)w * h * 4);
    CHECK(myx_runtime_read_pixels(rt, pixels.data(), w, h) == 0, "framebuffer readback works");
    bool non_clear = false;
    for (int y = 0; y < h && !non_clear; ++y)
        for (int x = 0; x < w; ++x) {
            const uint8_t* px = &pixels[((size_t)y * w + x) * 4];
            if (px[0] || px[1] || px[2]) { non_clear = true; break; }
        }
    CHECK(non_clear, "rendered frame contains the scene geometry");

    char* diagnostics = myx_runtime_diagnostics(rt);
    CHECK(diagnostics && std::strstr(diagnostics, "physics") != nullptr,
          "diagnostics advertise the physics systems");
    std::free(diagnostics);

    /* Recreating the world tears physics down cleanly and starts fresh. */
    myx_world* fresh = api->world_create();
    CHECK(fresh != nullptr, "world recreated after physics use");
    myx_node fresh_node = api->world_add_node(fresh, "fresh");
    api->node_set_mesh(fresh_node, api->mesh_cube(1.0f));
    api->node_set_material(fresh_node, api->material_create(0.5f, 0.5f, 0.5f, 1));
    myx_ray fresh_ray = make_ray(0.0f, 0.0f, 4.0f, 0.0f, 0.0f, -1.0f, 0.0f);
    myx_raycast_hit fresh_hit = make_hit();
    CHECK(api->world_raycast(fresh, &fresh_ray, &fresh_hit) == 1,
          "raycast works in the recreated world");
    CHECK(fresh_hit.object == fresh_node, "recreated world hits only its own nodes");
    CHECK(api->physics_step(fresh, 1.0f / 60.0f) == 0, "body-less world steps without substeps");

    myx_runtime_destroy(rt);
    std::printf("\nphysics_api: done\n");
}

} /* namespace */

int main() {
    test_physics_game_api();
    if (g_failures == 0) {
        std::printf("physics_api: all checks passed\n");
        return 0;
    }
    std::printf("physics_api: %d check(s) failed\n", g_failures);
    return 1;
}
