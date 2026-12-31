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
#include <memory>
#include <unordered_map>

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
namespace myx {
class ParticleSystem;
class DecalSystem;
class ParticleEmitter;
} /* namespace myx */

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

    /* Resize the render target (physical pixels) at runtime. Every installed
     * backend receives the new viewport; the cached CPU composite buffer is
     * dropped and rebuilt at the new size on the next render. Invalid sizes
     * (zero/negative/absurd, or rejected by a backend) leave the renderer
     * unchanged and return false. Camera aspect ratios are an application
     * policy (see myx_runtime_resize / myx::MyxDisplay). */
    bool resize(int width, int height);

    /* ---- particles & decals (owned by the renderer) ----
     * Systems are created lazily; the renderer drops stale backend geometry
     * automatically via each emitter/decal mesh callback. */
    myx::ParticleSystem &particles();
    myx::DecalSystem &decals();

    /* Advance particle/decal simulation by dt seconds and (re)bind GPU
     * emitters to the active backend. The runtime calls this once per tick;
     * direct MyxRenderer users call it before render(). GPU emitters are
     * updated+rendered inside render(); their spawn budgets accumulate
     * here. Switching backends destroys GPU emitter handles before the old
     * device, and falling back to CPU clears the CPU pool (documented in
     * docs/particles.md). */
    void update_effects(float dt);

    /* True when at least one emitter is currently GPU-simulated. */
    bool gpu_particles_active() const;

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

    /* GPU particle binding bookkeeping (handles owned by the backend). */
    struct GpuBinding {
        void *handle = nullptr;
        const MyxRendererParticleOps *ops = nullptr;
        uint32_t generation = 0;
        float gravity[3] = {0.0f, 0.0f, 0.0f}; /* last gravity sent to the backend */
        /* Per-emitter simulation debt (seconds owed to the GPU pass).
         * Accrues only while this binding exists and the emitter/system
         * are unpaused, so a newly created emitter never inherits time
         * from before its creation and destroying the last GPU emitter
         * leaves no stale debt behind. */
        float debt = 0.0f;
    };
    void teardown_gpu_bindings();
    bool ensure_gpu_binding(myx::ParticleEmitter *emitter);
    /* Consume a pending clear()/reset() TF-buffer request for a bound
     * emitter (zero buffers in place when the backend supports it, else
     * recreate the binding). Returns false if recreation failed. */
    bool service_gpu_clear_request(myx::ParticleEmitter *emitter);
    void drop_geometry_cache(const m3_mesh *mesh);
    void ensure_effect_geometry_fresh(const m3_mesh *mesh, uint64_t version);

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

    std::unique_ptr<myx::ParticleSystem> particles_;
    std::unique_ptr<myx::DecalSystem> decals_;
    std::unordered_map<myx::ParticleEmitter *, GpuBinding> gpu_bindings_;
    std::unordered_map<const m3_mesh *, uint64_t> effect_mesh_versions_;
    uint32_t backend_generation_ = 0;
    /* (GPU dt debt is per-binding; see GpuBinding::debt.) */
    m3_vec3 cam_right_ = {1.0f, 0.0f, 0.0f}, cam_up_ = {0.0f, 1.0f, 0.0f};
    uint32_t gpu_frame_counter_ = 1;
};

#endif /* __cplusplus */
#endif /* MYX_RENDERER_H */
