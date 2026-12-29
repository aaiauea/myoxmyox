/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_platform_surface.h - Presentation and surface lifecycle.
 *
 * The engine renders into a portable RGBA8 framebuffer. A platform adapter owns
 * the window/surface/context and receives finished frames. GPU presentation
 * (Android EGL/GLES, a desktop window, a browser canvas) stays entirely in the
 * adapter; the core never touches EGL, SurfaceView, HWND, Cocoa or DOM APIs.
 *
 * The renderer's MyxRendererBackend (renderer/myx_render_backend.h) is the
 * in-engine GPU contract used by Android's GLES adapter. This interface is the
 * host-side complement for adapters that prefer to own presentation directly.
 */
#ifndef MYX_PLATFORM_SURFACE_H
#define MYX_PLATFORM_SURFACE_H

namespace myx {

class PlatformSurface {
public:
    virtual ~PlatformSurface() = default;

    /* Present one finished RGBA8 frame (top-left origin, tightly packed).
     * Returns 0 on success, -1 when the surface is unavailable. */
    virtual int present(const unsigned char *rgba, int width, int height) = 0;

    /* The host surface was created, resized or destroyed. Adapters use this to
     * keep their context and dimensions in sync; `width`/`height` are 0 when
     * the surface is gone. */
    virtual void surface_changed(int width, int height) = 0;

    /* true when a surface is currently available. */
    virtual bool has_surface() const = 0;
};

} /* namespace myx */

#endif /* MYX_PLATFORM_SURFACE_H */
