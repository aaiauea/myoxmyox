#include "mini3/m3_texture.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stddef.h>

struct m3_texture {
    uint8_t* pixels;
    uint32_t width, height;
    m3_texture_format format;
    m3_texture_filter filter;
    m3_texture_wrap wrap;
};

m3_texture* m3_texture_create(const m3_texture_desc* desc) {
    if (!desc || !desc->pixels || !desc->width || !desc->height ||
        (desc->format != M3_TEXTURE_RGB8 && desc->format != M3_TEXTURE_RGBA8)) return NULL;
    size_t channels = desc->format == M3_TEXTURE_RGB8 ? 3 : 4;
    if (desc->width > SIZE_MAX / channels ||
        desc->height > SIZE_MAX / ((size_t)desc->width * channels)) return NULL;
    size_t bytes = (size_t)desc->width * desc->height * channels;
    m3_texture* t = calloc(1, sizeof(*t));
    if (!t) return NULL;
    t->pixels = malloc(bytes);
    if (!t->pixels) { free(t); return NULL; }
    memcpy(t->pixels, desc->pixels, bytes);
    t->width = desc->width; t->height = desc->height; t->format = desc->format;
    return t;
}
void m3_texture_destroy(m3_texture* t) { if (t) { free(t->pixels); free(t); } }
uint32_t m3_texture_width(const m3_texture* t) { return t ? t->width : 0; }
uint32_t m3_texture_height(const m3_texture* t) { return t ? t->height : 0; }
m3_texture_format m3_texture_get_format(const m3_texture* t) { return t ? t->format : M3_TEXTURE_RGB8; }
const uint8_t* m3_texture_pixels(const m3_texture* t) { return t ? t->pixels : NULL; }
int m3_texture_set_filter(m3_texture* t, m3_texture_filter f) {
    if (!t || (f != M3_TEXTURE_FILTER_NEAREST && f != M3_TEXTURE_FILTER_LINEAR)) return 0;
    t->filter = f; return 1;
}
int m3_texture_set_wrap(m3_texture* t, m3_texture_wrap w) {
    if (!t || (w != M3_TEXTURE_WRAP_REPEAT && w != M3_TEXTURE_WRAP_CLAMP)) return 0;
    t->wrap = w; return 1;
}
m3_texture_filter m3_texture_get_filter(const m3_texture* t) { return t ? t->filter : M3_TEXTURE_FILTER_NEAREST; }
m3_texture_wrap m3_texture_get_wrap(const m3_texture* t) { return t ? t->wrap : M3_TEXTURE_WRAP_REPEAT; }

static uint32_t address(int64_t x, uint32_t size, m3_texture_wrap wrap) {
    if (wrap == M3_TEXTURE_WRAP_REPEAT) {
        int64_t i = x % (int64_t)size;
        return (uint32_t)(i < 0 ? i + size : i);
    }
    return x < 0 ? 0 : ((uint64_t)x >= size ? size - 1 : (uint32_t)x);
}
static void texel(const m3_texture* t, int64_t x, int64_t y, float out[4]) {
    size_t channels = t->format == M3_TEXTURE_RGB8 ? 3 : 4;
    size_t i = ((size_t)address(y, t->height, t->wrap) * t->width + address(x, t->width, t->wrap)) * channels;
    for (size_t c = 0; c < 4; c++) out[c] = c < channels ? t->pixels[i+c] / 255.0f : 1.0f;
}
int m3_texture_sample(const m3_texture* t, float u, float v, float out[4]) {
    if (!out) return 0;
    for (int c = 0; c < 4; c++) out[c] = 1;
    if (!t || !isfinite(u) || !isfinite(v)) return 0;
    /* Reduce before multiplying: safe even for huge finite float UVs. */
    double s = u, r = v;
    if (t->wrap == M3_TEXTURE_WRAP_REPEAT) { s -= floor(s); r -= floor(r); }
    else { s = fmax(0, fmin(1, s)); r = fmax(0, fmin(1, r)); }
    double x = s * t->width, y = r * t->height;
    if (t->filter == M3_TEXTURE_FILTER_NEAREST) {
        texel(t, (int64_t)floor(x), (int64_t)floor(y), out);
    } else {
        x -= 0.5; y -= 0.5;
        int64_t ix = (int64_t)floor(x), iy = (int64_t)floor(y);
        float fx = (float)(x - floor(x)), fy = (float)(y - floor(y));
        float a[4], b[4], c[4], d[4];
        texel(t, ix, iy, a); texel(t, ix+1, iy, b);
        texel(t, ix, iy+1, c); texel(t, ix+1, iy+1, d);
        for (int k = 0; k < 4; k++)
            out[k] = (a[k]*(1-fx) + b[k]*fx)*(1-fy) + (c[k]*(1-fx) + d[k]*fx)*fy;
    }
    return 1;
}
