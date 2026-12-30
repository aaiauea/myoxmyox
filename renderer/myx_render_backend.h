/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_render_backend.h - engine-owned, backend-neutral renderer device API.
 *
 * Mini3 already defines the scene/frame and draw-submission contract. This
 * small descriptor adds only the platform services Myoxmyox needs around that
 * contract: optional texture resources, pixel readback, presentation and
 * frame-status reporting. It deliberately does not define another scene or
 * draw API, so existing Mini3 backends remain usable.
 *
 * The descriptor and its `user` object must outlive the backend instance.
 * A backend owns the instance returned by renderer->create and destroys it
 * with renderer->destroy. Texture handles are owned by the backend and are
 * released through texture_ops or when the backend is destroyed.
 */
#ifndef MYX_RENDER_BACKEND_H
#define MYX_RENDER_BACKEND_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct m3_texture;

/* Optional texture-resource hooks. The source pointer is borrowed and is
 * stable until the matching destroy call. `sync` is called before submission
 * so filter/wrap changes do not require a pixel upload. Pixel replacement is
 * reported by MyxRenderer::texture_replaced(), which destroys the old handle
 * before the Mini3 texture is destroyed. */
typedef struct MyxRendererTextureOps {
    void *(*create)(void *backend, const struct m3_texture *source);
    int (*sync)(void *backend, const struct m3_texture *source, void *handle);
    void (*destroy)(void *backend, const struct m3_texture *source, void *handle);
} MyxRendererTextureOps;

/* All pixel buffers are tightly packed, top-left-origin RGBA8. Readback and
 * presentation return 1 on success and 0 on failure. */
typedef int (*MyxRendererReadPixelsFn)(void *backend, void *user,
                                       uint8_t *out_rgba, int width, int height);
typedef int (*MyxRendererPresentRgbaFn)(void *backend, void *user,
                                        const uint8_t *rgba, int width, int height);

/* Optional status hooks. frame_status returns 1 for a valid frame and 0 after
 * a backend error. visible_pixels returns a non-clear pixel count, or -1 when
 * that count would require an expensive GPU readback. */
typedef int (*MyxRendererFrameStatusFn)(void *backend, void *user);
typedef int (*MyxRendererVisiblePixelsFn)(void *backend, void *user);

/* Optional platform presentation hook, called after the scene and any CPU
 * overlay/composite have been submitted. A windowing backend can blit its
 * offscreen target and swap its surface here. Return 1 on success. */
typedef int (*MyxRendererPresentFrameFn)(void *backend, void *user);

enum {
    MYX_RENDERER_BACKEND_GPU = 1u << 0,
    MYX_RENDERER_BACKEND_INDEXED_GEOMETRY = 1u << 1,
    MYX_RENDERER_BACKEND_READBACK = 1u << 2,
    MYX_RENDERER_BACKEND_PRESENT_RGBA = 1u << 3,
    MYX_RENDERER_BACKEND_VISIBLE_PIXELS = 1u << 4,
    MYX_RENDERER_BACKEND_SKYBOX = 1u << 5,
    /* Backend can simulate+render particles on the GPU (transform feedback
     * on GLES3). Only set when the implementation really does so; CPU-only
     * backends must leave it clear. */
    MYX_RENDERER_BACKEND_GPU_PARTICLES = 1u << 6
};

/* Plain-data GPU particle emitter description (mirrors the CPU emitter
 * config; the GLES backend copies what it needs at creation). Arrays are
 * RGBA / XYZ triples as noted. `space` is 0=world, 1=local (the render call
 * supplies the model matrix for local-space emitters). */
typedef struct MyxGpuParticleDesc {
    uint32_t capacity;
    float lifetime_min, lifetime_max;
    float velocity[3], velocity_spread[3], position_spread[3];
    float acceleration[3], gravity[3];
    float gravity_scale, damping;
    float size_begin_min, size_begin_max, size_end_min, size_end_max;
    float color_begin_min[4], color_begin_max[4];
    float color_end_min[4], color_end_max[4];
    float rotation_min, rotation_max;
    float angular_velocity_min, angular_velocity_max;
    uint32_t seed;
    int32_t space;
    const struct m3_texture *texture; /* borrowed; may be NULL */
} MyxGpuParticleDesc;

/* Optional GPU particle hooks. Handles are owned by the backend and must be
 * destroyed (destroy_emitter) before the backend instance is destroyed;
 * MyxRenderer does this on backend switches. All functions return 1 on
 * success, 0 on failure (the renderer then falls back to CPU particles).
 * `update` advances simulation by dt seconds and spawns up to
 * `spawn_count` particles (emission budget + bursts, computed CPU-side).
 * `render` draws the current state as camera-facing billboards inside the
 * current frame (between begin/end frame).
 *
 * Transform contract (exactly-once): `update` receives the emitter's world
 * pose (`origin` + `basis`, column-major like m3_mat4). For world-space
 * emitters the backend spawns into world coordinates and `render` receives
 * the identity model. For local-space emitters the backend stores particles
 * in emitter-local coordinates (it must NOT bake the pose into spawns) and
 * `render` receives the emitter pose as `model`, which is applied exactly
 * once at draw time — so local particles follow emitter motion, matching
 * the CPU path. Acceleration/gravity are applied in the stored space,
 * again matching the CPU local/world semantics.
 *
 * `set_gravity` (optional, may be NULL) is called when the particle
 * system's gravity changes after binding; backends that bake gravity into
 * an emitter at creation must implement it so existing GPU emitters follow
 * runtime gravity changes. */
typedef struct MyxRendererParticleOps {
    void *(*create_emitter)(void *backend, void *user, const MyxGpuParticleDesc *desc);
    void (*destroy_emitter)(void *backend, void *user, void *handle);
    int (*update)(void *backend, void *user, void *handle, float dt,
                  uint32_t spawn_count, uint32_t frame_seed,
                  const float origin[3], const float basis[16]);
    int (*render)(void *backend, void *user, void *handle,
                  const float view_proj[16], const float model[16],
                  const float cam_right[3], const float cam_up[3]);
    int (*set_gravity)(void *backend, void *user, void *handle,
                       const float gravity[3]); /* optional; NULL = creation-time only */
    /* Discard every live GPU particle and reset spawn state, reusing the
     * emitter's existing buffers (no recreation). Called by the renderer
     * after ParticleEmitter::clear()/reset() on a GPU-simulated emitter.
     * Optional: backends without it get their binding destroyed and
     * recreated by the renderer instead. */ 
    int (*clear_emitter)(void *backend, void *user, void *handle);
    uint32_t flags; /* bit 0: transform-feedback simulation */
} MyxRendererParticleOps;

typedef struct MyxRendererBackend {
    /* const m3_renderer_interface * (Mini3 uses an anonymous C typedef). */
    const void *renderer;
    const MyxRendererTextureOps *texture_ops; /* NULL for backends without GPU textures */
    void *user;                              /* passed to create and status callbacks */

    MyxRendererReadPixelsFn read_pixels;       /* optional */
    MyxRendererPresentRgbaFn present_rgba;     /* optional; required for GPU overlays/fallback */
    MyxRendererFrameStatusFn frame_status;     /* optional */
    MyxRendererVisiblePixelsFn visible_pixels; /* optional */

    const char *name;                        /* diagnostic name, may be NULL */
    uint32_t flags;                          /* MYX_RENDERER_BACKEND_* */
    MyxRendererPresentFrameFn present_frame; /* optional; window/surface swap */
    const MyxRendererParticleOps *particle_ops; /* optional; GPU particles */
} MyxRendererBackend;

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* MYX_RENDER_BACKEND_H */
