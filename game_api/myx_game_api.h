/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_game_api.h - Myoxmyox Game API (C ABI).
 *
 * This is the ONLY interface a game sees. A game does NOT link against any
 * runtime or mini3 symbol; the runtime passes the game a pointer to a
 * `myx_game_api` table of function pointers at load time. The table begins with
 * `struct_size` + `api_version` so older games keep running on newer runtimes.
 *
 * Strings/buffers crossing the boundary:
 *   - The runtime owns the `myx_character` returned by get_active_character for
 *     the duration of a frame; treat it as read-only.
 *   - Textures/meshes/materials/nodes are opaque handles owned by the runtime;
 *     the game must not free them.
 *   - `save_read` writes into a caller-provided buffer of `cap` bytes.
 *   - `myx_game_entry` is returned by the exported `myx_game_entry()` symbol
 *     and must point to static storage owned by the game.
 */
#ifndef MYX_GAME_API_H
#define MYX_GAME_API_H

#include <stdint.h>
#include <stddef.h>
#include "myx_2d.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- versions ---- */
#define MYX_API_VERSION        1
#define MYX_ENTRY_ABI_VERSION  1

/* ---- opaque handles (owned by the runtime) ----
 * world/save/character are opaque structs used through pointers
 * (myx_world*, myx_save*, const myx_character*). node/mesh/material/texture
 * are opaque POINTER handles: a myx_node IS a pointer to an opaque object.
 * This keeps the handle types closed (games cannot construct them) while
 * remaining a plain C ABI. */
typedef struct myx_world     myx_world;
typedef struct myx_node_impl *myx_node;
typedef struct myx_mesh_impl *myx_mesh;
typedef struct myx_material_impl *myx_material;
typedef struct myx_texture_impl *myx_texture;
typedef struct myx_skybox_impl *myx_skybox;
typedef struct myx_body_impl *myx_body;
typedef struct myx_rope_impl *myx_rope;
typedef struct myx_particle_emitter_impl *myx_particle_emitter;
typedef struct myx_decal_impl *myx_decal;
typedef struct myx_save      myx_save;

/* Forward decl of the character (defined in character/myx_character.h). */
typedef struct myx_character myx_character;

/* ---- log severity ---- */
typedef enum {
    MYX_LOG_DEBUG = 0,
    MYX_LOG_INFO,
    MYX_LOG_WARN,
    MYX_LOG_ERROR
} myx_log_level;

/* ---- on-screen control action ids (input) ---- */
typedef enum {
    MYX_ACTION_NONE = 0,
    MYX_ACTION_UP,
    MYX_ACTION_DOWN,
    MYX_ACTION_LEFT,
    MYX_ACTION_RIGHT,
    MYX_ACTION_JUMP,
    MYX_ACTION_BACK
} myx_action;

typedef enum { MYX_INPUT_DIRECTION_2D=0, MYX_INPUT_DIRECTION_3D, MYX_INPUT_AXIS, MYX_INPUT_BUTTON, MYX_INPUT_TRIGGER, MYX_INPUT_ACTION, MYX_INPUT_CUSTOM } myx_input_kind;
typedef enum { MYX_INPUT_PRESSED=0, MYX_INPUT_HELD, MYX_INPUT_RELEASED, MYX_INPUT_CANCELLED, MYX_INPUT_VALUE } myx_input_phase;
typedef enum { MYX_INPUT_PASS=0, MYX_INPUT_CONSUME=1 } myx_input_disposition;
typedef enum { MYX_INPUT_POLICY_OPEN=0, MYX_INPUT_POLICY_RESTRICTED=1, MYX_INPUT_POLICY_NONE=2 } myx_input_policy;
/* Event strings/custom data are borrowed and valid only during the callback.
 * Direction components are in [-1,1], amount in [0,1], axes use [-1,1],
 * trigger scalars use [0,1]. */
