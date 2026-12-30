// SPDX-License-Identifier: GPL-3.0-only
#include "gles/m3_gles_backend.h"
#include "myx_renderer.h"
#include "myx_particles.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <map>

extern "C" {
#include "mini3/m3_camera.h"
#include "mini3/m3_frame.h"
#include "mini3/m3_geometry.h"
#include "mini3/m3_material.h"
#include "mini3/m3_scene.h"
#include "mini3/m3_skybox.h"
}

#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #expr); \
    std::exit(1); } } while (0)

struct FakeGL {
    static FakeGL *active;
    std::string version = "OpenGL ES 3.2";
    int uniform_vectors = 256;
    int max_texture = 4096;
    int error = 0;
    MyxGLuint next_id = 1;
    int buffer_uploads = 0;
    int draw_elements_count = 0;
    int draw_arrays_count = 0;
    int last_index_count = 0;
    MyxGLenum last_buffer_target = 0;
    MyxGLsizeiptr last_buffer_size = 0;
    int transform_feedback_buffer_binds = 0;
    MyxGLenum last_index_type = 0;
    int texture_uploads = 0;
    int deleted_buffers = 0;
    int deleted_vaos = 0;
    int deleted_textures = 0;
    int deleted_programs = 0;
    int clear_count = 0;
    int blend_func_count = 0;
    int buffer_subdata_count = 0;
    int draw_instanced_count = 0;
    int last_instance_count = 0;
    int tf_varyings_count = 0;
    std::string last_tf_varyings;
    std::map<std::string, MyxGLint> uniform_locations;
    std::map<MyxGLint, float> uniform1f_values;
    std::map<MyxGLint, MyxGLint> uniform1i_values;
    std::map<MyxGLint, float[3]> uniform3f_values;
    std::map<MyxGLint, float[16]> uniform_matrix_values;
    int tf_begin_count = 0;
    int tf_end_count = 0;
    int bind_buffer_base_count = 0;
    int deleted_tfs = 0;
    bool offer_transform_feedback = true;
    MyxGLuint bound_texture = 0;
    MyxGLuint bound_framebuffer = 0;
    MyxGLuint bound_vao = 0;
    MyxGLuint used_program = 0;
    std::string last_shader_source;

    FakeGL() { active = this; }

    static MyxGLuint id() { return active->next_id++; }
    static void ids(MyxGLsizei count, MyxGLuint *out) {
        for (MyxGLsizei i = 0; i < count; ++i) out[i] = id();
    }
    static MyxGLenum get_error() {
        int value = active->error;
        active->error = 0;
        return (MyxGLenum)value;
    }
    static const unsigned char *get_string(MyxGLenum name) {
        return name == MYX_GL_VERSION ? (const unsigned char *)active->version.c_str() : nullptr;
    }
    static void get_integerv(MyxGLenum name, MyxGLint *out) {
        if (name == MYX_GL_MAX_FRAGMENT_UNIFORM_VECTORS) *out = active->uniform_vectors;
        else if (name == MYX_GL_MAX_TEXTURE_SIZE) *out = active->max_texture;
        else *out = 0;
    }
    static void viewport(MyxGLint, MyxGLint, MyxGLsizei, MyxGLsizei) {}
    static void enable(MyxGLenum) {}
    static void disable(MyxGLenum) {}
    static void depth_func(MyxGLenum) {}
    static void depth_mask(MyxGLboolean) {}
    static void clear_color(MyxGLfloat, MyxGLfloat, MyxGLfloat, MyxGLfloat) {}
    static void clear(MyxGLenum) { ++active->clear_count; }
    static void bind_framebuffer(MyxGLenum, MyxGLuint framebuffer) {
        active->bound_framebuffer = framebuffer;
    }
    static void read_pixels(MyxGLint, MyxGLint, MyxGLsizei width, MyxGLsizei height,
                            MyxGLenum, MyxGLenum, void *pixels) {
        auto *out = static_cast<uint8_t *>(pixels);
        for (int y = 0; y < height; ++y)
            for (int x = 0; x < width; ++x) {
                uint8_t *p = out + (y * width + x) * 4;
                p[0] = (uint8_t)x; p[1] = (uint8_t)y; p[2] = 77; p[3] = 255;
            }
    }
    static void pixel_storei(MyxGLenum, MyxGLint) {}
    static void gen_vertex_arrays(MyxGLsizei count, MyxGLuint *out) { ids(count, out); }
    static void delete_vertex_arrays(MyxGLsizei, const MyxGLuint *) { ++active->deleted_vaos; }
    static void bind_vertex_array(MyxGLuint value) { active->bound_vao = value; }
    static void gen_buffers(MyxGLsizei count, MyxGLuint *out) { ids(count, out); }
    static void delete_buffers(MyxGLsizei, const MyxGLuint *) { ++active->deleted_buffers; }
    static void bind_buffer(MyxGLenum target, MyxGLuint) { active->last_buffer_target = target; if (target == MYX_GL_TRANSFORM_FEEDBACK_BUFFER) ++active->transform_feedback_buffer_binds; }
    static void buffer_data(MyxGLenum, MyxGLsizeiptr size, const void *, MyxGLenum) {
        ++active->buffer_uploads;
        active->last_buffer_size = size;
    }
    static void enable_vertex_attrib_array(MyxGLuint) {}
    static void vertex_attrib_pointer(MyxGLuint, MyxGLint, MyxGLenum, MyxGLboolean,
                                      MyxGLsizei, const void *) {}
    static void draw_elements(MyxGLenum, MyxGLsizei count, MyxGLenum type, const void *) {
        ++active->draw_elements_count;
        active->last_index_count = count;
        active->last_index_type = type;
    }
    static void draw_arrays(MyxGLenum, MyxGLint, MyxGLsizei) { ++active->draw_arrays_count; }
    static MyxGLuint create_shader(MyxGLenum) { return id(); }
    static void shader_source(MyxGLuint, MyxGLsizei count, const MyxGLchar *const *source,
                              const MyxGLint *) {
        active->last_shader_source.clear();
        for (MyxGLsizei i = 0; i < count; ++i) active->last_shader_source += source[i];
    }
    static void compile_shader(MyxGLuint) {}
    static void get_shader_iv(MyxGLuint, MyxGLenum, MyxGLint *out) { *out = MYX_GL_TRUE; }
    static void get_shader_info_log(MyxGLuint, MyxGLsizei, MyxGLsizei *length, MyxGLchar *) {
        if (length) *length = 0;
    }
    static void delete_shader(MyxGLuint) {}
    static MyxGLuint create_program() { return id(); }
    static void attach_shader(MyxGLuint, MyxGLuint) {}
    static void link_program(MyxGLuint) {}
    static void get_program_iv(MyxGLuint, MyxGLenum, MyxGLint *out) { *out = MYX_GL_TRUE; }
    static void get_program_info_log(MyxGLuint, MyxGLsizei, MyxGLsizei *length, MyxGLchar *) {
        if (length) *length = 0;
    }
    static void delete_program(MyxGLuint) { ++active->deleted_programs; }
    static void use_program(MyxGLuint program) { active->used_program = program; }
    static MyxGLint get_uniform_location(MyxGLuint, const MyxGLchar *name) {
        auto it = active->uniform_locations.find(name ? name : "");
        if (it != active->uniform_locations.end()) return it->second;
        MyxGLint id = (MyxGLint)active->uniform_locations.size() + 1;
        active->uniform_locations[name ? name : ""] = id;
        return id;
    }
    int uniform_location_for(const char *name) const {
        auto it = uniform_locations.find(name);
        return it == uniform_locations.end() ? -1 : it->second;
    }
    float last_uniform1f_for(const char *name) const {
        auto it = uniform1f_values.find(uniform_location_for(name));
        return it == uniform1f_values.end() ? -999999.0f : it->second;
    }
    const float *last_uniform3f_for(const char *name) const {
        auto it = uniform3f_values.find(uniform_location_for(name));
        return it == uniform3f_values.end() ? nullptr : it->second;
    }
    const float *last_uniform_matrix_for(const char *name) const {
        auto it = uniform_matrix_values.find(uniform_location_for(name));
        return it == uniform_matrix_values.end() ? nullptr : it->second;
    }
    static void uniform1i(MyxGLint location, MyxGLint value) {
        active->uniform1i_values[location] = value;
    }
    static void uniform3f(MyxGLint location, MyxGLfloat x, MyxGLfloat y, MyxGLfloat z) {
        float *dst = active->uniform3f_values[location];
        dst[0] = x; dst[1] = y; dst[2] = z;
    }
    static void uniform4f(MyxGLint, MyxGLfloat, MyxGLfloat, MyxGLfloat, MyxGLfloat) {}
    static void uniform3fv(MyxGLint, MyxGLsizei, const MyxGLfloat *) {}
    static void uniform_matrix4fv(MyxGLint location, MyxGLsizei, MyxGLboolean, const MyxGLfloat *value) {
        if (!value) return;
        float *dst = active->uniform_matrix_values[location];
        for (int i = 0; i < 16; ++i) dst[i] = value[i];
    }
    static void gen_textures(MyxGLsizei count, MyxGLuint *out) { ids(count, out); }
    static void delete_textures(MyxGLsizei, const MyxGLuint *) { ++active->deleted_textures; }
    static void bind_texture(MyxGLenum, MyxGLuint texture) { active->bound_texture = texture; }
    static void active_texture(MyxGLenum) {}
    static void tex_image_2d(MyxGLenum, MyxGLint, MyxGLint, MyxGLsizei, MyxGLsizei,
                             MyxGLint, MyxGLenum, MyxGLenum, const void *) {
        ++active->texture_uploads;
    }
    static void tex_parameteri(MyxGLenum, MyxGLenum, MyxGLint) {}
    static void blend_func(MyxGLenum, MyxGLenum) { ++active->blend_func_count; }
    static void uniform1f(MyxGLint location, MyxGLfloat value) {
        active->uniform1f_values[location] = value;
    }
    static void buffer_sub_data(MyxGLenum, MyxGLintptr, MyxGLsizeiptr, const void *) { ++active->buffer_subdata_count; }
    static void vertex_attrib_divisor(MyxGLuint, MyxGLuint) {}
    static void draw_arrays_instanced(MyxGLenum, MyxGLint, MyxGLsizei count, MyxGLsizei instances) { ++active->draw_instanced_count; active->last_instance_count = instances; active->last_index_count = count; }
    static void gen_transform_feedbacks(MyxGLsizei count, MyxGLuint *out) { ids(count, out); }
    static void delete_transform_feedbacks(MyxGLsizei, const MyxGLuint *) { ++active->deleted_tfs; }
    static void bind_transform_feedback(MyxGLenum, MyxGLuint) {}
    static void transform_feedback_varyings(MyxGLuint, MyxGLsizei count, const MyxGLchar *const *varyings, MyxGLenum) { active->tf_varyings_count = count; for (MyxGLsizei i = 0; i < count; ++i) active->last_tf_varyings += varyings[i]; }
    static void begin_transform_feedback(MyxGLenum) { ++active->tf_begin_count; }
    static void end_transform_feedback(void) { ++active->tf_end_count; }
    static void bind_buffer_base(MyxGLenum, MyxGLuint, MyxGLuint) { ++active->bind_buffer_base_count; }

