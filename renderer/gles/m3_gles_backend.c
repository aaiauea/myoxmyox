/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * m3_gles_backend.c - OpenGL ES 3 device implementing Mini3's renderer vtable.
 *
 * Rendering work is issued to GL: vertex transformation, rasterization and
 * depth testing happen in the GLES3 pipeline. The small CPU-side geometry
 * preparation step only copies immutable mesh data and generates missing
 * normals; it never rasterizes a frame.
 */
#include "m3_gles_backend.h"

#include "mini3/m3_geometry.h"
#include "mini3/m3_material.h"
#include "mini3/m3_math.h"
#include "mini3/m3_frame.h"
#include "mini3/m3_viewport.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GLES_MAX_DIRECTIONAL_LIGHTS 4
#define GLES_MAX_POINT_LIGHTS 8
#define GLES_NONE UINT32_MAX

typedef struct gles_geometry gles_geometry;
typedef struct gles_texture gles_texture;

struct gles_geometry {
    MyxGLuint vao;
    MyxGLuint buffers[6]; /* position, normal, color, uv, index, alpha */
    MyxGLsizei index_count;
    MyxGLenum index_type;
    int has_uvs;
    gles_geometry *next;
};

struct gles_texture {
    const m3_texture *source;
    MyxGLuint handle;
    int width, height;
    m3_texture_format format;
    m3_texture_filter filter;
    m3_texture_wrap wrap;
    gles_texture *next;
};

typedef struct {
    m3_shading_mode mode;
    MyxGLuint program;
    int references;
    struct {
        MyxGLint model, view_proj, normal_mat;
        MyxGLint diffuse, emissive, ambient, specular;
        MyxGLint spec_strength, shininess, camera_pos;
        MyxGLint directional_count, point_count;
        MyxGLint directional_direction[GLES_MAX_DIRECTIONAL_LIGHTS];
        MyxGLint directional_color[GLES_MAX_DIRECTIONAL_LIGHTS];
        MyxGLint point_position[GLES_MAX_POINT_LIGHTS];
        MyxGLint point_color[GLES_MAX_POINT_LIGHTS];
        MyxGLint point_attenuation[GLES_MAX_POINT_LIGHTS];
        MyxGLint texture, textured;
        MyxGLint opacity, transparent;
    } uniforms;
} gles_shader;

typedef struct {
    MyxGLint inv_view, proj_scale, rotation, kind;
    MyxGLint color_a, color_b, use_faces;
    MyxGLint faces[6];
} gles_sky_uniforms;

struct m3_gles {
    MyxGLFunctions gl;
    void *log_user;
    MyxGLLogFn log;
    int width, height;
    int failed;
    int max_texture_size;
    MyxGLuint framebuffer;
    m3_mat4 view_proj;
    m3_vec3 camera_pos; /* world-space camera position (inverse of frame.view) */

    gles_geometry *geometries;
    gles_texture *textures;
    gles_shader shaders[3]; /* flat, gouraud, unlit */

    MyxGLuint current_program, current_vao, current_texture;

    MyxGLuint overlay_program, overlay_vao, overlay_buffer, overlay_texture;
    MyxGLint overlay_texture_uniform;
    int overlay_state; /* 0 = not attempted, 1 = ready, -1 = failed */

    MyxGLuint sky_program, sky_vao, sky_buffer, sky_faces[6];
    /* GPU particles (transform feedback); see gles_particle_emitter below. */
    void *particle_emitters; /* gles_particle_emitter list head */
    MyxGLuint particle_update_program, particle_render_program;
    MyxGLuint particle_quad_vao, particle_quad_buffer;
    int particle_program_state; /* 0 = not attempted, 1 = ready, -1 = failed */
    struct {
        MyxGLint dt, accel, damping, spawn_cursor, spawn_count, frame_seed;
        MyxGLint capacity, origin, basis;
        MyxGLint life_min, life_max, vel_base, vel_spread, pos_spread;
        MyxGLint size_b_min, size_b_max, size_e_min, size_e_max;
        MyxGLint rot_min, rot_max, ang_min, ang_max;
        MyxGLint color_b_min, color_b_max, color_e_min, color_e_max;
    } particle_update_uniforms;
    struct {
        MyxGLint view_proj, model, cam_right, cam_up, texture, textured;
    } particle_render_uniforms;
    const m3_texture *sky_face_sources[6];
    m3_texture_filter sky_face_filters[6];
    uint64_t sky_identity;
    gles_sky_uniforms sky_uniforms;
    int sky_state; /* 0 = not attempted, 1 = ready, -1 = failed */
};

static const char gles_vertex_source[] =
    "#version 300 es\n"
    "layout(location=0) in vec3 aPosition;\n"
    "layout(location=1) in vec3 aNormal;\n"
    "layout(location=2) in vec3 aColor;\n"
    "layout(location=3) in vec2 aUV;\n"
    "layout(location=4) in float aAlpha;\n"
    "uniform mat4 uModel;\n"
    "uniform mat4 uViewProj;\n"
    "uniform mat4 uNormalMat;\n"
    "out vec3 vWorldPosition;\n"
    "out vec3 vNormal;\n"
    "out vec3 vVertexColor;\n"
    "out vec2 vUV;\n"
    "out float vAlpha;\n"
    "void main() {\n"
    "  vec4 world = uModel * vec4(aPosition, 1.0);\n"
    "  gl_Position = uViewProj * world;\n"
    "  vWorldPosition = world.xyz;\n"
    "  vec3 n = mat3(uNormalMat) * aNormal;\n"
    "  vNormal = dot(n, n) > 1e-12 ? normalize(n) : vec3(0.0, 1.0, 0.0);\n"
    "  vVertexColor = aColor;\n"
    "  vUV = aUV;\n"
    "  vAlpha = aAlpha;\n"
    "}\n";

static const char gles_fragment_body[] =
    "precision highp float;\n"
    "in vec3 vWorldPosition;\n"
    "in vec3 vNormal;\n"
    "in vec3 vVertexColor;\n"
    "in vec2 vUV;\n"
    "in float vAlpha;\n"
    "uniform vec3 uDiffuse;\n"
    "uniform vec3 uEmissive;\n"
    "uniform vec3 uAmbient;\n"
    "uniform vec3 uSpecular;\n"
    "uniform float uSpecStrength;\n"
    "uniform float uShininess;\n"
    "uniform vec3 uCameraPos;\n"
    "uniform int uDirectionalCount;\n"
    "uniform int uPointCount;\n"
    "uniform vec3 uDirectionalDirection[4];\n"
    "uniform vec3 uDirectionalColor[4];\n"
    "uniform vec3 uPointPosition[8];\n"
    "uniform vec3 uPointColor[8];\n"
    "uniform vec3 uPointAttenuation[8];\n"
    "uniform sampler2D uTexture;\n"
    "uniform int uTextured;\n"
    "uniform float uOpacity;\n"
    "uniform int uTransparent;\n"
    "out vec4 outColor;\n"
    "void main() {\n"
    "#if MYX_FLAT_MODE\n"
    "  vec3 rawNormal = cross(dFdx(vWorldPosition), dFdy(vWorldPosition));\n"
    "  vec3 n = dot(rawNormal, rawNormal) > 1e-12 ? normalize(rawNormal) : normalize(vNormal);\n"
    "#else\n"
    "  vec3 n = normalize(vNormal);\n"
    "#endif\n"
    "#if MYX_UNLIT_MODE\n"
    "  vec3 unlitColor = uDiffuse * vVertexColor + uEmissive;\n"
    "  float alpha = vAlpha * uOpacity;\n"
    "  if (uTextured != 0) { vec4 texel = texture(uTexture, vUV); unlitColor *= texel.rgb; alpha *= texel.a; }\n"
    "  outColor = vec4(clamp(unlitColor, 0.0, 1.0), clamp(alpha, 0.0, 1.0));\n"
    "  return;\n"
    "#endif\n"
    "  vec3 lighting = uAmbient;\n"
    "  vec3 specular = vec3(0.0);\n"
    "  vec3 viewDelta = uCameraPos - vWorldPosition;\n"
    "  vec3 viewDir = dot(viewDelta, viewDelta) > 1e-12 ? normalize(viewDelta) : vec3(0.0, 0.0, 1.0);\n"
    "  for (int i = 0; i < 4; ++i) {\n"
    "    if (i >= uDirectionalCount) break;\n"
    "    vec3 L = uDirectionalDirection[i];\n"
    "    float rawDot = dot(n, L);\n"
    "    float d = max(rawDot, 0.0);\n"
    "    lighting += d * uDirectionalColor[i];\n"
    "    if (rawDot > 0.0 && uSpecStrength > 0.0) {\n"
    "      vec3 halfVector = normalize(L + viewDir);\n"
    "      specular += pow(max(dot(n, halfVector), 0.0), uShininess) * uSpecStrength * uDirectionalColor[i];\n"
    "    }\n"
    "  }\n"
    "  for (int i = 0; i < 8; ++i) {\n"
    "    if (i >= uPointCount) break;\n"
    "    vec3 delta = uPointPosition[i] - vWorldPosition;\n"
    "    float distanceToLight = length(delta);\n"
    "    if (distanceToLight <= 1e-6) continue;\n"
    "    vec3 L = delta / distanceToLight;\n"
    "    float rawDot = dot(n, L);\n"
    "    float d = max(rawDot, 0.0);\n"
    "    vec3 a = uPointAttenuation[i];\n"
    "    float denominator = a.x + a.y * distanceToLight + a.z * distanceToLight * distanceToLight;\n"
    "    if (denominator > 1e-20) {\n"
    "      lighting += (d / denominator) * uPointColor[i];\n"
    "      if (rawDot > 0.0 && uSpecStrength > 0.0) {\n"
    "        vec3 halfVector = normalize(L + viewDir);\n"
    "        specular += pow(max(dot(n, halfVector), 0.0), uShininess) * uSpecStrength * (1.0 / denominator) * uPointColor[i];\n"
    "      }\n"
    "    }\n"
    "  }\n"
    "  vec3 vertexColor = vec3(1.0);\n"
    "#if MYX_FLAT_MODE\n"
    "  if (uTextured != 0) vertexColor = vVertexColor;\n"
    "#else\n"
    "  vertexColor = vVertexColor;\n"
    "#endif\n"
    "  vec3 color = uDiffuse * lighting * vertexColor + specular * uSpecular + uEmissive;\n"
    "  float alpha = vAlpha * uOpacity;\n"
    "  if (uTextured != 0) { vec4 texel = texture(uTexture, vUV); color *= texel.rgb; alpha *= texel.a; }\n"
    "  outColor = vec4(clamp(color, 0.0, 1.0), clamp(alpha, 0.0, 1.0));\n"
    "}\n";

static const char gles_overlay_vertex_source[] =
    "#version 300 es\n"
    "layout(location=0) in vec2 aPosition;\n"
    "out vec2 vUV;\n"
    "void main() {\n"
    "  vUV = vec2(aPosition.x * 0.5 + 0.5, 0.5 - aPosition.y * 0.5);\n"
    "  gl_Position = vec4(aPosition, 0.0, 1.0);\n"
    "}\n";

static const char gles_overlay_fragment_source[] =
    "#version 300 es\n"
    "precision mediump float;\n"
    "in vec2 vUV;\n"
    "uniform sampler2D uTexture;\n"
    "out vec4 outColor;\n"
    "void main() { outColor = texture(uTexture, vUV); }\n";

/* Sky is drawn as a full-screen triangle before geometry. The ray calculation
 * matches the software backend: projection scale supplies the view ray and the
 * inverse view matrix rotates it into world space. Mini3's skybox rotation is
 * applied as the conjugate quaternion, just as m3_skybox_sample does. */
static const char gles_sky_vertex_source[] =
    "#version 300 es\n"
    "layout(location=0) in vec2 aPosition;\n"
    "out vec2 vNdc;\n"
    "void main() {\n"
    "  vNdc = aPosition;\n"
    "  gl_Position = vec4(aPosition, 1.0, 1.0);\n"
    "}\n";