typedef struct {
    uint32_t struct_size;
    int32_t kind, phase;
    float direction[3], amount, scalar;
    int32_t active;
    const char *control, *custom_type, *method_id, *player_id, *device;
    const char *remap_control; /* interceptor may set a replacement control name */
    uint64_t sequence;
    double timestamp_seconds;
    const uint8_t *custom_data;
    size_t custom_size;
} myx_input_event;
typedef struct {
    float camera_position[3], camera_rotation_xyzw[4];
    int32_t camera_valid;
    uint64_t frame;
    double time_seconds;
} myx_input_context;
typedef void (*myx_input_subscriber_fn)(const myx_input_event *event,
                                        const myx_input_context *context, void *user);
typedef int (*myx_input_interceptor_fn)(myx_input_event *event,
                                        const myx_input_context *context, void *user);

/* ---- physics query types (used by the physics/raycast tail) ----
 * Initialize struct_size. `direction` is normalized by the runtime, so
 * `myx_raycast_hit.distance` is a world-space distance. `max_distance <= 0`
 * means unlimited. */
typedef struct {
    uint32_t struct_size;   /* sizeof(myx_ray) */
    float origin[3];
    float direction[3];
    float max_distance;
} myx_ray;

typedef struct {
    uint32_t struct_size;   /* sizeof(myx_raycast_hit) */
    myx_node object;        /* hit scene node; NULL when nothing was hit */
    float point[3];         /* world-space hit position */
    float normal[3];        /* world-space unit normal, facing the ray */
    float distance;         /* world-space distance along the direction */
    int32_t triangle_index; /* mesh triangle index, -1 for primitive hits */
} myx_raycast_hit;

/* ---- material shading modes for material_create_ex ---- */
enum { MYX_SHADING_FLAT = 0, MYX_SHADING_GOURAUD = 1, MYX_SHADING_UNLIT = 2 };

/* ---- frame timing statistics (get_frame_stats) ---- */
typedef struct myx_frame_stats {
    uint32_t struct_size;      /* sizeof(myx_frame_stats) */
    uint64_t frame_number;     /* ticks executed since runtime creation */
    double elapsed_seconds;    /* seconds since the runtime started */
    float delta_seconds;       /* clamped delta of the current frame */
    float update_ms;           /* last update + physics + effects time (ms) */
    float render_ms;           /* last on_render + present time (ms) */
    int32_t visible_pixels;    /* last present result; -1 when unavailable */
} myx_frame_stats;

/* ---- particles / decals (used by the effects tail) ----
 * Initialize struct_size to sizeof the desc. Ranges are min/max pairs;
 * colors are RGBA component ranges (clamped to [0,1] by the runtime).
 * `anchor_node` (may be NULL) attaches the emitter/decal to a scene node:
 * emitter pose follows the node's world pose; a decal re-projects when the
 * anchor moves. `texture` is an opaque myx_texture handle (may be NULL for
 * untextured vertex-colored particles/decals). */
enum { MYX_PARTICLE_SPACE_WORLD = 0, MYX_PARTICLE_SPACE_LOCAL = 1 };
enum { MYX_PARTICLE_SIM_AUTO = 0, MYX_PARTICLE_SIM_CPU = 1, MYX_PARTICLE_SIM_GPU = 2 };

typedef struct {
    uint32_t struct_size;       /* sizeof(myx_particle_emitter_desc) */
    int32_t space;              /* MYX_PARTICLE_SPACE_* */
    int32_t simulation;         /* MYX_PARTICLE_SIM_* */
    myx_node anchor_node;
    myx_texture texture;
    float position[3];
    float rotation_xyzw[4];
    float emission_rate;        /* particles/second; 0 = burst only */
    int32_t emitting;
    float lifetime_min, lifetime_max;
    float velocity[3], velocity_spread[3], position_spread[3];
    float acceleration[3], gravity_scale, damping;
    float size_begin_min, size_begin_max, size_end_min, size_end_max;
    float color_begin_min[4], color_begin_max[4];
    float color_end_min[4], color_end_max[4];
    float rotation_min, rotation_max, angular_velocity_min, angular_velocity_max;
    uint32_t capacity;
    uint64_t seed;              /* deterministic RNG seed */
} myx_particle_emitter_desc;

