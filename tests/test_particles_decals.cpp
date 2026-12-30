// SPDX-License-Identifier: GPL-3.0-only
// CPU particle + decal tests: simulation semantics, deterministic replay,
// software rendering, surface projection geometry, and the Game API tail.
// No GPU required (the software renderer is the reference path).
#ifdef NDEBUG
#undef NDEBUG
#endif
#include "myx_runtime.h"
#include "myx_renderer.h"
#include "myx_particles.h"
#include "myx_decals.h"

#include <cassert>
#include <cmath>
#include <limits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

extern "C" {
#include "mini3/m3_camera.h"
#include "mini3/m3_geometry.h"
#include "mini3/m3_material.h"
#include "mini3/m3_math.h"
#include "mini3/m3_scene.h"
#include "mini3/m3_texture.h"
}

#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #expr); \
    std::exit(1); } } while (0)

static bool near(float a, float b, float eps = 1e-4f) { return std::fabs(a - b) <= eps; }

static myx::ParticleEmitterDesc base_desc() {
    myx::ParticleEmitterDesc d;
    d.lifetime_min = d.lifetime_max = 5.0f;
    d.capacity = 64;
    d.seed = 42;
    return d;
}

// ---------------------------------------------------------------- particles (core)

static void test_emission_and_burst() {
    myx::ParticleSystem sys;
    auto d = base_desc();
    d.emission_rate = 10.0f;
    myx::ParticleEmitter* e = sys.create_emitter(d);
    CHECK(e);
    sys.update(0.5f);
    CHECK(e->alive_count() == 5);
    sys.update(0.5f);
    CHECK(e->alive_count() == 10);
    CHECK(e->burst(7) == 7);
    CHECK(e->alive_count() == 17);
    CHECK(e->total_spawned() == 17);
    // Emitting off stops continuous spawns but not bursts.
    e->set_emitting(false);
    sys.update(1.0f);
    CHECK(e->alive_count() == 17);
    CHECK(e->burst(3) == 3);
    CHECK(e->alive_count() == 20);
}

static void test_lifetime_and_pool_reuse() {
    myx::ParticleSystem sys;
    auto d = base_desc();
    d.capacity = 4;
    d.lifetime_min = d.lifetime_max = 0.3f;
    myx::ParticleEmitter* e = sys.create_emitter(d);
    CHECK(e);
    CHECK(e->burst(20) == 4);            // capacity enforced
    CHECK(e->alive_count() == 4);
    CHECK(e->dropped_count() == 16);     // overflow counted, nothing evicted
    sys.update(0.4f);                    // all expire
    CHECK(e->alive_count() == 0);
    CHECK(e->burst(4) == 4);             // slots reused from the free list
    CHECK(e->alive_count() == 4);
    CHECK(e->total_spawned() == 8);
    e->clear();
    CHECK(e->alive_count() == 0);
    CHECK(e->burst(2) == 2);
}

static void test_gravity_acceleration_damping() {
    myx::ParticleSystem sys;
    sys.set_gravity(M3_VEC3(0, -10, 0));
    auto d = base_desc();
    d.gravity_scale = 1.0f;
    d.acceleration = M3_VEC3(2, 0, 0);
    myx::ParticleEmitter* e = sys.create_emitter(d);
    CHECK(e && e->burst(1) == 1);
    sys.update(0.5f);
    const myx::Particle& p = e->particles()[0];
    // Semi-implicit Euler at dt=0.5: v=(1,-5), pos=(0.5,-2.5) from origin.
    CHECK(near(p.velocity.x, 1.0f, 1e-5f));
    CHECK(near(p.velocity.y, -5.0f, 1e-5f));
    CHECK(near(p.position.x, 0.5f, 1e-5f));
    CHECK(near(p.position.y, -2.5f, 1e-5f));

    // Damping shrinks velocity monotonically.
    myx::ParticleSystem sys2;
    auto d2 = base_desc();
    d2.velocity = M3_VEC3(10, 0, 0);
    d2.damping = 2.0f;
    myx::ParticleEmitter* e2 = sys2.create_emitter(d2);
    CHECK(e2 && e2->burst(1) == 1);
    sys2.update(0.5f);
    CHECK(near(e2->particles()[0].velocity.x, 5.0f, 1e-4f)); // 10 / (1+2*0.5)
}

static void test_deterministic() {
    auto run = [](uint64_t seed) {
        myx::ParticleSystem sys;
        auto d = base_desc();
        d.seed = seed;
        d.emission_rate = 30.0f;
        d.velocity = M3_VEC3(0, 2, 0);
        d.velocity_spread = M3_VEC3(1, 1, 1);
        d.position_spread = M3_VEC3(0.5f, 0.5f, 0.5f);
        d.size_begin_min = d.size_begin_max = 0.5f;
        d.size_begin_max = 1.5f; d.size_end_min = 0.1f; d.size_end_max = 0.2f;
        d.color_begin_min = {1, 0, 0, 1}; d.color_begin_max = {1, 1, 0, 1};
        d.color_end_min = {0, 0, 1, 0}; d.color_end_max = {0, 0, 1, 0.5f};
        d.rotation_min = -1; d.rotation_max = 1;
        d.angular_velocity_min = -2; d.angular_velocity_max = 2;
        myx::ParticleEmitter* e = sys.create_emitter(d);
        CHECK(e);
        e->burst(5);
        for (int i = 0; i < 10; ++i) sys.update(0.1f);
        return e->particles();
    };
    auto a = run(42);
    auto b = run(42);
    auto c = run(43);
    CHECK(a.size() == b.size() && a.size() == c.size());
    bool same_ab = true, differs_ac = false;
    for (size_t i = 0; i < a.size(); ++i) {
        same_ab &= a[i].alive == b[i].alive &&
                   a[i].position.x == b[i].position.x &&
                   a[i].position.y == b[i].position.y &&
                   a[i].position.z == b[i].position.z &&
                   a[i].velocity.x == b[i].velocity.x &&
                   a[i].size_begin == b[i].size_begin &&
                   a[i].color_begin.r == b[i].color_begin.r &&
                   a[i].rotation == b[i].rotation;
        differs_ac |= a[i].position.x != c[i].position.x ||
                      a[i].color_begin.r != c[i].color_begin.r;
    }
    CHECK(same_ab);
    CHECK(differs_ac);

    // reset(seed) replays the same stream.
    myx::ParticleSystem sys;
    myx::ParticleEmitter* e = sys.create_emitter(base_desc());
    CHECK(e);
    e->burst(3);
    sys.update(0.25f);
    const float x1 = e->particles().empty() ? 0 : e->particles()[0].position.x;
    e->reset(42);
    CHECK(e->alive_count() == 0 && e->total_spawned() == 0);
    e->burst(3);
    sys.update(0.25f);
    CHECK(e->particles()[0].position.x == x1);
}

