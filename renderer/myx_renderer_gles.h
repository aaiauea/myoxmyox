/* SPDX-License-Identifier: GPL-3.0-only */
#ifndef MYX_RENDERER_GLES_H
#define MYX_RENDERER_GLES_H
#ifdef __ANDROID__
extern "C" {
#include "mini3/m3_renderer.h"
}
#include <android/native_window.h>
const m3_renderer_interface *myx_gles_renderer_interface(void);
bool myx_gles_read_rgba(void *backend, uint8_t *pixels, int width, int height);
bool myx_gles_draw_rgba_overlay(void *backend, const uint8_t *pixels, int width, int height);
bool myx_gles_present(void *backend);
#endif
#endif
