// SPDX-License-Identifier: GPL-3.0-only
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

extern "C" {
#include "backends/software/m3_software.h"
#include "mini3/m3_frame.h"
#include "mini3/m3_geometry.h"
#include "mini3/m3_material.h"
#include "mini3/m3_renderer.h"
#include "mini3/m3_skybox.h"
}

#define CHECK(expr) do { if (!(expr)) { \
    std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #expr); \
    std::exit(1); } } while (0)

static uint8_t byte(float value) {
    value = value < 0.0f ? 0.0f : (value > 1.0f ? 1.0f : value);
    return static_cast<uint8_t>(value * 255.0f);
}

static void test_bulk_readback() {
    m3_software *software = m3_software_create();
    const m3_renderer_interface *ri = m3_software_renderer_get_interface();
    CHECK(software && ri);
    CHECK(ri->set_viewport(software, 0, 0, 7, 5));
    uint8_t rgba[7 * 5 * 4];
    CHECK(m3_software_read_rgba(software, rgba, 7, 5) == 1);
    CHECK(m3_software_read_rgba(software, rgba, 6, 5) == 0);
    CHECK(m3_software_read_rgba(software, nullptr, 7, 5) == 0);
    for (int y = 0; y < 5; ++y) {
        for (int x = 0; x < 7; ++x) {
            float rgb[3];
            CHECK(m3_software_get_pixel(software, x, y, rgb));
            const uint8_t *pixel = rgba + (y * 7 + x) * 4;
            CHECK(pixel[0] == byte(rgb[0]));
            CHECK(pixel[1] == byte(rgb[1]));
            CHECK(pixel[2] == byte(rgb[2]));
            CHECK(pixel[3] == 255);
            /* Viewport creation initializes a readable clear framebuffer. */
            CHECK(pixel[0] == byte(0.03f) && pixel[1] == byte(0.03f) &&
                  pixel[2] == byte(0.04f));
        }
    }
    m3_software_destroy(software);
}

static void test_skybox_description() {
    m3_skybox *a = m3_skybox_create_solid(M3_VEC3(0.1f, 0.2f, 0.3f));
    m3_skybox *b = m3_skybox_create_gradient(M3_VEC3(0, 0, 0), M3_VEC3(1, 1, 1));
    CHECK(a && b);
    m3_skybox_desc da{}, db{};
    CHECK(m3_skybox_describe(a, &da) == 1);
    CHECK(m3_skybox_describe(b, &db) == 1);
    CHECK(da.kind == M3_SKYBOX_SOLID && db.kind == M3_SKYBOX_GRADIENT);
    CHECK(da.identity != 0 && db.identity != 0 && da.identity != db.identity);
    CHECK(std::fabs(da.a.x - 0.1f) < 1e-6f && std::fabs(db.b.y - 1.0f) < 1e-6f);
    CHECK(m3_skybox_describe(a, nullptr) == 0);
    m3_skybox_destroy(a);
    m3_skybox_destroy(b);
}

int main() {
    test_bulk_readback();
    test_skybox_description();
    std::puts("CPU render tests passed");
    return 0;
}