typedef struct {
    uint32_t struct_size;       /* sizeof(myx_decal_desc) */
    myx_node anchor_node;       /* NULL = snapshot projection */
    myx_texture texture;
    float position[3]; /* world space, always (anchored or not) */
    float normal[3];   /* world space, always */
    float rotation;             /* radians around the normal */
    float width, height;
    float tint_rgba[4];
    float opacity;
    float lifetime;             /* seconds; <= 0 = persistent */
    float fade_duration;        /* fade-out ramp at end of life */
    float depth_bias;           /* world units along the surface normal */
    float max_angle_degrees;    /* 0 = accept all intersecting triangles */
} myx_decal_desc;

/* ---- the function table (see top comment for ownership rules) ---- */
typedef struct myx_game_api myx_game_api;

struct myx_game_api {
    uint32_t struct_size;   /* sizeof(myx_game_api) */
    uint32_t api_version;   /* MYX_API_VERSION */

    /* logging */
    void (*log)(int level, const char *tag, const char *fmt, ...);

    /* world / scene graph */
    myx_world* (*world_create)(void);
    myx_node   (*world_add_node)(myx_world *w, const char *name);
    void (*node_set_transform)(myx_node n,
                               float px, float py, float pz,
                               float qx, float qy, float qz, float qw,
                               float sx, float sy, float sz);
    void (*node_set_mesh)(myx_node n, myx_mesh mesh);
    void (*node_set_material)(myx_node n, myx_material mat);

    /* geometry */
    myx_mesh (*mesh_box)(float w, float h, float d);
    myx_mesh (*mesh_cube)(float side);
    myx_mesh (*mesh_plane)(float w, float d);

    /* materials / textures */
    myx_material (*material_create)(float r, float g, float b, int gouraud);
    void        (*material_set_texture)(myx_material m, myx_texture t);
    myx_texture (*texture_create)(const uint8_t *rgba, int w, int h);
    void        (*texture_update)(myx_texture t, const uint8_t *rgba, int w, int h);

    /* camera */
    void (*camera_perspective)(float fov_y_deg, float aspect, float near, float far);
    void (*camera_look_at)(float ex, float ey, float ez,
                           float tx, float ty, float tz,
                           float ux, float uy, float uz);

    /* character (read-only access to the active character) */
    const myx_character* (*get_active_character)(void);
    /* Build a six-part humanoid + hat into the world; returns the root node.
     * `scale` is the total height in world units. */
    myx_node (*build_character_model)(myx_world *w, const myx_character *c, float scale);
    /* Read a part's skin pixels (RGBA8, MYX_SKIN_W x MYX_SKIN_H). Read-only. */
    int (*get_part_skin)(const myx_character *c, int part,
                         const uint8_t **out_rgba, int *w, int *h);

    /* input (polled by the game each update) */
    void (*input_get_move)(float *fwd, float *strafe);     /* each in [-1,1] */
    int  (*input_is_down)(int action);                     /* 1 if held */

    /* per-game save storage (private directory, isolated per game) */
    myx_save* (*save_open)(const char *name);
    size_t    (*save_read)(myx_save *s, const char *key, void *buf, size_t cap);
    int       (*save_write)(myx_save *s, const char *key, const void *buf, size_t len);
    int       (*save_list)(myx_save *s, char keys[][64], int max_keys);
    int       (*save_delete)(myx_save *s, const char *key);
    void      (*save_close)(myx_save *s);

    /* render: draw the current world to the framebuffer */
    int  (*present)(void);

    /* timing */
    double (*get_time)(void);

