/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * hello_character.c - Mandatory example game for Myoxmyox V0.1.
 *
 * A small 3D scene where the player's own character (with its painted skins and
 * chosen hat) walks around using on-screen-style controls. Demonstrates: init,
 * input, fixed-timestep update, camera, mini3 rendering (via the runtime), scene
 * management, the character API, save data (last position), and clean shutdown.
 *
 * This is a native shared library. It links ONLY against the Game API header and
 * exports `myx_game_entry`. It never sees mini3 or runtime internals.
 */
#include "myx_game_api.h"

#include <stdio.h>
#include <string.h>
#include <math.h>

typedef struct {
    myx_node character_root;   /* returned by build_character_model */
    float pos_x, pos_z;        /* ground-plane position */
    float heading;             /* facing angle (radians) */
    int    initialized;
} GameState;

static GameState g_state;

/* Load last position from save storage on init. */
static void load_position(GameState *s, const myx_game_api *api) {
    myx_save *sv = api->save_open("progress");
    if (!sv) return;
    char buf[64];
    size_t n = api->save_read(sv, "lastpos", buf, sizeof(buf) - 1);
    if (n > 0) {
        buf[n] = '\0';
        float x = 0, z = 0, h = 0;
        if (sscanf(buf, "%f %f %f", &x, &z, &h) == 3) {
            s->pos_x = x; s->pos_z = z; s->heading = h;
        }
    }
    api->save_close(sv);
}

/* Persist position every few frames. */
static void save_position(const GameState *s, const myx_game_api *api) {
    myx_save *sv = api->save_open("progress");
    if (!sv) return;
    char buf[64];
    int n = snprintf(buf, sizeof(buf), "%.3f %.3f %.3f", s->pos_x, s->pos_z, s->heading);
    api->save_write(sv, "lastpos", buf, (size_t)n);
    api->save_close(sv);
}

/* Top-down displacement indicator, composited after the 3D pass. */
static void draw_map(void *user, const myx_2d_api *ui, myx_2d *canvas, int w, int h) {
    const GameState *s = user;
    ui->viewport(canvas, w - 52, h - 52, 42, 42);
    ui->fill_rect(canvas, (myx_2d_rect){0, 0, 42, 42}, 0x101828bc);
    ui->outline_rect(canvas, (myx_2d_rect){0, 0, 42, 42}, 1, 0xffffff80);
    ui->line(canvas, 21.5f, 4, 21.5f, 38, 1, 0xffffff50);
    ui->line(canvas, 4, 21.5f, 38, 21.5f, 1, 0xffffff50);
    ui->circle(canvas, 21.5f + 16 * tanhf(s->pos_x / 4),
               21.5f - 16 * tanhf(s->pos_z / 4), 3, 0x55ffccff);
}

static void on_init(void *user, const myx_game_api *api) {
    (void)user; /* the game owns its state; the launcher's user pointer is opaque */
    GameState *s = &g_state;
    memset(s, 0, sizeof(*s));

    myx_world *world = api->world_create();
    const myx_character *c = api->get_active_character();
    if (!world || !c) return;

    s->character_root = api->build_character_model(world, c, 1.8f);
    api->node_set_transform(s->character_root, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1);

    /* camera: perspective + chase view */
    api->camera_perspective(55.0f, 1.0f, 0.1f, 100.0f);
    api->camera_look_at(0.0f, 2.2f, 5.0f,  /* eye */
                        0.0f, 0.9f, 0.0f,  /* target */
                        0.0f, 1.0f, 0.0f); /* up */

    load_position(s, api);
    if (api->struct_size >= offsetof(myx_game_api, set_overlay) + sizeof(api->set_overlay)
        && api->set_overlay) api->set_overlay(draw_map, s);
    s->initialized = 1;
}

static void on_update(void *user, const myx_game_api *api, double dt) {
    (void)user;
    GameState *s = &g_state;
    if (!s->initialized) return;

    float fwd = 0, strafe = 0;
    api->input_get_move(&fwd, &strafe);

    /* simple movement on the ground plane */
    float speed = 1.6f;
    s->pos_x += (fwd * (float)sin(s->heading) + strafe * (float)cos(s->heading)) * speed * (float)dt;
    s->pos_z += (fwd * (float)cos(s->heading) - strafe * (float)sin(s->heading)) * speed * (float)dt;

    /* face direction of travel a little for liveliness (visual only) */
    if (fwd != 0.0f || strafe != 0.0f) s->heading += 0.0f;

    api->node_set_transform(s->character_root, s->pos_x, 0.0f, s->pos_z, 0, 0, 0, 1, 1, 1, 1);

    /* keep camera following */
    api->camera_look_at(s->pos_x, 2.2f, s->pos_z + 5.0f,
                        s->pos_x, 0.9f, s->pos_z,
                        0.0f, 1.0f, 0.0f);

    /* persist roughly every frame is fine at this scale */
    save_position(s, api);
}

static void on_render(void *user, const myx_game_api *api) {
    (void)user; (void)api;
    /* transforms already updated; runtime renders the world on present(). */
}

static void on_input(void *user, const myx_game_api *api, int action, int down) {
    (void)user; (void)api; (void)action; (void)down;
}

static void on_pause(void *user, const myx_game_api *api) { (void)user; (void)api; }
static void on_resume(void *user, const myx_game_api *api) { (void)user; (void)api; }

static void on_shutdown(void *user, const myx_game_api *api) {
    (void)user;
    save_position(&g_state, api); /* ensure last position is persisted */
}

/* Exported entry point. Static storage, owned by the game. */
static myx_game_entry_info g_entry;

myx_game_entry_info *myx_game_entry(void) {
    memset(&g_entry, 0, sizeof(g_entry));
    g_entry.struct_size = sizeof(myx_game_entry);
    g_entry.entry_abi_version = MYX_ENTRY_ABI_VERSION;
    g_entry.game_id = "org.myoxmyox.helloc";
    g_entry.display_name = "Block Walker";
    g_entry.version_major = 1; g_entry.version_minor = 0; g_entry.version_patch = 0;
    g_entry.on_init = on_init;
    g_entry.on_update = on_update;
    g_entry.on_render = on_render;
    g_entry.on_input = on_input;
    g_entry.on_pause = on_pause;
    g_entry.on_resume = on_resume;
    g_entry.on_shutdown = on_shutdown;
    return &g_entry;
}