static const char gles_sky_fragment_source[] =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vNdc;\n"
    "uniform mat4 uInvView;\n"
    "uniform vec3 uProjScale;\n"
    "uniform vec4 uSkyRotation;\n"
    "uniform int uSkyKind;\n"
    "uniform vec3 uColorA;\n"
    "uniform vec3 uColorB;\n"
    "uniform int uUseFaces;\n"
    "uniform sampler2D uFace0;\n"
    "uniform sampler2D uFace1;\n"
    "uniform sampler2D uFace2;\n"
    "uniform sampler2D uFace3;\n"
    "uniform sampler2D uFace4;\n"
    "uniform sampler2D uFace5;\n"
    "out vec4 outColor;\n"
    "vec3 rotate_by_quaternion(vec4 q, vec3 v) {\n"
    "  vec3 t = cross(q.xyz, v);\n"
    "  return v + 2.0 * q.w * t + 2.0 * cross(q.xyz, t);\n"
    "}\n"
    "vec4 sample_face(int face, vec2 uv) {\n"
    "  if (face == 0) return texture(uFace0, uv);\n"
    "  if (face == 1) return texture(uFace1, uv);\n"
    "  if (face == 2) return texture(uFace2, uv);\n"
    "  if (face == 3) return texture(uFace3, uv);\n"
    "  if (face == 4) return texture(uFace4, uv);\n"
    "  return texture(uFace5, uv);\n"
    "}\n"
    "void main() {\n"
    "  vec3 ray = normalize(vec3(vNdc.x / uProjScale.x,\n"
    "                            vNdc.y / uProjScale.y, -1.0));\n"
    "  vec3 world = mat3(uInvView) * ray;\n"
    "  vec4 q = vec4(-uSkyRotation.x, -uSkyRotation.y,\n"
    "                -uSkyRotation.z, uSkyRotation.w);\n"
    "  vec3 direction = rotate_by_quaternion(q, world);\n"
    "  vec3 color = uColorA;\n"
    "  if (uSkyKind == 1) {\n"
    "    float t = clamp((direction.y + 1.0) * 0.5, 0.0, 1.0);\n"
    "    color = mix(uColorA, uColorB, t);\n"
    "  } else if (uSkyKind == 2 && uUseFaces != 0) {\n"
    "    float ax = abs(direction.x), ay = abs(direction.y), az = abs(direction.z);\n"
    "    float major; vec2 uv; int face;\n"
    "    if (ax >= ay && ax >= az) {\n"
    "      major = ax;\n"
    "      if (direction.x >= 0.0) { face = 0; uv = vec2(-direction.z, -direction.y); }\n"
    "      else { face = 1; uv = vec2(direction.z, -direction.y); }\n"
    "    } else if (ay >= az) {\n"
    "      major = ay;\n"
    "      if (direction.y >= 0.0) { face = 2; uv = vec2(direction.x, direction.z); }\n"
    "      else { face = 3; uv = vec2(direction.x, -direction.z); }\n"
    "    } else {\n"
    "      major = az;\n"
    "      if (direction.z >= 0.0) { face = 4; uv = vec2(direction.x, -direction.y); }\n"
    "      else { face = 5; uv = vec2(-direction.x, -direction.y); }\n"
    "    }\n"
    "    uv = (uv / major + 1.0) * 0.5;\n"
    "    color = sample_face(face, uv).rgb;\n"
    "  }\n"
    "  outColor = vec4(clamp(color, 0.0, 1.0), 1.0);\n"
    "}\n";

static void gles_destroy_all_particle_emitters(m3_gles *backend);

static void gles_log(m3_gles *backend, const char *message) {
    if (backend && backend->log && message) backend->log(backend->log_user, 2, message);
}

static int gles_functions_valid(const MyxGLFunctions *f) {
    if (!f) return 0;
#define MYX_REQUIRE_GL(member) if (!f->member) return 0
    MYX_REQUIRE_GL(get_error);
    MYX_REQUIRE_GL(get_string);
    MYX_REQUIRE_GL(get_integerv);
    MYX_REQUIRE_GL(viewport);
    MYX_REQUIRE_GL(enable);
    MYX_REQUIRE_GL(disable);
    MYX_REQUIRE_GL(depth_func);
    MYX_REQUIRE_GL(depth_mask);
    MYX_REQUIRE_GL(clear_color);
    MYX_REQUIRE_GL(clear);
    MYX_REQUIRE_GL(bind_framebuffer);
    MYX_REQUIRE_GL(read_pixels);
    MYX_REQUIRE_GL(pixel_storei);
    MYX_REQUIRE_GL(gen_vertex_arrays);
    MYX_REQUIRE_GL(delete_vertex_arrays);
    MYX_REQUIRE_GL(bind_vertex_array);
    MYX_REQUIRE_GL(gen_buffers);
    MYX_REQUIRE_GL(delete_buffers);
    MYX_REQUIRE_GL(bind_buffer);
    MYX_REQUIRE_GL(buffer_data);
    MYX_REQUIRE_GL(enable_vertex_attrib_array);
    MYX_REQUIRE_GL(vertex_attrib_pointer);
    MYX_REQUIRE_GL(draw_elements);
    MYX_REQUIRE_GL(draw_arrays);
    MYX_REQUIRE_GL(create_shader);
    MYX_REQUIRE_GL(shader_source);
    MYX_REQUIRE_GL(compile_shader);
    MYX_REQUIRE_GL(get_shader_iv);
    MYX_REQUIRE_GL(get_shader_info_log);
    MYX_REQUIRE_GL(delete_shader);
    MYX_REQUIRE_GL(create_program);
    MYX_REQUIRE_GL(attach_shader);
    MYX_REQUIRE_GL(link_program);
    MYX_REQUIRE_GL(get_program_iv);
    MYX_REQUIRE_GL(get_program_info_log);
    MYX_REQUIRE_GL(delete_program);
    MYX_REQUIRE_GL(use_program);
    MYX_REQUIRE_GL(get_uniform_location);
    MYX_REQUIRE_GL(uniform1i);
    MYX_REQUIRE_GL(uniform3f);
    MYX_REQUIRE_GL(uniform4f);
    MYX_REQUIRE_GL(uniform3fv);
    MYX_REQUIRE_GL(uniform_matrix4fv);
    MYX_REQUIRE_GL(gen_textures);
    MYX_REQUIRE_GL(delete_textures);
    MYX_REQUIRE_GL(bind_texture);
    MYX_REQUIRE_GL(active_texture);
    MYX_REQUIRE_GL(tex_image_2d);
    MYX_REQUIRE_GL(tex_parameteri);
    MYX_REQUIRE_GL(blend_func);
    MYX_REQUIRE_GL(uniform1f);
#undef MYX_REQUIRE_GL
    return 1;
}

int m3_gles_functions_support_transform_feedback(const MyxGLFunctions *f) {
    return f && f->gen_transform_feedbacks && f->delete_transform_feedbacks &&
           f->bind_transform_feedback && f->transform_feedback_varyings &&
           f->begin_transform_feedback && f->end_transform_feedback &&
           f->bind_buffer_base && f->vertex_attrib_divisor &&
           f->draw_arrays_instanced && f->buffer_sub_data;
}

static void gles_delete_geometry_gl(m3_gles *backend, gles_geometry *geometry) {
    if (!backend || !geometry) return;
    if (geometry->vao) backend->gl.delete_vertex_arrays(1, &geometry->vao);
    if (geometry->buffers[0]) backend->gl.delete_buffers(6, geometry->buffers);
    free(geometry);
}

static void gles_delete_texture_gl(m3_gles *backend, gles_texture *texture) {
    if (!backend || !texture) return;
    if (texture->handle) backend->gl.delete_textures(1, &texture->handle);
    free(texture);
}

static void *gles_renderer_create(void *user, const m3_renderer_caps *caps) {
    const MyxGLConfig *config = (const MyxGLConfig *)user;
    if (!config || !gles_functions_valid(&config->functions)) return NULL;
    if (caps && caps->max_lights > GLES_MAX_DIRECTIONAL_LIGHTS) return NULL;

    const unsigned char *version = config->functions.get_string(MYX_GL_VERSION);
    if (!version || strncmp((const char *)version, "OpenGL ES 3", 11) != 0) {
        if (config->log) config->log(config->user, 2, "GLES device requires an OpenGL ES 3 context");
        return NULL;
    }

    m3_gles *backend = (m3_gles *)calloc(1, sizeof(m3_gles));
    if (!backend) return NULL;
    backend->gl = config->functions;
    backend->log_user = config->user;
    backend->log = config->log;
    backend->framebuffer = config->framebuffer;
    backend->current_program = GLES_NONE;
    backend->current_vao = GLES_NONE;
    backend->current_texture = GLES_NONE;

    MyxGLint value = 0;
    backend->gl.get_integerv(MYX_GL_MAX_FRAGMENT_UNIFORM_VECTORS, &value);
    /* The shader uses approximately 40 vec3/sampler uniforms. Refuse a
     * device which cannot honor the complete Mini3 lighting model. */
    if (value < 64) {
        gles_log(backend, "GLES device has too few fragment uniforms for Mini3 lighting");
        free(backend);
        return NULL;
    }
    value = 0;
    backend->gl.get_integerv(MYX_GL_MAX_TEXTURE_SIZE, &value);
    if (value <= 0) {
        free(backend);
        return NULL;
    }
    backend->max_texture_size = value;
    return backend;
}

static void gles_renderer_destroy(void *ptr) {
    m3_gles *backend = (m3_gles *)ptr;
    if (!backend) return;
    while (backend->geometries) {
        gles_geometry *next = backend->geometries->next;
        gles_delete_geometry_gl(backend, backend->geometries);
        backend->geometries = next;
    }
    while (backend->textures) {
        gles_texture *next = backend->textures->next;
        gles_delete_texture_gl(backend, backend->textures);
        backend->textures = next;
    }
    for (int i = 0; i < 3; ++i) {
        if (backend->shaders[i].program) backend->gl.delete_program(backend->shaders[i].program);
    }
    if (backend->overlay_program) backend->gl.delete_program(backend->overlay_program);
    if (backend->overlay_vao) backend->gl.delete_vertex_arrays(1, &backend->overlay_vao);
    if (backend->overlay_buffer) backend->gl.delete_buffers(1, &backend->overlay_buffer);
    if (backend->overlay_texture) backend->gl.delete_textures(1, &backend->overlay_texture);
    if (backend->sky_program) backend->gl.delete_program(backend->sky_program);
    if (backend->sky_vao) backend->gl.delete_vertex_arrays(1, &backend->sky_vao);
    if (backend->sky_buffer) backend->gl.delete_buffers(1, &backend->sky_buffer);
    for (int i = 0; i < 6; ++i)
        if (backend->sky_faces[i]) backend->gl.delete_textures(1, &backend->sky_faces[i]);
    gles_destroy_all_particle_emitters(backend);
    if (backend->particle_update_program) backend->gl.delete_program(backend->particle_update_program);
    if (backend->particle_render_program) backend->gl.delete_program(backend->particle_render_program);
    if (backend->particle_quad_vao) backend->gl.delete_vertex_arrays(1, &backend->particle_quad_vao);
    if (backend->particle_quad_buffer) backend->gl.delete_buffers(1, &backend->particle_quad_buffer);
    free(backend);
}

static bool gles_renderer_set_viewport(void *ptr, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)x; (void)y;
    m3_gles *backend = (m3_gles *)ptr;
    if (!backend || w <= 0 || h <= 0 ||
        w > M3_MAX_VIEWPORT_DIMENSION || h > M3_MAX_VIEWPORT_DIMENSION ||
        (uint64_t)w * (uint64_t)h > (uint64_t)M3_MAX_VIEWPORT_PIXELS) return 0;
    backend->width = w;
    backend->height = h;
    return 1;
}

static gles_texture *gles_find_texture(m3_gles *backend, const m3_texture *source,
                                       MyxGLuint handle) {
    if (!backend) return NULL;
    for (gles_texture *texture = backend->textures; texture; texture = texture->next) {
        if ((source && texture->source == source) ||
            (handle && texture->handle == handle)) return texture;
    }
    return NULL;
}

static void *gles_texture_create_resource(void *ptr, const m3_texture *source) {
    m3_gles *backend = (m3_gles *)ptr;
    if (!backend || !source) return NULL;
    gles_texture *existing = gles_find_texture(backend, source, 0);
    if (existing) return (void *)(uintptr_t)existing->handle;

    uint32_t width = m3_texture_width(source), height = m3_texture_height(source);
    const uint8_t *pixels = m3_texture_pixels(source);
    m3_texture_format format = m3_texture_get_format(source);
    if (!pixels || !width || !height || width > (uint32_t)backend->max_texture_size ||
        height > (uint32_t)backend->max_texture_size ||
        (format != M3_TEXTURE_RGB8 && format != M3_TEXTURE_RGBA8)) return NULL;
    size_t channels = format == M3_TEXTURE_RGB8 ? 3 : 4;
    if ((size_t)width > SIZE_MAX / channels ||
        (size_t)height > SIZE_MAX / ((size_t)width * channels)) return NULL;

    gles_texture *texture = (gles_texture *)calloc(1, sizeof(gles_texture));
    if (!texture) return NULL;
    backend->gl.gen_textures(1, &texture->handle);
    if (!texture->handle) { free(texture); return NULL; }
    texture->source = source;
    texture->width = (int)width;
    texture->height = (int)height;
    texture->format = format;
    texture->filter = m3_texture_get_filter(source);
    texture->wrap = m3_texture_get_wrap(source);

    backend->gl.active_texture(MYX_GL_TEXTURE0);
    backend->gl.bind_texture(MYX_GL_TEXTURE_2D, texture->handle);
    backend->gl.pixel_storei(MYX_GL_UNPACK_ALIGNMENT, 1);
    backend->gl.tex_image_2d(MYX_GL_TEXTURE_2D, 0,
                             format == M3_TEXTURE_RGB8 ? MYX_GL_RGB8 : MYX_GL_RGBA8,
                             (MyxGLsizei)width, (MyxGLsizei)height, 0,
                             format == M3_TEXTURE_RGB8 ? MYX_GL_RGB : MYX_GL_RGBA,
                             MYX_GL_UNSIGNED_BYTE, pixels);
    MyxGLint filter = texture->filter == M3_TEXTURE_FILTER_LINEAR ? MYX_GL_LINEAR : MYX_GL_NEAREST;
    MyxGLint wrap = texture->wrap == M3_TEXTURE_WRAP_CLAMP ? MYX_GL_CLAMP_TO_EDGE : MYX_GL_REPEAT;
    backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_MIN_FILTER, filter);
    backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_MAG_FILTER, filter);
    backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_WRAP_S, wrap);
    backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_WRAP_T, wrap);
    if (backend->gl.get_error() != MYX_GL_NO_ERROR) {
        gles_delete_texture_gl(backend, texture);
        return NULL;
    }
    texture->next = backend->textures;
    backend->textures = texture;
    backend->current_texture = GLES_NONE;
    return (void *)(uintptr_t)texture->handle;
}

