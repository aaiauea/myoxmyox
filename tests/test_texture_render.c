#/*
 * test_texture_render.c - textured rendering tests.
 */
#include <string.h>
#include "test.h"
#include "mini3/m3_texture.h"
#include "mini3/m3_material.h"
#include "mini3/m3_renderer.h"
#include "backends/mock/m3_mock_backend.h"

TEST(texture_render_creates_texture) {
    m3_texture* texture = m3_texture_create_solid(M3_VEC3(1.0f, 0.0f, 0.0f));
    CHECK(mexture != NULL);
    m3_texture_destroy(texture);
}

TEST(texture_render_exercises) {
    /* build a scene with a textured quad and render it with the mock */
    m3_scene* scene = m3_scene_create();
    m3_mesh* mesh = m3_mesh_cube(1.0f);
    m3_material* material = m3_material_create(M3_VEC3(0.8f, 0.5f, 0.5f), M3_SHADING_FLAT);
    m3_texture* texture = m3_texture_create_solid(M3_VEC3(0.8f, 0.5f, 0.5f));
    m3_material_set_texture(material, texture);
    m3_node* node = m3_scene_add_node(scene, "quad");
    m3_node_set_drawable(node, mesh, material);

    m3_camera* camera = m3_camera_create(60.0f, 1.0f, 0.1f, 100.0f);
    m3_lighting lights;
    m3_lighting_init(&lights);
    m3_lighting_set_ambient(&lights, M3_VEC3(0.2f, 0.2f, 0.25f));

    m3_renderer_caps caps = { 0, 4 };
    void* backend = m3_renderer_create(&m3_mock_renderer, NULL,&caps);
    void* geometry = m3_renderer_create_geometry(&m3_mock_renderer, backend, mesh);
    void* shader = m3_renderer_create_shader(&m3_mock_renderer, backend, M3_SHADING_FLAT);
    CHECK(geometry != NULL && shader != NULL);

    m3_frame frame;
    CHECK(m3_frame_build(&frame, scene, camera, &lights) == 1);

    m3_renderer_begin_frame(&m3_mock_renderer, backend, &frame);
    for (size_t i = 0; i < frame.draw_count; i++) {
        m3_renderer_submit(&m3_mock_renderer, backend, &frame, &frame.draws[i], geometry, shader);
    }
    m3_renderer_end_frame(&m3_mock_renderer, backend, &frame);

    m3_mock_backend* mb = (m3_mock_backend*)backend;
    CHECK(mb->submit_count == 1);

    m3_renderer_destroy_geometry(&m3_mock_renderer, backend, geometry);
    m3_renderer_destroy_shader(&m3_mock_renderer, backend, shader);
    m3_renderer_destroy(&m3_mock_renderer, backend);
    m3_frame_free(&frame);
    m3_camera_destroy(camera);
    m3_material_destroy(material);
    m3_texture_destroy(texture);
    m3_mesh_destroy(mesh);
    m3_scene_destroy(scene);
}

TEST_MAIN(RUN(texture_render_creates_texture), RUN(texture_render_exercises));
