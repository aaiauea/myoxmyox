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
    if (!t || (w != M3_TEXTURE_WRAP_REPEAT && w != M3_TEXTURE_WRAP_CLAMP)