    /* audio (declared; V0.1 backend is a no-op — see docs/adr/0004-audio-backend.md) */
    int  (*audio_play_sfx)(const char *name);
    int  (*audio_play_music)(const char *name, int loop);
    void (*audio_set_volume)(float v);
    /* Optional tail: check struct_size before use. NULL disables the overlay. */
    void (*set_overlay)(myx_overlay_fn draw, void *user);

    /* Optional rendering tail (check struct_size). Point lights and emissive
     * materials use Mini3's software-lighting path; skyboxes are world-owned
     * borrowed references and are rendered behind scene geometry. */
    void (*lighting_set_ambient)(myx_world *w, float r, float g, float b);
    int  (*lighting_add_directional)(myx_world *w, float dx, float dy, float dz,
                                     float r, float g, float b);
    int  (*lighting_add_point)(myx_world *w, float x, float y, float z,
                               float r, float g, float b, float constant_attenuation,
                               float linear_attenuation, float quadratic_attenuation);
    void (*material_set_emissive)(myx_material m, float r, float g, float b);
    myx_skybox (*skybox_create_solid)(float r, float g, float b);
    myx_skybox (*skybox_create_gradient)(float bottom_r, float bottom_g, float bottom_b,
                                         float top_r, float top_g, float top_b);
    void (*skybox_destroy)(myx_skybox sky);
    void (*world_set_skybox)(myx_world *w, myx_skybox sky);

    /* Optional typed input stream. Interceptors run by ascending priority,
     * then registration order; returning CONSUME stops later hooks/subscribers.
     * Existing subscribers see transformations from all passing interceptors. */
    uint64_t (*input_subscribe)(myx_input_subscriber_fn callback, void *user);
    uint64_t (*input_intercept)(int priority, myx_input_interceptor_fn callback, void *user);
    void (*input_unsubscribe)(uint64_t token);
    void (*input_set_policy)(myx_input_policy policy);
    myx_input_policy (*input_get_policy)(void);
    int (*input_register_custom_type)(const char *type_id);
    /* Game-defined C source methods. Emit only after attach/select; custom
     * payload types must first be registered above. */
    int (*input_method_register)(const char *id, const char *display_name,
                                 int developer_allowed, int player_configurable);
    int (*input_method_attach)(const char *id, const char *player_id);
    int (*input_method_detach)(const char *id, const char *player_id);
    int (*input_method_remove)(const char *id);
    int (*input_method_emit)(const char *id, const char *player_id,
                             const myx_input_event *event);