static int gles_texture_sync_resource(void *ptr, const m3_texture *source, void *handle) {
    m3_gles *backend = (m3_gles *)ptr;
    gles_texture *texture = gles_find_texture(backend, source, (MyxGLuint)(uintptr_t)handle);
    if (!backend || !texture || texture->source != source) return 0;
    m3_texture_filter filter = m3_texture_get_filter(source);
    m3_texture_wrap wrap = m3_texture_get_wrap(source);
    if (filter == texture->filter && wrap == texture->wrap) return 1;
    backend->gl.bind_texture(MYX_GL_TEXTURE_2D, texture->handle);
    MyxGLint gl_filter = filter == M3_TEXTURE_FILTER_LINEAR ? MYX_GL_LINEAR : MYX_GL_NEAREST;
    MyxGLint gl_wrap = wrap == M3_TEXTURE_WRAP_CLAMP ? MYX_GL_CLAMP_TO_EDGE : MYX_GL_REPEAT;
    backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_MIN_FILTER, gl_filter);
    backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_MAG_FILTER, gl_filter);
    backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_WRAP_S, gl_wrap);
    backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_WRAP_T, gl_wrap);
    texture->filter = filter;
    texture->wrap = wrap;
    backend->current_texture = GLES_NONE;
    return backend->gl.get_error() == MYX_GL_NO_ERROR;
}

static void gles_texture_destroy_resource(void *ptr, const m3_texture *source, void *handle) {
    m3_gles *backend = (m3_gles *)ptr;
    if (!backend) return;
    gles_texture *previous = NULL, *texture = backend->textures;
    while (texture) {
        if ((source && texture->source == source) ||
            (handle && texture->handle == (MyxGLuint)(uintptr_t)handle)) {
            if (previous) previous->next = texture->next;
            else backend->textures = texture->next;
            gles_delete_texture_gl(backend, texture);
            backend->current_texture = GLES_NONE;
            return;
        }
        previous = texture;
        texture = texture->next;
    }
}

static const MyxRendererTextureOps gles_texture_ops = {
    gles_texture_create_resource,
    gles_texture_sync_resource,
    gles_texture_destroy_resource
};

const MyxRendererTextureOps *m3_gles_texture_ops(void) { return &gles_texture_ops; }

static int gles_upload_attribute(m3_gles *backend, MyxGLuint buffer, const void *data,
                                 size_t bytes, MyxGLuint location, MyxGLint components) {
    if (bytes > (size_t)PTRDIFF_MAX) return 0;
    backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, buffer);
    backend->gl.buffer_data(MYX_GL_ARRAY_BUFFER, (MyxGLsizeiptr)bytes, data, MYX_GL_STATIC_DRAW);
    backend->gl.enable_vertex_attrib_array(location);
    backend->gl.vertex_attrib_pointer(location, components, MYX_GL_FLOAT, MYX_GL_FALSE, 0, NULL);
    return 1;
}

static m3_vec3 *gles_generate_normals(const m3_mesh *mesh, size_t vertex_count,
                                      size_t index_count) {
    m3_vec3 *normals = (m3_vec3 *)calloc(vertex_count, sizeof(m3_vec3));
    if (!normals) return NULL;
    const m3_vec3 *positions = m3_mesh_positions(mesh);
    const uint32_t *indices = m3_mesh_indices(mesh);
    for (size_t t = 0; t < index_count; t += 3) {
        uint32_t ia = indices[t], ib = indices[t + 1], ic = indices[t + 2];
        m3_vec3 edge1 = m3_vec3_sub(positions[ib], positions[ia]);
        m3_vec3 edge2 = m3_vec3_sub(positions[ic], positions[ia]);
        m3_vec3 face = m3_vec3_cross(edge1, edge2);
        normals[ia].x += face.x; normals[ia].y += face.y; normals[ia].z += face.z;
        normals[ib].x += face.x; normals[ib].y += face.y; normals[ib].z += face.z;
        normals[ic].x += face.x; normals[ic].y += face.y; normals[ic].z += face.z;
    }
    for (size_t i = 0; i < vertex_count; ++i) {
        if (!m3_vec3_normalize(normals[i], &normals[i])) normals[i] = M3_VEC3(0, 1, 0);
    }
    return normals;
}

static void *gles_create_geometry(void *ptr, const m3_mesh *mesh) {
    m3_gles *backend = (m3_gles *)ptr;
    if (!backend || !mesh) return NULL;
    size_t vertex_count = m3_mesh_vertex_count(mesh);
    size_t index_count = m3_mesh_index_count(mesh);
    if (!vertex_count || !index_count || index_count % 3 || index_count > INT_MAX ||
        vertex_count > SIZE_MAX / sizeof(m3_vec3) || index_count > SIZE_MAX / sizeof(uint32_t))
        return NULL;
    const m3_vec3 *positions = m3_mesh_positions(mesh);
    const uint32_t *indices = m3_mesh_indices(mesh);
    if (!positions || !indices) return NULL;
    for (size_t i = 0; i < index_count; ++i)
        if (indices[i] >= vertex_count) return NULL;

    const m3_vec3 *source_normals = m3_mesh_normals(mesh);
    m3_vec3 *generated_normals = source_normals ? NULL : gles_generate_normals(mesh, vertex_count, index_count);
    if (!source_normals && !generated_normals) return NULL;
    const m3_vec3 *normals = source_normals ? source_normals : generated_normals;
    /* All attribute uploads use signed GLsizeiptr sizes. Check the complete
     * byte counts before multiplying, not just the source allocation sizes. */
    if (vertex_count > (size_t)PTRDIFF_MAX / (3 * sizeof(float)) ||
        vertex_count > SIZE_MAX / (3 * sizeof(float)) ||
        vertex_count > SIZE_MAX / (2 * sizeof(float)) ||
        index_count > (size_t)PTRDIFF_MAX / sizeof(uint32_t)) {
        free(generated_normals);
        return NULL;
    }

    const float *source_colors = m3_mesh_colors(mesh);
    float *generated_colors = NULL;
    if (!source_colors) {
        generated_colors = (float *)malloc(vertex_count * 3 * sizeof(float));
        if (!generated_colors) { free(generated_normals); return NULL; }
        for (size_t i = 0; i < vertex_count * 3; ++i) generated_colors[i] = 1.0f;
    }
    const float *colors = source_colors ? source_colors : generated_colors;

    const float *source_uvs = m3_mesh_uvs(mesh);
    float *generated_uvs = NULL;
    if (!source_uvs) {
        generated_uvs = (float *)calloc(vertex_count * 2, sizeof(float));
        if (!generated_uvs) {
            free(generated_normals); free(generated_colors); return NULL;
        }
    }
    const float *uvs = source_uvs ? source_uvs : generated_uvs;

    const float *source_alphas = m3_mesh_alphas(mesh);
    float *generated_alphas = NULL;
    if (!source_alphas) {
        generated_alphas = (float *)malloc(vertex_count * sizeof(float));
        if (!generated_alphas) {
            free(generated_normals); free(generated_colors); free(generated_uvs); free(generated_alphas); return NULL;
        }
        for (size_t i = 0; i < vertex_count; ++i) generated_alphas[i] = 1.0f;
    }
    const float *alphas = source_alphas ? source_alphas : generated_alphas;

    gles_geometry *geometry = (gles_geometry *)calloc(1, sizeof(gles_geometry));
    if (!geometry) {
        free(generated_normals); free(generated_colors); free(generated_uvs); free(generated_alphas); return NULL;
    }
    geometry->index_count = (MyxGLsizei)index_count;
    geometry->has_uvs = source_uvs != NULL;
    int use_short = vertex_count <= 65536;
    geometry->index_type = use_short ? MYX_GL_UNSIGNED_SHORT : MYX_GL_UNSIGNED_INT;
    uint16_t *short_indices = NULL;
    const void *index_data = indices;
    if (use_short) {
        short_indices = (uint16_t *)malloc(index_count * sizeof(uint16_t));
        if (!short_indices) {
            free(geometry); free(generated_normals); free(generated_colors); free(generated_uvs); free(generated_alphas);
            return NULL;
        }
        for (size_t i = 0; i < index_count; ++i) short_indices[i] = (uint16_t)indices[i];
        index_data = short_indices;
    }

    backend->gl.gen_vertex_arrays(1, &geometry->vao);
    backend->gl.gen_buffers(6, geometry->buffers);
    if (!geometry->vao || !geometry->buffers[0] || !geometry->buffers[1] ||
        !geometry->buffers[2] || !geometry->buffers[3] || !geometry->buffers[4] || !geometry->buffers[5]) {
        free(short_indices); free(generated_normals); free(generated_colors); free(generated_uvs); free(generated_alphas);
        gles_delete_geometry_gl(backend, geometry);
        return NULL;
    }
    backend->gl.bind_vertex_array(geometry->vao);
    int uploads_ok =
        gles_upload_attribute(backend, geometry->buffers[0], positions, vertex_count * 3 * sizeof(m3_vec3), 0, 3) &&
        gles_upload_attribute(backend, geometry->buffers[1], normals, vertex_count * 3 * sizeof(m3_vec3), 1, 3) &&
        gles_upload_attribute(backend, geometry->buffers[2], colors, vertex_count * 3 * sizeof(float), 2, 3) &&
        gles_upload_attribute(backend, geometry->buffers[3], uvs, vertex_count * 2 * sizeof(float), 3, 2) &&
        gles_upload_attribute(backend, geometry->buffers[5], alphas, vertex_count * sizeof(float), 4, 1);
    if (!uploads_ok) {
        free(short_indices); free(generated_normals); free(generated_colors); free(generated_uvs); free(generated_alphas);
        gles_delete_geometry_gl(backend, geometry);
        return NULL;
    }
    backend->gl.bind_buffer(MYX_GL_ELEMENT_ARRAY_BUFFER, geometry->buffers[4]);
    backend->gl.buffer_data(MYX_GL_ELEMENT_ARRAY_BUFFER,
                            (MyxGLsizeiptr)(index_count * (use_short ? sizeof(uint16_t) : sizeof(uint32_t))),
                            index_data, MYX_GL_STATIC_DRAW);
    backend->gl.bind_vertex_array(0);
    backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, 0);
    backend->gl.bind_buffer(MYX_GL_ELEMENT_ARRAY_BUFFER, 0);

    free(short_indices);
    free(generated_normals);
    free(generated_colors);
    free(generated_uvs);
    free(generated_alphas);
    if (backend->gl.get_error() != MYX_GL_NO_ERROR) {
        gles_delete_geometry_gl(backend, geometry);
        return NULL;
    }
    geometry->next = backend->geometries;
    backend->geometries = geometry;
    backend->current_vao = GLES_NONE;
    return geometry;
}

static void gles_destroy_geometry(void *ptr, void *ptr_geometry) {
    m3_gles *backend = (m3_gles *)ptr;
    gles_geometry *geometry = (gles_geometry *)ptr_geometry;
    if (!backend || !geometry) return;
    gles_geometry *previous = NULL, *current = backend->geometries;
    while (current) {
        if (current == geometry) {
            if (previous) previous->next = current->next;
            else backend->geometries = current->next;
            gles_delete_geometry_gl(backend, current);
            backend->current_vao = GLES_NONE;
            return;
        }
        previous = current;
        current = current->next;
    }
}

static MyxGLuint gles_compile_shader(m3_gles *backend, MyxGLenum type, const char *source) {
    MyxGLuint shader = backend->gl.create_shader(type);
    if (!shader) return 0;
    const MyxGLchar *sources[1] = {source};
    backend->gl.shader_source(shader, 1, sources, NULL);
    backend->gl.compile_shader(shader);
    MyxGLint status = 0;
    backend->gl.get_shader_iv(shader, MYX_GL_COMPILE_STATUS, &status);
    if (status != MYX_GL_TRUE) {
        char message[1024] = {0};
        MyxGLsizei length = 0;
        backend->gl.get_shader_info_log(shader, (MyxGLsizei)sizeof(message), &length, message);
        if (length > 0 && (size_t)length < sizeof(message)) message[length] = 0;
        message[sizeof(message) - 1] = 0;
        gles_log(backend, message);
        backend->gl.delete_shader(shader);
        return 0;
    }
    return shader;
}