    MyxGLFunctions functions() const {
        MyxGLFunctions f{};
        f.get_error = get_error; f.get_string = get_string; f.get_integerv = get_integerv;
        f.viewport = viewport; f.enable = enable; f.disable = disable;
        f.depth_func = depth_func; f.depth_mask = depth_mask; f.clear_color = clear_color;
        f.clear = clear; f.bind_framebuffer = bind_framebuffer; f.read_pixels = read_pixels;
        f.pixel_storei = pixel_storei;
        f.gen_vertex_arrays = gen_vertex_arrays; f.delete_vertex_arrays = delete_vertex_arrays;
        f.bind_vertex_array = bind_vertex_array; f.gen_buffers = gen_buffers;
        f.delete_buffers = delete_buffers; f.bind_buffer = bind_buffer;
        f.buffer_data = buffer_data; f.enable_vertex_attrib_array = enable_vertex_attrib_array;
        f.vertex_attrib_pointer = vertex_attrib_pointer; f.draw_elements = draw_elements;
        f.draw_arrays = draw_arrays;
        f.create_shader = create_shader; f.shader_source = shader_source;
        f.compile_shader = compile_shader; f.get_shader_iv = get_shader_iv;
        f.get_shader_info_log = get_shader_info_log; f.delete_shader = delete_shader;
        f.create_program = create_program; f.attach_shader = attach_shader;
        f.link_program = link_program; f.get_program_iv = get_program_iv;
        f.get_program_info_log = get_program_info_log; f.delete_program = delete_program;
        f.use_program = use_program; f.get_uniform_location = get_uniform_location;
        f.uniform1i = uniform1i; f.uniform3f = uniform3f; f.uniform4f = uniform4f;
        f.uniform3fv = uniform3fv; f.uniform_matrix4fv = uniform_matrix4fv;
        f.gen_textures = gen_textures; f.delete_textures = delete_textures;
        f.bind_texture = bind_texture; f.active_texture = active_texture;
        f.tex_image_2d = tex_image_2d; f.tex_parameteri = tex_parameteri;
        f.blend_func = blend_func; f.uniform1f = uniform1f;
        if (offer_transform_feedback) {
            f.buffer_sub_data = buffer_sub_data; f.vertex_attrib_divisor = vertex_attrib_divisor;
            f.draw_arrays_instanced = draw_arrays_instanced;
            f.gen_transform_feedbacks = gen_transform_feedbacks;
            f.delete_transform_feedbacks = delete_transform_feedbacks;
            f.bind_transform_feedback = bind_transform_feedback;
            f.transform_feedback_varyings = transform_feedback_varyings;
            f.begin_transform_feedback = begin_transform_feedback;
            f.end_transform_feedback = end_transform_feedback;
            f.bind_buffer_base = bind_buffer_base;
        }
        return f;
    }
};

