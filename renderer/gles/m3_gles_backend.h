/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * m3_gles_backend.h - optional OpenGL ES 3 rendering device for Myoxmyox.
 *
 * No GL/EGL headers are required by the shared engine. The platform supplies
 * a function table and keeps a current GLES3 context while this device is in
 * use. The backend owns GL resources, not the context or its window surface.
 */
#ifndef MYX_M3_GLES_BACKEND_H
#define MYX_M3_GLES_BACKEND_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif
#include "mini3/m3_renderer.h"
#include "mini3/m3_texture.h"
#include "myx_render_backend.h"

typedef uint32_t MyxGLenum;
typedef uint32_t MyxGLuint;
typedef int32_t MyxGLint;
typedef int32_t MyxGLsizei;
typedef uint8_t MyxGLboolean;
typedef float MyxGLfloat;
typedef char MyxGLchar;
typedef ptrdiff_t MyxGLsizeiptr;
typedef ptrdiff_t MyxGLintptr;

/* Values match the OpenGL ES ABI. Keeping them here avoids a host SDK
 * dependency; Android can use the identically valued GLES3 constants. */
enum {
    MYX_GL_FALSE = 0,
    MYX_GL_TRUE = 1,
    MYX_GL_NO_ERROR = 0,
    MYX_GL_TRIANGLES = 0x0004,
    MYX_GL_LESS = 0x0201,
    MYX_GL_RGB = 0x1907,
    MYX_GL_RGBA = 0x1908,
    MYX_GL_UNSIGNED_BYTE = 0x1401,
    MYX_GL_UNSIGNED_SHORT = 0x1403,
    MYX_GL_UNSIGNED_INT = 0x1405,
    MYX_GL_FLOAT = 0x1406,
    MYX_GL_DEPTH_BUFFER_BIT = 0x00000100,
    MYX_GL_COLOR_BUFFER_BIT = 0x00004000,
    MYX_GL_CULL_FACE = 0x0B44,
    MYX_GL_BLEND = 0x0BE2,
    MYX_GL_DEPTH_TEST = 0x0B71,
    MYX_GL_PACK_ALIGNMENT = 0x0D05,
    MYX_GL_UNPACK_ALIGNMENT = 0x0CF5,
    MYX_GL_TEXTURE_2D = 0x0DE1,
    MYX_GL_TEXTURE_CUBE_MAP = 0x8513,
    MYX_GL_TEXTURE_CUBE_MAP_POSITIVE_X = 0x8515,
    MYX_GL_TEXTURE_CUBE_MAP_NEGATIVE_X = 0x8516,
    MYX_GL_TEXTURE_CUBE_MAP_POSITIVE_Y = 0x8517,
    MYX_GL_TEXTURE_CUBE_MAP_NEGATIVE_Y = 0x8518,
    MYX_GL_TEXTURE_CUBE_MAP_POSITIVE_Z = 0x8519,
    MYX_GL_TEXTURE_CUBE_MAP_NEGATIVE_Z = 0x851A,
    MYX_GL_TEXTURE0 = 0x84C0,
    MYX_GL_VERSION = 0x1F02,
    MYX_GL_MAX_TEXTURE_SIZE = 0x0D33,
    MYX_GL_NEAREST = 0x2600,
    MYX_GL_LINEAR = 0x2601,
    MYX_GL_TEXTURE_MAG_FILTER = 0x2800,
    MYX_GL_TEXTURE_MIN_FILTER = 0x2801,
    MYX_GL_TEXTURE_WRAP_S = 0x2802,
    MYX_GL_TEXTURE_WRAP_T = 0x2803,
    MYX_GL_REPEAT = 0x2901,
    MYX_GL_CLAMP_TO_EDGE = 0x812F,
    MYX_GL_RGB8 = 0x8051,
    MYX_GL_RGBA8 = 0x8058,
    MYX_GL_FRAMEBUFFER = 0x8D40,
    MYX_GL_ARRAY_BUFFER = 0x8892,
    MYX_GL_ELEMENT_ARRAY_BUFFER = 0x8893,
    MYX_GL_STATIC_DRAW = 0x88E4,
    MYX_GL_FRAGMENT_SHADER = 0x8B30,
    MYX_GL_VERTEX_SHADER = 0x8B31,
    MYX_GL_COMPILE_STATUS = 0x8B81,
    MYX_GL_LINK_STATUS = 0x8B82,
    MYX_GL_MAX_FRAGMENT_UNIFORM_VECTORS = 0x8DFD,
    /* ---- particles/decals extension (standard GLES3 values) ---- */
    MYX_GL_POINTS = 0x0000,
    MYX_GL_SRC_ALPHA = 0x0302,
    MYX_GL_ONE_MINUS_SRC_ALPHA = 0x0303,
    MYX_GL_TRANSFORM_FEEDBACK_BUFFER = 0x8C8E,
    MYX_GL_INTERLEAVED_ATTRIBS = 0x8C8C,
    MYX_GL_TRANSFORM_FEEDBACK = 0x8E22,
    MYX_GL_STREAM_DRAW = 0x88E0,
    MYX_GL_DYNAMIC_DRAW = 0x88E8
};