static MyxGLuint gles_link_program(m3_gles *backend, const char *vertex_source,
                                   const char *fragment_source) {
    MyxGLuint vertex = gles_compile_shader(backend, MYX_GL_VERTEX_SHADER, vertex_source);
    if (!vertex) return 0;
    MyxGLuint fragment = gles_compile_shader(backend, MYX_GL_FRAGMENT_SHADER, fragment_source);
    if (!fragment) { backend->gl.delete_shader(vertex); return 0; }
    MyxGLuint program = backend->gl.create_program();
    if (!program) {
        backend->gl.delete_shader(vertex); backend->gl.delete_shader(fragment); return 0;
    }
    backend->gl.attach_shader(program, vertex);
    backend->gl.attach_shader(program, fragment);
    backend->gl.link_program(program);
    backend->gl.delete_shader(vertex);
    backend->gl.delete_shader(fragment);
    MyxGLint status = 0;
    backend->gl.get_program_iv(program, MYX_GL_LINK_STATUS, &status);
    if (status != MYX_GL_TRUE) {
        char message[1024];
        MyxGLsizei length = 0;
        backend->gl.get_program_info_log(program, (MyxGLsizei)sizeof(message), &length, message);
        message[sizeof(message) - 1] = 0;
        gles_log(backend, message);
        backend->gl.delete_program(program);
        return 0;
    }
    return program;
}

static void gles_shader_uniforms(m3_gles *backend, gles_shader *shader) {
    MyxGLuint program = shader->program;
#define MYX_GL_UNIFORM(field, name) shader->uniforms.field = backend->gl.get_uniform_location(program, name)
    MYX_GL_UNIFORM(model, "uModel");
    MYX_GL_UNIFORM(view_proj, "uViewProj");
    MYX_GL_UNIFORM(normal_mat, "uNormalMat");
    MYX_GL_UNIFORM(diffuse, "uDiffuse");
    MYX_GL_UNIFORM(emissive, "uEmissive");
    MYX_GL_UNIFORM(ambient, "uAmbient");
    MYX_GL_UNIFORM(specular, "uSpecular");
    MYX_GL_UNIFORM(spec_strength, "uSpecStrength");
    MYX_GL_UNIFORM(shininess, "uShininess");
    MYX_GL_UNIFORM(camera_pos, "uCameraPos");
    MYX_GL_UNIFORM(directional_count, "uDirectionalCount");
    MYX_GL_UNIFORM(point_count, "uPointCount");
    MYX_GL_UNIFORM(texture, "uTexture");
    MYX_GL_UNIFORM(textured, "uTextured");
    MYX_GL_UNIFORM(opacity, "uOpacity");
    MYX_GL_UNIFORM(transparent, "uTransparent");
#undef MYX_GL_UNIFORM
    for (int i = 0; i < GLES_MAX_DIRECTIONAL_LIGHTS; ++i) {
        char name[64];
        snprintf(name, sizeof(name), "uDirectionalDirection[%d]", i);
        shader->uniforms.directional_direction[i] = backend->gl.get_uniform_location(program, name);
        snprintf(name, sizeof(name), "uDirectionalColor[%d]", i);
        shader->uniforms.directional_color[i] = backend->gl.get_uniform_location(program, name);
    }
    for (int i = 0; i < GLES_MAX_POINT_LIGHTS; ++i) {
        char name[64];
        snprintf(name, sizeof(name), "uPointPosition[%d]", i);
        shader->uniforms.point_position[i] = backend->gl.get_uniform_location(program, name);
        snprintf(name, sizeof(name), "uPointColor[%d]", i);
        shader->uniforms.point_color[i] = backend->gl.get_uniform_location(program, name);
        snprintf(name, sizeof(name), "uPointAttenuation[%d]", i);
        shader->uniforms.point_attenuation[i] = backend->gl.get_uniform_location(program, name);
    }
}

static void *gles_create_shader(void *ptr, m3_shading_mode mode) {
    m3_gles *backend = (m3_gles *)ptr;
    if (!backend || (mode != M3_SHADING_FLAT && mode != M3_SHADING_GOURAUD && mode != M3_SHADING_UNLIT)) return NULL;
    int slot = mode == M3_SHADING_FLAT ? 0 : (mode == M3_SHADING_GOURAUD ? 1 : 2);
    gles_shader *shader = &backend->shaders[slot];
    if (shader->references > 0) {
        ++shader->references;
        return shader;
    }

    char fragment[8192];
    int length = snprintf(fragment, sizeof(fragment),
                          "#version 300 es\n#define MYX_FLAT_MODE %d\n#define MYX_UNLIT_MODE %d\n%s",
                          slot == 0 ? 1 : 0, slot == 2 ? 1 : 0, gles_fragment_body);
    if (length < 0 || (size_t)length >= sizeof(fragment)) return NULL;
    MyxGLuint program = gles_link_program(backend, gles_vertex_source, fragment);
    if (!program) return NULL;
    memset(shader, 0, sizeof(*shader));
    shader->mode = mode;
    shader->program = program;
    shader->references = 1;
    gles_shader_uniforms(backend, shader);
    return shader;
}

static void gles_destroy_shader(void *ptr, void *ptr_shader) {
    m3_gles *backend = (m3_gles *)ptr;
    gles_shader *shader = (gles_shader *)ptr_shader;
    if (!backend || !shader) return;
    for (int i = 0; i < 3; ++i) {
        if (shader == &backend->shaders[i] && shader->references > 0) {
            if (--shader->references == 0) {
                backend->gl.delete_program(shader->program);
                memset(shader, 0, sizeof(*shader));
                backend->current_program = GLES_NONE;
            }
            return;
        }
    }
}

static void gles_delete_sky_faces(m3_gles *backend) {
    if (!backend) return;
    for (int i = 0; i < 6; ++i) {
        if (backend->sky_faces[i]) backend->gl.delete_textures(1, &backend->sky_faces[i]);
        backend->sky_faces[i] = 0;
        backend->sky_face_sources[i] = NULL;
        backend->sky_face_filters[i] = M3_TEXTURE_FILTER_NEAREST;
    }
    backend->sky_identity = 0;
}

static int gles_prepare_sky_faces(m3_gles *backend, const m3_skybox_desc *description) {
    if (!backend || !description) return 0;
    if (description->kind != M3_SKYBOX_CUBEMAP) {
        gles_delete_sky_faces(backend);
        return 1;
    }
    if (description->identity != backend->sky_identity) {
        gles_delete_sky_faces(backend);
        backend->sky_identity = description->identity;
    }

    uint32_t face_size = 0;
    for (int i = 0; i < 6; ++i) {
        const m3_texture *source = description->faces[i];
        if (!source || !m3_texture_pixels(source)) return 0;
        uint32_t w = m3_texture_width(source), h = m3_texture_height(source);
        m3_texture_format format = m3_texture_get_format(source);
        if (!w || w != h || w > (uint32_t)backend->max_texture_size ||
            (face_size && w != face_size) ||
            (format != M3_TEXTURE_RGB8 && format != M3_TEXTURE_RGBA8))
            return 0;
        face_size = w;
    }

    for (int i = 0; i < 6; ++i) {
        const m3_texture *source = description->faces[i];
        m3_texture_filter filter = m3_texture_get_filter(source);
        int upload = !backend->sky_faces[i] || backend->sky_face_sources[i] != source;
        if (upload && backend->sky_faces[i]) {
            backend->gl.delete_textures(1, &backend->sky_faces[i]);
            backend->sky_faces[i] = 0;
        }
        if (upload) {
            backend->gl.gen_textures(1, &backend->sky_faces[i]);
            if (!backend->sky_faces[i]) {
                gles_delete_sky_faces(backend);
                return 0;
            }
        }
        backend->gl.active_texture((MyxGLenum)(MYX_GL_TEXTURE0 + i));
        backend->gl.bind_texture(MYX_GL_TEXTURE_2D, backend->sky_faces[i]);
        if (upload) {
            uint32_t w = m3_texture_width(source), h = m3_texture_height(source);
            m3_texture_format format = m3_texture_get_format(source);
            backend->gl.pixel_storei(MYX_GL_UNPACK_ALIGNMENT, 1);
            backend->gl.tex_image_2d(MYX_GL_TEXTURE_2D, 0,
                                     format == M3_TEXTURE_RGB8 ? MYX_GL_RGB8 : MYX_GL_RGBA8,
                                     (MyxGLsizei)w, (MyxGLsizei)h, 0,
                                     format == M3_TEXTURE_RGB8 ? MYX_GL_RGB : MYX_GL_RGBA,
                                     MYX_GL_UNSIGNED_BYTE, m3_texture_pixels(source));
        }
        MyxGLint gl_filter = filter == M3_TEXTURE_FILTER_LINEAR ? MYX_GL_LINEAR : MYX_GL_NEAREST;
        backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_MIN_FILTER, gl_filter);
        backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_MAG_FILTER, gl_filter);
        /* m3_skybox_sample clamps face UVs independently of the texture's
         * material wrap mode, so cubemap faces always use clamp-to-edge. */
        backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_WRAP_S, MYX_GL_CLAMP_TO_EDGE);
        backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_WRAP_T, MYX_GL_CLAMP_TO_EDGE);
        backend->sky_face_sources[i] = source;
        backend->sky_face_filters[i] = filter;
        if (backend->gl.get_error() != MYX_GL_NO_ERROR) {
            gles_delete_sky_faces(backend);
            return 0;
        }
    }
    backend->gl.active_texture(MYX_GL_TEXTURE0);
    backend->current_texture = GLES_NONE;
    return 1;
}

static int gles_ensure_sky(m3_gles *backend) {
    if (!backend) return 0;
    if (backend->sky_state == 1) return 1;
    if (backend->sky_state == -1) return 0;
    backend->sky_state = -1;
    backend->sky_program = gles_link_program(backend, gles_sky_vertex_source,
                                              gles_sky_fragment_source);
    if (!backend->sky_program) return 0;
    MyxGLuint program = backend->sky_program;
    backend->sky_uniforms.inv_view = backend->gl.get_uniform_location(program, "uInvView");
    backend->sky_uniforms.proj_scale = backend->gl.get_uniform_location(program, "uProjScale");
    backend->sky_uniforms.rotation = backend->gl.get_uniform_location(program, "uSkyRotation");
    backend->sky_uniforms.kind = backend->gl.get_uniform_location(program, "uSkyKind");
    backend->sky_uniforms.color_a = backend->gl.get_uniform_location(program, "uColorA");
    backend->sky_uniforms.color_b = backend->gl.get_uniform_location(program, "uColorB");
    backend->sky_uniforms.use_faces = backend->gl.get_uniform_location(program, "uUseFaces");
    for (int i = 0; i < 6; ++i) {
        char name[32];
        snprintf(name, sizeof(name), "uFace%d", i);
        backend->sky_uniforms.faces[i] = backend->gl.get_uniform_location(program, name);
    }
    backend->gl.gen_vertex_arrays(1, &backend->sky_vao);
    backend->gl.gen_buffers(1, &backend->sky_buffer);
    if (!backend->sky_vao || !backend->sky_buffer) return 0;
    static const float vertices[6] = {-1.0f, -1.0f, 3.0f, -1.0f, -1.0f, 3.0f};
    backend->gl.bind_vertex_array(backend->sky_vao);
    backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, backend->sky_buffer);
    backend->gl.buffer_data(MYX_GL_ARRAY_BUFFER, sizeof(vertices), vertices, MYX_GL_STATIC_DRAW);
    backend->gl.enable_vertex_attrib_array(0);
    backend->gl.vertex_attrib_pointer(0, 2, MYX_GL_FLOAT, MYX_GL_FALSE, 0, NULL);
    backend->gl.bind_vertex_array(0);
    backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, 0);
    if (backend->gl.get_error() != MYX_GL_NO_ERROR) return 0;
    backend->sky_state = 1;
    backend->current_program = GLES_NONE;
    backend->current_vao = GLES_NONE;
    backend->current_texture = GLES_NONE;
    return 1;
}