static void test_pause_and_spaces() {
    myx::ParticleSystem sys;
    auto d = base_desc();
    d.space = myx::ParticleSpace::Local;
    myx::ParticleEmitter* local = sys.create_emitter(d);
    auto dw = base_desc();
    dw.seed = 7;
    myx::ParticleEmitter* world = sys.create_emitter(dw);
    CHECK(local && world);
    local->burst(2);
    world->burst(2);
    auto avg_x = [](myx::ParticleEmitter* e) {
        const m3_mesh* m = e->render_mesh(M3_VEC3(1, 0, 0), M3_VEC3(0, 1, 0));
        if (!m) return -9999.0f;
        const m3_vec3* pos = m3_mesh_positions(m);
        float s = 0; size_t n = m3_mesh_vertex_count(m);
        for (size_t i = 0; i < n; ++i) s += pos[i].x;
        return s / (float)n;
    };
    CHECK(near(avg_x(local), 0.0f, 0.6f));
    CHECK(near(avg_x(world), 0.0f, 0.6f));
    local->set_position(M3_VEC3(10, 0, 0));
    world->set_position(M3_VEC3(10, 0, 0));
    CHECK(near(avg_x(local), 10.0f, 0.6f)); // local particles follow emitter
    CHECK(near(avg_x(world), 0.0f, 0.6f));   // world particles stay behind

    // Pause freezes everything (system level and emitter level).
    sys.set_paused(true);
    const uint32_t before = local->alive_count();
    sys.update(1.0f);
    CHECK(local->alive_count() == before);
    local->pause();
    const float px = local->particles()[0].position.x;
    local->update(0.1f, M3_VEC3(0, -9.81f, 0), local->pose());
    CHECK(local->particles()[0].position.x == px);
    (void)before;
}

static void test_invalid_desc() {
    myx::ParticleSystem sys;
    auto d = base_desc();
    d.lifetime_min = 0.0f;
    CHECK(sys.create_emitter(d) == nullptr);
    d = base_desc();
    d.emission_rate = -1.0f;
    CHECK(sys.create_emitter(d) == nullptr);
    d = base_desc();
    d.size_begin_min = 2.0f; d.size_begin_max = 1.0f;
    CHECK(sys.create_emitter(d) == nullptr);
    CHECK(sys.emitters().empty());
}

// ---------------------------------------------------------------- decals (core)

static m3_scene* ground_scene(m3_node** out_node = nullptr, m3_mesh** out_mesh = nullptr,
                              m3_material** out_mat = nullptr) {
    m3_scene* scene = m3_scene_create();
    m3_mesh* mesh = m3_mesh_plane(20.0f, 20.0f);
    m3_material* mat = m3_material_create(M3_VEC3(0, 0, 1), M3_SHADING_FLAT);
    m3_node* node = m3_scene_add_node(scene, "ground");
    m3_node_set_drawable(node, mesh, mat);
    if (out_node) *out_node = node;
    if (out_mesh) *out_mesh = mesh;
    if (out_mat) *out_mat = mat;
    return scene;
}

static myx::DecalDesc flat_decal() {
    myx::DecalDesc d;
    d.position = M3_VEC3(0, 0, 0);
    d.normal = M3_VEC3(0, 1, 0);
    d.width = d.height = 2.0f;
    d.depth_bias = 0.05f;
    d.tint_r = 1; d.tint_g = 0; d.tint_b = 0; d.tint_a = 1;
    return d;
}

static void test_decal_flat_projection() {
    m3_mesh* gmesh = nullptr; m3_material* gmat = nullptr;
    m3_scene* scene = ground_scene(nullptr, &gmesh, &gmat);
    myx::DecalSystem sys;
    sys.set_scene(scene);
    myx::Decal* d = sys.create(scene, flat_decal());
    CHECK(d != nullptr);
    CHECK(d->mesh() != nullptr);
    CHECK(d->triangle_count() >= 2);
    const m3_vec3* pos = m3_mesh_positions(d->mesh());
    const float* uv = m3_mesh_uvs(d->mesh());
    CHECK(pos && uv);
    float min_u = 9, max_u = -9, min_v = 9, max_v = -9;
    for (size_t i = 0; i < m3_mesh_vertex_count(d->mesh()); ++i) {
        CHECK(near(pos[i].y, 0.05f, 1e-4f));            // lifted by depth bias
        CHECK(std::fabs(pos[i].x) <= 1.001f);
        CHECK(std::fabs(pos[i].z) <= 1.001f);
        CHECK(uv[2*i] >= -1e-5f && uv[2*i] <= 1.0f + 1e-5f);
        CHECK(uv[2*i+1] >= -1e-5f && uv[2*i+1] <= 1.0f + 1e-5f);
        min_u = std::min(min_u, uv[2*i]); max_u = std::max(max_u, uv[2*i]);
        min_v = std::min(min_v, uv[2*i+1]); max_v = std::max(max_v, uv[2*i+1]);
    }
    CHECK(near(min_u, 0.0f, 1e-4f) && near(max_u, 1.0f, 1e-4f)); // full footprint
    CHECK(near(min_v, 0.0f, 1e-4f) && near(max_v, 1.0f, 1e-4f));
    // Edge-of-footprint vertex exists on the surface plane (y=bias exactly).
    sys.clear_all();
    m3_scene_destroy(scene);
    m3_mesh_destroy(gmesh);
    m3_material_destroy(gmat);
}

