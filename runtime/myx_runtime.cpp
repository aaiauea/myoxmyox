/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_runtime.h"
#include "myx_game_api.h"
#include "myx_display.h"
#include "myx_character.h"
#include "myx_character_store.h"

/* mini3 public API - plain C headers; extern "C" prevents C++ name mangling. */
#ifdef __cplusplus
extern "C" {
#endif
#include "mini3/m3_scene.h"
#include "mini3/m3_camera.h"
#include "mini3/m3_light.h"
#include "mini3/m3_frame.h"
#include "mini3/m3_skybox.h"
#include "mini3/m3_material.h"
#include "mini3/m3_geometry.h"
#include "mini3/m3_texture.h"
#include "mini3/m3_math.h"
#ifdef __cplusplus
}
#endif

#include "myx_renderer.h"
#include "myx_particles.h"
#include "myx_decals.h"
#include "myx_physics.h"
#include "myx_physics_scene.h"
#include "myx_raycast.h"
#include "myx_png.h"

#include "myx_platform_services.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <cmath>
#include <cstdarg>
#include <vector>
#include <string>
#include <algorithm>
#include <new>
#include <memory>

/* --------------------------- helpers ----------------------------- */

/* A save key / save-file name must be a plain filename: non-empty, no path
 * separators, no "."/"..", no control characters, bounded length. This keeps a
 * game inside its per-game save directory (isolation documented in the Game
 * API header). */
static bool save_name_ok(const char *s, size_t max_len) {
    if (!s || !*s) return false;
    size_t n = std::strlen(s);
    if (n > max_len) return false;
    if (std::strcmp(s, ".") == 0 || std::strcmp(s, "..") == 0) return false;
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)s[i];
        if (c == '/' || c == '\\' || c < 0x20 || c == 0x7F) return false;
    }
    return true;
}

/* ----------------------------- world ----------------------------- */
struct TextureWrap {
    m3_texture *tex;
    int w, h;
    uint8_t *rgba; /* owned copy, for texture_update */
};

/* The opaque Game-API types get their real definitions here (the headers only
 * forward-declare them). */
struct myx_skybox_impl { m3_skybox *value = nullptr; };
struct myx_body_impl { myx::RigidBody *value = nullptr; };
struct myx_rope_impl { myx::Rope *value = nullptr; };
struct myx_particle_emitter_impl { myx::ParticleEmitter *value = nullptr; };
struct myx_decal_impl { myx::Decal *value = nullptr; };

class RuntimeInputMethod final : public myx::InputMethod {
public:
    RuntimeInputMethod(std::string id,std::string name):id_(std::move(id)),name_(std::move(name)){}
    myx::MethodKind kind() const noexcept override { return myx::MethodKind::CUSTOM; }
    const char *type_id() const noexcept override { return id_.c_str(); }
    const char *display_name() const noexcept override { return name_.c_str(); }
    bool configure(const myx::MethodSettings &) override { return true; }
private:
    std::string id_,name_;
};

struct myx_world {
    m3_scene *scene = nullptr;
    m3_camera *camera = nullptr;
    m3_lighting light;
    m3_skybox *skybox = nullptr;
    std::vector<myx_skybox_impl *> skyboxes;
    std::vector<m3_mesh *> meshes;
    std::vector<m3_material *> materials;
    std::vector<TextureWrap *> textures;
    std::vector<std::pair<m3_material *, TextureWrap *>> bindings;
    /* physics is created lazily by the first body/rope/step request */
    std::unique_ptr<myx::PhysicsWorld> physics;
    std::vector<myx_body_impl *> bodies;
    std::vector<myx_rope_impl *> ropes;
    /* particles/decals owned by the renderer systems; handles freed here */
    std::vector<myx_particle_emitter_impl *> particle_emitters;
    std::vector<myx_decal_impl *> decals;
    uint64_t effects_manual_frame = 0; /* manual particle_system_update frame */
    /* automatic stepping: the runtime advances this world once per tick after
     * on_update() and before on_render() (see runtime_advance_physics). */
    int physics_auto_step = 1;
    /* frame number in which the game called physics_step() manually; used to
     * suppress the automatic advance so nothing is stepped twice. */
    uint64_t manual_step_frame = 0;
    /* one-shot diagnostic: synchronization that could not write a body's world
     * position onto its node (zero-scale ancestor). Logged once per world. */
    bool reported_unrepresentable_sync = false;
};

struct myx_save {
    std::string dir;
};

/* destroy the world's GPU-side resources (scene, camera, meshes, materials,
 * textures). Used by world reset and runtime teardown. */
static void world_reset(myx_world *w, MyxRenderer *renderer) {
    if (!w) return;
    /* Backend resources borrow Mini3 meshes/textures. Release them before any
     * of those owners are destroyed, including pointer-reuse after reset. */
    if (renderer) renderer->invalidate_resources();
    /* Effects handles wrap renderer-owned emitter/decal objects; delete them
     * (and the objects) before scene/mesh teardown. */
    if (renderer) {
        for (auto *e : w->particle_emitters)
            if (e && e->value) renderer->particles().destroy_emitter(e->value);
        for (auto *d : w->decals)
            if (d && d->value) renderer->decals().destroy_decal(d->value);
    }
    for (auto *e : w->particle_emitters) delete e;
    for (auto *d : w->decals) delete d;
    w->particle_emitters.clear();
    w->decals.clear();
    w->effects_manual_frame = 0;
    /* Physics handles wrap pointers into the world's physics world; delete them
     * before the physics world itself. */
    for (auto *b : w->bodies) delete b;
    for (auto *r : w->ropes) delete r;
    w->bodies.clear(); w->ropes.clear();
    w->physics.reset();
    w->physics_auto_step = 1;
    w->manual_step_frame = 0;
    if (w->scene) m3_scene_destroy(w->scene);
    if (w->camera) m3_camera_destroy(w->camera);
    for (auto *m : w->meshes) m3_mesh_destroy(m);
    for (auto *m : w->materials) m3_material_destroy(m);
    for (auto *s : w->skyboxes) { if (s) { if (s->value) m3_skybox_destroy(s->value); delete s; } }
    for (auto *t : w->textures) { if (t->tex) m3_texture_destroy(t->tex); free(t->rgba); free(t); }
    w->scene = nullptr; w->camera = nullptr; w->skybox = nullptr;
    w->skyboxes.clear(); w->meshes.clear(); w->materials.clear(); w->textures.clear(); w->bindings.clear();
}

/* ----------------------------- runtime ----------------------------- */
struct myx_runtime {
    myx_world world;
    myx_character *character = nullptr;
    MyxRenderer *renderer = nullptr;
    myx_game_api api;
    myx::InputSystem input{myx::InputPolicy::RESTRICTED};
    myx::VirtualJoystick *joystick = nullptr;
    myx::DPad *dpad = nullptr;
    std::map<std::string,RuntimeInputMethod*> game_input_methods;
    myx_runtime_state_e state = MYX_RT_UNINITIALIZED;

    /* input */
    float move_fwd = 0.0f, move_strafe = 0.0f;
    int action_down[8] = {0};

    /* paths */
    std::string save_root;
    std::string char_dir;
    std::string game_id;

    /* Platform services captured at construction (see myx_platform_services.h).
     * The core never calls a host OS API directly. */
    myx::PlatformClock *clock = nullptr;
    myx::PlatformStorage *storage = nullptr;

    /* Physical render target vs logical UI coordinates (see myx_display.h). */
    myx::MyxDisplay display;

    double start_time = 0.0;
    uint64_t frame_number = 0;
    /* clamped delta of the current frame (seconds), exposed via
     * get_delta_time() and consumed by automatic physics stepping. Kept as
     * double so the value delivered to on_update(dt) is bit-identical to the
     * caller's dt whenever it is inside the accepted range. */
    double frame_delta = 0.0;
    /* last frame timing / present result for get_frame_stats() */
    float last_update_ms = 0.0f;
    float last_render_ms = 0.0f;
    int last_visible = -1;
};

/* Monotonic time from the installed platform clock. */
static double runtime_monotonic(const myx_runtime *rt) {
    return (rt && rt->clock) ? rt->clock->monotonic_seconds() : 0.0;
}

static myx_runtime *g_rt = nullptr;

/* forward: API function implementations */
static void api_log(int level, const char *tag, const char *fmt, ...);
static myx_world *api_world_create(void);
static myx_node api_world_add_node(myx_world *w, const char *name);
static void api_node_set_transform(myx_node n, float px,float py,float pz, float qx,float qy,float qz,float qw, float sx,float sy,float sz);
static void api_node_set_mesh(myx_node n, myx_mesh mesh);
static void api_node_set_material(myx_node n, myx_material mat);
static myx_mesh api_mesh_box(float w, float h, float d);
static myx_mesh api_mesh_cube(float side);
static myx_mesh api_mesh_plane(float w, float d);
static myx_mesh api_mesh_sphere(float radius, int segments, int rings);
static myx_mesh api_mesh_cylinder(float radius, float height, int segments);
static myx_mesh api_mesh_cone(float base_radius, float height, int segments);
static myx_mesh api_mesh_torus(float major_radius, float minor_radius, int major_segments, int minor_segments);
static myx_material api_material_create_ex(float r, float g, float b, int shading_mode, float opacity);
static int api_material_set_opacity(myx_material m, float opacity);
static int api_material_set_blend(myx_material m, int alpha_blend);
static myx_texture api_texture_create_png(const void *bytes, size_t length);
static int api_texture_size(const myx_texture t, int *w, int *h);
static void api_node_set_position(myx_node n, float x, float y, float z);
static void api_node_get_position(const myx_node n, float out_xyz[3]);
static void api_node_set_scale(myx_node n, float sx, float sy, float sz);
static void api_node_set_euler(myx_node n, float pitch, float yaw, float roll);
static int api_node_set_parent(myx_node n, myx_node parent);
static myx_node api_world_find_node(myx_world *w, const char *name);
static void api_camera_set_position(float x, float y, float z);
static void api_camera_get_position(float out_xyz[3]);
static void api_camera_set_fov(float fov_y_deg);
static void api_camera_orbit(float tx, float ty, float tz, float distance, float yaw, float pitch);
static int api_get_frame_stats(myx_frame_stats *out);
static int api_lighting_set_point(myx_world *w, int index, float x, float y, float z, float r, float g, float b);
static int api_lighting_set_directional(myx_world *w, int index, float dx, float dy, float dz, float r, float g, float b);
static int api_lighting_counts(myx_world *w, int *directional, int *point);
static myx_material api_material_create(float r, float g, float b, int gouraud);
static void api_material_set_texture(myx_material m, myx_texture t);
static myx_texture api_texture_create(const uint8_t *rgba, int w, int h);
static void api_texture_update(myx_texture t, const uint8_t *rgba, int w, int h);
static void api_camera_perspective(float fov_y_deg, float aspect, float near, float far);
static void api_camera_look_at(float ex,float ey,float ez, float tx,float ty,float tz, float ux,float uy,float uz);
static const myx_character *api_get_active_character(void);
static myx_node api_build_character_model(myx_world *w, const myx_character *c, float scale);
static int api_get_part_skin(const myx_character *c, int part, const uint8_t **out_rgba, int *w, int *h);
static void api_input_get_move(float *fwd, float *strafe);
static int api_input_is_down(int action);
static myx_save *api_save_open(const char *name);
static size_t api_save_read(myx_save *s, const char *key, void *buf, size_t cap);
static int api_save_write(myx_save *s, const char *key, const void *buf, size_t len);
static int api_save_list(myx_save *s, char keys[][64], int max_keys);
static int api_save_delete(myx_save *s, const char *key);
static void api_save_close(myx_save *s);
static int api_present(void);
static double api_get_time(void);
static int api_audio_play_sfx(const char *name);
static int api_audio_play_music(const char *name, int loop);
static void api_audio_set_volume(float v);

/* physics / raycasting (Game API tail) */
static void api_physics_set_gravity(myx_world *w, float x, float y, float z);
static void api_physics_set_fixed_timestep(myx_world *w, float dt, int max_substeps);
static void api_physics_set_solver_iterations(myx_world *w, int iterations);
static myx_body api_body_create_box(myx_world *w, myx_node node, float hx, float hy, float hz, float mass);
static myx_body api_body_create_sphere(myx_world *w, myx_node node, float radius, float mass);
static void api_body_destroy(myx_body b);
static void api_body_set_mass(myx_body b, float mass);
static void api_body_set_static(myx_body b, int is_static);
static void api_body_set_kinematic(myx_body b, int is_kinematic);
static void api_body_set_position(myx_body b, float x, float y, float z);
static void api_body_set_rotation(myx_body b, float qx, float qy, float qz, float qw);
static void api_body_get_position(myx_body b, float out[3]);
static void api_body_get_rotation(myx_body b, float out[4]);
static void api_body_set_linear_velocity(myx_body b, float x, float y, float z);
static void api_body_set_angular_velocity(myx_body b, float x, float y, float z);
static void api_body_get_linear_velocity(myx_body b, float out[3]);
static void api_body_set_damping(myx_body b, float linear, float angular);
static void api_body_set_gravity_scale(myx_body b, float scale);
static void api_body_set_restitution(myx_body b, float restitution);
static void api_body_set_friction(myx_body b, float friction);
static void api_body_apply_force(myx_body b, float x, float y, float z);
static void api_body_apply_impulse(myx_body b, float x, float y, float z);
static void api_body_apply_torque(myx_body b, float x, float y, float z);
static void api_body_apply_impulse_at(myx_body b, float ix, float iy, float iz, float px, float py, float pz);
static int api_physics_step(myx_world *w, float frame_dt);
static myx_rope api_physics_create_rope(myx_world *w, myx_body a, myx_body b,
                                        const float anchor_a[3], const float anchor_b[3],
                                        float length, int iterations, int segments);
static void api_rope_set_length(myx_rope r, float length);
static void api_rope_set_iterations(myx_rope r, int iterations);
static void api_rope_set_damping(myx_rope r, float damping);
static void api_rope_set_stiffness(myx_rope r, float stiffness);
static int api_rope_is_taut(myx_rope r);
static void api_rope_destroy(myx_rope r);
static int api_world_raycast(myx_world *w, const myx_ray *ray, myx_raycast_hit *out);
static int api_world_raycast_all(myx_world *w, const myx_ray *ray, myx_raycast_hit *out, int max_hits);
static void api_physics_set_auto_step(myx_world *w, int enabled);
static int api_physics_auto_step_enabled(myx_world *w);
static float api_physics_simulated_time(myx_world *w);
static float api_get_delta_time(void);