static int gles_draw_sky(m3_gles *backend, const m3_frame *frame) {
    if (!backend || !frame || !frame->skybox || !gles_ensure_sky(backend)) return 0;
    m3_skybox_desc description;
    if (!m3_skybox_describe(frame->skybox, &description)) return 0;
    m3_mat4 inverse_view;
    float px = frame->proj.m[0], py = frame->proj.m[5];
    if (!m3_mat4_inverse(frame->view, &inverse_view) || !isfinite(px) || !isfinite(py) ||
        fabsf(px) <= 1e-12f || fabsf(py) <= 1e-12f ||
        !gles_prepare_sky_faces(backend, &description))
        return 0;

    m3_quat rotation = m3_skybox_rotation(frame->skybox);
    backend->gl.use_program(backend->sky_program);
    backend->gl.bind_vertex_array(backend->sky_vao);
    backend->gl.disable(MYX_GL_DEPTH_TEST);
    backend->gl.depth_mask(MYX_GL_FALSE);
    backend->gl.disable(MYX_GL_BLEND);
    backend->gl.disable(MYX_GL_CULL_FACE);
    backend->gl.uniform_matrix4fv(backend->sky_uniforms.inv_view, 1, MYX_GL_FALSE,
                                  inverse_view.m);
    backend->gl.uniform3f(backend->sky_uniforms.proj_scale, px, py, 0.0f);
    backend->gl.uniform4f(backend->sky_uniforms.rotation, rotation.x, rotation.y,
                          rotation.z, rotation.w);
    backend->gl.uniform1i(backend->sky_uniforms.kind, (MyxGLint)description.kind);
    backend->gl.uniform3f(backend->sky_uniforms.color_a, description.a.x,
                          description.a.y, description.a.z);
    backend->gl.uniform3f(backend->sky_uniforms.color_b, description.b.x,
                          description.b.y, description.b.z);
    backend->gl.uniform1i(backend->sky_uniforms.use_faces,
                          description.kind == M3_SKYBOX_CUBEMAP ? 1 : 0);
    for (int i = 0; i < 6; ++i)
        backend->gl.uniform1i(backend->sky_uniforms.faces[i], i);
    backend->gl.draw_arrays(MYX_GL_TRIANGLES, 0, 3);
    backend->gl.depth_mask(MYX_GL_TRUE);
    backend->gl.enable(MYX_GL_DEPTH_TEST);
    if (backend->gl.get_error() != MYX_GL_NO_ERROR) return 0;
    backend->current_program = GLES_NONE;
    backend->current_vao = GLES_NONE;
    backend->current_texture = GLES_NONE;
    return 1;
}

static void gles_begin_frame(void *ptr, const m3_frame *frame) {
    m3_gles *backend = (m3_gles *)ptr;
    if (!backend) return;
    backend->failed = 0;
    backend->current_program = GLES_NONE;
    backend->current_vao = GLES_NONE;
    backend->current_texture = GLES_NONE;
    if (!frame || backend->width <= 0 || backend->height <= 0) {
        backend->failed = 1;
        return;
    }
    backend->view_proj = m3_mat4_multiply(frame->proj, frame->view);
    backend->camera_pos = M3_VEC3(0.0f, 0.0f, 0.0f);
    {
        m3_mat4 inv_view;
        if (m3_mat4_inverse(frame->view, &inv_view))
            backend->camera_pos = m3_mat4_translation_of(inv_view);
    }
    backend->gl.bind_framebuffer(MYX_GL_FRAMEBUFFER, backend->framebuffer);
    backend->gl.viewport(0, 0, backend->width, backend->height);
    backend->gl.enable(MYX_GL_DEPTH_TEST);
    backend->gl.depth_func(MYX_GL_LESS);
    backend->gl.depth_mask(MYX_GL_TRUE);
    backend->gl.disable(MYX_GL_BLEND);
    backend->gl.disable(MYX_GL_CULL_FACE);
    backend->gl.clear_color(0.03f, 0.03f, 0.04f, 1.0f);
    backend->gl.clear(MYX_GL_COLOR_BUFFER_BIT | MYX_GL_DEPTH_BUFFER_BIT);
    backend->gl.active_texture(MYX_GL_TEXTURE0);
    if (frame->skybox) {
        if (!gles_draw_sky(backend, frame)) backend->failed = 1;
    } else {
        gles_delete_sky_faces(backend);
    }
}

static void gles_submit(void *ptr, const m3_frame *frame, const m3_draw_item *draw,
                        void *geometry_ptr, void *shader_ptr) {
    m3_gles *backend = (m3_gles *)ptr;
    gles_geometry *geometry = (gles_geometry *)geometry_ptr;
    gles_shader *shader = (gles_shader *)shader_ptr;
    if (!backend || backend->failed || !frame || !draw || !geometry || !shader ||
        !draw->material) {
        if (backend) backend->failed = 1;
        return;
    }

    const m3_texture *source = m3_material_texture(draw->material);
    gles_texture *texture = NULL;
    if (source && geometry->has_uvs) {
        texture = gles_find_texture(backend, source, 0);
        if (!texture) { backend->failed = 1; return; }
    }

    if (backend->current_program != shader->program) {
        backend->gl.use_program(shader->program);
        backend->current_program = shader->program;
    }
    if (backend->current_vao != geometry->vao) {
        backend->gl.bind_vertex_array(geometry->vao);
        backend->current_vao = geometry->vao;
    }

    m3_mat4 normal_matrix = m3_mat4_normal_matrix(draw->model);
    m3_vec3 diffuse = m3_material_diffuse(draw->material);
    m3_vec3 emissive = m3_material_emissive(draw->material);
    backend->gl.uniform_matrix4fv(shader->uniforms.model, 1, MYX_GL_FALSE, draw->model.m);
    backend->gl.uniform_matrix4fv(shader->uniforms.view_proj, 1, MYX_GL_FALSE, backend->view_proj.m);
    backend->gl.uniform_matrix4fv(shader->uniforms.normal_mat, 1, MYX_GL_FALSE, normal_matrix.m);
    backend->gl.uniform3f(shader->uniforms.diffuse, diffuse.x, diffuse.y, diffuse.z);
    backend->gl.uniform3f(shader->uniforms.emissive, emissive.x, emissive.y, emissive.z);
    backend->gl.uniform3f(shader->uniforms.ambient, frame->lights.ambient.x,
                          frame->lights.ambient.y, frame->lights.ambient.z);
    m3_vec3 specular_color = m3_material_specular(draw->material);
    backend->gl.uniform3f(shader->uniforms.specular, specular_color.x,
                          specular_color.y, specular_color.z);
    backend->gl.uniform1f(shader->uniforms.spec_strength,
                          m3_material_specular_strength(draw->material));
    backend->gl.uniform1f(shader->uniforms.shininess,
                          m3_material_shininess(draw->material));
    backend->gl.uniform3f(shader->uniforms.camera_pos, backend->camera_pos.x,
                          backend->camera_pos.y, backend->camera_pos.z);

    size_t directional_count = frame->lights.directional_count;
    size_t point_count = frame->lights.point_count;
    if (directional_count > GLES_MAX_DIRECTIONAL_LIGHTS) directional_count = GLES_MAX_DIRECTIONAL_LIGHTS;
    if (point_count > GLES_MAX_POINT_LIGHTS) point_count = GLES_MAX_POINT_LIGHTS;
    float directions[GLES_MAX_DIRECTIONAL_LIGHTS * 3] = {0};
    float directional_colors[GLES_MAX_DIRECTIONAL_LIGHTS * 3] = {0};
    float positions[GLES_MAX_POINT_LIGHTS * 3] = {0};
    float point_colors[GLES_MAX_POINT_LIGHTS * 3] = {0};
    float attenuation[GLES_MAX_POINT_LIGHTS * 3] = {0};
    for (size_t i = 0; i < directional_count; ++i) {
        directions[i * 3] = frame->lights.directional[i].direction.x;
        directions[i * 3 + 1] = frame->lights.directional[i].direction.y;
        directions[i * 3 + 2] = frame->lights.directional[i].direction.z;
        directional_colors[i * 3] = frame->lights.directional[i].color.x;
        directional_colors[i * 3 + 1] = frame->lights.directional[i].color.y;
        directional_colors[i * 3 + 2] = frame->lights.directional[i].color.z;
    }
    for (size_t i = 0; i < point_count; ++i) {
        const m3_point_light *light = &frame->lights.point[i];
        positions[i * 3] = light->position.x;
        positions[i * 3 + 1] = light->position.y;
        positions[i * 3 + 2] = light->position.z;
        point_colors[i * 3] = light->color.x;
        point_colors[i * 3 + 1] = light->color.y;
        point_colors[i * 3 + 2] = light->color.z;
        attenuation[i * 3] = light->constant_attenuation;
        attenuation[i * 3 + 1] = light->linear_attenuation;
        attenuation[i * 3 + 2] = light->quadratic_attenuation;
    }
    backend->gl.uniform1i(shader->uniforms.directional_count, (MyxGLint)directional_count);
    backend->gl.uniform1i(shader->uniforms.point_count, (MyxGLint)point_count);
    backend->gl.uniform3fv(shader->uniforms.directional_direction[0], (MyxGLsizei)directional_count, directions);
    backend->gl.uniform3fv(shader->uniforms.directional_color[0], (MyxGLsizei)directional_count, directional_colors);
    backend->gl.uniform3fv(shader->uniforms.point_position[0], (MyxGLsizei)point_count, positions);
    backend->gl.uniform3fv(shader->uniforms.point_color[0], (MyxGLsizei)point_count, point_colors);
    backend->gl.uniform3fv(shader->uniforms.point_attenuation[0], (MyxGLsizei)point_count, attenuation);

    MyxGLuint handle = texture ? texture->handle : 0;
    if (backend->current_texture != handle) {
        backend->gl.bind_texture(MYX_GL_TEXTURE_2D, handle);
        backend->current_texture = handle;
    }
    backend->gl.uniform1i(shader->uniforms.texture, 0);
    backend->gl.uniform1i(shader->uniforms.textured, texture ? 1 : 0);
    backend->gl.uniform1f(shader->uniforms.opacity, m3_material_opacity(draw->material));
    int transparent = m3_material_blend_mode(draw->material) == M3_BLEND_ALPHA;
    backend->gl.uniform1i(shader->uniforms.transparent, transparent);
    if (transparent) {
        backend->gl.enable(MYX_GL_BLEND);
        backend->gl.blend_func(MYX_GL_SRC_ALPHA, MYX_GL_ONE_MINUS_SRC_ALPHA);
        backend->gl.depth_mask(MYX_GL_FALSE);
    } else {
        backend->gl.disable(MYX_GL_BLEND);
        backend->gl.depth_mask(MYX_GL_TRUE);
    }
    backend->gl.draw_elements(MYX_GL_TRIANGLES, geometry->index_count, geometry->index_type, NULL);
    if (transparent) backend->gl.depth_mask(MYX_GL_TRUE);
}

static void gles_end_frame(void *ptr, const m3_frame *frame) {
    (void)frame;
    m3_gles *backend = (m3_gles *)ptr;
    if (!backend) return;
    if (backend->gl.get_error() != MYX_GL_NO_ERROR) backend->failed = 1;
    backend->current_program = GLES_NONE;
    backend->current_vao = GLES_NONE;
    backend->current_texture = GLES_NONE;
}

int m3_gles_frame_ok(const m3_gles *backend) { return backend && !backend->failed; }

int m3_gles_read_rgba(m3_gles *backend, uint8_t *out_rgba, int width, int height) {
    if (!backend || !out_rgba || width <= 0 || height <= 0 ||
        width != backend->width || height != backend->height) return 0;
    size_t row_bytes = (size_t)width * 4;
    if ((size_t)height > SIZE_MAX / row_bytes) return 0;
    uint8_t *temporary = (uint8_t *)malloc(row_bytes * (size_t)height);
    if (!temporary) return 0;
    backend->gl.bind_framebuffer(MYX_GL_FRAMEBUFFER, backend->framebuffer);
    backend->gl.pixel_storei(MYX_GL_PACK_ALIGNMENT, 1);
    backend->gl.read_pixels(0, 0, width, height, MYX_GL_RGBA, MYX_GL_UNSIGNED_BYTE, temporary);
    if (backend->gl.get_error() != MYX_GL_NO_ERROR) {
        backend->failed = 1;
        free(temporary);
        return 0;
    }
    for (int y = 0; y < height; ++y)
        memcpy(out_rgba + (size_t)y * row_bytes,
               temporary + (size_t)(height - 1 - y) * row_bytes, row_bytes);
    free(temporary);
    backend->current_program = GLES_NONE;
    backend->current_vao = GLES_NONE;
    backend->current_texture = GLES_NONE;
    return 1;
}

static int gles_ensure_overlay(m3_gles *backend) {
    if (backend->overlay_state == 1) return 1;
    if (backend->overlay_state == -1) return 0;
    backend->overlay_state = -1;
    backend->overlay_program = gles_link_program(backend, gles_overlay_vertex_source,
                                                  gles_overlay_fragment_source);
    if (!backend->overlay_program) return 0;
    backend->overlay_texture_uniform = backend->gl.get_uniform_location(backend->overlay_program, "uTexture");
    backend->gl.gen_vertex_arrays(1, &backend->overlay_vao);
    backend->gl.gen_buffers(1, &backend->overlay_buffer);
    backend->gl.gen_textures(1, &backend->overlay_texture);
    if (!backend->overlay_vao || !backend->overlay_buffer || !backend->overlay_texture) return 0;
    static const float vertices[6] = {-1.0f, -1.0f, 3.0f, -1.0f, -1.0f, 3.0f};
    backend->gl.bind_vertex_array(backend->overlay_vao);
    backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, backend->overlay_buffer);
    backend->gl.buffer_data(MYX_GL_ARRAY_BUFFER, sizeof(vertices), vertices, MYX_GL_STATIC_DRAW);
    backend->gl.enable_vertex_attrib_array(0);
    backend->gl.vertex_attrib_pointer(0, 2, MYX_GL_FLOAT, MYX_GL_FALSE, 0, NULL);
    backend->gl.bind_vertex_array(0);
    backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, 0);
    backend->gl.bind_texture(MYX_GL_TEXTURE_2D, backend->overlay_texture);
    backend->gl.pixel_storei(MYX_GL_UNPACK_ALIGNMENT, 1);
    backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_MIN_FILTER, MYX_GL_NEAREST);
    backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_MAG_FILTER, MYX_GL_NEAREST);
    backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_WRAP_S, MYX_GL_CLAMP_TO_EDGE);
    backend->gl.tex_parameteri(MYX_GL_TEXTURE_2D, MYX_GL_TEXTURE_WRAP_T, MYX_GL_CLAMP_TO_EDGE);
    if (backend->gl.get_error() != MYX_GL_NO_ERROR) return 0;
    backend->overlay_state = 1;
    backend->current_program = GLES_NONE;
    backend->current_vao = GLES_NONE;
    backend->current_texture = GLES_NONE;
    return 1;
}