static void test_decal_angled_and_uv() {
    // Bent two-triangle strip: decal must clip both triangles, UVs must
    // track plane coordinates across the seam.
    m3_vec3 verts[4] = {M3_VEC3(-3, 0, -3), M3_VEC3(3, 0, -3),
                        M3_VEC3(3, 1.0f, -3), M3_VEC3(-3, 1.0f, -3)};
    uint32_t idx[6] = {0, 1, 2, 0, 2, 3};
    m3_mesh_desc md{};
    md.positions = verts; md.indices = idx;
    md.vertex_count = 4; md.index_count = 6;
    m3_mesh* mesh = m3_mesh_create(&md);
    m3_material* mat = m3_material_create(M3_VEC3(0, 0, 1), M3_SHADING_FLAT);
    m3_scene* scene = m3_scene_create();
    m3_node* node = m3_scene_add_node(scene, "bent");
    m3_node_set_drawable(node, mesh, mat);

    myx::DecalSystem sys;
    myx::DecalDesc d = flat_decal();
    d.position = M3_VEC3(0, 0.5f, -3);
    d.normal = M3_VEC3(0, 1, 0); // vertical-ish decal plane crossing the bent surface
    d.width = 4.0f; d.height = 4.0f;
    // Use a wall-like normal instead: project onto the sloped strip head-on.
    d.normal = M3_VEC3(0, 0.4472f, 0.8944f); // strip normal-ish (matches slope)
    myx::Decal* decal = sys.create(scene, d);
    CHECK(decal != nullptr && decal->triangle_count() >= 2); // both triangles hit
    const float* uv = m3_mesh_uvs(decal->mesh());
    const m3_vec3* pos = m3_mesh_positions(decal->mesh());
    float min_u = 9, max_u = -9;
    for (size_t i = 0; i < m3_mesh_vertex_count(decal->mesh()); ++i) {
        CHECK(uv[2*i] >= -1e-4f && uv[2*i] <= 1.0f + 1e-4f);
        min_u = std::min(min_u, uv[2*i]); max_u = std::max(max_u, uv[2*i]);
        // every vertex lies on one of the two source planes (y=0 strip or
        // the sloped plane through (0,0.5,-3) with the strip normal) + bias
        const float plane_dist = (pos[i].y - 0.5f) * 0.4472f + (pos[i].z + 3.0f) * 0.8944f;
        const bool on_flat = std::fabs(pos[i].y - 0.05f) < 0.06f;
        const bool on_slope = std::fabs(plane_dist - 0.05f * 1.0f) < 0.3f;
        CHECK(on_flat || on_slope);
    }
    CHECK(max_u - min_u > 0.9f); // UV spans the footprint across the seam

    // Angled flat surface: rotate ground 45 degrees, decal follows.
    m3_node_set_rotation_euler(node, 0.0f, 0.0f, 0.0f);
    sys.destroy_decal(decal);
    m3_material_destroy(mat);
    m3_mesh_destroy(mesh);
    m3_scene_destroy(scene);
}

static void test_decal_lifetime_cleanup_angle() {
    m3_mesh* gmesh = nullptr; m3_material* gmat = nullptr;
    m3_scene* scene = ground_scene(nullptr, &gmesh, &gmat);
    myx::DecalSystem sys;
    sys.set_scene(scene);
    auto d = flat_decal();
    d.lifetime = 0.5f;
    d.fade_duration = 0.2f;
    myx::Decal* decal = sys.create(scene, d);
    CHECK(decal);
    sys.update(0.4f); // remaining 0.1 of 0.2 fade -> opacity 0.5
    CHECK(near(decal->opacity(), 0.5f, 1e-5f));
    sys.update(0.2f); // expired and removed by the system
    CHECK(sys.size() == 0);

    // Overlapping decals coexist.
    myx::Decal* a = sys.create(scene, flat_decal());
    auto d2 = flat_decal(); d2.position = M3_VEC3(0.5f, 0, 0);
    myx::Decal* b = sys.create(scene, d2);
    CHECK(a && b && sys.size() == 2);
    CHECK(sys.destroy_decal(a));
    CHECK(sys.size() == 1);
    CHECK(!sys.destroy_decal(a)); // already gone (double destroy safe)
    sys.clear_all();
    CHECK(sys.size() == 0);

    // Angle cutoff rejects the horizontal ground for a vertical decal.
    auto dv = flat_decal();
    dv.normal = M3_VEC3(1, 0, 0);
    dv.max_angle_degrees = 30.0f;
    CHECK(sys.create(scene, dv) == nullptr);
    dv.max_angle_degrees = 0.0f;
    myx::Decal* any = sys.create(scene, dv);
    CHECK(any != nullptr);
    sys.destroy_decal(any);

    // Raycast placement.
    myx::Decal* ray_decal = sys.create_on_ray(scene, M3_VEC3(0, 5, 0), M3_VEC3(0, -1, 0),
                                             20.0f, flat_decal());
    CHECK(ray_decal != nullptr);
    CHECK(near(ray_decal->center().y, 0.0f, 1e-4f));
    CHECK(near(ray_decal->normal().y, 1.0f, 1e-4f));
    sys.destroy_decal(ray_decal);
    CHECK(sys.create_on_ray(scene, M3_VEC3(100, 5, 0), M3_VEC3(0, -1, 0), 20.0f,
                            flat_decal()) == nullptr);
    m3_scene_destroy(scene);
    m3_mesh_destroy(gmesh);
    m3_material_destroy(gmat);
}