    /* ---- physics / raycasting tail (check struct_size before use) ----
     * Bodies and ropes are owned by the world. They are destroyed with
     * body_destroy / rope_destroy or when the world is recreated/destroyed.
     *
     * Units: metres, kilograms, seconds; world gravity defaults to
     * (0, -9.81, 0). A body created with mass <= 0 is static. Bodies may be
     * attached to a scene node (node may be NULL for a headless body). Bodies
     * are world-space while node transforms are local to their parent, so the
     * runtime converts in both directions: a body starts at the node's WORLD
     * transform, and after every simulation advance the body's world pose is
     * written back as the node's local transform (parent translation, rotation
     * and scale are accounted for; the node's authored local scale is left
     * untouched). Two ancestor cases cannot be represented by a T*R*S node
     * transform, and both are reported:
     *   - non-uniform or mirrored scale: position stays exact, the rotation is
     *     the composed ancestor rotation (approximate), runtime warning;
     *   - zero (collapsed) scale on an axis: the world orientation is
     *     degenerate and a world position needing that axis cannot be written at
     *     all, so such a node keeps its previous transform instead of being
     *     placed somewhere that does not match its body (distinct warning).
     * Exactness never claims more than the hierarchy can produce.
     *
     * Simulation is fixed-timestep and automatic: the runtime accumulates the
     * frame delta on every tick and runs whole 1/60 s (configurable) substeps,
     * so behaviour does not depend on the rendering frame rate and games do not
     * need to call physics_step() at all. The frame delta comes from
     * myx_runtime_tick()'s `dt` (see get_delta_time) and is clamped to
     * [0, 0.25] s; pauses do not accumulate simulation debt.
     *
     * physics_step(frame_dt) stays available for manual or specialized use. A
     * manual call made during the current frame suppresses the runtime's
     * automatic advance for that frame, so a game that keeps calling it is
     * never advanced twice. physics_set_auto_step(w, 0) disables automatic
     * stepping for a world entirely. */
    void (*physics_set_gravity)(myx_world *w, float x, float y, float z);
    /* Fixed step (clamped to [1/240, 1/10] s) and substep cap (default 8). */
    void (*physics_set_fixed_timestep)(myx_world *w, float dt, int max_substeps);
    void (*physics_set_solver_iterations)(myx_world *w, int iterations);
    /* Box (half extents) / sphere rigidbodies. Anchored at the node's current
     * WORLD transform when `node` is non-NULL. Returns NULL on failure. */
    myx_body (*body_create_box)(myx_world *w, myx_node node,
                                float hx, float hy, float hz, float mass);
    myx_body (*body_create_sphere)(myx_world *w, myx_node node,
                                   float radius, float mass);
    void (*body_destroy)(myx_body b);
    void (*body_set_mass)(myx_body b, float mass);
    void (*body_set_static)(myx_body b, int is_static);
    void (*body_set_kinematic)(myx_body b, int is_kinematic);
    void (*body_set_position)(myx_body b, float x, float y, float z);
    void (*body_set_rotation)(myx_body b, float qx, float qy, float qz, float qw);
    /* out_xyz / out_xyzw must hold 3 / 4 floats. */
    void (*body_get_position)(myx_body b, float out_xyz[3]);
    void (*body_get_rotation)(myx_body b, float out_xyzw[4]);
    void (*body_set_linear_velocity)(myx_body b, float x, float y, float z);
    void (*body_set_angular_velocity)(myx_body b, float x, float y, float z);
    void (*body_get_linear_velocity)(myx_body b, float out_xyz[3]);
    void (*body_set_damping)(myx_body b, float linear, float angular);
    void (*body_set_gravity_scale)(myx_body b, float scale);
    void (*body_set_restitution)(myx_body b, float restitution);
    void (*body_set_friction)(myx_body b, float friction);
    /* Forces/torques accumulate until the next physics step; impulses act
     * immediately. All are ignored by static and kinematic bodies. */
    void (*body_apply_force)(myx_body b, float x, float y, float z);
    void (*body_apply_impulse)(myx_body b, float x, float y, float z);
    void (*body_apply_torque)(myx_body b, float x, float y, float z);
    void (*body_apply_impulse_at)(myx_body b, float ix, float iy, float iz,
                                  float px, float py, float pz);
    /* Manual stepping (optional): advance the simulation now and synchronize
     * attached nodes. Returns the number of fixed substeps that ran (0 if the
     * world has no physics or frame_dt <= 0). Calling this inside on_update()
     * marks the frame as manually stepped and suppresses the runtime's
     * automatic advance for that frame. */
    int (*physics_step)(myx_world *w, float frame_dt);
    /* Rope: a maximum-distance constraint, never a rigid rod. Slack while the
     * anchors are closer than `length`. A NULL body means a fixed world anchor
     * and the matching anchor array is world-space; otherwise the anchor is
     * body-local. `segments` > 1 adds free intermediate points.
     * `anchor_a`/`anchor_b` may be NULL for the origin. */
    myx_rope (*physics_create_rope)(myx_world *w, myx_body a, myx_body b,
                                    const float anchor_a[3], const float anchor_b[3],
                                    float length, int iterations, int segments);
    void (*rope_set_length)(myx_rope r, float length);
    void (*rope_set_iterations)(myx_rope r, int iterations);
    void (*rope_set_damping)(myx_rope r, float damping);
    void (*rope_set_stiffness)(myx_rope r, float stiffness);
    /* 1 while the rope is at/beyond its maximum length. */
    int  (*rope_is_taut)(myx_rope r);
    void (*rope_destroy)(myx_rope r);
    /* Nearest ray hit against scene geometry (with or without rigidbodies).
     * Fills `out` (struct_size must be set) and returns 1 on a hit, 0 when the
     * ray misses (out->object is set to NULL), -1 on invalid arguments. */
    int (*world_raycast)(myx_world *w, const myx_ray *ray, myx_raycast_hit *out);
    /* Every object hit along the ray (nearest triangle of each mesh), nearest
     * first. Writes at most max_hits entries and returns the number written;
     * 0 when the ray misses. */
    int (*world_raycast_all)(myx_world *w, const myx_ray *ray,
                             myx_raycast_hit *out, int max_hits);

