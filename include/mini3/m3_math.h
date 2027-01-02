/*
 * m3_math.h - Mini3 mathematical primitives
 *
 * Lightweight, dependency-free vector/quaternion/4x4-matrix math.
 * Conventions:
 *   - Right-handed coordinate system.
 *   - vec3 positions: x (right), y (up), z (toward viewer / toward camera).
 *   - mat4 is stored column-major: element (row i, col j) lives at m3_mat4.m[4*j + i].
 *   - m3_mat4_multiply(a, b) == a * b  (the right-most matrix is applied first).
 *   - Point transforms are affine: p' = M * (x, y, z, 1).
 *
 * Only the subset of math the engine needs is provided; nothing here knows
 * anything about cameras, scenes, or rendering backends.
 */
#ifndef M3_MATH_H
#define M3_MATH_H

#include <math.h>
#include <stddef.h>
#include <stdint.h>

#define M3_PI 3.14159265358979323846f

/* ---------------- vec3 ---------------- */
typedef struct {
    float x, y, z;
} m3_vec3;

#define M3_VEC3(x, y, z) ((m3_vec3){(x), (y), (z)})

m3_vec3 m3_vec3_add(m3_vec3 a, m3_vec3 b);
m3_vec3 m3_vec3_sub(m3_vec3 a, m3_vec3 b);
m3_vec3 m3_vec3_scale(m3_vec3 a, float s);
float   m3_vec3_dot(m3_vec3 a, m3_vec3 b);
m3_v