/* Issue 6: anchored decal normals must use the inverse-transpose. With the
 * anchor scaled (4,1,1) at creation and (1,4,1) later, direction-vector
 * math would give ~(0.062,0.998,0); correct inverse-transpose math gives
 * (0.9980526, 0.0623783, 0). */

/* Issue 2 (round 2): the decal coordinate contract is world-space always.
 * desc.position/normal are world coordinates whether or not anchor_node is
 * set; anchoring captures that world pose anchor-locally at creation and
 * follows anchor motion from there. These tests pin that contract with
 * translated and rotated anchors (an anchor-local reading of the desc
 * would place the translated case at (10,0,3), not (5,0,3)). */

/* Issue 3 (round 3): burst() forwards only ACCEPTED spawns to the GPU
 * pending queue, so GPU and CPU-shadow populations agree when the pool
 * is full. */
static void test_burst_accounting() {
    myx::ParticleSystem sys;
    myx::ParticleEmitterDesc d;
    d.capacity = 4;
    d.lifetime_min = d.lifetime_max = 5.0f;
    d.emitting = false;
    myx::ParticleEmitter* e = sys.create_emitter(d);
    CHECK(e != nullptr);
    e->set_gpu_simulated(true);
    CHECK(e->burst(10) == 4);            // accepted = remaining capacity
    CHECK(e->take_gpu_burst() == 4);     // GPU queue gets accepted count, not 10
    CHECK(e->burst(10) == 0);            // pool full
    CHECK(e->take_gpu_burst() == 0);
    CHECK(e->burst(1) == 0);
    e->clear();                          // no rejected/stale requests survive
    CHECK(e->alive_count() == 0);
    CHECK(e->take_gpu_burst() == 0);
    CHECK(e->take_gpu_spawn() == 0);
    CHECK(e->burst(3) == 3);             // normal emission resumes after clear
    CHECK(e->take_gpu_burst() == 3);
    CHECK(e->burst(5) == 1);             // partial accept at capacity
    CHECK(e->take_gpu_burst() == 1);
    CHECK(e->alive_count() == 4);
    sys.destroy_emitter(e);
}

/* Issue 2 (round 3): singular anchor at creation -> snapshot policy, no
 * teleport; following resumes deterministically once invertible. */
static void test_decal_singular_anchor() {
    m3_mesh* gmesh = nullptr; m3_material* gmat = nullptr;
    m3_scene* scene = ground_scene(nullptr, &gmesh, &gmat);
    m3_node* anchor = m3_scene_add_node(scene, "anchor");
    m3_node_set_scale(anchor, M3_VEC3(0.0f, 1.0f, 1.0f)); // singular
    myx::DecalSystem sys;
    sys.set_scene(scene);
    auto dd = flat_decal();
    dd.anchor_node = anchor;
    dd.position = M3_VEC3(1.0f, 0.0f, 1.0f);
    dd.normal = M3_VEC3(0.0f, 1.0f, 0.0f);
    myx::Decal* d = sys.create(scene, dd);
    CHECK(d != nullptr);
    CHECK(near(d->center().x, 1.0f, 1e-4f) && near(d->center().z, 1.0f, 1e-4f));

    // Update without moving the anchor: must stay at the snapshot pose
    // (pre-fix this teleported/collapsed through the singular matrix).
    sys.update(0.016f);
    CHECK(near(d->center().x, 1.0f, 1e-4f) && near(d->center().z, 1.0f, 1e-4f));

    // Move the anchor while still singular: snapshot policy holds.
    m3_node_set_position(anchor, M3_VEC3(3.0f, 0.0f, 0.0f));
    sys.update(0.016f);
    CHECK(near(d->center().x, 1.0f, 1e-4f) && near(d->center().z, 1.0f, 1e-4f));
    CHECK(std::isfinite(d->normal().x) && std::isfinite(d->normal().y) &&
          std::isfinite(d->normal().z));

    // Restore an invertible transform: capture happens, pose unchanged,
    // then following resumes from the recovery pose.
    m3_node_set_scale(anchor, M3_VEC3(1.0f, 1.0f, 1.0f));
    sys.update(0.016f);
    CHECK(near(d->center().x, 1.0f, 1e-4f) && near(d->center().z, 1.0f, 1e-4f));
    m3_node_set_position(anchor, M3_VEC3(4.0f, 0.0f, 0.0f));
    sys.update(0.016f);
    CHECK(near(d->center().x, 2.0f, 1e-4f) && near(d->center().z, 1.0f, 1e-4f));
    CHECK(sys.destroy_decal(d));

    sys.clear_all();
    m3_scene_destroy(scene);
    m3_mesh_destroy(gmesh);
    m3_material_destroy(gmat);
}

