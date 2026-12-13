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
    /* Optional touch-control registration tail. x/y are normalized screen
     * centers; size is a radius fraction of the shorter screen dimension.
     * action MYX_ACTION_NONE configures the joystick. */
    int (*input_touch_control)(int action, const char *label, float x, float y,
                               float size, int visible);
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
