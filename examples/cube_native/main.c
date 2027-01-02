#define _POSIX_C_SOURCE 200809L
#include <sys/stat.h>
/*
 * cube_native.c - Mini3 native demo: rotating, lit cube (software backend)
 *
 * Renders a rotating, lit cube through the full engine pipeline:
 *   scene -> frame -> software reference backend -> PPM image.
 *
 * Usage:
 *     cube_native [frames] [angle_deg] [width] [height] [outdir]
 *
 * Examples:
 *     cube_native 3 3 256 256 out
 *     cube_native 5 22.5 320 320 out
 *
 * The demo writes one PPM per frame plus a small summary line to stdout.
 * The output is designed to be compared across runs and platforms.
 */
#include "mini3/m3_math.h"
#include "mini3/m3_geometry.h"
#include "mini3/m3_material.h"
#include "mini3/m3_camera.h"
#include "mini3/m3_scene.h"
#include "mini3/m3_frame.h"
#include "mini3/m3_lighting.h"
#include "mini3/m3_viewport.h"
#include "software/m3_software.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int mkdir_p(const char* path) {
    char tmp[512];
    size_t len = strlen(path);
    if (len == 0 || len >= sizeof(tmp)) return -1;
    strcpy(tmp, path);
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0755);
            *p = '/';
        }
    }
    return mkdir(tmp, 0755);
}

static void write_frame(m3_software* backend, const char* path) {
    if (!m3_software_write_ppm(backend, path)) {
        fprintf(stderr, "failed to write %s\n", path);
    }
}

int main(int argc, char** argv) {
    int frames = argc > 1 ? atoi(argv[1]) : 3;
    float angle_deg = argc > 2 ? (float)atof(argv[2]) : 3.0f;
    int width = argc > 3 ? atoi(argv[3]) : 256;
    int height = argc > 4 ? atoi(argv[4]) : 256;
    const char* outdir = argc > 5 ? argv[5] : "out";

    if (frames <= 0 || width <= 0 || height <= 0) {
        fprintf(stderr, "invalid args\n");
        return 1;
    }
    mkdir_p(outdir);

    m3_mesh* cube = m3_mesh_cube(1.0f);
    m3_material* material = m3_material_create(M3_VEC3(0.8f, 0.5f, 0.5f), M3_SHADING_GOURAUD);
    m3_camera* camera = m3_camera_create(60.0f, 1.0f, 0.1f, 100.0f);
    m3_scene* scene = m3_scene_create();
    m3_node* node = m3_scene_add_node(scene, "cube");
    m3_node_set_drawable(node, cube, material);
    m3_lighting lights;
    m3_lighting_init(&lights);
    m3_lighting_set_ambient(&lights, M3_VEC3(0.1f, 0.1f, 0.1f));
    m3_lighting_add_directional(&lights, M3_VEC3(0.3f, 0.8f, 0.6f), M3_VEC3(1.0f, 1.0f, 1.0f));

    m3_software* backend = m3_software_create();
    const m3_renderer_interface* renderer = m3_software_renderer_get_interface();
    renderer->set_viewport(backend, 0, 0, width, height);

    m3_viewport viewport;
    m3_viewport_init(&viewport, width, height, 1.0f);
    m3_viewport_apply_camera(&viewport, camera);

    char path[512];
    for (int i = 0; i < frames; i++) {
        m3_node_set_rotation_euler(node, 0.0f, i * angle_deg * M3_PI / 180.0f, 0.0f);
        m3_frame frame;
        m3_frame_build(&frame, scene, camera, &lights);
        void* geometry = renderer->create_geometry(backend, cube);
        void* shader = renderer->create_shader(backend, M3_SHADING_GOURAUD);
        renderer->begin_frame(backend, &frame);
        for (size_t j = 0; j < frame.draw_count; j++)
            renderer->submit(backend, &frame, &frame.draws[j], geometry, shader);
        renderer->end_frame(backend, &frame);
        snprintf(path, sizeof(path), "%s/frame_%03d.ppm", outdir, i);
        write_frame(backend, path);
        renderer->destroy_geometry(backend, geometry);
        renderer->destroy_shader(backend, shader);
        m3_frame_free(&frame);
        printf("wrote %s\n", path);
    }

    m3_software_destroy(backend);
    m3_scene_destroy(scene);
    m3_camera_destroy(camera);
    m3_material_destroy(material);
    m3_mesh_destroy(cube);
    return 0;
}
