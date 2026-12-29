/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_renderer.h"

/* Mini3's public headers are plain C. */
#ifdef __cplusplus
extern "C" {
#endif
#include "mini3/m3_renderer.h"
#include "mini3/m3_scene.h"
#include "mini3/m3_camera.h"
#include "mini3/m3_light.h"
#include "mini3/m3_frame.h"
#include "mini3/m3_skybox.h"
#include "mini3/m3_material.h"
#include "mini3/m3_geometry.h"
#include "mini3/m3_texture.h"
#include "backends/software/m3_software.h"
#ifdef __cplusplus
}
#endif

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>

struct MyxRenderer::BackendState {
    MyxRendererBackend description{};
    const m3_renderer_interface *ri = nullptr;
    void *instance = nullptr;
    void *shader_flat = nullptr;
    void *shader_gouraud = nullptr;

    struct GeometryEntry {
        const m3_mesh *mesh;
        void *geometry;
    };
    struct TextureEntry {
        const m3_texture *texture;
        void *handle;
    };
    std::vector<GeometryEntry> geometries;
    std::vector<TextureEntry> textures;
};

namespace {

int software_read_pixels(void *backend, void *, uint8_t *out_rgba, int width, int height) {
    if (!backend || !out_rgba || width <= 0 || height <= 0) return 0;
    auto *software = (m3_software *)backend;
    int actual_w = 0, actual_h = 0;
    m3_software_viewport_size(software, &actual_w, &actual_h);
    if (actual_w != width || actual_h != height) return 0;
    return m3_software_read_rgba(software, out_rgba, width, height);
}

int software_visible_pixels(void *backend, void *) {
    if (!backend) return -1;
    return (int)m3_software_nontrivial_pixel_count((const m3_software *)backend);
}

MyxRendererBackend software_description() {
    MyxRendererBackend description{};
    description.renderer = m3_software_renderer_get_interface();
    description.user = nullptr;
    description.read_pixels = software_read_pixels;
    description.visible_pixels = software_visible_pixels;
    description.name = "mini3-software";
    description.flags = MYX_RENDERER_BACKEND_INDEXED_GEOMETRY |
                        MYX_RENDERER_BACKEND_READBACK |
                        MYX_RENDERER_BACKEND_VISIBLE_PIXELS |
                        MYX_RENDERER_BACKEND_SKYBOX;
    return description;
}

} // namespace

MyxRenderer::MyxRenderer(int width, int height)
    : width_(width), height_(height) {
    if (width_ <= 0 || height_ <= 0 ||
        (size_t)width_ > SIZE_MAX / ((size_t)height_ * 4)) return;
    set_backend(software_description());
}

MyxRenderer::~MyxRenderer() {
    myx_2d_get_api()->destroy(canvas_);
    free(composite_);
    release_resources();
}

MyxRenderer::BackendState *MyxRenderer::create_state(const MyxRendererBackend &description) {
    const m3_renderer_interface *ri = (const m3_renderer_interface *)description.renderer;
    if (!ri || !ri->create || !ri->destroy || !ri->set_viewport ||
        !ri->create_geometry || !ri->destroy_geometry || !ri->create_shader ||
        !ri->destroy_shader || !ri->begin_frame || !ri->submit || !ri->end_frame)
        return nullptr;

    BackendState *state = new (std::nothrow) BackendState();
    if (!state) return nullptr;
    state->description = description;
    state->ri = ri;

    m3_renderer_caps caps{};
    caps.flags = 0;
    caps.max_lights = M3_MAX_DIRECTIONAL_LIGHTS;
    state->instance = ri->create(description.user, &caps);
    if (!state->instance ||
        !ri->set_viewport(state->instance, 0, 0, width_, height_)) {
        destroy_state(state);
        return nullptr;
    }

    state->shader_flat = ri->create_shader(state->instance, M3_SHADING_FLAT);
    state->shader_gouraud = ri->create_shader(state->instance, M3_SHADING_GOURAUD);
    if (!state->shader_flat && !state->shader_gouraud) {
        destroy_state(state);
        return nullptr;
    }
    return state;
}

