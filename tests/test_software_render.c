/*
 * test_software_render.c - end-to-end software renderer tests.
 *
 * Renders the rotating, lit cube through the FULL mini3 pipeline:
 * scene -> frame -> software backend -> framebuffer -> checks.
 */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "test.h"
#include "mini3/m3_renderer.h"
#include "../backends/software/m3_software.h"

#define REF_W 96
#define REF_H 96

/* Builds the rotating-lit-cube scene and renders one frame. */
static m3_software* render_cube(float rotation_deg, m3_shading_mode mode) {
    const m3_renderer_interface* renderer = m3_software_renderer_get_interface();

    m3_scene* scene = m3_scene_create();
    m3_mesh* mesh = m3_mesh_cube(1.0f);
    m3_material* material = m3_material_create(M3_VEC3(0.85f, 0.55f, 0.45f), mode);
    m3_node* cube = m3_scene_add_node(scene, "cube");
    m3_node_set_drawable(cube, mesh, material);
    m3_node_set_rotation_euler(cube, 0.0f, rotation_deg * M3_PI / 180.0f, 0.0f);

    m3_camera* camera = m3_camera_create(45.0f, 1.0f, 0.1f, 100.0f);
    m3_camera_look_at(camera, M3_VEC3(0.0f, 1.4f, 4.0f), M3_VEC3(0.0f, 0.0f, 0.0f), M3_VEC3(0.0f, 1.0f, 0.0f));

    m3_lighting lights;
    m3_lighting_init(&lights);
    m3_lighting_set_ambient(&lights, M3_VEC3(0.22f, 0.22f, 0.3f));
    m3_lighting_add_directional(&lights, M3_VEC3(0.4f, 1.0f, 0.6f), M3_VEC3(1.0f, 0.95f, 0.9f));

    m3_frame frame;
    m3_frame_build(&frame, scene, camera, &lights);

    m3_software* backend = (m3_software*)renderer->create(NULL, NULL);
    renderer->set_viewport(backend, 0, 0, REF_W, REF_H);
    void* geometry = renderer->create_geometry(backend, mesh);
    void* shader = renderer->create_shader(backend, mode);
    renderer->begin_frame(backend, &frame);
    for (size_t i = 0; i < frame.draw_count; i++) {
        renderer->submit(backend, &frame, &frame.draws[i], geometry, shader);
    }
    renderer->end_frame(backend, &frame);

    m3_frame_free(&frame);
    renderer->destroy_geometry(backend, geometry);
    renderer->destroy_shader(backend, shader);
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
    m3_camera_destroy(camera);
    m3_scene_destroy(scene);
    return backend;
}

static float pixel_brightness(m3_software* backend, int x, int y) {
    float rgb[3] = { 0, 0, 0 };
    m3_software_get_pixel(backend, x, y, rgb);
    return (rgb[0] + rgb[1] + rgb[2]) / 3.0f;
}

TEST(cube_renders_nontrivial_output) {
    m3_software* backend = render_cube(0.0f, M3_SHADING_GOURAUD);
    CHECK(backend != NULL);
    size_t nontrivial = m3_software_nontrivial_pixel_count(backend);
    CHECK(nontrivial > 100);
    renderer->destroy(backend);
}

TEST(cube_rotation_changes_pixels) {
    m3_software* a = render_cube(0.0f, M3_SHADING_GOURAUD);
    m3_software* b = render_cube(45.0f, M3_SHADING_GOURAUD);
    CHECK(differing_pixels(a, b) > 50);
    renderer->destroy(a);
    renderer->destroy(b);
}

TEST(shading_modes_differ) {
    m3_software* flat = render_cube(0.0f, M3_SHADING_FLAT);
    m3_software* gouraud = render_cube(0.0f, M3_SHADING_GOURAUD);
    CHECK(differing_pixels(flat, gouraud) > 10);
    renderer->destroy(flat);
    renderer->destroy(gouraud);
}

TEST(unlit_mode) {
    m3_software* unlit = render_cube(0.0f, M3_SHADING_UNLIT);
    CHECK(unlit != NULL);
    renderer->destroy(unlit);
}

TEST_MAIN(RUN(cube_renders_nontrivial_output), RUN(cube_rotation_changes_pixels),
          RUN(shading_modes_differ), RUN(unlit_mode));
