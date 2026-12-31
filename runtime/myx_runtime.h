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
#include "myx_render_backend.h"
#include <stddef.h>
#ifdef __cplusplus
#include "myx_input.h"
#endif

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

/* Native engine extension: select a rendering device. The descriptor and its
 * user object must remain alive until another device is selected or the
 * runtime is destroyed. Returns 0 on success and -1 on failure; the previous
 * device remains active when selection fails. */
int myx_runtime_set_backend(myx_runtime *rt, const MyxRendererBackend *backend);
/* Restore the portable in-memory software device. This is also the safe
 * transition before a platform destroys a GPU context. Returns 0/-1. */
int myx_runtime_set_software_backend(myx_runtime *rt);
const char *myx_runtime_backend_name(const myx_runtime *rt);
int myx_runtime_backend_is_gpu(const myx_runtime *rt);

myx_runtime_state_e myx_runtime_state(const myx_runtime *rt);

#ifdef __cplusplus
/* Native engine extension API. The returned controller-independent input
 * system is owned by the runtime and remains valid until runtime_destroy. */
myx::InputSystem *myx_runtime_input_system(myx_runtime *rt);
myx::VirtualJoystick *myx_runtime_virtual_joystick(myx_runtime *rt);
myx::DPad *myx_runtime_dpad(myx_runtime *rt);
#endif

/* Input injection (called by the launcher each tick before ticking). */
void myx_runtime_set_move(myx_runtime *rt, float fwd, float strafe);
void myx_runtime_set_action(myx_runtime *rt, int action, int down);

/* Run one frame tick: on_update(dt) + automatic physics advance/sync +
 * on_render() + present.
 *
 * `dt` is the elapsed frame time in seconds. It is clamped to [0, 0.25] and is
 * the value handed to on_update() and reported by the Game API's
 * get_delta_time(); the same delta drives automatic physics stepping (fixed
 * substeps, so behaviour does not depend on the frame rate). While paused the
 * tick is a no-op, no physics advances and the frame delta is reported as 0.
 *
 * Returns the backend's visible-pixel count when available (software), zero
 * when a GPU count would require an expensive readback, or -1 on error. */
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

/* Render target dimensions in pixels (0 if unavailable). These are physical
 * pixels, i.e. the real framebuffer size. */
int  myx_runtime_width(const myx_runtime *rt);
int  myx_runtime_height(const myx_runtime *rt);

/* ---- display, DPI and runtime resolution ----
 * Physical pixels are the 3D render target; logical units are device-independent
 * UI coordinates. Density (physical pixels per logical unit) never changes the
 * render resolution. See runtime/myx_display.h. */
typedef struct myx_display_info {
    int physical_width;
    int physical_height;
    int logical_width;
    int logical_height;
    float density;
    float aspect;
} myx_display_info;

/* Resize the render target (physical pixels) at runtime. Updates every
 * backend viewport, the display model, and the current world camera's aspect
 * ratio (a custom projection override is retained by the camera). Returns 0 on
 * success, -1 for invalid dimensions or a backend rejection (nothing changes).
 * Call on the thread that renders (the Android render thread applies surface
 * changes this way). */
int  myx_runtime_resize(myx_runtime *rt, int width, int height);

/* Set display density (physical pixels per logical unit, e.g. Android
 * displayMetrics.density or a desktop DPI scale). Logical size is recomputed;
 * the render resolution is unchanged. Returns 0 on success, -1 on invalid
 * input. */
int  myx_runtime_set_display_density(myx_runtime *rt, float density);

/* Optional explicit logical UI size, independent of density. */
int  myx_runtime_set_logical_size(myx_runtime *rt, int width, int height);

/* Query the current display model. Returns 0 on success, -1 on failure. */
int  myx_runtime_display_info_get(const myx_runtime *rt, myx_display_info *out);

/* Pointer/touch input mapping. `physical_x/physical_y` are framebuffer pixels
 * with a top-left origin (for example Android MotionEvent.getX/getY on a
 * surface view, or a browser clientX * devicePixelRatio). The output is a
 * logical UI position or a normalized device coordinate ([-1,1], y up) using
 * logical coordinates, so picking is independent of the render resolution.
 * Returns 0 on success, -1 on failure. */
int  myx_runtime_pointer_to_logical(const myx_runtime *rt, float physical_x,
                                    float physical_y, float *logical_x, float *logical_y);
int  myx_runtime_pointer_to_ndc(const myx_runtime *rt, float physical_x,
                                float physical_y, float *ndc_x, float *ndc_y);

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