void MyxRenderer::destroy_state(BackendState *state) {
    if (!state) return;
    if (state->ri && state->instance) {
        for (const auto &entry : state->geometries)
            state->ri->destroy_geometry(state->instance, entry.geometry);
        if (state->description.texture_ops && state->description.texture_ops->destroy) {
            for (const auto &entry : state->textures)
                state->description.texture_ops->destroy(state->instance, entry.texture,
                                                        entry.handle);
        }
        if (state->shader_flat) state->ri->destroy_shader(state->instance, state->shader_flat);
        if (state->shader_gouraud)
            state->ri->destroy_shader(state->instance, state->shader_gouraud);
        state->ri->destroy(state->instance);
    }
    delete state;
}

void MyxRenderer::release_resources() {
    destroy_state(fallback_);
    destroy_state(primary_);
    fallback_ = nullptr;
    primary_ = nullptr;
    active_ = nullptr;
}

bool MyxRenderer::set_backend(const MyxRendererBackend &description) {
    if (!description.renderer) return false;
    if (primary_ && primary_->ri == (const m3_renderer_interface *)description.renderer &&
        primary_->description.user == description.user)
        return true;

    BackendState *new_primary = create_state(description);
    if (!new_primary) return false;

    BackendState *new_fallback = nullptr;
    if (description.flags & MYX_RENDERER_BACKEND_GPU) {
        /* Keep feature-complete fallback available for skyboxes and for a
         * device which cannot present a CPU composite. */
        if (!description.present_rgba) {
            destroy_state(new_primary);
            return false;
        }
        new_fallback = create_state(software_description());
        if (!new_fallback) {
            destroy_state(new_primary);
            return false;
        }
    }

    release_resources();
    primary_ = new_primary;
    fallback_ = new_fallback;
    active_ = primary_;
    composed_ = false;
    return true;
}

bool MyxRenderer::set_software_backend() {
    return set_backend(software_description());
}

const char *MyxRenderer::backend_name() const {
    return primary_ && primary_->description.name ? primary_->description.name : "unavailable";
}

bool MyxRenderer::is_gpu() const {
    return primary_ && (primary_->description.flags & MYX_RENDERER_BACKEND_GPU);
}

void MyxRenderer::set_scene(m3_scene *scene) {
    if (scene_ != scene) invalidate_resources();
    scene_ = scene;
}

void MyxRenderer::invalidate_resources() {
    for (BackendState *state : {primary_, fallback_}) {
        if (!state || !state->ri || !state->instance) continue;
        for (const auto &entry : state->geometries)
            state->ri->destroy_geometry(state->instance, entry.geometry);
        state->geometries.clear();
        if (state->description.texture_ops && state->description.texture_ops->destroy) {
            for (const auto &entry : state->textures)
                state->description.texture_ops->destroy(state->instance, entry.texture,
                                                        entry.handle);
        }
        state->textures.clear();
    }
}

void MyxRenderer::texture_replaced(const m3_texture *texture) {
    if (!texture) return;
    for (BackendState *state : {primary_, fallback_}) {
        if (!state || !state->description.texture_ops ||
            !state->description.texture_ops->destroy)
            continue;
        auto &entries = state->textures;
        for (size_t i = 0; i < entries.size();) {
            if (entries[i].texture == texture) {
                state->description.texture_ops->destroy(state->instance, texture,
                                                        entries[i].handle);
                entries.erase(entries.begin() + (std::ptrdiff_t)i);
            } else {
                ++i;
            }
        }
    }
}