int m3_gles_present_rgba(m3_gles *backend, const uint8_t *rgba, int width, int height) {
    if (!backend || !rgba || width <= 0 || height <= 0 ||
        width != backend->width || height != backend->height || !gles_ensure_overlay(backend))
        return 0;
    backend->gl.bind_framebuffer(MYX_GL_FRAMEBUFFER, backend->framebuffer);
    backend->gl.viewport(0, 0, width, height);
    backend->gl.disable(MYX_GL_DEPTH_TEST);
    backend->gl.disable(MYX_GL_BLEND);
    backend->gl.disable(MYX_GL_CULL_FACE);
    backend->gl.depth_mask(MYX_GL_FALSE);
    backend->gl.active_texture(MYX_GL_TEXTURE0);
    backend->gl.bind_texture(MYX_GL_TEXTURE_2D, backend->overlay_texture);
    backend->gl.pixel_storei(MYX_GL_UNPACK_ALIGNMENT, 1);
    backend->gl.tex_image_2d(MYX_GL_TEXTURE_2D, 0, MYX_GL_RGBA8, width, height, 0,
                             MYX_GL_RGBA, MYX_GL_UNSIGNED_BYTE, rgba);
    if (backend->current_program != backend->overlay_program) {
        backend->gl.use_program(backend->overlay_program);
        backend->current_program = backend->overlay_program;
    }
    if (backend->current_vao != backend->overlay_vao) {
        backend->gl.bind_vertex_array(backend->overlay_vao);
        backend->current_vao = backend->overlay_vao;
    }
    backend->gl.uniform1i(backend->overlay_texture_uniform, 0);
    backend->gl.draw_arrays(MYX_GL_TRIANGLES, 0, 3);
    backend->gl.depth_mask(MYX_GL_TRUE);
    if (backend->gl.get_error() != MYX_GL_NO_ERROR) {
        backend->failed = 1;
        return 0;
    }
    backend->current_program = GLES_NONE;
    backend->current_vao = GLES_NONE;
    backend->current_texture = GLES_NONE;
    return 1;
}

/* ------------------------------------------------------------------ */
/* GPU particles: transform-feedback simulation + instanced billboards */
/* ------------------------------------------------------------------ */

/* One particle record, interleaved (20 floats / 80 bytes):
 *   pos.xyz(0) vel.xyz(3) age(6) lifetime(7) sizeB(8) sizeE(9)
 *   rot(10) angVel(11) colorB.rgba(12) colorE.rgba(16)
 * The update vertex shader runs once per particle (POINTS) and captures the
 * next state into the ping-pong buffer; the render vertex shader expands
 * each record into a camera-facing quad via instanced drawing. Spawning
 * uses a rotating cursor window: dead particles inside the window of
 * `spawn_count` slots starting at the cursor respawn (hash-randomized from
 * id+frame seed). Emission counts therefore never exceed the CPU-side
 * budget, though a slot in the window may already be alive on the GPU side
 * in which case that spawn is skipped (documented approximation). */
#define GLES_PARTICLE_STRIDE_FLOATS 20
#define GLES_PARTICLE_MAX_CAPACITY 65536u

typedef struct gles_particle_emitter {
    MyxGLuint buffers[2];
    MyxGLuint update_vaos[2];
    MyxGLuint render_vaos[2];
    MyxGLuint tf_object;
    int cur; /* current (source) buffer index */
    uint32_t capacity;
    uint32_t spawn_cursor;
    MyxGpuParticleDesc desc;
    struct gles_particle_emitter *next;
} gles_particle_emitter;

static const char gles_particle_update_vertex[] =
    "#version 300 es\n"
    "layout(location=0) in vec3 aPos;\n"
    "layout(location=1) in vec3 aVel;\n"
    "layout(location=2) in vec4 aMisc;\n"
    "layout(location=3) in vec2 aRot;\n"
    "layout(location=4) in vec4 aColorB;\n"
    "layout(location=5) in vec4 aColorE;\n"
    "uniform float uDt;\n"
    "uniform vec3 uAccel;\n"
    "uniform float uDamping;\n"
    "uniform float uSpawnCursor;\n"
    "uniform float uSpawnCount;\n"
    "uniform float uFrameSeed;\n"
    "uniform float uCapacity;\n"
    "uniform vec3 uOrigin;\n"
    "uniform mat4 uBasis;\n"
    "uniform float uLifeMin, uLifeMax;\n"
    "uniform vec3 uVelBase, uVelSpread, uPosSpread;\n"
    "uniform float uSizeBMin, uSizeBMax, uSizeEMin, uSizeEMax;\n"
    "uniform float uRotMin, uRotMax, uAngMin, uAngMax;\n"
    "uniform vec4 uColorBMin, uColorBMax, uColorEMin, uColorEMax;\n"
    "out vec3 vPos;\n"
    "out vec3 vVel;\n"
    "out vec4 vMisc;\n"
    "out vec2 vRot;\n"
    "out vec4 vColorB;\n"
    "out vec4 vColorE;\n"
    "float hash(float n) { return fract(sin(n) * 43758.5453123); }\n"
    "float rnd(float id, float salt) { return hash(id * 12.9898 + salt * 78.233 + uFrameSeed); }\n"
    "void main() {\n"
    "  float id = float(gl_VertexID);\n"
    "  float age = aMisc.x;\n"
    "  float life = aMisc.y;\n"
    "  bool dead = life <= 0.0 || age >= life;\n"
    "  float rel = mod(id - uSpawnCursor, uCapacity);\n"
    "  if (dead && rel < uSpawnCount) {\n"
    "    vec3 lp = vec3(mix(-uPosSpread.x, uPosSpread.x, rnd(id, 1.0)),\n"
    "                 mix(-uPosSpread.y, uPosSpread.y, rnd(id, 2.0)),\n"
    "                 mix(-uPosSpread.z, uPosSpread.z, rnd(id, 3.0)));\n"
    "    vec3 lv = uVelBase + vec3(mix(-uVelSpread.x, uVelSpread.x, rnd(id, 4.0)),\n"
    "                              mix(-uVelSpread.y, uVelSpread.y, rnd(id, 5.0)),\n"
    "                              mix(-uVelSpread.z, uVelSpread.z, rnd(id, 6.0)));\n"
    "    vPos = uOrigin + (uBasis * vec4(lp, 0.0)).xyz;\n"
    "    vVel = (uBasis * vec4(lv, 0.0)).xyz;\n"
    "    vMisc = vec4(0.0,\n"
    "      mix(uLifeMin, uLifeMax, rnd(id, 7.0)),\n"
    "      mix(uSizeBMin, uSizeBMax, rnd(id, 8.0)),\n"
    "      mix(uSizeEMin, uSizeEMax, rnd(id, 9.0)));\n"
    "    vRot = vec2(mix(uRotMin, uRotMax, rnd(id, 10.0)),\n"
    "                mix(uAngMin, uAngMax, rnd(id, 11.0)));\n"
    "    vColorB = mix(uColorBMin, uColorBMax, vec4(rnd(id,12.0), rnd(id,13.0), rnd(id,14.0), rnd(id,15.0)));\n"
    "    vColorE = mix(uColorEMin, uColorEMax, vec4(rnd(id,16.0), rnd(id,17.0), rnd(id,18.0), rnd(id,19.0)));\n"
    "  } else {\n"
    "    float newAge = age + uDt;\n"
    "    vec3 vel = aVel + uAccel * uDt;\n"
    "    vel *= 1.0 / (1.0 + uDamping * uDt);\n"
    "    vec3 pos = aPos;\n"
    "    if (!dead) pos += vel * uDt;\n"
    "    vPos = pos;\n"
    "    vVel = dead ? vec3(0.0) : vel;\n"
    "    vMisc = vec4(newAge, life, aMisc.z, aMisc.w);\n"
    "    vRot = vec2(aRot.x + aRot.y * uDt, aRot.y);\n"
    "    vColorB = aColorB;\n"
    "    vColorE = aColorE;\n"
    "  }\n"
    "  gl_Position = vec4(0.0, 0.0, -2.0, 1.0);\n"
    "}\n";

static const char gles_particle_discard_fragment[] =
    "#version 300 es\n"
    "precision mediump float;\n"
    "out vec4 outColor;\n"
    "void main() { outColor = vec4(0.0); }\n";

static const char gles_particle_render_vertex[] =
    "#version 300 es\n"
    "layout(location=0) in vec2 aCorner;\n"
    "layout(location=1) in vec3 aPos;\n"
    "layout(location=2) in vec4 aMisc;\n"
    "layout(location=3) in vec2 aRot;\n"
    "layout(location=4) in vec4 aColorB;\n"
    "layout(location=5) in vec4 aColorE;\n"
    "uniform mat4 uViewProj;\n"
    "uniform mat4 uModel;\n"
    "uniform vec3 uCamRight;\n"
    "uniform vec3 uCamUp;\n"
    "out vec2 vUV;\n"
    "out vec4 vColor;\n"
    "void main() {\n"
    "  float age = aMisc.x;\n"
    "  float life = aMisc.y;\n"
    "  float t = life > 0.0 ? clamp(age / life, 0.0, 1.0) : 1.0;\n"
    "  float size = mix(aMisc.z, aMisc.w, t) * 0.5;\n"
    "  float cs = cos(aRot.x);\n"
    "  float sn = sin(aRot.x);\n"
    "  vec2 corner = aCorner * size;\n"
    "  vec2 rotated = vec2(corner.x * cs - corner.y * sn, corner.x * sn + corner.y * cs);\n"
    "  vec3 center = (uModel * vec4(aPos, 1.0)).xyz;\n"
    "  vec3 world = center + uCamRight * rotated.x + uCamUp * rotated.y;\n"
    "  gl_Position = uViewProj * vec4(world, 1.0);\n"
    "  vUV = aCorner * 0.5 + 0.5;\n"
    "  float alive = (life > 0.0 && age < life) ? 1.0 : 0.0;\n"
    "  vColor = mix(aColorB, aColorE, t) * vec4(1.0, 1.0, 1.0, alive);\n"
    "}\n";

static const char gles_particle_render_fragment[] =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vUV;\n"
    "in vec4 vColor;\n"
    "uniform sampler2D uTexture;\n"
    "uniform int uTextured;\n"
    "out vec4 outColor;\n"
    "void main() {\n"
    "  vec4 color = vColor;\n"
    "  if (uTextured != 0) color *= texture(uTexture, vUV);\n"
    "  outColor = vec4(clamp(color.rgb, 0.0, 1.0), clamp(color.a, 0.0, 1.0));\n"
    "}\n";

static void gles_delete_particle_emitter_gl(m3_gles *backend, gles_particle_emitter *e) {
    if (!backend || !e) return;
    if (e->update_vaos[0]) backend->gl.delete_vertex_arrays(2, e->update_vaos);
    if (e->render_vaos[0]) backend->gl.delete_vertex_arrays(2, e->render_vaos);
    if (e->buffers[0]) backend->gl.delete_buffers(2, e->buffers);
    if (e->tf_object) backend->gl.delete_transform_feedbacks(1, &e->tf_object);
    free(e);
}

static void gles_destroy_all_particle_emitters(m3_gles *backend) {
    if (!backend) return;
    gles_particle_emitter *e = (gles_particle_emitter *)backend->particle_emitters;
    while (e) {
        gles_particle_emitter *next = e->next;
        gles_delete_particle_emitter_gl(backend, e);
        e = next;
    }
    backend->particle_emitters = NULL;
}

