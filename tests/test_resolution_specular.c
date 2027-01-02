/*
 * test_resolution_specular.c - resolution/aspect/DPI and Blinn-Phong specular.
 */
#include "test.h"
#include "mini3/m3_viewport.h"
#include "mini3/m3_renderer.h"
#include "../backends/software/m3_software.h"
#include <string.h>

/* ---------------- viewport / resolution / DPI ---------------- */

TEST(viewport_shapes_and_density) {
    m3_viewport v;
    CHECK(m3_viewport_init(&v, 1920, 1080, 1.0f) == 1);
    CHECK(v.physical_width == 1920 && v.physical_height == 1080);
    CHECK(v.logical_width == 1920 && v.logical_height == 1080);
    CHECK_NEAR(m3_viewport_aspect(&v), 1920.0f / 1080.0f, 1e-6f);
    CHECK(m3_viewport_valid(&v));

    /* portrait, square, ultrawide, and an unusual aspect all work */
    CHECK(m3_viewport_init(&v, 1080, 1920, 1.0f) == 1);
    CHECK_NEAR(m3_viewport_aspect(&v), 1080.0f / 1920.0f, 1e-6f);
    CHECK(m3_viewport_init(&v, 1000, 1000, 1.0f) == 1);
    CHECK_NEAR(m3_viewport_aspect(&v), 1.0f, 1e-6f);
    CHECK(m3_viewport_init(&v, 3440, 1440, 1.0f) == 1);
    CHECK_NEAR(m3_viewport_aspect(&v), 3440.0f / 1440.0f, 1e-6f);
    CHECK(m3_viewport_init(&v, 731, 389, 1.0f) == 1);
    CHECK_NEAR(m3_viewport_aspect(&v), 731.0f / 389.0f, 1e-6f);

    /* DPI: physical pixels stay the render resolution; logical units shrink */
    CHECK(m3_viewport_init(&v, 2880, 1800, 3.0f) == 1);
    CHECK(v.physical_width == 2880 && v.physical_height == 1800);
    CHECK(v.logical_width == 960 && v.logical_height == 600);
    CHECK_NEAR(m3_viewport_aspect(&v), 2880.0f / 1800.0f, 1e-6f);

    /* runtime resize keeps density and updates both spaces */
    CHECK(m3_viewport_set_framebuffer(&v, 1800, 2880) == 1); /* rotate to portrait */
    CHECK(v.physical_width == 1800 && v.physical_height == 2880);
    CHECK(v.logical_width == 600 && v.logical_height == 960);
    CHECK(m3_viewport_set_density(&v, 2.0f) == 1);
    CHECK(v.logical_width == 900 && v.logical_height == 1440);
    CHECK(m3_viewport_set_logical(&v, 500, 700) == 1);
    CHECK(v.logical_width == 500 && v.logical_height == 700);

    /* invalid input is rejected and leaves the viewport unchanged */
    m3_viewport before = v;
    float a = m3_viewport_aspect(&v);
    CHECK(m3_viewport_set_framebuffer(&v, 0, 100) == 0);
    CHECK(m3_viewport_set_framebuffer(&v, -5, 100) == 0);
    CHECK(m3_viewport_set_framebuffer(&v, 100, 0) == 0);
    CHECK(m3_viewport_set_framebuffer(&v, 100000, 100) == 0);
    CHECK(m3_viewport_set_density(&v, 0.0f) == 0);
    CHECK(m3_viewport_set_density(&v, -1.0f) == 0);
    CHECK(m3_viewport_set_logical(&v, 0, 10) == 0);
    CHECK(memcmp(&before, &v, sizeof(v)) == 0);
    CHECK_NEAR(m3_viewport_aspect(&v), a, 1e-6f);

    /* init rejects invalid sizes and zeroes the output */
    CHECK(m3_viewport_init(&v, 0, 0, 1.0f) == 0);
    CHECK(m3_viewport_valid(&v) == 0);
    CHECK_NEAR(m3_viewport_aspect(&v), 1.0f, 0.0f);
    CHECK(m3_viewport_init(&v, 1280, 720, 0.0f) == 0);
    CHECK(m3_viewport_init(NULL, 1280, 720, 1.0f) == 0);
}