static myx_particle_emitter api_particle_emitter_create(myx_world *w, const myx_particle_emitter_desc *desc);
static void api_particle_emitter_destroy(myx_particle_emitter e);
static int api_particle_emitter_burst(myx_particle_emitter e, int count);
static void api_particle_emitter_pause(myx_particle_emitter e);
static void api_particle_emitter_resume(myx_particle_emitter e);
static void api_particle_emitter_clear(myx_particle_emitter e);
static void api_particle_emitter_reset(myx_particle_emitter e, uint64_t seed);
static void api_particle_emitter_set_emitting(myx_particle_emitter e, int on);
static void api_particle_emitter_set_position(myx_particle_emitter e, float x, float y, float z);
static int api_particle_emitter_count(myx_particle_emitter e);
static int api_particle_emitter_capacity(myx_particle_emitter e);
static int api_particle_emitter_is_gpu_simulated(myx_particle_emitter e);
static int api_particle_emitter_gpu_count(myx_particle_emitter e);
static void api_particle_system_update(myx_world *w, float dt);
static void api_particle_system_set_gravity(myx_world *w, float x, float y, float z);
static void api_particle_system_set_paused(myx_world *w, int paused);
static myx_decal api_decal_create(myx_world *w, const myx_decal_desc *desc);
static myx_decal api_decal_create_raycast(myx_world *w, const myx_ray *ray, const myx_decal_desc *desc);
static void api_decal_destroy(myx_decal d);
static void api_decal_set_opacity(myx_decal d, float opacity);
static int api_decal_count(myx_world *w);


/* ----------------------------- box mesh ----------------------------- */
static m3_mesh *build_box_mesh(float w, float h, float d) {
    float hx = w * 0.5f, hy = h * 0.5f, hz = d * 0.5f;
    /* 6 faces, each 4 CCW-outward verts: pos, normal, uv. Standard layout. */
    struct V { float p[3]; float n[3]; float uv[2]; };
    V v[24]; int vi = 0;
    auto face = [&](float nx,float ny,float nz,
                    float a0,float a1,float a2, float b0,float b1,float b2,
                    float c0,float c1,float c2, float d0,float d1,float d2) {
        v[vi++] = { {a0,a1,a2}, {nx,ny,nz}, {0,0} };
        v[vi++] = { {b0,b1,b2}, {nx,ny,nz}, {1,0} };
        v[vi++] = { {c0,c1,c2}, {nx,ny,nz}, {1,1} };
        v[vi++] = { {d0,d1,d2}, {nx,ny,nz}, {0,1} };
    };
    face( 1,0,0,  hx,-hy,-hz,  hx,-hy, hz,  hx, hy, hz,  hx, hy,-hz);
    face(-1,0,0, -hx,-hy, hz, -hx,-hy,-hz, -hx, hy,-hz, -hx, hy, hz);
    face(0, 1,0, -hx, hy,-hz,  hx, hy,-hz,  hx, hy, hz, -hx, hy, hz);
    face(0,-1,0, -hx,-hy, hz,  hx,-hy, hz,  hx,-hy,-hz, -hx,-hy,-hz);
    face(0,0, 1, -hx,-hy, hz,  hx,-hy, hz,  hx, hy, hz, -hx, hy, hz);
    face(0,0,-1,  hx,-hy,-hz, -hx,-hy,-hz, -hx, hy,-hz,  hx, hy,-hz);

    uint32_t idx[36]; int ii = 0;
    for (int f = 0; f < 6; f++) { uint32_t b = (uint32_t)f * 4;
        idx[ii++] = b; idx[ii++] = b+1; idx[ii++] = b+2;
        idx[ii++] = b; idx[ii++] = b+2; idx[ii++] = b+3; }

    m3_vec3 *positions = (m3_vec3 *)malloc(24 * sizeof(m3_vec3));
    m3_vec3 *normals   = (m3_vec3 *)malloc(24 * sizeof(m3_vec3));
    float   *uvs       = (float *)malloc(24 * 2 * sizeof(float));
    uint32_t *indices  = (uint32_t *)malloc(36 * sizeof(uint32_t));
    if (!positions || !normals || !uvs || !indices) {
        free(positions); free(normals); free(uvs); free(indices); return nullptr;
    }
    for (int i = 0; i < 24; i++) {
        positions[i] = (m3_vec3){ v[i].p[0], v[i].p[1], v[i].p[2] };
        normals[i]   = (m3_vec3){ v[i].n[0], v[i].n[1], v[i].n[2] };
        uvs[i*2+0] = v[i].uv[0]; uvs[i*2+1] = v[i].uv[1];
    }
    for (int i = 0; i < 36; i++) indices[i] = idx[i];

    m3_mesh_desc desc = {};
    desc.positions = positions; desc.normals = normals; desc.uvs = uvs;
    desc.indices = indices; desc.vertex_count = 24; desc.index_count = 36;
    m3_mesh *m = m3_mesh_create_with_uvs(&desc);
    free(positions); free(normals); free(uvs); free(indices);
    return m;
}

/* ----------------------------- character model ----------------------------- */
/* Build a six-part humanoid + hat into the world's scene. Returns the root node.
 * The character's body shape (height, width, depth, head, arms, legs) scales
 * the parts around a ground point at y=0; `scale` is the height in world
 * units for a body with height=1.0. */
static myx_node api_build_character_model(myx_world *w, const myx_character *c, float scale) {
    if (!g_rt || !w || !w->scene || !c) return nullptr;
    myx_world *world = &g_rt->world;
    float s = scale / 1.8f; /* base humanoid is ~1.8 units tall */
    if (!(s > 0.0f)) return nullptr;

    myx_body_shape body;
    myx_character_get_body_shape(c, &body);
    const float H = body.height;
    const float W = body.width;
    const float D = body.depth;
    const float HD = body.head;

    /* Vertical stack from the ground up: legs -> torso -> head. */
    const float leg_h   = 0.70f * s * H * body.legs;
    const float torso_h = 0.70f * s * H;
    const float arm_h   = 0.60f * s * H * body.arms;
    const float head_sz = 0.42f * s * H * HD;
    const float torso_w = 0.60f * s * W;
    const float torso_d = 0.30f * s * D;
    const float arm_w   = 0.18f * s * W;
    const float arm_d   = 0.18f * s * D;
    const float leg_w   = 0.22f * s * W;
    const float leg_d   = 0.22f * s * D;
    const float torso_y = leg_h + torso_h * 0.5f;
    const float head_y  = leg_h + torso_h + head_sz * 0.5f;
    const float head_top = leg_h + torso_h + head_sz;
    const float arm_y   = leg_h + torso_h - arm_h * 0.5f; /* hangs from shoulder */
    const float arm_x   = torso_w * 0.5f + arm_w * 0.5f + 0.03f * s * W;
    const float leg_y   = leg_h * 0.5f;
    const float leg_x   = 0.15f * s * W;

    m3_node *root = m3_scene_add_node(w->scene, "character");
    if (!root) return nullptr;

    const char *part_names[6] = { "head","torso","left_arm","right_arm","left_leg","right_leg" };
    float part_pos[6][3] = {
        {0.0f,       head_y, 0.0f},   /* head */
        {0.0f,       torso_y, 0.0f},  /* torso */
        {-arm_x,     arm_y, 0.0f},    /* left arm */
        { arm_x,     arm_y, 0.0f},    /* right arm */
        {-leg_x,     leg_y, 0.0f},    /* left leg */
        { leg_x,     leg_y, 0.0f},    /* right leg */
    };
    float part_size[6][3] = {
        {head_sz, head_sz, head_sz},
        {torso_w, torso_h, torso_d},
        {arm_w, arm_h, arm_d},
        {arm_w, arm_h, arm_d},
        {leg_w, leg_h, leg_d},
        {leg_w, leg_h, leg_d},
    };

    for (int p = 0; p < 6; p++) {
        const uint8_t *skin = myx_character_skin(c, (myx_part)p);
        m3_mesh *mesh = build_box_mesh(part_size[p][0], part_size[p][1], part_size[p][2]);
        if (!mesh) continue;
        world->meshes.push_back(mesh);
        m3_material *mat = m3_material_create(M3_VEC3(1,1,1), M3_SHADING_GOURAUD);
        world->materials.push_back(mat);
        TextureWrap *tw = (TextureWrap *)malloc(sizeof(TextureWrap));
        if (!tw) continue;
        tw->w = MYX_SKIN_W; tw->h = MYX_SKIN_H;
        tw->rgba = (uint8_t *)malloc(MYX_SKIN_BYTES);
        if (!tw->rgba) { free(tw); continue; }
        memcpy(tw->rgba, skin, MYX_SKIN_BYTES);
        m3_texture_desc td = {};
        td.pixels = tw->rgba; td.width = MYX_SKIN_W; td.height = MYX_SKIN_H; td.format = M3_TEXTURE_RGBA8;
        tw->tex = m3_texture_create(&td);
        world->textures.push_back(tw);
        m3_material_set_texture(mat, tw->tex);

        m3_node *node = m3_scene_add_node(w->scene, part_names[p]);
        m3_node_add_child(root, node);
        m3_node_set_position(node, M3_VEC3(part_pos[p][0], part_pos[p][1], part_pos[p][2]));
        m3_node_set_drawable(node, mesh, mat);
    }

    /* Hat: scales with the head (height x head size) and sits on its top. */
    myx_hat hat = myx_character_hat(c);
    float tint[3]; myx_character_hat_tint(c, tint);
    const float hs = s * H * HD; /* head size factor, 0.42*hs = head edge */
    if (hat == MYX_HAT_COWBOY) {
        m3_material *mat = m3_material_create(M3_VEC3(0.55f*tint[0],0.36f*tint[1],0.18f*tint[2]), M3_SHADING_FLAT);
        world->materials.push_back(mat);
        m3_mesh *crown = build_box_mesh(0.42f*hs, 0.30f*hs, 0.42f*hs);
        m3_mesh *brim  = build_box_mesh(0.72f*hs, 0.06f*hs, 0.72f*hs);
        world->meshes.push_back(crown); world->meshes.push_back(brim);
        m3_node *n1 = m3_scene_add_node(w->scene, "hat_crown");
        m3_node_add_child(root, n1);
        m3_node_set_position(n1, M3_VEC3(0, head_top + 0.15f*hs, 0));
        m3_node_set_drawable(n1, crown, mat);
        m3_node *n2 = m3_scene_add_node(w->scene, "hat_brim");
        m3_node_add_child(root, n2);
        m3_node_set_position(n2, M3_VEC3(0, head_top, 0));
        m3_node_set_drawable(n2, brim, mat);
    } else if (hat == MYX_HAT_HEAD_CUBE) {
        /* Plain cube sitting on/around the head; tinted; overlaps the head skin. */
        m3_material *mat = m3_material_create(M3_VEC3(0.7f*tint[0],0.7f*tint[1],0.7f*tint[2]), M3_SHADING_FLAT);
        world->materials.push_back(mat);
        m3_mesh *cube = build_box_mesh(0.46f*hs, 0.46f*hs, 0.46f*hs);
        world->meshes.push_back(cube);
        m3_node *n = m3_scene_add_node(w->scene, "hat_cube");
        m3_node_add_child(root, n);
        m3_node_set_position(n, M3_VEC3(0, head_y, 0));
        m3_node_set_drawable(n, cube, mat);
    } else if (hat == MYX_HAT_TOP_HAT) {
        /* Tall brimmed hat: dark crown + brim, tinted. */
        m3_material *mat = m3_material_create(M3_VEC3(0.14f*tint[0],0.14f*tint[1],0.16f*tint[2]), M3_SHADING_FLAT);
        world->materials.push_back(mat);
        m3_mesh *crown = build_box_mesh(0.36f*hs, 0.52f*hs, 0.36f*hs);
        m3_mesh *brim  = build_box_mesh(0.58f*hs, 0.06f*hs, 0.58f*hs);
        m3_mesh *band  = build_box_mesh(0.38f*hs, 0.10f*hs, 0.38f*hs);
        world->meshes.push_back(crown); world->meshes.push_back(brim); world->meshes.push_back(band);
        m3_material *band_mat = m3_material_create(M3_VEC3(0.75f*tint[0],0.15f*tint[1],0.18f*tint[2]), M3_SHADING_FLAT);
        world->materials.push_back(band_mat);
        m3_node *n1 = m3_scene_add_node(w->scene, "hat_crown");
        m3_node_add_child(root, n1);
        m3_node_set_position(n1, M3_VEC3(0, head_top + 0.26f*hs, 0));
        m3_node_set_drawable(n1, crown, mat);
        m3_node *n2 = m3_scene_add_node(w->scene, "hat_brim");
        m3_node_add_child(root, n2);
        m3_node_set_position(n2, M3_VEC3(0, head_top + 0.03f*hs, 0));
        m3_node_set_drawable(n2, brim, mat);
        m3_node *n3 = m3_scene_add_node(w->scene, "hat_band");
        m3_node_add_child(root, n3);
        m3_node_set_position(n3, M3_VEC3(0, head_top + 0.08f*hs, 0));
        m3_node_set_drawable(n3, band, band_mat);
    } else if (hat == MYX_HAT_CAP) {
        /* Baseball-style cap: dome on the head + visor in front (-Z is front). */
        m3_material *mat = m3_material_create(M3_VEC3(0.85f*tint[0],0.20f*tint[1],0.20f*tint[2]), M3_SHADING_FLAT);
        world->materials.push_back(mat);
        m3_mesh *dome  = build_box_mesh(0.40f*hs, 0.16f*hs, 0.40f*hs);
        m3_mesh *visor = build_box_mesh(0.34f*hs, 0.04f*hs, 0.22f*hs);
        world->meshes.push_back(dome); world->meshes.push_back(visor);
        m3_node *n1 = m3_scene_add_node(w->scene, "hat_dome");
        m3_node_add_child(root, n1);
        m3_node_set_position(n1, M3_VEC3(0, head_top + 0.08f*hs, 0));
        m3_node_set_drawable(n1, dome, mat);
        m3_node *n2 = m3_scene_add_node(w->scene, "hat_visor");
        m3_node_add_child(root, n2);
        m3_node_set_position(n2, M3_VEC3(0, head_top + 0.02f*hs, -0.27f*hs));
        m3_node_set_drawable(n2, visor, mat);
    } else if (hat == MYX_HAT_CROWN) {
        /* Golden crown: a band plus four corner points, tinted gold. */
        m3_material *mat = m3_material_create(M3_VEC3(0.95f*tint[0],0.78f*tint[1],0.20f*tint[2]), M3_SHADING_FLAT);
        world->materials.push_back(mat);
        m3_mesh *band = build_box_mesh(0.38f*hs, 0.14f*hs, 0.38f*hs);
        world->meshes.push_back(band);
        m3_node *nb = m3_scene_add_node(w->scene, "hat_band");
        m3_node_add_child(root, nb);
        m3_node_set_position(nb, M3_VEC3(0, head_top + 0.07f*hs, 0));
        m3_node_set_drawable(nb, band, mat);
        m3_mesh *point = build_box_mesh(0.10f*hs, 0.14f*hs, 0.10f*hs);
        world->meshes.push_back(point);
        const float px[4] = { -0.14f, 0.14f, -0.14f, 0.14f };
        const float pz[4] = { -0.14f, -0.14f, 0.14f, 0.14f };
        const char *pn[4] = { "hat_point_fl", "hat_point_fr", "hat_point_bl", "hat_point_br" };
        for (int i = 0; i < 4; i++) {
            m3_node *np = m3_scene_add_node(w->scene, pn[i]);
            m3_node_add_child(root, np);
            m3_node_set_position(np, M3_VEC3(px[i]*hs, head_top + 0.19f*hs, pz[i]*hs));
            m3_node_set_drawable(np, point, mat);
        }
    }
    return (myx_node)root;
}

