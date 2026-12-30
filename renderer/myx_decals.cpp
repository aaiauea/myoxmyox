/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_decals.h"

#include "myx_raycast.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <new>

namespace myx {
namespace {

bool finite_vec3(m3_vec3 v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

bool desc_valid(const DecalDesc& d) {
    if (!finite_vec3(d.position) || !finite_vec3(d.normal)) return false;
    m3_vec3 n;
    if (!m3_vec3_normalize(d.normal, &n)) return false;
    if (!std::isfinite(d.rotation)) return false;
    if (!(d.width > 0.0f) || !(d.height > 0.0f) ||
        !std::isfinite(d.width) || !std::isfinite(d.height)) return false;
    if (!std::isfinite(d.tint_r) || !std::isfinite(d.tint_g) ||
        !std::isfinite(d.tint_b) || !std::isfinite(d.tint_a) ||
        !std::isfinite(d.opacity) || !std::isfinite(d.lifetime) ||
        !std::isfinite(d.fade_duration) || !std::isfinite(d.depth_bias) ||
        d.depth_bias < 0.0f || d.fade_duration < 0.0f ||
        d.max_angle_degrees < 0.0f || d.max_angle_degrees > 180.0f)
        return false;
    return true;
}

struct ProjectCtx {
    m3_vec3 center;
    m3_vec3 tangent;   /* in-plane X (rotated) */
    m3_vec3 bitangent; /* in-plane Y (rotated) */
    m3_vec3 normal;
    float half_w = 0.0f, half_h = 0.0f;
    float depth_bias = 0.0f;
    float cos_max_angle = -1.0f; /* -1 = accept all */
    float tint[4] = {1, 1, 1, 1};
    std::vector<m3_vec3> positions;
    std::vector<m3_vec3> normals;
    std::vector<float> colors;
    std::vector<float> uvs;
    std::vector<float> alphas;
    std::vector<uint32_t> indices;
    bool failed = false;
};

/* One Sutherland-Hodgman pass against plane coord axis `axis` (0 = x, 1 = y)
 * keeping coord >= bound (keep_above) or coord <= bound. Points carry their
 * 3D position; plane coords are recomputed from the position so clipped
 * points stay exactly on the source triangle. */
void clip_pass(const ProjectCtx& ctx, const std::vector<m3_vec3>& in,
               std::vector<m3_vec3>& out, int axis, float bound, bool keep_above) {
    out.clear();
    if (in.empty()) return;
    auto coord = [&](m3_vec3 p) {
        const m3_vec3 rel = m3_vec3_sub(p, ctx.center);
        return axis == 0 ? m3_vec3_dot(rel, ctx.tangent) : m3_vec3_dot(rel, ctx.bitangent);
    };
    auto inside = [&](float c) { return keep_above ? (c >= bound) : (c <= bound); };
    const size_t n = in.size();
    for (size_t i = 0; i < n; ++i) {
        const m3_vec3 cur = in[i];
        const m3_vec3 prev = in[(i + n - 1) % n];
        const float cc = coord(cur);
        const float pc = coord(prev);
        const bool cur_in = inside(cc);
        const bool prev_in = inside(pc);
        if (cur_in != prev_in) {
            const float denom = cc - pc;
            const float t = denom != 0.0f ? (bound - pc) / denom : 0.0f;
            const float tc = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t);
            out.push_back(m3_vec3_add(prev, m3_vec3_scale(m3_vec3_sub(cur, prev), tc)));
        }
        if (cur_in) out.push_back(cur);
    }
}

void project_triangle(ProjectCtx& ctx, m3_vec3 a, m3_vec3 b, m3_vec3 c) {
    /* Geometric face normal (world). Orient toward the decal normal side so
     * the bias lift moves toward the viewer side of the surface. */
    m3_vec3 fn;
    if (!m3_vec3_normalize(m3_vec3_cross(m3_vec3_sub(b, a), m3_vec3_sub(c, a)), &fn)) return;
    m3_vec3 oriented = fn;
    if (m3_vec3_dot(oriented, ctx.normal) < 0.0f) oriented = m3_vec3_scale(oriented, -1.0f);
    if (ctx.cos_max_angle >= 0.0f && m3_vec3_dot(oriented, ctx.normal) < ctx.cos_max_angle) return;

    std::vector<m3_vec3> poly{a, b, c}, tmp;
    clip_pass(ctx, poly, tmp, 0, -ctx.half_w, true);  poly.swap(tmp);
    clip_pass(ctx, poly, tmp, 0,  ctx.half_w, false); poly.swap(tmp);
    clip_pass(ctx, poly, tmp, 1, -ctx.half_h, true);  poly.swap(tmp);
    clip_pass(ctx, poly, tmp, 1,  ctx.half_h, false); poly.swap(tmp);
    if (poly.size() < 3) return;

    const uint32_t base = (uint32_t)ctx.positions.size();
    for (m3_vec3 p : poly) {
        const m3_vec3 rel = m3_vec3_sub(p, ctx.center);
        const float x = m3_vec3_dot(rel, ctx.tangent);
        const float y = m3_vec3_dot(rel, ctx.bitangent);
        const m3_vec3 lifted = m3_vec3_add(p, m3_vec3_scale(oriented, ctx.depth_bias));
        ctx.positions.push_back(lifted);
        ctx.normals.push_back(oriented);
        ctx.colors.push_back(ctx.tint[0]);
        ctx.colors.push_back(ctx.tint[1]);
        ctx.colors.push_back(ctx.tint[2]);
        ctx.uvs.push_back((x + ctx.half_w) / (2.0f * ctx.half_w));
        ctx.uvs.push_back((y + ctx.half_h) / (2.0f * ctx.half_h));
        ctx.alphas.push_back(ctx.tint[3]);
    }
    for (size_t i = 1; i + 1 < poly.size(); ++i) {
        ctx.indices.push_back(base);
        ctx.indices.push_back(base + (uint32_t)i);
        ctx.indices.push_back(base + (uint32_t)i + 1);
    }
}

void walk_node(m3_node* node, void* user) {
    ProjectCtx& ctx = *static_cast<ProjectCtx*>(user);
    if (ctx.failed) return;
    const m3_mesh* mesh = m3_node_mesh(node);
    if (!mesh) return;
    const m3_vec3* pos = m3_mesh_positions(mesh);
    const uint32_t* idx = m3_mesh_indices(mesh);
    const size_t vc = m3_mesh_vertex_count(mesh);
    const size_t ic = m3_mesh_index_count(mesh);
    if (!pos || !idx || vc == 0) return;
    const m3_mat4 world = m3_node_world(node);
    try {
        for (size_t t = 0; t + 2 < ic; t += 3) {
            const uint32_t ia = idx[t], ib = idx[t + 1], ic2 = idx[t + 2];
            if (ia >= vc || ib >= vc || ic2 >= vc) continue;
            const m3_vec3 a = m3_mat4_transform_point(world, pos[ia]);
            const m3_vec3 b = m3_mat4_transform_point(world, pos[ib]);
            const m3_vec3 c = m3_mat4_transform_point(world, pos[ic2]);
            /* Cheap reject: all three plane coords outside on any axis. */
            auto plane = [&](m3_vec3 p, float& x, float& y) {
                const m3_vec3 rel = m3_vec3_sub(p, ctx.center);
                x = m3_vec3_dot(rel, ctx.tangent);
                y = m3_vec3_dot(rel, ctx.bitangent);
            };
            float ax, ay, bx, by, cx, cy;
            plane(a, ax, ay); plane(b, bx, by); plane(c, cx, cy);
            const float r = ctx.half_w + ctx.half_h;
            if ((ax < -r && bx < -r && cx < -r) || (ax > r && bx > r && cx > r) ||
                (ay < -r && by < -r && cy < -r) || (ay > r && by > r && cy > r))
                continue;
            project_triangle(ctx, a, b, c);
        }
    } catch (...) {
        ctx.failed = true;
    }
}

bool same_mat4(const m3_mat4& a, const m3_mat4& b) {
    for (int i = 0; i < 16; ++i) if (a.m[i] != b.m[i]) return false;
    return true;
}

/* Try to capture a world pose in anchor-local space. Succeeds only when
 * the anchor world matrix is invertible AND the captured values are
 * finite (guards near-singular matrices whose inverse is huge/garbage).
 * On success stores locals via out params; returns false otherwise. */
bool capture_anchor_local(const m3_mat4& world, m3_vec3 world_center,
                          m3_vec3 world_normal, m3_vec3& out_center,
                          m3_vec3& out_normal) {
    m3_mat4 inverse;
    if (!m3_mat4_inverse(world, &inverse)) return false;
    const m3_vec3 center = m3_mat4_transform_point(inverse, world_center);
    if (!std::isfinite(center.x) || !std::isfinite(center.y) ||
        !std::isfinite(center.z))
        return false;
    /* Normal in anchor space: n_local = normalize(N^-1 * n_world) with
     * N = normal_matrix(world), i.e. N^-1 = normal_matrix(inverse). */
    const m3_mat4 to_local = m3_mat4_normal_matrix(inverse);
    m3_vec3 normal;
    if (!m3_vec3_normalize(m3_mat4_transform_direction(to_local, world_normal), &normal))
        return false;
    if (!std::isfinite(normal.x) || !std::isfinite(normal.y) || !std::isfinite(normal.z))
        return false;
    out_center = center;
    out_normal = normal;
    return true;
}

} /* namespace */

// ---------------------------------------------------------------- decal

Decal::~Decal() {
    destroy_mesh();
    if (material_) m3_material_destroy(material_);
}

void Decal::destroy_mesh() {
    if (mesh_) {
        if (mesh_callback_) mesh_callback_(mesh_);
        m3_mesh_destroy(mesh_);
        mesh_ = nullptr;
    }
}

bool Decal::set_opacity(float o) {
    if (!std::isfinite(o)) return false;
    desc_.opacity = o < 0.0f ? 0.0f : (o > 1.0f ? 1.0f : o);
    apply_opacity();
    return true;
}

void Decal::apply_opacity() {
    opacity_ = clamp01(desc_.opacity);
    if (desc_.lifetime > 0.0f) {
        const float remaining = desc_.lifetime - age_;
        if (remaining <= 0.0f) opacity_ = 0.0f;
        else if (desc_.fade_duration > 0.0f)
            opacity_ *= clamp01(remaining / desc_.fade_duration);
    }
    if (material_) m3_material_set_opacity(material_, opacity_);
}

bool Decal::project(m3_scene* scene, m3_vec3 center, m3_vec3 normal) {
    destroy_mesh();
    center_ = center;
    m3_vec3 n;
    if (!m3_vec3_normalize(normal, &n)) return false;
    normal_ = n;

    ProjectCtx ctx;
    ctx.center = center;
    ctx.normal = n;
    ctx.half_w = desc_.width * 0.5f;
    ctx.half_h = desc_.height * 0.5f;
    ctx.depth_bias = desc_.depth_bias;
    ctx.tint[0] = clamp01(desc_.tint_r);
    ctx.tint[1] = clamp01(desc_.tint_g);
    ctx.tint[2] = clamp01(desc_.tint_b);
    ctx.tint[3] = clamp01(desc_.tint_a);
    if (desc_.max_angle_degrees > 0.0f) {
        const float rad = desc_.max_angle_degrees * (3.14159265358979323846f / 180.0f);
        ctx.cos_max_angle = std::cos(rad);
    }
    /* Orthonormal in-plane basis, rotated by desc.rotation around n. */
    const m3_vec3 ref = std::fabs(n.y) < 0.9f ? M3_VEC3(0, 1, 0) : M3_VEC3(1, 0, 0);
    m3_vec3 tangent;
    if (!m3_vec3_normalize(m3_vec3_cross(ref, n), &tangent)) return false;
    m3_vec3 bitangent = m3_vec3_cross(n, tangent);
    if (desc_.rotation != 0.0f) {
        const float cs = std::cos(desc_.rotation), sn = std::sin(desc_.rotation);
        const m3_vec3 t2 = m3_vec3_add(m3_vec3_scale(tangent, cs), m3_vec3_scale(bitangent, sn));
        const m3_vec3 b2 = m3_vec3_add(m3_vec3_scale(tangent, -sn), m3_vec3_scale(bitangent, cs));
        tangent = t2;
        bitangent = b2;
    }
    ctx.tangent = tangent;
    ctx.bitangent = bitangent;

    m3_scene_walk(scene, walk_node, &ctx);
    if (ctx.failed || ctx.positions.empty() || ctx.indices.empty()) return false;

    m3_mesh_desc md{};
    md.positions = ctx.positions.data();
    md.normals = ctx.normals.data();
    md.colors = ctx.colors.data();
    md.uvs = ctx.uvs.data();
    md.alphas = ctx.alphas.data();
    md.indices = ctx.indices.data();
    md.vertex_count = ctx.positions.size();
    md.index_count = ctx.indices.size();
    mesh_ = m3_mesh_create_full(&md);
    if (!mesh_) return false;
    ++mesh_version_;
    return true;
}

// ---------------------------------------------------------------- system

DecalSystem::DecalSystem() = default;
DecalSystem::~DecalSystem() { clear_all(); }

Decal* DecalSystem::create(m3_scene* scene, const DecalDesc& desc) {
    if (!scene || !desc_valid(desc)) return nullptr;
    std::unique_ptr<Decal> d(new (std::nothrow) Decal());
    if (!d) return nullptr;
    d->desc_ = desc;
    d->set_mesh_callback(mesh_callback_);
    /* Tint contract: applied exactly once, via projected vertex colors
     * (RGB) and vertex alpha (tint.a) — the material diffuse stays white.
     * Baking tint into both would square RGB in the diffuse*vertexColor
     * multiply shared by the software and GLES paths. Material opacity
     * (set_opacity/fade) is a separate factor multiplied once. */
    d->material_ = m3_material_create(M3_VEC3(1.0f, 1.0f, 1.0f), M3_SHADING_GOURAUD);
    if (!d->material_) return nullptr;
    m3_material_set_blend_mode(d->material_, M3_BLEND_ALPHA);
    if (desc.texture) m3_material_set_texture(d->material_, desc.texture);
    d->apply_opacity();

    m3_vec3 n;
    m3_vec3_normalize(desc.normal, &n);
    /* Coordinate contract: desc.position/desc.normal are ALWAYS world
     * space (anchored or not; create_on_ray passes the world hit pose).
     * Anchoring only controls follow behavior: the world pose is captured
     * in anchor-local space here, the initial projection uses the world
     * pose directly, and re-projection transforms the captured local pose
     * by the anchor's current world matrix (identity change at creation,
     * so both agree). Fallbacks first so a singular anchor matrix can
     * never leave stale zero defaults behind. */
    d->local_center_ = desc.position;
    d->local_normal_ = n;
    if (desc.anchor_node) {
        const m3_mat4 world = m3_node_world(desc.anchor_node);
        /* Capture fails for singular/near-singular anchors: the decal then
         * stays a world-space snapshot (no following) until update()
         * retries capture each tick and the anchor becomes invertible —
         * never a teleport through a bogus local pose. Normals use the
         * inverse-transpose (see capture_anchor_local). */
        m3_vec3 lc, ln;
        if (capture_anchor_local(world, desc.position, n, lc, ln)) {
            d->local_center_ = lc;
            d->local_normal_ = ln;
            d->anchor_captured_ = true;
            d->last_anchor_world_ = world;
        }
    }
    if (!d->project(scene, desc.position, n)) return nullptr;
    scene_ = scene;
    Decal* raw = d.release();
    try {
        decals_.push_back(raw);
    } catch (...) {
        delete raw;
        return nullptr;
    }
    return raw;
}

Decal* DecalSystem::create_on_ray(m3_scene* scene, m3_vec3 origin, m3_vec3 direction,
                                  float max_distance, const DecalDesc& desc) {
    if (!scene) return nullptr;
    Ray ray;
    ray.origin = origin;
    ray.direction = direction;
    ray.max_distance = max_distance;
    RaycastHit hit;
    if (!scene_raycast(scene, ray, &hit)) return nullptr;
    DecalDesc d = desc;
    d.position = hit.point;
    d.normal = hit.normal;
    if (d.anchor_node) {
        /* Raycast decals are snapshots at the hit pose; anchoring would need
         * the hit in anchor space, which create() handles from world pose. */
    }
    return create(scene, d);
}

bool DecalSystem::destroy_decal(Decal* decal) {
    auto it = std::find(decals_.begin(), decals_.end(), decal);
    if (it == decals_.end()) return false;
    decals_.erase(it);
    delete decal;
    return true;
}

void DecalSystem::clear_all() {
    for (Decal* d : decals_) delete d;
    decals_.clear();
}

void DecalSystem::update(float dt) {
    if (!(dt >= 0.0f) || !std::isfinite(dt)) return;
    /* Expire first (destruction fires mesh callbacks). */
    for (size_t i = 0; i < decals_.size();) {
        Decal* d = decals_[i];
        if (d->desc_.lifetime > 0.0f) {
            d->age_ += dt;
            d->apply_opacity();
            if (d->expired()) {
                decals_.erase(decals_.begin() + (std::ptrdiff_t)i);
                delete d;
                continue;
            }
        }
        ++i;
    }
    /* Follow anchors. */
    if (scene_) {
        for (Decal* d : decals_) {
            if (!d->desc_.anchor_node) continue;
            const m3_mat4 world = m3_node_world(d->desc_.anchor_node);
            if (!d->anchor_captured_) {
                /* Anchor was singular at creation (or capture produced
                 * non-finite values): stay a world-space snapshot until
                 * the matrix becomes invertible, then capture the local
                 * pose from the current snapshot pose and resume
                 * following from there. No re-projection this tick, so
                 * the decal never teleports because an inverse failed. */
                m3_vec3 lc, ln;
                if (capture_anchor_local(world, d->center_, d->normal_, lc, ln)) {
                    d->local_center_ = lc;
                    d->local_normal_ = ln;
                    d->anchor_captured_ = true;
                    d->last_anchor_world_ = world;
                }
                continue;
            }
            if (same_mat4(world, d->last_anchor_world_)) continue;
            d->last_anchor_world_ = world;
            /* Singular-transition guard (anchor was invertible when
             * captured, now is not): never transform through a singular
             * or non-finite matrix. Drop back to the snapshot policy —
             * keep the last good projected pose, mark uncaptured so the
             * capture retry above resumes following once the anchor is
             * invertible again (capturing from the snapshot pose without
             * moving the decal that tick). */
            {
                m3_mat4 inverse_probe;
                const m3_vec3 center =
                    m3_mat4_transform_point(world, d->local_center_);
                /* Inverse-transpose so the normal stays correct under
                 * non-uniform anchor scale (see creation path). */
                const m3_mat4 normal_matrix = m3_mat4_normal_matrix(world);
                m3_vec3 normal;
                const bool usable =
                    m3_mat4_inverse(world, &inverse_probe) != 0 &&
                    std::isfinite(center.x) && std::isfinite(center.y) &&
                    std::isfinite(center.z) &&
                    m3_vec3_normalize(
                        m3_mat4_transform_direction(normal_matrix, d->local_normal_),
                        &normal);
                if (!usable) {
                    d->anchor_captured_ = false;
                    continue;
                }
                d->project(scene_, center, normal);
            }
        }
    }
}

} /* namespace myx */
