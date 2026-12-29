/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_physics.cpp - Myoxmyox rigidbody simulation and rope constraints.
 *
 * Impulse-based, fixed-timestep simulation:
 *
 *   fixed step: integrate velocities/positions
 *             -> solve ropes (distance constraints, position + velocity)
 *             -> detect contacts (AABB broadphase, exact narrowphase)
 *             -> iterative impulse solver (normal + friction, accumulated)
 *             -> positional correction (slop + Baumgarte-style percentage)
 *
 * The solver is intentionally small and readable: a basic engine, not a
 * full-featured dynamics package. Angular inertia is a scalar (isotropic)
 * approximation, contact manifolds are single-point for box-box pairs, and
 * there is no sleeping/warm starting. See docs/physics.md for the limits.
 */
#include "myx_physics.h"
#include "myx_quat_math.h"

#include <cfloat>
#include <cmath>
#include <new>

namespace myx {
namespace {

inline m3_vec3 vadd(m3_vec3 a, m3_vec3 b) { return m3_vec3_add(a, b); }
inline m3_vec3 vsub(m3_vec3 a, m3_vec3 b) { return m3_vec3_sub(a, b); }
inline m3_vec3 vscale(m3_vec3 a, float s) { return m3_vec3_scale(a, s); }
inline m3_vec3 vneg(m3_vec3 a) { return M3_VEC3(-a.x, -a.y, -a.z); }
inline float vdot(m3_vec3 a, m3_vec3 b) { return m3_vec3_dot(a, b); }
inline m3_vec3 vcross(m3_vec3 a, m3_vec3 b) { return m3_vec3_cross(a, b); }
inline float vlen(m3_vec3 a) { return m3_vec3_len(a); }

inline float clampf(float v, float lo, float hi) {
    return v < lo ? lo : (v > hi ? hi : v);
}

inline m3_quat quat_normalized(m3_quat q) { return m3_quat_normalize(q); }

/* World-space orientation columns of a rotation. */
inline void quat_axes(m3_quat q, m3_vec3 axes[3]) {
    axes[0] = m3_quat_rotate_vec3(q, M3_VEC3(1.0f, 0.0f, 0.0f));
    axes[1] = m3_quat_rotate_vec3(q, M3_VEC3(0.0f, 1.0f, 0.0f));
    axes[2] = m3_quat_rotate_vec3(q, M3_VEC3(0.0f, 0.0f, 1.0f));
}

/* Integrate a world-space rotation by an angular velocity over dt. */
m3_quat integrate_rotation(m3_quat q, m3_vec3 omega, float dt) {
    float wlen = vlen(omega);
    if (wlen < 1e-7f) return q;
    /* q' = q + 0.5 * dt * (omega as quat) * q, world-space omega. */
    m3_quat wq = M3_QUAT(omega.x, omega.y, omega.z, 0.0f);
    m3_quat dq = quat_mul(wq, q);
    float h = 0.5f * dt;
    return m3_quat_normalize(M3_QUAT(q.x + h * dq.x, q.y + h * dq.y,
                                     q.z + h * dq.z, q.w + h * dq.w));
}

} /* namespace */

/* ================================ Shape ================================ */

Shape Shape::box(float hx, float hy, float hz) {
    Shape s;
    s.type = ShapeType::BOX;
    s.half_extents = M3_VEC3(fabsf(hx), fabsf(hy), fabsf(hz));
    return s;
}

Shape Shape::sphere(float radius) {
    Shape s;
    s.type = ShapeType::SPHERE;
    s.radius = fabsf(radius);
    return s;
}

m3_vec3 Shape::local_extents() const {
    if (type == ShapeType::SPHERE) return M3_VEC3(radius, radius, radius);
    return half_extents;
}

m3_vec3 Shape::world_extents(m3_quat rotation) const {
    if (type == ShapeType::SPHERE) return M3_VEC3(radius, radius, radius);
    m3_vec3 ax[3];
    quat_axes(rotation, ax);
    m3_vec3 e;
    e.x = fabsf(ax[0].x) * half_extents.x + fabsf(ax[1].x) * half_extents.y +
          fabsf(ax[2].x) * half_extents.z;
    e.y = fabsf(ax[0].y) * half_extents.x + fabsf(ax[1].y) * half_extents.y +
          fabsf(ax[2].y) * half_extents.z;
    e.z = fabsf(ax[0].z) * half_extents.x + fabsf(ax[1].z) * half_extents.y +
          fabsf(ax[2].z) * half_extents.z;
    return e;
}

float Shape::bounding_radius() const {
    if (type == ShapeType::SPHERE) return radius;
    return vlen(half_extents);
}

float Shape::volume() const {
    if (type == ShapeType::SPHERE) return (4.0f / 3.0f) * M3_PI * radius * radius * radius;
    return 8.0f * half_extents.x * half_extents.y * half_extents.z;
}

/* ============================== RigidBody ============================== */

void RigidBody::recompute_mass_properties() {
    const float m = mass_ > 0.0f ? mass_ : 0.0f;
    if (m > 0.0f) {
        if (shape_.type == ShapeType::SPHERE) {
            inertia_ = 0.4f * m * shape_.radius * shape_.radius;
        } else {
            const m3_vec3 h = shape_.half_extents;
            /* Mean of the box's principal moments: 2m/9 * sum(h_i^2). */
            inertia_ = (2.0f * m / 9.0f) * (h.x * h.x + h.y * h.y + h.z * h.z);
        }
        if (!(inertia_ > 1e-6f)) inertia_ = 1e-6f;
    } else {
        inertia_ = 1.0f;
    }
    const bool immovable = static_ || kinematic_ || m <= 0.0f;
    inv_mass_ = immovable ? 0.0f : 1.0f / m;
    inv_inertia_ = immovable ? 0.0f : 1.0f / inertia_;
    /* A zero mass means "static", but a kinematic body may legitimately carry
     * zero mass: it is already immovable and must stay kinematic. */
    if (m <= 0.0f && !kinematic_) static_ = true;
}

void RigidBody::set_mass(float mass) {
    mass_ = mass;
    if (mass_ <= 0.0f) {
        mass_ = 0.0f;
        static_ = true;
        kinematic_ = false;
        linear_velocity_ = M3_VEC3(0.0f, 0.0f, 0.0f);
        angular_velocity_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    } else {
        static_ = false; /* a positive mass makes the body dynamic again */
    }
    recompute_mass_properties();
}

void RigidBody::set_static(bool is_static) {
    static_ = is_static;
    if (is_static) {
        kinematic_ = false;
        linear_velocity_ = M3_VEC3(0.0f, 0.0f, 0.0f);
        angular_velocity_ = M3_VEC3(0.0f, 0.0f, 0.0f);
        force_accum_ = M3_VEC3(0.0f, 0.0f, 0.0f);
        torque_accum_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    } else if (!(mass_ > 0.0f)) {
        mass_ = 1.0f;
    }
    recompute_mass_properties();
}

void RigidBody::set_kinematic(bool is_kinematic) {
    const bool was_kinematic = kinematic_;
    kinematic_ = is_kinematic;
    if (is_kinematic) {
        static_ = false;
        force_accum_ = M3_VEC3(0.0f, 0.0f, 0.0f);
        torque_accum_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    } else if (was_kinematic && !(mass_ > 0.0f)) {
        /* Leaving kinematic mode on a massless body makes it dynamic. */
        mass_ = 1.0f;
    }
    recompute_mass_properties();
}

void RigidBody::set_position(m3_vec3 position) { position_ = position; }
void RigidBody::set_rotation(m3_quat rotation) { rotation_ = quat_normalized(rotation); }
void RigidBody::set_transform(m3_vec3 position, m3_quat rotation) {
    position_ = position;
    rotation_ = quat_normalized(rotation);
}
/* Static bodies have no velocity by definition; kinematic bodies do (their
 * velocity is the motion the game drives them with). */
void RigidBody::set_linear_velocity(m3_vec3 velocity) {
    if (static_) return;
    linear_velocity_ = velocity;
}
void RigidBody::set_angular_velocity(m3_vec3 velocity) {
    if (static_) return;
    angular_velocity_ = velocity;
}
void RigidBody::set_damping(float linear, float angular) {
    linear_damping_ = linear > 0.0f ? linear : 0.0f;
    angular_damping_ = angular > 0.0f ? angular : 0.0f;
}
void RigidBody::set_restitution(float restitution) {
    restitution_ = clampf(restitution, 0.0f, 1.0f);
}
void RigidBody::set_friction(float friction) {
    friction_ = clampf(friction, 0.0f, 1.0f);
}

m3_mat4 RigidBody::world_matrix() const {
    return m3_mat4_compose(position_, rotation_, M3_VEC3(1.0f, 1.0f, 1.0f));
}

m3_vec3 RigidBody::point_velocity(m3_vec3 world_point) const {
    if (static_) return M3_VEC3(0.0f, 0.0f, 0.0f);
    const m3_vec3 r = vsub(world_point, position_);
    return vadd(linear_velocity_, vcross(angular_velocity_, r));
}

float RigidBody::speed() const { return vlen(linear_velocity_); }

void RigidBody::apply_force(m3_vec3 force) {
    if (!is_dynamic()) return;
    force_accum_ = vadd(force_accum_, force);
}

void RigidBody::apply_impulse(m3_vec3 impulse) {
    if (!is_dynamic()) return;
    linear_velocity_ = vadd(linear_velocity_, vscale(impulse, inv_mass_));
}

void RigidBody::apply_torque(m3_vec3 torque) {
    if (!is_dynamic()) return;
    torque_accum_ = vadd(torque_accum_, torque);
}

void RigidBody::apply_angular_impulse(m3_vec3 impulse) {
    if (!is_dynamic()) return;
    angular_velocity_ = vadd(angular_velocity_, vscale(impulse, inv_inertia_));
}

void RigidBody::apply_force_at(m3_vec3 force, m3_vec3 world_point) {
    if (!is_dynamic()) return;
    force_accum_ = vadd(force_accum_, force);
    const m3_vec3 r = vsub(world_point, position_);
    torque_accum_ = vadd(torque_accum_, vcross(r, force));
}

void RigidBody::apply_impulse_at(m3_vec3 impulse, m3_vec3 world_point) {
    if (!is_dynamic()) return;
    linear_velocity_ = vadd(linear_velocity_, vscale(impulse, inv_mass_));
    const m3_vec3 r = vsub(world_point, position_);
    angular_velocity_ = vadd(angular_velocity_, vscale(vcross(r, impulse), inv_inertia_));
}

void RigidBody::clear_accumulators() {
    force_accum_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    torque_accum_ = M3_VEC3(0.0f, 0.0f, 0.0f);
}

void RigidBody::integrate(float dt, m3_vec3 gravity) {
    if (static_) return;
    if (is_dynamic()) {
        m3_vec3 accel = vscale(gravity, gravity_scale_);
        accel = vadd(accel, vscale(force_accum_, inv_mass_));
        linear_velocity_ = vadd(linear_velocity_, vscale(accel, dt));
        angular_velocity_ = vadd(angular_velocity_, vscale(torque_accum_, inv_inertia_ * dt));
        if (linear_damping_ > 0.0f)
            linear_velocity_ = vscale(linear_velocity_, 1.0f / (1.0f + linear_damping_ * dt));
        if (angular_damping_ > 0.0f)
            angular_velocity_ = vscale(angular_velocity_, 1.0f / (1.0f + angular_damping_ * dt));
    }
    position_ = vadd(position_, vscale(linear_velocity_, dt));
    rotation_ = integrate_rotation(rotation_, angular_velocity_, dt);
}

/* ============================== contacts =============================== */

namespace {

struct Obb {
    m3_vec3 center = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_vec3 axis[3] = {M3_VEC3(1, 0, 0), M3_VEC3(0, 1, 0), M3_VEC3(0, 0, 1)};
    m3_vec3 he = M3_VEC3(0.5f, 0.5f, 0.5f);
};

Obb make_obb(const RigidBody& body) {
    Obb o;
    o.center = body.position();
    o.he = body.shape().half_extents;
    quat_axes(body.rotation(), o.axis);
    return o;
}

float obb_extent_on(const Obb& o, m3_vec3 n) {
    return o.he.x * fabsf(vdot(n, o.axis[0])) + o.he.y * fabsf(vdot(n, o.axis[1])) +
           o.he.z * fabsf(vdot(n, o.axis[2]));
}

void world_aabb(const RigidBody& body, m3_vec3* min_out, m3_vec3* max_out) {
    const m3_vec3 e = body.shape().world_extents(body.rotation());
    *min_out = vsub(body.position(), e);
    *max_out = vadd(body.position(), e);
}

bool aabb_overlap(m3_vec3 amin, m3_vec3 amax, m3_vec3 bmin, m3_vec3 bmax) {
    return amin.x <= bmax.x && amax.x >= bmin.x && amin.y <= bmax.y && amax.y >= bmin.y &&
           amin.z <= bmax.z && amax.z >= bmin.z;
}

bool collide_sphere_sphere(const RigidBody& a, const RigidBody& b, Contact* out) {
    const m3_vec3 d = vsub(b.position(), a.position());
    const float ra = a.shape().radius;
    const float rb = b.shape().radius;
    const float dist2 = vdot(d, d);
    const float sum = ra + rb;
    if (dist2 > sum * sum) return false;
    const float dist = sqrtf(dist2);
    m3_vec3 n = dist > 1e-6f ? vscale(d, 1.0f / dist) : M3_VEC3(0.0f, 1.0f, 0.0f);
    out->normal = n;
    out->penetration = sum - dist;
    out->point = vadd(a.position(), vscale(n, ra - 0.5f * out->penetration));
    return out->penetration > 0.0f;
}

bool collide_box_box(const RigidBody& a, const RigidBody& b, Contact* out) {
    const Obb oa = make_obb(a);
    const Obb ob = make_obb(b);
    const m3_vec3 delta = vsub(ob.center, oa.center);

    float best = FLT_MAX;
    m3_vec3 best_axis = M3_VEC3(0.0f, 1.0f, 0.0f);

    /* Test one separating axis; returns false as soon as the pair is apart. */
    auto test_axis = [&](m3_vec3 axis) -> bool {
        const float len2 = vdot(axis, axis);
        if (len2 < 1e-8f) return true; /* degenerate (parallel) cross product */
        const m3_vec3 n = vscale(axis, 1.0f / sqrtf(len2));
        const float ra = obb_extent_on(oa, n);
        const float rb = obb_extent_on(ob, n);
        const float dist = vdot(delta, n);
        const float overlap = ra + rb - fabsf(dist);
        if (overlap <= 0.0f) return false;
        if (overlap < best) {
            best = overlap;
            best_axis = dist >= 0.0f ? n : vneg(n);
        }
        return true;
    };

    for (int i = 0; i < 3; ++i)
        if (!test_axis(oa.axis[i])) return false;
    for (int i = 0; i < 3; ++i)
        if (!test_axis(ob.axis[i])) return false;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j)
            if (!test_axis(vcross(oa.axis[i], ob.axis[j]))) return false;

