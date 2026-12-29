// SPDX-License-Identifier: GPL-3.0-only
/* Deterministic CPU rendering microbenchmarks. There are deliberately no
 * timing assertions: use the printed numbers to compare local builds. */
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

extern "C" {
#include "backends/software/m3_software.h"
#include "mini3/m3_frame.h"
#include "mini3/m3_geometry.h"
#include "mini3/m3_material.h"
#include "mini3/m3_renderer.h"
#include "myx_2d.h"
}

static double seconds() {
    return std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

static double triangle_benchmark(int frames) {
    constexpr int width = 160, height = 160, draws = 64;
    m3_vec3 positions[3] = {{-2, -2, 0}, {2, -2, 0}, {0, 2, 0}};
    float colors[9] = {1, 0, 0, 0, 1, 0, 0, 0, 1};
    uint32_t indices[3] = {0, 1, 2};
    m3_mesh_desc mesh_desc{};
    mesh_desc.positions = positions;
    mesh_desc.colors = colors;
    mesh_desc.indices = indices;
    mesh_desc.vertex_count = 3;
    mesh_desc.index_count = 3;
    m3_mesh *mesh = m3_mesh_create(&mesh_desc);
    m3_material *material = m3_material_create(M3_VEC3(1, 1, 1), M3_SHADING_GOURAUD);
    m3_software *software = m3_software_create();
    const m3_renderer_interface *ri = m3_software_renderer_get_interface();
    if (!mesh || !material || !software || !ri->set_viewport(software, 0, 0, width, height))
        return -1.0;
    void *geometry = ri->create_geometry(software, mesh);
    void *shader = ri->create_shader(software, M3_SHADING_GOURAUD);
    m3_frame frame{};
    frame.view = m3_mat4_identity();
    frame.proj = m3_mat4_identity();
    m3_lighting_init(&frame.lights);
    m3_draw_item draw{mesh, material, m3_mat4_identity()};
    double start = seconds();
    for (int i = 0; i < frames; ++i) {
        ri->begin_frame(software, &frame);
        for (int j = 0; j < draws; ++j) ri->submit(software, &frame, &draw, geometry, shader);
        ri->end_frame(software, &frame);
    }
    double elapsed = (seconds() - start) * 1000.0 / frames;
    ri->destroy_shader(software, shader);
    ri->destroy_geometry(software, geometry);
    m3_software_destroy(software);
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
    return elapsed;
}

static double line_benchmark(int frames) {
    constexpr int width = 320, height = 320, lines = 300;
    myx_2d *renderer = myx_2d_get_api()->create();
    uint8_t *pixels = static_cast<uint8_t *>(std::malloc(size_t(width) * height * 4));
    if (!renderer || !pixels) return -1.0;
    const myx_2d_api *ui = myx_2d_get_api();
    double start = seconds();
    for (int frame = 0; frame < frames; ++frame) {
        ui->begin(renderer, pixels, width, height, width * 4);
        for (int i = 0; i < lines; ++i) {
            float x = float((i * 37 + frame * 11) % 300);
            float y = float((i * 61 + frame * 7) % 300);
            ui->line(renderer, x, y, x + 17.0f, y + 13.0f, 2.0f, 0xffffffffu);
        }
        ui->end(renderer);
    }
    double elapsed = (seconds() - start) * 1000.0 / frames;
    ui->destroy(renderer);
    std::free(pixels);
    return elapsed;
}

int main(int argc, char **argv) {
    int triangle_frames = argc > 1 ? std::atoi(argv[1]) : 40;
    int line_frames = argc > 2 ? std::atoi(argv[2]) : 60;
    if (triangle_frames <= 0 || line_frames <= 0) return 2;
    double triangle_ms = triangle_benchmark(triangle_frames);
    double line_ms = line_benchmark(line_frames);
    if (triangle_ms < 0 || line_ms < 0) return 3;
    std::printf("triangle_ms_per_frame=%.6f\nline_ms_per_frame=%.6f\n",
                triangle_ms, line_ms);
    return 0;
}