FakeGL *FakeGL::active = nullptr;

static MyxGLConfig config_for(FakeGL &fake) {
    MyxGLConfig config{};
    config.functions = fake.functions();
    return config;
}

static int presented_frames = 0;
static int count_presented_frame(void *, void *) {
    ++presented_frames;
    return 1;
}

static m3_mesh *triangle_mesh(bool with_uv = true) {
    m3_vec3 positions[3] = {
        M3_VEC3(-0.5f, -0.5f, -1.0f), M3_VEC3(0.5f, -0.5f, -1.0f),
        M3_VEC3(0.0f, 0.5f, -1.0f)
    };
    float uvs[6] = {0, 0, 1, 0, 0.5f, 1};
    uint32_t indices[3] = {0, 1, 2};
    m3_mesh_desc desc{};
    desc.positions = positions;
    desc.indices = indices;
    desc.vertex_count = 3;
    desc.index_count = 3;
    desc.uvs = with_uv ? uvs : nullptr;
    return with_uv ? m3_mesh_create_with_uvs(&desc) : m3_mesh_create(&desc);
}

static void test_capabilities_and_direct_backend() {
    FakeGL fake;
    MyxGLConfig config = config_for(fake);
    config.framebuffer = 42; /* offscreen target used by the Android adapter */
    const m3_renderer_interface *ri = m3_gles_renderer_get_interface();
    m3_renderer_caps caps{0, 4};

    fake.version = "OpenGL ES 2.0";
    CHECK(ri->create(&config, &caps) == nullptr);
    fake.version = "OpenGL ES 3.2";
    fake.uniform_vectors = 16;
    CHECK(ri->create(&config, &caps) == nullptr);
    fake.uniform_vectors = 256;

    m3_gles *gpu = (m3_gles *)ri->create(&config, &caps);
    CHECK(gpu != nullptr);
    CHECK(ri->set_viewport(gpu, 0, 0, 4, 4));
    m3_mesh *mesh = triangle_mesh();
    m3_material *material = m3_material_create(M3_VEC3(1, 1, 1), M3_SHADING_FLAT);
    CHECK(mesh && material);
    void *geometry = ri->create_geometry(gpu, mesh);
    void *shader = ri->create_shader(gpu, M3_SHADING_FLAT);
    CHECK(geometry && shader);
    CHECK(fake.buffer_uploads >= 5);

    uint8_t rgba[4] = {255, 0, 0, 255};
    m3_texture_desc texture_desc{};
    texture_desc.pixels = rgba;
    texture_desc.width = 1;
    texture_desc.height = 1;
    texture_desc.format = M3_TEXTURE_RGBA8;
    m3_texture *texture = m3_texture_create(&texture_desc);
    CHECK(texture != nullptr);
    const MyxRendererTextureOps *ops = m3_gles_texture_ops();
    void *handle = ops->create(gpu, texture);
    CHECK(handle != nullptr);
    m3_material_set_texture(material, texture);
    CHECK(ops->sync(gpu, texture, handle));

    m3_frame frame{};
    frame.view = m3_mat4_identity();
    frame.proj = m3_mat4_identity();
    m3_lighting_init(&frame.lights);
    frame.lights.ambient = M3_VEC3(1, 1, 1);
    m3_draw_item draw{mesh, material, m3_mat4_identity()};
    ri->begin_frame(gpu, &frame);
    ri->submit(gpu, &frame, &draw, geometry, shader);
    ri->end_frame(gpu, &frame);
    CHECK(m3_gles_frame_ok(gpu));
    CHECK(fake.bound_framebuffer == 42);
    CHECK(fake.draw_elements_count == 1 && fake.last_index_count == 3);
    CHECK(fake.last_index_type == MYX_GL_UNSIGNED_SHORT);
    CHECK(fake.bound_texture == (MyxGLuint)(uintptr_t)handle);

    uint8_t pixels[4 * 4 * 4];
    CHECK(m3_gles_read_rgba(gpu, pixels, 4, 4));
    /* GL readback is bottom-up; the public buffer is top-down. */
    CHECK(pixels[1] == 3 && pixels[4 * 4 * 3 + 1] == 0);
    CHECK(m3_gles_present_rgba(gpu, pixels, 4, 4));
    CHECK(fake.draw_arrays_count == 1);

    ops->destroy(gpu, texture, handle);
    ri->destroy_geometry(gpu, geometry);
    ri->destroy_shader(gpu, shader);
    ri->destroy(gpu);
    m3_texture_destroy(texture);
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
    CHECK(fake.deleted_buffers > 0 && fake.deleted_vaos > 0);
    CHECK(fake.deleted_textures > 0 && fake.deleted_programs > 0);
}

