/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_renderer.h"
#include "myx_particles.h"
#include "myx_decals.h"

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
#include "mini3/m3_viewport.h"
#include "backends/software/m3_software.h"
#ifdef __cplusplus
}
#endif

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <new>
#include <vector>

/* GPU simulation debt handling (fallback resync): accumulated dt is
 * replayed in bounded substeps on resume so no single update is huge;
 * debt beyond the cap is dropped explicitly (documented bound — the CPU
 * shadow always advances in full, so fallback rendering stays correct;
 * only GPU resumption lags after very long fallback periods). */
static constexpr float kGpuDtCapSeconds = 2.0f;
static constexpr float kGpuMaxStepSeconds = 0.05f;

struct MyxRenderer::BackendState {
    MyxRendererBackend description{};
    const m3_renderer_interface *ri = nullptr;
    void *instance = nullptr;
    void *shader_flat = nullptr;
    void *shader_gouraud = nullptr;
    void *shader_unlit = nullptr; /* optional; unlit draws fall back to flat */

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
    /* GPU handles belong to the backend instance: destroy them (and the
     * emitter/decal meshes that reference cached geometry) before the
     * device states are released. */
    teardown_gpu_bindings();
    particles_.reset();
    decals_.reset();
    gpu_bindings_.clear();
    effect_mesh_versions_.clear();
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
    state->shader_unlit = ri->create_shader(state->instance, M3_SHADING_UNLIT);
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
        if (state->shader_unlit) state->ri->destroy_shader(state->instance, state->shader_unlit);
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
    gpu_bindings_.clear();
    effect_mesh_versions_.clear();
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