TEST(viewport_coordinates_and_camera) {
    m3_viewport v;
    CHECK(m3_viewport_init(&v, 2880, 1800, 2.0f) == 1);
    float x = 0, y = 0;
    CHECK(m3_viewport_physical_to_logical(&v, 1000, 600, &x, &y) == 1);
    CHECK_NEAR(x, 500.0f, 1e-4f);
    CHECK_NEAR(y, 300.0f, 1e-4f);
    CHECK(m3_viewport_logical_to_physical(&v, 500, 300, &x, &y) == 1);
    CHECK_NEAR(x, 1000.0f, 1e-4f);
    CHECK_NEAR(y, 600.0f, 1e-4f);
    float nx = 0, ny = 0;
    CHECK(m3_viewport_logical_to_ndc(&v, 0, 0, &nx, &ny) == 1);
    CHECK_NEAR(nx, -1.0f, 1e-5f);
    CHECK_NEAR(ny, 1.0f, 1e-5f);
    CHECK(m3_viewport_logical_to_ndc(&v, 1440, 900, &nx, &ny) == 1);
    CHECK_NEAR(nx, 1.0f, 1e-5f);
    CHECK_NEAR(ny, -1.0f, 1e-5f);
    CHECK(m3_viewport_physical_to_logical(&v, NAN, 0, &x, &y) == 0);
    CHECK(m3_viewport_logical_to_physical(&v, 0, 0, NULL, &y) == 0);

    /* camera aspect follows physical resolution, not logical size or density */
    m3_camera* cam = m3_camera_create(60.0f, 1.0f, 0.1f, 100.0f);
    CHECK(m3_viewport_init(&v, 1080, 1920, 3.0f) == 1);
    CHECK(m3_viewport_apply_camera(&v, cam) == 1);
    CHECK_NEAR(m3_camera_aspect(cam), 1080.0f / 1920.0f, 1e-6f);
    m3_mat4 p = m3_camera_projection(cam);
    float f = 1.0f / tanf(60.0f * M3_PI / 180.0f * 0.5f);
    CHECK_NEAR(p.m[0], f / (1080.0f / 1920.0f), 1e-4f);
    CHECK_NEAR(p.m[5], f, 1e-4f);

    CHECK(m3_camera_set_viewport_size(cam, 3440, 1440) == 1);
    CHECK_NEAR(m3_camera_aspect(cam), 3440.0f / 1440.0f, 1e-6f);
    /* invalid values do not disturb a valid camera */
    CHECK(m3_camera_set_viewport_size(cam, 0, 720) == 0);
    CHECK(m3_camera_set_viewport_size(cam, 1280, -1) == 0);
    CHECK_NEAR(m3_camera_aspect(cam), 3440.0f / 1440.0f, 1e-6f);
    m3_camera_set_aspect(cam, -2.0f);
    CHECK_NEAR(m3_camera_aspect(cam), 3440.0f / 1440.0f, 1e-6f);
    m3_camera_set_aspect(cam, 0.0f);
    CHECK_NEAR(m3_camera_aspect(cam), 3440.0f / 1440.0f, 1e-6f);
    m3_camera_set_aspect(cam, NAN);
    CHECK_NEAR(m3_camera_aspect(cam), 3440.0f / 1440.0f, 1e-6f);
    m3_camera_set_fov(cam, 0.0f);
    CHECK_NEAR(m3_camera_fov(cam), 60.0f, 1e-6f);
    m3_camera_set_fov(cam, 200.0f);
    CHECK_NEAR(m3_camera_fov(cam), 60.0f, 1e-6f);
    m3_camera_set_near_far(cam, 0.0f, 10.0f);
    CHECK_NEAR(m3_camera_near(cam), 0.1f, 1e-6f);
    m3_camera_set_near_far(cam, 5.0f, 4.0f);
    CHECK_NEAR(m3_camera_near(cam), 0.1f, 1e-6f);
    m3_camera_destroy(cam);
    CHECK(m3_viewport_apply_camera(NULL, NULL) == 0);
}

