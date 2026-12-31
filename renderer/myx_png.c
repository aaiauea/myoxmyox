/* SPDX-License-Identifier: GPL-3.0-only */
#define STBI_ONLY_PNG
#define STBI_NO_STDIO
#define STBI_MAX_DIMENSIONS 8192
#define STB_IMAGE_IMPLEMENTATION
/* GCC at -O3 loses the dependency between the PNG tRNS flag and tc16. */
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic ignored "-Wmaybe-uninitialized"
#endif
#include "stb_image.h"
#include "myx_png.h"
#include <stdlib.h>

uint8_t *myx_png_decode(const void *data, size_t len, int *out_w, int *out_h) {
    if (!data || len == 0 || len > 0x7fffffff) return NULL;
    int w = 0, h = 0, n = 0;
    unsigned char *p = stbi_load_from_memory((const unsigned char *)data, (int)len,
                                            &w, &h, &n, 4);
    if (!p) return NULL;
    if (out_w) *out_w = w;
    if (out_h) *out_h = h;
    return (uint8_t *)p;
}