    /* ---- automatic stepping / frame timing tail (check struct_size) ----
     * Automatic stepping is on by default for the active world. The fixed
     * timestep, substep cap and damping/length configuration above still
     * apply; automatic stepping only decides *who* calls the advance. */
    /* Enable (1, default) or disable (0) automatic stepping. Disabling it
     * hands full control to physics_step(). */
    void (*physics_set_auto_step)(myx_world *w, int enabled);
    int  (*physics_auto_step_enabled)(myx_world *w);
    /* Simulated physics time in seconds (sum of executed fixed steps). Useful
     * to verify that automatic and manual stepping do not double advance. */
    float (*physics_simulated_time)(myx_world *w);
    /* Delta time of the current frame in seconds: the value the runtime passed
     * to on_update() and used for automatic physics stepping, after clamping.
     * Returns 0 while paused. */
    float (*get_delta_time)(void);

    /* ---- particles / decals tail (check struct_size) ----
     * Emitters and decals are owned by the world (destroyed with their
     * destroy calls or when the world is recreated/destroyed). Simulation
     * is automatic per tick (like physics): the runtime advances effects
     * after on_update() and before rendering; particle_system_update()
     * advances manually and suppresses the automatic advance for that
     * frame. GPU simulation is used only when the active backend reports
     * it (particle_emitter_is_gpu_simulated tells the truth); otherwise
     * the CPU simulation runs, including on the software renderer. */
    myx_particle_emitter (*particle_emitter_create)(myx_world *w,
                                                    const myx_particle_emitter_desc *desc);
    void (*particle_emitter_destroy)(myx_particle_emitter emitter);
    /* Spawn now. Returns particles accepted (spawned/queued); when the
     * pool is full this is less than the requested count, on both paths. */
    int (*particle_emitter_burst)(myx_particle_emitter emitter, int count);
    void (*particle_emitter_pause)(myx_particle_emitter emitter);
    void (*particle_emitter_resume)(myx_particle_emitter emitter);
    void (*particle_emitter_clear)(myx_particle_emitter emitter);
    void (*particle_emitter_reset)(myx_particle_emitter emitter, uint64_t seed);
    void (*particle_emitter_set_emitting)(myx_particle_emitter emitter, int emitting);
    void (*particle_emitter_set_position)(myx_particle_emitter emitter,
                                          float x, float y, float z);
    /* Alive particles in the CPU pool. For GPU-simulated emitters the CPU
     * pool is a shadow simulation fed by the same emission budget/bursts,
     * so this is an estimate of the GPU count, not the authoritative GPU
     * value (exact GPU counts would require a buffer readback). It is
     * therefore never silently zero while shadow particles are alive. For
     * the exact-or-unavailable GPU count use particle_emitter_gpu_count. */
    int  (*particle_emitter_count)(myx_particle_emitter emitter);
    int  (*particle_emitter_capacity)(myx_particle_emitter emitter);
    int  (*particle_emitter_is_gpu_simulated)(myx_particle_emitter emitter);
    void (*particle_system_update)(myx_world *w, float dt);
    void (*particle_system_set_gravity)(myx_world *w, float x, float y, float z);
    void (*particle_system_set_paused)(myx_world *w, int paused);
    /* Project a decal onto current scene geometry. NULL when the desc is
     * invalid or the rectangle touches no triangle. */
    myx_decal (*decal_create)(myx_world *w, const myx_decal_desc *desc);
    /* Raycast (world_raycast semantics), then project at the hit. */
    myx_decal (*decal_create_raycast)(myx_world *w, const myx_ray *ray,
                                     const myx_decal_desc *desc);
    void (*decal_destroy)(myx_decal decal);
    void (*decal_set_opacity)(myx_decal decal, float opacity);
    int  (*decal_count)(myx_world *w);
    /* Exact GPU alive count, or -1 when the emitter is GPU-simulated and
     * the active backend cannot report it without a readback (the GLES
     * transform-feedback path). For CPU emitters this equals
     * particle_emitter_count. Never returns a fabricated zero. */
    int  (*particle_emitter_gpu_count)(myx_particle_emitter emitter);

