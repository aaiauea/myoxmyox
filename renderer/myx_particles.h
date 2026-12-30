/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_particles.h - backend-independent particle emitters (CPU simulation).
 *
 * A ParticleEmitter owns a fixed-capacity pool of particles. The CPU
 * simulation in this module is the reference path: it runs with the Mini3
 * software renderer and needs no GPU. A GLES3 backend may additionally run
 * the same emitter configuration through transform feedback (see
 * myx_render_backend.h particle ops and docs/particles.md); in that case the
 * renderer reports the *actual* path through ParticleEmitter::gpu_simulated()
 * and falls back to this CPU simulation whenever GPU simulation is
 * unavailable. GPU emitters never silently pretend to be CPU simulated or
 * vice versa.
 *
 * Determinism: all randomness comes from a seeded splitmix64 generator held
 * per emitter. Two emitters created with the same seed and stepped with the
 * same dt sequence produce identical particles. reset(seed) restores that
 * state. Nothing here calls rand(), clocks, or threads.
 *
 * Spaces: particles are integrated in "simulation space". For a world-space
 * emitter that space is the world (spawn poses are baked in, later emitter
 * motion does not move live particles). For a local-space emitter the space
 * is the emitter's local frame (particles follow the emitter pose, which is
 * the anchor node's world pose when anchored, else the emitter rotation and
 * position). Gravity and acceleration act in simulation space.
 *
 * Overflow: the pool is fixed at creation. Dead slots are reused first
 * (free list). When the pool is full, further spawns are dropped and counted
 * in dropped_count(); existing particles are never evicted to make room.
 *
 * Ownership: the emitter owns its pool storage and the m3_mesh/material it
 * builds for CPU rendering. The desc texture is borrowed and must outlive the
 * emitter (call MyxRenderer::texture_replaced before destroying it, as with
 * any material texture). Render meshes are rebuilt only when the emitter is
 * dirty; before a mesh is destroyed the registered mesh callback fires so
 * the renderer can drop stale backend geometry (see ParticleSystem).
 */
#ifndef MYX_PARTICLES_H
#define MYX_PARTICLES_H

#ifdef __cplusplus
extern "C" {
#endif
#include "mini3/m3_geometry.h"
#include "mini3/m3_material.h"
#include "mini3/m3_math.h"
#include "mini3/m3_scene.h"
#ifdef __cplusplus
}
#endif

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

namespace myx {

enum class ParticleSpace { World = 0, Local = 1 };
enum class ParticleSimulationMode { Auto = 0, Cpu = 1, Gpu = 2 };

struct ParticleColor {
    float r = 1.0f, g = 1.0f, b = 1.0f, a = 1.0f;
};

/* Values are validated by ParticleEmitter::create (finite, sane ranges);
 * invalid descriptors yield nullptr instead of a half-working emitter. */
struct ParticleEmitterDesc {
    m3_vec3 position = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_quat rotation = M3_QUAT_IDENTITY;
    /* Borrowed scene node; when set, the emitter pose is the node's world
     * pose and desc position/rotation are ignored. */
    m3_node* anchor_node = nullptr;

    float emission_rate = 0.0f;      /* particles per second; 0 = burst only */
    bool emitting = true;

    float lifetime_min = 1.0f;
    float lifetime_max = 1.0f;

    m3_vec3 velocity = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_vec3 velocity_spread = M3_VEC3(0.0f, 0.0f, 0.0f); /* +/- per axis */
    m3_vec3 position_spread = M3_VEC3(0.0f, 0.0f, 0.0f); /* +/- per axis */

    m3_vec3 acceleration = M3_VEC3(0.0f, 0.0f, 0.0f);
    float gravity_scale = 0.0f;      /* multiplied by the system gravity */
    float damping = 0.0f;            /* 1/s velocity damping coefficient */

    float size_begin_min = 1.0f, size_begin_max = 1.0f;
    float size_end_min = 1.0f, size_end_max = 1.0f;

    ParticleColor color_begin_min = ParticleColor{};
    ParticleColor color_begin_max = ParticleColor{};
    ParticleColor color_end_min = ParticleColor{};
    ParticleColor color_end_max = ParticleColor{};