TEST(runtime_resize_and_invalid_dimensions) {
    const m3_renderer_interface* r = m3_software_renderer_get_interface();
    m3_software* b = m3_software_create();
    CHECK(b != NULL);
    /* arbitrary sizes, including portrait, square, ultrawide and odd values */
    const int sizes[][2] = { {64, 48}, {48, 64}, {64, 64}, {160, 40}, {73, 91} };
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); i++) {
        CHECK(m3_renderer_resize(r, b, sizes[i][0], sizes[i][1]));
        int w = 0, h = 0;
        m3_software_viewport_size(b, &w, &h);
        CHECK(w == sizes[i][0] && h == sizes[i][1]);
        m3_frame f;
        memset(&f, 0, sizeof(f));
        f.view = m3_mat4_identity();
        f.proj = m3_mat4_perspective(60.0f, (float)w / (float)h, 0.1f, 100.0f);
        m3_lighting_init(&f.lights);
        r->begin_frame(b, &f);
        r->end_frame(b, &f);
        /* resized framebuffer is initialized, never stale or uninitialized */
        float px[3] = {9, 9, 9};
        CHECK(m3_software_get_pixel(b, w / 2, h / 2, px));
        CHECK_NEAR(px[0], 0.03f, 0.001f);
        CHECK(m3_software_get_pixel(b, w - 1, h - 1, px));
    }
    /* invalid sizes are rejected and keep the previous framebuffer intact */
    int w0 = 0, h0 = 0;
    m3_software_viewport_size(b, &w0, &h0);
    CHECK(!m3_renderer_resize(r, b, 0, 10));
    CHECK(!m3_renderer_resize(r, b, 10, -3));
    CHECK(!m3_renderer_resize(r, b, 100000, 100000));
    CHECK(!m3_renderer_set_viewport(r, b, -1, 0, 10, 10));
    CHECK(!m3_renderer_set_viewport(r, b, 0, 0, 0, 0));
    int w1 = 0, h1 = 0;
    m3_software_viewport_size(b, &w1, &h1);
    CHECK(w1 == w0 && h1 == h0);
    /* resizing to the same size keeps existing contents */
    float before[3], after[3];
    CHECK(m3_software_get_pixel(b, w1 / 2, h1 / 2, before));
    CHECK(m3_renderer_resize(r, b, w1, h1));
    CHECK(m3_software_get_pixel(b, w1 / 2, h1 / 2, after));
    CHECK(before[0] == after[0] && before[1] == after[1] && before[2] == after[2]);
    m3_software_destroy(b);
    CHECK(!m3_renderer_resize(r, NULL, 10, 10));

    m3_renderer_caps caps;
    memset(&caps, 0, sizeof(caps));
    caps.flags = M3_RENDERER_CAP_SPECULAR | M3_RENDERER_CAP_POINT_LIGHTS;
    CHECK(m3_renderer_capabilities(&caps) ==
          (M3_RENDERER_CAP_SPECULAR | M3_RENDERER_CAP_POINT_LIGHTS));
    CHECK(m3_renderer_capabilities(NULL) == 0);
}

/* ---------------- specular lighting / material defaults ---------------- */