    /* ---- specular material tail (check struct_size; Mini3 0.2.0 Blinn-Phong)
     * Additive highlight on top of lighting. Defaults: no specular (strength
     * 0), black color, shininess 32. Set the color and a strength > 0 to opt
     * in. Non-finite values are ignored by the runtime/Mini3. */
    void (*material_set_specular)(myx_material m, float r, float g, float b);
    void (*material_set_specular_strength)(myx_material m, float strength);
    void (*material_set_shininess)(myx_material m, float shininess);

    /* ---- character customization tail (check struct_size; Myoxmyox 0.3.1)
     * Roblox-style avatar body shape. Each value is a multiplier around 1.0:
     * height (overall, 0.5..2.0), width (0.5..1.8), depth (0.5..1.8),
     * head (all axes, 0.5..2.0), arms (length, 0.5..2.0), legs (length,
     * 0.5..2.0). Out-of-range values are clamped. The setter edits the
     * runtime-owned active character (the pointer from get_active_character)
     * and is undoable; call build_character_model again to rebuild the model.
     * get_body_shape writes { height, width, depth, head, arms, legs }. */
    int (*character_get_body_shape)(const myx_character *c, float out_shape[6]);
    int (*character_set_body_shape)(const myx_character *c, float height, float width,
                                    float depth, float head, float arms, float legs);