/* ----------------------------- API impls ----------------------------- */
static void api_log(int level, const char *tag, const char *fmt, ...) {
    static const char *names[] = { "DEBUG", "INFO", "WARN", "ERROR" };
    const char *sev = (level >= 0 && level <= 3) ? names[level] : "LOG";
    std::fprintf(stdout, "[myx:%s] %s: ", sev, tag ? tag : "game");
    va_list ap;
    va_start(ap, fmt);
    std::vfprintf(stdout, fmt ? fmt : "", ap);
    va_end(ap);
    std::fputc('\n', stdout);
    std::fflush(stdout);
}

static myx_world *api_world_create(void) {
    if (!g_rt) return nullptr;
    myx_world *w = &g_rt->world;
    /* reset world: frees the previous scene, camera, meshes, materials,
     * textures (no leaks on repeated world_create) */
    world_reset(w, g_rt ? g_rt->renderer : nullptr);
    w->scene = m3_scene_create();
    float aspect = g_rt->display.valid() ? g_rt->display.aspect() : 1.0f;
    w->camera = m3_camera_create(50.0f, aspect, 0.1f, 100.0f);
    m3_lighting_init(&w->light);
    m3_lighting_set_ambient(&w->light, M3_VEC3(0.35f,0.35f,0.4f));
    m3_lighting_add_directional(&w->light, M3_VEC3(0.4f,1.0f,0.6f), M3_VEC3(1.0f,0.95f,0.9f));
    m3_lighting_add_directional(&w->light, M3_VEC3(-0.5f,0.3f,-0.6f), M3_VEC3(0.4f,0.45f,0.6f));
    m3_vec3 p=m3_camera_position(w->camera); m3_quat q=m3_camera_rotation(w->camera);
    myx::CameraState c; c.position={p.x,p.y,p.z}; c.rotation_xyzw[0]=q.x;c.rotation_xyzw[1]=q.y;c.rotation_xyzw[2]=q.z;c.rotation_xyzw[3]=q.w;c.valid=true;
    g_rt->input.set_camera(c);
    return (myx_world *)w;
}

static myx_node api_world_add_node(myx_world *w, const char *name) {
    if (!w || !w->scene) return nullptr;
    return (myx_node)m3_scene_add_node(w->scene, name ? name : "node");
}

static void api_node_set_transform(myx_node n, float px,float py,float pz,
                                  float qx,float qy,float qz,float qw,
                                  float sx,float sy,float sz) {
    if (!n) return;
    m3_node_set_transform((m3_node*)n, M3_VEC3(px,py,pz), M3_QUAT(qx,qy,qz,qw), M3_VEC3(sx,sy,sz));
}

static void api_node_set_mesh(myx_node n, myx_mesh mesh) {
    if (!n) return;
    m3_node_set_drawable((m3_node*)n, (m3_mesh*)mesh, m3_node_material((m3_node*)n));
}
static void api_node_set_material(myx_node n, myx_material mat) {
    if (!n) return;
    m3_node_set_drawable((m3_node*)n, m3_node_mesh((m3_node*)n), (m3_material*)mat);
}
static void api_node_set_position(myx_node n, float x, float y, float z) {
    if (n) m3_node_set_position((m3_node *)n, M3_VEC3(x, y, z));
}
static void api_node_get_position(const myx_node n, float out_xyz[3]) {
    if (!out_xyz) return;
    m3_vec3 p = M3_VEC3(0.0f, 0.0f, 0.0f);
    if (n) m3_node_get_transform((const m3_node *)n, &p, nullptr, nullptr);
    out_xyz[0] = p.x; out_xyz[1] = p.y; out_xyz[2] = p.z;
}
static void api_node_set_scale(myx_node n, float sx, float sy, float sz) {
    if (!n) return;
    m3_vec3 pos, scale; m3_quat rot;
    m3_node_get_transform((m3_node *)n, &pos, &rot, &scale);
    (void)scale;
    m3_node_set_transform((m3_node *)n, pos, rot, M3_VEC3(sx, sy, sz));
}
static void api_node_set_euler(myx_node n, float pitch, float yaw, float roll) {
    if (n) m3_node_set_rotation_euler((m3_node *)n, pitch, yaw, roll);
}
static int api_node_set_parent(myx_node n, myx_node parent) {
    if (!n || !g_rt || !g_rt->world.scene) return 0;
    m3_node *p = parent ? (m3_node *)parent : m3_scene_root(g_rt->world.scene);
    if (!p) return 0;
    /* m3_node_add_child detaches from the previous parent and returns parent. */
    return m3_node_add_child(p, (m3_node *)n) ? 1 : 0;
}
static myx_node api_world_find_node(myx_world *w, const char *name) {
    if (!w || !w->scene || !name || !*name) return nullptr;
    return (myx_node)m3_scene_find(w->scene, name);
}

static myx_mesh api_mesh_box(float w, float h, float d) {
    if (!g_rt) return nullptr;
    m3_mesh *m = build_box_mesh(w,h,d);
    if (m) g_rt->world.meshes.push_back(m);
    return (myx_mesh)m;
}
static myx_mesh api_mesh_cube(float side) { return api_mesh_box(side, side, side); }
static myx_mesh api_mesh_plane(float w, float d) {
    if (!g_rt) return nullptr;
    m3_mesh *m = m3_mesh_plane(w, d);
    if (m) g_rt->world.meshes.push_back(m);
    return (myx_mesh)m;
}

/* ------------------------- procedural primitives ------------------------- */
/* All builders create positions, outward normals, UVs and CCW triangles and
 * are centred at the origin with +Y up. Segment counts are clamped. */
struct PrimVerts {
    std::vector<m3_vec3> pos, nrm;
    std::vector<float> uv;
    std::vector<uint32_t> idx;
    uint32_t add(float px, float py, float pz, float nx, float ny, float nz, float u, float v) {
        pos.push_back(M3_VEC3(px, py, pz));
        nrm.push_back(M3_VEC3(nx, ny, nz));
        uv.push_back(u); uv.push_back(v);
        return (uint32_t)pos.size() - 1;
    }
};
static m3_mesh *finish_prim(PrimVerts &p) {
    if (p.pos.empty() || p.pos.size() != p.nrm.size() || p.uv.size() != p.pos.size() * 2 ||
        p.idx.empty() || (p.idx.size() % 3) != 0)
        return nullptr;
    m3_mesh_desc desc = {};
    desc.positions = p.pos.data();
    desc.normals = p.nrm.data();
    desc.uvs = p.uv.data();
    desc.indices = p.idx.data();
    desc.vertex_count = p.pos.size();
    desc.index_count = p.idx.size();
    return m3_mesh_create_with_uvs(&desc);
}
static int clamp_int(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }

static m3_mesh *build_sphere_mesh(float radius, int segments, int rings) {
    if (!(radius > 0.0f) || !std::isfinite(radius)) return nullptr;
    int S = clamp_int(segments, 3, 170), R = clamp_int(rings, 2, 128);
    PrimVerts p;
    for (int i = 0; i <= R; i++) {
        float theta = 3.14159265358979f * (float)i / (float)R;
        float y = std::cos(theta), rr = std::sin(theta);
        for (int j = 0; j <= S; j++) {
            float phi = 6.28318530717959f * (float)j / (float)S;
            float nx = rr * std::cos(phi), ny = y, nz = rr * std::sin(phi);
            p.add(radius * nx, radius * ny, radius * nz, nx, ny, nz,
                  (float)j / (float)S, (float)i / (float)R);
        }
    }
    for (int i = 0; i < R; i++)
        for (int j = 0; j < S; j++) {
            uint32_t a = (uint32_t)(i * (S + 1) + j), b = a + (uint32_t)(S + 1);
            p.idx.push_back(a); p.idx.push_back(a + 1); p.idx.push_back(b);
            p.idx.push_back(a + 1); p.idx.push_back(b + 1); p.idx.push_back(b);
        }
    return finish_prim(p);
}

static m3_mesh *build_cylinder_mesh(float radius, float height, int segments) {
    if (!(radius > 0.0f) || !(height > 0.0f) || !std::isfinite(radius) || !std::isfinite(height))
        return nullptr;
    int S = clamp_int(segments, 3, 256);
    float hy = height * 0.5f;
    PrimVerts p;
    /* side (smooth normals) */
    for (int j = 0; j <= S; j++) {
        float phi = 6.28318530717959f * (float)j / (float)S;
        float cx = std::cos(phi), cz = std::sin(phi);
        p.add(radius * cx, hy, radius * cz, cx, 0.0f, cz, (float)j / (float)S, 0.0f);
        p.add(radius * cx, -hy, radius * cz, cx, 0.0f, cz, (float)j / (float)S, 1.0f);
    }
    for (int j = 0; j < S; j++) {
        uint32_t top = (uint32_t)(j * 2), bot = top + 1;
        uint32_t top2 = top + 2, bot2 = bot + 2;
        p.idx.push_back(top); p.idx.push_back(top2); p.idx.push_back(bot);
        p.idx.push_back(top2); p.idx.push_back(bot2); p.idx.push_back(bot);
    }
    /* top cap (+Y) and bottom cap (-Y), each with its own vertices */
    uint32_t tc = p.add(0.0f, hy, 0.0f, 0.0f, 1.0f, 0.0f, 0.5f, 0.5f);
    uint32_t tb = (uint32_t)p.pos.size();
    for (int j = 0; j <= S; j++) {
        float phi = 6.28318530717959f * (float)j / (float)S;
        float cx = std::cos(phi), cz = std::sin(phi);
        p.add(radius * cx, hy, radius * cz, 0.0f, 1.0f, 0.0f, 0.5f + 0.5f * cx, 0.5f + 0.5f * cz);
    }
    for (int j = 0; j < S; j++) {
        p.idx.push_back(tc); p.idx.push_back(tb + (uint32_t)j + 1); p.idx.push_back(tb + (uint32_t)j);
    }
    uint32_t bc = p.add(0.0f, -hy, 0.0f, 0.0f, -1.0f, 0.0f, 0.5f, 0.5f);
    uint32_t bb = (uint32_t)p.pos.size();
    for (int j = 0; j <= S; j++) {
        float phi = 6.28318530717959f * (float)j / (float)S;
        float cx = std::cos(phi), cz = std::sin(phi);
        p.add(radius * cx, -hy, radius * cz, 0.0f, -1.0f, 0.0f, 0.5f + 0.5f * cx, 0.5f - 0.5f * cz);
    }
    for (int j = 0; j < S; j++) {
        p.idx.push_back(bc); p.idx.push_back(bb + (uint32_t)j); p.idx.push_back(bb + (uint32_t)j + 1);
    }
    return finish_prim(p);
}

static m3_mesh *build_cone_mesh(float base_radius, float height, int segments) {
    if (!(base_radius > 0.0f) || !(height > 0.0f) || !std::isfinite(base_radius) ||
        !std::isfinite(height))
        return nullptr;
    int S = clamp_int(segments, 3, 256);
    float hy = height * 0.5f;
    float slope_len = std::sqrt(height * height + base_radius * base_radius);
    PrimVerts p;
    /* side: one triangle per segment; apex gets the mid-angle normal */
    for (int j = 0; j < S; j++) {
        float p0 = 6.28318530717959f * (float)j / (float)S;
        float p1 = 6.28318530717959f * (float)(j + 1) / (float)S;
        float pm = (p0 + p1) * 0.5f;
        float c0 = std::cos(p0), s0 = std::sin(p0);
        float c1 = std::cos(p1), s1 = std::sin(p1);
        float cm = std::cos(pm), sm = std::sin(pm);
        uint32_t a = p.add(base_radius * c0, -hy, base_radius * s0,
                            c0 * height / slope_len, base_radius / slope_len, s0 * height / slope_len,
                            (float)j / (float)S, 1.0f);
        p.add(0.0f, hy, 0.0f,
              cm * height / slope_len, base_radius / slope_len, sm * height / slope_len,
              ((float)j + 0.5f) / (float)S, 0.0f);
        uint32_t b = p.add(base_radius * c1, -hy, base_radius * s1,
                           c1 * height / slope_len, base_radius / slope_len, s1 * height / slope_len,
                           (float)(j + 1) / (float)S, 1.0f);
        p.idx.push_back(a); p.idx.push_back(a + 1); p.idx.push_back(b);
    }
    /* base cap (-Y) */
    uint32_t bc = p.add(0.0f, -hy, 0.0f, 0.0f, -1.0f, 0.0f, 0.5f, 0.5f);
    uint32_t ring = (uint32_t)p.pos.size();
    for (int j = 0; j <= S; j++) {
        float phi = 6.28318530717959f * (float)j / (float)S;
        float cx = std::cos(phi), cz = std::sin(phi);
        p.add(base_radius * cx, -hy, base_radius * cz, 0.0f, -1.0f, 0.0f,
              0.5f + 0.5f * cx, 0.5f - 0.5f * cz);
    }
    for (int j = 0; j < S; j++) {
        p.idx.push_back(bc); p.idx.push_back(ring + (uint32_t)j); p.idx.push_back(ring + (uint32_t)j + 1);
    }
    return finish_prim(p);
}

static m3_mesh *build_torus_mesh(float major_radius, float minor_radius,
                                 int major_segments, int minor_segments) {
    if (!(major_radius > 0.0f) || !(minor_radius > 0.0f) || !std::isfinite(major_radius) ||
        !std::isfinite(minor_radius))
        return nullptr;
    int M = clamp_int(major_segments, 3, 256), N = clamp_int(minor_segments, 3, 128);
    PrimVerts p;
    for (int i = 0; i <= M; i++) {
        float u = 6.28318530717959f * (float)i / (float)M;
        float cu = std::cos(u), su = std::sin(u);
        for (int j = 0; j <= N; j++) {
            float v = 6.28318530717959f * (float)j / (float)N;
            float cv = std::cos(v), sv = std::sin(v);
            float nx = cv * cu, ny = sv, nz = cv * su;
            p.add((major_radius + minor_radius * cv) * cu, minor_radius * sv,
                  (major_radius + minor_radius * cv) * su,
                  nx, ny, nz, (float)i / (float)M, (float)j / (float)N);
        }
    }
    for (int i = 0; i < M; i++)
        for (int j = 0; j < N; j++) {
            uint32_t a = (uint32_t)(i * (N + 1) + j), b = a + (uint32_t)(N + 1);
            p.idx.push_back(a); p.idx.push_back(a + 1); p.idx.push_back(b);
            p.idx.push_back(b); p.idx.push_back(a + 1); p.idx.push_back(b + 1);
        }
    return finish_prim(p);
}