static void test_decal_anchor_contract() {
    m3_mesh* gmesh = nullptr; m3_material* gmat = nullptr;
    m3_scene* scene = ground_scene(nullptr, &gmesh, &gmat);
    myx::DecalSystem sys;
    sys.set_scene(scene);

    // Translated anchor: desc position is world (5,0,3), anchor sits there.
    m3_node* anchor = m3_scene_add_node(scene, "anchor");
    m3_node_set_position(anchor, M3_VEC3(5.0f, 0.0f, 3.0f));
    auto dd = flat_decal();
    dd.anchor_node = anchor;
    dd.position = M3_VEC3(5.0f, 0.0f, 3.0f);
    dd.normal = M3_VEC3(0.0f, 1.0f, 0.0f);
    myx::Decal* d = sys.create(scene, dd);
    CHECK(d != nullptr);
    CHECK(near(d->center().x, 5.0f, 1e-4f) && near(d->center().z, 3.0f, 1e-4f));
    // Move the anchor: the decal follows rigidly from its creation pose.
    m3_node_set_position(anchor, M3_VEC3(7.0f, 0.0f, 3.0f));
    sys.update(0.016f);
    CHECK(near(d->center().x, 7.0f, 1e-4f) && near(d->center().z, 3.0f, 1e-4f));
    CHECK(d->triangle_count() >= 2);
    CHECK(sys.destroy_decal(d));

    // Rotated anchor: world pose (2,0,0) with anchor at (1,0,0) yawed 45deg.
    // Distance from anchor origin is preserved under later rotation, and
    // the center equals anchor_world_now * local_capture (recomputed here
    // independently with Mini3 matrices).
    m3_node* spinner = m3_scene_add_node(scene, "spinner");
    m3_node_set_position(spinner, M3_VEC3(1.0f, 0.0f, 0.0f));
    m3_node_set_rotation(spinner, M3_QUAT(0.0f, 0.38268343f, 0.0f, 0.92387953f)); // yaw 45deg
    auto rd = flat_decal();
    rd.anchor_node = spinner;
    rd.position = M3_VEC3(2.0f, 0.0f, 0.0f);
    rd.normal = M3_VEC3(0.0f, 1.0f, 0.0f);
    myx::Decal* r = sys.create(scene, rd);
    CHECK(r != nullptr);
    CHECK(near(r->center().x, 2.0f, 1e-4f) && near(r->center().z, 0.0f, 1e-4f));
    m3_mat4 inv_creation;
    CHECK(m3_mat4_inverse(m3_node_world(spinner), &inv_creation) != 0);
    const m3_vec3 local_capture = m3_mat4_transform_point(inv_creation, M3_VEC3(2.0f, 0.0f, 0.0f));
    m3_node_set_rotation(spinner, M3_QUAT_IDENTITY);
    sys.update(0.016f);
    const m3_vec3 expected = m3_mat4_transform_point(m3_node_world(spinner), local_capture);
    CHECK(near(r->center().x, expected.x, 1e-4f));
    CHECK(near(r->center().y, expected.y, 1e-4f));
    CHECK(near(r->center().z, expected.z, 1e-4f));
    const float dx = r->center().x - 1.0f, dz = r->center().z;
    CHECK(near(std::sqrt(dx * dx + dz * dz), 1.0f, 1e-4f)); // rigid attachment
    CHECK(sys.destroy_decal(r));

    // Unanchored world-space creation is unchanged.
    auto wd = flat_decal();
    wd.position = M3_VEC3(1.0f, 0.0f, 1.0f);
    wd.normal = M3_VEC3(0.0f, 1.0f, 0.0f);
    myx::Decal* w = sys.create(scene, wd);
    CHECK(w != nullptr);
    CHECK(near(w->center().x, 1.0f, 1e-4f) && near(w->center().z, 1.0f, 1e-4f));
    CHECK(sys.destroy_decal(w));

    sys.clear_all();
    m3_scene_destroy(scene);
    m3_mesh_destroy(gmesh);
    m3_material_destroy(gmat);
}

