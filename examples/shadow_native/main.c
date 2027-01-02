/* shadow_native.c - Mini3 example: directional shadow mapping.

   Renders a small scene with several objects casting and receiving shadows
   from a single directional light. Uses the software backend and writes a
   PPM image.

   Usage:
       shadow_native [width] [height] [out.ppm]
 */
#include <stdio.h>
#include <stdlib.h>

#include "mini3/m3_renderer.h"
#include "mini3/m3_scene.h"
#include "mini3/m3_camera.h"
#include "mini3/m3_geometry.h"
#include "mini3/m3_material.h"
#include "mini3/m3_light.h"
#include "mini3/m3_shadow.h"
#include "backends/software/m3_software.h"

int main(int argc, char** argv) {
    int width = 640, height = 360;
    const char* path = "out/shadow.ppm";
    if (argc > 1) width = atoi(argv[1]);
    if (argc > 2) height = atoi(argv[2]);
    if (argc > 3) path = argv[3];

    const m3_renderer_interface* renderer = m3_software_renderer_get_interface();
    m3_software* backend = m3_software_create();
    if (!backend || !m3_renderer_resize(renderer, backend, width, height)) {
        fprintf(stderr, "could not create software backend / framebuffer\n");
        m3_software_destroy(backend);
        return 1;
    }

    m3_scene* scene = m3_scene_create();

    m3_mesh* plane = m3_mesh_plane(6.0f, 6.0f);
    m3_material* plane_mat = m3_material_create(M3_VEC3(0.85f, 0.85f, 0.8f), M3_SHADING_GOURAUD);
    m3_node* p = m3_scene_add_node(scene, "ground");
    m3_node_set_position(p, M3_VEC3(0.0f, -1.0f, 0.0f));
    m3_node_set_drawable(p, plane, plane_mat);

    m3_mesh* cube = m3_mesh_cube(1.0f);
    for (int i = 0; i < 3; i++) {
        char name[32];
        snprintf(name, sizeof(name), "cube%d", i);
        m3_material* m = m3_material_create(M3_VEC3(0.8f, 0.3f + 0.2f * i, 0.3f), M3_SHADING_GOURAUD);
        m3_node* n = m3_scene_add_node(scene, name);
        m3_node_set_position(n, M3_VEC3(-2.0f + 2.0f * i, 0.0f, 0.0f));
        m3_node_set_drawable(n, cube, m);
    }

    m3_mesh* sphere = m3_mesh_sphere(0.7f, 16, 24);
    m3_material* smat = m3_material_create(M3_VEC3(0.3f, 0.5f, 0.85f), M3_SHADING_GOURAUD);
    m3_node* s = m3_scene_add_node(scene, "sphere");
    m3_node_set_position(s, M3_VEC3(0.0f, 0.5f, -1.5f));
    m3_node_set_drawable(s, sphere, smat);

    m3_camera* camera = m3_camera_create(45.0f, (float)width / (float)height, 0.1f, 100.0f);
    m3_camera_look_at(camera, M3_VEC3(4.0f, 4.0f, 6.0f), M3_VEC3(0.0f, 0.0f, 0.0f),
                      M3_VEC3(0.0f, 1.0f, 0.0f));

    m3_lighting lights;
    m3_lighting_init(&lights);
    m3_lighting_set_ambient(&lights, M3_VEC3(0.2f, 0.2f, 0.25f));
    m3_lighting_add_directional(&lights, M3_VEC3(0.4f, 1.0f, 0.6f), M3_VEC3(1.0f, 0.95f, 0.9f));

    m3_frame frame;
    if (!m3_frame_build(&frame, scene, camera, &lights)) {
        fprintf(stderr, "frame build failed\n");
        return 1;
    }

    m3_shadow_settings sh;
    m3_shadow_settings_init(&sh);
    sh.enabled = 1;
    m3_shadow_settings_set_map_size(&sh, 512);
    m3_shadow_settings_set_bias(&sh, 0.002f);
    m3_shadow_settings_set_pcf_samples(&sh, 3);
    m3_frame_set_shadows(&frame, &sh);

    /* submit: one geometry/shader per mesh type */
    void* plane_geo = renderer->create_geometry(backend, plane);
    void* cube_geo = renderer->create_geometry(backend, cube);
    void* sphere_geo = renderer->create_geometry(backend, sphere);
    void* gouraud_shader = renderer->create_shader(backend, M3_SHADING_GOURAUD);

    renderer->begin_frame(backend, &frame);
    for (size_t i = 0; i < frame.draw_count; i++) {
        const m3_draw_item* d = &frame.draws[i];
        void* geo = (d->mesh == plane) ? plane_geo :
                    (d->mesh == sphere) ? sphere_geo : cube_geo;
        renderer->submit(backend, &frame, d, geo, gouraud_shader);
    }
    renderer->end_frame(backend, &frame);

    renderer->destroy_geometry(backend, plane_geo);
    renderer->destroy_geometry(backend, cube_geo);
    renderer->destroy_geometry(backend, sphere_geo);
    renderer->destroy_shader(backend, gouraud_shader);

    m3_frame_free(&frame);
    m3_camera_destroy(camera);
    m3_scene_destroy(scene);
    m3_software_write_ppm(backend, path);
    m3_software_destroy(backend);
    printf("wrote %s\n", path);
    return 0;
}
