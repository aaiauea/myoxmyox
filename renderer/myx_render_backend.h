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
    MYX_RENDERER_BACKEND_SKYBOX = 1u << 5
};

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
} MyxRendererBackend;

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* MYX_RENDER_BACKEND_H */