static void test_renderer_integration_and_fallback() {
    FakeGL fake;
    MyxGLConfig config = config_for(fake);
    m3_scene *scene = m3_scene_create();
    m3_mesh *mesh = triangle_mesh();
    m3_material *material = m3_material_create(M3_VEC3(1, 0, 0), M3_SHADING_FLAT);
    m3_node *node = m3_scene_add_node(scene, "triangle");
    m3_node_set_drawable(node, mesh, material);
    m3_camera *camera = m3_camera_create(90.0f, 1.0f, 0.1f, 10.0f);
    m3_camera_look_at(camera, M3_VEC3(0, 0, 0), M3_VEC3(0, 0, -1), M3_VEC3(0, 1, 0));
    m3_lighting lighting;
    m3_lighting_init(&lighting);
    lighting.ambient = M3_VEC3(1, 1, 1);

    {
        MyxRenderer renderer(4, 4);
        MyxRendererBackend description = m3_gles_renderer_backend(&config);
        description.present_frame = count_presented_frame;
        presented_frames = 0;
        CHECK(renderer.set_backend(description));
        CHECK(renderer.is_gpu());
        renderer.set_scene(scene);
        renderer.set_camera(camera);
        renderer.set_lighting(&lighting);
        CHECK(renderer.render() == 0); /* no forced GPU readback for a count */
        CHECK(presented_frames == 1);
        CHECK(fake.draw_elements_count > 0);
        uint8_t pixels[4 * 4 * 4];
        CHECK(renderer.read_pixels_into(pixels, 4, 4));

        m3_skybox *sky = m3_skybox_create_solid(M3_VEC3(0.1f, 0.2f, 0.3f));
        CHECK(sky != nullptr);
        renderer.set_skybox(sky);
        int overlays_before = fake.draw_arrays_count;
        CHECK(renderer.render() >= 0);
        CHECK(presented_frames == 2);
        CHECK(fake.draw_arrays_count == overlays_before + 1); /* GPU sky triangle */
        renderer.set_skybox(nullptr);
        m3_skybox_destroy(sky);

        renderer.set_overlay([](void *, const myx_2d_api *ui, myx_2d *canvas, int, int) {
            CHECK(ui->fill_rect(canvas, {0, 0, 1, 1}, 0xffffffffu) == 0);
        }, nullptr);
        overlays_before = fake.draw_arrays_count;
        CHECK(renderer.render() >= 0);
        CHECK(presented_frames == 3);
        CHECK(fake.draw_arrays_count == overlays_before + 1); /* CPU overlay composite */
        renderer.set_overlay(nullptr, nullptr);

        /* A replaced Mini3 texture must release its borrowed-pointer-keyed GL
         * handle before the source texture is destroyed. */
        uint8_t texel[4] = {255, 128, 64, 255};
        m3_texture_desc texture_desc{};
        texture_desc.pixels = texel;
        texture_desc.width = texture_desc.height = 1;
        texture_desc.format = M3_TEXTURE_RGBA8;
        m3_texture *texture = m3_texture_create(&texture_desc);
        CHECK(texture != nullptr);
        m3_material_set_texture(material, texture);
        CHECK(renderer.render() >= 0);
        const MyxGLuint old_handle = (MyxGLuint)(uintptr_t)fake.bound_texture;
        int uploads_before = fake.texture_uploads;
        int deleted_before = fake.deleted_textures;
        renderer.texture_replaced(texture);
        CHECK(fake.deleted_textures > deleted_before);

        uint8_t replacement_texel[4] = {0, 255, 128, 255};
        m3_texture_desc replacement_desc{};
        replacement_desc.pixels = replacement_texel;
        replacement_desc.width = replacement_desc.height = 1;
        replacement_desc.format = M3_TEXTURE_RGBA8;
        m3_texture *replacement = m3_texture_create(&replacement_desc);
        CHECK(replacement != nullptr);
        m3_material_set_texture(material, replacement);
        m3_texture_destroy(texture);
        CHECK(renderer.render() >= 0);
        CHECK(fake.texture_uploads > uploads_before);
        CHECK(fake.bound_texture != old_handle);

        renderer.texture_replaced(replacement);
        m3_material_set_texture(material, nullptr);
        m3_texture_destroy(replacement);
        CHECK(renderer.render() >= 0);

        /* A GL error is surfaced to the caller. The platform can then select
         * software before destroying EGL, and CPU readback remains usable. */
        fake.error = 0x0501;
        CHECK(renderer.render() == -1);
        CHECK(renderer.set_software_backend());
        CHECK(!renderer.is_gpu());
        CHECK(renderer.render() >= 0);
        uint8_t fallback_pixels[4 * 4 * 4];
        CHECK(renderer.read_pixels_into(fallback_pixels, 4, 4));
        renderer.invalidate_resources();
    }

    m3_camera_destroy(camera);
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
    m3_scene_destroy(scene);
}

static void test_cubemap_sky_lifetime() {
    FakeGL fake;
    MyxGLConfig config = config_for(fake);
    const m3_renderer_interface *ri = m3_gles_renderer_get_interface();
    m3_renderer_caps caps{0, 4};
    m3_gles *gpu = static_cast<m3_gles *>(ri->create(&config, &caps));
    CHECK(gpu && ri->set_viewport(gpu, 0, 0, 4, 4));

    m3_texture *faces[6];
    const m3_texture *borrowed[6];
    const uint8_t colors[6][3] = {
        {255, 0, 0}, {0, 255, 0}, {0, 0, 255},
        {255, 255, 0}, {255, 0, 255}, {0, 255, 255}
    };
    for (int i = 0; i < 6; ++i) {
        m3_texture_desc desc{};
        desc.pixels = colors[i];
        desc.width = desc.height = 1;
        desc.format = M3_TEXTURE_RGB8;
        faces[i] = m3_texture_create(&desc);
        CHECK(faces[i]);
        borrowed[i] = faces[i];
    }
    m3_skybox *sky = m3_skybox_create_cubemap(borrowed);
    CHECK(sky);
    m3_skybox_desc description{};
    CHECK(m3_skybox_describe(sky, &description));
    CHECK(description.kind == M3_SKYBOX_CUBEMAP && description.identity != 0);

    m3_frame frame{};
    frame.view = m3_mat4_identity();
    frame.proj = m3_mat4_identity();
    m3_lighting_init(&frame.lights);
    frame.skybox = sky;
    ri->begin_frame(gpu, &frame);
    ri->end_frame(gpu, &frame);
    CHECK(m3_gles_frame_ok(gpu));
    CHECK(fake.draw_arrays_count == 1 && fake.texture_uploads == 6);

    /* The identity-keyed face cache avoids six uploads on an unchanged sky. */
    ri->begin_frame(gpu, &frame);
    ri->end_frame(gpu, &frame);
    CHECK(fake.draw_arrays_count == 2 && fake.texture_uploads == 6);

    frame.skybox = nullptr;
    ri->begin_frame(gpu, &frame);
    ri->end_frame(gpu, &frame);
    CHECK(fake.deleted_textures >= 6);
    ri->destroy(gpu);
    m3_skybox_destroy(sky);
    for (m3_texture *face : faces) m3_texture_destroy(face);
}

