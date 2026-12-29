/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_quat_math.h - quaternion composition workaround for the vendored Mini3.
 *
 * WHY THIS EXISTS
 * The vendored Mini3 revision (45e4569) ships an incorrect m3_quat_mul(): the
 * x component's cross terms are negated, so
 *   - the product of two unit quaternions is not a unit quaternion, and
 *   - m3_mat4_rotation_quat(m3_quat_mul(a, b)) is not
 *     m3_mat4_multiply(m3_mat4_rotation_quat(a), m3_mat4_rotation_quat(b)).
 * Composing rotations through it (physics angular integration, parent -> child
 * transform conversion) therefore yields wrong orientations for anything that
 * is not axis aligned.
 *
 * The fix belongs in Mini3 itself; it could not be landed from this workspace
 * (the remote rejected the push), so the verified patch and its upstream
 * regression test are recorded in docs/mini3-integration.md ("Known upstream
 * defect: m3_quat_mul"). Once Mini3 ships the fix, delete this header and use
 * m3_quat_mul() directly - myx::quat_mul() has the same contract.
 *
 * This is a workaround for a defect, not a second math library: it deliberately
 * contains no other operation and no behaviour that diverges from the fixed
 * Mini3 semantics.
 */
#ifndef MYX_QUAT_MATH_H
#define MYX_QUAT_MATH_H

#ifdef __cplusplus
extern "C" {
#endif
#include "mini3/m3_math.h"
#ifdef __cplusplus
}
#endif

namespace myx {

/* Hamilton product a * b ("b applied first"): rotating by quat_mul(a, b) is the
 * same as rotating by b and then by a, matching m3_mat4_multiply() and
 * m3_quat_rotate_vec3(). Unit in, unit out. */
inline m3_quat quat_mul(m3_quat a, m3_quat b) {
    return M3_QUAT(
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z);
}

} /* namespace myx */

#endif /* MYX_QUAT_MATH_H */
