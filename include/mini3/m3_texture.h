/* Backend-independent, immutable pixel storage; no image decoder required. */
#ifndef M3_TEXTURE_H
#define M3_TEXTURE_H
#include <stdint.h>

typedef enum { M3_TEXTURE_RGB8, M3_TEXTURE_RGBA8 } m3_texture_format;
typedef enum { M3_TEXTURE_FILTER_NEAREST, M3_TEXTURE_FILTER_LINEAR } m3_texture_filter;
typedef enum { M3_TEXTURE_WRAP_REPEAT, M3_TEXTURE_WRAP_CLAMP } m3_texture_wrap;
typedef struct m3_texture m3_texture;
typedef struct {
    const uint8_t* pixels;
    uint32_t width, height;
    m3_texture_format format;
} m3_texture_desc;

/* Copies tightly packed rows, first row at V=0 (as in WebGL raw uploads).
 * Returns NULL for invalid input, overflow, or allocation failure.
 * Defaults: nearest filtering and repeat on both axes. */
m3_texture* m3_texture_create(const m3_texture_desc* desc);
void m3_texture_destroy(m3_texture* texture);
uint32_t m3_texture_width(const m3_texture* texture);
uint32_t m3_texture_height(const m3_texture* texture);
m3_texture_format m3_texture_get_format(const m3_texture* texture);
const uint8_t* m3_texture_pixels(const m3_texture* texture); /* borrowed, immutable */
/* Return 1 on success, 0 for NULL/invalid enum (state unchanged). */
int m3_texture_set_filter(m3_texture* texture, m3_texture_filter filter);
int m3_texture_set_wrap(m3_texture* texture, m3_texture_wrap wrap);
m3_texture_filter m3_texture_get_filter(const m3_texture* texture);
m3_texture_wrap m3_texture_get_wrap(const m3_texture* texture);
/* Normalized UVs. Linear uses texel centers (u*width - 0.5).
 * RGB8 has alpha=1. Returns 0 for NULL/nonfinite input; writes white when
 * out_rgba is non-NULL on failure. No allocations. No sRGB conversion. */
int m3_texture_sample(const m3_texture* texture, float u, float v, float out_rgba[4]);
#endif
