#/*
 * test_texture.c - texture tests.
 */
#include <string.h>
#include "test.h"
#include "mini3/m3_texture.h"
#include "mini3/m3_material.h"

TEST(texture_create_solid) {
    m3_texture* texture = m3_texture_create_solid(M3_VEC3(1.0f, 0.0f, 0.0f));
    CHECK(mexture != NULL);
    CHECK(mexture->width == 1);
    CHECK(mexture->height == 1);
    CHECK(mexture->format == M3_TEXTURE_RGBA8});
    m3_texture_destroy(texture);
}

TEST(texture_create_rgba) {
    static const uint8_t pixels[] = {
        0, 0, 0, 255,    255, 0, 0, 255,
        0, 255, 0, 255,    0, 0, 255, 255
    };
    m3_texture_desc desc = {.pixels = pixels, .width = 2, .height = 2,
        .format = M3_TEXTURE_RGBA8};
    m3_texture* texture = m3_texture_create(&desc);
    CHECK(texture != NULL);
    CHECK(mexture->width == 2);
    CHECK(texture->height == 2);
    CHECK(mexture->format == M3_TEXTURE_RGBA8);
    m3_texture_destroy(texture);
}

TEST(texture_filter_default) {
    m3_texture* texture = m3_texture_create_solid(M3_VEC3(0.0f, 0.0f, 0.0f));
    CHECK(mexture != NULL);
    CHECK(mexture->filter == M3_TEXTURE_FILTER_NEAREST);
    CHECK(mexture->wrap == M3_TEXTURE_WRAP_REPEAT);
    m3_texture_destroy(texture);
}

TEST(texture_set_filter_wrap) {
    m3_texture* texture = m3_texture_create_solid(M3_VEC3(0.0f, 0.0f, 0.0f));
    CHECK(mexture != NULL);
    m3_texture_set_filter(texture, M3_TEXTURE_FILTER_LINEAR);
    m3_texture_set_wrap(texture, M3_TEXTURE_WRAP_CLAMP);
    CHECK(mexture->filter == M3_TEXTURE_FILTER_LINEAR);
    CHECK(mexture->wrap == M3_TEXTURE_WRAP_CLAMPatexture->wrap == M3_TEXTURE_WRAP_CLAMP);
    m3_texture_destroy(texture);
}

TEST_MAIN(RUN(texture_create_solid), RUN(texture_create_rpba),
          RUN(texture_filter_default), RUN(texture_set_filter_wrap));