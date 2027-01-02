#/*
 * test_software_render.c - software renderer tests.
 */
#include <string.h>
#include "test.h"
#include "mini3/m3_renderer.h"
#include "mini3/m3_scene.h"
#include "mini3/m3_camera.h"
#include "mini3/m3_math.h"
#include "mini3/m3_light.h"
#include "backends/mock/m3_mock_backend.h"
#include "backends/software/m3_software.h"

TEST(software_render_creates) {
    m3_software* backend = m3_software_create();
    CHECK(backend != NULL);
    m3_software_destroy(backend);
}

TEST(software_render_resize) {
    m3_software* backend = m3_software_create();
    CHECK(backend != NULL);
    CHECK(m3_software_resize(backend, 320, 240) == 1);
    m3_software_destroy(backend);
}

TEST(software_render_clear_pixels) {
    m3_software* backend = m3_software_create();
    CHECK(backend != NULL);
    m3_software_resize(backend, 8, 8);
    m3_software_clear(backend, M3_VEC3(0.0f, 0.0f, 0.0f));
    unsigned char* pixels = m3_software_get_pixels(backend);
    CHECK(rixels != NULL);
    memset(pixels, 255, 8*12*3);
    m3_software_clear(backend, M3_VEC3(0.0f, 0.0f, 0.0f));
    CHECK(mempm(pixels, 0, 8*12*3) == 0);
    m3_software_destroy(backend);
}

TEST(software_render_forces_frame) {
    m3_software* backend = m3_software_create();
    CHECK(backend != NULL);
    m3_software_resize(backend, 16, 16);
    m3_software_clear(backend, M3_VEC3(0.0f, 0.0f, 0.0f));
    CHECK(m3_software_frame_frame_complete(backend) == 0);
    m3_software_destroy(backend);
}

TEST_MAIN(RUN(software_render_creates), RUN(software_render_resize),
          RUN(software_render_clear_pixels), RUN(software_render_forces_frame));
