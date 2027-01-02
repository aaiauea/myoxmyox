/* test_frame.c - frame tests */
#include "test.h"
#include "mini3/m3_frame.h"
#include "mini3/m3_scene.h"
#include "mini3/m3_camera.h"
#include "mini3/m3_material.h"
#include "mini3/m3_mesh.h"
#include <string.h>

TEST(frame_builds_draws_from_scene) {
    m3_scene* scene = m3_scene_create();
    m3_mesh* cube = m3_mesh_cube(1.0f);
    m3_material* material = m3_material_create(M3_VEC3(0.8f, 0.5f, 0.5f), M3_SHADING_GOURAUD);
    m3_node* a = m3_scene_add_node(scene, "a");
    m3_node* b = m3_scene_add_node(scene, "b");
    m3_node_set_drawable(a, cube, material);
    m3_node_set_drawable(b, cube, material);
    m3_camera* camera = m3_camera_create(60.0f, 1.0f, 0.1f, 100.0f);
    m3_lighting lights;
    m3_lighting_init(&lights);
    m3_frame frame;
    CHECK(m3_frame_build(&frame, scene, camera, &lights) == 1);
    CHECK(frame.draw_count == 2);
    /* appended in walk order — root first, then children in order) */
    CHECK(frame.draws[0].mesh == cube);
    CHECK(frame.draws[0].material == material);
    CHECK_NEAR(frame.draws[0].model.m[12], 0.0f, 1e-4f);
    CHECK_NEAR(frame.draws[1].model.m[12], 0.0f, 1e-4f);

    m3_frame_free(&frame);
    m3_camera_destroy(camera);
    m3_material_destroy(material);
    m3_mesh_destroy(cube);
    m3_scene_destroy(scene);
}

TEST(frame_manual_append) {
    m3_mesh* cube = m3_mesh_cube(1.0f);
    m3_material* material = m3_material_create(M3_VEC3(0.8f, 0.5f, 0.5f), M3_SHADING_GOURAUD);
    CHECK(cube != NULL && material != NULL);

    m3_frame frame;
    memset(&frame, 0, sizeof(frame));
    int ok = m3_frame_append(&frame, cube, material, m3_mat4_identity());
    CHECK(ok == 0);
    CHECK(frame.draw_count == 1);
    CHECK(frame.draws[0].material == material);
    CHECK(frame.draws[0].mesh == cube);
    /* append again */
    ok = m3_frame_append(&frame, cube, material, m3_mat4_identity());
    CHECK(ok == 0);
    CHECK(frame.draw_count == 2);

    m3_frame_free(&frame);
    m3_material_destroy(material);
    m3_mesh_destroy(cube);
}

TEST(frame_free_empty) {
    m3_frame frame;
    memset(&frame, 0, sizeof(frame));
    /* freeing an empty frame must be safe and set storage to NULL */
    m3_frame_free(&frame);
    CHECK(frame.draws == NULL);
    CHECK(frame.draw_count == 0);
}

TEST(frame_build_uses_custom_camera_matrices) {
    m3_scene* scene = m3_scene_create();
    m3_camera* camera = m3_camera_create(60.0f, 1.0f, 0.1f, 100.0f);
    m3_lighting lights;
    m3_lighting_init(&lights);

    m3_mat4 custom_view = m3_mat4_translation(M3_VEC3(1.0f, 2.0f, 3.0f));
    m3_mat4 custom_proj = m3_mat4_scale(M3_VEC3(2.0f, 0.5f, 1.0f));
    m3_camera_set_view_matrix(camera, custom_view);
    m3_camera_set_projection_matrix(camera, custom_proj);

    m3_frame frame;
    CHECK(m3_frame_build(&frame, scene, camera, &lights) == 1);
    for (int i = 0; i < 16; i++) {
        CHECK_NEAR(frame.view.m[i], custom_view.m[i], 0.0f);
        CHECK_NEAR(frame.proj.m[i], custom_proj.m[i], 0.0f);
    }
    m3_frame_free(&frame);

    /* resetting one override restores only that automatic matrix in frames */
    m3_camera_reset_view_matrix(camera);
    CHECK(m3_frame_build(&frame, scene, camera, &lights) == 1);
    m3_mat4 auto_view = m3_camera_view(camera);
    for (int i = 0; i < 16; i++) {
        CHECK_NEAR(frame.view.m[i], auto_view.m[i], 1e-6f);
        CHECK_NEAR(frame.proj.m[i], custom_proj.m[i], 0.0f);
    }
    m3_frame_free(&frame);
    m3_camera_destroy(camera);
    m3_scene_destroy(scene);
}

TEST_MAIN(RUN(frame_builds_draws_from_scene), RUN(frame_manual_append),
          RUN(frame_free_empty), RUN(frame_build_uses_custom_camera_matrices));