void *MyxRenderer::geometry_for(BackendState *state, const m3_mesh *mesh) {
    if (!state || !state->ri || !state->instance || !mesh) return nullptr;
    for (const auto &entry : state->geometries)
        if (entry.mesh == mesh) return entry.geometry;

    void *geometry = state->ri->create_geometry(state->instance, mesh);
    if (!geometry) return nullptr;
    try {
        state->geometries.push_back({mesh, geometry});
    } catch (...) {
        state->ri->destroy_geometry(state->instance, geometry);
        return nullptr;
    }
    return geometry;
}

void *MyxRenderer::texture_for(BackendState *state, const m3_texture *texture) {
    if (!state || !state->instance || !texture ||
        !state->description.texture_ops || !state->description.texture_ops->create)
        return nullptr;
    for (const auto &entry : state->textures)
        if (entry.texture == texture) return entry.handle;

    void *handle = state->description.texture_ops->create(state->instance, texture);
    if (!handle) return nullptr;
    try {
        state->textures.push_back({texture, handle});
    } catch (...) {
        if (state->description.texture_ops->destroy)
            state->description.texture_ops->destroy(state->instance, texture, handle);
        return nullptr;
    }
    return handle;
}

int MyxRenderer::render_state(BackendState *state, const m3_frame *frame) {
    if (!state || !state->ri || !state->instance || !frame) return -1;
    const m3_renderer_interface *ri = state->ri;
    ri->begin_frame(state->instance, frame);

    int submitted = 0;
    bool failed = false;
    for (size_t i = 0; i < frame->draw_count; ++i) {
        const m3_draw_item *draw = &frame->draws[i];
        if (!draw->mesh || !draw->material) continue;
        void *geometry = geometry_for(state, draw->mesh);
        if (!geometry) {
            failed = true;
            continue;
        }

        m3_shading_mode mode = m3_material_shading(draw->material);
        void *shader = mode == M3_SHADING_GOURAUD ? state->shader_gouraud : state->shader_flat;
        if (!shader) shader = state->shader_flat ? state->shader_flat : state->shader_gouraud;
        if (!shader) {
            failed = true;
            continue;
        }

        const m3_texture *texture = m3_material_texture(draw->material);
        if (state->description.texture_ops && texture && m3_mesh_uvs(draw->mesh)) {
            void *handle = texture_for(state, texture);
            if (!handle || (state->description.texture_ops->sync &&
                            !state->description.texture_ops->sync(state->instance, texture,
                                                                  handle))) {
                failed = true;
                continue;
            }
        }
        ri->submit(state->instance, frame, draw, geometry, shader);
        ++submitted;
    }
    ri->end_frame(state->instance, frame);

    if (state->description.frame_status &&
        !state->description.frame_status(state->instance, state->description.user))
        failed = true;
    if (failed) return -1;
    if (submitted == 0) return 0;
    if (state->description.visible_pixels) {
        int visible = state->description.visible_pixels(state->instance,
                                                        state->description.user);
        if (visible >= 0) return visible;
    }
    /* Counting non-clear GPU pixels would force a full framebuffer readback
     * on every game tick. The C API retains its software meaning; GPU users
     * can request exact pixels explicitly through read_pixels. */
    return 0;
}

bool MyxRenderer::read_state_pixels(const BackendState *state, uint8_t *out_rgba) const {
    if (!state || !state->instance || !out_rgba || !state->description.read_pixels)
        return false;
    return state->description.read_pixels(state->instance, state->description.user,
                                          out_rgba, width_, height_) != 0;
}

bool MyxRenderer::present_composite(BackendState *state) {
    if (!state || !state->instance || !composite_ ||
        !(state->description.flags & MYX_RENDERER_BACKEND_PRESENT_RGBA) ||
        !state->description.present_rgba)
        return false;
    return state->description.present_rgba(state->instance, state->description.user,
                                           composite_, width_, height_) != 0;
}