    /* GPU particle handles are owned by the outgoing device instance and
     * must be destroyed before it (new_primary already exists, but the old
     * primary_ is still the installed one here). */
    teardown_gpu_bindings();
    ++backend_generation_;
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

bool MyxRenderer::resize(int width, int height) {
    if (width <= 0 || height <= 0) return false;
    if (width > M3_MAX_VIEWPORT_DIMENSION || height > M3_MAX_VIEWPORT_DIMENSION) return false;
    if ((uint64_t)width * (uint64_t)height > (uint64_t)M3_MAX_VIEWPORT_PIXELS) return false;
    if ((size_t)width > SIZE_MAX / ((size_t)height * 4)) return false;
    if (width == width_ && height == height_ && width_ > 0 && height_ > 0) return true;

    BackendState *states[2] = { primary_, fallback_ };
    int resized = 0;
    for (int i = 0; i < 2; ++i) {
        BackendState *state = states[i];
        if (!state || !state->ri || !state->instance) continue;
        bool ok = state->ri->set_viewport &&
                  state->ri->set_viewport(state->instance, 0, 0, width, height);
        if (!ok) {
            /* Roll back the states already resized so no backend is left with
             * a viewport that disagrees with width_/height_. */
            for (int j = 0; j < i; ++j) {
                if (states[j] && states[j]->ri && states[j]->instance && states[j]->ri->set_viewport)
                    states[j]->ri->set_viewport(states[j]->instance, 0, 0, width_, height_);
            }
            return false;
        }
        ++resized;
    }
    (void)resized;
    width_ = width;
    height_ = height;
    free(composite_);
    composite_ = nullptr;
    composed_ = false;
    return true;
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


// ---------------------------------------------------------------- effects

myx::ParticleSystem &MyxRenderer::particles() {
    if (!particles_) {
        particles_.reset(new (std::nothrow) myx::ParticleSystem());
        if (particles_)
            particles_->set_mesh_callback(
                [this](const m3_mesh *m) { drop_geometry_cache(m); });
    }
    static myx::ParticleSystem empty_fallback;
    return particles_ ? *particles_ : empty_fallback;
}

myx::DecalSystem &MyxRenderer::decals() {
    if (!decals_) {
        decals_.reset(new (std::nothrow) myx::DecalSystem());
        if (decals_)
            decals_->set_mesh_callback(
                [this](const m3_mesh *m) { drop_geometry_cache(m); });
    }
    static myx::DecalSystem empty_fallback;
    return decals_ ? *decals_ : empty_fallback;
}

void MyxRenderer::drop_geometry_cache(const m3_mesh *mesh) {
    if (!mesh) return;
    for (BackendState *state : {primary_, fallback_}) {
        if (!state || !state->ri || !state->instance) continue;
        auto &entries = state->geometries;
        for (size_t i = 0; i < entries.size();) {
            if (entries[i].mesh == mesh) {
                state->ri->destroy_geometry(state->instance, entries[i].geometry);
                entries.erase(entries.begin() + (std::ptrdiff_t)i);
            } else {
                ++i;
            }
        }
    }
    effect_mesh_versions_.erase(mesh);
}

void MyxRenderer::ensure_effect_geometry_fresh(const m3_mesh *mesh, uint64_t version) {
    if (!mesh) return;
    auto it = effect_mesh_versions_.find(mesh);
    if (it != effect_mesh_versions_.end() && it->second != version)
        drop_geometry_cache(mesh);
    effect_mesh_versions_[mesh] = version;
}

namespace {
void fill_gpu_desc(const myx::ParticleEmitterDesc &d, m3_vec3 gravity,
                   MyxGpuParticleDesc *out) {
    *out = {};
    out->capacity = d.capacity;
    out->lifetime_min = d.lifetime_min;
    out->lifetime_max = d.lifetime_max;
    out->velocity[0] = d.velocity.x; out->velocity[1] = d.velocity.y; out->velocity[2] = d.velocity.z;
    out->velocity_spread[0] = d.velocity_spread.x; out->velocity_spread[1] = d.velocity_spread.y; out->velocity_spread[2] = d.velocity_spread.z;
    out->position_spread[0] = d.position_spread.x; out->position_spread[1] = d.position_spread.y; out->position_spread[2] = d.position_spread.z;
    out->acceleration[0] = d.acceleration.x; out->acceleration[1] = d.acceleration.y; out->acceleration[2] = d.acceleration.z;
    out->gravity[0] = gravity.x; out->gravity[1] = gravity.y; out->gravity[2] = gravity.z;
    out->gravity_scale = d.gravity_scale;
    out->damping = d.damping;
    out->size_begin_min = d.size_begin_min; out->size_begin_max = d.size_begin_max;
    out->size_end_min = d.size_end_min; out->size_end_max = d.size_end_max;
    auto put = [](float dst[4], const myx::ParticleColor &c) {
        dst[0] = c.r; dst[1] = c.g; dst[2] = c.b; dst[3] = c.a;
    };
    put(out->color_begin_min, d.color_begin_min);
    put(out->color_begin_max, d.color_begin_max);
    put(out->color_end_min, d.color_end_min);
    put(out->color_end_max, d.color_end_max);
    out->rotation_min = d.rotation_min; out->rotation_max = d.rotation_max;
    out->angular_velocity_min = d.angular_velocity_min;
    out->angular_velocity_max = d.angular_velocity_max;
    out->seed = (uint32_t)(d.seed ^ (d.seed >> 32));
    out->space = d.space == myx::ParticleSpace::Local ? 1 : 0;
    out->texture = d.texture;
}
} // namespace

void MyxRenderer::teardown_gpu_bindings() {
    if (gpu_bindings_.empty()) return;
    /* Liveness is by pointer identity against the live emitter list; dead
     * emitters' handles are still destroyed (ops use only the handle), but
     * dead objects are never dereferenced. */
    std::vector<myx::ParticleEmitter*> live;
    if (particles_) live = particles_->emitters();
    const MyxRendererParticleOps *ops =
        primary_ ? primary_->description.particle_ops : nullptr;
    for (auto &entry : gpu_bindings_) {
        GpuBinding &b = entry.second;
        const bool alive = std::find(live.begin(), live.end(), entry.first) != live.end();
        if (b.handle && b.ops && primary_ && primary_->instance &&
            b.ops == ops && b.generation == backend_generation_) {
            b.ops->destroy_emitter(primary_->instance, primary_->description.user,
                                   b.handle);
        }
        if (alive) {
            entry.first->set_gpu_simulated(false);
            /* The CPU shadow pool becomes authoritative again as-is (no
             * clear): live particles continue on the CPU path instead of
             * vanishing at a backend switch. Only GPU spawn queues are
             * drained so stale counts cannot double-spawn later. */
            entry.first->clear_gpu_pending();
        }
    }
    gpu_bindings_.clear();
}

bool MyxRenderer::service_gpu_clear_request(myx::ParticleEmitter *emitter) {
    if (!emitter || !primary_) return true;
    auto it = gpu_bindings_.find(emitter);
    if (it == gpu_bindings_.end() || !it->second.handle) return true;
    if (!emitter->take_gpu_clear_request()) return true;
    GpuBinding &binding = it->second;
    if (binding.ops && binding.ops->clear_emitter) {
        if (binding.ops->clear_emitter(primary_->instance,
                                       primary_->description.user,
                                       binding.handle))
            return true;
        /* fall through to recreation on failure */
    }
    /* No in-place clear (or it failed): destroy + recreate the binding so
     * the new TF buffers start empty. Pending GPU spawn queues were
     * already drained by clear() itself. */
    if (binding.ops && binding.ops->destroy_emitter)
        binding.ops->destroy_emitter(primary_->instance,
                                     primary_->description.user, binding.handle);
    gpu_bindings_.erase(it);
    if (!ensure_gpu_binding(emitter)) {
        emitter->set_gpu_simulated(false);
        return false;
    }
    return true;
}

bool MyxRenderer::ensure_gpu_binding(myx::ParticleEmitter *emitter) {
    if (!emitter || !primary_ || !particles_) return false;
    const MyxRendererParticleOps *ops = primary_->description.particle_ops;
    if (!ops || !(primary_->description.flags & MYX_RENDERER_BACKEND_GPU_PARTICLES) ||
        !ops->create_emitter)
        return false;
    auto it = gpu_bindings_.find(emitter);
    if (it != gpu_bindings_.end() && it->second.handle &&
        it->second.ops == ops && it->second.generation == backend_generation_)
        return true;
    if (it != gpu_bindings_.end() && it->second.handle && it->second.ops)
        it->second.ops->destroy_emitter(primary_->instance,
                                        primary_->description.user, it->second.handle);
    MyxGpuParticleDesc gd;
    fill_gpu_desc(emitter->desc(), particles_->gravity(), &gd);
    void *handle = ops->create_emitter(primary_->instance,
                                       primary_->description.user, &gd);
    if (!handle) {
        gpu_bindings_.erase(emitter);
        return false;
    }
    GpuBinding b;
    b.handle = handle;
    b.ops = ops;
    b.generation = backend_generation_;
    const m3_vec3 g = particles_->gravity();
    b.gravity[0] = g.x; b.gravity[1] = g.y; b.gravity[2] = g.z;
    gpu_bindings_[emitter] = b;
    emitter->set_gpu_simulated(true);
    /* The CPU pool is deliberately NOT cleared: it becomes the shadow
     * simulation mirroring GPU spawns (same budget/bursts), so fallback
     * rendering and count estimates stay meaningful. The GPU pool starts
     * empty; mirror spawns flow through take_gpu_spawn()/take_gpu_burst(). */
    return true;
}

bool MyxRenderer::gpu_particles_active() const {
    for (const auto &entry : gpu_bindings_)
        if (entry.second.handle) return true;
    return false;
}

void MyxRenderer::update_effects(float dt) {
    if (!std::isfinite(dt) || dt < 0.0f) return;
    /* Lazily create systems only when a caller actually drives effects, so
     * plain scene rendering pays nothing. */
    if (particles_ || decals_) {
        if (decals_) decals_->update(dt);
    }
    if (!particles_) return;
    /* Prune bindings of destroyed emitters (handles destroyed here while
     * the creating backend instance is still installed). */
    {
        auto &live = particles_->emitters();
        for (auto it = gpu_bindings_.begin(); it != gpu_bindings_.end();) {
            if (std::find(live.begin(), live.end(), it->first) == live.end()) {
                if (it->second.handle && it->second.ops && primary_ &&
                    it->second.ops == primary_->description.particle_ops)
                    it->second.ops->destroy_emitter(primary_->instance,
                                                    primary_->description.user,
                                                    it->second.handle);
                it = gpu_bindings_.erase(it);
            } else {
                ++it;
            }
        }
    }
    for (myx::ParticleEmitter *e : particles_->emitters()) {
        const bool want_gpu = e->desc().simulation != myx::ParticleSimulationMode::Cpu;
        const bool gpu = want_gpu && ensure_gpu_binding(e);
        e->set_gpu_simulated(gpu);
        if (gpu) {
            /* Push runtime gravity changes to already-bound GPU emitters
             * (their desc copied gravity at creation time). */
            auto it = gpu_bindings_.find(e);
            if (it != gpu_bindings_.end() && it->second.handle && it->second.ops &&
                it->second.ops->set_gravity) {
                const m3_vec3 g = particles_->gravity();
                float *sent = it->second.gravity;
                if (sent[0] != g.x || sent[1] != g.y || sent[2] != g.z) {
                    const float gv[3] = {g.x, g.y, g.z};
                    if (it->second.ops->set_gravity(primary_->instance,
                                                     primary_->description.user,
                                                     it->second.handle, gv)) {
                        sent[0] = g.x; sent[1] = g.y; sent[2] = g.z;
                    }
                }
            }
            /* Zero TF buffers after clear()/reset() (also serviced in the
             * GPU pass for render-only callers). */
            if (!service_gpu_clear_request(e))
                e->clear_gpu_pending();
            /* Accrue this emitter's own GPU debt for this tick. Debt is
             * per-binding: it starts at zero when the binding is created
             * (no inheritance from before the emitter existed), is not
             * accrued while the system or the emitter is paused (matching
             * the frozen shadow), and dies with the binding. */
            if (!particles_->paused() && !e->paused()) {
                auto dit = gpu_bindings_.find(e);
                if (dit != gpu_bindings_.end() && dit->second.handle)
                    dit->second.debt =
                        std::min(dit->second.debt + dt, kGpuDtCapSeconds);
            }
        } else {
            e->clear_gpu_pending(); /* CPU/shadow already spawned; drop GPU queues */
        }
    }
    particles_->update(dt); /* CPU pool + GPU shadow pools */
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
        void *shader = mode == M3_SHADING_GOURAUD ? state->shader_gouraud
                     : mode == M3_SHADING_UNLIT ? (state->shader_unlit ? state->shader_unlit : state->shader_flat)
                     : state->shader_flat;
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

    /* GPU particles render inside the backend frame (after opaque and
     * alpha-blended mesh draws). Only on the primary device: a frame that
     * fell back to the software state renders CPU particles instead.
     * Each emitter replays its own accumulated dt debt (including
     * fallback periods) in bounded substeps of at most
     * kGpuMaxStepSeconds, so resumption after fallback neither loses time
     * silently (up to the documented debt cap) nor feeds one huge step to
     * the simulation. Debt is per-binding (see GpuBinding::debt). */
    if (state == primary_ && state->description.particle_ops && particles_ &&
        !gpu_bindings_.empty()) {
        const MyxRendererParticleOps *ops = state->description.particle_ops;
        const m3_mat4 view_proj = m3_mat4_multiply(frame->proj, frame->view);
        /* Service clear()/reset() TF requests first (covers render-only
         * callers that skipped update_effects; already drained otherwise). */
        for (auto &entry : gpu_bindings_) {
            if (!entry.second.handle) continue;
            if (!service_gpu_clear_request(entry.first)) failed = true;
        }
        for (auto &entry : gpu_bindings_) {
            myx::ParticleEmitter *emitter = entry.first;
            GpuBinding &binding = entry.second;
            if (!binding.handle || !emitter->gpu_simulated() || emitter->paused())
                continue;
            if (std::find(particles_->emitters().begin(), particles_->emitters().end(),
                          emitter) == particles_->emitters().end())
                continue;
            const m3_mat4 pose = emitter->pose();
            const m3_mat4 model = emitter->desc().space == myx::ParticleSpace::Local
                                      ? pose
                                      : m3_mat4_identity();
            /* Consume this emitter's debt in bounded substeps. Spawns are
             * forwarded on the first substep only (emission budget was
             * already consumed by the CPU shadow update). */
            float remaining = binding.debt;
            binding.debt = 0.0f;
            bool first_step = true;
            bool updated = false;
            do {
                const float step = remaining > 0.0f
                                       ? std::min(remaining, kGpuMaxStepSeconds)
                                       : 0.0f;
                uint32_t spawn = 0;
                if (first_step) {
                    spawn = emitter->take_gpu_spawn() + emitter->take_gpu_burst();
                    if (spawn > emitter->desc().capacity)
                        spawn = emitter->desc().capacity;
                }
                const uint32_t seed = (uint32_t)(emitter->desc().seed ^
                                                 (gpu_frame_counter_ * 2654435761u));
                ++gpu_frame_counter_;
                float origin[3] = {pose.m[12], pose.m[13], pose.m[14]};
                int ok = 1;
                if (ops->update)
                    ok = ops->update(state->instance, state->description.user,
                                     binding.handle, step, spawn, seed, origin, pose.m);
                if (!ok) failed = true;
                updated = true;
                remaining -= step;
                first_step = false;
            } while (remaining > 0.0f);
            if (updated && ops->render) {
                float right[3] = {cam_right_.x, cam_right_.y, cam_right_.z};
                float up[3] = {cam_up_.x, cam_up_.y, cam_up_.z};
                if (!ops->render(state->instance, state->description.user,
                                 binding.handle, view_proj.m, model.m, right, up))
                    failed = true;
                ++submitted;
            }
        }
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

    /* Camera basis for particle billboards (world space). */
    {
        const m3_quat q = m3_camera_rotation(camera_);
        cam_right_ = m3_quat_rotate_vec3(q, M3_VEC3(1.0f, 0.0f, 0.0f));
        cam_up_ = m3_quat_rotate_vec3(q, M3_VEC3(0.0f, 1.0f, 0.0f));
    }

    /* Decals first (creation order), then CPU particles: transparent draws
     * composite in submission order on both backends. */
    if (decals_) {
        for (myx::Decal *d : decals_->decals()) {
            const m3_mesh *mesh = d->mesh();
            if (!mesh || !d->material()) continue;
            ensure_effect_geometry_fresh(mesh, d->mesh_version());
            (void)m3_frame_append(&frame, mesh, d->material(), m3_mat4_identity());
        }
    }
    /* Decide the rendering state before appending particle draws: when a
     * fallback state will render this frame the GPU pass cannot run, so
     * GPU-simulated emitters fall back to their CPU shadow meshes for this
     * frame instead of silently disappearing. The shadow mirrors spawns
     * (same budget/bursts) but not the GPU pool's exact RNG state, so
     * positions are approximate across a fallback switch. */
    BackendState *state = primary_;
    if ((primary_->description.flags & MYX_RENDERER_BACKEND_GPU) && skybox_ &&
        !(primary_->description.flags & MYX_RENDERER_BACKEND_SKYBOX))
        state = fallback_;

    if (particles_) {
        for (myx::ParticleEmitter *e : particles_->emitters()) {
            if (e->gpu_simulated() && state == primary_) continue; /* GPU pass draws it */
            const m3_mesh *mesh = e->render_mesh(cam_right_, cam_up_);
            if (!mesh || !e->material()) continue;
            ensure_effect_geometry_fresh(mesh, e->mesh_version());
            (void)m3_frame_append(&frame, mesh, e->material(), m3_mat4_identity());
        }
    }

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
