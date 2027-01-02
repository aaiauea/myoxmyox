/* test_shadow.c - directional shadow mapping tests. */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include <stdlib.h>
#include "test.h"
#include "mini3/m3_renderer.h"
#include "mini3/m3_frame.h"
#include "mini3/m3_scene.h"
#include "mini3/m3_material.h"
#include "mini3/m3_geometry.h"
#include "mini3/m3_camera.h"
#include "mini3/m3_light.h"
#include "mini3/m3_shadow.h"
#include "../backends/mock/m3_mock_backend.h"
#include "../backends/software/m3_software.h"

#define W 64
#define H 64

TEST(shadow_settings_defaults_and_validators) {
    m3_shadow_settings s;
    m3_shadow_settings_init(&s);
    CHECK(s.enabled == 0);
    CHECK(s.light_index == M3_SHADOW_DEFAULT_LIGHT_INDEX);
    CHECK(s.map_size == M3_SHADOW_DEFAULT_MAP_SIZE);
    CHECK_NEAR(s.bias, M3_SHADOW_DEFAULT_BIAS, 1e-6f);
    CHECK(s.pcf_samples == M3_SHADOW_DEFAULT_PCF_SAMPLES);

    CHECK(m3_shadow_settings_set_map_size(&s, 128) == 1);
    CHECK(s.map_size == 128);
    CHECK(m3_shadow_settings_set_map_size(&s, M3_SHADOW_MIN_MAP_SIZE - 1) == 0);
    CHECK(m3_shadow_settings_set_map_size(&s, M3_SHADOW_MAX_MAP_SIZE + 1) == 0);
    CHECK(m3_shadow_settings_set_map_size(NULL, 64) == 0);

    CHECK(m3_shadow_settings_set_bias(&s, 0.01f) == 1);
    CHECK_NEAR(s.bias, 0.01f, 1e-6f);
    CHECK(m3_shadow_settings_set_bias(&s, NAN) == 0);
    CHECK(m3_shadow_settings_set_bias(&s, INFINITY) == 0);

    CHECK(m3_shadow_settings_set_pcf_samples(&s, 1) == 1);
    CHECK(s.pcf_samples == 1);
    CHECK(m3_shadow_settings_set_pcf_samples(&s, 0) == 0);
    CHECK(m3_shadow_settings_set_pcf_samples(&s, M3_SHADOW_MAX_PCF_SAMPLES + 1) == 0);
}

TEST(shadow_frame_disabled_by_default) {
    m3_scene* scene = m3_scene_create();
    m3_mesh* cube = m3_mesh_cube(1.0f);
    m3_material* mat = m3_material_create(M3_VEC3(0.8f, 0.8f, 0.8f), M3_SHADING_FLAT);
    m3_node* n = m3_scene_add_node(scene, "cube");
    m3_node_set_drawable(n, cube, mat);

    m3_camera* cam = m3_camera_create(60.0f, 1.0f, 0.1f, 100.0f);
    m3_lighting lights; m3_lighting_init(&lights);
    m3_lighting_add_directional(&lights, M3_VEC3(0.3f, 1.0f, 0.4f), M3_VEC3(1.0f, 1.0f, 1.0f));

    m3_frame frame;
    CHECK(m3_frame_build(&frame, scene, cam, &lights) == 1);

    m3_shadow_settings ss; m3_shadow_settings_init(&ss); /* disabled */
    CHECK(m3_frame_set_shadows(&frame, &ss) == 0);
    CHECK(frame.shadow_pass == 0);

    m3_frame_set_shadows(&frame, NULL);
    CHECK(frame.shadow_pass == 0);

    m3_frame_free(&frame);
    m3_camera_destroy(cam);
    m3_material_destroy(mat);
    m3_mesh_destroy(cube);
    m3_scene_destroy(scene);
}

