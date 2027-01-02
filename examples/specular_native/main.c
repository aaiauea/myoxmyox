/*
 * specular_native.c - Mini3 example: specular lighting at any resolution.
 *
 * Renders a sphere with a directional light and a point light using
 * Blinn-Phong specular, at an arbitrary viewport size (portrait, landscape,
 * square or ultrawide). The camera aspect comes from the physical framebuffer
 * through m3_viewport_apply_camera().
 *
 * Usage:
 *     specular_native [width] [height] [dpi_scale] [out.ppm]
 * Example:
 *     specular_native 640 360 2.0 out/specular.ppm
 */
#include <stdio.h>
#include <stdlib.h>

#include "mini3/m3_renderer.h"
#include "mini3/m3_scene.h"
#include "mini3/m3_camera.h"
#include "mini3/m3_geometry.h"
#include "mini3/m3_material.h"
#include "mini3/m3_light.h"
#include "mini3/m3_viewport.h"
#include "backends/software/m3_software.h"

int main(int argc, char** argv) {
    int width = 640, height = 360;
    float dpi = 1.0f;
    const char* path = "out/specular.ppm";
    if (argc > 1) width = atoi(argv[1]);
    if (argc > 2) height = atoi(argv[2]);
    if (argc > 3) dpi = (float)atof(argv[3]);
    if (argc > 4) path = argv[4];

    m3_viewport viewport;
    if (!m3_viewport_init(&viewport, width, height, dpi)) {
        fprintf(stderr, "invalid viewport %dx%d (dpi %.2f)\n", width, height, (double)dpi);
        return 1;
    }

    const m3_renderer_interface* renderer = m3_software_renderer_get_interface();
    m3_software* backend = m3_software_create();
    if (!backend || !m3_renderer_resize(renderer, backend, width, height)) {
        fprintf(stderr, "could not create software backend / framebuffer\n");
        m3_software_destroy(backend);
        return 1;
    }

    m3_scene* scene = m3_scene_create();
    m3_mesh* sphere = m3_mesh_sphere(0.9f, 24, 32);
    m3_material* material = m3_material_create(M3_VEC3(0.15f, 0.3f, 0.55f), M3_SHADING_GOURAUD);
    m3_material_set_specular(material, M3_VEC3(1.0f, 0.97f, 0.9f));
    m3_material_set_specular_strength(material, 0.9f);
    m3_material_set_shininess(material, 48.0f);
    m3_node* node = m3_scene_add_node(scene, "sphere");
    m3_node_set_drawable(node, sphere, material);

    m3_camera* camera = m3_camera_create(45.0f, 1.0f, 0.1f, 100.0f);
    m3_camera_look_at(camera, M3_VEC3(0.6f, 0.5f, 2.8f), M3_VEC3(0.0f, 0.0f, 0.0f),
                      M3_VEC3(0.0f, 1.0f, 0.0f));
    m3_viewport_apply_camera(&viewport, camera); /* aspect from physical pixels */

    m3_lighting lights;
    m3_lighting_init(&lights);
    m3_lighting_set_ambient(&lights, M3_VEC3(0.08f, 0.08f, 0.1f));
    m3_lighting_add_directional(&lights, M3_VEC3(0.4f, 0.8f, 0.7f), M3_VEC3(0.8f, 0.8f, 0.75f));
    m3_lighting_add_point(&lights, M3_VEC3(-1.5f, 1.2f, 1.6f), M3_VEC3(1.2f, 0.9f, 0.6f),
                          1.0f, 0.09f, 0.02f);

    m3_frame frame;
    if (!m3_frame_build(&frame, scene, camera, &lights)) {
        fprintf(stderr, "frame build failed\n");
        return 1;
    }
    void* geometry = renderer->create_geometry(backend, sphere);
    void* shader = renderer->create_shader(backend, m3_material_shading(material));
    renderer->begin_frame(backend, &frame);
    for (size_t i = 0; i < frame.draw_count; i++)
        renderer->submit(backend, &frame, &frame.draws[i], geometry, shader);
    renderer->end_frame(backend, &frame);

    int ok = m3_software_write_ppm(backend, path);
    if (ok)
        printf("wrote %dx%d (logical %dx%d, dpi %.2f) -> %s\n", width, height,
               viewport.logical_width, viewport.logical_height, (double)dpi, path);
    else
        fprintf(stderr, "could not write %s\n", path);

    renderer->destroy_shader(backend, shader);
    renderer->destroy_geometry(backend, geometry);
    m3_frame_free(&frame);
    m3_camera_destroy(camera);
    m3_material_destroy(material);
    m3_mesh_destroy(sphere);
    m3_scene_destroy(scene);
    m3_software_destroy(backend);
    return ok ? 0 : 1;
}