TEST(material_specular_defaults_and_validation) {
    m3_material* m = m3_material_create(M3_VEC3(0.8f, 0.4f, 0.2f), M3_SHADING_FLAT);
    CHECK(m != NULL);
    /* defaults: specular disabled, black color, finite shadowed shininess */
    CHECK_NEAR(m3_material_specular_strength(m), 0.0f, 0.0f);
    m3_vec3 sc = m3_material_specular(m);
    CHECK_NEAR(sc.x, 0.0f, 0.0f); CHECK_NEAR(sc.y, 0.0f, 0.0f); CHECK_NEAR(sc.z, 0.0f, 0.0f);
    CHECK_NEAR(m3_material_shininess(m), M3_MATERIAL_DEFAULT_SHININESS, 0.0f);
    m3_material_set_specular(m, M3_VEC3(1.0f, 0.9f, 0.8f));
    m3_material_set_specular_strength(m, 0.75f);
    m3_material_set_shininess(m, 16.0f);
    sc = m3_material_specular(m);
    CHECK_NEAR(sc.x, 1.0f, 0.0f); CHECK_NEAR(sc.y, 0.9f, 0.0f); CHECK_NEAR(sc.z, 0.8f, 0.0f);
    CHECK_NEAR(m3_material_specular_strength(m), 0.75f, 0.0f);
    CHECK_NEAR(m3_material_shininess(m), 16.0f, 0.0f);
    /* invalid values are ignored */
    m3_material_set_specular_strength(m, -1.0f);
    m3_material_set_specular_strength(m, NAN);
    CHECK_NEAR(m3_material_specular_strength(m), 0.75f, 0.0f);
    m3_material_set_shininess(m, 0.0f); /* clamped to 1 */
    CHECK_NEAR(m3_material_shininess(m), 1.0f, 0.0f);
    m3_material_set_shininess(m, NAN);
    CHECK_NEAR(m3_material_shininess(m), 1.0f, 0.0f);
    m3_material_set_specular(m, M3_VEC3(NAN, 0.0f, 0.0f));
    sc = m3_material_specular(m);
    CHECK_NEAR(sc.x, 1.0f, 0.0f);
    /* NULL tolerance */
    m3_material_set_specular(NULL, M3_VEC3(1, 1, 1));
    m3_material_set_specular_strength(NULL, 1.0f);
    m3_material_set_shininess(NULL, 4.0f);
    CHECK_NEAR(m3_material_specular_strength(NULL), 0.0f, 0.0f);
    CHECK_NEAR(m3_material_shininess(NULL), M3_MATERIAL_DEFAULT_SHININESS, 0.0f);
    m3_material_destroy(m);
}

/* One front-facing triangle whose centroid is (0, -1/3, -2), normal +Z. */
static m3_software* specular_render(const m3_lighting* lights, m3_mat4 view,
                                    m3_vec3 spec_color, float strength, float shininess,
                                    int shader_mode, float out_rgb[3]) {
    const m3_renderer_interface* r = m3_software_renderer_get_interface();
    m3_software* b = m3_software_create();
    if (!b) return NULL;
    m3_software_viewport_size(b, NULL, NULL);
    if (!r->set_viewport(b, 0, 0, 48, 48)) { m3_software_destroy(b); return NULL; }
    const m3_vec3 p[3] = { M3_VEC3(-1, -1, -2), M3_VEC3(1, -1, -2), M3_VEC3(0, 1, -2) };
    const uint32_t ix[3] = { 0, 1, 2 };
    m3_mesh_desc d = {0};
    d.positions = p; d.indices = ix; d.vertex_count = 3; d.index_count = 3;
    m3_mesh* mesh = m3_mesh_create(&d);
    m3_material* mat = m3_material_create(M3_VEC3(0.0f, 0.0f, 0.0f), (m3_shading_mode)shader_mode);
    m3_material_set_specular(mat, spec_color);
    m3_material_set_specular_strength(mat, strength);
    m3_material_set_shininess(mat, shininess);
    m3_frame f = {0};
    f.view = view;
    f.proj = m3_mat4_perspective(60.0f, 1.0f, 0.1f, 50.0f);
    if (lights) f.lights = *lights; else m3_lighting_init(&f.lights);
    m3_draw_item item = { mesh, mat, m3_mat4_identity() };
    void* g = r->create_geometry(b, mesh);
    void* s = r->create_shader(b, (m3_shading_mode)shader_mode);
    r->begin_frame(b, &f);
    r->submit(b, &f, &item, g, s);
    r->end_frame(b, &f);
    CHECK(m3_software_get_pixel(b, 24, 24, out_rgb));
    r->destroy_shader(b, s);
    r->destroy_geometry(b, g);
    m3_material_destroy(mat);
    m3_mesh_destroy(mesh);
    return b;
}

static m3_mat4 camera_at(m3_vec3 eye, m3_vec3 target) {
    return m3_mat4_look_at(eye, target, M3_VEC3(0, 1, 0));
}