int MyxRenderer::render() {
    if (drawing_overlay_ || !primary_ || !scene_ || !camera_) return -1;

    m3_frame frame;
    if (m3_frame_build(&frame, scene_, camera_, lighting_) != 1) return -1;
    m3_frame_set_skybox(&frame, skybox_);

    BackendState *state = primary_;
    if ((primary_->description.flags & MYX_RENDERER_BACKEND_GPU) && skybox_ &&
        !(primary_->description.flags & MYX_RENDERER_BACKEND_SKYBOX))
        state = fallback_;
    if (!state) {
        m3_frame_free(&frame);
        return -1;
    }
    active_ = state;
    int visible = render_state(state, &frame);
    m3_frame_free(&frame);
    if (visible < 0) return -1;

    const bool gpu_primary = (primary_->description.flags & MYX_RENDERER_BACKEND_GPU) != 0;
    const bool needs_composite = overlay_ || (gpu_primary && state != primary_);
    if (!needs_composite) {
        composed_ = false;
        if (gpu_primary && primary_->description.present_frame &&
            !primary_->description.present_frame(primary_->instance,
                                                  primary_->description.user))
            return -1;
        return visible;
    }

    if ((size_t)width_ > SIZE_MAX / ((size_t)height_ * 4)) return -1;
    if (!composite_) composite_ = (uint8_t *)malloc((size_t)width_ * height_ * 4);
    if (!composite_ || !read_state_pixels(state, composite_)) {
        composed_ = false;
        return -1;
    }

    if (overlay_) {
        const auto *api = myx_2d_get_api();
        if (!canvas_) canvas_ = api->create();
        if (!canvas_ ||
            api->begin(canvas_, composite_, width_, height_, (size_t)width_ * 4)) {
            composed_ = false;
            return -1;
        }
        struct OverlayGuard {
            bool &drawing;
            explicit OverlayGuard(bool &flag) : drawing(flag) { drawing = true; }
            ~OverlayGuard() { drawing = false; }
        } guard(drawing_overlay_);
        try {
            overlay_(overlay_user_, api, canvas_, width_, height_);
        } catch (...) {
            api->end(canvas_);
            /* Do not publish a partially drawn overlay. Restore the underlying
             * 3D pixels, including when a CPU fallback had to be uploaded. */
            composed_ = false;
            if (read_state_pixels(state, composite_)) {
                if (gpu_primary && !present_composite(primary_)) composed_ = false;
                else composed_ = true;
            }
            return -1;
        }
        if (api->end(canvas_)) {
            composed_ = false;
            return -1;
        }
    }

    composed_ = true;
    if (gpu_primary && !present_composite(primary_)) {
        composed_ = false;
        return -1;
    }
    if (gpu_primary && primary_->description.present_frame &&
        !primary_->description.present_frame(primary_->instance,
                                              primary_->description.user)) {
        composed_ = false;
        return -1;
    }
    return visible;
}

bool MyxRenderer::read_pixels_into(uint8_t *out_rgba, int buf_w, int buf_h) const {
    if (!active_ || !out_rgba || buf_w != width_ || buf_h != height_) return false;
    if (composed_) {
        memcpy(out_rgba, composite_, (size_t)width_ * height_ * 4);
        return true;
    }
    return read_state_pixels(active_, out_rgba);
}

bool MyxRenderer::read_pixels(uint8_t **out_rgba, int *out_w, int *out_h) {
    if (!active_ || !out_rgba || !out_w || !out_h) return false;
    size_t bytes = (size_t)width_ * height_ * 4;
    uint8_t *buffer = (uint8_t *)malloc(bytes);
    if (!buffer) return false;
    if (!read_pixels_into(buffer, width_, height_)) {
        free(buffer);
        return false;
    }
    *out_rgba = buffer;
    *out_w = width_;
    *out_h = height_;
    return true;
}

bool MyxRenderer::write_png(const char *path) {
    uint8_t *pixels = nullptr;
    int w = 0, h = 0;
    if (!read_pixels(&pixels, &w, &h)) return false;
    int ok = stbi_write_png(path, w, h, 4, pixels, w * 4);
    free(pixels);
    return ok != 0;
}