    float rotation_min = 0.0f, rotation_max = 0.0f;               /* radians */
    float angular_velocity_min = 0.0f, angular_velocity_max = 0.0f; /* rad/s */

    uint32_t capacity = 1024;        /* clamped to [1, 1<<20] */
    uint64_t seed = 1;
    ParticleSpace space = ParticleSpace::World;
    ParticleSimulationMode simulation = ParticleSimulationMode::Auto;
    const m3_texture* texture = nullptr; /* borrowed; NULL = vertex color only */
};

/* One pooled particle (simulation space). Dead particles have alive=false
 * and keep their last state for inspection until the slot is reused. */
struct Particle {
    bool alive = false;
    m3_vec3 position = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_vec3 velocity = M3_VEC3(0.0f, 0.0f, 0.0f);
    float age = 0.0f;
    float lifetime = 1.0f;
    float size_begin = 1.0f, size_end = 1.0f;
    ParticleColor color_begin{}, color_end{};
    float rotation = 0.0f, angular_velocity = 0.0f;
};

class ParticleEmitter {
public:
    ~ParticleEmitter();

    ParticleEmitter(const ParticleEmitter&) = delete;
    ParticleEmitter& operator=(const ParticleEmitter&) = delete;

    /* nullptr on invalid desc or allocation failure. */
    static std::unique_ptr<ParticleEmitter> create(const ParticleEmitterDesc& desc);

    const ParticleEmitterDesc& desc() const { return desc_; }
    /* Move the emitter pose (ignored while an anchor node is set). */
    void set_position(m3_vec3 p) { desc_.position = p; dirty_ = true; }
    void set_rotation(m3_quat q) { desc_.rotation = q; dirty_ = true; }
    uint32_t capacity() const { return (uint32_t)pool_.size(); }
    uint32_t alive_count() const { return alive_count_; }
    uint64_t total_spawned() const { return total_spawned_; }
    uint64_t dropped_count() const { return dropped_count_; }
    bool paused() const { return paused_; }
    bool emitting() const { return desc_.emitting; }

    /* True only while the renderer is actually running this emitter on the
     * GPU (transform feedback). Set by MyxRenderer; false for the CPU path
     * and whenever GPU support is unavailable. While true, update() still
     * steps the CPU pool as a shadow simulation (same emission budget and
     * bursts): the shadow's alive count is an *estimate* of the GPU count
     * (exact GPU counts would need a readback) and lets a fallback backend
     * render live particles instead of dropping them when the GPU pass
     * cannot run. The GPU pass consumes shadow spawns via take_gpu_spawn(). */
    bool gpu_simulated() const { return gpu_simulated_; }
    void set_gpu_simulated(bool on) { gpu_simulated_ = on; }

    /* Fired (with the mesh pointer) just before a render mesh is destroyed
     * or replaced, so backend geometry caches can drop it. */
    using MeshCallback = std::function<void(const m3_mesh*)>;
    void set_mesh_callback(MeshCallback cb) { mesh_callback_ = std::move(cb); }

    /* Spawn up to n particles now (subject to capacity). Returns spawned
     * (accepted) count. Also queues the ACCEPTED count for the GPU path
     * (see take_gpu_burst), so GPU and CPU-shadow populations agree even
     * when the pool is full; when CPU-simulated the queue is drained and
     * discarded by the renderer. */
    uint32_t burst(uint32_t n);
    /* Emission budget for one update interval: advances the accumulator by
     * rate*dt and returns whole particles due. Used by update() and by the
     * renderer's GPU path so both see the same spawn counts. */
    uint32_t take_emission_budget(float dt);
    uint32_t take_gpu_burst(); /* drained burst queue for the GPU path */
    /* Spawns produced by update() while GPU-simulated, awaiting forwarding
     * to the GPU pass. take_gpu_spawn() drains and returns the count. */
    uint32_t take_gpu_spawn();
    /* Drain both GPU spawn queues without spawning (backend teardown or
     * switching an emitter back to CPU-only). The CPU pool is untouched. */
    void clear_gpu_pending();
    /* GPU clear/reset lifecycle: clear() and reset() kill the CPU pool,
     * drain both pending GPU spawn queues immediately, and set a flag the
     * renderer consumes at its next GPU service point (update_effects or
     * the GPU pass) to zero the transform-feedback buffers. Until that
     * point a not-yet-serviced GPU frame could still draw stale particles;
     * spawns issued after clear() queue normally and are unaffected. */
    bool take_gpu_clear_request();
    /* Kill every particle and return all slots to the free list. */
    void clear();
    /* clear() + reseed the generator + zero the emission accumulator, so the
     * emitter replays deterministically from `seed`. */
    void reset(uint64_t seed);
    void pause() { paused_ = true; }
    void resume() { paused_ = false; }
    void set_emitting(bool on) { desc_.emitting = on; }