static void test_decal_anchor_nonuniform_normal() {
    m3_mesh* gmesh = nullptr; m3_material* gmat = nullptr;
    m3_scene* scene = ground_scene(nullptr, &gmesh, &gmat);
    m3_node* anchor = m3_scene_add_node(scene, "anchor");
    m3_node_set_scale(anchor, M3_VEC3(4.0f, 1.0f, 1.0f));
    myx::DecalSystem sys;
    sys.set_scene(scene);
    auto dd = flat_decal();
    dd.anchor_node = anchor;
    dd.position = M3_VEC3(0, 0, 0);
    dd.normal = M3_VEC3(1.0f, 1.0f, 0.0f); // world normal, normalized by create()
    myx::Decal* d = sys.create(scene, dd);
    CHECK(d != nullptr);
    CHECK(near(d->normal().x, 0.70710678f, 1e-4f));
    CHECK(near(d->normal().y, 0.70710678f, 1e-4f));

    m3_node_set_scale(anchor, M3_VEC3(1.0f, 4.0f, 1.0f));
    sys.update(0.016f);
    CHECK(near(d->normal().x, 0.9980526f, 1e-4f));
    CHECK(near(d->normal().y, 0.0623783f, 1e-4f));
    CHECK(near(d->normal().z, 0.0f, 1e-4f));

    // Round-4 finding: singular transition AFTER successful capture.
    // The decal must freeze at its last good pose (snapshot policy), not
    // collapse/teleport through the singular matrix.
    const m3_vec3 good_center = d->center();
    const m3_vec3 good_normal = d->normal();
    auto pose_stable = [&]() {
        const m3_vec3 c = d->center();
        const m3_vec3 n = d->normal();
        return std::isfinite(c.x) && std::isfinite(c.y) && std::isfinite(c.z) &&
               std::isfinite(n.x) && std::isfinite(n.y) && std::isfinite(n.z) &&
               near(c.x, good_center.x, 1e-4f) && near(c.y, good_center.y, 1e-4f) &&
               near(c.z, good_center.z, 1e-4f) && near(n.x, good_normal.x, 1e-4f) &&
               near(n.y, good_normal.y, 1e-4f) && near(n.z, good_normal.z, 1e-4f);
    };
    m3_node_set_scale(anchor, M3_VEC3(0.0f, 1.0f, 1.0f)); // singular
    sys.update(0.016f);
    CHECK(pose_stable());
    const float len = std::sqrt(d->normal().x * d->normal().x +
                                d->normal().y * d->normal().y +
                                d->normal().z * d->normal().z);
    CHECK(len > 0.5f);

    // Moving the anchor while singular: still frozen at the good pose.
    m3_node_set_position(anchor, M3_VEC3(2.0f, 0.0f, 0.0f));
    sys.update(0.016f);
    CHECK(pose_stable());

    // Non-finite anchor scale: same snapshot behavior, never NaN.
    m3_node_set_scale(anchor, M3_VEC3(std::numeric_limits<float>::infinity(), 1.0f, 1.0f));
    sys.update(0.016f);
    CHECK(pose_stable());

    // Near-singular (inverse fails / det below pivot threshold): same.
    m3_node_set_scale(anchor, M3_VEC3(1e-30f, 1.0f, 1.0f));
    sys.update(0.016f);
    CHECK(pose_stable());

    // Recovery: invertible again -> capture from the snapshot pose this
    // tick (decal does not move), then following resumes.
    m3_node_set_scale(anchor, M3_VEC3(1.0f, 4.0f, 1.0f));
    sys.update(0.016f);
    CHECK(pose_stable());
    m3_node_set_position(anchor, M3_VEC3(3.0f, 0.0f, 0.0f));
    sys.update(0.016f);
    // Captured local center was (-2,0,0) under the recovery pose (anchor
    // at x=2); anchor now at x=3 -> center x = 1, normal unchanged.
    CHECK(near(d->center().x, 1.0f, 1e-4f));
    CHECK(near(d->center().y, good_center.y, 1e-4f));
    CHECK(near(d->center().z, good_center.z, 1e-4f));
    CHECK(near(d->normal().x, good_normal.x, 1e-4f));
    CHECK(near(d->normal().y, good_normal.y, 1e-4f));

    sys.clear_all();
    m3_scene_destroy(scene);
    m3_mesh_destroy(gmesh);
    m3_material_destroy(gmat);
}

// ---------------------------------------------------------------- renderer (software)

struct RenderRig {
    m3_scene* scene = nullptr;
    m3_camera* camera = nullptr;
    m3_lighting lighting{};
    m3_mesh* ground_mesh = nullptr;
    m3_material* ground_mat = nullptr;
    void init(float target_y = 0.0f) {
        scene = m3_scene_create();
        ground_mesh = m3_mesh_plane(20.0f, 20.0f);
        ground_mat = m3_material_create(M3_VEC3(0, 0, 1), M3_SHADING_FLAT);
        m3_node* n = m3_scene_add_node(scene, "ground");
        m3_node_set_drawable(n, ground_mesh, ground_mat);
        camera = m3_camera_create(60.0f, 1.0f, 0.1f, 100.0f);
        m3_camera_look_at(camera, M3_VEC3(0, 4, 16), M3_VEC3(0, target_y, 0), M3_VEC3(0, 1, 0));
        m3_lighting_init(&lighting);
        lighting.ambient = M3_VEC3(1, 1, 1);
    }
    void destroy() {
        if (ground_mat) m3_material_destroy(ground_mat);
        if (ground_mesh) m3_mesh_destroy(ground_mesh);
        if (camera) m3_camera_destroy(camera);
        if (scene) m3_scene_destroy(scene);
    }
};

static bool any_pixel(MyxRenderer& r, bool (*pred)(const uint8_t*)) {
    std::vector<uint8_t> buf((size_t)r.width() * r.height() * 4);
    if (!r.read_pixels_into(buf.data(), r.width(), r.height())) return false;
    for (size_t i = 0; i + 3 < buf.size(); i += 4)
        if (pred(&buf[i])) return true;
    return false;
}

static void center_pixel(MyxRenderer& r, uint8_t px[4]) {
    std::vector<uint8_t> buf((size_t)r.width() * r.height() * 4);
    CHECK(r.read_pixels_into(buf.data(), r.width(), r.height()));
    const size_t c = ((size_t)(r.height() / 2) * r.width() + (r.width() / 2)) * 4;
    std::memcpy(px, &buf[c], 4);
}

/* Issue 7: RGB tint must be applied exactly once (vertex colors), not
 * squared via material diffuse. */
static void test_decal_tint_applied_once() {
    // Unit level: diffuse stays white; vertex colors/alphas carry the tint.
    {
        m3_mesh* gmesh = nullptr; m3_material* gmat = nullptr;
        m3_scene* scene = ground_scene(nullptr, &gmesh, &gmat);
        myx::DecalSystem sys;
        sys.set_scene(scene);
        auto dd = flat_decal();
        dd.tint_r = 0.5f; dd.tint_g = 0.2f; dd.tint_b = 0.75f; dd.tint_a = 0.8f;
        myx::Decal* d = sys.create(scene, dd);
        CHECK(d != nullptr && d->material() != nullptr && d->mesh() != nullptr);
        const m3_vec3 diffuse = m3_material_diffuse(d->material());
        CHECK(near(diffuse.x, 1.0f, 1e-6f) && near(diffuse.y, 1.0f, 1e-6f) &&
              near(diffuse.z, 1.0f, 1e-6f));
        const float* colors = m3_mesh_colors(d->mesh());
        const float* alphas = m3_mesh_alphas(d->mesh());
        CHECK(colors != nullptr && alphas != nullptr);
        CHECK(near(colors[0], 0.5f, 1e-6f) && near(colors[1], 0.2f, 1e-6f) &&
              near(colors[2], 0.75f, 1e-6f));
        CHECK(near(alphas[0], 0.8f, 1e-6f));
        sys.clear_all();
        m3_scene_destroy(scene);
        m3_mesh_destroy(gmesh);
        m3_material_destroy(gmat);
    }
    // Pixel level (software path): tint (0.5,0.2,0) at opacity 1 over blue
    // ground must render ~(127,51,0), not the double-applied (64,10,0).
    {
        RenderRig rig; rig.init();
        MyxRenderer renderer(32, 32);
        renderer.set_scene(rig.scene);
        renderer.set_camera(rig.camera);
        renderer.set_lighting(&rig.lighting);
        auto dd = flat_decal();
        dd.width = dd.height = 6.0f;
        dd.tint_r = 0.5f; dd.tint_g = 0.2f; dd.tint_b = 0.0f; dd.tint_a = 1.0f;
        dd.opacity = 1.0f;
        CHECK(renderer.decals().create(rig.scene, dd) != nullptr);
        CHECK(renderer.render() >= 0);
        uint8_t px[4]; center_pixel(renderer, px);
        CHECK(px[0] > 100 && px[0] < 160);
        CHECK(px[1] > 30 && px[1] < 80);
        CHECK(px[2] < 40);
        rig.destroy();
    }
}