TEST(shadow_frame_requires_directional_light_and_caster) {
    m3_scene* scene = m3_scene_create();
    m3_mesh* cube = m3_mesh_cube(1.0f);
    m3_material* mat = m3_material_create(M3_VEC3(0.8f, 0.8f, 0.8f), M3_SHADING_FLAT);
    m3_node* n = m3_scene_add_node(scene, "cube");
    m3_node_set_drawable(n, cube, mat);

    m3_camera* cam = m3_camera_create(60.0f, 1.0f, 0.1f, 100.0f);
    m3_lighting lights; m3_lighting_init(&lights); /* no directional */

    m3_frame frame;
    CHECK(m3_frame_build(&frame, scene, cam, &lights) == 1);

    m3_shadow_settings ss; m3_shadow_settings_init(&ss); ss.enabled = 1;
    CHECK(m3_frame_set_shadows(&frame, &ss) == 0);

    /* add directional light */
    m3_lighting_add_directional(&lights, M3_VEC3(0.3f, 1.0f, 0.4f), M3_VEC3(1.0f, 1.0f, 1.0f));
    /* rebuild frame */
    m3_frame_free(&frame);
    m3_frame_build(&frame, scene, cam, &lights);
    CHECK(m3_frame_set_shadows(&frame, &ss) == 1);
    CHECK(frame.shadow_pass == 1);

    /* disable caster */
    m3_node_set_cast_shadows(n, 0);
    m3_material_set_cast_shadows(mat, 0);
    m3_frame_free(&frame);
    m3_frame_build(&frame, scene, cam, &lights);
    CHECK(m3_frame_set_shadows(&frame, &ss) == 0);

    m3_frame_free(&frame);
    m3_camera_destroy(cam);
    m3_material_destroy(mat);
    m3_mesh_destroy(cube);
    m3_scene_destroy(scene);
}

TEST(shadow_light_index_clamped) {
    m3_scene* scene = m3_scene_create();
    m3_mesh* cube = m3_mesh_cube(1.0f);
    m3_material* mat = m3_material_create(M3_VEC3(0.8f, 0.8f, 0.8f), M3_SHADING_FLAT);
    m3_node* n = m3_scene_add_node(scene, "cube");
    m3_node_set_drawable(n, cube, mat);

    m3_camera* cam = m3_camera_create(60.0f, 1.0f, 0.1f, 100.0f);
    m3_lighting lights; m3_lighting_init(&lights);
    m3_lighting_add_directional(&lights, M3_VEC3(0.3f, 1.0f, 0.4f), M3_VEC3(1.0f, 1.0f, 1.0f));
    m3_lighting_add_directional(&lights, M3_VEC3(0.0f, 1.0f, 0.0f), M3_VEC3(0.5f, 0.5f, 0.5f));

    m3_frame frame;
    m3_frame_build(&frame, scene, cam, &lights);

    m3_shadow_settings ss; m3_shadow_settings_init(&ss); ss.enabled = 1; ss.light_index = 99;
    CHECK(m3_frame_set_shadows(&frame, &ss) == 1);
    CHECK(frame.shadows.light_index == 1);

    m3_frame_free(&frame);
    m3_camera_destroy(cam);
    m3_material_destroy(mat);
    m3_mesh_destroy(cube);
    m3_scene_destroy(scene);
}

