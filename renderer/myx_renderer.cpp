/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_renderer.h"
#ifdef __ANDROID__
#include "myx_renderer_gles.h"
#endif

/* mini3 public API (plain C headers; keep extern "C" so the C++ compiler
   does not mangle the symbols). */
#ifdef __cplusplus
extern "C" {
#endif
#include "mini3/m3_renderer.h"
#include "mini3/m3_scene.h"
#include "mini3/m3_camera.h"
#include "mini3/m3_light.h"
#include "mini3/m3_frame.h"
#include "mini3/m3_material.h"
#include "mini3/m3_geometry.h"
#ifdef __cplusplus
}
#endif

/* software backend (CPU reference rasterizer; in-memory framebuffer) */
#ifdef __cplusplus
extern "C" {
#endif
#include "backends/software/m3_software.h"
#ifdef __cplusplus
}
#endif

/* PNG export (vendored stb, single-header, self-contained). */
#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <cstdlib>
#include <cstring>

MyxRenderer::MyxRenderer(int width, int height)
    : width_(width), height_(height) {
    const m3_renderer_interface *ri = m3_software_renderer_get_interface();
    if (!ri) return;
    ri_ = ri;
    void *be = ri->create(nullptr, nullptr);
    if (!be) return;
    be_ = be;
    ri->set_viewport(be, 0, 0, width, height);
    shader_flat_ = ri->create_shader(be, M3_SHADING_FLAT);
    shader_gouraud_ = ri->create_shader(be, M3_SHADING_GOURAUD);
    backend_ = be; /* same pointer, typed for read_pixels */
}

bool MyxRenderer::resize(int width, int height) {
    if (width <= 0 || height <= 0 || !be_ || (width == width_ && height == height_)) return false;
    const auto *ri = static_cast<const m3_renderer_interface *>(ri_);
    if (!ri || !ri->set_viewport(be_, 0, 0, width, height)) return false;
    width_ = width;
    height_ = height;
    free(composite_);
    composite_ = nullptr;
    composed_ = false;
    myx_2d_get_api()->destroy(canvas_);
    canvas_ = nullptr;
    if (camera_) m3_camera_set_aspect(camera_, static_cast<float>(width) / static_cast<float>(height));
    return true;
}

MyxRenderer::~MyxRenderer() {
    myx_2d_get_api()->destroy(canvas_);
    free(composite_);
    release_resources();
}

bool MyxRenderer::set_native_surface(void *native_window) {
#ifdef __ANDROID__
    release_resources();
    hardware_active_ = false;
    const m3_renderer_interface *selected = native_window ? myx_gles_renderer_interface() : m3_software_renderer_get_interface();
    if (!selected) selected = m3_software_renderer_get_interface();
    ri_ = selected;
    be_ = selected->create(native_window, nullptr);
    if (!be_ && native_window) {
        selected = m3_software_renderer_get_interface();
        ri_ = selected;
        be_ = selected->create(nullptr, nullptr);
    }
    if (!be_) return false;
    const auto *r = static_cast<const m3_renderer_interface *>(ri_);
    if (!r->set_viewport(be_, 0, 0, width_, height_)) {
        r->destroy(be_); be_ = nullptr; ri_ = nullptr; return false;
    }
    shader_flat_ = r->create_shader(be_, M3_SHADING_FLAT);
    shader_gouraud_ = r->create_shader(be_, M3_SHADING_GOURAUD);
    if (!shader_flat_ || !shader_gouraud_) { release_resources(); return false; }
    hardware_active_ = native_window && ri_ == myx_gles_renderer_interface();
    backend_ = be_;
    return true;
#else
    (void)native_window;
    return false;
#endif
}

void MyxRenderer::release_resources() {
    const m3_renderer_interface *ri = (const m3_renderer_interface *)ri_;
    if (ri && be_) {
        for (int i = 0; i < cache_count_; i++)
            ri->destroy_geometry(be_, cache_[i].geometry);
        if (shader_flat_) ri->destroy_shader(be_, shader_flat_);
        if (shader_gouraud_) ri->destroy_shader(be_, shader_gouraud_);
        ri->destroy(be_);
    }
    free(cache_);
    cache_ = nullptr; cache_count_ = cache_cap_ = 0;
    be_ = nullptr; backend_ = nullptr; ri_ = nullptr;
}

void *MyxRenderer::geometry_for(m3_mesh *mesh) {
    for (int i = 0; i < cache_count_; i++)
        if (cache_[i].mesh == mesh) return cache_[i].geometry;
    void *g = ((const m3_renderer_interface *)ri_)->create_geometry(be_, mesh);
    if (!g) return nullptr;
    if (cache_count_ == cache_cap_) {
        int nc = cache_cap_ ? cache_cap_ * 2 : 8;
        CacheEntry *ne = (CacheEntry *)realloc(cache_, nc * sizeof(CacheEntry));
        if (!ne) return g;
        cache_ = ne; cache_cap_ = nc;
    }
    cache_[cache_count_].mesh = mesh;
    cache_[cache_count_].geometry = g;
    cache_count_++;
    return g;
}