    /* ---- graphics and engine convenience tail (check struct_size; Myoxmyox 0.4.0)
     *
     * Materials: material_create_ex creates a material with an explicit
     * shading mode (MYX_SHADING_FLAT / _GOURAUD / _UNLIT) and opacity in
     * [0,1]. Opacity below 1 switches the material to alpha blending.
     * material_set_opacity / material_set_blend change an existing material
     * (Mini3 supports changing blend state but not the shading mode or base
     * colour, so create a new material for those).
     *
     * Geometry: sphere, cylinder, cone and torus have positions, normals and
     * UVs; they are centred at the origin and use +Y as the vertical axis.
     * Segment counts are clamped to safe ranges. Meshes are owned by the
     * world like mesh_box.
     *
     * Textures: texture_create_png decodes PNG bytes to an RGBA8 texture;
     * texture_size reports the pixel size (returns 1 on success, 0 on error).
     *
     * Scene: node_set_parent reparents a node (NULL moves it back to the
     * scene root) and keeps its local transform. world_find_node looks up a
     * node by name (first match, NULL when missing).
     *
     * Camera: camera_set_position / camera_get_position move the eye without
     * changing orientation; camera_set_fov changes vertical FOV;
     * camera_orbit places the eye on an orbit around a target
     * (yaw/pitch in radians, pitch clamped to [-1.55, 1.55]) and looks at it.
     *
     * Performance: get_frame_stats fills `out` (set struct_size first) with
     * frame count, elapsed time, current delta, last update/render CPU time in
     * milliseconds and the last visible-pixel count (-1 when unavailable). */
    myx_material (*material_create_ex)(float r, float g, float b, int shading_mode,
                                       float opacity);
    int  (*material_set_opacity)(myx_material m, float opacity);
    int  (*material_set_blend)(myx_material m, int alpha_blend);
    myx_mesh (*mesh_sphere)(float radius, int segments, int rings);
    myx_mesh (*mesh_cylinder)(float radius, float height, int segments);
    myx_mesh (*mesh_cone)(float base_radius, float height, int segments);
    myx_mesh (*mesh_torus)(float major_radius, float minor_radius,
                           int major_segments, int minor_segments);
    myx_texture (*texture_create_png)(const void *bytes, size_t length);
    int  (*texture_size)(const myx_texture t, int *w, int *h);
    void (*node_set_position)(myx_node n, float x, float y, float z);
    void (*node_get_position)(const myx_node n, float out_xyz[3]);
    void (*node_set_scale)(myx_node n, float sx, float sy, float sz);
    void (*node_set_euler)(myx_node n, float pitch, float yaw, float roll);
    int  (*node_set_parent)(myx_node n, myx_node parent);
    myx_node (*world_find_node)(myx_world *w, const char *name);
    void (*camera_set_position)(float x, float y, float z);
    void (*camera_get_position)(float out_xyz[3]);
    void (*camera_set_fov)(float fov_y_deg);
    void (*camera_orbit)(float tx, float ty, float tz, float distance, float yaw, float pitch);
    int  (*get_frame_stats)(myx_frame_stats *out);
    /* Light editing: index refers to the lighting slots in creation order.
     * lighting_set_point updates position/color (attenuation is unchanged);
     * lighting_set_directional updates the normalized direction (surface ->
     * light) and color. Return 1 on success, 0 for a bad index or invalid
     * value. lighting_counts reports how many lights the world has. */
    int  (*lighting_set_point)(myx_world *w, int index, float x, float y, float z,
                               float r, float g, float b);
    int  (*lighting_set_directional)(myx_world *w, int index, float dx, float dy, float dz,
                                     float r, float g, float b);
    int  (*lighting_counts)(myx_world *w, int *directional, int *point);
};

/* ---- game entry point ----
 * The struct type is 'myx_game_entry_info' (not 'myx_game_entry') because the
 * exported ENTRY FUNCTION must be named 'myx_game_entry' and C puts typedef
 * names and function names in the same namespace. */
typedef struct myx_game_entry myx_game_entry_info;

struct myx_game_entry {
    uint32_t struct_size;       /* sizeof(myx_game_entry) */
    uint32_t entry_abi_version;  /* MYX_ENTRY_ABI_VERSION */
    const char *game_id;         /* reverse-DNS, e.g. org.example.mygame */
    const char *display_name;
    uint32_t version_major, version_minor, version_patch;

    void (*on_init)(void *user, const myx_game_api *api);
    void (*on_update)(void *user, const myx_game_api *api, double dt);
    void (*on_render)(void *user, const myx_game_api *api);
    void (*on_input)(void *user, const myx_game_api *api, int action, int down);
    void (*on_pause)(void *user, const myx_game_api *api);
    void (*on_resume)(void *user, const myx_game_api *api);
    void (*on_shutdown)(void *user, const myx_game_api *api);
};

/* The game exports exactly this symbol. It returns a pointer to static storage. */
typedef myx_game_entry_info *(*myx_game_entry_fn)(void);
#define MYX_GAME_ENTRY_SYMBOL "myx_game_entry"

#ifdef __cplusplus
}
#endif

#endif /* MYX_GAME_API_H */
