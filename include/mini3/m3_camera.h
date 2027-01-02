/*
 * m3_camera.h - Mini3 cameras
 *
 * Perspective camera only (that is all the engine needs). The camera is a
 * position + orientation plus projection parameters; the matrices are computed
 * lazily per frame. There is no coupling to the scene graph beyond an
 * optional node transform — the camera stores its own transform.
 *
 * Custom matrix overrides: by default the view matrix is derived from
 * position/rotation and the projection matrix from fov/aspect/near/far.
 * Each matrix can independently be overridden with a caller-supplied matrix
 * (e.g. an orthographic projection, a fixed cinematic framing, or a matrix
 * produced by external math). While an override is active, the matching
 * getter returns it verbatim and unrelated parameter changes do NOT discard
 * it -- they only update the stored automatic parameters, which take effect
 * again once that override is reset. See the override functions below.
 */
#ifndef M3_CAMERA_H
#define M3_CAMERA_H

#include "mini3/m3_math.h"
#include <stdint.h>

typedef struct m3_camera m3_camera;

m3_camera* m3_camera_create(float fov_y_deg, float aspect, float near, float far);
void       m3_camera_destroy(m3_camera* camera);

void  m3_camera_set_fov(m3_camera* camera, float fov_y_deg);
/* Aspect ratio = width / height. Only finite positive values are accepted;
 * invalid input is ignored (the previous aspect stays active). */
void  m3_camera_set_aspect(m3_camera* camera, float aspect);
/* Set the aspect ratio directly from a framebuffer or viewport size in
 * pixels. Works for any positive width/height: portrait, landscape, square
 * and ultrawide. Returns 1 on success and 0 for invalid dimensions, leaving
 * the camera unchanged. The custom projection override, if any, is retained
 * (the new aspect takes effect when the override is reset). */
int   m3_camera_set_viewport_size(m3_camera* camera, int32_t width, int32_t height);
void  m3_camera_set_near_far(m3_camera* camera, float near, float far);
void  m3_camera_set_position(m3_camera* camera, m3_vec3 position);
void  m3_camera_set_rotation(m3_camera* camera, m3_quat rotation);
/* Place the camera at `eye` so it looks at `target`. Updates the automatic
 * view parameters; an active custom view override is retained (reset it to
 * make the look-at take effect). */
void  m3_camera_look_at(m3_camera* camera, m3_vec3 eye, m3_vec3 target, m3_vec3 up);

m3_vec3 m3_camera_position(const m3_camera* camera);
m3_quat m3_camera_rotation(const m3_camera* camera);
float   m3_camera_fov(const m3_camera* camera);
float   m3_camera_aspect(const m3_camera* camera);
float   m3_camera_near(const m3_camera* camera);
float   m3_camera_far(const m3_camera* camera);

/* Matrices. View is looking down -z with the camera-space +y as up.
 * Each getter returns the active matrix: the custom override if one is set,
 * otherwise the matrix derived from the automatic parameters above. */
m3_mat4 m3_camera_view(const m3_camera* camera);
m3_mat4 m3_camera_projection(const m3_camera* camera);
/* projection * view, using the same multiplication convention as
 * m3_mat4_multiply (the view matrix is applied first). */
m3_mat4 m3_camera_view_projection(const m3_camera* camera);

/* ---- custom matrix overrides ---- */

/* Override the active view / projection matrix with a caller-supplied one.
 * The two overrides are independent: setting (or resetting) one never
 * affects the other, so all four combinations of automatic/custom view and
 * projection are supported. The matrix is stored by value and returned
 * verbatim by m3_camera_view() / m3_camera_projection(); it is the caller's
 * responsibility to supply a valid matrix (as with the other camera
 * setters, values are not validated). NULL camera is a no-op. */
void m3_camera_set_view_matrix(m3_camera* camera, m3_mat4 view);
void m3_camera_set_projection_matrix(m3_camera* camera, m3_mat4 projection);

/* Clear one override independently, restoring the automatically generated
 * matrix derived from the camera's current parameters (position/rotation
 * for the view, fov/aspect/near/far for the projection -- including any
 * changes made while the override was active). Resetting when no override
 * is set is a no-op. NULL camera is a no-op. */
void m3_camera_reset_view_matrix(m3_camera* camera);
void m3_camera_reset_projection_matrix(m3_camera* camera);

/* 1 while a custom override is active, 0 otherwise (including NULL). */
int m3_camera_has_custom_view_matrix(const m3_camera* camera);
int m3_camera_has_custom_projection_matrix(const m3_camera* camera);

#endif /* M3_CAMERA_H */