TEST(specular_directional_camera_dependent) {
    m3_lighting l;
    m3_lighting_init(&l);
    CHECK(m3_lighting_add_directional(&l, M3_VEC3(0, 0, 1), M3_VEC3(1, 1, 1)) == 0);
    float on_axis[3], off_axis[3], disabled[3];
    /* camera straight in front: N == L == H == V -> full highlight */
    m3_software* b = specular_render(&l, camera_at(M3_VEC3(0, -1.0f / 3.0f, 0),
                                                   M3_VEC3(0, -1.0f / 3.0f, -2)),
                                     M3_VEC3(1, 1, 1), 0.5f, 8.0f, M3_SHADING_FLAT, on_axis);
    m3_software_destroy(b);
    CHECK_NEAR(on_axis[0], 0.5f, 0.02f);
    CHECK_NEAR(on_axis[1], 0.5f, 0.02f);
    CHECK_NEAR(on_axis[2], 0.5f, 0.02f);

    /* camera moved sideways: highlight drops with the half-vector angle */
    m3_mat4 side = camera_at(M3_VEC3(2, -1.0f / 3.0f, 0), M3_VEC3(0, -1.0f / 3.0f, -2));
    b = specular_render(&side, side, M3_VEC3(1, 1, 1), 0.5f, 8.0f, M3_SHADING_FLAT, off_axis);
    m3_software_destroy(b);
    CHECK(off_axis[0] > 0.05f && off_axis[0] < on_axis[0] - 0.05f);

    /* camera behind the surface: no specular at all */
    float behind[3];
    b = specular_render(&l, camera_at(M3_VEC3(0, -1.0f / 3.0f, -4),
                                      M3_VEC3(0, -1.0f / 3.0f, -2)),
                        M3_VEC3(1, 1, 1), 0.5f, 8.0f, M3_SHADING_FLAT, behind);
    m3_software_destroy(b);
    CHECK_NEAR(behind[0], 0.0f, 0.001f);

    /* default (strength 0) adds nothing: diffuse-only material stays black */
    b = specular_render(&l, camera_at(M3_VEC3(0, -1.0f / 3.0f, 0),
                                      M3_VEC3(0, -1.0f / 3.0f, -2)),
                        M3_VEC3(1, 1, 1), 0.0f, 8.0f, M3_SHADING_FLAT, disabled);
    m3_software_destroy(b);
    CHECK_NEAR(disabled[0], 0.0f, 0.001f);

    /* Gouraud mode also produces the per-vertex highlight */
    float gouraud[3];
    b = specular_render(&l, camera_at(M3_VEC3(0, -1.0f / 3.0f, 0),
                                      M3_VEC3(0, -1.0f / 3.0f, -2)),
                        M3_VEC3(1, 1, 1), 0.5f, 8.0f, M3_SHADING_GOURAUD, gouraud);
    m3_software_destroy(b);
    CHECK(gouraud[0] > 0.1f);

    /* higher shininess narrows the highlight */
    float sharp[3];
    b = specular_render(&side, side, M3_VEC3(1, 1, 1), 0.5f, 64.0f, M3_SHADING_FLAT, sharp);
    m3_software_destroy(b);
    CHECK(sharp[0] < off_axis[0]);
}