static MyxGLuint gles_link_program_tf(m3_gles *backend, const char *vertex_source,
                                      const char *fragment_source,
                                      const char *const *varyings, MyxGLsizei varying_count) {
    MyxGLuint vertex = gles_compile_shader(backend, MYX_GL_VERTEX_SHADER, vertex_source);
    if (!vertex) return 0;
    MyxGLuint fragment = gles_compile_shader(backend, MYX_GL_FRAGMENT_SHADER, fragment_source);
    if (!fragment) { backend->gl.delete_shader(vertex); return 0; }
    MyxGLuint program = backend->gl.create_program();
    if (!program) {
        backend->gl.delete_shader(vertex); backend->gl.delete_shader(fragment); return 0;
    }
    backend->gl.attach_shader(program, vertex);
    backend->gl.attach_shader(program, fragment);
    if (varyings && varying_count > 0)
        backend->gl.transform_feedback_varyings(program, varying_count, varyings,
                                                MYX_GL_INTERLEAVED_ATTRIBS);
    backend->gl.link_program(program);
    backend->gl.delete_shader(vertex);
    backend->gl.delete_shader(fragment);
    MyxGLint status = 0;
    backend->gl.get_program_iv(program, MYX_GL_LINK_STATUS, &status);
    if (status != MYX_GL_TRUE) {
        char message[1024];
        MyxGLsizei length = 0;
        backend->gl.get_program_info_log(program, (MyxGLsizei)sizeof(message), &length, message);
        message[sizeof(message) - 1] = 0;
        gles_log(backend, message);
        backend->gl.delete_program(program);
        return 0;
    }
    return program;
}

static int gles_ensure_particle_programs(m3_gles *backend) {
    if (!backend || !m3_gles_functions_support_transform_feedback(&backend->gl)) return 0;
    if (backend->particle_program_state == 1) return 1;
    if (backend->particle_program_state == -1) return 0;
    backend->particle_program_state = -1;
    static const char *const varyings[] = {"vPos", "vVel", "vMisc", "vRot", "vColorB", "vColorE"};
    backend->particle_update_program = gles_link_program_tf(
        backend, gles_particle_update_vertex, gles_particle_discard_fragment,
        varyings, 6);
    if (!backend->particle_update_program) return 0;
    backend->particle_render_program = gles_link_program(
        backend, gles_particle_render_vertex, gles_particle_render_fragment);
    if (!backend->particle_render_program) return 0;
    backend->gl.gen_vertex_arrays(1, &backend->particle_quad_vao);
    backend->gl.gen_buffers(1, &backend->particle_quad_buffer);
    if (!backend->particle_quad_vao || !backend->particle_quad_buffer) return 0;
    static const float corners[12] = {
        -1.0f, -1.0f, 1.0f, -1.0f, 1.0f, 1.0f,
        -1.0f, -1.0f, 1.0f, 1.0f, -1.0f, 1.0f
    };
    backend->gl.bind_vertex_array(backend->particle_quad_vao);
    backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, backend->particle_quad_buffer);
    backend->gl.buffer_data(MYX_GL_ARRAY_BUFFER, sizeof(corners), corners, MYX_GL_STATIC_DRAW);
    backend->gl.enable_vertex_attrib_array(0);
    backend->gl.vertex_attrib_pointer(0, 2, MYX_GL_FLOAT, MYX_GL_FALSE, 0, NULL);
    backend->gl.bind_vertex_array(0);
    backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, 0);
    if (backend->gl.get_error() != MYX_GL_NO_ERROR) return 0;

    MyxGLuint up = backend->particle_update_program;
    backend->particle_update_uniforms.dt = backend->gl.get_uniform_location(up, "uDt");
    backend->particle_update_uniforms.accel = backend->gl.get_uniform_location(up, "uAccel");
    backend->particle_update_uniforms.damping = backend->gl.get_uniform_location(up, "uDamping");
    backend->particle_update_uniforms.spawn_cursor = backend->gl.get_uniform_location(up, "uSpawnCursor");
    backend->particle_update_uniforms.spawn_count = backend->gl.get_uniform_location(up, "uSpawnCount");
    backend->particle_update_uniforms.frame_seed = backend->gl.get_uniform_location(up, "uFrameSeed");
    backend->particle_update_uniforms.capacity = backend->gl.get_uniform_location(up, "uCapacity");
    backend->particle_update_uniforms.origin = backend->gl.get_uniform_location(up, "uOrigin");
    backend->particle_update_uniforms.basis = backend->gl.get_uniform_location(up, "uBasis");
    backend->particle_update_uniforms.life_min = backend->gl.get_uniform_location(up, "uLifeMin");
    backend->particle_update_uniforms.life_max = backend->gl.get_uniform_location(up, "uLifeMax");
    backend->particle_update_uniforms.vel_base = backend->gl.get_uniform_location(up, "uVelBase");
    backend->particle_update_uniforms.vel_spread = backend->gl.get_uniform_location(up, "uVelSpread");
    backend->particle_update_uniforms.pos_spread = backend->gl.get_uniform_location(up, "uPosSpread");
    backend->particle_update_uniforms.size_b_min = backend->gl.get_uniform_location(up, "uSizeBMin");
    backend->particle_update_uniforms.size_b_max = backend->gl.get_uniform_location(up, "uSizeBMax");
    backend->particle_update_uniforms.size_e_min = backend->gl.get_uniform_location(up, "uSizeEMin");
    backend->particle_update_uniforms.size_e_max = backend->gl.get_uniform_location(up, "uSizeEMax");
    backend->particle_update_uniforms.rot_min = backend->gl.get_uniform_location(up, "uRotMin");
    backend->particle_update_uniforms.rot_max = backend->gl.get_uniform_location(up, "uRotMax");
    backend->particle_update_uniforms.ang_min = backend->gl.get_uniform_location(up, "uAngMin");
    backend->particle_update_uniforms.ang_max = backend->gl.get_uniform_location(up, "uAngMax");
    backend->particle_update_uniforms.color_b_min = backend->gl.get_uniform_location(up, "uColorBMin");
    backend->particle_update_uniforms.color_b_max = backend->gl.get_uniform_location(up, "uColorBMax");
    backend->particle_update_uniforms.color_e_min = backend->gl.get_uniform_location(up, "uColorEMin");
    backend->particle_update_uniforms.color_e_max = backend->gl.get_uniform_location(up, "uColorEMax");
    MyxGLuint rp = backend->particle_render_program;
    backend->particle_render_uniforms.view_proj = backend->gl.get_uniform_location(rp, "uViewProj");
    backend->particle_render_uniforms.model = backend->gl.get_uniform_location(rp, "uModel");
    backend->particle_render_uniforms.cam_right = backend->gl.get_uniform_location(rp, "uCamRight");
    backend->particle_render_uniforms.cam_up = backend->gl.get_uniform_location(rp, "uCamUp");
    backend->particle_render_uniforms.texture = backend->gl.get_uniform_location(rp, "uTexture");
    backend->particle_render_uniforms.textured = backend->gl.get_uniform_location(rp, "uTextured");
    backend->particle_program_state = 1;
    backend->current_program = GLES_NONE;
    backend->current_vao = GLES_NONE;
    backend->current_texture = GLES_NONE;
    return 1;
}

static void *gles_particle_create(void *ptr, void *user, const MyxGpuParticleDesc *desc) {
    (void)user;
    m3_gles *backend = (m3_gles *)ptr;
    if (!backend || !desc || !desc->capacity || desc->capacity > GLES_PARTICLE_MAX_CAPACITY ||
        !(desc->lifetime_max > 0.0f) || !gles_ensure_particle_programs(backend))
        return NULL;
    /* Local-space emitters simulate in emitter space; world-space emitters
     * spawn through the pose basis passed per update. Both share the shader. */
    gles_particle_emitter *e = (gles_particle_emitter *)calloc(1, sizeof(*e));
    if (!e) return NULL;
    e->desc = *desc;
    e->capacity = desc->capacity;
    e->cur = 0;
    const size_t bytes = (size_t)e->capacity * GLES_PARTICLE_STRIDE_FLOATS * sizeof(float);
    float *initial = (float *)calloc((size_t)e->capacity, GLES_PARTICLE_STRIDE_FLOATS * sizeof(float));
    if (!initial) { free(e); return NULL; }
    backend->gl.gen_buffers(2, e->buffers);
    backend->gl.gen_vertex_arrays(2, e->update_vaos);
    backend->gl.gen_vertex_arrays(2, e->render_vaos);
    backend->gl.gen_transform_feedbacks(1, &e->tf_object);
    if (!e->buffers[0] || !e->buffers[1] || !e->update_vaos[0] || !e->render_vaos[0] || !e->tf_object) {
        free(initial);
        gles_delete_particle_emitter_gl(backend, e);
        return NULL;
    }
    for (int i = 0; i < 2; ++i) {
        backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, e->buffers[i]);
        backend->gl.buffer_data(MYX_GL_ARRAY_BUFFER, (MyxGLsizeiptr)bytes, initial, MYX_GL_DYNAMIC_DRAW);
    }
    free(initial);
    static const struct { MyxGLuint loc; MyxGLint size; size_t offset; } attribs[5] = {
        {1, 3, 0}, {2, 4, 6 * sizeof(float)}, {3, 2, 10 * sizeof(float)},
        {4, 4, 12 * sizeof(float)}, {5, 4, 16 * sizeof(float)}
    };
    for (int i = 0; i < 2; ++i) {
        /* update VAO: per-particle attribs from this buffer (velocity at 1). */
        backend->gl.bind_vertex_array(e->update_vaos[i]);
        backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, e->buffers[i]);
        backend->gl.enable_vertex_attrib_array(0);
        backend->gl.vertex_attrib_pointer(0, 3, MYX_GL_FLOAT, MYX_GL_FALSE,
                                          (MyxGLsizei)(GLES_PARTICLE_STRIDE_FLOATS * sizeof(float)), NULL);
        backend->gl.enable_vertex_attrib_array(1);
        backend->gl.vertex_attrib_pointer(1, 3, MYX_GL_FLOAT, MYX_GL_FALSE,
                                          (MyxGLsizei)(GLES_PARTICLE_STRIDE_FLOATS * sizeof(float)),
                                          (const void *)(3 * sizeof(float)));
        for (int a = 1; a < 5; ++a) {
            backend->gl.enable_vertex_attrib_array(attribs[a].loc);
            backend->gl.vertex_attrib_pointer(attribs[a].loc, attribs[a].size, MYX_GL_FLOAT,
                                              MYX_GL_FALSE,
                                              (MyxGLsizei)(GLES_PARTICLE_STRIDE_FLOATS * sizeof(float)),
                                              (const void *)attribs[a].offset);
        }
        /* render VAO: quad corner (shared) + instanced state attribs. */
        backend->gl.bind_vertex_array(e->render_vaos[i]);
        backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, backend->particle_quad_buffer);
        backend->gl.enable_vertex_attrib_array(0);
        backend->gl.vertex_attrib_pointer(0, 2, MYX_GL_FLOAT, MYX_GL_FALSE, 0, NULL);
        backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, e->buffers[i]);
        for (int a = 0; a < 5; ++a) {
            backend->gl.enable_vertex_attrib_array(attribs[a].loc);
            backend->gl.vertex_attrib_pointer(attribs[a].loc, attribs[a].size, MYX_GL_FLOAT,
                                              MYX_GL_FALSE,
                                              (MyxGLsizei)(GLES_PARTICLE_STRIDE_FLOATS * sizeof(float)),
                                              (const void *)attribs[a].offset);
            backend->gl.vertex_attrib_divisor(attribs[a].loc, 1);
        }
    }
    backend->gl.bind_vertex_array(0);
    backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, 0);
    if (backend->gl.get_error() != MYX_GL_NO_ERROR) {
        gles_delete_particle_emitter_gl(backend, e);
        return NULL;
    }
    e->next = (gles_particle_emitter *)backend->particle_emitters;
    backend->particle_emitters = e;
    backend->current_vao = GLES_NONE;
    return e;
}

static void gles_particle_destroy(void *ptr, void *user, void *handle) {
    (void)user;
    m3_gles *backend = (m3_gles *)ptr;
    gles_particle_emitter *e = (gles_particle_emitter *)handle;
    if (!backend || !e) return;
    gles_particle_emitter **link = (gles_particle_emitter **)&backend->particle_emitters;
    while (*link) {
        if (*link == e) { *link = e->next; break; }
        link = &(*link)->next;
    }
    gles_delete_particle_emitter_gl(backend, e);
    backend->current_vao = GLES_NONE;
}