typedef struct MyxGLFunctions {
    MyxGLenum (*get_error)(void);
    const unsigned char *(*get_string)(MyxGLenum name);
    void (*get_integerv)(MyxGLenum name, MyxGLint *out);

    void (*viewport)(MyxGLint x, MyxGLint y, MyxGLsizei width, MyxGLsizei height);
    void (*enable)(MyxGLenum capability);
    void (*disable)(MyxGLenum capability);
    void (*depth_func)(MyxGLenum function);
    void (*depth_mask)(MyxGLboolean enabled);
    void (*clear_color)(MyxGLfloat r, MyxGLfloat g, MyxGLfloat b, MyxGLfloat a);
    void (*clear)(MyxGLenum mask);
    void (*bind_framebuffer)(MyxGLenum target, MyxGLuint framebuffer);
    void (*read_pixels)(MyxGLint x, MyxGLint y, MyxGLsizei width, MyxGLsizei height,
                        MyxGLenum format, MyxGLenum type, void *pixels);
    void (*pixel_storei)(MyxGLenum name, MyxGLint value);

    void (*gen_vertex_arrays)(MyxGLsizei count, MyxGLuint *arrays);
    void (*delete_vertex_arrays)(MyxGLsizei count, const MyxGLuint *arrays);
    void (*bind_vertex_array)(MyxGLuint array);
    void (*gen_buffers)(MyxGLsizei count, MyxGLuint *buffers);
    void (*delete_buffers)(MyxGLsizei count, const MyxGLuint *buffers);
    void (*bind_buffer)(MyxGLenum target, MyxGLuint buffer);
    void (*buffer_data)(MyxGLenum target, MyxGLsizeiptr size, const void *data,
                        MyxGLenum usage);
    void (*enable_vertex_attrib_array)(MyxGLuint index);
    void (*vertex_attrib_pointer)(MyxGLuint index, MyxGLint size, MyxGLenum type,
                                  MyxGLboolean normalized, MyxGLsizei stride,
                                  const void *pointer);
    void (*draw_elements)(MyxGLenum mode, MyxGLsizei count, MyxGLenum type,
                          const void *indices);
    void (*draw_arrays)(MyxGLenum mode, MyxGLint first, MyxGLsizei count);

    MyxGLuint (*create_shader)(MyxGLenum type);
    void (*shader_source)(MyxGLuint shader, MyxGLsizei count,
                          const MyxGLchar *const *source, const MyxGLint *length);
    void (*compile_shader)(MyxGLuint shader);
    void (*get_shader_iv)(MyxGLuint shader, MyxGLenum name, MyxGLint *out);
    void (*get_shader_info_log)(MyxGLuint shader, MyxGLsizei capacity,
                                MyxGLsizei *length, MyxGLchar *log);
    void (*delete_shader)(MyxGLuint shader);
    MyxGLuint (*create_program)(void);
    void (*attach_shader)(MyxGLuint program, MyxGLuint shader);
    void (*link_program)(MyxGLuint program);
    void (*get_program_iv)(MyxGLuint program, MyxGLenum name, MyxGLint *out);
    void (*get_program_info_log)(MyxGLuint program, MyxGLsizei capacity,
                                 MyxGLsizei *length, MyxGLchar *log);
    void (*delete_program)(MyxGLuint program);
    void (*use_program)(MyxGLuint program);
    MyxGLint (*get_uniform_location)(MyxGLuint program, const MyxGLchar *name);
    void (*uniform1i)(MyxGLint location, MyxGLint value);
    void (*uniform3f)(MyxGLint location, MyxGLfloat x, MyxGLfloat y, MyxGLfloat z);
    void (*uniform4f)(MyxGLint location, MyxGLfloat x, MyxGLfloat y, MyxGLfloat z, MyxGLfloat w);
    void (*uniform3fv)(MyxGLint location, MyxGLsizei count, const MyxGLfloat *value);
    void (*uniform_matrix4fv)(MyxGLint location, MyxGLsizei count,
                              MyxGLboolean transpose, const MyxGLfloat *value);

    void (*gen_textures)(MyxGLsizei count, MyxGLuint *textures);
    void (*delete_textures)(MyxGLsizei count, const MyxGLuint *textures);
    void (*bind_texture)(MyxGLenum target, MyxGLuint texture);
    void (*active_texture)(MyxGLenum texture);
    void (*tex_image_2d)(MyxGLenum target, MyxGLint level, MyxGLint internal_format,
                         MyxGLsizei width, MyxGLsizei height, MyxGLint border,
                         MyxGLenum format, MyxGLenum type, const void *pixels);
    void (*tex_parameteri)(MyxGLenum target, MyxGLenum name, MyxGLint value);

    /* ---- extension (appended after tex_parameteri so existing adapters
     * that zero-fill the struct stay valid; blend_func/uniform1f are
     * required, the transform-feedback/instancing entries are optional and
     * gate GPU particle simulation) ---- */
    void (*blend_func)(MyxGLenum sfactor, MyxGLenum dfactor);
    void (*uniform1f)(MyxGLint location, MyxGLfloat value);
    void (*buffer_sub_data)(MyxGLenum target, MyxGLintptr offset, MyxGLsizeiptr size,
                            const void *data);
    void (*vertex_attrib_divisor)(MyxGLuint index, MyxGLuint divisor);
    void (*draw_arrays_instanced)(MyxGLenum mode, MyxGLint first, MyxGLsizei count,
                                  MyxGLsizei instance_count);
    void (*gen_transform_feedbacks)(MyxGLsizei count, MyxGLuint *arrays);
    void (*delete_transform_feedbacks)(MyxGLsizei count, const MyxGLuint *arrays);
    void (*bind_transform_feedback)(MyxGLenum target, MyxGLuint array);
    void (*transform_feedback_varyings)(MyxGLuint program, MyxGLsizei count,
                                        const MyxGLchar *const *varyings, MyxGLenum buffer_mode);
    void (*begin_transform_feedback)(MyxGLenum primitive_mode);
    void (*end_transform_feedback)(void);
    void (*bind_buffer_base)(MyxGLenum target, MyxGLuint index, MyxGLuint buffer);
} MyxGLFunctions;

