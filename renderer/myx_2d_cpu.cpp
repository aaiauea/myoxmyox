/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_2d_internal.h"
#include <algorithm>
#include <cmath>

namespace myx2d {
namespace {
// Straight color in byte units. Accumulate premultiplied samples so invisible
// RGB at the edges of artwork never leaks into a bilinear sample.
struct Color {
    double r, g, b, a;
};
Color sample(const Command &cmd, double x, double y) {
    auto &t = *cmd.image;
    auto uv = cmd.uv;
    double u = (uv.u0 + (double(uv.u1) - uv.u0) * x) * t.w;
    double v = (uv.v0 + (double(uv.v1) - uv.v0) * y) * t.h;
    auto pixel = [&](int i, int j) {
        i = std::clamp(i, 0, t.w - 1);
        j = std::clamp(j, 0, t.h - 1);
        return &t.pixels[4 * (j * t.w + i)];
    };
    if (cmd.filter == MYX_2D_NEAREST) {
        auto p = pixel(int(u), int(v));
        return {double(p[0]), double(p[1]), double(p[2]), double(p[3])};
    }
    // Clamp to texel centers inside the selected atlas region, not its neighbors.
    auto edge = [](double p, double a, double b, int size) {
        double lo = std::min(a, b) * size + 0.5, hi = std::max(a, b) * size - 0.5;
        return (lo <= hi ? std::clamp(p, lo, hi) : p) - 0.5;
    };
    u = edge(u, uv.u0, uv.u1, t.w);
    v = edge(v, uv.v0, uv.v1, t.h);
    int i = int(std::floor(u)), j = int(std::floor(v));
    double fx = u - i, fy = v - j;
    Color out{};
    auto add = [&](int a, int b, double weight) {
        auto p = pixel(a, b);
        double alpha = p[3] * weight;
        out.r += p[0] * alpha;
        out.g += p[1] * alpha;
        out.b += p[2] * alpha;
        out.a += alpha;
    };
    add(i, j, (1 - fx) * (1 - fy));
    add(i + 1, j, fx * (1 - fy));
    add(i, j + 1, (1 - fx) * fy);
    add(i + 1, j + 1, fx * fy);
    if (out.a > 0) {
        out.r /= out.a;
        out.g /= out.a;
        out.b /= out.a;
    }
    return out;
}
void blend(uint8_t *dst, Color src) {
    if (src.a <= 0)
        return;
    double behind = dst[3] * (1 - src.a / 255), alpha = src.a + behind;
    auto channel = [&](double s, double d) {
        return uint8_t((s * src.a + d * behind) / alpha + 0.5);
    };
    dst[0] = channel(src.r, dst[0]);
    dst[1] = channel(src.g, dst[1]);
    dst[2] = channel(src.b, dst[2]);
    dst[3] = uint8_t(alpha + 0.5);
}

// Keep the original distance-to-segment and exact edge-tie behavior in one
// place. In particular, a center-line Bresenham walk would not reproduce the
// round caps or the coverage of a thick stroke.
inline bool line_contains(double x, double y, double dx, double dy,
                          double len2, double limit) {
    double f = len2 ? std::clamp((x * dx + y * dy) / len2, 0., 1.) : 0;
    x -= f * dx;
    y -= f * dy;
    double distance2 = x * x + y * y;
    if (distance2 > limit ||
        (distance2 == limit && (y < 0 || (y == 0 && x < 0))))
        return false;
    return true;
}

// Bound work to the transformed local bounding box intersected with scissor.
// Clamp in double before conversion, including for extreme off-screen inputs.
Bounds bounds(const Command &cmd) {
    auto b = cmd.rect;
    auto &s = cmd.state;
    auto t = s.transform;
    double l = b.x, top = b.y, r = l + b.w, bottom = top + b.h;
    if (cmd.shape == Shape::Circle) {
        l -= cmd.thickness;
        top -= cmd.thickness;
        r += cmd.thickness;
        bottom += cmd.thickness;
    }
    if (cmd.shape == Shape::Ring) {
        double rad = b.w + cmd.thickness * 0.5;
        l = b.x - rad;
        top = b.y - rad;
        r = b.x + rad;
        bottom = b.y + rad;
    }
    if (cmd.shape == Shape::Line) {
        double rad = cmd.thickness / 2;
        l = std::min(b.x, b.w) - rad;
        r = std::max(b.x, b.w) + rad;
        top = std::min(b.y, b.h) - rad;
        bottom = std::max(b.y, b.h) + rad;
    }
    auto clip = s.clip;
    Bounds out{clip.right, clip.bottom, clip.left, clip.top};
    for (double x : {l, r})
        for (double y : {top, bottom}) {
            double px = std::clamp(s.viewport.left + t.x + t.c * t.sx * x - t.s * t.sy * y,
                                   double(clip.left), double(clip.right));
            double py = std::clamp(s.viewport.top + t.y + t.s * t.sx * x + t.c * t.sy * y,
                                   double(clip.top), double(clip.bottom));
            out.left = std::min(out.left, int(px));
            out.right = std::max(out.right, int(std::ceil(px)));
            out.top = std::min(out.top, int(py));
            out.bottom = std::max(out.bottom, int(std::ceil(py)));
        }
    return out;
}
} // namespace
void rasterize(Target target, const Command &cmd) {
    auto area = bounds(cmd);
    auto b = cmd.rect;
    auto t = cmd.state.transform;
    auto c = cmd.color;
    Color tint{double(c >> 24), double((c >> 16) & 255), double((c >> 8) & 255), double(c & 255)};
    Color bottom{0, 0, 0, 0};
    if (cmd.shape == Shape::Gradient) {
        auto c2 = cmd.color2;
        bottom = Color{double(c2 >> 24), double((c2 >> 16) & 255), double((c2 >> 8) & 255),
                       double(c2 & 255)};
    }
    const double corner = cmd.shape == Shape::Rounded
                              ? std::min(cmd.aux, std::min(double(b.w), double(b.h)) * 0.5)
                              : 0.0;
    double dx = double(b.w) - b.x, dy = double(b.h) - b.y, len2 = dx * dx + dy * dy;
    double radius = cmd.thickness;
    double radius2 = radius * radius;
    double line_limit = radius2 / 4;
    const bool identity_line = cmd.shape == Shape::Line && t.c == 1.0 &&
                               t.s == 0.0 && !std::signbit(t.s) &&
                               t.sx == 1.0 && t.sy == 1.0;
    for (int j = area.top; j < area.bottom; ++j) {
        // The row coordinate is invariant across the scanline. Keep the same
        // double-precision inverse mapping and edge-tie rules as before.
        double py = j + 0.5 - cmd.state.viewport.top - t.y;
        for (int i = area.left; i < area.right; ++i) {
            // Inverse-map the destination pixel center to local shape coordinates.
            double px = i + 0.5 - cmd.state.viewport.left - t.x;
            double x, y;
            if (identity_line && std::isfinite(px) && std::isfinite(py)) {
                // With c=1,s=0,sx=sy=1 the generic expression is exactly
                // these two subtractions; avoid its four multiplies/divides.
                x = px - b.x;
                y = py - b.y;
            } else {
                x = (px * t.c + py * t.s) / t.sx - b.x;
                y = (py * t.c - px * t.s) / t.sy - b.y;
            }
            Color src = tint;
            double coverage = 1.0;
            if (cmd.shape == Shape::Line) {
                if (!line_contains(x, y, dx, dy, len2, line_limit)) continue;
            } else if (cmd.shape == Shape::Circle) {
                if (x * x + y * y > radius2)
                    continue;
            } else if (cmd.shape == Shape::Ring) {
                /* x, y are already local offsets from the circle centre. */
                double dist = std::sqrt(x * x + y * y);
                double outer = b.w + cmd.thickness * 0.5;
                double inner = b.w - cmd.thickness * 0.5;
                double cov = std::clamp(outer - dist + 0.5, 0.0, 1.0) *
                             (inner > 0 ? std::clamp(dist - inner + 0.5, 0.0, 1.0) : 1.0);
                if (cov <= 0.0) continue;
                coverage = cov;
            } else {
                if (x < 0 || y < 0 || x >= b.w || y >= b.h)
                    continue;
                if (cmd.shape == Shape::Outline && x >= radius && y >= radius && x < b.w - radius &&
                    y < b.h - radius)
                    continue;
                if (cmd.shape == Shape::Gradient) {
                    double t = std::clamp(y / double(b.h), 0.0, 1.0);
                    src = {tint.r + (bottom.r - tint.r) * t, tint.g + (bottom.g - tint.g) * t,
                           tint.b + (bottom.b - tint.b) * t, tint.a + (bottom.a - tint.a) * t};
                } else if (cmd.shape == Shape::Rounded && corner > 0.0) {
                    // Clip the four corner squares against a circle of radius `corner`.
                    double qx = 0, qy = 0;
                    if (x < corner && y < corner) { qx = corner - x; qy = corner - y; }
                    else if (x >= b.w - corner && y < corner) { qx = x - (b.w - corner); qy = corner - y; }
                    else if (x < corner && y >= b.h - corner) { qx = corner - x; qy = y - (b.h - corner); }
                    else if (x >= b.w - corner && y >= b.h - corner) {
                        qx = x - (b.w - corner); qy = y - (b.h - corner);
                    }
                    if (qx > 0 || qy > 0) {
                        double dist = std::sqrt(qx * qx + qy * qy);
                        coverage = std::clamp(corner - dist + 0.5, 0.0, 1.0);
                        if (coverage <= 0.0) continue;
                    }
                } else if (cmd.shape == Shape::Sprite) {
                    auto p = sample(cmd, x / b.w, y / b.h);
                    src = {p.r * tint.r / 255, p.g * tint.g / 255, p.b * tint.b / 255,
                           p.a * tint.a / 255};
                }
            }
            if (coverage < 1.0) src.a *= coverage;
            blend(target.pixels + size_t(j) * target.stride + size_t(i) * 4, src);
        }
    }
}
} // namespace myx2d
