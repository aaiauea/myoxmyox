/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_renderer.h - Myoxmyox wrapper around Mini3 rendering devices.
 *
 * The default device is Mini3's in-memory software backend. A platform can
 * install another m3_renderer_interface through MyxRendererBackend; scene,
 * camera, material and frame ownership remain unchanged.
 */
#ifndef MYX_RENDERER_H
#define MYX_RENDERER_H

#include "myx_2d.h"
#include "myx_render_backend.h"
#include <cstdint>
#include <cstddef>

/* mini3 headers are plain C without __cplusplus guards. */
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
struct m3_skybox;
struct m3_texture;
struct m3_frame;

#ifdef __cplusplus

class MyxRenderer {
public:
    /* width/height of the render target (in-memory or backend framebuffer). */
    MyxRenderer(int width, int height);
    ~MyxRenderer();

    bool valid() const { return primary_ != nullptr; }

    /* Install a rendering device. The old device remains active if creation
     * of the new one fails. The descriptor and its user object must outlive
     * the installed device. */
    bool set_backend(const MyxRendererBackend &backend);
    bool set_software_backend();
    const char *backend_name() const;
    bool is_gpu() const;

    void set_scene(m3_scene *scene);
    void set_camera(m3_camera *camera) { camera_ = camera; }
    void set_lighting(const m3_lighting *lighting) { lighting_ = lighting; }
    void set_skybox(const m3_skybox *skybox) { skybox_ = skybox; }

    /* Drop cached geometry/texture handles before their Mini3 owners are
     * destroyed. Shaders and the device itself remain alive. */
    void invalidate_resources();
    void texture_replaced(const m3_texture *texture);

    /* Render the current scene. The software device returns the number of
     * non-clear pixels drawn, or -1 on failure. A GPU device returns 0 when
     * that count is unavailable without a readback; use read_pixels for
     * pixel-exact diagnostics. */
    int render();
    void set_overlay(myx_overlay_fn draw, void *user) {
        overlay_ = draw;
        overlay_user_ = user;
    }

    /* Read the current framebuffer as RGBA8 (top-left origin). Caller frees
     * with free() (allocator is malloc). Returns false if unavailable. */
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
    struct BackendState;

    BackendState *create_state(const MyxRendererBackend &description);
    void destroy_state(BackendState *state);
    void *geometry_for(BackendState *state, const m3_mesh *mesh);
    void *texture_for(BackendState *state, const m3_texture *texture);
    int render_state(BackendState *state, const m3_frame *frame);
    bool read_state_pixels(const BackendState *state, uint8_t *out_rgba) const;
    bool present_composite(BackendState *state);

    void release_resources();

    myx_overlay_fn overlay_ = nullptr;
    void *overlay_user_ = nullptr;
    myx_2d *canvas_ = nullptr;
    uint8_t *composite_ = nullptr;
    bool composed_ = false, drawing_overlay_ = false;

    int width_, height_;
    m3_scene *scene_ = nullptr;
    m3_camera *camera_ = nullptr;
    const m3_lighting *lighting_ = nullptr;
    const m3_skybox *skybox_ = nullptr;

    /* primary_ is the selected device. fallback_ is a software device kept
     * for optional platform features and recovery when the GPU cannot render. */
    BackendState *primary_ = nullptr;
    BackendState *fallback_ = nullptr;
    BackendState *active_ = nullptr;
};

#endif /* __cplusplus */
#endif /* MYX_RENDERER_H */