    /* Approximate single-point manifold placed at the centre of the overlapping
     * region. Using the support corners directly would put the contact point at
     * an arbitrary pair of corners (very wrong against a large static floor);
     * the overlap centre stays under the actual contact area. */
    m3_vec3 amin, amax, bmin, bmax;
    world_aabb(a, &amin, &amax);
    world_aabb(b, &bmin, &bmax);
    const m3_vec3 lo = M3_VEC3(fmaxf(amin.x, bmin.x), fmaxf(amin.y, bmin.y),
                               fmaxf(amin.z, bmin.z));
    const m3_vec3 hi = M3_VEC3(fminf(amax.x, bmax.x), fminf(amax.y, bmax.y),
                               fminf(amax.z, bmax.z));
    out->normal = best_axis;
    out->point = vscale(vadd(lo, hi), 0.5f);
    out->penetration = best;
    return true;
}

/* Sphere `s` against box `bx`. The contact normal points from the sphere
 * toward the box. */
bool collide_sphere_box(const RigidBody& s, const RigidBody& bx, Contact* out) {
    const m3_quat q = bx.rotation();
    const m3_quat qi = m3_quat_conj(q);
    const m3_vec3 he = bx.shape().half_extents;
    const m3_vec3 local = m3_quat_rotate_vec3(qi, vsub(s.position(), bx.position()));
    const float r = s.shape().radius;

    const m3_vec3 closest = M3_VEC3(clampf(local.x, -he.x, he.x),
                                    clampf(local.y, -he.y, he.y),
                                    clampf(local.z, -he.z, he.z));
    const m3_vec3 d = vsub(local, closest);
    const float dist = vlen(d);

    m3_vec3 local_normal;
    m3_vec3 local_point = closest;
    float penetration;
    if (dist > 1e-6f) {
        if (dist >= r) return false;
        local_normal = vscale(d, 1.0f / dist);
        penetration = r - dist;
    } else {
        /* Sphere center is inside the box: push out through the nearest face. */
        const float gap[3] = {he.x - fabsf(local.x), he.y - fabsf(local.y),
                              he.z - fabsf(local.z)};
        int axis = 0;
        if (gap[1] < gap[axis]) axis = 1;
        if (gap[2] < gap[axis]) axis = 2;
        const float coord[3] = {local.x, local.y, local.z};
        const float sign = coord[axis] >= 0.0f ? 1.0f : -1.0f;
        local_normal = M3_VEC3(axis == 0 ? sign : 0.0f, axis == 1 ? sign : 0.0f,
                               axis == 2 ? sign : 0.0f);
        local_point = local;
        (axis == 0 ? local_point.x : axis == 1 ? local_point.y : local_point.z) =
            sign * (axis == 0 ? he.x : axis == 1 ? he.y : he.z);
        penetration = gap[axis] + r;
    }

    const m3_vec3 normal_box_to_sphere = m3_quat_rotate_vec3(q, local_normal);
    out->point = vadd(bx.position(), m3_quat_rotate_vec3(q, local_point));
    out->normal = vneg(normal_box_to_sphere); /* sphere -> box */
    out->penetration = penetration;
    return penetration > 0.0f;
}

/* Narrowphase dispatch; the resulting contact normal always points from `a`
 * toward `b`. */
bool make_contact(const RigidBody& a, const RigidBody& b, Contact* out) {
    const ShapeType ta = a.shape_type();
    const ShapeType tb = b.shape_type();
    if (ta == ShapeType::SPHERE && tb == ShapeType::SPHERE)
        return collide_sphere_sphere(a, b, out);
    if (ta == ShapeType::BOX && tb == ShapeType::BOX)
        return collide_box_box(a, b, out);
    if (ta == ShapeType::SPHERE && tb == ShapeType::BOX)
        return collide_sphere_box(a, b, out);
    /* box (a) against sphere (b) */
    Contact swapped;
    if (!collide_sphere_box(b, a, &swapped)) return false;
    out->point = swapped.point;
    out->normal = vneg(swapped.normal);
    out->penetration = swapped.penetration;
    return true;
}

float effective_mass(const Contact& c, m3_vec3 n) {
    const m3_vec3 ra = vsub(c.point, c.a->position());
    const m3_vec3 rb = vsub(c.point, c.b->position());
    float k = c.a->inverse_mass() + c.b->inverse_mass();
    const m3_vec3 ca = vcross(ra, n);
    const m3_vec3 cb = vcross(rb, n);
    k += c.a->inverse_inertia() * vdot(ca, ca);
    k += c.b->inverse_inertia() * vdot(cb, cb);
    return k;
}

/* Applies +impulse to b at the contact point and -impulse to a. */
void apply_contact_impulse(Contact& c, m3_vec3 impulse) {
    c.a->apply_impulse_at(vneg(impulse), c.point);
    c.b->apply_impulse_at(impulse, c.point);
}

void solve_contact_velocity(Contact& c) {
    if (c.normal_mass <= 0.0f) return;

    const m3_vec3 n = c.normal;
    m3_vec3 vrel = vsub(c.b->point_velocity(c.point), c.a->point_velocity(c.point));
    const float vn = vdot(vrel, n);

    if (vn < 0.0f) {
        /* Restitution only above a small approach speed, so resting contacts
         * do not jitter. */
        const float e = vn < -1.0f ? c.restitution : 0.0f;
        float jn = -(1.0f + e) * vn / c.normal_mass;
        const float old = c.normal_impulse;
        const float accumulated = fmaxf(old + jn, 0.0f);
        jn = accumulated - old;
        c.normal_impulse = accumulated;
        if (jn != 0.0f) apply_contact_impulse(c, vscale(n, jn));
    }

    /* Coulomb friction with an accumulated, clamped tangential impulse. */
    vrel = vsub(c.b->point_velocity(c.point), c.a->point_velocity(c.point));
    const m3_vec3 vt = vsub(vrel, vscale(n, vdot(vrel, n)));
    const float vt_len = vlen(vt);
    if (vt_len < 1e-6f || c.normal_impulse <= 0.0f) return;

    const m3_vec3 t = vscale(vt, 1.0f / vt_len);
    const float kt = effective_mass(c, t);
    if (kt <= 0.0f) return;

    const float max_friction = c.friction * c.normal_impulse;
    m3_vec3 updated = vadd(c.tangent_impulse, vscale(t, -vt_len / kt));
    const float updated_len = vlen(updated);
    if (updated_len > max_friction) {
        updated = max_friction <= 0.0f ? M3_VEC3(0.0f, 0.0f, 0.0f)
                                       : vscale(updated, max_friction / updated_len);
    }
    const m3_vec3 delta = vsub(updated, c.tangent_impulse);
    c.tangent_impulse = updated;
    if (vlen(delta) > 0.0f) apply_contact_impulse(c, delta);
}

void correct_contact_position(Contact& c, float slop, float percent) {
    const float penetration = c.penetration - slop;
    if (penetration <= 0.0f) return;
    const float inv_sum = c.a->inverse_mass() + c.b->inverse_mass();
    if (inv_sum <= 0.0f) return;
    const float correction = penetration * percent / inv_sum;
    if (c.a->is_dynamic())
        c.a->set_position(vsub(c.a->position(), vscale(c.normal, correction * c.a->inverse_mass())));
    if (c.b->is_dynamic())
        c.b->set_position(vadd(c.b->position(), vscale(c.normal, correction * c.b->inverse_mass())));
}

} /* namespace */

