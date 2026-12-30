/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_particles.h"

#include "myx_physics_scene.h"

#include <algorithm>
#include <cmath>
#include <new>

namespace myx {
namespace {

constexpr uint32_t kMaxCapacity = 1u << 20;

bool finite_vec3(m3_vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool finite_color(const ParticleColor& c) {
    return std::isfinite(c.r) && std::isfinite(c.g) && std::isfinite(c.b) && std::isfinite(c.a);
}
float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

/* splitmix64: tiny, fast, seedable; identical on every platform. */
struct Rng {
    uint64_t state;
    uint64_t next_u64() {
        uint64_t z = (state += 0x9e3779b97f4a7c15ull);
        z = (z ^ (z >> 30)) * 0xbf58476d1ce4e5b9ull;
        z = (z ^ (z >> 27)) * 0x94d049bb133111ebull;
        return z ^ (z >> 31);
    }
    float next_float() { /* [0,1) with 24-bit precision */
        return (float)(next_u64() >> 40) * (1.0f / 16777216.0f);
    }
    float range(float a, float b) { return a + (b - a) * next_float(); }
};

bool desc_valid(const ParticleEmitterDesc& d) {
    if (!finite_vec3(d.position) || !finite_vec3(d.velocity) ||
        !finite_vec3(d.velocity_spread) || !finite_vec3(d.position_spread) ||
        !finite_vec3(d.acceleration))
        return false;
    if (!std::isfinite(d.rotation.x) || !std::isfinite(d.rotation.y) ||
        !std::isfinite(d.rotation.z) || !std::isfinite(d.rotation.w))
        return false;
    if (!(d.lifetime_min > 0.0f) || !(d.lifetime_max >= d.lifetime_min) ||
        !std::isfinite(d.lifetime_max))
        return false;
    if (!std::isfinite(d.emission_rate) || d.emission_rate < 0.0f) return false;
    if (!std::isfinite(d.gravity_scale) || !std::isfinite(d.damping) || d.damping < 0.0f) return false;
    const float sizes[] = {d.size_begin_min, d.size_begin_max, d.size_end_min, d.size_end_max};
    for (float s : sizes) if (!std::isfinite(s) || s < 0.0f) return false;
    if (d.size_begin_max < d.size_begin_min || d.size_end_max < d.size_end_min) return false;
    if (!finite_color(d.color_begin_min) || !finite_color(d.color_begin_max) ||
        !finite_color(d.color_end_min) || !finite_color(d.color_end_max))
        return false;
    if (!std::isfinite(d.rotation_min) || !std::isfinite(d.rotation_max) ||
        d.rotation_max < d.rotation_min ||
        !std::isfinite(d.angular_velocity_min) || !std::isfinite(d.angular_velocity_max) ||
        d.angular_velocity_max < d.angular_velocity_min)
        return false;
    if (d.space != ParticleSpace::World && d.space != ParticleSpace::Local) return false;
    if (d.simulation != ParticleSimulationMode::Auto &&
        d.simulation != ParticleSimulationMode::Cpu &&
        d.simulation != ParticleSimulationMode::Gpu)
        return false;
    return true;
}

ParticleColor pick_color(Rng& rng, const ParticleColor& lo, const ParticleColor& hi) {
    ParticleColor c;
    c.r = clamp01(rng.range(lo.r, hi.r));
    c.g = clamp01(rng.range(lo.g, hi.g));
    c.b = clamp01(rng.range(lo.b, hi.b));
    c.a = clamp01(rng.range(lo.a, hi.a));
    return c;
}

} /* namespace */

// ---------------------------------------------------------------- emitter

ParticleEmitter::~ParticleEmitter() {
    destroy_mesh();
    if (material_) m3_material_destroy(material_);
}

std::unique_ptr<ParticleEmitter> ParticleEmitter::create(const ParticleEmitterDesc& desc) {
    if (!desc_valid(desc)) return nullptr;
    std::unique_ptr<ParticleEmitter> e(new (std::nothrow) ParticleEmitter());
    if (!e) return nullptr;
    e->desc_ = desc;
    if (e->desc_.capacity == 0) e->desc_.capacity = 1;
    if (e->desc_.capacity > kMaxCapacity) e->desc_.capacity = kMaxCapacity;
    try {
        e->pool_.assign(e->desc_.capacity, Particle{});
        e->free_slots_.reserve(e->desc_.capacity);
        for (uint32_t i = e->desc_.capacity; i-- > 0;) e->free_slots_.push_back(i);
    } catch (...) {
        return nullptr;
    }
    e->rng_state_ = desc.seed ? desc.seed : 1;
    e->material_ = m3_material_create(M3_VEC3(1.0f, 1.0f, 1.0f), M3_SHADING_UNLIT);
    if (!e->material_) return nullptr;
    m3_material_set_blend_mode(e->material_, M3_BLEND_ALPHA);
    if (desc.texture) m3_material_set_texture(e->material_, desc.texture);
    return e;
}

m3_mat4 ParticleEmitter::pose() const {
    if (desc_.anchor_node) {
        m3_vec3 p;
        m3_quat q;
        node_world_pose(desc_.anchor_node, &p, &q);
        return m3_mat4_compose(p, q, M3_VEC3(1.0f, 1.0f, 1.0f));
    }
    return m3_mat4_compose(desc_.position, desc_.rotation, M3_VEC3(1.0f, 1.0f, 1.0f));
}

bool ParticleEmitter::spawn_one(m3_mat4 pose) {
    if (free_slots_.empty()) {
        ++dropped_count_;
        return false;
    }
    Rng rng{rng_state_};
    const uint32_t slot = free_slots_.back();
    free_slots_.pop_back();
    Particle& p = pool_[slot];
    m3_vec3 local_pos = M3_VEC3(rng.range(-desc_.position_spread.x, desc_.position_spread.x),
                                rng.range(-desc_.position_spread.y, desc_.position_spread.y),
                                rng.range(-desc_.position_spread.z, desc_.position_spread.z));
    m3_vec3 local_vel = m3_vec3_add(desc_.velocity,
        M3_VEC3(rng.range(-desc_.velocity_spread.x, desc_.velocity_spread.x),
                rng.range(-desc_.velocity_spread.y, desc_.velocity_spread.y),
                rng.range(-desc_.velocity_spread.z, desc_.velocity_spread.z)));
    p.alive = true;
    p.age = 0.0f;
    p.lifetime = rng.range(desc_.lifetime_min, desc_.lifetime_max);
    if (desc_.space == ParticleSpace::World) {
        p.position = m3_mat4_transform_point(pose, local_pos);
        p.velocity = m3_mat4_transform_direction(pose, local_vel);
    } else {
        p.position = local_pos;
        p.velocity = local_vel;
    }
    p.size_begin = rng.range(desc_.size_begin_min, desc_.size_begin_max);
    p.size_end = rng.range(desc_.size_end_min, desc_.size_end_max);
    p.color_begin = pick_color(rng, desc_.color_begin_min, desc_.color_begin_max);
    p.color_end = pick_color(rng, desc_.color_end_min, desc_.color_end_max);
    p.rotation = rng.range(desc_.rotation_min, desc_.rotation_max);
    p.angular_velocity = rng.range(desc_.angular_velocity_min, desc_.angular_velocity_max);
    rng_state_ = rng.state;
    ++alive_count_;
    ++total_spawned_;
    dirty_ = true;
    return true;
}

uint32_t ParticleEmitter::burst(uint32_t n) {
    /* Bursts always spawn at the current pose. For GPU-simulated emitters the
     * caller (renderer/Game API) additionally forwards the count to the GPU;
     * the CPU burst here is what the CPU/fallback path will show. */
    const m3_mat4 p = pose();
    uint32_t spawned = 0;
    for (uint32_t i = 0; i < n; ++i)
        if (spawn_one(p)) ++spawned;
    /* Forward only ACCEPTED spawns to the GPU: the shadow pool and the GPU
     * pool must agree on population, so a burst larger than the remaining
     * capacity queues `spawned`, not the requested `n` (previously the
     * excess reappeared on the GPU after the shadow had dropped it). */
    gpu_burst_pending_ += spawned;
    return spawned;
}

void ParticleEmitter::clear() {
    /* Consistent CPU/GPU clear semantics: pending GPU spawns (bursts and
     * shadow spawns not yet forwarded) are discarded so they cannot
     * respawn after the clear, and the renderer is asked to zero the
     * transform-feedback buffers so live GPU particles cannot reappear. */
    gpu_spawn_pending_ = 0;
    gpu_burst_pending_ = 0;
    gpu_clear_requested_ = true;
    for (Particle& p : pool_) p.alive = false;
    free_slots_.clear();
    for (uint32_t i = (uint32_t)pool_.size(); i-- > 0;) free_slots_.push_back(i);
    alive_count_ = 0;
    dirty_ = true;
}

void ParticleEmitter::reset(uint64_t seed) {
    clear();
    rng_state_ = seed ? seed : 1;
    desc_.seed = rng_state_;
    emission_accumulator_ = 0.0f;
    total_spawned_ = 0;
    dropped_count_ = 0;
    gpu_burst_pending_ = 0;
    gpu_spawn_pending_ = 0;
}

void ParticleEmitter::update(float dt, m3_vec3 gravity, m3_mat4 pose) {
    if (!(dt > 0.0f) || !std::isfinite(dt) || paused_) return;
    if (desc_.emitting && desc_.emission_rate > 0.0f) {
        uint64_t want = take_emission_budget(dt);
        uint64_t spawned = 0;
        while (want > 0) {
            if (!spawn_one(pose)) {
                /* Pool full: count the rest as dropped without looping. */
                dropped_count_ += want - 1;
                break;
            }
            ++spawned;
            --want;
        }
        /* While GPU-simulated this CPU step is the shadow simulation: record
         * how many it spawned so the GPU pass can mirror the same spawns
         * instead of consuming the emission budget a second time. */
        if (gpu_simulated_ && spawned > 0)
            gpu_spawn_pending_ += spawned > 0xffffffffull ? 0xffffffffu : (uint32_t)spawned;
    }
    const m3_vec3 accel = m3_vec3_add(desc_.acceleration,
                                      m3_vec3_scale(gravity, desc_.gravity_scale));
    const float damp_factor = desc_.damping > 0.0f ? 1.0f / (1.0f + desc_.damping * dt) : 1.0f;
    for (size_t i = 0; i < pool_.size(); ++i) {
        Particle& p = pool_[i];
        if (!p.alive) continue;
        p.age += dt;
        if (p.age >= p.lifetime) {
            p.alive = false;
            --alive_count_;
            free_slots_.push_back((uint32_t)i);
            dirty_ = true;
            continue;
        }
        p.velocity = m3_vec3_add(p.velocity, m3_vec3_scale(accel, dt));
        p.velocity = m3_vec3_scale(p.velocity, damp_factor);
        p.position = m3_vec3_add(p.position, m3_vec3_scale(p.velocity, dt));
        p.rotation += p.angular_velocity * dt;
        dirty_ = true;
    }
}

uint32_t ParticleEmitter::take_emission_budget(float dt) {
    if (!(dt > 0.0f) || !std::isfinite(dt) || paused_) return 0;
    emission_accumulator_ += desc_.emission_rate * dt;
    const float whole = std::floor(emission_accumulator_);
    emission_accumulator_ -= whole;
    if (!(whole > 0.0f)) return 0;
    return whole > 4.0e9f ? 0xffffffffu : (uint32_t)whole;
}

uint32_t ParticleEmitter::take_gpu_spawn() {
    const uint32_t n = gpu_spawn_pending_;
    gpu_spawn_pending_ = 0;
    return n;
}

bool ParticleEmitter::take_gpu_clear_request() {
    const bool requested = gpu_clear_requested_;
    gpu_clear_requested_ = false;
    return requested;
}

void ParticleEmitter::clear_gpu_pending() {
    gpu_spawn_pending_ = 0;
    gpu_burst_pending_ = 0;
}

uint32_t ParticleEmitter::take_gpu_burst() {
    const uint32_t n = gpu_burst_pending_;
    gpu_burst_pending_ = 0;
    return n;
}

void ParticleEmitter::destroy_mesh() {
    if (mesh_) {
        if (mesh_callback_) mesh_callback_(mesh_);
        m3_mesh_destroy(mesh_);
        mesh_ = nullptr;
    }
}

const m3_mesh* ParticleEmitter::render_mesh(m3_vec3 cam_right, m3_vec3 cam_up) {
    if (!dirty_ && mesh_) return mesh_;
    if (!dirty_ && alive_count_ == 0) return nullptr;
    destroy_mesh();
    dirty_ = false;
    if (alive_count_ == 0) {
        ++mesh_version_;
        return nullptr;
    }
    std::vector<m3_vec3> positions;
    std::vector<m3_vec3> normals;
    std::vector<float> colors;
    std::vector<float> uvs;
    std::vector<float> alphas;
    std::vector<uint32_t> indices;
    try {
        positions.reserve((size_t)alive_count_ * 4);
        normals.reserve((size_t)alive_count_ * 4);
        colors.reserve((size_t)alive_count_ * 12);
        uvs.reserve((size_t)alive_count_ * 8);
        alphas.reserve((size_t)alive_count_ * 4);
        indices.reserve((size_t)alive_count_ * 6);
    } catch (...) {
        return mesh_;
    }
    const m3_mat4 p = pose();
    const float corner_sign[4][2] = {{-1, -1}, {1, -1}, {1, 1}, {-1, 1}};
    const float corner_uv[4][2] = {{0, 0}, {1, 0}, {1, 1}, {0, 1}};
    m3_vec3 view_dir = m3_vec3_cross(cam_right, cam_up); /* toward camera-ish */
    if (!m3_vec3_normalize(view_dir, &view_dir)) view_dir = M3_VEC3(0.0f, 0.0f, 1.0f);
    for (const Particle& particle : pool_) {
        if (!particle.alive) continue;
        const float t = particle.lifetime > 0.0f
                            ? std::min(1.0f, particle.age / particle.lifetime)
                            : 1.0f;
        const float size = particle.size_begin + (particle.size_end - particle.size_begin) * t;
        const float half = size * 0.5f;
        const float cs = std::cos(particle.rotation);
        const float sn = std::sin(particle.rotation);
        m3_vec3 center = particle.position;
        if (desc_.space == ParticleSpace::Local)
            center = m3_mat4_transform_point(p, center);
        const float cr = particle.color_begin.r + (particle.color_end.r - particle.color_begin.r) * t;
        const float cg = particle.color_begin.g + (particle.color_end.g - particle.color_begin.g) * t;
        const float cb = particle.color_begin.b + (particle.color_end.b - particle.color_begin.b) * t;
        const float ca = particle.color_begin.a + (particle.color_end.a - particle.color_begin.a) * t;
        const uint32_t base = (uint32_t)positions.size();
        for (int c = 0; c < 4; ++c) {
            const float ox = corner_sign[c][0] * half;
            const float oy = corner_sign[c][1] * half;
            const float rx = ox * cs - oy * sn;
            const float ry = ox * sn + oy * cs;
            m3_vec3 off = m3_vec3_add(m3_vec3_scale(cam_right, rx), m3_vec3_scale(cam_up, ry));
            positions.push_back(m3_vec3_add(center, off));
            normals.push_back(view_dir);
            colors.push_back(cr); colors.push_back(cg); colors.push_back(cb);
            uvs.push_back(corner_uv[c][0]); uvs.push_back(corner_uv[c][1]);
            alphas.push_back(ca);
        }
        indices.push_back(base + 0); indices.push_back(base + 1); indices.push_back(base + 2);
        indices.push_back(base + 0); indices.push_back(base + 2); indices.push_back(base + 3);
    }
    if (positions.empty()) {
        ++mesh_version_;
        return nullptr;
    }
    m3_mesh_desc md{};
    md.positions = positions.data();
    md.normals = normals.data();
    md.colors = colors.data();
    md.uvs = uvs.data();
    md.alphas = alphas.data();
    md.indices = indices.data();
    md.vertex_count = positions.size();
    md.index_count = indices.size();
    mesh_ = m3_mesh_create_full(&md);
    ++mesh_version_;
    return mesh_;
}

// ---------------------------------------------------------------- system

ParticleSystem::ParticleSystem() = default;

ParticleSystem::~ParticleSystem() { clear_all(); }

ParticleEmitter* ParticleSystem::create_emitter(const ParticleEmitterDesc& desc) {
    std::unique_ptr<ParticleEmitter> e = ParticleEmitter::create(desc);
    if (!e) return nullptr;
    e->set_mesh_callback(mesh_callback_);
    ParticleEmitter* raw = e.release();
    try {
        emitters_.push_back(raw);
    } catch (...) {
        delete raw;
        return nullptr;
    }
    return raw;
}

bool ParticleSystem::destroy_emitter(ParticleEmitter* emitter) {
    auto it = std::find(emitters_.begin(), emitters_.end(), emitter);
    if (it == emitters_.end()) return false;
    emitters_.erase(it);
    delete emitter;
    return true;
}

void ParticleSystem::clear_all() {
    for (ParticleEmitter* e : emitters_) delete e;
    emitters_.clear();
}

void ParticleSystem::update(float dt) {
    if (paused_ || !(dt > 0.0f)) return;
    for (ParticleEmitter* e : emitters_) {
        /* GPU-simulated emitters step their CPU shadow pool too (see
         * ParticleEmitter::gpu_simulated); the renderer forwards the
         * shadow's spawns to the GPU pass. */
        e->update(dt, gravity_, e->pose());
    }
}

} /* namespace myx */
