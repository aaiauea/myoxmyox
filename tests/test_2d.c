/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_2d.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #expr);                             \
            exit(1);                                                                               \
        }                                                                                          \
    } while (0)
#define OK(expr) CHECK((expr) == 0)
#define WHITE 0xffffffffu
#define RED 0xff0000ffu
#define BLUE 0x0000ffffu

static const myx_2d_api *ui;
static myx_2d *r;
static uint8_t pixels[10][44]; /* padded rows */
static uint32_t pixel(int x, int y) {
    uint8_t *p = &pixels[y][x * 4];
    return ((uint32_t)p[0] << 24) | (p[1] << 16) | (p[2] << 8) | p[3];
}
static void begin(void) {
    memset(pixels, 0, sizeof pixels);
    OK(ui->begin(r, pixels[0], 10, 10, sizeof pixels[0]));
}
static void primitives(void) {
    begin();
    OK(ui->outline_rect(r, (myx_2d_rect){0, 0, 5, 5}, 1, RED));
    OK(ui->fill_rect(r, (myx_2d_rect){1, 1, 2, 2}, BLUE));
    OK(ui->circle(r, 7.5f, 7.5f, 2, WHITE));
    OK(ui->line(r, 0.5f, 9.5f, 4.5f, 5.5f, 1, RED));
    OK(ui->end(r));
    int circle_pixels = 0;
    for (int y = 0; y < 10; y++)
        for (int x = 0; x < 10; x++) {
            uint32_t c = pixel(x, y);
            if (c == WHITE)
                circle_pixels++;
            if (x < 5 && y < 5)
                CHECK(c == ((!x || !y || x == 4 || y == 4) ? RED : (x < 3 && y < 3 ? BLUE : 0)));
            if (x < 5 && y >= 5)
                CHECK(c == (x + y == 9 ? RED : 0));
        }
    CHECK(circle_pixels == 13 && pixel(7, 7) == WHITE && pixel(9, 9) == 0);
    begin();
    OK(ui->line(r, 1, 2, 7, 2, 1, WHITE));
    OK(ui->end(r));
    CHECK(!pixel(4, 1) && pixel(4, 2) == WHITE && !pixel(4, 3));
}
static void state(void) {
    begin();
    OK(ui->viewport(r, 2, 1, 6, 7));
    OK(ui->clip(r, -1, 1, 5, 4));
    OK(ui->fill_rect(r, (myx_2d_rect){-50, -50, 100, 100}, RED));
    OK(ui->clip(r, 0, 0, 0, 5));
    OK(ui->fill_rect(r, (myx_2d_rect){0, 0, 10, 10}, BLUE));
    OK(ui->end(r));
    for (int y = 0; y < 10; y++)
        for (int x = 0; x < 10; x++)
            CHECK(pixel(x, y) == (x >= 2 && x < 6 && y >= 2 && y < 6 ? RED : 0));
    begin();
    OK(ui->transform(r, 6, 2, 1.57079633f, 2, 3));
    OK(ui->fill_rect(r, (myx_2d_rect){0, 0, 2, 1}, WHITE));
    OK(ui->end(r));
    for (int y = 0; y < 10; y++)
        for (int x = 0; x < 10; x++)
            CHECK(pixel(x, y) == (x >= 3 && x < 6 && y >= 2 && y < 6 ? WHITE : 0));
    begin();
    myx_2d_rect box = {0, 0, 10, 10};
    OK(ui->layer(r, 7));
    OK(ui->fill_rect(r, box, 0xff000080));
    OK(ui->layer(r, -2));
    OK(ui->fill_rect(r, box, WHITE));
    OK(ui->fill_rect(r, box, BLUE));
    OK(ui->end(r));
    CHECK(pixel(9, 9) == 0x80007fff);
    for (int y = 0; y < 10; y++)
        CHECK(!pixel(10, y));
    begin();
    OK(ui->fill_rect(r, box, 0xff000080));
    OK(ui->fill_rect(r, box, 0x0000ff80));
    OK(ui->end(r));
    CHECK(pixel(0, 0) == 0x5500aac0);
}
static void textures(void) {
    uint8_t rgba[] = {255, 0, 0, 255, 0, 0, 255, 255, 0, 255, 0, 255, 255, 255, 255, 255};
    myx_2d_texture tex = ui->texture_create(r, rgba, 2, 2);
    CHECK(tex);
    memset(rgba, 0, sizeof rgba);
    myx_2d_uv full = {0, 0, 1, 1};
    begin();
    OK(ui->sprite(r, tex, (myx_2d_rect){0, 0, 4, 4}, full, MYX_2D_NEAREST, WHITE));
    OK(ui->sprite(r, tex, (myx_2d_rect){4, 0, 3, 3}, (myx_2d_uv){1, 0, 0, .5f}, MYX_2D_LINEAR,
                  WHITE));
    OK(ui->sprite(r, tex, (myx_2d_rect){7, 0, 1, 1}, full, MYX_2D_LINEAR, WHITE));
    myx_2d_font font = {tex, 1, 1, 'A', 4};
    int w, h;
    OK(ui->measure(r, &font, "A CD", &w, &h));
    CHECK(w == 4 && h == 1);
    OK(ui->text(r, &font, "A CD", 5, 6, MYX_2D_CENTER, WHITE));
    OK(ui->text(r, &font, "D", 10, 7, MYX_2D_RIGHT, RED));
    OK(ui->texture_destroy(r, tex));
    CHECK(ui->texture_destroy(r, tex) == -1);
    CHECK(ui->sprite(r, tex, (myx_2d_rect){0, 0, 1, 1}, full, 0, WHITE) == -1);
    OK(ui->end(r));
    CHECK(pixel(1, 1) == RED && pixel(2, 1) == BLUE && pixel(0, 3) == 0x00ff00ff &&
          pixel(3, 3) == WHITE);
    CHECK(pixel(4, 2) == BLUE && pixel(5, 2) == 0x800080ff && pixel(6, 2) == RED &&
          pixel(7, 0) == 0x808080ff);
    CHECK(pixel(3, 6) == RED && !pixel(4, 6) && pixel(5, 6) == 0x00ff00ff && pixel(6, 6) == WHITE &&
          pixel(9, 7) == RED);
    /* One opaque red RGBA8 pixel. */
    static const uint8_t png[] = {137, 80, 78,  71,  13,  10,  26, 10, 0,  0,  0,   13,  73,  72,
                                  68,  82, 0,   0,   0,   1,   0,  0,  0,  1,  8,   6,   0,   0,
                                  0,   31, 21,  196, 137, 0,   0,  0,  13, 73, 68,  65,  84,  120,
                                  156, 99, 248, 207, 192, 240, 31, 0,  5,  0,  1,   255, 137, 153,
                                  61,  29, 0,   0,   0,   0,   73, 69, 78, 68, 174, 66,  96,  130};
    tex = ui->texture_png(r, png, sizeof png);
    CHECK(tex);
    OK(ui->begin(r, pixels[0], 1, 1, 4));
    OK(ui->sprite(r, tex, (myx_2d_rect){0, 0, 1, 1}, full, 0, WHITE));
    OK(ui->end(r));
    CHECK(pixel(0, 0) == RED);
}
static void invalid(void) {
    CHECK(ui->end(NULL) == -1 && ui->end(r) == -1);
    CHECK(ui->circle(r, 0, 0, 1, WHITE) == -1);
    CHECK(ui->begin(r, NULL, 1, 1, 4) == -1 && ui->begin(r, pixels[0], 2, 2, 7) == -1);
    CHECK(!ui->texture_create(r, NULL, 1, 1) && !ui->texture_create(r, pixels[0], -1, 2));
    CHECK(!ui->texture_png(r, "bad", 3));
    begin();
    CHECK(ui->begin(r, pixels[0], 2, 2, 8) == -1);
    CHECK(ui->viewport(r, 0, 0, 11, 10) == -1 && ui->clip(r, 0, 0, -1, 1) == -1);
    CHECK(ui->transform(r, 0, 0, 0, 0, 1) == -1 && ui->transform(r, NAN, 1, 0, 1, 1) == -1);
    CHECK(ui->circle(r, 0, 0, -1, RED) == -1 && ui->line(r, 0, 0, 1, INFINITY, 1, RED) == -1);
    CHECK(ui->fill_rect(r, (myx_2d_rect){0, 0, 0, 1}, RED) == -1);
    myx_2d_texture t = ui->texture_create(r, pixels[0], 1, 1);
    CHECK(t);
    CHECK(ui->sprite(r, t, (myx_2d_rect){0, 0, 1, 1}, (myx_2d_uv){0, 0, 2, 1}, 0, WHITE) == -1);
    CHECK(ui->text(r, &(myx_2d_font){t, 1, 1, 0, 2}, "x", 0, 0, 0, WHITE) == -1);
    OK(ui->fill_rect(r, (myx_2d_rect){0, 0, 1, 1}, RED));
    ui->destroy(r); /* cancel active frame and release all textures */
    CHECK(!pixel(0, 0));
}
static void tail_primitives(void) {
    CHECK(ui->struct_size >= sizeof(*ui));
    CHECK(ui->fill_rect_gradient && ui->fill_rounded_rect && ui->ring);
    /* vertical gradient: red at the top, blue at the bottom, mixed in between */
    begin();
    OK(ui->fill_rect_gradient(r, (myx_2d_rect){0, 0, 10, 10}, RED, BLUE));
    OK(ui->end(r));
    uint32_t top = pixel(5, 0), bot = pixel(5, 8), mid = pixel(5, 5);
    /* pixel layout is 0xRRGGBBAA */
    CHECK((top >> 24) > 220 && ((top >> 16) & 0xff) < 40 && ((top >> 8) & 0xff) < 40 &&
          (top & 0xff) == 0xff);
    CHECK(((bot >> 8) & 0xff) > 200 && (bot >> 24) < 60 && ((bot >> 16) & 0xff) < 60 &&
          (bot & 0xff) == 0xff);
    CHECK((mid >> 24) > 40 && (mid >> 24) < 220 && ((mid >> 8) & 0xff) > 40 &&
          ((mid >> 8) & 0xff) < 220 && ((mid >> 16) & 0xff) < 40);
    CHECK(ui->fill_rect_gradient(r, (myx_2d_rect){0, 0, 10, 0}, RED, BLUE) == -1);
    /* rounded rect: solid interior and top edge, cut corners */
    begin();
    OK(ui->fill_rounded_rect(r, (myx_2d_rect){1, 1, 8, 8}, 3, WHITE));
    OK(ui->end(r));
    CHECK(pixel(5, 5) == WHITE && pixel(5, 1) == WHITE && pixel(1, 5) == WHITE);
    CHECK(pixel(2, 2) == WHITE);
    CHECK(pixel(1, 1) == 0); /* outside the corner arc */
    begin();
    OK(ui->fill_rounded_rect(r, (myx_2d_rect){0, 0, 6, 10}, 50, WHITE)); /* radius clamps */
    OK(ui->end(r));
    CHECK(pixel(0, 0) == 0 && pixel(2, 4) == WHITE && pixel(5, 9) == 0);
    CHECK(ui->fill_rounded_rect(r, (myx_2d_rect){0, 0, 0, 4}, 2, WHITE) == -1);
    CHECK(ui->fill_rounded_rect(r, (myx_2d_rect){0, 0, 4, 4}, -1, WHITE) == -1);
    CHECK(ui->fill_rounded_rect(r, (myx_2d_rect){0, 0, 4, 4}, NAN, WHITE) == -1);
    /* ring: stroked circle with a hollow centre */
    begin();
    OK(ui->ring(r, 5, 5, 3, 1, WHITE));
    OK(ui->end(r));
    CHECK(pixel(5, 5) == 0 && pixel(0, 0) == 0);
    uint32_t ring_top = pixel(5, 2);
    CHECK((ring_top >> 8) > 80 && (ring_top & 0xff) > 80);
    CHECK((pixel(2, 5) >> 8) > 80);
    int ring_pixels = 0, partial = 0;
    for (int y = 0; y < 10; y++)
        for (int x = 0; x < 10; x++) {
            uint32_t a = pixel(x, y) & 0xff;
            if (a > 200) ring_pixels++;
            else if (a > 0 && a < 200) partial++;
        }
    CHECK(ring_pixels >= 4 && ring_pixels <= 28);
    CHECK(ring_pixels + partial >= 14);
    CHECK(partial >= 4); /* antialiased edges */
    CHECK(ui->ring(r, 5, 5, -1, 1, WHITE) == -1);
    CHECK(ui->ring(r, 5, 5, 3, 0, WHITE) == -1);
    CHECK(ui->ring(r, 5, 5, NAN, 1, WHITE) == -1);
}
int main(void) {
    ui = myx_2d_get_api();
    CHECK(ui && ui->struct_size >= sizeof(*ui));
    r = ui->create();
    CHECK(r);
    primitives();
    state();
    textures();
    tail_primitives();
    invalid();
    ui->destroy(NULL);
    return 0;
}
