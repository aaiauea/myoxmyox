/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_display.h - application-level display / DPI model for Myoxmyox.
 *
 * Wraps Mini3's m3_viewport so the runtime keeps one clear mapping between:
 *   - physical framebuffer pixels (the 3D render target size), and
 *   - logical UI coordinates (device-independent points / dp / CSS px).
 *
 * UI scaling policy lives here (Myoxmyox), not in Mini3: the engine only
 * offers m3_viewport conversion helpers. The 3D render resolution follows
 * the physical size only; density changes never change the render resolution.
 */
#ifndef MYX_DISPLAY_H
#define MYX_DISPLAY_H

#ifdef __cplusplus
extern "C" {
#endif
#include "mini3/m3_viewport.h"
#ifdef __cplusplus
}
#endif

namespace myx {

struct DisplayInfo {
    int physical_width = 0;
    int physical_height = 0;
    int logical_width = 0;
    int logical_height = 0;
    float density = 1.0f;
    float aspect = 1.0f;
};

class MyxDisplay {
public:
    bool init(int physical_width, int physical_height, float density) {
        return m3_viewport_init(&viewport_, physical_width, physical_height,
                                density > 0.0f ? density : 1.0f) != 0;
    }

    /* Surface / window resized: the framebuffer changes size, density stays. */
    bool resize(int physical_width, int physical_height) {
        return m3_viewport_set_framebuffer(&viewport_, physical_width, physical_height) != 0;
    }

    bool set_density(float density) {
        return m3_viewport_set_density(&viewport_, density) != 0;
    }

    bool set_logical(int width, int height) {
        return m3_viewport_set_logical(&viewport_, width, height) != 0;
    }

    bool valid() const { return m3_viewport_valid(&viewport_) != 0; }
    const m3_viewport &viewport() const { return viewport_; }
    float aspect() const { return m3_viewport_aspect(&viewport_); }
    float density() const { return viewport_.scale_x; }
    int physical_width() const { return viewport_.physical_width; }
    int physical_height() const { return viewport_.physical_height; }
    int logical_width() const { return viewport_.logical_width; }
    int logical_height() const { return viewport_.logical_height; }

    /* Pointer/touch position in physical pixels -> logical UI units. */
    bool physical_to_logical(float px, float py, float &lx, float &ly) const {
        return m3_viewport_physical_to_logical(&viewport_, px, py, &lx, &ly) != 0;
    }
    bool logical_to_physical(float lx, float ly, float &px, float &py) const {
        return m3_viewport_logical_to_physical(&viewport_, lx, ly, &px, &py) != 0;
    }
    /* Pointer/touch position in physical pixels -> NDC ([-1,1], y up) using
     * logical coordinates, so UI picking is independent of render resolution. */
    bool physical_to_ndc(float px, float py, float &ndc_x, float &ndc_y) const {
        float lx = 0, ly = 0;
        if (!physical_to_logical(px, py, lx, ly)) return false;
        return m3_viewport_logical_to_ndc(&viewport_, lx, ly, &ndc_x, &ndc_y) != 0;
    }

    DisplayInfo info() const {
        DisplayInfo out;
        out.physical_width = viewport_.physical_width;
        out.physical_height = viewport_.physical_height;
        out.logical_width = viewport_.logical_width;
        out.logical_height = viewport_.logical_height;
        out.density = viewport_.scale_x;
        out.aspect = aspect();
        return out;
    }

private:
    m3_viewport viewport_{};
};

} /* namespace myx */

#endif /* MYX_DISPLAY_H */