static m3_software* render_shadow_scene(int shadows_enabled, int map_size, float bias, int pcf) {
    const m3_renderer_interface* r = m3_software_renderer_get_interface();
    m3_scene* scene = m3_scene_create();
    m3_mesh* plane = m3_mesh_plane(4.0f, 4.0f);
    m3_mesh* cube = m3_mesh_cube(1.0f);
    m3_material* plane_mat = m3_material_create(M3_VEC3(0.9f, 0.9f, 0.9f), M3_SHADING_FLAT);
    m3_material* cube_mat = m3_material_create(M3_VEC3(0.8f, 0.3f, 0.3f), M3_SHADING_FLAT);

    m3_node* p = m3_scene_add_node(scene, "plane");
    m3_node_set_position(p, M3_VEC3(0.0f, -1.0f, 0.0f));
    m3_node_set_drawable(p, plane, plane_mat);

    m3_node* c = m3_scene_add_node(scene, "cube");
    m3_node_set_position(c, M3_VEC3(0.0f, 1.0f, 0.0f));
    m3_node_set_drawable(c, cube, cube_mat);

    m3_camera* cam = m3_camera_create(45.0f, 1.0f, 0.1f, 100.0f);
    m3_camera_look_at(cam, M3_VEC3(0.0f, 3.0f, 6.0f), M3_VEC3(0.0f, 0.0f, 0.0f), M3_VEC3(0.0f, 1.0f, 0.0f));

    m3_lighting lights; m3_lighting_init(&lights);
    m3_lighting_set_ambient(&lights, M3_VEC3(0.2f, 0.2f, 0.25f));
    m3_lighting_add_directional(&lights, M3_VEC3(0.3f, 1.0f, 0.4f), M3_VEC3(1.0f, 0.95f, 0.9f));

    m3_frame frame;
    m3_frame_build(&frame, scene, cam, &lights);

    if (shadows_enabled) {
        m3_shadow_settings ss; m3_shadow_settings_init(&ss);
        ss.enabled = 1;
        m3_shadow_settings_set_map_size(&ss, map_size);
        m3_shadow_settings_set_bias(&ss, bias);
        m3_shadow_settings_set_pcf_samples(&ss, pcf);
        m3_frame_set_shadows(&frame, &ss);
    }

    m3_software* backend = (m3_software*)r->create(NULL, NULL);
    r->set_viewport(backend, 0, 0, W, H);
    /* create geometry/shader per draw */
    /* We'll submit all draws with per-mesh geometry */
    /* Build geometry map by walking frame draws */
    /* Simple: create geometry for each unique mesh on demand */
    /* For determinism create one geometry+shader per draw */
    void** geoms = calloc(frame.draw_count, sizeof(void*));
    void** shaders = calloc(frame.draw_count, sizeof(void*));
    for (size_t i = 0; i < frame.draw_count; i++) {
        geoms[i] = r->create_geometry(backend, frame.draws[i].mesh);
        shaders[i] = r->create_shader(backend, m3_material_shading(frame.draws[i].material));
    }
    r->begin_frame(backend, &frame);
    for (size_t i = 0; i < frame.draw_count; i++) {
        r->submit(backend, &frame, &frame.draws[i], geoms[i], shaders[i]);
    }
    r->end_frame(backend, &frame);

    for (size_t i = 0; i < frame.draw_count; i++) {
        r->destroy_geometry(backend, geoms[i]);
        r->destroy_shader(backend, shaders[i]);
    }
    free(geoms); free(shaders);
    m3_frame_free(&frame);

    /* keep backend alive; caller frees; scene cleanup now (meshes/materials still referenced? frame freed, backend pixels ok) */
    m3_camera_destroy(cam);
    m3_material_destroy(plane_mat);
    m3_material_destroy(cube_mat);
    m3_mesh_destroy(plane);
    m3_mesh_destroy(cube);
    m3_scene_destroy(scene);
    return backend;
}

TEST(shadow_software_map_generation) {
    m3_software* b = render_shadow_scene(1, 128, 0.002f, 3);
    CHECK(b != NULL);
    CHECK(m3_software_shadow_map_size(b) == 128);
    float* map = malloc(sizeof(float) * 128 * 128);
    CHECK(m3_software_read_shadow_map(b, map, 128) == 1);
    /* Not all lit: some texels should have depth < 1 */
    int less = 0;
    for (int i = 0; i < 128 * 128; i++) if (map[i] < 0.999f) less++;
    CHECK(less > 0);
    free(map);
    m3_software_destroy(b);
}

TEST(shadow_software_disabled_no_map) {
    m3_software* b = render_shadow_scene(0, 128, 0.002f, 3);
    CHECK(b != NULL);
    CHECK(m3_software_shadow_map_size(b) == 0);
    m3_software_destroy(b);
}

TEST(shadow_reception_changes_pixels) {
    m3_software* on = render_shadow_scene(1, 256, 0.002f, 3);
    m3_software* off = render_shadow_scene(0, 256, 0.002f, 3);
    CHECK(on && off);
    size_t diff = 0;
    int w, h;
    m3_software_viewport_size(on, &w, &h);
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float a[3], c[3];
            m3_software_get_pixel(on, x, y, a);
            m3_software_get_pixel(off, x, y, c);
            float d = fabsf(a[0]-c[0]) + fabsf(a[1]-c[1]) + fabsf(a[2]-c[2]);
            if (d > 0.02f) diff++;
        }
    }
    CHECK(diff > 0);
    m3_software_destroy(on);
    m3_software_destroy(off);
}