static void test_gpu_particles_transform_feedback() {
    FakeGL fake;
    MyxGLConfig config = config_for(fake);
    m3_scene *scene = m3_scene_create();
    m3_mesh *mesh = triangle_mesh();
    m3_material *material = m3_material_create(M3_VEC3(1, 0, 0), M3_SHADING_FLAT);
    m3_node *node = m3_scene_add_node(scene, "triangle");
    m3_node_set_drawable(node, mesh, material);
    m3_camera *camera = m3_camera_create(90.0f, 1.0f, 0.1f, 10.0f);
    m3_camera_look_at(camera, M3_VEC3(0, 0, 0), M3_VEC3(0, 0, -1), M3_VEC3(0, 1, 0));
    m3_lighting lighting;
    m3_lighting_init(&lighting);
    lighting.ambient = M3_VEC3(1, 1, 1);

    {
        MyxRenderer renderer(4, 4);
        MyxRendererBackend description = m3_gles_renderer_backend(&config);
        /* The GLES backend must advertise GPU particles honestly: only when
         * the transform-feedback function table is complete. */
        CHECK((description.flags & MYX_RENDERER_BACKEND_GPU_PARTICLES) != 0);
        CHECK(description.particle_ops != nullptr);
        description.present_frame = count_presented_frame;
        presented_frames = 0;
        CHECK(renderer.set_backend(description));
        CHECK(renderer.is_gpu());
        renderer.set_scene(scene);
        renderer.set_camera(camera);
        renderer.set_lighting(&lighting);

        myx::ParticleEmitterDesc pd{};
        pd.simulation = myx::ParticleSimulationMode::Gpu;
        pd.capacity = 16;
        pd.seed = 7;
        pd.position = M3_VEC3(0.0f, 0.0f, -2.0f);
        pd.emission_rate = 0.0f;
        pd.emitting = false;
        pd.lifetime_min = pd.lifetime_max = 5.0f;
        pd.size_begin_min = pd.size_begin_max = 0.2f;
        pd.size_end_min = pd.size_end_max = 0.2f;
        pd.color_begin_min = {1.0f, 0.0f, 0.0f, 1.0f};
        pd.color_begin_max = {1.0f, 0.0f, 0.0f, 1.0f};
        pd.color_end_min = {1.0f, 0.0f, 0.0f, 1.0f};
        pd.color_end_max = {1.0f, 0.0f, 0.0f, 1.0f};
        myx::ParticleEmitter *emitter = renderer.particles().create_emitter(pd);
        CHECK(emitter != nullptr);
        CHECK(emitter->burst(4) == 4);

        const int tf_before = fake.tf_begin_count;
        const int inst_before = fake.draw_instanced_count;
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        /* GPU path really simulated + drew via transform feedback. */
        CHECK(emitter->gpu_simulated());
        CHECK(fake.tf_begin_count > tf_before);
        CHECK(fake.tf_end_count >= fake.tf_begin_count);
        CHECK(fake.draw_instanced_count > inst_before);
        CHECK(fake.last_tf_varyings.find("vPos") != std::string::npos);
        CHECK(fake.last_tf_varyings.find("vVel") != std::string::npos);

        /* A second frame reuses the binding (no leaked recreation storm):
         * TF still runs, instanced draws continue. */
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(fake.tf_begin_count > tf_before + 1);

        /* Switching to the software backend must tear the GPU binding down:
         * no stale TF calls afterwards, and the emitter falls back to CPU. */
        const int tf_at_switch = fake.tf_begin_count;
        const int deleted_tfs_before = fake.deleted_tfs;
        CHECK(renderer.set_software_backend());
        CHECK(fake.deleted_tfs >= deleted_tfs_before);
        CHECK(emitter->burst(2) == 2); /* CPU pool now */
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(fake.tf_begin_count == tf_at_switch);
        CHECK(!emitter->gpu_simulated());

        renderer.particles().destroy_emitter(emitter);
    }

    /* Without transform-feedback entry points the backend must NOT claim
     * GPU particles, and a Gpu-requesting emitter runs on the CPU. */
    {
        FakeGL fake2;
        fake2.offer_transform_feedback = false;
        MyxGLConfig config2 = config_for(fake2);
        MyxRendererBackend description2 = m3_gles_renderer_backend(&config2);
        CHECK((description2.flags & MYX_RENDERER_BACKEND_GPU_PARTICLES) == 0);
        CHECK(description2.particle_ops == nullptr);
        MyxRenderer renderer2(4, 4);
        description2.present_frame = count_presented_frame;
        CHECK(renderer2.set_backend(description2));
        renderer2.set_scene(scene);
        renderer2.set_camera(camera);
        renderer2.set_lighting(&lighting);
        myx::ParticleEmitterDesc pd{};
        pd.simulation = myx::ParticleSimulationMode::Gpu;
        pd.capacity = 8;
        pd.lifetime_min = pd.lifetime_max = 5.0f;
        myx::ParticleEmitter *emitter2 = renderer2.particles().create_emitter(pd);
        CHECK(emitter2 != nullptr);
        CHECK(emitter2->burst(3) == 3);
        CHECK(!emitter2->gpu_simulated()); /* honest CPU fallback */
        CHECK(renderer2.render() >= 0);
        CHECK(!emitter2->gpu_simulated());
        CHECK(fake2.tf_begin_count == 0);
        renderer2.particles().destroy_emitter(emitter2);
    }

    m3_camera_destroy(camera);
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
    m3_scene_destroy(scene);
}

/* Regression coverage for PR #14 review findings 1-4. The recording driver
 * cannot execute shaders, so transform/gravity checks validate the CPU-side
 * uniform contract at the backend boundary (what values the backend hands
 * the update/render programs); shader math itself still needs hardware
 * validation. */