static myx_mesh finish_world_mesh(m3_mesh *m) {
    if (!m || !g_rt) { if (m) m3_mesh_destroy(m); return nullptr; }
    g_rt->world.meshes.push_back(m);
    return (myx_mesh)m;
}
static myx_mesh api_mesh_sphere(float radius, int segments, int rings) {
    if (!g_rt) return nullptr;
    return finish_world_mesh(build_sphere_mesh(radius, segments, rings));
}
static myx_mesh api_mesh_cylinder(float radius, float height, int segments) {
    if (!g_rt) return nullptr;
    return finish_world_mesh(build_cylinder_mesh(radius, height, segments));
}
static myx_mesh api_mesh_cone(float base_radius, float height, int segments) {
    if (!g_rt) return nullptr;
    return finish_world_mesh(build_cone_mesh(base_radius, height, segments));
}
static myx_mesh api_mesh_torus(float major_radius, float minor_radius, int major_segments, int minor_segments) {
    if (!g_rt) return nullptr;
    return finish_world_mesh(build_torus_mesh(major_radius, minor_radius, major_segments, minor_segments));
}

static myx_material api_material_create(float r, float g, float b, int gouraud) {
    if (!g_rt) return nullptr;
    m3_material *m = m3_material_create(M3_VEC3(r,g,b), gouraud ? M3_SHADING_GOURAUD : M3_SHADING_FLAT);
    if (m) g_rt->world.materials.push_back(m);
    return (myx_material)m;
}
static void api_material_set_texture(myx_material m, myx_texture t) {
    if (!g_rt || !m || !t || !((TextureWrap *)t)->tex) return;
    m3_material *material = (m3_material *)m;
    TextureWrap *texture = (TextureWrap *)t;
    auto &bindings = g_rt->world.bindings;
    auto binding = std::find_if(bindings.begin(), bindings.end(),
                                [material](const auto &entry) { return entry.first == material; });
    try {
        if (binding == bindings.end()) bindings.push_back({material, texture});
        else binding->second = texture;
    } catch (...) {
        return; /* keep the previous binding if bookkeeping cannot grow */
    }
    m3_material_set_texture(material, texture->tex);
}
static myx_material api_material_create_ex(float r, float g, float b, int shading_mode, float opacity) {
    if (!g_rt) return nullptr;
    m3_shading_mode mode = M3_SHADING_FLAT;
    if (shading_mode == MYX_SHADING_GOURAUD) mode = M3_SHADING_GOURAUD;
    else if (shading_mode == MYX_SHADING_UNLIT) mode = M3_SHADING_UNLIT;
    m3_material *m = m3_material_create(M3_VEC3(r, g, b), mode);
    if (!m) return nullptr;
    if (std::isfinite(opacity) && opacity < 1.0f) {
        float o = opacity < 0.0f ? 0.0f : opacity;
        if (m3_material_set_opacity(m, o)) m3_material_set_blend_mode(m, M3_BLEND_ALPHA);
    }
    g_rt->world.materials.push_back(m);
    return (myx_material)m;
}
static int api_material_set_opacity(myx_material m, float opacity) {
    if (!m || !std::isfinite(opacity) || opacity < 0.0f || opacity > 1.0f) return 0;
    m3_material *material = (m3_material *)m;
    if (!m3_material_set_opacity(material, opacity)) return 0;
    m3_material_set_blend_mode(material, opacity < 1.0f ? M3_BLEND_ALPHA : M3_BLEND_OPAQUE);
    return 1;
}
static int api_material_set_blend(myx_material m, int alpha_blend) {
    if (!m) return 0;
    m3_material_set_blend_mode((m3_material *)m, alpha_blend ? M3_BLEND_ALPHA : M3_BLEND_OPAQUE);
    return 1;
}
static bool rgba_byte_size(int w, int h, size_t *out_size) {
    if (w <= 0 || h <= 0 || !out_size) return false;
    size_t width = (size_t)w, height = (size_t)h;
    if (width > SIZE_MAX / 4 || height > SIZE_MAX / (width * 4)) return false;
    *out_size = width * height * 4;
    /* Do not pass an impossible object size to malloc (notably under ASan). */
    return *out_size <= (size_t)PTRDIFF_MAX;
}

static myx_texture api_texture_create(const uint8_t *rgba, int w, int h) {
    size_t bytes = 0;
    if (!g_rt || !rgba || !rgba_byte_size(w, h, &bytes)) return nullptr;
    TextureWrap *tw = (TextureWrap *)malloc(sizeof(TextureWrap));
    if (!tw) return nullptr;
    tw->tex = nullptr;
    tw->w = w; tw->h = h;
    tw->rgba = (uint8_t *)malloc(bytes);
    if (!tw->rgba) { free(tw); return nullptr; }
    memcpy(tw->rgba, rgba, bytes);
    m3_texture_desc td = {};
    td.pixels = tw->rgba; td.width = (uint32_t)w; td.height = (uint32_t)h; td.format = M3_TEXTURE_RGBA8;
    tw->tex = m3_texture_create(&td);
    if (!tw->tex) { free(tw->rgba); free(tw); return nullptr; }
    try {
        g_rt->world.textures.push_back(tw);
    } catch (...) {
        m3_texture_destroy(tw->tex);
        free(tw->rgba);
        free(tw);
        return nullptr;
    }
    return (myx_texture)tw;
}
static void api_texture_update(myx_texture t, const uint8_t *rgba, int w, int h) {
    size_t bytes = 0;
    if (!g_rt || !t || !rgba || !rgba_byte_size(w, h, &bytes)) return;
    TextureWrap *tw = (TextureWrap *)t;
    uint8_t *fresh = (uint8_t *)malloc(bytes);
    if (!fresh) return; /* keep the old texture on allocation failure */
    memcpy(fresh, rgba, bytes);
    m3_texture *ntex;
    m3_texture_desc td = {};
    td.pixels = fresh; td.width = (uint32_t)w; td.height = (uint32_t)h; td.format = M3_TEXTURE_RGBA8;
    ntex = m3_texture_create(&td);
    if (!ntex) { free(fresh); return; }
    if (g_rt->renderer) g_rt->renderer->texture_replaced(tw->tex);
    if (tw->tex) m3_texture_destroy(tw->tex);
    free(tw->rgba);
    tw->w = w; tw->h = h;
    tw->rgba = fresh;
    tw->tex = ntex;
    /* Mini3 owns a snapshot, while tw->rgba remains the owned source copy
     * used by the runtime's texture lifetime bookkeeping. */
    /* re-bind to any material that referenced this texture (ADR 0002) */
    for (auto &b : g_rt->world.bindings)
        if (b.second == tw) m3_material_set_texture(b.first, tw->tex);
}

static myx_texture api_texture_create_png(const void *bytes, size_t length) {
    if (!g_rt || !bytes || length == 0) return nullptr;
    int w = 0, h = 0;
    uint8_t *rgba = myx_png_decode(bytes, length, &w, &h);
    if (!rgba) return nullptr;
    myx_texture t = api_texture_create(rgba, w, h);
    free(rgba);
    return t;
}
static int api_texture_size(const myx_texture t, int *w, int *h) {
    if (!t || !g_rt) return 0;
    TextureWrap *tw = (TextureWrap *)t;
    if (w) *w = tw->w;
    if (h) *h = tw->h;
    return 1;
}

static void api_camera_perspective(float fov_y_deg, float aspect, float near, float far) {
    if (!g_rt || !g_rt->world.camera) return;
    m3_camera_set_fov(g_rt->world.camera, fov_y_deg);
    m3_camera_set_aspect(g_rt->world.camera, aspect);
    m3_camera_set_near_far(g_rt->world.camera, near, far);
}
static void api_camera_look_at(float ex,float ey,float ez, float tx,float ty,float tz, float ux,float uy,float uz) {
    if (!g_rt || !g_rt->world.camera) return;
    m3_camera_look_at(g_rt->world.camera, M3_VEC3(ex,ey,ez), M3_VEC3(tx,ty,tz), M3_VEC3(ux,uy,uz));
    m3_vec3 p=m3_camera_position(g_rt->world.camera); m3_quat q=m3_camera_rotation(g_rt->world.camera);
    myx::CameraState c; c.position={p.x,p.y,p.z}; c.rotation_xyzw[0]=q.x;c.rotation_xyzw[1]=q.y;c.rotation_xyzw[2]=q.z;c.rotation_xyzw[3]=q.w;c.valid=true;
    g_rt->input.set_camera(c);
}

static void api_camera_set_position(float x, float y, float z) {
    if (!g_rt || !g_rt->world.camera) return;
    m3_camera_set_position(g_rt->world.camera, M3_VEC3(x, y, z));
}
static void api_camera_get_position(float out_xyz[3]) {
    if (!out_xyz) return;
    if (!g_rt || !g_rt->world.camera) { out_xyz[0] = out_xyz[1] = out_xyz[2] = 0.0f; return; }
    m3_vec3 p = m3_camera_position(g_rt->world.camera);
    out_xyz[0] = p.x; out_xyz[1] = p.y; out_xyz[2] = p.z;
}
static void api_camera_set_fov(float fov_y_deg) {
    if (g_rt && g_rt->world.camera) m3_camera_set_fov(g_rt->world.camera, fov_y_deg);
}
static void api_camera_orbit(float tx, float ty, float tz, float distance, float yaw, float pitch) {
    if (!g_rt || !g_rt->world.camera) return;
    if (!std::isfinite(distance) || distance < 0.01f) distance = 0.01f;
    if (pitch > 1.55f) pitch = 1.55f;
    if (pitch < -1.55f) pitch = -1.55f;
    if (!std::isfinite(yaw)) yaw = 0.0f;
    float cp = std::cos(pitch);
    float ex = tx + distance * std::sin(yaw) * cp;
    float ey = ty + distance * std::sin(pitch);
    float ez = tz + distance * std::cos(yaw) * cp;
    m3_camera_look_at(g_rt->world.camera, M3_VEC3(ex, ey, ez), M3_VEC3(tx, ty, tz),
                      M3_VEC3(0.0f, 1.0f, 0.0f));
    m3_vec3 p = m3_camera_position(g_rt->world.camera);
    m3_quat q = m3_camera_rotation(g_rt->world.camera);
    myx::CameraState c; c.position = {p.x, p.y, p.z};
    c.rotation_xyzw[0] = q.x; c.rotation_xyzw[1] = q.y;
    c.rotation_xyzw[2] = q.z; c.rotation_xyzw[3] = q.w; c.valid = true;
    g_rt->input.set_camera(c);
}

static const myx_character *api_get_active_character(void) {
    return g_rt ? g_rt->character : nullptr;
}
static int api_get_part_skin(const myx_character *c, int part, const uint8_t **out_rgba, int *w, int *h) {
    if (!c || part < 0 || part >= MYX_PART_COUNT) return 0;
    const uint8_t *skin = myx_character_skin(c, (myx_part)part);
    if (!skin) return 0;
    if (out_rgba) *out_rgba = skin;
    if (w) *w = MYX_SKIN_W;
    if (h) *h = MYX_SKIN_H;
    return 1;
}
/* Body shape accessors for games. The setter edits the runtime-owned active
 * character in place (clamped, undoable) and applies on the next
 * build_character_model call. */
static int api_character_get_body_shape(const myx_character *c, float out_shape[MYX_BODY_FIELDS]) {
    if (!c || !out_shape) return 0;
    myx_character_get_body_fields(c, out_shape);
    return 1;
}
static int api_character_set_body_shape(const myx_character *c, float height, float width,
                                        float depth, float head, float arms, float legs) {
    if (!c) return 0;
    float fields[MYX_BODY_FIELDS] = { height, width, depth, head, arms, legs };
    myx_character_set_body_fields(const_cast<myx_character *>(c), fields);
    return 1;
}

