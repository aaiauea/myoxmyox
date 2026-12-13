/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_renderer.h - Myoxmyox wrapper around mini3.
 *
 * Owns one mini3 software backend instance and renders an m3_scene through it.
 * Wraps the CPU reference backend (see docs/adr/0005-mini3-no-gpu-backend.md);
 * a native GLES backend can be dropped in behind the same interface later.
 *
 * This is C++; it includes mini3 public headers directly.
 */
#ifndef MYX_RENDERER_H
#define MYX_RENDERER_H

#include "myx_2d.h"
#include <cstdint>
#include <cstddef>

/* mini3 headers are plain C without __cplusplus guards; wrap them so the
 * C++ compiler does not mangle the symbols. */
#ifdef __cplusplus
extern "C" {
#endif
#include "mini3/m3_light.h"
#ifdef __cplusplus
}
#endif

struct m3_scene;
struct m3_camera;
struct m3_mesh;

#ifdef __cplusplus
extern "C" {
#endif
/* (mini3 is C; we forward-declare its opaque types above and include the real
 * headers in the .cpp, avoiding leaking mini3 types into this header.) */
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus

class MyxRenderer {
public:
    /* width/height of the render target (in-memory framebuffer). */
    MyxRenderer(int width, int height);
    ~MyxRenderer();

    bool valid() const { return backend_ != nullptr; }

    void set_scene(m3_scene *scene) { scene_ = scene; }
    void set_camera(m3_camera *camera) { camera_ = camera; }
    void set_lighting(const m3_lighting *lighting) { lighting_ = lighting; }

    /* Render the current scene. Returns the number of non-clear pixels drawn,
     * or -1 on failure. */
    int render();
    bool resize(int width, int height);
    /* Android only: attach a native window for GPU presentation; nullptr selects software. */
    bool set_native_surface(void *native_window);
    bool hardware_active() const { return hardware_active_; }
    void set_overlay(myx_overlay_fn draw, void *user) {
        overlay_ = draw;
        overlay_user_ = user;
    }

    /* Read the current framebuffer as RGBA8 (top-left origin). Caller frees with
     * free() (allocator is malloc). Returns false if unavailable. */
    bool read_pixels(uint8_t **out_rgba, int *out_w, int *out_h);

    /* Write the current framebuffer as RGBA8 into a caller-provided buffer
     * (at least buf_w * buf_h * 4 bytes). Returns false if unavailable or the
     * size does not match the render target. */
    bool read_pixels_into(uint8_t *out_rgba, int buf_w, int buf_h) const;

    /* Write the current framebuffer as a PNG file. Returns true on success. */
    bool write_png(const char *path);

    int width() const { return width_; }
    int height() const { return height_; }

private:
    void *geometry_for(m3_mesh *mesh); /* cached */
    void release_resources();

    myx_overlay_fn overlay_ = nullptr;
    void *overlay_user_ = nullptr;
    myx_2d *canvas_ = nullptr;
    uint8_t *composite_ = nullptr;
    bool composed_ = false, drawing_overlay_ = false;

    int width_, height_;
    bool hardware_active_ = false;
    m3_scene *scene_ = nullptr;
    m3_camera *camera_ = nullptr;
    const m3_lighting *lighting_ = nullptr;

    /* mini3 software backend */
    void *backend_ = nullptr;   /* m3_software* */
    const void *ri_ = nullptr;  /* m3_renderer_interface* */
    void *be_ = nullptr;        /* backend instance */

    void *shader_flat_ = nullptr;
    void *shader_gouraud_ = nullptr;

    /* geometry cache keyed by m3_mesh* (malloc'd by backend) */
    struct CacheEntry { m3_mesh *mesh; void *geometry; };
    CacheEntry *cache_ = nullptr;
    int cache_count_ = 0, cache_cap_ = 0;
};

#endif /* __cplusplus */
#endif /* MYX_RENDERER_H */
