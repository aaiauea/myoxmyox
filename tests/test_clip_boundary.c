/* SPDX-License-Identifier: GPL-3.0-only */
/* Exercise the private clipper directly: the projective origin and fan
 * anchor cannot be specified through a normal perspective camera. Keep
 * the upstream regression suite and Mini3 public interface untouched. */
#include "backends/software/m3_software.c"
#include "tests/test.h"
#include <fenv.h>

#define SIDE 64

static m3_software *target(void) {
    m3_software *s = m3_software_create();
    if (!s || !sw_set_viewport(s, 0, 0, SIDE, SIDE)) exit(1);
    sw_begin_frame(s, NULL);
    return s;
}

static void draw(m3_software *s, const sw_vertex *p, size_t n, const m3_texture *tex) {
    for (size_t i = 1; i + 1 < n; ++i) {
        sw_vertex tri[] = {p[0], p[i], p[i + 1]};
        sw_rasterize_triangle(s, SIDE, SIDE, tex, tri);
    }
}

static void identical(const m3_software *a, const m3_software *b) {
    CHECK(m3_software_nontrivial_pixel_count(a) > 0);
    CHECK(memcmp(a->buffer, b->buffer, SIDE * SIDE * 3 * sizeof(float)) == 0);
    CHECK(memcmp(a->zbuffer, b->zbuffer, SIDE * SIDE * sizeof(float)) == 0);
}

TEST(camera_crossing) {
    /* A -> B hits x = -w at t=1/2: (0, .5, 0, 0). It must survive
     * until the top plane cuts at t=3/8, w=1/4. Red is the affine
     * screen function .5 + .25*y_ndc. Its numerator at w=0 is .125,
     * not zero. UV instead follows the unprojected edge parameter. */
    const sw_vertex tri[] = {
        {{0, -.5f, 0, 1}, {.375, 1, 1}, {0, 0}},
        {{0, 1.5f, 0, -1}, {.125, 1, 1}, {1, 0}},
        {{.25f, -.5f, 0, 1}, {.375, 1, 1}, {0, 0}}
    };
    const sw_vertex expected[] = {
        tri[0],
        {{0, .25f, 0, .25f}, {.75, 1, 1}, {.375f, 0}},
        {{.15625f, .25f, 0, .25f}, {.75, 1, 1}, {.375f, 0}},
        tri[2]
    };
    const uint8_t texels[] = {255, 0, 0, 255, 255, 0, 255, 0, 0, 255, 0, 0};
    m3_texture *tex = m3_texture_create(&(m3_texture_desc){texels, 4, 1, M3_TEXTURE_RGB8});
    CHECK(tex != NULL);
    sw_vertex poly[SW_CLIP_MAX_VERTICES];
    size_t n = sw_clip_triangle(tri, poly);
    CHECK(n == 4);
    m3_software *actual = target(), *reference = target();
    draw(actual, poly, n, tex);
    draw(reference, expected, 4, tex);
    identical(actual, reference);
    float rgb[3];
    CHECK(m3_software_get_pixel(actual, 34, 24, rgb));
    CHECK_NEAR(rgb[0], .5f + .25f * (1 - 24.5f / 32), 1e-6f);
    /* At this pixel perspective u > .25; affine u would be < .25. */
    CHECK(rgb[1] == 1);
    /* Reverse winding so the temporary eye-plane vertex is also tested
     * as the first, rather than second, endpoint of the next cut. */
    const sw_vertex reversed[] = {tri[0], tri[2], tri[1]};
    n = sw_clip_triangle(reversed, poly);
    CHECK(n == 4);
    sw_begin_frame(actual, NULL);
    draw(actual, poly, n, tex);
    identical(actual, reference);
    m3_texture_destroy(tex);
    m3_software_destroy(actual);
    m3_software_destroy(reference);
}

TEST(origin_and_ordinary_geometry) {
    const sw_vertex tri[] = {
        {{-.5f, -.5f, .25f, 1}, {1, 0, 0}, {0, 0}},
        {{1, -1, -.5f, 2}, {0, 1, 0}, {1, 0}},
        {{0, .25f, 0, .5f}, {0, 0, 1}, {0, 1}}
    };
    m3_software *reference = target(), *actual = target();
    draw(reference, tri, 3, NULL);
    sw_vertex poly[SW_CLIP_MAX_VERTICES];
    size_t n = sw_clip_triangle(tri, poly);
    CHECK(n == 3);
    draw(actual, poly, n, NULL);
    identical(actual, reference);

    /* A triangle containing the origin alone projects to at most a line.
     * Test a larger polygon explicitly, with the origin as fan anchor. */
    sw_vertex origin = {0};
    sw_vertex degenerate[] = {origin, tri[0], tri[1]};
    CHECK(sw_clip_triangle(degenerate, poly) < 3);
    poly[0] = origin;
    memcpy(poly + 1, tri, sizeof tri);
    n = sw_finish_polygon(poly, 4);
    CHECK(n == 3);
    sw_begin_frame(actual, NULL);
    draw(actual, poly, n, NULL);
    identical(actual, reference);

    /* Homogeneous scaling must not amount to a new near plane, even
     * when 1/w is too large for a float. */
    sw_vertex tiny[3];
    memcpy(tiny, tri, sizeof tiny);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 4; ++j) tiny[i].clip[j] *= 0x1p-130f;
    n = sw_clip_triangle(tiny, poly);
    sw_begin_frame(actual, NULL);
    draw(actual, poly, n, NULL);
    identical(actual, reference);
    m3_software_destroy(actual);
    m3_software_destroy(reference);
}

TEST(invalid_inputs) {
    sw_vertex tri[3] = {0}, poly[SW_CLIP_MAX_VERTICES];
    CHECK(sw_clip_triangle(tri, poly) == 0);
    for (int i = 0; i < 3; ++i) tri[i].clip[3] = 1;
    CHECK(sw_clip_triangle(tri, poly) < 3);
    tri[1].clip[0] = INFINITY;
    CHECK(sw_clip_triangle(tri, poly) == 0);
    tri[1].clip[0] = 0;
    tri[2].uv[1] = NAN;
    CHECK(sw_clip_triangle(tri, poly) == 0);
    tri[2].uv[1] = 0;
    tri[0].color[0] = NAN;
    CHECK(sw_clip_triangle(tri, poly) == 0);
}

TEST(no_fp_exceptions) { CHECK(!fetestexcept(FE_INVALID | FE_DIVBYZERO | FE_OVERFLOW)); }

TEST_MAIN(feclearexcept(FE_ALL_EXCEPT), RUN(camera_crossing), RUN(origin_and_ordinary_geometry),
          RUN(no_fp_exceptions), RUN(invalid_inputs));