static void api_input_get_move(float *fwd, float *strafe) {
    if (!g_rt) { *fwd = 0; *strafe = 0; return; }
    *fwd = g_rt->move_fwd; *strafe = g_rt->move_strafe;
}
static int api_input_is_down(int action) {
    if (!g_rt || action < 0 || action >= 8) return 0;
    return g_rt->action_down[action];
}
static void api_input_copy(const myx::InputEvent &src,const myx::InputContext &ctx,myx_input_event *e,myx_input_context *c) {
    std::memset(e,0,sizeof(*e)); e->struct_size=sizeof(*e); e->kind=(int32_t)src.kind; e->phase=(int32_t)src.phase;
    e->direction[0]=src.direction.x;e->direction[1]=src.direction.y;e->direction[2]=src.direction.z;
    e->amount=src.amount;e->scalar=src.scalar;e->active=src.active?1:0;
    e->control=src.control.c_str();e->custom_type=src.custom_type.c_str();e->method_id=src.method_id.c_str();e->player_id=src.player_id.c_str();e->device=src.device.c_str();
    e->sequence=src.sequence;e->timestamp_seconds=src.timestamp_seconds;e->custom_data=src.custom.empty()?nullptr:src.custom.data();e->custom_size=src.custom.size();
    std::memset(c,0,sizeof(*c));
    c->camera_position[0]=ctx.ccam.position.x;c->camera_position[1]=ctx.ccam.position.y;c->camera_position[2]=ctx.ccam.position.z;
    for(int i=0;i<4;i++)c->camera_rotation_xyzw[i]=ctx.ccam.rotation_xyzw[i];
    c->camera_valid=ctx.ccam.valid?1:0;c->frame=ctx.frame;c->time_seconds=ctx.time_seconds;
}
static uint64_t api_input_subscribe(myx_input_subscriber_fn callback,void *user) {
    if(!g_rt||!callback)return 0;
    return g_rt->input.subscribe([callback,user](const myx::InputEvent &event,const myx::InputContext &context) {
        myx_input_event e; myx_input_context c; api_input_copy(event,context,&e,&c); callback(&e,&c,user);
    });
}
static uint64_t api_input_intercept(int priority,myx_input_interceptor_fn callback,void *user) {
    if(!g_rt||!callback)return 0;
    return g_rt->input.add_interceptor(priority,[callback,user](myx::InputEvent &event,const myx::InputContext &context) {
        myx_input_event e; myx_input_context c; api_input_copy(event,context,&e,&c); int result=callback(&e,&c,user);
        event.direction={e.direction[0],e.direction[1],e.direction[2]};event.amount=e.amount;event.scalar=e.scalar;
        event.active=e.active!=0;
        if(e.phase>=MYX_INPUT_PRESSED&&e.phase<=MYX_INPUT_VALUE) event.phase=(myx::InputPhase)e.phase;
        if(e.remap_control) { size_t n=strnlen(e.remap_control,256); if(n>0&&n<256) event.control.assign(e.remap_control,n); }
        return result==MYX_INPUT_CONSUME?myx::InputDisposition::CONSUME:myx::InputDisposition::PASS;
    });
}
static void api_input_unsubscribe(uint64_t token) { if(g_rt&&token)g_rt->input.unsubscribe(token); }
static void api_input_set_policy(myx_input_policy policy) {
    if(!g_rt || policy<MYX_INPUT_POLICY_OPEN || policy>MYX_INPUT_POLICY_NONE) return;
    g_rt->input.set_policy((myx::InputPolicy)policy);
}
static myx_input_policy api_input_get_policy(void) {
    return g_rt ? (myx_input_policy)g_rt->input.policy() : MYX_INPUT_POLICY_RESTRICTED;
}
static int api_input_register_custom_type(const char *type_id) {
    return g_rt&&type_id&&g_rt->input.register_custom_type(type_id)?1:0;
}
static bool input_id_valid(const char *s) {
    if(!s||!*s||std::strlen(s)>127) return false;
    for(const unsigned char *p=(const unsigned char*)s;*p;++p) if(*p<0x20||*p==0x7f) return false;
    return true;
}
static int api_input_method_register(const char *id,const char *name,int allowed,int configurable) {
    if(!g_rt||!input_id_valid(id)||!input_id_valid(name)||g_rt->game_input_methods.count(id)) return 0;
    auto method=std::make_unique<RuntimeInputMethod>(id,name); auto *raw=method.get();
    if(!g_rt->input.register_method(id,std::move(method),allowed!=0,configurable!=0)) return 0;
    g_rt->game_input_methods.emplace(id,raw); return 1;
}
static int api_input_method_attach(const char *id,const char *player) {
    return g_rt&&input_id_valid(id)&&input_id_valid(player)&&g_rt->input.attach(id,player)?1:0;
}
static int api_input_method_detach(const char *id,const char *player) {
    return g_rt&&input_id_valid(id)&&input_id_valid(player)&&g_rt->input.detach(id,player)?1:0;
}
static int api_input_method_remove(const char *id) {
    if(!g_rt||!input_id_valid(id)||!g_rt->input.remove_method(id)) return 0;
    g_rt->game_input_methods.erase(id); return 1;
}
static int api_input_method_emit(const char *id,const char *player,const myx_input_event *src) {
    if(!g_rt||!input_id_valid(id)||!input_id_valid(player)||!src||src->struct_size<sizeof(myx_input_event)||
       src->kind<MYX_INPUT_DIRECTION_2D||src->kind>MYX_INPUT_CUSTOM||src->phase<MYX_INPUT_PRESSED||src->phase>MYX_INPUT_VALUE||
       src->custom_size>1024*1024||(src->custom_size&&!src->custom_data)) return 0;
    myx::InputEvent e; e.kind=(myx::InputKind)src->kind;e.phase=(myx::InputPhase)src->phase;
    e.direction={src->direction[0],src->direction[1],src->direction[2]};e.amount=src->amount;e.scalar=src->scalar;e.active=src->active!=0;
    if(src->control) e.control=src->control;
    if(src->custom_type) e.custom_type=src->custom_type;
    if(src->device) e.device=src->device;
    if(src->custom_size) e.custom.assign(src->custom_data,src->custom_data+src->custom_size);
    return g_rt->input.emit(id,player,std::move(e))?1:0;
}

static myx_save *api_save_open(const char *name) {
    if (!g_rt || !save_name_ok(name, 63)) return nullptr;
    myx::PlatformStorage *storage = g_rt->storage;
    if (!storage) return nullptr;
    /* directory: <save_root>/<game_id>/<name> */
    std::string gid = g_rt->game_id.empty() ? "game" : g_rt->game_id;
    const std::string root = g_rt->save_root;
    const std::string game_dir = storage->join_path(root.c_str(), gid.c_str());
    const std::string dir = storage->join_path(game_dir.c_str(), name);
    storage->create_directory(root.c_str());
    storage->create_directory(game_dir.c_str());
    storage->create_directory(dir.c_str());
    myx_save *h = new (std::nothrow) myx_save();
    if (!h) return nullptr;
    h->dir = dir;
    return (myx_save *)h;
}
static size_t api_save_read(myx_save *s, const char *key, void *buf, size_t cap) {
    if (!s || !save_name_ok(key, 255) || !buf || cap == 0) return 0;
    if (!g_rt || !g_rt->storage) return 0;
    myx::PlatformStorage *storage = g_rt->storage;
    const std::string path = storage->join_path(((myx_save*)s)->dir.c_str(), key);
    std::vector<unsigned char> data;
    if (storage->read_file(path.c_str(), data) != myx::StorageStatus::Ok) return 0;
    size_t toread = data.size();
    if (toread > cap) toread = cap;
    if (toread) memcpy(buf, data.data(), toread);
    return toread;
}
static int api_save_write(myx_save *s, const char *key, const void *buf, size_t len) {
    if (!s || !save_name_ok(key, 255) || !buf) return -1;
    if (!g_rt || !g_rt->storage) return -1;
    myx::PlatformStorage *storage = g_rt->storage;
    const std::string path = storage->join_path(((myx_save*)s)->dir.c_str(), key);
    return storage->write_file(path.c_str(), buf, len) ? 0 : -1;
}
static int api_save_list(myx_save *s, char keys[][64], int max_keys) {
    if (!s || max_keys <= 0) return 0;
    if (!g_rt || !g_rt->storage) return 0;
    myx::PlatformStorage *storage = g_rt->storage;
    std::vector<std::string> names;
    if (!storage->list_directory(((myx_save*)s)->dir.c_str(), names)) return 0;
    int n = 0;
    for (const std::string &name : names) {
        if (name.empty() || name[0] == '.') continue;
        if (n >= max_keys) break;
        snprintf(keys[n], 64, "%.63s", name.c_str()); /* bounded copy */
        n++;
    }
    return n;
}
static int api_save_delete(myx_save *s, const char *key) {
    if (!s || !save_name_ok(key, 255)) return -1;
    if (!g_rt || !g_rt->storage) return -1;
    myx::PlatformStorage *storage = g_rt->storage;
    const std::string path = storage->join_path(((myx_save*)s)->dir.c_str(), key);
    return storage->delete_file(path.c_str()) ? 0 : -1;
}
static void api_save_close(myx_save *s) { delete s; }

static void api_set_overlay(myx_overlay_fn draw, void *user) {
    if (g_rt && g_rt->renderer) g_rt->renderer->set_overlay(draw, user);
}

static void api_lighting_set_ambient(myx_world *w,float r,float g,float b) {
    if(w) m3_lighting_set_ambient(&w->light,M3_VEC3(r,g,b));
}
static int api_lighting_add_directional(myx_world *w,float dx,float dy,float dz,float r,float g,float b) {
    return w ? m3_lighting_add_directional(&w->light,M3_VEC3(dx,dy,dz),M3_VEC3(r,g,b)) : -1;
}
static int api_lighting_add_point(myx_world *w,float x,float y,float z,float r,float g,float b,float ca,float la,float qa) {
    return w ? m3_lighting_add_point(&w->light,M3_VEC3(x,y,z),M3_VEC3(r,g,b),ca,la,qa) : -1;
}
static void api_material_set_emissive(myx_material m,float r,float g,float b) {
    if(m) m3_material_set_emissive((m3_material*)m,M3_VEC3(r,g,b));
}
static void api_material_set_specular(myx_material m,float r,float g,float b) {
    if(m) m3_material_set_specular((m3_material*)m,M3_VEC3(r,g,b));
}
static void api_material_set_specular_strength(myx_material m,float strength) {
    if(m) m3_material_set_specular_strength((m3_material*)m,strength);
}
static void api_material_set_shininess(myx_material m,float shininess) {
    if(m) m3_material_set_shininess((m3_material*)m,shininess);
}
static myx_skybox api_skybox_create_solid(float r,float g,float b) {
    if(!g_rt) return nullptr;
    myx_skybox_impl *wrap=new(std::nothrow) myx_skybox_impl(); if(!wrap) return nullptr;
    wrap->value=m3_skybox_create_solid(M3_VEC3(r,g,b)); if(!wrap->value){delete wrap;return nullptr;}
    g_rt->world.skyboxes.push_back(wrap); return wrap;
}
static myx_skybox api_skybox_create_gradient(float br,float bg,float bb,float tr,float tg,float tb) {
    if(!g_rt) return nullptr;
    myx_skybox_impl *wrap=new(std::nothrow) myx_skybox_impl(); if(!wrap) return nullptr;
    wrap->value=m3_skybox_create_gradient(M3_VEC3(br,bg,bb),M3_VEC3(tr,tg,tb)); if(!wrap->value){delete wrap;return nullptr;}
    g_rt->world.skyboxes.push_back(wrap); return wrap;
}
static void api_skybox_destroy(myx_skybox sky) {
    if(!sky) return;
    if(g_rt){ if(g_rt->world.skybox==sky->value)g_rt->world.skybox=nullptr;
        auto &v=g_rt->world.skyboxes; v.erase(std::remove(v.begin(),v.end(),sky),v.end()); }
    if(sky->value) m3_skybox_destroy(sky->value);
    delete sky;
}
static void api_world_set_skybox(myx_world *w,myx_skybox sky) { if(w)w->skybox=sky?sky->value:nullptr; }

/* ----------------------------- physics ----------------------------- */

/* Lazily creates the world's physics world. */
static myx::PhysicsWorld *world_physics(myx_world *w) {
    if (!w) return nullptr;
    if (!w->physics) w->physics.reset(new (std::nothrow) myx::PhysicsWorld());
    return w->physics.get();
}

static bool physics_owns_rope(const myx::PhysicsWorld *pw, const myx::Rope *rope) {
    if (!pw) return false;
    for (const auto &entry : pw->ropes())
        if (entry.get() == rope) return true;
    return false;
}

/* A destroyed body removes its ropes from the physics world; drop the matching
 * Game API handles so games cannot hold dangling rope handles. */
static void prune_rope_handles(myx_world *w) {
    if (!w) return;
    for (size_t i = 0; i < w->ropes.size();) {
        if (!w->physics || !physics_owns_rope(w->physics.get(), w->ropes[i]->value)) {
            delete w->ropes[i];
            w->ropes.erase(w->ropes.begin() + (long)i);
        } else {
            ++i;
        }
    }
}

/* Reads a node's current transform so a new body starts where it is drawn. */
/* Bodies live in world space; Mini3 node transforms are local to their parent,
 * so the initial body pose comes from the node's world transform. */
static void body_transform_from_node(myx_node node, m3_vec3 *position, m3_quat *rotation) {
    myx::node_world_pose((const m3_node *)node, position, rotation);
}

static myx_body create_body_handle(myx_world *w, myx_node node, const myx::Shape &shape, float mass) {
    myx::PhysicsWorld *pw = world_physics(w);
    if (!pw) return nullptr;
    myx::BodyDesc desc;
    desc.shape = shape;
    desc.mass = mass;
    if (node) body_transform_from_node(node, &desc.position, &desc.rotation);
    myx::RigidBody *body = pw->create_body(desc);
    if (!body) return nullptr;
    myx_body_impl *handle = new (std::nothrow) myx_body_impl();
    if (!handle) { pw->destroy_body(body); return nullptr; }
    handle->value = body;
    if (node) {
        myx::bind_body_to_node(*body, (m3_node *)node);
        /* Two different defects, reported separately. A singular (zero-scale)
         * ancestor can make the body's world position unreachable; a merely
         * non-uniform or mirrored ancestor keeps the position exact and only
         * makes the rotation approximate. */
        if (myx::node_has_singular_parent((const m3_node *)node)) {
            api_log(2, "physics",
                    "node has a zero-scale (singular) ancestor: its world "
                    "orientation is degenerate, so rigidbody rotation sync is "
                    "not exact, and a world position that needs the collapsed "
                    "axis cannot be written -- the node is then left unchanged");
        } else if (!myx::node_supports_exact_physics_sync((const m3_node *)node)) {
            api_log(2, "physics",
                    "node has a non-uniformly scaled or mirrored ancestor; "
                    "rigidbody rotation sync is approximate (position is exact)");
        }
    }
    w->bodies.push_back(handle);
    return handle;
}

static void api_physics_set_gravity(myx_world *w, float x, float y, float z) {
    if (myx::PhysicsWorld *pw = world_physics(w)) pw->set_gravity(M3_VEC3(x, y, z));
}

static void api_physics_set_fixed_timestep(myx_world *w, float dt, int max_substeps) {
    if (myx::PhysicsWorld *pw = world_physics(w)) {
        pw->set_fixed_timestep(dt);
        pw->set_max_substeps(max_substeps);
    }
}

static void api_physics_set_solver_iterations(myx_world *w, int iterations) {
    if (myx::PhysicsWorld *pw = world_physics(w)) pw->set_solver_iterations(iterations);
}

static myx_body api_body_create_box(myx_world *w, myx_node node, float hx, float hy, float hz, float mass) {
    return create_body_handle(w, node, myx::Shape::box(hx, hy, hz), mass);
}

static myx_body api_body_create_sphere(myx_world *w, myx_node node, float radius, float mass) {
    return create_body_handle(w, node, myx::Shape::sphere(radius), mass);
}

static void api_body_destroy(myx_body b) {
    if (!b) return;
    myx_world *w = g_rt ? &g_rt->world : nullptr;
    if (!w) return;
    if (w->physics && b->value) w->physics->destroy_body(b->value);
    for (size_t i = 0; i < w->bodies.size(); ++i) {
        if (w->bodies[i] == b) { w->bodies.erase(w->bodies.begin() + (long)i); break; }
    }
    prune_rope_handles(w);
    delete b;
}