/* ================================ Rope ================================= */

void Rope::set_length(float length) { length_ = length > 0.0f ? length : 0.0f; }
void Rope::set_iterations(int iterations) {
    iterations_ = iterations < 1 ? 1 : (iterations > 64 ? 64 : iterations);
}
void Rope::set_stiffness(float stiffness) { stiffness_ = clampf(stiffness, 0.0f, 1.0f); }
void Rope::set_damping(float damping) { damping_ = clampf(damping, 0.0f, 1.0f); }

m3_vec3 Rope::anchor_world(const RigidBody* body, m3_vec3 anchor) const {
    if (!body) return anchor;
    return vadd(body->position(), m3_quat_rotate_vec3(body->rotation(), anchor));
}

m3_vec3 Rope::anchor_velocity(const RigidBody* body, m3_vec3 anchor) const {
    if (!body) return M3_VEC3(0.0f, 0.0f, 0.0f);
    return body->point_velocity(anchor_world(body, anchor));
}

void Rope::sync_anchors() const {
    endpoint_a_ = anchor_world(body_a_, anchor_a_);
    endpoint_b_ = anchor_world(body_b_, anchor_b_);
}

void Rope::initialize() {
    if (segments_ < 1) segments_ = 1;
    if (iterations_ < 1) iterations_ = 1;
    stiffness_ = clampf(stiffness_, 0.0f, 1.0f);
    damping_ = clampf(damping_, 0.0f, 1.0f);
    if (!(length_ > 0.0f)) length_ = 0.0f;
    if (!(segment_mass_ >= 1e-3f)) segment_mass_ = 1e-3f;

    sync_anchors();
    particles_.assign(segments_ > 1 ? (size_t)(segments_ - 1) : 0, Point{});
    const float inv_mass = 1.0f / segment_mass_;
    for (int i = 1; i < segments_; ++i) {
        Point& p = particles_[(size_t)i - 1];
        const float t = (float)i / (float)segments_;
        p.position = vadd(endpoint_a_, vscale(vsub(endpoint_b_, endpoint_a_), t));
        p.velocity = M3_VEC3(0.0f, 0.0f, 0.0f);
        p.inv_mass = inv_mass;
    }
    chain_.assign((size_t)segments_ + 1, Point{});
}