TEST(shadow_caster_receiver_controls_mock) {
    m3_scene* scene = m3_scene_create();
    m3_mesh* cube = m3_mesh_cube(1.0f);
    m3_material* mat = m3_material_create(M3_VEC3(0.8f, 0.8f, 0.8f), M3_SHADING_FLAT);
    m3_node* n = m3_scene_add_node(scene, "cube");
    m3_node_set_drawable(n, cube, mat);

    /* disable receive on material, disable cast on node */
    m3_material_set_receive_shadows(mat, 0);
    m3_node_set_cast_shadows(n, 0);

    m3_camera* cam = m3_camera_create(60.0f, 1.0f, 0.1f, 100.0f);
    m3_lighting lights; m3_lighting_init(&lights);
    m3_lighting_add_directional(&lights, M3_VEC3(0.3f, 1.0f, 0.4f), M3_VEC3(1.0f, 1.0f, 1.0f));

    m3_frame frame;
    m3_frame_build(&frame, scene, cam, &lights);
    /* combined: cast false, receive false */
    CHECK(frame.draw_count == 1);
    CHECK(frame.draws[0].cast_shadows == 0);
    CHECK(frame.draws[0].receive_shadows == 0);

    m3_renderer_caps caps = { 0, 4 };
    void* backend = m3_renderer_create(&m3_mock_renderer, NULL, &caps);
    void* geometry = m3_renderer_create_geometry(&m3_mock_renderer, backend, cube);
    void* shader = m3_renderer_create_shader(&m3_mock_renderer, backend, M3_SHADING_FLAT);
    m3_renderer_set_viewport(&m3_mock_renderer, backend, 0, 0, 64, 64);
    m3_shadow_settings ss; m3_shadow_settings_init(&ss); ss.enabled = 1;
    m3_frame_set_shadows(&frame, &ss);

    m3_renderer_begin_frame(&m3_mock_renderer, backend, &frame);
    m3_renderer_submit(&m3_mock_renderer, backend, &frame, &frame.draws[0], geometry, shader);
    m3_renderer_end_frame(&m3_mock_renderer, backend, &frame);

    m3_mock_backend* mb = (m3_mock_backend*)backend;
    CHECK(mb->last_shadow_pass == 0); /* no caster => pass disabled */
    int cs, rs;
    CHECK(m3_mock_submit_shadow_flags(mb, 0, &cs, &rs) == 0);
    CHECK(cs == 0 && rs == 0);

    m3_renderer_destroy_geometry(&m3_mock_renderer, backend, geometry);
    m3_renderer_destroy_shader(&m3_mock_renderer, backend, shader);
    m3_renderer_destroy(&m3_mock_renderer, backend);
    m3_frame_free(&frame);
    m3_camera_destroy(cam);
    m3_material_destroy(mat);
    m3_mesh_destroy(cube);
    m3_scene_destroy(scene);
}

TEST(shadow_bias_pcf_settings_accepted) {
    m3_shadow_settings s; m3_shadow_settings_init(&s);
    s.enabled = 1;
    CHECK(m3_shadow_settings_set_bias(&s, 0.005f) == 1);
    CHECK(m3_shadow_settings_set_pcf_samples(&s, 1) == 1);
    CHECK(s.pcf_samples == 1);
    CHECK(m3_shadow_settings_set_pcf_samples(&s, 8) == 1);
    CHECK(s.pcf_samples == 8);
}

TEST_MAIN(
    RUN(shadow_settings_defaults_and_validators),
    RUN(shadow_frame_disabled_by_default),
    RUN(shadow_frame_requires_directional_light_and_caster),
    RUN(shadow_light_index_clamped),
    RUN(shadow_software_map_generation),
    RUN(shadow_software_disabled_no_map),
    RUN(shadow_reception_changes_pixels),
    RUN(shadow_caster_receiver_controls_mock),
    RUN(shadow_bias_pcf_settings_accepted)
);
