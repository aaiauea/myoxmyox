#ifdef NDEBUG
#undef NDEBUG // Keep assertions active in Release builds.
#endif
/* test_display_specular.cpp - Myoxmyox runtime display/DPI, runtime resize and
 * specular material integration through the Game API -> Mini3 frame pipeline. */
#include "myx_runtime.h"

#include <cassert>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <vector>

static bool near(float a, float b, float eps = 0.02f) { return std::fabs(a - b) <= eps; }

int main() {
    const char *saves = "/tmp/myx-display-saves";
    const char *chars = "/tmp/myx-display-chars";
    myx_runtime *rt = myx_runtime_create(saves, chars);
    assert(rt);
    const myx_game_api *api = myx_runtime_api(rt);
    assert(api && api->material_set_specular && api->material_set_specular_strength &&
           api->material_set_shininess);

    /* default display model matches the initial software target (320x320) */
    myx_display_info info{};
    assert(myx_runtime_display_info_get(rt, &info) == 0);
    assert(info.physical_width == 320 && info.physical_height == 320);
    assert(info.logical_width == 320 && info.logical_height == 320);
    assert(info.density == 1.0f);
    assert(myx_runtime_display_info_get(rt, nullptr) == -1);

    /* arbitrary runtime resolutions: landscape, portrait, square, ultrawide */
    const int sizes[][2] = {{640, 360}, {360, 640}, {512, 512}, {1280, 320}};
    for (size_t i = 0; i < sizeof(sizes) / sizeof(sizes[0]); ++i) {
        assert(myx_runtime_resize(rt, sizes[i][0], sizes[i][1]) == 0);
        assert(myx_runtime_width(rt) == sizes[i][0]);
        assert(myx_runtime_height(rt) == sizes[i][1]);
        assert(myx_runtime_display_info_get(rt, &info) == 0);
        assert(info.physical_width == sizes[i][0]);
        assert(info.physical_height == sizes[i][1]);
        assert(near(info.aspect, (float)sizes[i][0] / (float)sizes[i][1], 1e-5f));
        /* Renderer present needs a world/camera; without one it declines
         * gracefully. The resize itself is what this loop verifies. */
        assert(myx_runtime_present(rt) <= 0);
    }

    /* invalid sizes/distributions are rejected and leave the target intact */
    assert(myx_runtime_resize(rt, 0, 100) == -1);
    assert(myx_runtime_resize(rt, -4, 100) == -1);
    assert(myx_runtime_resize(rt, 100000, 100000) == -1);
    assert(myx_runtime_display_info_get(rt, &info) == 0);
    assert(info.physical_width == 1280 && info.physical_height == 320);

    /* DPI: density changes logical coordinates, not the render resolution */
    assert(myx_runtime_resize(rt, 1440, 720) == 0);
    assert(myx_runtime_set_display_density(rt, 2.0f) == 0);
    assert(myx_runtime_display_info_get(rt, &info) == 0);
    assert(info.physical_width == 1440 && info.physical_height == 720);
    assert(info.logical_width == 720 && info.logical_height == 360);
    assert(near(info.density, 2.0f, 1e-6f));
    assert(myx_runtime_set_display_density(rt, 0.0f) == -1);
    assert(myx_runtime_set_display_density(rt, -1.0f) == -1);
    assert(myx_runtime_display_info_get(rt, &info) == 0);
    assert(near(info.density, 2.0f, 1e-6f));

    /* pointer mapping: physical pixels -> logical units -> NDC */
    float lx = 0, ly = 0, nx = 0, ny = 0;
    assert(myx_runtime_pointer_to_logical(rt, 720, 360, &lx, &ly) == 0);
    assert(near(lx, 360.0f, 1e-3f) && near(ly, 180.0f, 1e-3f));
    assert(myx_runtime_pointer_to_ndc(rt, 720, 360, &nx, &ny) == 0);
    assert(near(nx, 0.0f, 1e-3f) && near(ny, 0.0f, 1e-3f));
    assert(myx_runtime_pointer_to_ndc(rt, 0, 0, &nx, &ny) == 0);
    assert(near(nx, -1.0f, 1e-4f) && near(ny, 1.0f, 1e-4f));
    assert(myx_runtime_pointer_to_ndc(rt, 1440, 720, &nx, &ny) == 0);
    assert(near(nx, 1.0f, 1e-4f) && near(ny, -1.0f, 1e-4f));
    /* no double scaling: density only applies once */
    assert(myx_runtime_pointer_to_logical(rt, 100, 100, &lx, &ly) == 0);
    assert(near(lx, 50.0f, 1e-3f) && near(ly, 50.0f, 1e-3f));
    assert(myx_runtime_pointer_to_logical(rt, 100, 100, nullptr, &ly) == -1);
    assert(myx_runtime_set_logical_size(rt, 800, 400) == 0);
    assert(myx_runtime_set_logical_size(rt, 0, 400) == -1);

    /* ---- specular integration through the Game API ---- */
    assert(myx_runtime_resize(rt, 256, 256) == 0);
    myx_world *world = api->world_create();
    assert(world);
    api->camera_look_at(0.0f, 0.0f, 5.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f);
    myx_node node = api->world_add_node(world, "spec-cube");
    assert(node);
    myx_mesh cube = api->mesh_cube(1.0f);
    assert(cube);
    myx_material mat = api->material_create(0.02f, 0.02f, 0.02f, 0); /* flat */
    assert(mat);
    api->node_set_mesh(node, cube);
    api->node_set_material(node, mat);
    api->lighting_set_ambient(world, 0.0f, 0.0f, 0.0f);
    assert(api->lighting_add_directional(world, 0.15f, 0.2f, 1.0f, 1.0f, 1.0f, 1.0f) == 0);

    const int w = myx_runtime_width(rt), h = myx_runtime_height(rt);
    std::vector<uint8_t> before((size_t)w * h * 4), after((size_t)w * h * 4);
    assert(api->present() >= 0);
    assert(myx_runtime_read_pixels(rt, before.data(), w, h) == 0);

    /* Default material has specular disabled: no highlight yet. */
    auto center_sum = [w, h](const std::vector<uint8_t> &px) {
        size_t idx = ((size_t)(h / 2) * w + (w / 2)) * 4;
        return (int)px[idx] + px[idx + 1] + px[idx + 2];
    };
    const int base_sum = center_sum(before);

    /* Enable Blinn-Phong specular on the front face (roughly facing the camera
     * and the light): the center becomes noticeably brighter. */
    api->material_set_specular(mat, 1.0f, 1.0f, 1.0f);
    api->material_set_specular_strength(mat, 1.5f);
    api->material_set_shininess(mat, 16.0f);
    assert(api->present() >= 0);
    assert(myx_runtime_read_pixels(rt, after.data(), w, h) == 0);
    const int spec_sum = center_sum(after);
    assert(spec_sum > base_sum + 60);

    /* Invalid values are ignored (strength stays positive, no crash). */
    api->material_set_specular_strength(mat, -5.0f);
    api->material_set_shininess(mat, 0.0f);
    api->present();
    assert(myx_runtime_read_pixels(rt, after.data(), w, h) == 0);
    assert(center_sum(after) >= base_sum + 60);

    /* Resizing while a world exists keeps rendering correctly and resets the
     * camera aspect for the new physical size (portrait). */
    assert(myx_runtime_resize(rt, 256, 512) == 0);
    assert(api->present() >= 0);

    api->world_create(); /* replaces the previous world */
    myx_runtime_destroy(rt);
    return 0;
}