TEST(specular_point_light_attenuation) {
    m3_lighting l;
    m3_lighting_init(&l);
    /* point light directly at the camera axis, 2 world units away */
    CHECK(m3_lighting_add_point(&l, M3_VEC3(0, -1.0f / 3.0f, 0), M3_VEC3(1, 1, 1),
                                1.0f, 1.0f, 0.0f) == 0);
    m3_mat4 view = camera_at(M3_VEC3(0, -1.0f / 3.0f, 0), M3_VEC3(0, -1.0f / 3.0f, -2));
    float c[3];
    m3_software* b = specular_render(&l, view, M3_VEC3(1, 1, 1), 0.6f, 8.0f,
                                     M3_SHADING_FLAT, c);
    m3_software_destroy(b);
    /* distance 2, attenuation 1/(1+2) = 1/3 -> 0.6 * 1/3 = 0.2 */
    CHECK_NEAR(c[0], 0.2f, 0.02f);

    /* a farther light with the same coefficients gives a weaker highlight */
    m3_lighting far;
    m3_lighting_init(&far);
    CHECK(m3_lighting_add_point(&far, M3_VEC3(0, -1.0f / 3.0f, 2), M3_VEC3(1, 1, 1),
                                1.0f, 1.0f, 0.0f) == 0);
    float cfar[3];
    b = specular_render(&far, view, M3_VEC3(1, 1, 1), 0.6f, 8.0f, M3_SHADING_FLAT, cfar);
    m3_software_destroy(b);
    CHECK(cfar[0] > 0.0f && cfar[0] < c[0]);

    /* quadratic term attenuates too */
    m3_lighting quad;
    m3_lighting_init(&quad);
    CHECK(m3_lighting_add_point(&quad, M3_VEC3(0, -1.0f / 3.0f, 0), M3_VEC3(1, 1, 1),
                                1.0f, 0.0f, 1.0f) == 0);
    float cq[3];
    b = specular_render(&quad, view, M3_VEC3(1, 1, 1), 0.6f, 8.0f, M3_SHADING_FLAT, cq);
    m3_software_destroy(b);
    /* 1/(1+4) = 0.2 -> 0.6 * 0.2 = 0.12 */
    CHECK_NEAR(cq[0], 0.12f, 0.02f);
}

TEST(unlit_and_alpha_blend_software) {
    const m3_renderer_interface* r = m3_software_renderer_get_interface();
    m3_software* b = m3_software_create();
    CHECK(r->set_viewport(b, 0, 0, 32, 32));
    const m3_vec3 p[3] = { M3_VEC3(-1, -1, -2), M3_VEC3(1, -1, -2), M3_VEC3(0, 1, -2) };
    const uint32_t ix[3] = { 0, 1, 2 };
    m3_mesh_desc d = {0};
    d.positions = p; d.indices = ix; d.vertex_count = 3; d.index_count = 3;
    m3_mesh* mesh = m3_mesh_create(&d);
    m3_frame f = {0};
    f.view = m3_mat4_identity();
    f.proj = m3_mat4_perspective(60.0f, 1.0f, 0.1f, 50.0f);
    m3_lighting_init(&f.lights);
    void* g = r->create_geometry(b, mesh);
    void* shader = r->create_shader(b, M3_SHADING_UNLIT);
    CHECK(shader != NULL);

    /* unlit ignores lights: diffuse * vertex color, plus emissive */
    m3_material* mat = m3_material_create(M3_VEC3(0.5f, 0.25f, 0.0f), M3_SHADING_UNLIT);
    m3_draw_item item = { mesh, mat, m3_mat4_identity() };
    r->begin_frame(b, &f);
    r->submit(b, &f, &item, g, shader);
    r->end_frame(b, &f);
    float c[3];
    CHECK(m3_software_get_pixel(b, 16, 16, c));
    CHECK_NEAR(c[0], 0.5f, 0.02f);
    CHECK_NEAR(c[1], 0.25f, 0.02f);
    CHECK_NEAR(c[2], 0.0f, 0.02f);

    /* alpha blend over the clear color, no depth write */
    CHECK(m3_material_set_opacity(mat, 0.5f) == 1);
    m3_material_set_blend_mode(mat, M3_BLEND_ALPHA);
    CHECK(m3_material_blend_mode(mat) == M3_BLEND_ALPHA);
    r->begin_frame(b, &f);
    r->submit(b, &f, &item, g, shader);
    r->end_frame(b, &f);
    CHECK(m3_software_get_pixel(b, 16, 16, c));
    CHECK_NEAR(c[0], 0.5f * 0.5f + 0.03f * 0.5f, 0.02f);
    m3_material_destroy(mat);
    r->destroy_shader(b, shader);
    r->destroy_geometry(b, g);
    m3_mesh_destroy(mesh);
    m3_software_destroy(b);
}

TEST_MAIN(RUN(viewport_shapes_and_density), RUN(viewport_coordinates_and_camera),
          RUN(runtime_resize_and_invalid_dimensions),
          RUN(material_specular_defaults_and_validation),
          RUN(specular_directional_camera_dependent),
          RUN(specular_point_light_attenuation),
          RUN(unlit_and_alpha_blend_software));
