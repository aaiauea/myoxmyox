/* SPDX-License-Identifier: GPL-3.0-only */
/* myx_png.h - PNG decode helper shared by the 2D renderer and the runtime. */
#ifndef MYX_PNG_H
#define MYX_PNG_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Decode an in-memory PNG into a newly allocated RGBA8 image (top-left
 * origin, 4 bytes per pixel). The caller frees the result with free().
 * Returns NULL if the data is not a valid PNG, is too large (more than
 * 8192 pixels on either side), or allocation fails. `out_w`/`out_h` are
 * written on success (optional). */
uint8_t *myx_png_decode(const void *data, size_t len, int *out_w, int *out_h);

#ifdef __cplusplus
}
#endif
#endif /* MYX_PNG_H */