int MyxRenderer::render() {
    if (drawing_overlay_ || !be_ || !scene_ || !camera_) return -1;
    const m3_renderer_interface *ri = (const m3_renderer_interface *)ri_;
    m3_frame frame;
    if (m3_frame_build(&frame, scene_, camera_, lighting_) != 1) return -1;
    ri->begin_frame(be_, &frame);
    int submitted = 0;
    for (size_t i = 0; i < frame.draw_count; i++) {
        m3_draw_item *d = &frame.draws[i];
        if (!d->mesh || !d->material) continue;
        void *geom = geometry_for((m3_mesh *)d->mesh);
        if (!geom) continue;
        m3_shading_mode mode = m3_material_shading(d->material);
        void *shader = (mode == M3_SHADING_GOURAUD) ? shader_gouraud_ : shader_flat_;
        if (!shader) shader = shader_flat_;
        ri->submit(be_, &frame, d, geom, shader);
        submitted++;
    }
    ri->end_frame(be_, &frame);
    int vis = hardware_active_ ? submitted :
        (int)m3_software_nontrivial_pixel_count((m3_software *)backend_);
    m3_frame_free(&frame);
    // Mini3 exposes RGB floats, not a writable RGBA surface. Convert once
    // per present with an overlay, keeping repeated/paused readbacks pure.
    composed_ = false;
    if (overlay_) {
        const auto *api = myx_2d_get_api();
        if (!canvas_) canvas_ = api->create();
        if (!composite_) composite_ = (uint8_t *)malloc(size_t(width_) * height_ * 4);
        if (!canvas_ || !composite_) return -1;
        if (hardware_active_) memset(composite_, 0, size_t(width_) * height_ * 4);
        else if (!read_pixels_into(composite_, width_, height_)) return -1;
        if (api->begin(canvas_, composite_, width_, height_, size_t(width_) * 4)) return -1;
        struct OverlayGuard {
            bool &drawing;
            explicit OverlayGuard(bool &flag) : drawing(flag) { drawing = true; }
            ~OverlayGuard() { drawing = false; }
        } guard(drawing_overlay_);
        try {
            overlay_(overlay_user_, api, canvas_, width_, height_);
        } catch (...) {
            // Close the borrowed frame without publishing its scratch pixels.
            // Keep the canvas and its texture handles valid for the next present.
            api->end(canvas_);
            return -1;
        }
        if (api->end(canvas_)) return -1;
        composed_ = true;
#ifdef __ANDROID__
        if (hardware_active_ && !myx_gles_draw_rgba_overlay(be_, composite_, width_, height_)) {
            set_native_surface(nullptr);
            return -1;
        }
#endif
    }
#ifdef __ANDROID__
    if (hardware_active_ && !myx_gles_present(be_)) {
        set_native_surface(nullptr);
        return -1;
    }
#endif
    return submitted > 0 ? vis : 0;
}

bool MyxRenderer::read_pixels_into(uint8_t *out_rgba, int buf_w, int buf_h) const {
    if (!backend_ || !out_rgba) return false;
#ifdef __ANDROID__
    if (hardware_active_) return myx_gles_read_rgba(be_, out_rgba, buf_w, buf_h);
#endif
    int w = 0, h = 0;
    m3_software_viewport_size((const m3_software *)backend_, &w, &h);
    if (w <= 0 || h <= 0) return false;
    if (w != buf_w || h != buf_h) return false;
    if (composed_) {
        memcpy(out_rgba, composite_, size_t(w) * h * 4);
        return true;
    }
    const float *rgb = m3_software_pixels((const m3_software *)backend_);
    if (!rgb) return false;
    const size_t pixels = (size_t)w * (size_t)h;
    for (size_t i = 0; i < pixels; ++i) {
        uint8_t *px = out_rgba + i * 4;
        px[0] = (uint8_t)(rgb[i * 3] * 255.0f);
        px[1] = (uint8_t)(rgb[i * 3 + 1] * 255.0f);
        px[2] = (uint8_t)(rgb[i * 3 + 2] * 255.0f);
        px[3] = 255;
    }
    return true;
}

bool MyxRenderer::read_pixels(uint8_t **out_rgba, int *out_w, int *out_h) {
    if (!backend_) return false;
#ifdef __ANDROID__
    if (hardware_active_) {
        size_t n = (size_t)width_ * (size_t)height_ * 4;
        uint8_t *buf = (uint8_t *)malloc(n);
        if (!buf || !read_pixels_into(buf, width_, height_)) { free(buf); return false; }
        *out_rgba = buf; *out_w = width_; *out_h = height_; return true;
    }
#endif
    int w = 0, h = 0;
    m3_software_viewport_size((const m3_software *)backend_, &w, &h);
    if (w <= 0 || h <= 0) return false;
    size_t n = (size_t)w * h * 4;
    uint8_t *buf = (uint8_t *)malloc(n);
    if (!buf) return false;
    if (!read_pixels_into(buf, w, h)) {
        free(buf);
        return false;
    }
    *out_rgba = buf;
    *out_w = w; *out_h = h;
    return true;
}

bool MyxRenderer::write_png(const char *path) {
    uint8_t *pix = nullptr; int w = 0, h = 0;
    if (!read_pixels(&pix, &w, &h)) return false;
    int ok = stbi_write_png(path, w, h, 4, pix, w * 4);
    free(pix);
    return ok != 0;
}