static void api_body_set_mass(myx_body b, float mass) {
    if (b && b->value) b->value->set_mass(mass);
}
static void api_body_set_static(myx_body b, int is_static) {
    if (b && b->value) b->value->set_static(is_static != 0);
}
static void api_body_set_kinematic(myx_body b, int is_kinematic) {
    if (b && b->value) b->value->set_kinematic(is_kinematic != 0);
}
static void api_body_set_position(myx_body b, float x, float y, float z) {
    if (b && b->value) b->value->set_position(M3_VEC3(x, y, z));
}
static void api_body_set_rotation(myx_body b, float qx, float qy, float qz, float qw) {
    if (b && b->value) b->value->set_rotation(M3_QUAT(qx, qy, qz, qw));
}
static void api_body_get_position(myx_body b, float out[3]) {
    if (!out) return;
    const m3_vec3 p = (b && b->value) ? b->value->position() : M3_VEC3(0, 0, 0);
    out[0] = p.x; out[1] = p.y; out[2] = p.z;
}
static void api_body_get_rotation(myx_body b, float out[4]) {
    if (!out) return;
    const m3_quat q = (b && b->value) ? b->value->rotation() : M3_QUAT_IDENTITY;
    out[0] = q.x; out[1] = q.y; out[2] = q.z; out[3] = q.w;
}
static void api_body_set_linear_velocity(myx_body b, float x, float y, float z) {
    if (b && b->value) b->value->set_linear_velocity(M3_VEC3(x, y, z));
}
static void api_body_set_angular_velocity(myx_body b, float x, float y, float z) {
    if (b && b->value) b->value->set_angular_velocity(M3_VEC3(x, y, z));
}
static void api_body_get_linear_velocity(myx_body b, float out[3]) {
    if (!out) return;
    const m3_vec3 v = (b && b->value) ? b->value->linear_velocity() : M3_VEC3(0, 0, 0);
    out[0] = v.x; out[1] = v.y; out[2] = v.z;
}
static void api_body_set_damping(myx_body b, float linear, float angular) {
    if (b && b->value) b->value->set_damping(linear, angular);
}
static void api_body_set_gravity_scale(myx_body b, float scale) {
    if (b && b->value) b->value->set_gravity_scale(scale);
}
static void api_body_set_restitution(myx_body b, float restitution) {
    if (b && b->value) b->value->set_restitution(restitution);
}
static void api_body_set_friction(myx_body b, float friction) {
    if (b && b->value) b->value->set_friction(friction);
}
static void api_body_apply_force(myx_body b, float x, float y, float z) {
    if (b && b->value) b->value->apply_force(M3_VEC3(x, y, z));
}
static void api_body_apply_impulse(myx_body b, float x, float y, float z) {
    if (b && b->value) b->value->apply_impulse(M3_VEC3(x, y, z));
}
static void api_body_apply_torque(myx_body b, float x, float y, float z) {
    if (b && b->value) b->value->apply_torque(M3_VEC3(x, y, z));
}
static void api_body_apply_impulse_at(myx_body b, float ix, float iy, float iz, float px, float py, float pz) {
    if (b && b->value) b->value->apply_impulse_at(M3_VEC3(ix, iy, iz), M3_VEC3(px, py, pz));
}

/* Synchronizes bound nodes and reports (once per world) nodes that could not be
 * synchronized because the hierarchy cannot produce the body's world position.
 * A node is never written to a transform that does not match its body, so such a
 * node simply keeps its previous transform until the body returns to a
 * representable position. */
static void runtime_sync_scene(myx_world *w) {
    if (!w || !w->physics) return;
    const myx::SceneSyncStats stats = myx::sync_scene_transforms_checked(*w->physics);
    if (stats.unrepresentable_position > 0 && !w->reported_unrepresentable_sync) {
        w->reported_unrepresentable_sync = true;
        api_log(2, "physics",
                "%zu bound node(s) could not be synchronized: a zero-scale "
                "(singular) ancestor axis makes the body's world position "
                "unreachable as a node-local transform. Those nodes keep their "
                "previous transform.", stats.unrepresentable_position);
    }
}

static int api_physics_step(myx_world *w, float frame_dt) {
    if (!w || !w->physics) return 0;
    /* Manual stepping claims the current frame: the runtime's automatic advance
     * is skipped so the world is never stepped twice for the same delta. */
    if (g_rt && w == &g_rt->world && frame_dt > 0.0f)
        w->manual_step_frame = g_rt->frame_number;
    const int steps = w->physics->advance(frame_dt);
    runtime_sync_scene(w);
    return steps;
}

static void api_physics_set_auto_step(myx_world *w, int enabled) {
    if (w) w->physics_auto_step = enabled ? 1 : 0;
}

static int api_physics_auto_step_enabled(myx_world *w) {
    return w ? w->physics_auto_step : 0;
}

static float api_physics_simulated_time(myx_world *w) {
    return (w && w->physics) ? (float)w->physics->simulated_time() : 0.0f;
}

/* ----------------------------- frame timing ----------------------------- */

/* Longest frame delta a single tick may consume, in seconds. Everything beyond
 * this is dropped rather than accumulated, so a stalled or debugger-paused
 * frame cannot create a burst of catch-up substeps. */
static constexpr double kMaxFrameDelta = 0.25;

/* Clamps a caller-supplied frame delta into [0, kMaxFrameDelta]. Values inside
 * the range are preserved exactly (no float round-trip). */
static double clamp_frame_delta(double dt) {
    if (!(dt > 0.0)) return 0.0;                        /* also rejects NaN */
    if (dt > kMaxFrameDelta) return kMaxFrameDelta;
    return dt;
}

static float api_get_delta_time(void) {
    return g_rt ? (float)g_rt->frame_delta : 0.0f;
}

/* Runtime-driven physics advance for the active world. Called once per frame,
 * after the game's on_update() (so forces, impulses and spawned bodies are in)
 * and before on_render() (so rendering sees the synchronized transforms). */
static void runtime_advance_physics(myx_runtime *rt) {
    if (!rt) return;
    myx_world &w = rt->world;
    if (!w.physics) return;              /* no bodies/ropes: nothing to simulate */
    if (!w.physics_auto_step) {          /* the game drives the world itself */
        w.manual_step_frame = 0;
        return;
    }
    if (w.manual_step_frame == rt->frame_number) {
        /* physics_step() already advanced this world for this frame. */
        w.manual_step_frame = 0;
        return;
    }
    const int steps = w.physics->advance((float)rt->frame_delta);
    if (steps > 0) runtime_sync_scene(&w);
}

static myx_rope api_physics_create_rope(myx_world *w, myx_body a, myx_body b,
                                        const float anchor_a[3], const float anchor_b[3],
                                        float length, int iterations, int segments) {
    myx::PhysicsWorld *pw = world_physics(w);
    if (!pw) return nullptr;
    myx::RopeDesc desc;
    desc.body_a = a ? a->value : nullptr;
    desc.body_b = b ? b->value : nullptr;
    if (anchor_a) desc.anchor_a = M3_VEC3(anchor_a[0], anchor_a[1], anchor_a[2]);
    if (anchor_b) desc.anchor_b = M3_VEC3(anchor_b[0], anchor_b[1], anchor_b[2]);
    desc.length = length;
    desc.iterations = iterations;
    desc.segments = segments;
    myx::Rope *rope = pw->create_rope(desc);
    if (!rope) return nullptr;
    myx_rope_impl *handle = new (std::nothrow) myx_rope_impl();
    if (!handle) { pw->destroy_rope(rope); return nullptr; }
    handle->value = rope;
    w->ropes.push_back(handle);
    return handle;
}

static void api_rope_set_length(myx_rope r, float length) { if (r && r->value) r->value->set_length(length); }
static void api_rope_set_iterations(myx_rope r, int iterations) { if (r && r->value) r->value->set_iterations(iterations); }
static void api_rope_set_damping(myx_rope r, float damping) { if (r && r->value) r->value->set_damping(damping); }
static void api_rope_set_stiffness(myx_rope r, float stiffness) { if (r && r->value) r->value->set_stiffness(stiffness); }
static int api_rope_is_taut(myx_rope r) { return (r && r->value && r->value->taut()) ? 1 : 0; }

static void api_rope_destroy(myx_rope r) {
    if (!r) return;
    myx_world *w = g_rt ? &g_rt->world : nullptr;
    if (!w) return;
    if (w->physics && r->value) w->physics->destroy_rope(r->value);
    for (size_t i = 0; i < w->ropes.size(); ++i) {
        if (w->ropes[i] == r) { w->ropes.erase(w->ropes.begin() + (long)i); break; }
    }
    delete r;
}

/* Copies an engine raycast hit into the Game API result struct. */
static void fill_raycast_hit(const myx::RaycastHit &src, myx_raycast_hit *dst) {
    dst->object = (myx_node)src.object;
    dst->point[0] = src.point.x; dst->point[1] = src.point.y; dst->point[2] = src.point.z;
    dst->normal[0] = src.normal.x; dst->normal[1] = src.normal.y; dst->normal[2] = src.normal.z;
    dst->distance = src.distance;
    dst->triangle_index = src.triangle_index;
}

static void clear_raycast_hit(myx_raycast_hit *dst) {
    if (!dst) return;
    dst->object = nullptr;
    dst->point[0] = dst->point[1] = dst->point[2] = 0.0f;
    dst->normal[0] = 0.0f; dst->normal[1] = 1.0f; dst->normal[2] = 0.0f;
    dst->distance = 0.0f;
    dst->triangle_index = -1;
}

static myx::Ray to_engine_ray(const myx_ray *ray) {
    myx::Ray r;
    r.origin = M3_VEC3(ray->origin[0], ray->origin[1], ray->origin[2]);
    r.direction = M3_VEC3(ray->direction[0], ray->direction[1], ray->direction[2]);
    r.max_distance = ray->max_distance;
    return r;
}

static int api_world_raycast(myx_world *w, const myx_ray *ray, myx_raycast_hit *out) {
    if (!w || !w->scene || !ray || !out) return -1;
    clear_raycast_hit(out);
    myx::RaycastHit hit;
    if (!myx::scene_raycast(w->scene, to_engine_ray(ray), &hit)) return 0;
    fill_raycast_hit(hit, out);
    return 1;
}

static int api_world_raycast_all(myx_world *w, const myx_ray *ray, myx_raycast_hit *out, int max_hits) {
    if (!w || !w->scene || !ray || !out || max_hits <= 0) return -1;
    std::vector<myx::RaycastHit> hits = myx::scene_raycast_all(w->scene, to_engine_ray(ray));
    int written = 0;
    for (const auto &hit : hits) {
        if (written >= max_hits) break;
        clear_raycast_hit(&out[written]);
        fill_raycast_hit(hit, &out[written]);
        ++written;
    }
    return written;
}

/* ----------------------------- particles / decals ----------------------------- */

static bool effects_world_ok(myx_world *w) { return g_rt && g_rt->renderer && w; }

static myx_particle_emitter api_particle_emitter_create(myx_world *w,
                                                       const myx_particle_emitter_desc *desc) {
    if (!effects_world_ok(w) || !desc || desc->struct_size < sizeof(myx_particle_emitter_desc))
        return nullptr;
    myx::ParticleEmitterDesc d;
    d.space = desc->space == MYX_PARTICLE_SPACE_LOCAL ? myx::ParticleSpace::Local
                                                      : myx::ParticleSpace::World;
    d.simulation = desc->simulation == MYX_PARTICLE_SIM_CPU ? myx::ParticleSimulationMode::Cpu
                   : desc->simulation == MYX_PARTICLE_SIM_GPU ? myx::ParticleSimulationMode::Gpu
                                                              : myx::ParticleSimulationMode::Auto;
    d.anchor_node = (m3_node *)desc->anchor_node;
    if (desc->texture) d.texture = ((TextureWrap *)desc->texture)->tex;
    d.position = M3_VEC3(desc->position[0], desc->position[1], desc->position[2]);
    d.rotation = M3_QUAT(desc->rotation_xyzw[0], desc->rotation_xyzw[1],
                         desc->rotation_xyzw[2], desc->rotation_xyzw[3]);
    d.emission_rate = desc->emission_rate;
    d.emitting = desc->emitting != 0;
    d.lifetime_min = desc->lifetime_min;
    d.lifetime_max = desc->lifetime_max;
    d.velocity = M3_VEC3(desc->velocity[0], desc->velocity[1], desc->velocity[2]);
    d.velocity_spread = M3_VEC3(desc->velocity_spread[0], desc->velocity_spread[1], desc->velocity_spread[2]);
    d.position_spread = M3_VEC3(desc->position_spread[0], desc->position_spread[1], desc->position_spread[2]);
    d.acceleration = M3_VEC3(desc->acceleration[0], desc->acceleration[1], desc->acceleration[2]);
    d.gravity_scale = desc->gravity_scale;
    d.damping = desc->damping;
    d.size_begin_min = desc->size_begin_min; d.size_begin_max = desc->size_begin_max;
    d.size_end_min = desc->size_end_min; d.size_end_max = desc->size_end_max;
    auto putc = [](myx::ParticleColor &c, const float v[4]) { c.r = v[0]; c.g = v[1]; c.b = v[2]; c.a = v[3]; };
    putc(d.color_begin_min, desc->color_begin_min);
    putc(d.color_begin_max, desc->color_begin_max);
    putc(d.color_end_min, desc->color_end_min);
    putc(d.color_end_max, desc->color_end_max);
    d.rotation_min = desc->rotation_min; d.rotation_max = desc->rotation_max;
    d.angular_velocity_min = desc->angular_velocity_min;
    d.angular_velocity_max = desc->angular_velocity_max;
    d.capacity = desc->capacity;
    d.seed = desc->seed;
    myx::ParticleEmitter *emitter = g_rt->renderer->particles().create_emitter(d);
    if (!emitter) return nullptr;
    myx_particle_emitter_impl *handle = new (std::nothrow) myx_particle_emitter_impl();
    if (!handle) {
        g_rt->renderer->particles().destroy_emitter(emitter);
        return nullptr;
    }
    handle->value = emitter;
    try {
        w->particle_emitters.push_back(handle);
    } catch (...) {
        g_rt->renderer->particles().destroy_emitter(emitter);
        delete handle;
        return nullptr;
    }
    return handle;
}

static void api_particle_emitter_destroy(myx_particle_emitter e) {
    if (!e || !g_rt || !g_rt->renderer) return;
    auto &v = g_rt->world.particle_emitters;
    auto it = std::find(v.begin(), v.end(), e);
    if (it != v.end()) v.erase(it);
    if (e->value) g_rt->renderer->particles().destroy_emitter(e->value);
    delete e;
}

static int api_particle_emitter_burst(myx_particle_emitter e, int count) {
    if (!e || !e->value || count <= 0) return 0;
    if (e->value->gpu_simulated()) {
        /* CPU burst queues the accepted GPU spawn (see
         * ParticleEmitter::burst); report what was accepted, matching the
         * CPU return semantics exactly. */
        return (int)e->value->burst((uint32_t)count);
    }
    return (int)e->value->burst((uint32_t)count);
}

static void api_particle_emitter_pause(myx_particle_emitter e) { if (e && e->value) e->value->pause(); }
static void api_particle_emitter_resume(myx_particle_emitter e) { if (e && e->value) e->value->resume(); }
static void api_particle_emitter_clear(myx_particle_emitter e) { if (e && e->value) e->value->clear(); }
static void api_particle_emitter_reset(myx_particle_emitter e, uint64_t seed) {
    if (e && e->value) e->value->reset(seed);
}
static void api_particle_emitter_set_emitting(myx_particle_emitter e, int on) {
    if (e && e->value) e->value->set_emitting(on != 0);
}
static void api_particle_emitter_set_position(myx_particle_emitter e, float x, float y, float z) {
    if (e && e->value) e->value->set_position(M3_VEC3(x, y, z));
}
static int api_particle_emitter_count(myx_particle_emitter e) {
    // A destroyed handle is freed; a null/dangling handle cannot be validated
    // so callers must not reuse handles after destroy (documented contract).
    // For GPU-simulated emitters this is the CPU shadow-pool count: an
    // estimate fed by the same spawns, not an authoritative GPU count.
    return (e && e->value) ? (int)e->value->alive_count() : 0;
}
static int api_particle_emitter_gpu_count(myx_particle_emitter e) {
    if (!e || !e->value) return -1;
    /* Exact GPU residency would require a transform-feedback buffer
     * readback, which the ops interface deliberately does not perform per
     * query. Report unavailable (-1) instead of a misleading number; the
     * CPU shadow estimate remains available via particle_emitter_count. */
    if (e->value->gpu_simulated()) return -1;
    return (int)e->value->alive_count();
}
static int api_particle_emitter_capacity(myx_particle_emitter e) {
    return (e && e->value) ? (int)e->value->capacity() : 0;
}
static int api_particle_emitter_is_gpu_simulated(myx_particle_emitter e) {
    return (e && e->value && e->value->gpu_simulated()) ? 1 : 0;
}