bool Rope::taut() const { return current_length() >= length_ - 1e-3f; }

float Rope::current_length() const {
    sync_anchors();
    return vlen(vsub(endpoint_b_, endpoint_a_));
}

m3_vec3 Rope::point_at(int index) const {
    sync_anchors();
    if (index <= 0) return endpoint_a_;
    if (index >= segments_) return endpoint_b_;
    const size_t i = (size_t)index - 1;
    if (i < particles_.size()) return particles_[i].position;
    return endpoint_b_;
}

void Rope::solve(float dt, m3_vec3 gravity) {
    if (!(dt > 0.0f)) return;
    if (length_ <= 1e-5f) return;
    const int segs = segments_;
    const size_t last = (size_t)segs;

    chain_.assign(last + 1, Point{});
    chain_[0].position = anchor_world(body_a_, anchor_a_);
    chain_[0].inv_mass = body_a_ ? body_a_->inverse_mass() : 0.0f;
    chain_[last].position = anchor_world(body_b_, anchor_b_);
    chain_[last].inv_mass = body_b_ ? body_b_->inverse_mass() : 0.0f;

    /* Intermediate points fall under gravity and drift with their velocity. */
    for (int i = 1; i < segs; ++i) {
        Point& p = particles_[(size_t)i - 1];
        if (p.inv_mass > 0.0f) {
            p.velocity = vadd(p.velocity, vscale(gravity, dt));
            const float particle_damping = 1.0f / (1.0f + 2.0f * damping_ * dt);
            p.velocity = vscale(p.velocity, particle_damping);
            p.position = vadd(p.position, vscale(p.velocity, dt));
        }
        chain_[(size_t)i] = p;
    }

    const float max_segment = length_ / (float)segs;
    /* Damping is spread over the iterations so its strength does not depend on
     * the iteration count: `damping_` is the fraction removed per solve. */
    const float damp_per_iteration =
        damping_ <= 0.0f ? 0.0f : (1.0f - powf(1.0f - damping_, 1.0f / (float)iterations_));

    for (int iteration = 0; iteration < iterations_; ++iteration) {
        /* The endpoint anchors follow their bodies, which previous
         * corrections may have moved. */
        chain_[0].position = anchor_world(body_a_, anchor_a_);
        chain_[last].position = anchor_world(body_b_, anchor_b_);

        /* Alternate the sweep direction (symmetric Gauss-Seidel) so errors do
         * not accumulate at one end of the chain. */
        const bool forward = (iteration & 1) == 0;
        for (int step = 0; step < segs; ++step) {
            const int i = forward ? step : (segs - 1 - step);
            const size_t ia = (size_t)i;
            const size_t ib = (size_t)i + 1;
            const m3_vec3 d = vsub(chain_[ib].position, chain_[ia].position);
            const float dist = vlen(d);
            if (dist <= max_segment || dist < 1e-6f) continue; /* slack rope */
            const m3_vec3 n = vscale(d, 1.0f / dist);

            const float wsum = chain_[ia].inv_mass + chain_[ib].inv_mass;
            if (wsum <= 0.0f) continue; /* both endpoints fixed */

            RigidBody* endpoint_body[2] = {nullptr, nullptr};
            if (ia == 0) endpoint_body[0] = body_a_;
            if (ib == last) endpoint_body[1] = body_b_;

            auto angular_weight = [&](size_t idx, const RigidBody* body,
                                      m3_vec3 direction) -> float {
                if (!body || !body->is_dynamic()) return 0.0f;
                const m3_vec3 r = vsub(chain_[idx].position, body->position());
                const m3_vec3 c = vcross(r, direction);
                return body->inverse_inertia() * vdot(c, c);
            };

            auto velocity_at = [&](size_t idx, const RigidBody* body) -> m3_vec3 {
                if (body) return body->point_velocity(chain_[idx].position);
                return chain_[idx].velocity;
            };

            auto apply_impulse = [&](size_t idx, RigidBody* body, m3_vec3 impulse) {
                if (body) {
                    body->apply_impulse_at(impulse, chain_[idx].position);
                } else {
                    chain_[idx].velocity =
                        vadd(chain_[idx].velocity, vscale(impulse, chain_[idx].inv_mass));
                }
            };

            auto move_point = [&](size_t idx, RigidBody* body, m3_vec3 delta) {
                chain_[idx].position = vadd(chain_[idx].position, delta);
                if (body && body->is_dynamic())
                    body->set_position(vadd(body->position(), delta));
            };

            /* Positional (projection) correction toward the maximum length. */
            const float correction = (dist - max_segment) * stiffness_;
            move_point(ia, endpoint_body[0],
                       vscale(n, correction * chain_[ia].inv_mass / wsum));
            move_point(ib, endpoint_body[1],
                       vscale(n, -correction * chain_[ib].inv_mass / wsum));

            /* Velocity correction: remove separation speed along the rope. A
             * rope never pushes endpoints apart (perfectly inelastic along the
             * axis), so this only ever removes energy. */
            const float k = wsum + angular_weight(ia, endpoint_body[0], n) +
                            angular_weight(ib, endpoint_body[1], n);
            if (k <= 0.0f) continue;
            const m3_vec3 va = velocity_at(ia, endpoint_body[0]);
            const m3_vec3 vb = velocity_at(ib, endpoint_body[1]);
            m3_vec3 vrel_vec = vsub(vb, va);
            const float vrel = vdot(vrel_vec, n);
            float normal_impulse = 0.0f;
            if (vrel > 0.0f) {
                /* n points from A to B and vrel is the separation speed, so B
                 * must be pulled along -n and A along +n. */
                normal_impulse = vrel / k;
                apply_impulse(ib, endpoint_body[1], vscale(n, -normal_impulse));
                apply_impulse(ia, endpoint_body[0], vscale(n, normal_impulse));
            }

            /* Basic damping: bleed off relative tangential motion at the
             * anchors in proportion to the tension applied this iteration.
             * This only removes energy, so it cannot destabilise the rope. */
            if (damp_per_iteration <= 0.0f || normal_impulse <= 0.0f) continue;
            const m3_vec3 va2 = velocity_at(ia, endpoint_body[0]);
            const m3_vec3 vb2 = velocity_at(ib, endpoint_body[1]);
            vrel_vec = vsub(vb2, va2);
            const m3_vec3 vt = vsub(vrel_vec, vscale(n, vdot(vrel_vec, n)));
            const float vt_len = vlen(vt);
            if (vt_len < 1e-6f) continue;
            const m3_vec3 t = vscale(vt, 1.0f / vt_len);
            const float kt = wsum + angular_weight(ia, endpoint_body[0], t) +
                             angular_weight(ib, endpoint_body[1], t);
            if (kt <= 0.0f) continue;
            /* Never reverse the tangential velocity: cap at the current speed. */
            const float jt = fminf(damp_per_iteration * normal_impulse, vt_len / kt);
            apply_impulse(ib, endpoint_body[1], vscale(t, -jt));
            apply_impulse(ia, endpoint_body[0], vscale(t, jt));
        }
    }

    /* Persist intermediate point state (endpoints live in the bodies). */
    for (int i = 1; i < segs; ++i) particles_[(size_t)i - 1] = chain_[(size_t)i];

    /* Final guard: with intermediate segments the iterative per-segment solver
     * only converges asymptotically, so the straight-line distance between the
     * attachment points can still exceed the maximum length by a few percent.
     * Project the endpoints directly onto the length constraint so the maximum
     * distance holds exactly (segment spacing may lag behind by a few percent,
     * which only affects the optional rope visualization). */
    project_max_length();

    sync_anchors();
}