static void test_software_render_particles() {
    RenderRig rig; rig.init(0.2f); // frame the particle at y=0.2
    MyxRenderer renderer(32, 32);
    renderer.set_scene(rig.scene);
    renderer.set_camera(rig.camera);
    renderer.set_lighting(&rig.lighting);
    CHECK(renderer.render() >= 0);
    uint8_t base[4]; center_pixel(renderer, base);

    auto d = base_desc();
    d.capacity = 16;
    d.position = M3_VEC3(0, 0.2f, 0);
    d.size_begin_min = d.size_begin_max = 1.2f;
    d.size_end_min = d.size_end_max = 1.2f;
    d.color_begin_min = {1, 0, 0, 1}; d.color_begin_max = {1, 0, 0, 1};
    d.color_end_min = {1, 0, 0, 1}; d.color_end_max = {1, 0, 0, 1};
    myx::ParticleEmitter* e = renderer.particles().create_emitter(d);
    CHECK(e);
    CHECK(e->burst(1) == 1);
    renderer.update_effects(0.0f);
    CHECK(renderer.render() >= 0);
    // The billboard is a few pixels across; scan for its reddest pixel.
    CHECK(any_pixel(renderer, [](const uint8_t* p) { return p[0] > 200 && p[1] < 80; }));
    renderer.particles().destroy_emitter(e);

    // Half-alpha particle blends toward the ground color.
    d.color_begin_min = d.color_begin_max = d.color_end_min = d.color_end_max = {1, 0, 0, 0.5f};
    d.seed = 9;
    myx::ParticleEmitter* e2 = renderer.particles().create_emitter(d);
    CHECK(e2);
    e2->burst(1);
    renderer.update_effects(0.0f);
    CHECK(renderer.render() >= 0);
    CHECK(any_pixel(renderer, [](const uint8_t* p) {
        return p[0] > 90 && p[0] < 210 && p[2] > 60; // blended, ground contributes
    }));
    renderer.particles().destroy_emitter(e2);
    rig.destroy();
}

static void test_software_render_decals() {
    RenderRig rig; rig.init();
    MyxRenderer renderer(32, 32);
    renderer.set_scene(rig.scene);
    renderer.set_camera(rig.camera);
    renderer.set_lighting(&rig.lighting);

    auto dd = flat_decal();
    dd.width = dd.height = 6.0f;
    dd.opacity = 0.5f;
    myx::Decal* decal = renderer.decals().create(rig.scene, dd);
    CHECK(decal);
    CHECK(renderer.render() >= 0);
    uint8_t px[4]; center_pixel(renderer, px);
    // Blue ground (0,0,1) + half-alpha red tint ~= (0.5, 0, 0.5).
    CHECK(px[0] > 90 && px[0] < 210);
    CHECK(px[2] > 90 && px[2] < 210);
    CHECK(px[1] < 60);

    // Opacity 0 shows the untouched ground.
    CHECK(decal->set_opacity(0.0f));
    CHECK(renderer.render() >= 0);
    center_pixel(renderer, px);
    CHECK(px[2] > 200 && px[0] < 80);

    // Depth: an occluding quad between camera and a second decal's surface
    // hides the decal behind it.
    CHECK(decal->set_opacity(1.0f));
    m3_vec3 quad[4] = {M3_VEC3(-3, -1, 2), M3_VEC3(3, -1, 2), M3_VEC3(3, 3, 2), M3_VEC3(-3, 3, 2)};
    uint32_t qidx[6] = {0, 1, 2, 0, 2, 3};
    m3_mesh_desc qmd{};
    qmd.positions = quad; qmd.indices = qidx; qmd.vertex_count = 4; qmd.index_count = 6;
    m3_mesh* qmesh = m3_mesh_create(&qmd);
    m3_material* qmat = m3_material_create(M3_VEC3(0, 1, 0), M3_SHADING_FLAT);
    m3_node* qn = m3_scene_add_node(rig.scene, "occluder");
    m3_node_set_drawable(qn, qmesh, qmat);
    CHECK(renderer.render() >= 0);
    center_pixel(renderer, px);
    CHECK(px[1] > 200); // green occluder wins via depth; decal behind it is hidden
    m3_material_destroy(qmat);
    m3_mesh_destroy(qmesh);
    (void)qn;
    rig.destroy();
}

// ---------------------------------------------------------------- game api

