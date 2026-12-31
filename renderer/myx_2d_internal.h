/* SPDX-License-Identifier: GPL-3.0-only */
#pragma once
#include "myx_2d.h"
#include <memory>
#include <vector>

namespace myx2d {
struct Target {
    uint8_t *pixels;
    int w, h;
    size_t stride;
};
struct Texture {
    int w, h;
    std::vector<uint8_t> pixels;
};
struct Bounds {
    int left, top, right, bottom;
};
struct Transform {
    double x = 0, y = 0, c = 1, s = 0, sx = 1, sy = 1;
};
struct State {
    Bounds viewport, clip;
    Transform transform;
    int layer;
};
enum class Shape { Fill, Outline, Line, Circle, Sprite, Gradient, Rounded, Ring };
struct Command {
    State state;
    Shape shape;
    myx_2d_rect rect; // Line stores both endpoints instead of extents
    double thickness;
    myx_2d_color color;
    std::shared_ptr<const Texture> image;
    myx_2d_uv uv;
    int filter;
    myx_2d_color color2 = 0; // gradient bottom color
    double aux = 0;          // rounded corner radius
};
void rasterize(Target target, const Command &cmd);
} // namespace myx2d