void Rope::project_max_length() {
    if (!(length_ > 0.0f) || stiffness_ <= 0.0f) return;
    const m3_vec3 pa = anchor_world(body_a_, anchor_a_);
    const m3_vec3 pb = anchor_world(body_b_, anchor_b_);
    const m3_vec3 d = vsub(pb, pa);
    const float dist = vlen(d);
    if (dist <= length_ + 1e-5f) return;

    if (dist < 1e-6f) return;
    const m3_vec3 n = vscale(d, 1.0f / dist);

    const float wa = body_a_ ? body_a_->inverse_mass() : 0.0f;
    const float wb = body_b_ ? body_b_->inverse_mass() : 0.0f;
    const float wsum = wa + wb;
    if (wsum > 0.0f) {
        const float excess = (dist - length_) * stiffness_;
        if (body_a_ && body_a_->is_dynamic())
            body_a_->set_position(vadd(body_a_->position(), vscale(n, excess * wa / wsum)));
        if (body_b_ && body_b_->is_dynamic())
            body_b_->set_position(vadd(body_b_->position(), vscale(n, -excess * wb / wsum)));
    }

    /* Remove any remaining separation velocity between the attachment points. */
    const m3_vec3 pa2 = anchor_world(body_a_, anchor_a_);
    const m3_vec3 pb2 = anchor_world(body_b_, anchor_b_);
    const m3_vec3 va = body_a_ ? body_a_->point_velocity(pa2) : M3_VEC3(0.0f, 0.0f, 0.0f);
    const m3_vec3 vb = body_b_ ? body_b_->point_velocity(pb2) : M3_VEC3(0.0f, 0.0f, 0.0f);
    const float vrel = vdot(vsub(vb, va), n);
    if (vrel <= 0.0f || wsum <= 0.0f) return;
    const float j = vrel / wsum;
    if (body_b_ && body_b_->is_dynamic()) body_b_->apply_impulse_at(vscale(n, -j), pb2);
    if (body_a_ && body_a_->is_dynamic()) body_a_->apply_impulse_at(vscale(n, j), pa2);
}

