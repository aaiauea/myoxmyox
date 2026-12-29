// SPDX-License-Identifier: GPL-3.0-only
#include "gles/m3_gles_backend.h"
#include "myx_renderer.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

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
    MyxGLenum last_index_type = 0;
    int texture_uploads = 0;
    int deleted_buffers = 0;
    int deleted_vaos = 0;
    int deleted_textures = 0;
    int deleted_programs = 0;
    int clear_count = 0;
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
    static void bind_buffer(MyxGLenum, MyxGLuint) {}
    static void buffer_data(MyxGLenum, MyxGLsizeiptr, const void *, MyxGLenum) {
        ++active->buffer_uploads;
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
    static MyxGLint get_uniform_location(MyxGLuint, const MyxGLchar *) { return 1; }
    static void uniform1i(MyxGLint, MyxGLint) {}
    static void uniform3f(MyxGLint, MyxGLfloat, MyxGLfloat, MyxGLfloat) {}
    static void uniform4f(MyxGLint, MyxGLfloat, MyxGLfloat, MyxGLfloat, MyxGLfloat) {}
    static void uniform3fv(MyxGLint, MyxGLsizei, const MyxGLfloat *) {}
    static void uniform_matrix4fv(MyxGLint, MyxGLsizei, MyxGLboolean, const MyxGLfloat *) {}
    static void gen_textures(MyxGLsizei count, MyxGLuint *out) { ids(count, out); }
    static void delete_textures(MyxGLsizei, const MyxGLuint *) { ++active->deleted_textures; }
    static void bind_texture(MyxGLenum, MyxGLuint texture) { active->bound_texture = texture; }
    static void active_texture(MyxGLenum) {}
    static void tex_image_2d(MyxGLenum, MyxGLint, MyxGLint, MyxGLsizei, MyxGLsizei,
                             MyxGLint, MyxGLenum, MyxGLenum, const void *) {
        ++active->texture_uploads;
    }
    static void tex_parameteri(MyxGLenum, MyxGLenum, MyxGLint) {}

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

int main() {
    test_capabilities_and_direct_backend();
    test_renderer_integration_and_fallback();
    test_cubemap_sky_lifetime();
    std::puts("GLES backend tests passed");
    return 0;
}