static int gles_particle_update(void *ptr, void *user, void *handle, float dt,
                                uint32_t spawn_count, uint32_t frame_seed,
                                const float origin[3], const float basis[16]) {
    (void)user;
    m3_gles *backend = (m3_gles *)ptr;
    gles_particle_emitter *e = (gles_particle_emitter *)handle;
    if (!backend || !e || !origin || !basis || !(dt >= 0.0f) ||
        backend->particle_program_state != 1)
        return 0;
    const MyxGpuParticleDesc *d = &e->desc;
    float accel[3] = {
        d->acceleration[0] + d->gravity[0] * d->gravity_scale,
        d->acceleration[1] + d->gravity[1] * d->gravity_scale,
        d->acceleration[2] + d->gravity[2] * d->gravity_scale
    };
    if (spawn_count > e->capacity) spawn_count = e->capacity;
    backend->gl.use_program(backend->particle_update_program);
    backend->gl.uniform1f(backend->particle_update_uniforms.dt, dt);
    backend->gl.uniform3f(backend->particle_update_uniforms.accel, accel[0], accel[1], accel[2]);
    backend->gl.uniform1f(backend->particle_update_uniforms.damping, d->damping);
    backend->gl.uniform1f(backend->particle_update_uniforms.spawn_cursor, (MyxGLfloat)e->spawn_cursor);
    backend->gl.uniform1f(backend->particle_update_uniforms.spawn_count, (MyxGLfloat)spawn_count);
    backend->gl.uniform1f(backend->particle_update_uniforms.frame_seed, (MyxGLfloat)(frame_seed % 100003u));
    backend->gl.uniform1f(backend->particle_update_uniforms.capacity, (MyxGLfloat)e->capacity);
    /* Exactly-once transform contract: world-space emitters spawn through
     * the pose (origin/basis) and render with identity model. Local-space
     * emitters store emitter-local coordinates here and the render pass
     * applies the pose as uModel once; baking the pose here too would
     * double-transform them. */
    static const float identity_basis[16] = {
        1, 0, 0, 0,  0, 1, 0, 0,  0, 0, 1, 0,  0, 0, 0, 1
    };
    if (d->space == 1) {
        backend->gl.uniform3f(backend->particle_update_uniforms.origin, 0.0f, 0.0f, 0.0f);
        backend->gl.uniform_matrix4fv(backend->particle_update_uniforms.basis, 1,
                                      MYX_GL_FALSE, identity_basis);
    } else {
        backend->gl.uniform3f(backend->particle_update_uniforms.origin, origin[0], origin[1], origin[2]);
        backend->gl.uniform_matrix4fv(backend->particle_update_uniforms.basis, 1, MYX_GL_FALSE, basis);
    }
    backend->gl.uniform1f(backend->particle_update_uniforms.life_min, d->lifetime_min);
    backend->gl.uniform1f(backend->particle_update_uniforms.life_max, d->lifetime_max);
    backend->gl.uniform3f(backend->particle_update_uniforms.vel_base, d->velocity[0], d->velocity[1], d->velocity[2]);
    backend->gl.uniform3f(backend->particle_update_uniforms.vel_spread, d->velocity_spread[0], d->velocity_spread[1], d->velocity_spread[2]);
    backend->gl.uniform3f(backend->particle_update_uniforms.pos_spread, d->position_spread[0], d->position_spread[1], d->position_spread[2]);
    backend->gl.uniform1f(backend->particle_update_uniforms.size_b_min, d->size_begin_min);
    backend->gl.uniform1f(backend->particle_update_uniforms.size_b_max, d->size_begin_max);
    backend->gl.uniform1f(backend->particle_update_uniforms.size_e_min, d->size_end_min);
    backend->gl.uniform1f(backend->particle_update_uniforms.size_e_max, d->size_end_max);
    backend->gl.uniform1f(backend->particle_update_uniforms.rot_min, d->rotation_min);
    backend->gl.uniform1f(backend->particle_update_uniforms.rot_max, d->rotation_max);
    backend->gl.uniform1f(backend->particle_update_uniforms.ang_min, d->angular_velocity_min);
    backend->gl.uniform1f(backend->particle_update_uniforms.ang_max, d->angular_velocity_max);
    backend->gl.uniform4f(backend->particle_update_uniforms.color_b_min, d->color_begin_min[0], d->color_begin_min[1], d->color_begin_min[2], d->color_begin_min[3]);
    backend->gl.uniform4f(backend->particle_update_uniforms.color_b_max, d->color_begin_max[0], d->color_begin_max[1], d->color_begin_max[2], d->color_begin_max[3]);
    backend->gl.uniform4f(backend->particle_update_uniforms.color_e_min, d->color_end_min[0], d->color_end_min[1], d->color_end_min[2], d->color_end_min[3]);
    backend->gl.uniform4f(backend->particle_update_uniforms.color_e_max, d->color_end_max[0], d->color_end_max[1], d->color_end_max[2], d->color_end_max[3]);

    int src = e->cur, dst = 1 - e->cur;
    backend->gl.bind_transform_feedback(MYX_GL_TRANSFORM_FEEDBACK, e->tf_object);
    backend->gl.bind_buffer_base(MYX_GL_TRANSFORM_FEEDBACK_BUFFER, 0, e->buffers[dst]);
    backend->gl.bind_vertex_array(e->update_vaos[src]);
    backend->gl.begin_transform_feedback(MYX_GL_POINTS);
    backend->gl.draw_arrays(MYX_GL_POINTS, 0, (MyxGLsizei)e->capacity);
    backend->gl.end_transform_feedback();
    backend->gl.bind_buffer_base(MYX_GL_TRANSFORM_FEEDBACK_BUFFER, 0, 0);
    backend->gl.bind_transform_feedback(MYX_GL_TRANSFORM_FEEDBACK, 0);
    backend->gl.bind_vertex_array(0);
    if (spawn_count && e->capacity)
        e->spawn_cursor = (e->spawn_cursor + spawn_count) % e->capacity;
    e->cur = dst;
    backend->current_program = GLES_NONE;
    backend->current_vao = GLES_NONE;
    if (backend->gl.get_error() != MYX_GL_NO_ERROR) { backend->failed = 1; return 0; }
    return 1;
}

static int gles_particle_render(void *ptr, void *user, void *handle,
                                const float view_proj[16], const float model[16],
                                const float cam_right[3], const float cam_up[3]) {
    (void)user;
    m3_gles *backend = (m3_gles *)ptr;
    gles_particle_emitter *e = (gles_particle_emitter *)handle;
    if (!backend || !e || !view_proj || !model || !cam_right || !cam_up ||
        backend->particle_program_state != 1)
        return 0;
    gles_texture *texture = NULL;
    if (e->desc.texture) {
        /* The emitter texture may never have been uploaded by an ordinary
         * scene draw; create it through the normal texture-resource
         * lifecycle (deduplicated by source pointer, synced like scene
         * textures). Creation failure falls back to untextured rendering
         * rather than binding a stale/zero handle as textured. */
        texture = gles_find_texture(backend, e->desc.texture, 0);
        if (!texture) {
            void *created = gles_texture_create_resource(backend, e->desc.texture);
            if (created)
                texture = gles_find_texture(backend, e->desc.texture,
                                            (MyxGLuint)(uintptr_t)created);
        }
        if (texture)
            (void)gles_texture_sync_resource(backend, e->desc.texture,
                                             (void *)(uintptr_t)texture->handle);
        if (backend->gl.get_error() != MYX_GL_NO_ERROR) {
            backend->failed = 1;
            return 0;
        }
    }
    backend->gl.use_program(backend->particle_render_program);
    backend->gl.uniform_matrix4fv(backend->particle_render_uniforms.view_proj, 1, MYX_GL_FALSE, view_proj);
    backend->gl.uniform_matrix4fv(backend->particle_render_uniforms.model, 1, MYX_GL_FALSE, model);
    backend->gl.uniform3f(backend->particle_render_uniforms.cam_right, cam_right[0], cam_right[1], cam_right[2]);
    backend->gl.uniform3f(backend->particle_render_uniforms.cam_up, cam_up[0], cam_up[1], cam_up[2]);
    backend->gl.active_texture(MYX_GL_TEXTURE0);
    backend->gl.bind_texture(MYX_GL_TEXTURE_2D, texture ? texture->handle : 0);
    backend->gl.uniform1i(backend->particle_render_uniforms.texture, 0);
    backend->gl.uniform1i(backend->particle_render_uniforms.textured, texture ? 1 : 0);
    backend->gl.enable(MYX_GL_BLEND);
    backend->gl.blend_func(MYX_GL_SRC_ALPHA, MYX_GL_ONE_MINUS_SRC_ALPHA);
    backend->gl.enable(MYX_GL_DEPTH_TEST);
    backend->gl.depth_mask(MYX_GL_FALSE);
    backend->gl.bind_vertex_array(e->render_vaos[e->cur]);
    backend->gl.draw_arrays_instanced(MYX_GL_TRIANGLES, 0, 6, (MyxGLsizei)e->capacity);
    backend->gl.depth_mask(MYX_GL_TRUE);
    backend->gl.disable(MYX_GL_BLEND);
    backend->gl.bind_vertex_array(0);
    backend->current_program = GLES_NONE;
    backend->current_vao = GLES_NONE;
    backend->current_texture = GLES_NONE;
    if (backend->gl.get_error() != MYX_GL_NO_ERROR) { backend->failed = 1; return 0; }
    return 1;
}

static int gles_particle_clear(void *ptr, void *user, void *handle) {
    (void)user;
    m3_gles *backend = (m3_gles *)ptr;
    gles_particle_emitter *e = (gles_particle_emitter *)handle;
    if (!backend || !e) return 0;
    /* Zero both ping-pong buffers in place (all records read dead:
     * lifetime 0), reset the spawn cursor, and restart ping-pong from
     * buffer 0. Buffers/VAOs/TF object are reused — no recreation. */
    const size_t bytes = (size_t)e->capacity * GLES_PARTICLE_STRIDE_FLOATS * sizeof(float);
    float *zeros = (float *)calloc((size_t)e->capacity, GLES_PARTICLE_STRIDE_FLOATS * sizeof(float));
    if (!zeros) return 0;
    for (int i = 0; i < 2; ++i) {
        backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, e->buffers[i]);
        backend->gl.buffer_sub_data(MYX_GL_ARRAY_BUFFER, 0, (MyxGLsizeiptr)bytes, zeros);
    }
    free(zeros);
    backend->gl.bind_buffer(MYX_GL_ARRAY_BUFFER, 0);
    backend->gl.bind_vertex_array(0);
    e->spawn_cursor = 0;
    e->cur = 0;
    backend->current_vao = GLES_NONE;
    if (backend->gl.get_error() != MYX_GL_NO_ERROR) { backend->failed = 1; return 0; }
    return 1;
}

static int gles_particle_set_gravity(void *ptr, void *user, void *handle,
                                     const float gravity[3]) {
    (void)user;
    m3_gles *backend = (m3_gles *)ptr;
    gles_particle_emitter *e = (gles_particle_emitter *)handle;
    if (!backend || !e || !gravity) return 0;
    e->desc.gravity[0] = gravity[0];
    e->desc.gravity[1] = gravity[1];
    e->desc.gravity[2] = gravity[2];
    return 1;
}

static const MyxRendererParticleOps gles_particle_ops = {
    .create_emitter = gles_particle_create,
    .destroy_emitter = gles_particle_destroy,
    .update = gles_particle_update,
    .render = gles_particle_render,
    .set_gravity = gles_particle_set_gravity,
    .clear_emitter = gles_particle_clear,
    .flags = 1u, /* transform-feedback simulation */
};

const MyxRendererParticleOps *m3_gles_particle_ops(void) { return &gles_particle_ops; }


static const m3_renderer_interface gles_renderer = {
    .create = gles_renderer_create,
    .destroy = gles_renderer_destroy,
    .set_viewport = gles_renderer_set_viewport,
    .create_geometry = gles_create_geometry,
    .destroy_geometry = gles_destroy_geometry,
    .create_shader = gles_create_shader,
    .destroy_shader = gles_destroy_shader,
    .begin_frame = gles_begin_frame,
    .submit = gles_submit,
    .end_frame = gles_end_frame,
};

const m3_renderer_interface *m3_gles_renderer_get_interface(void) { return &gles_renderer; }

static int gles_read_callback(void *backend, void *user, uint8_t *out_rgba, int width, int height) {
    (void)user;
    return m3_gles_read_rgba((m3_gles *)backend, out_rgba, width, height);
}

static int gles_present_callback(void *backend, void *user, const uint8_t *rgba, int width, int height) {
    (void)user;
    return m3_gles_present_rgba((m3_gles *)backend, rgba, width, height);
}

static int gles_status_callback(void *backend, void *user) {
    (void)user;
    return m3_gles_frame_ok((const m3_gles *)backend);
}

MyxRendererBackend m3_gles_renderer_backend(const MyxGLConfig *config) {
    MyxRendererBackend description = {0};
    description.renderer = (const void *)m3_gles_renderer_get_interface();
    description.texture_ops = m3_gles_texture_ops();
    description.user = (void *)config;
    description.read_pixels = gles_read_callback;
    description.present_rgba = gles_present_callback;
    description.frame_status = gles_status_callback;
    description.name = "mini3-gles3";
    description.flags = MYX_RENDERER_BACKEND_GPU |
                        MYX_RENDERER_BACKEND_INDEXED_GEOMETRY |
                        MYX_RENDERER_BACKEND_READBACK |
                        MYX_RENDERER_BACKEND_PRESENT_RGBA |
                        MYX_RENDERER_BACKEND_SKYBOX;
    /* Only advertise GPU particles when the platform table really carries
     * transform feedback; otherwise the renderer stays on the CPU path. */
    if (config && m3_gles_functions_support_transform_feedback(&config->functions)) {
        description.particle_ops = m3_gles_particle_ops();
        description.flags |= MYX_RENDERER_BACKEND_GPU_PARTICLES;
    }
    return description;
}