    /* Advance the CPU simulation by dt seconds (dt <= 0 or non-finite is a
     * no-op; paused emitters do not advance). `gravity` is the system gravity
     * in simulation space. `pose` is the emitter world pose used for spawns
     * (world space) and for local-space transforms. */
    void update(float dt, m3_vec3 gravity, m3_mat4 pose);

    /* Current world pose: anchor node world, else desc position/rotation. */
    m3_mat4 pose() const;

    /* Rebuild the CPU billboard mesh if dirty. Camera basis vectors are
     * world-space right/up unit vectors. Returns the mesh (owned) or nullptr
     * when nothing is alive. The material is unlit alpha-blended. */
    const m3_mesh* render_mesh(m3_vec3 cam_right, m3_vec3 cam_up);
    const m3_material* material() const { return material_; }
    uint64_t mesh_version() const { return mesh_version_; }
    bool dirty() const { return dirty_; }

    const std::vector<Particle>& particles() const { return pool_; }

private:
    ParticleEmitter() = default;
    bool spawn_one(m3_mat4 pose);
    void destroy_mesh();

    ParticleEmitterDesc desc_;
    std::vector<Particle> pool_;
    std::vector<uint32_t> free_slots_;
    float emission_accumulator_ = 0.0f;
    uint64_t rng_state_ = 1;
    uint32_t alive_count_ = 0;
    uint64_t total_spawned_ = 0;
    uint64_t dropped_count_ = 0;
    uint32_t gpu_burst_pending_ = 0;
    uint32_t gpu_spawn_pending_ = 0; /* update()-spawned while GPU-simulated */
    bool gpu_clear_requested_ = false; /* renderer must zero TF buffers */
    bool paused_ = false;
    bool gpu_simulated_ = false;
    bool dirty_ = true;
    uint64_t mesh_version_ = 0;
    m3_mesh* mesh_ = nullptr;
    m3_material* material_ = nullptr;
    MeshCallback mesh_callback_;
};

/* Owns emitters for one scene/renderer. The system gravity and pause state
 * apply to every emitter; per-emitter pause is independent. The mesh
 * callback is forwarded to every emitter (register once). */
class ParticleSystem {
public:
    ParticleSystem();
    ~ParticleSystem();

    ParticleEmitter* create_emitter(const ParticleEmitterDesc& desc);
    bool destroy_emitter(ParticleEmitter* emitter);
    void clear_all();

    std::vector<ParticleEmitter*>& emitters() { return emitters_; }
    const std::vector<ParticleEmitter*>& emitters() const { return emitters_; }

    void set_gravity(m3_vec3 g) { gravity_ = g; }
    m3_vec3 gravity() const { return gravity_; }
    void set_paused(bool p) { paused_ = p; }
    bool paused() const { return paused_; }

    /* Advance every emitter's CPU simulation. GPU-simulated emitters also
     * step their CPU shadow pool (see ParticleEmitter::gpu_simulated) so a
     * fallback backend can render them and spawn counts stay consistent. */
    void update(float dt);

    void set_mesh_callback(ParticleEmitter::MeshCallback cb) {
        mesh_callback_ = std::move(cb);
        for (ParticleEmitter* e : emitters_) e->set_mesh_callback(mesh_callback_);
    }

private:
    std::vector<ParticleEmitter*> emitters_;
    m3_vec3 gravity_ = M3_VEC3(0.0f, -9.81f, 0.0f);
    bool paused_ = false;
    ParticleEmitter::MeshCallback mesh_callback_;
};

} /* namespace myx */

#endif /* MYX_PARTICLES_H */
