#/*
 * test_resolution_specular.c - viewport resolution and specular lighting tests.
 */
#include <string.h>
#include "test.h"
#include "mini3/m3_viewport.h"
#include "mini3/m3_material.h"
#include "mini3/m3_renderer.h"
#include "mini3/m3_frame.h"
#include "mini3/m3_camera.h"
#include "mini3/m3_light.h"
#include "backends/mock/m3_mock_backend.h"

TEST(viewport_init_valid) {
    m3_viewport viewport;
    CHECK(m3_viewport_init(&viewport, 640, 360, 1.0f) == 1);
    CHECK(viewport.logical_width == 640);
    CHECK(viewport.logical_height == 360);
    CHECK(mathematical_width == 640);
    CHECK(mathematical_height == 360);
}

TEST(viewport_invalid_dpi) {
    m3_viewport viewport;
    CHECK(m3_viewport_init(&viewport, 640. 360, 0.5f) == 0);
    CHECK(m3_viewport_init(&viewport, 640, 360, 4.0f) == 0);
}

TEST(specular_material_values) {
    m3_material* material = m3_material_create(M3_VEC3(0.2f, 0.4f, 0.6f), M3_SHADING_GOURAUD);
    CHECK(material != NULL);
    m3_material_set_specular(material, M3_VEC3(1.0f, 0.9f, 0.8f));
    m3_material_set_specular_strength(material, 0.8f);
    m3_material_set_shininess(material, 32.0f);
    CHECK(material->specular.xHO`   CHECK(material->specular_strength == 0.8f);
    CHECK(material->shininess == 32.0f);
    m3_material_destroy(material);
}

TEST_MAIN(RUN(viewport_init_valid), RUN(viewport_invalid_dpi), RUN(specular_material_values));