/* ============================ PhysicsWorld ============================= */

PhysicsWorld::PhysicsWorld() = default;
PhysicsWorld::PhysicsWorld(m3_vec3 gravity) : gravity_(gravity) {}
PhysicsWorld::~PhysicsWorld() = default;

void PhysicsWorld::set_fixed_timestep(float dt) {
    if (!(dt > 0.0f)) return;
    fixed_dt_ = clampf(dt, 1.0f / 240.0f, 1.0f / 10.0f);
}

void PhysicsWorld::set_max_substeps(int max_substeps) {
    max_substeps_ = max_substeps < 1 ? 1 : (max_substeps > 64 ? 64 : max_substeps);
}

void PhysicsWorld::set_solver_iterations(int iterations) {
    solver_iterations_ = iterations < 1 ? 1 : (iterations > 64 ? 64 : iterations);
}

RigidBody* PhysicsWorld::create_body(const BodyDesc& desc) {
    std::unique_ptr<RigidBody> body(new (std::nothrow) RigidBody());
    if (!body) return nullptr;
    body->shape_ = desc.shape;
    body->shape_.half_extents = M3_VEC3(fabsf(desc.shape.half_extents.x),
                                        fabsf(desc.shape.half_extents.y),
                                        fabsf(desc.shape.half_extents.z));
    body->shape_.radius = fabsf(desc.shape.radius);
    body->mass_ = desc.mass > 0.0f ? desc.mass : 0.0f;
    body->kinematic_ = desc.kinematic;
    body->static_ = !desc.kinematic && body->mass_ <= 0.0f;
    body->position_ = desc.position;
    body->rotation_ = quat_normalized(desc.rotation);
    body->linear_velocity_ = desc.linear_velocity;
    body->angular_velocity_ = desc.angular_velocity;
    body->gravity_scale_ = desc.gravity_scale;
    body->linear_damping_ = desc.linear_damping > 0.0f ? desc.linear_damping : 0.0f;
    body->angular_damping_ = desc.angular_damping > 0.0f ? desc.angular_damping : 0.0f;
    body->restitution_ = clampf(desc.restitution, 0.0f, 1.0f);
    body->friction_ = clampf(desc.friction, 0.0f, 1.0f);
    body->recompute_mass_properties();
    if (body->static_ || body->kinematic_) {
        /* Infinite-mass bodies do not accumulate motion from forces. */
        body->force_accum_ = M3_VEC3(0.0f, 0.0f, 0.0f);
        body->torque_accum_ = M3_VEC3(0.0f, 0.0f, 0.0f);
    }
    RigidBody* raw = body.get();
    bodies_.push_back(std::move(body));
    return raw;
}

