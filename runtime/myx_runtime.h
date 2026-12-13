/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_runtime.h - Myoxmyox game runtime (C API for the host launcher).
 *
 * The runtime wraps mini3, owns the active character, implements the entire
 * myx_game_api function table, and runs a fixed-timestep game loop. One runtime
 * per process (games are isolated per process on Android / per child process on
 * host). See docs/adr/0003-process-isolation.md.
 */
#ifndef MYX_RUNTIME_H
#define MYX_RUNTIME_H

#include "myx_game_api.h"
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MYX_RT_UNINITIALIZED = 0,
    MYX_RT_INITIALIZED,
    MYX_RT_RUNNING,
    MYX_RT_PAUSED,
    MYX_RT_SHUTDOWN
} myx_runtime_state_e;

typedef struct myx_runtime myx_runtime;

typedef struct {
    int action;
    char label[32];
    float x, y, size;
    int visible;
} myx_touch_control;

/* Create a runtime. `save_root` is a directory where per-game save directories
 * are created; `active_char_dir` is a character-store directory (the active
 * character is loaded from it). */
myx_runtime *myx_runtime_create(const char *save_root, const char *active_char_dir);
void         myx_runtime_destroy(myx_runtime *rt);

/* Set the running game's id (used to isolate its save directory). Call before
 * running the game. */
void         myx_runtime_set_game_id(myx_runtime *rt, const char *game_id);

/* Load the active character from the store directory (slot from active.txt). */
int          myx_runtime_load_active_character(myx_runtime *rt);

/* The fully-populated Game API table. */
const myx_game_api *myx_runtime_api(myx_runtime *rt);

myx_runtime_state_e myx_runtime_state(const myx_runtime *rt);

/* Input injection (called by the launcher each tick before ticking). */
void myx_runtime_set_move(myx_runtime *rt, float fwd, float strafe);
void myx_runtime_set_action(myx_runtime *rt, int action, int down);

/* Run one fixed-timestep tick: on_update(dt) + on_render() + present.
 * Returns the number of non-clear pixels drawn, or -1 on error. */
int  myx_runtime_tick(myx_runtime *rt, myx_game_entry_info *entry, void *user, double dt);

/* Render-only (no update). */
int  myx_runtime_present(myx_runtime *rt);

/* Write the current framebuffer to a PNG. */
int  myx_runtime_write_screenshot(myx_runtime *rt, const char *path);

/* Read the current framebuffer as RGBA8 (top-left origin) into a
 * caller-provided buffer of at least buf_w * buf_h * 4 bytes. The buffer size
 * must match the runtime render target (see myx_runtime_width/height).
 * Returns 0 on success, -1 on failure. */
int  myx_runtime_read_pixels(myx_runtime *rt, uint8_t *out_rgba, int buf_w, int buf_h);

/* Render target dimensions in pixels (0 if unavailable). */
int  myx_runtime_width(const myx_runtime *rt);
int  myx_runtime_height(const myx_runtime *rt);
/* Resize the render target to the actual surface dimensions. */
int  myx_runtime_resize(myx_runtime *rt, int width, int height);
/* Attach/detach platform native presentation surface (Android ANativeWindow). */
int  myx_runtime_set_surface(myx_runtime *rt, void *native_window);
int  myx_runtime_hardware_active(const myx_runtime *rt);
size_t myx_runtime_touch_control_count(const myx_runtime *rt);
int myx_runtime_touch_control_get(const myx_runtime *rt, size_t index, myx_touch_control *out);

/* Pause/resume the runtime state (does not call game callbacks; the caller is
 * responsible for invoking entry->on_pause/on_resume). Ticking a paused runtime
 * is a no-op that preserves the last rendered frame. */
void myx_runtime_pause(myx_runtime *rt);
void myx_runtime_resume(myx_runtime *rt);

/* Diagnostics string (mini3 version, backend, capabilities). Caller frees. */
char *myx_runtime_diagnostics(myx_runtime *rt);

/* Install a crash handler that writes a minimal report to `report_path` on a
 * fatal signal. Safe to call once at process start. */
void myx_runtime_install_crash_handler(const char *game_id, const char *report_path);

#ifdef __cplusplus
}
#endif

#endif /* MYX_RUNTIME_H */