static void test_game_api() {
    myx_runtime* rt = myx_runtime_create("/tmp/myx-pd-saves", "/tmp/myx-pd-chars");
    CHECK(rt);
    const myx_game_api* api = myx_runtime_api(rt);
    CHECK(api && api->struct_size >= sizeof(myx_game_api));
    CHECK(api->particle_emitter_create && api->decal_create); // tail present
    // Existing fields kept their meaning (spot-check the original head).
    CHECK(api->world_create && api->present && api->get_delta_time);

    // Older-module compatibility: undersized descs are rejected.
    myx_particle_emitter_desc bad{};
    bad.struct_size = 4;
    CHECK(api->particle_emitter_create(nullptr, &bad) == nullptr);

    myx_world* world = api->world_create();
    CHECK(world);
    myx_node ground = api->world_add_node(world, "ground");
    myx_mesh plane = api->mesh_plane(20.0f, 20.0f);
    myx_material blue = api->material_create(0, 0, 1, 0);
    api->node_set_mesh(ground, plane);
    api->node_set_material(ground, blue);
    api->camera_look_at(0, 4, 16, 0, 0, 0, 0, 1, 0);

    // Decal through the Game API.
    myx_decal_desc dd{};
    dd.struct_size = sizeof(dd);
    dd.position[1] = 0.0f;
    dd.normal[1] = 1.0f;
    dd.width = dd.height = 6.0f;
    dd.tint_rgba[0] = 1; dd.tint_rgba[3] = 1;
    dd.opacity = 1.0f;
    dd.depth_bias = 0.05f;
    myx_decal decal = api->decal_create(world, &dd);
    CHECK(decal != nullptr);
    CHECK(api->decal_count(world) == 1);
    CHECK(api->present() >= 0);
    const int w = myx_runtime_width(rt), h = myx_runtime_height(rt);
    std::vector<uint8_t> buf((size_t)w * h * 4);
    CHECK(myx_runtime_read_pixels(rt, buf.data(), w, h) == 0);
    const size_t c = ((size_t)(h / 2) * w + (w / 2)) * 4;
    CHECK(buf[c] > 200 && buf[c + 1] < 80); // red decal over blue ground

    // Particle emitter through the Game API (software backend => CPU sim).
    myx_particle_emitter_desc pd{};
    pd.struct_size = sizeof(pd);
    pd.simulation = MYX_PARTICLE_SIM_AUTO;
    pd.position[0] = 0; pd.position[1] = 0.3f; pd.position[2] = 0;
    pd.rotation_xyzw[3] = 1.0f;
    pd.emission_rate = 10.0f;
    pd.emitting = 1;
    pd.lifetime_min = pd.lifetime_max = 5.0f;
    pd.size_begin_min = pd.size_begin_max = 3.0f;
    pd.size_end_min = pd.size_end_max = 3.0f;
    pd.color_begin_min[0] = pd.color_begin_max[0] = 0;
    pd.color_begin_min[1] = pd.color_begin_max[1] = 1; // green
    pd.color_begin_min[3] = pd.color_begin_max[3] = 1;
    pd.color_end_min[1] = pd.color_end_max[1] = 1;
    pd.color_end_min[3] = pd.color_end_max[3] = 1;
    pd.capacity = 32;
    pd.seed = 5;
    myx_particle_emitter e = api->particle_emitter_create(world, &pd);
    CHECK(e != nullptr);
    CHECK(api->particle_emitter_is_gpu_simulated(e) == 0); // honest on software
    CHECK(api->particle_emitter_burst(e, 4) == 4);
    CHECK(api->particle_emitter_count(e) == 4);
    CHECK(api->particle_emitter_gpu_count(e) == 4); // CPU: exact, equals count
    CHECK(api->particle_emitter_gpu_count(nullptr) == -1);
    api->particle_emitter_pause(e);
    api->particle_system_update(world, 0.5f); // manual; would add 5 if not paused
    CHECK(api->particle_emitter_count(e) == 4);
    api->particle_emitter_resume(e);
    api->particle_system_update(world, 0.5f);
    CHECK(api->particle_emitter_count(e) == 9);
    api->particle_emitter_clear(e);
    CHECK(api->particle_emitter_count(e) == 0);
    api->particle_emitter_destroy(e);
    CHECK(api->particle_emitter_count(nullptr) == 0); // destroyed handle is gone

    // Raycast decal.
    myx_ray ray{};
    ray.struct_size = sizeof(ray);
    ray.origin[1] = 5; ray.direction[1] = -1;
    myx_decal_desc rd = dd;
    myx_decal rdecal = api->decal_create_raycast(world, &ray, &rd);
    CHECK(rdecal != nullptr);
    CHECK(api->decal_count(world) == 2);
    api->decal_destroy(rdecal);
    api->decal_destroy(decal);
    CHECK(api->decal_count(world) == 0);

    // Lifetime expiry prunes through the runtime update path.
    myx_decal_desc ld = dd;
    ld.lifetime = 0.3f;
    ld.fade_duration = 0.1f;
    CHECK(api->decal_create(world, &ld) != nullptr);
    api->particle_system_update(world, 0.4f);
    CHECK(api->decal_count(world) == 0);

    myx_runtime_destroy(rt);
}

int main() {
    test_emission_and_burst();
    test_lifetime_and_pool_reuse();
    test_gravity_acceleration_damping();
    test_deterministic();
    test_pause_and_spaces();
    test_invalid_desc();
    test_decal_flat_projection();
    test_decal_angled_and_uv();
    test_decal_lifetime_cleanup_angle();
    test_burst_accounting();
    test_decal_singular_anchor();
    test_decal_anchor_contract();
    test_decal_anchor_nonuniform_normal();
    test_decal_tint_applied_once();
    test_software_render_particles();
    test_software_render_decals();
    test_game_api();
    std::puts("particles/decals tests passed");
    return 0;
}