static void test_gpu_particle_regressions() {
    FakeGL fake;
    MyxGLConfig config = config_for(fake);
    m3_scene *scene = m3_scene_create();
    m3_mesh *mesh = triangle_mesh();
    m3_material *material = m3_material_create(M3_VEC3(1, 0, 0), M3_SHADING_FLAT);
    m3_node *node = m3_scene_add_node(scene, "triangle");
    m3_node_set_drawable(node, mesh, material);
    m3_camera *camera = m3_camera_create(90.0f, 1.0f, 0.1f, 10.0f);
    m3_camera_look_at(camera, M3_VEC3(0, 0, 0), M3_VEC3(0, 0, -1), M3_VEC3(0, 1, 0));
    m3_lighting lighting;
    m3_lighting_init(&lighting);
    lighting.ambient = M3_VEC3(1, 1, 1);

    const m3_quat yaw90 = M3_QUAT(0.0f, 0.70710678f, 0.0f, 0.70710678f);
    auto near3 = [](const float *v, float x, float y, float z) {
        return v && std::fabs(v[0] - x) < 1e-4f && std::fabs(v[1] - y) < 1e-4f &&
               std::fabs(v[2] - z) < 1e-4f;
    };
    auto mat_near = [](const float *a, const float *b) {
        if (!a || !b) return false;
        for (int i = 0; i < 16; ++i)
            if (std::fabs(a[i] - b[i]) > 1e-4f) return false;
        return true;
    };
    auto make_desc = [&](myx::ParticleSpace space) {
        myx::ParticleEmitterDesc pd{};
        pd.simulation = myx::ParticleSimulationMode::Gpu;
        pd.space = space;
        pd.capacity = 16;
        pd.seed = 11;
        pd.position = M3_VEC3(10.0f, 0.0f, -2.0f);
        pd.rotation = yaw90;
        pd.emitting = false;
        pd.lifetime_min = pd.lifetime_max = 5.0f;
        pd.size_begin_min = pd.size_begin_max = 0.2f;
        pd.size_end_min = pd.size_end_max = 0.2f;
        pd.color_begin_min = {1.0f, 0.0f, 0.0f, 1.0f};
        pd.color_begin_max = {1.0f, 0.0f, 0.0f, 1.0f};
        pd.color_end_min = {1.0f, 0.0f, 0.0f, 1.0f};
        pd.color_end_max = {1.0f, 0.0f, 0.0f, 1.0f};
        pd.acceleration = M3_VEC3(1.0f, 0.0f, 0.0f);
        pd.gravity_scale = 2.0f;
        return pd;
    };

    /* Issue 1 (world): spawn bakes the pose via uOrigin/uBasis; render uses
     * identity uModel. Issue 4: gravity changes reach bound emitters. */
    {
        MyxRenderer renderer(4, 4);
        MyxRendererBackend description = m3_gles_renderer_backend(&config);
        description.present_frame = count_presented_frame;
        CHECK(renderer.set_backend(description));
        renderer.set_scene(scene);
        renderer.set_camera(camera);
        renderer.set_lighting(&lighting);
        myx::ParticleEmitter *e =
            renderer.particles().create_emitter(make_desc(myx::ParticleSpace::World));
        CHECK(e && e->burst(2) == 2);
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(e->gpu_simulated());
        const m3_mat4 pose = e->pose();
        CHECK(near3(fake.last_uniform3f_for("uOrigin"), 10.0f, 0.0f, -2.0f));
        CHECK(mat_near(fake.last_uniform_matrix_for("uBasis"), pose.m));
        CHECK(mat_near(fake.last_uniform_matrix_for("uModel"), m3_mat4_identity().m));
        /* Creation-time gravity: accel + gravity*scale = (1,-19.62,0). */
        CHECK(near3(fake.last_uniform3f_for("uAccel"), 1.0f, -19.62f, 0.0f));
        /* Issue 4: runtime gravity change must reach the bound emitter. */
        renderer.particles().set_gravity(M3_VEC3(0.0f, -2.0f, 0.0f));
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(near3(fake.last_uniform3f_for("uAccel"), 1.0f, -4.0f, 0.0f));
        renderer.particles().destroy_emitter(e);
    }

    /* Issue 1 (local): spawn must NOT bake the pose (uOrigin zero, uBasis
     * identity); the pose is applied exactly once via render uModel. */
    {
        MyxRenderer renderer(4, 4);
        MyxRendererBackend description = m3_gles_renderer_backend(&config);
        description.present_frame = count_presented_frame;
        CHECK(renderer.set_backend(description));
        renderer.set_scene(scene);
        renderer.set_camera(camera);
        renderer.set_lighting(&lighting);
        myx::ParticleEmitter *e =
            renderer.particles().create_emitter(make_desc(myx::ParticleSpace::Local));
        CHECK(e && e->burst(2) == 2);
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(e->gpu_simulated());
        const m3_mat4 pose = e->pose();
        CHECK(near3(fake.last_uniform3f_for("uOrigin"), 0.0f, 0.0f, 0.0f));
        CHECK(mat_near(fake.last_uniform_matrix_for("uBasis"), m3_mat4_identity().m));
        CHECK(mat_near(fake.last_uniform_matrix_for("uModel"), pose.m));
        renderer.particles().destroy_emitter(e);
    }

    /* Issue 2: a GPU particle texture never used by a scene draw must be
     * uploaded by the particle render path itself. */
    {
        uint8_t texel[4] = {255, 255, 255, 255};
        m3_texture_desc texture_desc{};
        texture_desc.pixels = texel;
        texture_desc.width = texture_desc.height = 1;
        texture_desc.format = M3_TEXTURE_RGBA8;
        m3_texture *texture = m3_texture_create(&texture_desc);
        CHECK(texture != nullptr);
        const int uploads_before = fake.texture_uploads;
        {
            MyxRenderer renderer(4, 4);
            MyxRendererBackend description = m3_gles_renderer_backend(&config);
            description.present_frame = count_presented_frame;
            CHECK(renderer.set_backend(description));
            renderer.set_scene(scene);
            renderer.set_camera(camera);
            renderer.set_lighting(&lighting);
            myx::ParticleEmitterDesc pd = make_desc(myx::ParticleSpace::World);
            pd.position = M3_VEC3(0.0f, 0.0f, -2.0f);
            pd.rotation = M3_QUAT_IDENTITY;
            pd.texture = texture;
            myx::ParticleEmitter *e = renderer.particles().create_emitter(pd);
            CHECK(e && e->burst(2) == 2);
            renderer.update_effects(0.016f);
            CHECK(renderer.render() >= 0);
            CHECK(e->gpu_simulated());
            CHECK(fake.texture_uploads > uploads_before); /* uploaded on demand */
            CHECK(fake.bound_texture != 0);
            /* A second frame reuses the same GPU texture (no duplicate). */
            const int uploads_after_first = fake.texture_uploads;
            renderer.update_effects(0.016f);
            CHECK(renderer.render() >= 0);
            CHECK(fake.texture_uploads == uploads_after_first);
            renderer.particles().destroy_emitter(e);
        }
        m3_texture_destroy(texture);
    }

    /* Issue 3: fallback rendering (skybox unsupported by primary) must show
     * the CPU shadow particles instead of nothing. */
    {
        MyxRenderer renderer(32, 32);
        MyxRendererBackend description = m3_gles_renderer_backend(&config);
        description.flags &= ~MYX_RENDERER_BACKEND_SKYBOX; /* force fallback w/ skybox */
        description.present_frame = count_presented_frame;
        CHECK(renderer.set_backend(description));
        renderer.set_scene(scene);
        renderer.set_camera(camera);
        renderer.set_lighting(&lighting);
        myx::ParticleEmitterDesc pd = make_desc(myx::ParticleSpace::World);
        pd.position = M3_VEC3(0.0f, 0.0f, -2.0f);
        pd.rotation = M3_QUAT_IDENTITY;
        pd.size_begin_min = pd.size_begin_max = 1.0f;
        pd.size_end_min = pd.size_end_max = 1.0f;
        myx::ParticleEmitter *e = renderer.particles().create_emitter(pd);
        CHECK(e && e->burst(4) == 4);
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(e->gpu_simulated());
        /* Shadow pool mirrors the burst (pre-fix it was cleared at bind). */
        CHECK(e->alive_count() == 4);
        const int tf_before_fallback = fake.tf_begin_count;
        m3_skybox *sky = m3_skybox_create_solid(M3_VEC3(0.0f, 0.0f, 0.2f));
        CHECK(sky != nullptr);
        renderer.set_skybox(sky);
        CHECK(renderer.render() >= 0);
        CHECK(fake.tf_begin_count == tf_before_fallback); /* GPU pass skipped, as designed */
        uint8_t pixels[32 * 32 * 4];
        CHECK(renderer.read_pixels_into(pixels, 32, 32));
        bool saw_red = false;
        for (size_t i = 0; i + 2 < sizeof(pixels); i += 4)
            if (pixels[i] > 150 && pixels[i + 1] < 100) saw_red = true;
        CHECK(saw_red); /* shadow particles rendered on the fallback backend */
        renderer.set_skybox(nullptr);
        m3_skybox_destroy(sky);
        /* Back on the primary, the GPU pass runs again (binding intact). */
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(fake.tf_begin_count > tf_before_fallback);
        renderer.particles().destroy_emitter(e);
    }

    m3_camera_destroy(camera);
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
    m3_scene_destroy(scene);
}