void PhysicsWorld::destroy_body(RigidBody* body) {
    if (!body) return;
    for (size_t i = 0; i < ropes_.size();) {
        Rope* r = ropes_[i].get();
        if (r->body_a_ == body || r->body_b_ == body) {
            ropes_.erase(ropes_.begin() + (long)i);
        } else {
            ++i;
        }
    }
    for (size_t i = 0; i < bodies_.size(); ++i) {
        if (bodies_[i].get() == body) {
            bodies_.erase(bodies_.begin() + (long)i);
            return;
        }
    }
}

void PhysicsWorld::clear() {
    ropes_.clear();
    bodies_.clear();
    contacts_.clear();
    accumulator_ = 0.0;
    simulated_time_ = 0.0;
}

RigidBody* PhysicsWorld::body_at(size_t index) const {
    return index < bodies_.size() ? bodies_[index].get() : nullptr;
}

Rope* PhysicsWorld::create_rope(const RopeDesc& desc) {
    if (!(desc.length >= 0.0f)) return nullptr;
    bool owns_a = !desc.body_a, owns_b = !desc.body_b;
    for (const auto& b : bodies_) {
        if (b.get() == desc.body_a) owns_a = true;
        if (b.get() == desc.body_b) owns_b = true;
    }
    if (!owns_a || !owns_b) return nullptr; /* reject foreign bodies */
    std::unique_ptr<Rope> rope(new (std::nothrow) Rope());
    if (!rope) return nullptr;
    rope->body_a_ = desc.body_a;
    rope->body_b_ = desc.body_b;
    rope->anchor_a_ = desc.anchor_a;
    rope->anchor_b_ = desc.anchor_b;
    rope->length_ = desc.length;
    rope->iterations_ = desc.iterations;
    rope->segments_ = desc.segments < 1 ? 1 : (desc.segments > 32 ? 32 : desc.segments);
    rope->stiffness_ = desc.stiffness;
    rope->damping_ = desc.damping;
    rope->segment_mass_ = desc.segment_mass;
    rope->initialize();
    Rope* raw = rope.get();
    ropes_.push_back(std::move(rope));
    return raw;
}