static void api_particle_system_update(myx_world *w, float dt) {
    if (!effects_world_ok(w) || !(dt >= 0.0f)) return;
    if (w == &g_rt->world) w->effects_manual_frame = g_rt->frame_number;
    g_rt->renderer->update_effects(dt);
}
static void api_particle_system_set_gravity(myx_world *w, float x, float y, float z) {
    if (effects_world_ok(w)) g_rt->renderer->particles().set_gravity(M3_VEC3(x, y, z));
}
static void api_particle_system_set_paused(myx_world *w, int paused) {
    if (effects_world_ok(w)) g_rt->renderer->particles().set_paused(paused != 0);
}

static myx::DecalDesc to_core_decal_desc(const myx_decal_desc *desc) {
    myx::DecalDesc d;
    d.anchor_node = (m3_node *)desc->anchor_node;
    if (desc->texture) d.texture = ((TextureWrap *)desc->texture)->tex;
    d.position = M3_VEC3(desc->position[0], desc->position[1], desc->position[2]);
    d.normal = M3_VEC3(desc->normal[0], desc->normal[1], desc->normal[2]);
    d.rotation = desc->rotation;
    d.width = desc->width;
    d.height = desc->height;
    d.tint_r = desc->tint_rgba[0]; d.tint_g = desc->tint_rgba[1];
    d.tint_b = desc->tint_rgba[2]; d.tint_a = desc->tint_rgba[3];
    d.opacity = desc->opacity;
    d.lifetime = desc->lifetime;
    d.fade_duration = desc->fade_duration;
    d.depth_bias = desc->depth_bias;
    d.max_angle_degrees = desc->max_angle_degrees;
    return d;
}

static myx_decal finish_decal_handle(myx_world *w, myx::Decal *decal) {
    if (!decal) return nullptr;
    myx_decal_impl *handle = new (std::nothrow) myx_decal_impl();
    if (!handle) {
        g_rt->renderer->decals().destroy_decal(decal);
        return nullptr;
    }
    handle->value = decal;
    try {
        w->decals.push_back(handle);
    } catch (...) {
        g_rt->renderer->decals().destroy_decal(decal);
        delete handle;
        return nullptr;
    }
    return handle;
}

static myx_decal api_decal_create(myx_world *w, const myx_decal_desc *desc) {
    if (!effects_world_ok(w) || !w->scene || !desc ||
        desc->struct_size < sizeof(myx_decal_desc))
        return nullptr;
    return finish_decal_handle(w, g_rt->renderer->decals().create(w->scene, to_core_decal_desc(desc)));
}

static myx_decal api_decal_create_raycast(myx_world *w, const myx_ray *ray,
                                          const myx_decal_desc *desc) {
    if (!effects_world_ok(w) || !w->scene || !ray || !desc ||
        desc->struct_size < sizeof(myx_decal_desc))
        return nullptr;
    myx::Ray r = to_engine_ray(ray);
    myx::Decal *decal = g_rt->renderer->decals().create_on_ray(
        w->scene, r.origin, r.direction, r.max_distance, to_core_decal_desc(desc));
    return finish_decal_handle(w, decal);
}

static void api_decal_destroy(myx_decal d) {
    if (!d || !g_rt || !g_rt->renderer) return;
    auto &v = g_rt->world.decals;
    auto it = std::find(v.begin(), v.end(), d);
    if (it != v.end()) v.erase(it);
    if (d->value) g_rt->renderer->decals().destroy_decal(d->value);
    delete d;
}

static void api_decal_set_opacity(myx_decal d, float opacity) {
    if (d && d->value) (void)d->value->set_opacity(opacity);
}

static int api_decal_count(myx_world *w) {
    /* Expired decals are pruned by DecalSystem::update, not here: prune
     * handles whose decal disappeared so the count is truthful. */
    if (!w || !g_rt || !g_rt->renderer) return 0;
    auto &live = g_rt->renderer->decals().decals();
    auto &v = w->decals;
    for (size_t i = 0; i < v.size();) {
        if (!v[i]->value ||
            std::find(live.begin(), live.end(), v[i]->value) == live.end()) {
            delete v[i];
            v.erase(v.begin() + (long)i);
        } else {
            ++i;
        }
    }
    return (int)v.size();
}


static int api_lighting_set_point(myx_world *w, int index, float x, float y, float z, float r, float g, float b) {
    if (!w || index < 0 || (size_t)index >= w->light.point_count) return 0;
    if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z) ||
        !std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b)) return 0;
    m3_point_light &l = w->light.point[index];
    l.position = M3_VEC3(x, y, z);
    l.color = M3_VEC3(r, g, b);
    return 1;
}
static int api_lighting_set_directional(myx_world *w, int index, float dx, float dy, float dz, float r, float g, float b) {
    if (!w || index < 0 || (size_t)index >= w->light.directional_count) return 0;
    if (!std::isfinite(dx) || !std::isfinite(dy) || !std::isfinite(dz) ||
        !std::isfinite(r) || !std::isfinite(g) || !std::isfinite(b)) return 0;
    m3_vec3 dir = M3_VEC3(0.0f, 0.0f, 0.0f);
    if (!m3_vec3_normalize(M3_VEC3(dx, dy, dz), &dir)) return 0;
    if (!std::isfinite(dir.x) || !std::isfinite(dir.y) || !std::isfinite(dir.z) ||
        (dir.x == 0.0f && dir.y == 0.0f && dir.z == 0.0f)) return 0;
    w->light.directional[index].direction = dir;
    w->light.directional[index].color = M3_VEC3(r, g, b);
    return 1;
}
static int api_lighting_counts(myx_world *w, int *directional, int *point) {
    if (!w) return 0;
    if (directional) *directional = (int)w->light.directional_count;
    if (point) *point = (int)w->light.point_count;
    return 1;
}

static int api_get_frame_stats(myx_frame_stats *out) {
    if (!g_rt || !out || out->struct_size != sizeof(myx_frame_stats)) return 0;
    out->frame_number = g_rt->frame_number;
    out->elapsed_seconds = runtime_monotonic(g_rt) - g_rt->start_time;
    out->delta_seconds = (float)g_rt->frame_delta;
    out->update_ms = g_rt->last_update_ms;
    out->render_ms = g_rt->last_render_ms;
    out->visible_pixels = g_rt->last_visible;
    return 1;
}

static int api_present(void) {
    if (!g_rt || !g_rt->renderer) return -1;
    g_rt->renderer->set_scene(g_rt->world.scene);
    g_rt->renderer->set_camera(g_rt->world.camera);
    g_rt->renderer->set_lighting(&g_rt->world.light);
    g_rt->renderer->set_skybox(g_rt->world.skybox);
    if (g_rt->world.scene) g_rt->renderer->decals().set_scene(g_rt->world.scene);
    int visible = g_rt->renderer->render();
    g_rt->last_visible = visible;
    return visible;
}
static double api_get_time(void) {
    if (!g_rt) return 0.0;
    return runtime_monotonic(g_rt) - g_rt->start_time;
}
static int api_audio_play_sfx(const char *name) { (void)name; return 0; }
static int api_audio_play_music(const char *name, int loop) { (void)name;(void)loop; return 0; }
static void api_audio_set_volume(float v) { (void)v; }