/* Regression coverage for the second PR #14 review round:
 * (A) clear()/reset() must discard pending GPU spawns and zero the
 *     transform-feedback buffers so old particles cannot reappear;
 * (B) GPU dt debt accumulated during fallback rendering is replayed in
 *     bounded substeps on resumption (no silent >1s loss, no giant single
 *     step), and system pause does not feed the accumulator.
 * The recording driver cannot read TF buffer contents, so (A) is proven at
 * the contract boundary: spawn count forwarded to update is 0 after clear
 * and the backend's in-place buffer zeroing ran. Actual buffer contents
 * still require hardware validation. */
static void test_gpu_particle_clear_and_resync() {
    FakeGL fake;
    MyxGLConfig config = config_for(fake);
    m3_scene *scene = m3_scene_create();
    m3_mesh *mesh = triangle_mesh();
    m3_material *material = m3_material_create(M3_VEC3(1, 0, 0), M3_SHADING_FLAT);
    m3_node *node = m3_scene_add_node(scene, "triangle");
    m3_node_set_drawable(node, mesh, material);
    m3_camera *camera = m3_camera_create(90.0f, 1.0f, 0.1f, 10.0f);
    m3_camera_look_at(camera, M3_VEC3(0, 0, 0), M3_VEC3(0, 0, -1), M3_VEC3(0, 1, 0));
    m3_lighting lighting;
    m3_lighting_init(&lighting);
    lighting.ambient = M3_VEC3(1, 1, 1);
    auto make_emitter = [&](MyxRenderer &renderer, float lifetime) {
        myx::ParticleEmitterDesc pd{};
        pd.simulation = myx::ParticleSimulationMode::Gpu;
        pd.capacity = 16;
        pd.seed = 3;
        pd.position = M3_VEC3(0.0f, 0.0f, -2.0f);
        pd.emitting = false;
        pd.lifetime_min = pd.lifetime_max = lifetime;
        pd.size_begin_min = pd.size_begin_max = 0.2f;
        pd.size_end_min = pd.size_end_max = 0.2f;
        pd.color_begin_min = {1.0f, 0.0f, 0.0f, 1.0f};
        pd.color_begin_max = {1.0f, 0.0f, 0.0f, 1.0f};
        pd.color_end_min = {1.0f, 0.0f, 0.0f, 1.0f};
        pd.color_end_max = {1.0f, 0.0f, 0.0f, 1.0f};
        return renderer.particles().create_emitter(pd);
    };

    /* (A) clear/reset lifecycle on a bound GPU emitter. */
    {
        MyxRenderer renderer(4, 4);
        MyxRendererBackend description = m3_gles_renderer_backend(&config);
        description.present_frame = count_presented_frame;
        CHECK(renderer.set_backend(description));
        renderer.set_scene(scene);
        renderer.set_camera(camera);
        renderer.set_lighting(&lighting);
        myx::ParticleEmitter *e = make_emitter(renderer, 5.0f);
        CHECK(e && e->burst(4) == 4);
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(e->gpu_simulated());
        CHECK(fake.last_uniform1f_for("uSpawnCount") == 4.0f);

        /* Pending burst issued, then clear() before the next GPU pass:
         * the burst must be discarded and TF buffers zeroed in place. */
        CHECK(e->burst(3) == 3);
        e->clear();
        CHECK(e->alive_count() == 0);
        const int subdata_before = fake.buffer_subdata_count;
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(fake.buffer_subdata_count > subdata_before); /* TF buffers zeroed */
        CHECK(fake.last_uniform1f_for("uSpawnCount") == 0.0f); /* pending discarded */
        CHECK(e->alive_count() == 0);

        /* Subsequent emissions work normally after clear. */
        CHECK(e->burst(2) == 2);
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(fake.last_uniform1f_for("uSpawnCount") == 2.0f);
        CHECK(e->alive_count() == 2);

        /* reset(): same GPU discard semantics, plus deterministic reseed. */
        const int subdata_before_reset = fake.buffer_subdata_count;
        e->reset(123);
        CHECK(e->alive_count() == 0);
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(fake.buffer_subdata_count > subdata_before_reset);
        CHECK(fake.last_uniform1f_for("uSpawnCount") == 0.0f);
        CHECK(e->burst(1) == 1);
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(fake.last_uniform1f_for("uSpawnCount") == 1.0f);
        renderer.particles().destroy_emitter(e);
    }

    /* (B) fallback debt: bounded-substep catch-up, pause does not accrue. */
    {
        MyxRenderer renderer(32, 32);
        MyxRendererBackend description = m3_gles_renderer_backend(&config);
        description.flags &= ~MYX_RENDERER_BACKEND_SKYBOX; /* skybox forces fallback */
        description.present_frame = count_presented_frame;
        CHECK(renderer.set_backend(description));
        renderer.set_scene(scene);
        renderer.set_camera(camera);
        renderer.set_lighting(&lighting);
        myx::ParticleEmitter *e = make_emitter(renderer, 1.5f);
        CHECK(e && e->burst(2) == 2);
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(e->gpu_simulated());

        m3_skybox *sky = m3_skybox_create_solid(M3_VEC3(0.0f, 0.0f, 0.2f));
        CHECK(sky != nullptr);
        renderer.set_skybox(sky);
        const int tf_at_fallback = fake.tf_begin_count;
        for (int i = 0; i < 3; ++i) {
            renderer.update_effects(1.0f);
            CHECK(renderer.render() >= 0);
        }
        CHECK(fake.tf_begin_count == tf_at_fallback); /* GPU pass skipped in fallback */
        /* Shadow advanced the full 3s: both 1.5s particles expired there. */
        CHECK(e->alive_count() == 0);

        /* Resume: debt (cap 2s + 0.016s tick) replayed in <=0.05s substeps,
         * i.e. ~41 TF updates in one frame — not one 1.0s mega-step. */
        renderer.set_skybox(nullptr);
        m3_skybox_destroy(sky);
        const int tf_at_resume = fake.tf_begin_count;
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        const int resume_steps = fake.tf_begin_count - tf_at_resume;
        CHECK(resume_steps >= 40);
        CHECK(fake.last_uniform1f_for("uDt") <= 0.0501f);
        CHECK(fake.last_uniform1f_for("uDt") > 0.0f);

        /* System pause must not feed the accumulator: paused ticks produce
         * at most a zero step, and resumption forwards only fresh spawns. */
        renderer.particles().set_paused(true);
        const int tf_at_pause = fake.tf_begin_count;
        renderer.update_effects(1.0f);
        renderer.update_effects(1.0f);
        CHECK(renderer.render() >= 0);
        CHECK(fake.tf_begin_count - tf_at_pause <= 1);
        CHECK(fake.last_uniform1f_for("uDt") == 0.0f);
        renderer.particles().set_paused(false);
        CHECK(e->burst(1) == 1);
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(fake.last_uniform1f_for("uSpawnCount") == 1.0f);
        CHECK(std::fabs(fake.last_uniform1f_for("uDt") - 0.016f) < 1e-5f);
        renderer.particles().destroy_emitter(e);
    }

    m3_camera_destroy(camera);
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
    m3_scene_destroy(scene);
}