void PhysicsWorld::destroy_rope(Rope* rope) {
    if (!rope) return;
    for (size_t i = 0; i < ropes_.size(); ++i) {
        if (ropes_[i].get() == rope) {
            ropes_.erase(ropes_.begin() + (long)i);
            return;
        }
    }
}

void PhysicsWorld::step_fixed() { step_exact(fixed_dt_); }

void PhysicsWorld::step_exact(float dt) {
    if (!(dt > 0.0f)) return;

    for (auto& body : bodies_) body->integrate(dt, gravity_);

    /* Rope constraints act before contact detection so contacts see the
     * corrected positions. */
    for (auto& rope : ropes_) rope->solve(dt, gravity_);

    contacts_.clear();
    for (size_t i = 0; i < bodies_.size(); ++i) {
        RigidBody& a = *bodies_[i];
        for (size_t j = i + 1; j < bodies_.size(); ++j) {
            RigidBody& b = *bodies_[j];
            /* Nothing to solve between two infinite-mass bodies. */
            if (!a.is_dynamic() && !b.is_dynamic()) continue;

            m3_vec3 amin, amax, bmin, bmax;
            world_aabb(a, &amin, &amax);
            world_aabb(b, &bmin, &bmax);
            if (!aabb_overlap(amin, amax, bmin, bmax)) continue;

            Contact contact;
            if (!make_contact(a, b, &contact)) continue;
            contact.a = &a;
            contact.b = &b;
            contact.restitution = fmaxf(a.restitution(), b.restitution());
            contact.friction = sqrtf(a.friction() * b.friction());
            contact.normal_mass = effective_mass(contact, contact.normal);
            contacts_.push_back(contact);
        }
    }

    for (int iteration = 0; iteration < solver_iterations_; ++iteration)
        for (auto& contact : contacts_) solve_contact_velocity(contact);

    for (auto& contact : contacts_) correct_contact_position(contact, 0.001f, 0.4f);

    for (auto& body : bodies_) body->clear_accumulators();

    simulated_time_ += dt;
}

int PhysicsWorld::advance(float frame_dt) {
    if (!(frame_dt > 0.0f)) return 0;
    const double fixed = (double)fixed_dt_;
    accumulator_ += (double)frame_dt;
    int steps = 0;
    /* Small tolerance: float frame deltas such as 1/30 are not exactly twice
     * 1/60, and losing that bit would drop whole substeps. */
    while (accumulator_ >= fixed - 1e-6 && steps < max_substeps_) {
        step_exact(fixed_dt_);
        accumulator_ -= fixed;
        ++steps;
    }
    /* Drop any backlog that the substep cap could not consume, instead of
     * letting it build the classic spiral of death. */
    if (accumulator_ >= fixed) accumulator_ = fmod(accumulator_, fixed);
    if (accumulator_ < 0.0) accumulator_ = 0.0;
    return steps;
}

} /* namespace myx */