/* ----------------------------- runtime API ----------------------------- */
extern "C" {

myx_runtime *myx_runtime_create(const char *save_root, const char *active_char_dir) {
    myx_runtime *rt = new (std::nothrow) myx_runtime();
    if (!rt) return nullptr;
    rt->save_root = save_root ? save_root : "/tmp/myox_saves";
    rt->char_dir  = active_char_dir ? active_char_dir : "/tmp/myox_chars";
    rt->renderer = new (std::nothrow) MyxRenderer(320, 320);
    if (!rt->renderer || !rt->renderer->valid()) {
        delete rt->renderer; rt->renderer = nullptr;
        /* still allow construction; present() will fail gracefully */
    } else {
        rt->display.init(rt->renderer->width(), rt->renderer->height(), 1.0f);
    }
    /* populate API table */
    myx_game_api &a = rt->api;
    a.struct_size = sizeof(myx_game_api);
    a.api_version = MYX_API_VERSION;
    a.log = api_log;
    a.world_create = api_world_create;
    a.world_add_node = api_world_add_node;
    a.node_set_transform = api_node_set_transform;
    a.node_set_mesh = api_node_set_mesh;
    a.node_set_material = api_node_set_material;
    a.mesh_box = api_mesh_box;
    a.mesh_cube = api_mesh_cube;
    a.mesh_plane = api_mesh_plane;
    a.material_create = api_material_create;
    a.material_set_texture = api_material_set_texture;
    a.texture_create = api_texture_create;
    a.texture_update = api_texture_update;
    a.camera_perspective = api_camera_perspective;
    a.camera_look_at = api_camera_look_at;
    a.get_active_character = api_get_active_character;
    a.build_character_model = api_build_character_model;
    a.get_part_skin = api_get_part_skin;
    a.character_get_body_shape = api_character_get_body_shape;
    a.character_set_body_shape = api_character_set_body_shape;
    a.material_create_ex = api_material_create_ex;
    a.material_set_opacity = api_material_set_opacity;
    a.material_set_blend = api_material_set_blend;
    a.mesh_sphere = api_mesh_sphere;
    a.mesh_cylinder = api_mesh_cylinder;
    a.mesh_cone = api_mesh_cone;
    a.mesh_torus = api_mesh_torus;
    a.texture_create_png = api_texture_create_png;
    a.texture_size = api_texture_size;
    a.node_set_position = api_node_set_position;
    a.node_get_position = api_node_get_position;
    a.node_set_scale = api_node_set_scale;
    a.node_set_euler = api_node_set_euler;
    a.node_set_parent = api_node_set_parent;
    a.world_find_node = api_world_find_node;
    a.camera_set_position = api_camera_set_position;
    a.camera_get_position = api_camera_get_position;
    a.camera_set_fov = api_camera_set_fov;
    a.camera_orbit = api_camera_orbit;
    a.get_frame_stats = api_get_frame_stats;
    a.lighting_set_point = api_lighting_set_point;
    a.lighting_set_directional = api_lighting_set_directional;
    a.lighting_counts = api_lighting_counts;
    a.input_get_move = api_input_get_move;
    a.input_is_down = api_input_is_down;
    a.save_open = api_save_open;
    a.save_read = api_save_read;
    a.save_write = api_save_write;
    a.save_list = api_save_list;
    a.save_delete = api_save_delete;
    a.save_close = api_save_close;
    a.present = api_present;
    a.set_overlay = api_set_overlay;
    a.lighting_set_ambient = api_lighting_set_ambient;
    a.lighting_add_directional = api_lighting_add_directional;
    a.lighting_add_point = api_lighting_add_point;
    a.material_set_emissive = api_material_set_emissive;
    a.material_set_specular = api_material_set_specular;
    a.material_set_specular_strength = api_material_set_specular_strength;
    a.material_set_shininess = api_material_set_shininess;
    a.skybox_create_solid = api_skybox_create_solid;
    a.skybox_create_gradient = api_skybox_create_gradient;
    a.skybox_destroy = api_skybox_destroy;
    a.world_set_skybox = api_world_set_skybox;
    a.input_subscribe = api_input_subscribe;
    a.input_intercept = api_input_intercept;
    a.input_unsubscribe = api_input_unsubscribe;
    a.input_set_policy = api_input_set_policy;
    a.input_get_policy = api_input_get_policy;
    a.input_register_custom_type = api_input_register_custom_type;
    a.input_method_register = api_input_method_register;
    a.input_method_attach = api_input_method_attach;
    a.input_method_detach = api_input_method_detach;
    a.input_method_remove = api_input_method_remove;
    a.input_method_emit = api_input_method_emit;
    a.physics_set_gravity = api_physics_set_gravity;
    a.physics_set_fixed_timestep = api_physics_set_fixed_timestep;
    a.physics_set_solver_iterations = api_physics_set_solver_iterations;
    a.body_create_box = api_body_create_box;
    a.body_create_sphere = api_body_create_sphere;
    a.body_destroy = api_body_destroy;
    a.body_set_mass = api_body_set_mass;
    a.body_set_static = api_body_set_static;
    a.body_set_kinematic = api_body_set_kinematic;
    a.body_set_position = api_body_set_position;
    a.body_set_rotation = api_body_set_rotation;
    a.body_get_position = api_body_get_position;
    a.body_get_rotation = api_body_get_rotation;
    a.body_set_linear_velocity = api_body_set_linear_velocity;
    a.body_set_angular_velocity = api_body_set_angular_velocity;
    a.body_get_linear_velocity = api_body_get_linear_velocity;
    a.body_set_damping = api_body_set_damping;
    a.body_set_gravity_scale = api_body_set_gravity_scale;
    a.body_set_restitution = api_body_set_restitution;
    a.body_set_friction = api_body_set_friction;
    a.body_apply_force = api_body_apply_force;
    a.body_apply_impulse = api_body_apply_impulse;
    a.body_apply_torque = api_body_apply_torque;
    a.body_apply_impulse_at = api_body_apply_impulse_at;
    a.physics_step = api_physics_step;
    a.physics_create_rope = api_physics_create_rope;
    a.rope_set_length = api_rope_set_length;
    a.rope_set_iterations = api_rope_set_iterations;
    a.rope_set_damping = api_rope_set_damping;
    a.rope_set_stiffness = api_rope_set_stiffness;
    a.rope_is_taut = api_rope_is_taut;
    a.rope_destroy = api_rope_destroy;
    a.world_raycast = api_world_raycast;
    a.world_raycast_all = api_world_raycast_all;
    a.physics_set_auto_step = api_physics_set_auto_step;
    a.physics_auto_step_enabled = api_physics_auto_step_enabled;
    a.physics_simulated_time = api_physics_simulated_time;
    a.get_delta_time = api_get_delta_time;
    a.particle_emitter_create = api_particle_emitter_create;
    a.particle_emitter_destroy = api_particle_emitter_destroy;
    a.particle_emitter_burst = api_particle_emitter_burst;
    a.particle_emitter_pause = api_particle_emitter_pause;
    a.particle_emitter_resume = api_particle_emitter_resume;
    a.particle_emitter_clear = api_particle_emitter_clear;
    a.particle_emitter_reset = api_particle_emitter_reset;
    a.particle_emitter_set_emitting = api_particle_emitter_set_emitting;
    a.particle_emitter_set_position = api_particle_emitter_set_position;
    a.particle_emitter_count = api_particle_emitter_count;
    a.particle_emitter_capacity = api_particle_emitter_capacity;
    a.particle_emitter_is_gpu_simulated = api_particle_emitter_is_gpu_simulated;
    a.particle_system_update = api_particle_system_update;
    a.particle_system_set_gravity = api_particle_system_set_gravity;
    a.particle_system_set_paused = api_particle_system_set_paused;
    a.decal_create = api_decal_create;
    a.decal_create_raycast = api_decal_create_raycast;
    a.decal_destroy = api_decal_destroy;
    a.decal_set_opacity = api_decal_set_opacity;
    a.decal_count = api_decal_count;
    a.particle_emitter_gpu_count = api_particle_emitter_gpu_count;
    a.get_time = api_get_time;
    a.audio_play_sfx = api_audio_play_sfx;
    a.audio_play_music = api_audio_play_music;
    a.audio_set_volume = api_audio_set_volume;

    g_rt = rt;
    rt->state = MYX_RT_INITIALIZED;
    const myx::PlatformServices services = myx::platform_services();
    rt->clock = const_cast<myx::PlatformClock*>(services.clock);
    rt->storage = const_cast<myx::PlatformStorage*>(services.storage);
    rt->start_time = runtime_monotonic(rt);
    auto stick = std::make_unique<myx::VirtualJoystick>(); rt->joystick = stick.get();
    auto dpad = std::make_unique<myx::DPad>(); rt->dpad = dpad.get();
    rt->input.register_method("myoxmyox.virtual_joystick",std::move(stick),true,true,"primary");
    rt->input.register_method("myoxmyox.dpad",std::move(dpad),true,true,"primary");
    rt->input.attach("myoxmyox.virtual_joystick","default");
    rt->input.subscribe([rt](const myx::InputEvent &e,const myx::InputContext &) {
        if(e.kind==myx::InputKind::DIRECTION_2D&&e.control=="move") {
            rt->move_strafe=e.direction.x*e.amount; rt->move_fwd=e.direction.y*e.amount;
        } else if(e.kind==myx::InputKind::BUTTON) {
            int action=-1;
            if(e.control=="up") action=MYX_ACTION_UP; else if(e.control=="down") action=MYX_ACTION_DOWN;
            else if(e.control=="left") action=MYX_ACTION_LEFT; else if(e.control=="right") action=MYX_ACTION_RIGHT;
            if(action>=0&&action<8) rt->action_down[action]=e.active?1:0;
        }
    });
    return rt;
}

void myx_runtime_set_game_id(myx_runtime *rt, const char *game_id) {
    if (!rt) return;
    /* The game id is used as a directory name under save_root; keep only
     * filesystem-safe characters so an untrusted game cannot escape its
     * per-game save directory. */
    std::string clean;
    if (game_id) {
        for (const char *p = game_id; *p; p++) {
            char c = *p;
            bool ok = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                      (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-';
            clean.push_back(ok ? c : '_');
        }
    }
    if (clean.empty() || clean == "." || clean == "..") clean = "game";
    rt->game_id = clean;
}

void myx_runtime_destroy(myx_runtime *rt) {
    if (!rt) return;
    world_reset(&rt->world, rt->renderer);
    if (rt->character) myx_character_destroy(rt->character);
    delete rt->renderer;
    if (g_rt == rt) g_rt = nullptr;
    delete rt;
}

int myx_runtime_load_active_character(myx_runtime *rt) {
    if (!rt) return -1;
    /* Load active character from store at rt->char_dir. We use the character
     * store directly; on any failure fall back to default. */
    myx_character_store *st = myx_character_store_open(rt->char_dir.c_str());
    if (!st) { rt->character = myx_character_create_default(); return -1; }
    int active = myx_character_store_active(st);
    if (active < 0) active = 0;
    if (rt->character) myx_character_destroy(rt->character);
    rt->character = myx_character_store_get(st, active);
    myx_character_store_close(st);
    return rt->character ? 0 : -1;
}

const myx_game_api *myx_runtime_api(myx_runtime *rt) { return rt ? &rt->api : nullptr; }

int myx_runtime_set_backend(myx_runtime *rt, const MyxRendererBackend *backend) {
    if (!rt || !rt->renderer || !backend) return -1;
    return rt->renderer->set_backend(*backend) ? 0 : -1;
}

int myx_runtime_set_software_backend(myx_runtime *rt) {
    return rt && rt->renderer && rt->renderer->set_software_backend() ? 0 : -1;
}

const char *myx_runtime_backend_name(const myx_runtime *rt) {
    return rt && rt->renderer ? rt->renderer->backend_name() : "unavailable";
}

int myx_runtime_backend_is_gpu(const myx_runtime *rt) {
    return rt && rt->renderer && rt->renderer->is_gpu() ? 1 : 0;
}

myx_runtime_state_e myx_runtime_state(const myx_runtime *rt) { return rt ? rt->state : MYX_RT_UNINITIALIZED; }

myx::InputSystem *myx_runtime_input_system(myx_runtime *rt) { return rt ? &rt->input : nullptr; }
myx::VirtualJoystick *myx_runtime_virtual_joystick(myx_runtime *rt) { return rt ? rt->joystick : nullptr; }
myx::DPad *myx_runtime_dpad(myx_runtime *rt) { return rt ? rt->dpad : nullptr; }

void myx_runtime_set_move(myx_runtime *rt, float fwd, float strafe) {
    if (!rt) return;
    /* Preserve the legacy scalar API as an input source, but route it through
       the selected joystick and the same interceptor/subscriber pipeline.
       The runtime subscriber is the sole writer of processed movement state;
       consumed events therefore cannot overwrite movement with raw values. */
    if (rt->input.method_selected("myoxmyox.virtual_joystick","default") && rt->joystick)
        rt->joystick->set_legacy_move(strafe,fwd,"default");
}

void myx_runtime_set_action(myx_runtime *rt, int action, int down) {
    if (!rt || action < 0 || action >= 8) return;
    rt->action_down[action] = down ? 1 : 0;
}

int myx_runtime_tick(myx_runtime *rt, myx_game_entry_info *entry, void *user, double dt) {
    if (!rt || !entry) return -1;
    if (rt->state == MYX_RT_PAUSED) {
        /* Paused: no game update, no physics. Report a zero delta so game code
         * that queries it cannot integrate a paused interval. */
        rt->frame_delta = 0.0;
        return 0;
    }
    if (rt->state == MYX_RT_INITIALIZED) rt->state = MYX_RT_RUNNING;
    /* One delta per frame drives everything: on_update(dt), automatic physics
     * stepping and get_delta_time() all see the same clamped value. */
    rt->frame_delta = clamp_frame_delta(dt);
    rt->input.set_update_context(++rt->frame_number,runtime_monotonic(rt)-rt->start_time);
    if (rt->world.camera) {
        m3_vec3 p=m3_camera_position(rt->world.camera); m3_quat q=m3_camera_rotation(rt->world.camera);
        myx::CameraState c; c.position={p.x,p.y,p.z}; c.rotation_xyzw[0]=q.x;c.rotation_xyzw[1]=q.y;c.rotation_xyzw[2]=q.z;c.rotation_xyzw[3]=q.w;c.valid=true; rt->input.set_camera(c);
    }
    double t0 = runtime_monotonic(rt);
    if (entry->on_update) entry->on_update(user, &rt->api, rt->frame_delta);
    /* Automatic physics: after gameplay mutations, before anything renders, so
     * the whole frame (rendering, raycasts in on_render) sees current transforms. */
    runtime_advance_physics(rt);
    /* Effects advance like physics: after gameplay, before rendering, once
     * per frame (a manual particle_system_update suppresses the auto step,
     * and a paused tick never reaches here, so no catch-up debt). */
    if (rt->renderer && rt->world.effects_manual_frame != rt->frame_number)
        rt->renderer->update_effects((float)rt->frame_delta);
    rt->world.effects_manual_frame = 0;
    double t1 = runtime_monotonic(rt);
    if (entry->on_render) entry->on_render(user, &rt->api);
    int visible = api_present();
    double t2 = runtime_monotonic(rt);
    rt->last_update_ms = (float)((t1 - t0) * 1000.0);
    rt->last_render_ms = (float)((t2 - t1) * 1000.0);
    return visible;
}

int myx_runtime_present(myx_runtime *rt) { (void)rt; return api_present(); }

int myx_runtime_write_screenshot(myx_runtime *rt, const char *path) {
    if (!rt || !rt->renderer) return -1;
    return rt->renderer->write_png(path) ? 0 : -1;
}

int myx_runtime_read_pixels(myx_runtime *rt, uint8_t *out_rgba, int buf_w, int buf_h) {
    if (!rt || !rt->renderer || !out_rgba) return -1;
    return rt->renderer->read_pixels_into(out_rgba, buf_w, buf_h) ? 0 : -1;
}

int myx_runtime_width(const myx_runtime *rt) {
    return (rt && rt->renderer) ? rt->renderer->width() : 0;
}

int myx_runtime_height(const myx_runtime *rt) {
    return (rt && rt->renderer) ? rt->renderer->height() : 0;
}

int myx_runtime_resize(myx_runtime *rt, int width, int height) {
    if (!rt || !rt->renderer) return -1;
    if (!rt->renderer->resize(width, height)) return -1;
    if (!rt->display.valid())
        rt->display.init(width, height, 1.0f);
    else if (!rt->display.resize(width, height))
        return -1;
    /* The 3D projection follows the physical framebuffer size. A game may
     * still override the aspect through camera_perspective afterwards. */
    if (rt->world.camera) m3_viewport_apply_camera(&rt->display.viewport(), rt->world.camera);
    return 0;
}

int myx_runtime_set_display_density(myx_runtime *rt, float density) {
    if (!rt) return -1;
    if (!rt->display.valid()) {
        int w = myx_runtime_width(rt), h = myx_runtime_height(rt);
        if (w <= 0 || h <= 0) return -1;
        if (!rt->display.init(w, h, density)) return -1;
        return 0;
    }
    return rt->display.set_density(density) ? 0 : -1;
}

int myx_runtime_set_logical_size(myx_runtime *rt, int width, int height) {
    if (!rt || !rt->display.valid()) return -1;
    return rt->display.set_logical(width, height) ? 0 : -1;
}

int myx_runtime_display_info_get(const myx_runtime *rt, myx_display_info *out) {
    if (!rt || !out || !rt->display.valid()) return -1;
    myx::DisplayInfo info = rt->display.info();
    out->physical_width = info.physical_width;
    out->physical_height = info.physical_height;
    out->logical_width = info.logical_width;
    out->logical_height = info.logical_height;
    out->density = info.density;
    out->aspect = info.aspect;
    return 0;
}

int myx_runtime_pointer_to_logical(const myx_runtime *rt, float physical_x,
                                   float physical_y, float *logical_x, float *logical_y) {
    if (!rt || !logical_x || !logical_y || !rt->display.valid()) return -1;
    return rt->display.physical_to_logical(physical_x, physical_y, *logical_x, *logical_y)
               ? 0 : -1;
}

int myx_runtime_pointer_to_ndc(const myx_runtime *rt, float physical_x,
                               float physical_y, float *ndc_x, float *ndc_y) {
    if (!rt || !ndc_x || !ndc_y || !rt->display.valid()) return -1;
    return rt->display.physical_to_ndc(physical_x, physical_y, *ndc_x, *ndc_y)
               ? 0 : -1;
}

void myx_runtime_pause(myx_runtime *rt) {
    if (!rt) return;
    if (rt->state == MYX_RT_RUNNING) {
        rt->state = MYX_RT_PAUSED;
        /* Drop partial simulation time and the frame delta: a paused interval
         * must not be converted into catch-up substeps on resume. */
        rt->frame_delta = 0.0;
        if (rt->world.physics) rt->world.physics->reset_accumulator();
    }
}

void myx_runtime_resume(myx_runtime *rt) {
    if (!rt) return;
    if (rt->state == MYX_RT_PAUSED) {
        rt->state = MYX_RT_RUNNING;
        rt->frame_delta = 0.0;
        rt->world.manual_step_frame = 0;
        if (rt->world.physics) rt->world.physics->reset_accumulator();
    }
}

char *myx_runtime_diagnostics(myx_runtime *rt) {
    const char *active = rt ? myx_runtime_backend_name(rt) : "unavailable";
    const char *format =
        "Myoxmyox runtime diagnostics:\n"
        "  mini3 version: 0.2.0 (vendored commit 21f60e9, no local patches)\n"
        "  backends available: mock, software, GLES3 (platform supplied)\n"
        "  active backend: %s\n"
        "  native GPU backend: optional GLES3 with software fallback\n"
        "  shading modes: flat, gouraud, unlit\n"
        "  max directional lights: 4, max point lights: 8\n"
        "  skyboxes: solid, gradient, cubemap (backend dependent)\n"
        "  material emission: supported\n"
        "  material specular: Blinn-Phong (color, strength, shininess; off by default)\n"
        "  display: physical framebuffer vs logical UI units, density scale,\n"
        "           runtime resize, pointer coordinate mapping\n"
        "  smoothing: m3_mesh_compute_smooth_normals, custom camera matrices\n"
        "  physics: rigidbodies (box/sphere), ropes, scene raycasting\n"
        "  physics stepping: automatic per frame (fixed 1/60 s substeps, "
        "delta clamped to 0.25 s); manual physics_step() supported\n"
        "  texture update: RGBA copy, recreate, cache invalidation and material rebind\n"
        "  particles: CPU simulation (software-safe); GPU transform-feedback\n"
        "             when the active GLES3 backend advertises it\n"
        "  decals: surface-projected (triangle-clipped), alpha blended\n";
    int length = snprintf(nullptr, 0, format, active);
    if (length < 0) return nullptr;
    char *out = (char *)malloc((size_t)length + 1);
    if (out) snprintf(out, (size_t)length + 1, format, active);
    return out;
}

void myx_runtime_install_crash_handler(const char *game_id, const char *report_path) {
    /* Delegate to the installed platform crash reporter. The POSIX adapter
     * (platform/host/posix/myx_platform_posix_crash.cpp) handles the
     * async-signal-safe write/re-raise; the portable std adapter is a no-op.
     * The core never touches sigaction/open/close/raise directly, and never
     * references a host adapter symbol: if no reporter is installed the
     * call is a deliberate no-op (correct for supervised hosts, ADR 0003). */
    const myx::PlatformServices svcs = myx::platform_services();
    if (!svcs.crash) return;
    const_cast<myx::PlatformCrashReporter*>(svcs.crash)
        ->install(game_id ? game_id : "", report_path ? report_path : "/tmp/myox_crash.log");
}

} /* extern "C" */