/* 1 when the table carries the full transform-feedback particle set. */
int m3_gles_functions_support_transform_feedback(const MyxGLFunctions *functions);

typedef void (*MyxGLLogFn)(void *user, int level, const char *message);

typedef struct MyxGLConfig {
    MyxGLFunctions functions;
    void *user;                 /* passed to the optional log callback */
    MyxGLLogFn log;             /* optional; level 2 is a warning/error */
    /* Optional offscreen framebuffer. Zero means the platform's default
     * framebuffer; readback and presentation use this same target. */
    MyxGLuint framebuffer;
} MyxGLConfig;

typedef struct m3_gles m3_gles;

/* The config must remain alive while the returned descriptor is installed;
 * the backend copies the function table and log callback at creation. */
const m3_renderer_interface *m3_gles_renderer_get_interface(void);
const MyxRendererTextureOps *m3_gles_texture_ops(void);
/* GPU particle ops (transform feedback). The descriptor only advertises
 * them when the function table carries the full TF set. */
const MyxRendererParticleOps *m3_gles_particle_ops(void);
MyxRendererBackend m3_gles_renderer_backend(const MyxGLConfig *config);

/* Public for platform readback/presentation adapters and conformance tests. */
int m3_gles_read_rgba(m3_gles *backend, uint8_t *out_rgba, int width, int height);
int m3_gles_present_rgba(m3_gles *backend, const uint8_t *rgba, int width, int height);
int m3_gles_frame_ok(const m3_gles *backend);

#ifdef __cplusplus
} /* extern "C" */
#endif

#endif /* MYX_M3_GLES_BACKEND_H */