/* Round-3 regressions:
 * (A) per-binding debt: a GPU emitter created after seconds of renderer
 *     time (with only CPU emitters / fallback in between) must not inherit
 *     historical dt; destroying the last GPU emitter leaves no debt.
 * (B) burst accounting at the GPU boundary: only accepted spawns are
 *     forwarded when the shadow pool is (nearly) full. */
static void test_gpu_debt_and_burst_regressions() {
    FakeGL fake;
    MyxGLConfig config = config_for(fake);
    m3_scene *scene = m3_scene_create();
    m3_mesh *mesh = triangle_mesh();
    m3_material *material = m3_material_create(M3_VEC3(1, 0, 0), M3_SHADING_FLAT);
    m3_node *node = m3_scene_add_node(scene, "triangle");
    m3_node_set_drawable(node, mesh, material);
    m3_camera *camera = m3_camera_create(90.0f, 1.0f, 0.1f, 10.0f);
    m3_camera_look_at(camera, M3_VEC3(0, 0, 0), M3_VEC3(0, 0, -1), M3_VEC3(0, 1, 0));
    m3_lighting lighting;
    m3_lighting_init(&lighting);
    lighting.ambient = M3_VEC3(1, 1, 1);
    auto gpu_desc = [](uint32_t capacity) {
        myx::ParticleEmitterDesc pd{};
        pd.simulation = myx::ParticleSimulationMode::Gpu;
        pd.capacity = capacity;
        pd.seed = 5;
        pd.position = M3_VEC3(0.0f, 0.0f, -2.0f);
        pd.emitting = false;
        pd.lifetime_min = pd.lifetime_max = 100.0f;
        pd.color_begin_min = {1.0f, 0.0f, 0.0f, 1.0f};
        pd.color_begin_max = {1.0f, 0.0f, 0.0f, 1.0f};
        pd.color_end_min = {1.0f, 0.0f, 0.0f, 1.0f};
        pd.color_end_max = {1.0f, 0.0f, 0.0f, 1.0f};
        return pd;
    };

    /* (A) no historical debt inheritance, also across emitter destruction. */
    {
        MyxRenderer renderer(4, 4);
        MyxRendererBackend description = m3_gles_renderer_backend(&config);
        description.present_frame = count_presented_frame;
        CHECK(renderer.set_backend(description));
        renderer.set_scene(scene);
        renderer.set_camera(camera);
        renderer.set_lighting(&lighting);
        /* A CPU emitter keeps the particle system alive while time passes
         * with no GPU emitters at all. */
        myx::ParticleEmitterDesc cpu_pd = gpu_desc(4);
        cpu_pd.simulation = myx::ParticleSimulationMode::Cpu;
        myx::ParticleEmitter *cpu = renderer.particles().create_emitter(cpu_pd);
        CHECK(cpu != nullptr);
        for (int i = 0; i < 3; ++i) {
            renderer.update_effects(1.0f);
            CHECK(renderer.render() >= 0);
        }
        CHECK(fake.tf_begin_count == 0);
        myx::ParticleEmitter *e1 = renderer.particles().create_emitter(gpu_desc(16));
        CHECK(e1 && e1->burst(1) == 1);
        renderer.update_effects(0.016f);
        const int tf_before = fake.tf_begin_count;
        CHECK(renderer.render() >= 0);
        CHECK(e1->gpu_simulated());
        /* First GPU update: exactly this tick's dt, one substep. A global
         * accumulator would replay the preceding 3s (capped 2s, ~41 steps). */
        CHECK(fake.tf_begin_count - tf_before == 1);
        CHECK(std::fabs(fake.last_uniform1f_for("uDt") - 0.016f) < 1e-5f);

        /* Destroy the only GPU emitter, advance 2 more seconds (fallback
         * style time passage), then create a fresh one: still no debt. */
        renderer.particles().destroy_emitter(e1);
        for (int i = 0; i < 2; ++i) {
            renderer.update_effects(1.0f);
            CHECK(renderer.render() >= 0);
        }
        myx::ParticleEmitter *e2 = renderer.particles().create_emitter(gpu_desc(16));
        CHECK(e2 && e2->burst(1) == 1);
        renderer.update_effects(0.016f);
        const int tf_before2 = fake.tf_begin_count;
        CHECK(renderer.render() >= 0);
        CHECK(fake.tf_begin_count - tf_before2 == 1);
        CHECK(std::fabs(fake.last_uniform1f_for("uDt") - 0.016f) < 1e-5f);
        renderer.particles().destroy_emitter(e2);
        renderer.particles().destroy_emitter(cpu);
    }

    /* (B) burst forwarding counts accepted spawns only. */
    {
        MyxRenderer renderer(4, 4);
        MyxRendererBackend description = m3_gles_renderer_backend(&config);
        description.present_frame = count_presented_frame;
        CHECK(renderer.set_backend(description));
        renderer.set_scene(scene);
        renderer.set_camera(camera);
        renderer.set_lighting(&lighting);
        myx::ParticleEmitter *e = renderer.particles().create_emitter(gpu_desc(16));
        CHECK(e && e->burst(14) == 14);
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(fake.last_uniform1f_for("uSpawnCount") == 14.0f);
        /* Pool has 2 slots left: burst(10) accepts 2; the GPU must be told
         * 2, not the requested 10 (which would desync GPU vs shadow). */
        CHECK(e->burst(10) == 2);
        CHECK(e->alive_count() == 16);
        renderer.update_effects(0.016f);
        CHECK(renderer.render() >= 0);
        CHECK(fake.last_uniform1f_for("uSpawnCount") == 2.0f);
        renderer.particles().destroy_emitter(e);
    }

    m3_camera_destroy(camera);
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
    m3_scene_destroy(scene);
}

int main() {
    test_capabilities_and_direct_backend();
    test_renderer_integration_and_fallback();
    test_cubemap_sky_lifetime();
    test_gpu_particles_transform_feedback();
    test_gpu_particle_regressions();
    test_gpu_particle_clear_and_resync();
    test_gpu_debt_and_burst_regressions();
    std::puts("GLES backend tests passed");
    return 0;
}
