/* SPDX-License-Identifier: GPL-3.0-only */
#include "myx_2d_internal.h"
#include "stb_image.h"
#include <algorithm>
#include <climits>
#include <cmath>
#include <cstring>
#include <unordered_map>

using namespace myx2d;
struct myx_2d {
    Target target{};
    State state{};
    std::vector<Command> commands;
    std::unordered_map<uint32_t, std::shared_ptr<Texture>> textures;
    uint32_t next = 1;
};
namespace {
myx_2d *create() {
    try {
        return new myx_2d;
    } catch (...) {
        return nullptr;
    }
}
void destroy(myx_2d *r) { delete r; }
bool active(myx_2d *r) { return r && r->target.pixels; }
int begin(myx_2d *r, uint8_t *pixels, int w, int h, size_t stride) {
    if (!r || active(r) || !pixels || w <= 0 || h <= 0 || size_t(w) > SIZE_MAX / 4 ||
        stride < size_t(w) * 4 || stride > SIZE_MAX / size_t(h))
        return -1;
    r->target = {pixels, w, h, stride};
    Bounds full{0, 0, w, h};
    r->state = {full, full, {}, 0};
    return 0;
}
int end(myx_2d *r) {
    if (!active(r))
        return -1;
    int result = 0;
    try {
        std::stable_sort(
            r->commands.begin(), r->commands.end(),
            [](const Command &a, const Command &b) { return a.state.layer < b.state.layer; });
        for (const auto &cmd : r->commands)
            rasterize(r->target, cmd);
    } catch (...) {
        result = -1;
    }
    r->commands.clear();
    r->target = {};
    return result;
}
int viewport(myx_2d *r, int x, int y, int w, int h) {
    if (!active(r) || x < 0 || y < 0 || w <= 0 || h <= 0 || x > r->target.w - w ||
        y > r->target.h - h)
        return -1;
    r->state.viewport = r->state.clip = {x, y, x + w, y + h};
    return 0;
}
int clip(myx_2d *r, int x, int y, int w, int h) {
    if (!active(r) || w < 0 || h < 0)
        return -1;
    auto v = r->state.viewport;
    auto offset = [](int origin, int64_t delta, int limit) {
        return int(std::clamp<int64_t>(origin + delta, origin, limit));
    };
    r->state.clip = {offset(v.left, x, v.right), offset(v.top, y, v.bottom),
                     offset(v.left, int64_t(x) + w, v.right),
                     offset(v.top, int64_t(y) + h, v.bottom)};
    return 0;
}
int layer(myx_2d *r, int index) {
    if (!active(r))
        return -1;
    r->state.layer = index;
    return 0;
}
int transform(myx_2d *r, float x, float y, float angle, float sx, float sy) {
    if (!active(r) || !std::isfinite(x) || !std::isfinite(y) || !std::isfinite(angle) ||
        !std::isfinite(sx) || !std::isfinite(sy) || !sx || !sy)
        return -1;
    r->state.transform = {x, y, std::cos(double(angle)), std::sin(double(angle)), sx, sy};
    return 0;
}
int submit(myx_2d *r, Shape shape, myx_2d_rect b, float thickness, uint32_t color,
           std::shared_ptr<const Texture> image = {}, myx_2d_uv uv = {}, int filter = 0) {
    if (!active(r) || !std::isfinite(b.x) || !std::isfinite(b.y) || !std::isfinite(b.w) ||
        !std::isfinite(b.h) ||
        (shape != Shape::Line && shape != Shape::Circle && shape != Shape::Ring &&
         (b.w <= 0 || b.h <= 0)) ||
        !std::isfinite(thickness) || thickness <= 0)
        return -1;
    try {
        r->commands.push_back({r->state, shape, b, thickness, color, image, uv, filter});
    } catch (...) {
        return -1;
    }
    return 0;
}
int fill(myx_2d *r, myx_2d_rect b, uint32_t c) { return submit(r, Shape::Fill, b, 1, c); }
int outline(myx_2d *r, myx_2d_rect b, float t, uint32_t c) {
    return submit(r, Shape::Outline, b, t, c);
}
int line(myx_2d *r, float x, float y, float u, float v, float t, uint32_t c) {
    return submit(r, Shape::Line, {x, y, u, v}, t, c);
}
int circle(myx_2d *r, float x, float y, float radius, uint32_t c) {
    return submit(r, Shape::Circle, {x, y, 0, 0}, radius, c);
}
int gradient(myx_2d *r, myx_2d_rect b, uint32_t top, uint32_t bottom) {
    int rc = submit(r, Shape::Gradient, b, 1, top);
    if (rc == 0) r->commands.back().color2 = bottom;
    return rc;
}
int rounded(myx_2d *r, myx_2d_rect b, float radius, uint32_t c) {
    if (!std::isfinite(radius) || radius < 0)
        return -1;
    int rc = submit(r, Shape::Rounded, b, 1, c);
    if (rc == 0) r->commands.back().aux = radius;
    return rc;
}
int ring(myx_2d *r, float x, float y, float radius, float thickness, uint32_t c) {
    if (!std::isfinite(radius) || !std::isfinite(thickness) || radius <= 0 || thickness <= 0)
        return -1;
    return submit(r, Shape::Ring, {x, y, radius, 0}, thickness, c);
}
uint32_t texture_create(myx_2d *r, const uint8_t *p, int w, int h) {
    if (!r || !p || !r->next || w <= 0 || h <= 0 || w > 8192 || h > 8192)
        return 0;
    try {
        auto t = std::make_shared<Texture>();
        t->w = w;
        t->h = h;
        t->pixels.assign(p, p + size_t(w) * h * 4);
        r->textures.emplace(r->next, t);
        return r->next++;
    } catch (...) {
        return 0;
    }
}
uint32_t png(myx_2d *r, const void *data, size_t length) {
    if (!r || !data || !length || length > INT_MAX)
        return 0;
    int w, h, n;
    auto p = stbi_load_from_memory(static_cast<const uint8_t *>(data), int(length), &w, &h, &n, 4);
    if (!p)
        return 0;
    auto id = texture_create(r, p, w, h);
    stbi_image_free(p);
    return id;
}
int release(myx_2d *r, uint32_t id) { return r && r->textures.erase(id) ? 0 : -1; }
const Texture *lookup(myx_2d *r, uint32_t id) {
    if (!r)
        return nullptr;
    auto it = r->textures.find(id);
    return it == r->textures.end() ? nullptr : it->second.get();
}
int sprite(myx_2d *r, uint32_t id, myx_2d_rect b, myx_2d_uv uv, int filter, uint32_t tint) {
    if (!lookup(r, id) || (filter != MYX_2D_NEAREST && filter != MYX_2D_LINEAR))
        return -1;
    for (float f : {uv.u0, uv.v0, uv.u1, uv.v1})
        if (!(f >= 0 && f <= 1))
            return -1;
    return submit(r, Shape::Sprite, b, 1, tint, r->textures.at(id), uv, filter);
}
int measure(myx_2d *r, const myx_2d_font *f, const char *s, int *w, int *h) {
    if (!f || !s || !w || !h || f->cell_w <= 0 || f->cell_h <= 0 || f->count <= 0 ||
        f->first_byte < 0 || f->first_byte > 256 - f->count)
        return -1;
    auto t = lookup(r, f->atlas);
    if (!t || f->count > (t->w / f->cell_w) * (t->h / f->cell_h))
        return -1;
    size_t n = std::strlen(s);
    if (n > size_t(INT_MAX / f->cell_w))
        return -1;
    *w = int(n) * f->cell_w;
    *h = f->cell_h;
    return 0;
}
int text(myx_2d *r, const myx_2d_font *f, const char *s, float x, float y, int align,
         uint32_t tint) {
    int w, h;
    if (!active(r) || !std::isfinite(x) || !std::isfinite(y) || align < 0 || align > 2 ||
        measure(r, f, s, &w, &h))
        return -1;
    auto t = lookup(r, f->atlas);
    int columns = t->w / f->cell_w;
    x -= align * 0.5f * w;
    size_t start = r->commands.size();
    for (; *s; ++s, x += f->cell_w) {
        int i = static_cast<unsigned char>(*s) - f->first_byte;
        if (i < 0 || i >= f->count)
            continue;
        float u = (i % columns) * f->cell_w, v = (i / columns) * h;
        myx_2d_uv uv{u / t->w, v / t->h, (u + f->cell_w) / t->w, (v + h) / t->h};
        if (sprite(r, f->atlas, {x, y, float(f->cell_w), float(h)}, uv, MYX_2D_NEAREST, tint)) {
            r->commands.resize(start);
            return -1;
        }
    }
    return 0;
}
} // namespace
const myx_2d_api *myx_2d_get_api() {
    static const myx_2d_api api = {sizeof(myx_2d_api),
                                   create,
                                   destroy,
                                   begin,
                                   end,
                                   viewport,
                                   clip,
                                   layer,
                                   transform,
                                   fill,
                                   outline,
                                   line,
                                   circle,
                                   texture_create,
                                   png,
                                   release,
                                   sprite,
                                   measure,
                                   text,
                                   gradient,
                                   rounded,
                                   ring};
    return &api;
}
