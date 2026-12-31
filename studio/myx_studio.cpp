/* SPDX-License-Identifier: GPL-3.0-only */
/*
 * myx_studio.cpp - Myoxmyox Studio: interactive avatar lab and renderer demo.
 *
 * A graphical entry point for Myoxmyox that needs no window system:
 *  - interactive mode draws the world + HUD into the terminal with ANSI
 *    truecolor half blocks and reads keys from a raw termios stdin;
 *  - headless mode renders N frames and writes a PNG screenshot
 *    (--frames N --out file.png --width W --height H).
 *
 * The scene is built entirely on the public Game API (meshes, materials,
 * lighting, skybox, particles, decals, character model) and the HUD uses the
 * public 2D API (gradients, rounded rectangles, rings, sprites, text).
 */
#include "myx_runtime.h"
#include "myx_game_api.h"
#include "myx_2d.h"
#include "myx_character.h"
#include "myx_character_store.h"
#include "myx_platform_posix.h"
#include "studio_font.h"

#include <termios.h>
#include <sys/ioctl.h>
#include <unistd.h>
#include <signal.h>
#include <time.h>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>

namespace {

constexpr int kDecalMax = 24;

struct Studio {
    myx_runtime *rt = nullptr;
    const myx_game_api *api = nullptr;
    myx_world *world = nullptr;

    /* scene handles (rebuilt when the avatar changes) */
    myx_node char_root = nullptr;
    myx_node orb = nullptr;
    myx_node torus = nullptr;
    myx_node cone = nullptr;
    myx_particle_emitter sparks = nullptr;

    /* camera orbit */
    float yaw = 0.52f;
    float pitch = 0.32f;
    float dist = 8.2f;

    /* animation / toggles */
    float time = 0.0f;
    int animate = 1;
    int lights_on = 1;
    int particles_on = 1;
    int quit = 0;
    int dirty = 0;

    /* character edit snapshot */
    float shape[6] = {1, 1, 1, 1, 1, 1};

    /* HUD font (rebuilt when the scale changes) */
    myx_2d_texture font_tex = 0;
    myx_2d_font font = {};
    int font_scale = 0;

    myx_frame_stats stats = {};
    double fps = 30.0;
    float fps_smooth = 30.0f;

    int width = 800, height = 500;
};

static float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }

static myx_character *active_char(Studio &s) {
    return const_cast<myx_character *>(s.api->get_active_character());
}

static const char *hat_name(int hat) {
    switch (hat) {
        case MYX_HAT_COWBOY: return "COWBOY";
        case MYX_HAT_HEAD_CUBE: return "HEAD CUBE";
        case MYX_HAT_TOP_HAT: return "TOP HAT";
        case MYX_HAT_CAP: return "CAP";
        case MYX_HAT_CROWN: return "CROWN";
        default: return "NONE";
    }
}

/* ------------------------------------------------------------------ textures */

/* Procedural checker ground tile with a thin panel line on each cell. */
static const uint8_t *ground_texture_bytes() {
    static uint8_t pixels[128 * 128 * 4];
    static bool built = false;
    if (!built) {
        for (int y = 0; y < 128; y++)
            for (int x = 0; x < 128; x++) {
                int cx = (x / 32 + y / 32) & 1;
                int lx = x % 32, ly = y % 32;
                int line = (lx == 0 || ly == 0);
                float base = cx ? 0.42f : 0.30f;
                if (line) base = 0.16f;
                if (lx == 1 || ly == 1) base *= 1.18f;
                uint8_t v = (uint8_t)(clampf(base, 0.0f, 1.0f) * 255.0f);
                uint8_t *p = &pixels[(y * 128 + x) * 4];
                p[0] = (uint8_t)(v * 0.88f);
                p[1] = (uint8_t)(v * 0.94f);
                p[2] = (uint8_t)(v * 1.0f);
                p[3] = 255;
            }
        built = true;
    }
    return pixels;
}

/* Radial ring decal: warm ring and centre dot with soft alpha. */
static const uint8_t *ring_decal_bytes() {
    static uint8_t pixels[64 * 64 * 4];
    static bool built = false;
    if (!built) {
        for (int y = 0; y < 64; y++)
            for (int x = 0; x < 64; x++) {
                float dx = (x + 0.5f) / 64.0f * 2.0f - 1.0f;
                float dy = (y + 0.5f) / 64.0f * 2.0f - 1.0f;
                float d = std::sqrt(dx * dx + dy * dy);
                float ring = 1.0f - clampf((std::fabs(d - 0.72f) - 0.07f) / 0.06f, 0.0f, 1.0f);
                float dot = 1.0f - clampf((d - 0.16f) / 0.06f, 0.0f, 1.0f);
                float fill = 1.0f - clampf((d - 0.96f) / 0.04f, 0.0f, 1.0f);
                float a = clampf(ring + dot * 0.9f, 0.0f, 1.0f);
                uint8_t *p = &pixels[(y * 64 + x) * 4];
                p[0] = 255;
                p[1] = 255;
                p[2] = 255;
                p[3] = (uint8_t)(a * fill * 255.0f);
            }
        built = true;
    }
    return pixels;
}

/* Soft round particle sprite. */
static const uint8_t *spark_texture_bytes() {
    static uint8_t pixels[32 * 32 * 4];
    static bool built = false;
    if (!built) {
        for (int y = 0; y < 32; y++)
            for (int x = 0; x < 32; x++) {
                float dx = (x + 0.5f) / 16.0f - 1.0f;
                float dy = (y + 0.5f) / 16.0f - 1.0f;
                float d = std::sqrt(dx * dx + dy * dy);
                float a = clampf(1.0f - d, 0.0f, 1.0f);
                a = a * a;
                uint8_t *p = &pixels[(y * 32 + x) * 4];
                p[0] = p[1] = p[2] = 255;
                p[3] = (uint8_t)(a * 255.0f);
            }
        built = true;
    }
    return pixels;
}

/* ------------------------------------------------------------------ scene */

static myx_node add_mesh_node(Studio &s, const char *name, myx_mesh mesh, myx_material mat,
                              float x, float y, float z) {
    myx_node n = s.api->world_add_node(s.world, name);
    if (!n) return nullptr;
    s.api->node_set_mesh(n, mesh);
    s.api->node_set_material(n, mat);
    s.api->node_set_position(n, x, y, z);
    return n;
}

static myx_material lit_material(Studio &s, float r, float g, float b, int gouraud,
                                 float spec_strength, float shininess,
                                 float sr, float sg, float sb) {
    myx_material m = s.api->material_create_ex(r, g, b, gouraud, 1.0f);
    if (m) {
        s.api->material_set_specular(m, sr, sg, sb);
        s.api->material_set_specular_strength(m, spec_strength);
        s.api->material_set_shininess(m, shininess);
    }
    return m;
}

static void apply_lights(Studio &s, float orb_x, float orb_y, float orb_z) {
    const myx_game_api *api = s.api;
    /* world_create seeds two directional lights (slots 0 and 1); the studio
     * adds a key light in slot 2 and three point lights (warm, cool, orb). */
    if (s.lights_on) {
        api->lighting_set_ambient(s.world, 0.20f, 0.22f, 0.28f);
        api->lighting_set_directional(s.world, 0, 0.4f, 1.0f, 0.6f, 0.26f, 0.26f, 0.30f);
        api->lighting_set_directional(s.world, 1, -0.5f, 0.3f, -0.6f, 0.08f, 0.10f, 0.18f);
        api->lighting_set_directional(s.world, 2, -0.45f, 0.80f, 0.55f, 1.00f, 0.96f, 0.88f);
        api->lighting_set_point(s.world, 0, -2.6f, 2.3f, 2.4f, 1.65f, 0.95f, 0.45f);
        api->lighting_set_point(s.world, 1, 2.7f, 2.1f, 2.1f, 0.40f, 0.85f, 1.65f);
        api->lighting_set_point(s.world, 2, orb_x, orb_y, orb_z, 1.70f, 1.15f, 0.50f);
    } else {
        api->lighting_set_ambient(s.world, 0.56f, 0.59f, 0.66f);
        api->lighting_set_directional(s.world, 0, 0.4f, 1.0f, 0.6f, 0.0f, 0.0f, 0.0f);
        api->lighting_set_directional(s.world, 1, -0.5f, 0.3f, -0.6f, 0.0f, 0.0f, 0.0f);
        api->lighting_set_directional(s.world, 2, -0.45f, 0.80f, 0.55f, 0.07f, 0.07f, 0.08f);
        api->lighting_set_point(s.world, 0, -2.6f, 2.3f, 2.4f, 0.0f, 0.0f, 0.0f);
        api->lighting_set_point(s.world, 1, 2.7f, 2.1f, 2.1f, 0.0f, 0.0f, 0.0f);
        api->lighting_set_point(s.world, 2, orb_x, orb_y, orb_z, 0.0f, 0.0f, 0.0f);
    }
}

static void stamp_decal(Studio &s, float x, float z) {
    const myx_game_api *api = s.api;
    if (!s.world || api->decal_count(s.world) >= kDecalMax) return;
    myx_texture ring_tex = api->texture_create(ring_decal_bytes(), 64, 64);
    if (!ring_tex) return;
    myx_ray ray = {};
    ray.struct_size = sizeof(ray);
    ray.origin[0] = x; ray.origin[1] = 6.0f; ray.origin[2] = z;
    ray.direction[1] = -1.0f;
    ray.max_distance = 12.0f;
    myx_decal_desc d = {};
    d.struct_size = sizeof(d);
    d.texture = ring_tex;
    d.position[0] = x; d.position[1] = 0.0f; d.position[2] = z;
    d.normal[1] = 1.0f;
    d.width = d.height = 1.25f;
    d.tint_rgba[0] = 1.0f; d.tint_rgba[1] = 0.82f; d.tint_rgba[2] = 0.35f; d.tint_rgba[3] = 1.0f;
    d.opacity = 0.92f;
    d.lifetime = 0.0f;
    d.fade_duration = 1.0f;
    d.depth_bias = 0.02f;
    d.max_angle_degrees = 60.0f;
    api->decal_create_raycast(s.world, &ray, &d);
}

static bool rebuild_scene(Studio &s) {
    const myx_game_api *api = s.api;
    myx_character *c = active_char(s);
    if (!api || !c) return false;

    s.world = api->world_create();
    if (!s.world) return false;
    myx_world *w = s.world;

    /* sky + lights */
    myx_skybox sky = api->skybox_create_gradient(0.07f, 0.09f, 0.16f, 0.30f, 0.48f, 0.80f);
    if (sky) api->world_set_skybox(w, sky);
    api->lighting_add_directional(w, -0.45f, 0.80f, 0.55f, 0.95f, 0.92f, 0.85f);
    api->lighting_add_point(w, -2.6f, 2.3f, 2.4f, 1.65f, 0.95f, 0.45f, 1.0f, 0.30f, 0.10f);
    api->lighting_add_point(w, 2.7f, 2.1f, 2.1f, 0.40f, 0.85f, 1.65f, 1.0f, 0.30f, 0.10f);
    api->lighting_add_point(w, 1.5f, 2.4f, 0.0f, 1.70f, 1.15f, 0.50f, 1.0f, 0.30f, 0.10f);
    apply_lights(s, 1.5f, 2.4f, 0.0f);

    /* floor: textured checker with light specular sheen */
    myx_texture ground_tex = api->texture_create(ground_texture_bytes(), 128, 128);
    myx_material ground_mat = lit_material(s, 1.0f, 1.0f, 1.0f, MYX_SHADING_GOURAUD,
                                           0.28f, 16.0f, 0.75f, 0.82f, 1.0f);
    if (ground_tex) api->material_set_texture(ground_mat, ground_tex);
    myx_node floor = add_mesh_node(s, "floor", api->mesh_plane(36.0f, 36.0f), ground_mat, 0, 0, 0);
    (void)floor;

    /* showcase ring inlaid in the floor */
    myx_material ring_mat = lit_material(s, 1.0f, 0.74f, 0.28f, MYX_SHADING_GOURAUD,
                                         1.10f, 48.0f, 1.0f, 0.86f, 0.55f);
    add_mesh_node(s, "showcase_ring", api->mesh_torus(3.55f, 0.045f, 72, 10), ring_mat, 0, 0.05f, 0);

    /* pedestal for the avatar */
    myx_material ped_mat = lit_material(s, 0.20f, 0.24f, 0.33f, MYX_SHADING_GOURAUD,
                                        0.65f, 28.0f, 0.65f, 0.78f, 1.0f);
    add_mesh_node(s, "pedestal", api->mesh_cylinder(1.25f, 0.26f, 64), ped_mat, 0, 0.13f, 0);
    myx_material trim_mat = lit_material(s, 1.0f, 0.62f, 0.28f, MYX_SHADING_GOURAUD,
                                         0.9f, 40.0f, 1.0f, 0.8f, 0.55f);
    add_mesh_node(s, "pedestal_trim", api->mesh_torus(1.25f, 0.035f, 64, 10), trim_mat, 0, 0.27f, 0);

    /* avatar */
    s.char_root = api->build_character_model(w, c, 1.85f);
    if (s.char_root) api->node_set_position(s.char_root, 0.0f, 0.26f, 0.0f);

    /* primitive showcase on the far arc */
    myx_material red = lit_material(s, 0.82f, 0.16f, 0.16f, MYX_SHADING_GOURAUD,
                                    0.95f, 36.0f, 1.0f, 0.90f, 0.78f);
    add_mesh_node(s, "gem_sphere", api->mesh_sphere(0.50f, 48, 28), red, -1.95f, 0.54f, -1.65f);

    myx_material green = lit_material(s, 0.12f, 0.62f, 0.34f, MYX_SHADING_GOURAUD,
                                      1.15f, 64.0f, 0.80f, 1.0f, 0.90f);
    add_mesh_node(s, "jade_cylinder", api->mesh_cylinder(0.32f, 0.92f, 48), green, -1.25f, 0.50f, -2.15f);

    myx_material blue = lit_material(s, 0.18f, 0.36f, 0.88f, MYX_SHADING_GOURAUD,
                                     0.70f, 32.0f, 0.70f, 0.82f, 1.0f);
    s.cone = add_mesh_node(s, "cobalt_cone", api->mesh_cone(0.42f, 1.05f, 48), blue, 0.0f, 0.56f, -2.55f);

    myx_material gold = lit_material(s, 0.95f, 0.70f, 0.25f, MYX_SHADING_GOURAUD,
                                     1.30f, 56.0f, 1.0f, 0.88f, 0.60f);
    s.torus = add_mesh_node(s, "gold_torus", api->mesh_torus(0.44f, 0.16f, 48, 24), gold, 1.15f, 0.64f, -1.80f);

    /* translucent glass block: alpha blend demo */
    myx_material glass = api->material_create_ex(0.35f, 0.85f, 1.0f, MYX_SHADING_GOURAUD, 0.38f);
    if (glass) {
        api->material_set_specular(glass, 0.85f, 0.95f, 1.0f);
        api->material_set_specular_strength(glass, 0.9f);
        api->material_set_shininess(glass, 48.0f);
    }
    myx_node glass_n = add_mesh_node(s, "glass_block", api->mesh_box(0.80f, 1.05f, 0.80f), glass, 1.95f, 0.60f, 1.15f);
    if (glass_n) api->node_set_euler(glass_n, 0.0f, 0.6f, 0.0f);

    /* unlit glowing orb that lights the avatar as it orbits */
    myx_material orb_mat = api->material_create_ex(1.0f, 0.80f, 0.42f, MYX_SHADING_UNLIT, 1.0f);
    if (orb_mat) api->material_set_emissive(orb_mat, 1.0f, 0.78f, 0.38f);
    s.orb = add_mesh_node(s, "orb", api->mesh_sphere(0.15f, 20, 12), orb_mat, 1.9f, 2.45f, 0.0f);

    /* particle fountain near the pedestal */
    myx_texture spark_tex = api->texture_create(spark_texture_bytes(), 32, 32);
    myx_particle_emitter_desc pd = {};
    pd.struct_size = sizeof(pd);
    pd.space = MYX_PARTICLE_SPACE_WORLD;
    pd.texture = spark_tex;
    pd.position[0] = -1.45f; pd.position[1] = 0.10f; pd.position[2] = 1.50f;
    pd.rotation_xyzw[3] = 1.0f;
    pd.emission_rate = 34.0f;
    pd.emitting = s.particles_on ? 1 : 0;
    pd.lifetime_min = 0.9f; pd.lifetime_max = 1.7f;
    pd.velocity[0] = 0.0f; pd.velocity[1] = 1.50f; pd.velocity[2] = 0.0f;
    pd.velocity_spread[0] = 0.30f; pd.velocity_spread[1] = 0.25f; pd.velocity_spread[2] = 0.30f;
    pd.position_spread[0] = 0.10f; pd.position_spread[1] = 0.02f; pd.position_spread[2] = 0.10f;
    pd.gravity_scale = 0.22f;
    pd.damping = 0.35f;
    pd.size_begin_min = 0.09f; pd.size_begin_max = 0.15f;
    pd.size_end_min = 0.015f; pd.size_end_max = 0.03f;
    pd.color_begin_min[0] = 0.25f; pd.color_begin_min[1] = 0.85f; pd.color_begin_min[2] = 1.0f; pd.color_begin_min[3] = 1.0f;
    pd.color_begin_max[0] = 0.45f; pd.color_begin_max[1] = 1.0f; pd.color_begin_max[2] = 1.0f; pd.color_begin_max[3] = 1.0f;
    pd.color_end_min[0] = 0.65f; pd.color_end_min[1] = 0.20f; pd.color_end_min[2] = 1.0f; pd.color_end_min[3] = 0.0f;
    pd.color_end_max[0] = 0.85f; pd.color_end_max[1] = 0.35f; pd.color_end_max[2] = 1.0f; pd.color_end_max[3] = 0.0f;
    pd.angular_velocity_min = -1.5f; pd.angular_velocity_max = 1.5f;
    pd.capacity = 192;
    pd.seed = 0x53545544u;
    s.sparks = api->particle_emitter_create(w, &pd);

    /* two starting decals (a straight raycast + a direct projection) */
    stamp_decal(s, 0.95f, 1.75f);
    stamp_decal(s, -1.05f, 1.65f);
    stamp_decal(s, 0.0f, 2.35f);
    return true;
}

static void adjust_shape(Studio &s, int field, float delta) {
    myx_character *c = active_char(s);
    if (!c) return;
    myx_body_shape bs;
    myx_character_get_body_shape(c, &bs);
    float *f = field == 0 ? &bs.height : field == 1 ? &bs.width : field == 2 ? &bs.head : &bs.legs;
    *f = clampf(*f + delta, 0.5f, 2.0f);
    myx_character_set_body_shape(c, &bs);
    s.dirty = 1;
}

static void reset_shape(Studio &s) {
    myx_character *c = active_char(s);
    if (!c) return;
    s.api->character_set_body_shape(c, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f, 1.0f);
    s.dirty = 1;
}

static void next_hat(Studio &s) {
    myx_character *c = active_char(s);
    if (!c) return;
    int h = (int)myx_character_hat(c);
    h = (h + 1) % (int)MYX_HAT_COUNT;
    myx_character_set_hat(c, (myx_hat)h);
    s.dirty = 1;
}

/* ------------------------------------------------------------------ HUD font */

static void ensure_font(Studio &s, const myx_2d_api *ui, myx_2d *canvas, int scale) {
    if (scale < 1) scale = 1;
    if (scale > 2) scale = 2;
    if (s.font_tex && s.font_scale == scale) return;
    if (s.font_tex) {
        ui->texture_destroy(canvas, s.font_tex);
        s.font_tex = 0;
    }
    int cell_w = 6 * scale, cell_h = 8 * scale;
    int rows = (STUDIO_FONT_COUNT + STUDIO_FONT_COLS - 1) / STUDIO_FONT_COLS;
    int aw = STUDIO_FONT_COLS * cell_w, ah = rows * cell_h;
    std::vector<uint8_t> atlas((size_t)aw * ah * 4, 0);
    for (int g = 0; g < STUDIO_FONT_COUNT; g++) {
        int gx = (g % STUDIO_FONT_COLS) * cell_w;
        int gy = (g / STUDIO_FONT_COLS) * cell_h;
        int ox = (cell_w - 5 * scale) / 2;
        int oy = (cell_h - 7 * scale) / 2;
        const char *glyph = STUDIO_FONT_GLYPHS[g];
        for (int r = 0; r < 7; r++)
            for (int c = 0; c < 5; c++)
                if (glyph[r * 6 + c] == '#')
                    for (int sy = 0; sy < scale; sy++)
                        for (int sx = 0; sx < scale; sx++) {
                            int px = gx + ox + c * scale + sx;
                            int py = gy + oy + r * scale + sy;
                            uint8_t *p = &atlas[((size_t)py * aw + px) * 4];
                            p[0] = p[1] = p[2] = p[3] = 255;
                        }
    }
    s.font_tex = ui->texture_create(canvas, atlas.data(), aw, ah);
    s.font.atlas = s.font_tex;
    s.font.cell_w = cell_w;
    s.font.cell_h = cell_h;
    s.font.first_byte = STUDIO_FONT_FIRST;
    s.font.count = STUDIO_FONT_COUNT;
    s.font_scale = s.font_tex ? scale : 0;
}

static int text_width(const Studio &s, const char *text) {
    return (int)strlen(text) * s.font.cell_w;
}

static void hud_text(Studio &s, const myx_2d_api *ui, myx_2d *c, float x, float y,
                     const char *text, uint32_t color, int align) {
    if (!s.font_tex) return;
    char buf[160];
    size_t n = strlen(text);
    if (n >= sizeof(buf)) n = sizeof(buf) - 1;
    for (size_t i = 0; i < n; i++) {
        char ch = text[i];
        if (ch >= 'a' && ch <= 'z') ch = (char)(ch - 'a' + 'A');
        if (ch < STUDIO_FONT_FIRST || ch >= STUDIO_FONT_FIRST + STUDIO_FONT_COUNT) ch = ' ';
        buf[i] = ch;
    }
    buf[n] = '\0';
    ui->text(c, &s.font, buf, x, y, align, color);
}

/* ------------------------------------------------------------------ HUD */

static void draw_bar(Studio &s, const myx_2d_api *ui, myx_2d *c, float x, float y,
                     float w, const char *label, float value, float lo, float hi,
                     uint32_t accent_top, uint32_t accent_bottom) {
    hud_text(s, ui, c, x, y - 4.0f, label, 0x9fb3c8ff, MYX_2D_LEFT);
    float bx = x + 82.0f, bw = w - 82.0f - 44.0f, bh = 8.0f;
    ui->fill_rounded_rect(c, myx_2d_rect{bx, y + 1.0f, bw, bh}, 4.0f, 0x060b14d8);
    float frac = clampf((value - lo) / (hi - lo), 0.0f, 1.0f);
    float fw = 4.0f + (bw - 4.0f) * frac;
    ui->fill_rect_gradient(c, myx_2d_rect{bx, y + 1.0f, fw, bh}, accent_top, accent_bottom);
    char val[16];
    snprintf(val, sizeof(val), "%.2f", (double)value);
    hud_text(s, ui, c, x + w, y - 4.0f, val, 0xe6eef8ff, MYX_2D_RIGHT);
}

static const char *const kControlKeys[] = {
    "A D", "W S", "- +", "T G", "Y H", "U J", "I K", "N", "R", "L", "P", "B", "SPACE", "Q"
};
static const char *const kControlLabels[] = {
    "ORBIT YAW", "ORBIT PITCH", "ZOOM", "HEIGHT", "WIDTH", "HEAD", "LEGS",
    "NEXT HAT", "RESET AVATAR", "LIGHTS", "PARTICLES", "STAMP DECAL", "PAUSE MOTION", "QUIT"
};

static void draw_overlay(void *user, const myx_2d_api *ui, myx_2d *c, int w, int h) {
    Studio &s = *(Studio *)user;
    s.width = w;
    s.height = h;
    if (!ui || !c || w < 16 || h < 16) return;

    int compact = (w < 420 || h < 250);
    ensure_font(s, ui, c, compact ? 1 : 2);
    if (!s.font_tex) return;

    myx_character *ch = active_char(s);

    if (compact) {
        /* one small translucent panel with terse status lines */
        int line_h = s.font.cell_h + 1;
        char lines[10][40];
        int n = 0;
        snprintf(lines[n++], 40, "MYOXMYOX STUDIO");
        snprintf(lines[n++], 40, "FPS %.1f", (double)s.fps_smooth);
        snprintf(lines[n++], 40, "HT %.1f WD %.1f", (double)s.shape[0], (double)s.shape[1]);
        snprintf(lines[n++], 40, "HD %.1f LG %.1f", (double)s.shape[3], (double)s.shape[5]);
        snprintf(lines[n++], 40, "HAT %s", ch ? hat_name((int)myx_character_hat(ch)) : "NONE");
        snprintf(lines[n++], 40, "LGT %s PRT %s", s.lights_on ? "ON" : "OFF", s.particles_on ? "ON" : "OFF");
        snprintf(lines[n++], 40, "A D W S ORBIT");
        snprintf(lines[n++], 40, "N HAT B DEC R RES");
        snprintf(lines[n++], 40, "L LGT P PRT SPACE");
        snprintf(lines[n++], 40, "Q QUIT");
        int max_lines = (h - 8) / line_h;
        if (max_lines > n) max_lines = n;
        if (max_lines < 1) max_lines = 1;
        int pw = w - 8, ph = max_lines * line_h + 8;
        if (pw > 0 && ph > 0 && ph <= h) {
            ui->fill_rounded_rect(c, myx_2d_rect{4.0f, 4.0f, (float)pw, (float)ph}, 4.0f, 0x0b1220d8);
            for (int i = 0; i < max_lines; i++)
                hud_text(s, ui, c, 8.0f, 8.0f + i * (float)line_h, lines[i],
                         i == 0 ? 0x7fe9ffff : 0xdbe7f3ff, MYX_2D_LEFT);
        }
        return;
    }

    /* ---------- wide layout: left info panel, right controls panel ---------- */
    float lx = 16.0f, ly = 16.0f, lw = (w < 760) ? 264.0f : 304.0f, lh = 240.0f;
    ui->fill_rounded_rect(c, myx_2d_rect{lx + 2.0f, ly + 4.0f, lw, lh}, 16.0f, 0x00000040);
    ui->fill_rect_gradient(c, myx_2d_rect{lx, ly, lw, lh}, 0x16233af0, 0x0a111ce8);
    ui->fill_rounded_rect(c, myx_2d_rect{lx + 16.0f, ly + 14.0f, 52.0f, 4.0f}, 2.0f, 0xff8a4cff);
    hud_text(s, ui, c, lx + 16.0f, ly + 24.0f, "MYOXMYOX STUDIO", 0x7fe9ffff, MYX_2D_LEFT);
    hud_text(s, ui, c, lx + 16.0f, ly + 44.0f, "RENDERER SHOWCASE", 0x8ea5c2ff, MYX_2D_LEFT);

    char line[80];
    snprintf(line, sizeof(line), "FPS %.1f  FRAME %.1f MS", (double)s.fps_smooth,
             (double)(s.stats.update_ms + s.stats.render_ms));
    hud_text(s, ui, c, lx + 16.0f, ly + 66.0f, line, 0xdbe7f3ff, MYX_2D_LEFT);
    snprintf(line, sizeof(line), "SOFTWARE %dX%d", w, h);
    hud_text(s, ui, c, lx + 16.0f, ly + 82.0f, line, 0x8ea5c2ff, MYX_2D_LEFT);

    ui->line(c, lx + 16.0f, ly + 102.0f, lx + lw - 16.0f, ly + 102.0f, 1.0f, 0xffffff1c);
    hud_text(s, ui, c, lx + 16.0f, ly + 108.0f, "AVATAR", 0xffb98cff, MYX_2D_LEFT);
    if (ch) {
        snprintf(line, sizeof(line), "HAT %s", hat_name((int)myx_character_hat(ch)));
        hud_text(s, ui, c, lx + lw - 16.0f, ly + 108.0f, line, 0xffe2a8ff, MYX_2D_RIGHT);
    }
    draw_bar(s, ui, c, lx + 16.0f, ly + 138.0f, lw - 32.0f, "HEIGHT", s.shape[0], 0.5f, 2.0f,
             0xffc46bff, 0xff8a4cff);
    draw_bar(s, ui, c, lx + 16.0f, ly + 160.0f, lw - 32.0f, "WIDTH", s.shape[1], 0.5f, 2.0f,
             0x8fe9ffff, 0x4c9dffff);
    draw_bar(s, ui, c, lx + 16.0f, ly + 182.0f, lw - 32.0f, "HEAD", s.shape[3], 0.5f, 2.0f,
             0xffa8d8ff, 0xc45cffff);
    draw_bar(s, ui, c, lx + 16.0f, ly + 204.0f, lw - 32.0f, "LEGS", s.shape[5], 0.5f, 2.0f,
             0xa8ffc4ff, 0x3cd68aff);

    float rw = 244.0f, rh = 338.0f;
    float rx = (float)w - 16.0f - rw, ry = 16.0f;
    bool show_controls = rx > lx + lw + 120.0f; /* keep a clear view of the scene */
    if (show_controls) {
        ui->fill_rounded_rect(c, myx_2d_rect{rx + 2.0f, ry + 4.0f, rw, rh}, 16.0f, 0x00000040);
        ui->fill_rect_gradient(c, myx_2d_rect{rx, ry, rw, rh}, 0x16233af0, 0x0a111ce8);
        ui->fill_rounded_rect(c, myx_2d_rect{rx + 16.0f, ry + 14.0f, 52.0f, 4.0f}, 2.0f, 0x4cc9ffff);
        hud_text(s, ui, c, rx + 16.0f, ry + 24.0f, "CONTROLS", 0x7fe9ffff, MYX_2D_LEFT);
        int count = (int)(sizeof(kControlKeys) / sizeof(kControlKeys[0]));
        float row_y = ry + 52.0f;
        for (int i = 0; i < count; i++) {
            ui->fill_rounded_rect(c, myx_2d_rect{rx + 14.0f, row_y - 2.0f, 62.0f, 18.0f}, 6.0f, 0x24395ccc);
            hud_text(s, ui, c, rx + 14.0f + 31.0f, row_y, kControlKeys[i], 0xdff3ffff, MYX_2D_CENTER);
            hud_text(s, ui, c, rx + 86.0f, row_y, kControlLabels[i], 0xb9cbe0ff, MYX_2D_LEFT);
            row_y += 20.0f;
        }
    }

    /* bottom status pill */
    if (show_controls)
        snprintf(line, sizeof(line), "LIGHTS %s   PARTICLES %s   MOTION %s",
                 s.lights_on ? "ON" : "OFF", s.particles_on ? "ON" : "OFF",
                 s.animate ? "ON" : "PAUSED");
    else
        snprintf(line, sizeof(line), "N HAT   L LIGHTS   B DECAL   Q QUIT");
    int tw = text_width(s, line);
    float pw = (float)tw + 36.0f, ph = 26.0f;
    float px = ((float)w - pw) * 0.5f, py = (float)h - ph - 12.0f;
    if (py > ly + lh + 4.0f && px > 8.0f) {
        ui->fill_rect_gradient(c, myx_2d_rect{px, py, pw, ph}, 0x1d2f4ce0, 0x0c1524e0);
        ui->fill_rounded_rect(c, myx_2d_rect{px, py, pw, ph}, 13.0f, 0x0c1524e0);
        ui->fill_rounded_rect(c, myx_2d_rect{px, py, pw, ph}, 13.0f, 0x00000000);
        ui->outline_rect(c, myx_2d_rect{px, py, pw, ph}, 1.0f, 0x4cc9ff40);
        if (show_controls) ui->ring(c, px + 16.0f, py + 13.0f, 4.0f, 2.0f, 0x7fe9ffff);
        hud_text(s, ui, c, show_controls ? px + 26.0f : px + pw * 0.5f, py + 5.0f, line,
                 0xdbe7f3ff, show_controls ? MYX_2D_LEFT : MYX_2D_CENTER);
    }
}

/* ------------------------------------------------------------------ update */

static void on_update(void *user, const myx_game_api *api, double dt) {
    Studio &s = *(Studio *)user;
    if (dt > 0.0) {
        double inst = 1.0 / dt;
        s.fps = s.fps * 0.85 + inst * 0.15;
        s.fps_smooth = (float)s.fps;
        if (s.fps_smooth > 999.0f) s.fps_smooth = 999.0f;
    }
    if (s.animate) s.time += (float)dt;
    if (s.dirty) {
        s.dirty = 0;
        rebuild_scene(s);
    }
    if (!s.world) return;

    float ox = 1.9f * std::cos(s.time * 0.9f);
    float oy = 2.35f + 0.30f * std::sin(s.time * 1.7f);
    float oz = 1.9f * std::sin(s.time * 0.9f);
    apply_lights(s, ox, oy, oz);
    if (s.orb) api->node_set_position(s.orb, ox, oy, oz);
    if (s.char_root && s.animate) api->node_set_euler(s.char_root, 0.0f, s.time * 0.55f, 0.0f);
    if (s.torus && s.animate) api->node_set_euler(s.torus, 0.35f, s.time * 0.8f, 0.0f);
    if (s.cone) api->node_set_position(s.cone, 0.0f, 0.56f + 0.05f * std::sin(s.time * 1.3f), -2.55f);

    api->camera_perspective(42.0f, (float)s.width / (float)(s.height > 0 ? s.height : 1), 0.1f, 120.0f);
    api->camera_orbit(0.0f, 1.22f, 0.0f, s.dist, s.yaw, s.pitch);
}

static void refresh_shape(Studio &s) {
    myx_character *c = active_char(s);
    if (!c) return;
    myx_body_shape bs;
    myx_character_get_body_shape(c, &bs);
    s.shape[0] = bs.height; s.shape[1] = bs.width; s.shape[2] = bs.depth;
    s.shape[3] = bs.head; s.shape[4] = bs.arms; s.shape[5] = bs.legs;
}

static void on_render(void *user, const myx_game_api *api) {
    Studio &s = *(Studio *)user;
    if (api->get_frame_stats) {
        myx_frame_stats st = {};
        st.struct_size = sizeof(st);
        if (api->get_frame_stats(&st)) s.stats = st;
    }
}

static void handle_key(Studio &s, int key) {
    switch (key) {
        case 'q': case 'Q': case 3: s.quit = 1; break;
        case ' ': s.animate = !s.animate; break;
        case 'a': case 'A': case 1000: s.yaw -= 0.12f; break;
        case 'd': case 'D': case 1001: s.yaw += 0.12f; break;
        case 'w': case 'W': case 1002: s.pitch = clampf(s.pitch + 0.06f, -0.15f, 1.20f); break;
        case 's': case 'S': case 1003: s.pitch = clampf(s.pitch - 0.06f, -0.15f, 1.20f); break;
        case '-': s.dist = clampf(s.dist * 1.1f, 3.0f, 16.0f); break;
        case '+': case '=': s.dist = clampf(s.dist / 1.1f, 3.0f, 16.0f); break;
        case 't': case 'T': adjust_shape(s, 0, 0.1f); break;
        case 'g': case 'G': adjust_shape(s, 0, -0.1f); break;
        case 'y': case 'Y': adjust_shape(s, 1, 0.1f); break;
        case 'h': case 'H': adjust_shape(s, 1, -0.1f); break;
        case 'u': case 'U': adjust_shape(s, 2, 0.1f); break;
        case 'j': case 'J': adjust_shape(s, 2, -0.1f); break;
        case 'i': case 'I': adjust_shape(s, 3, 0.1f); break;
        case 'k': case 'K': adjust_shape(s, 3, -0.1f); break;
        case 'n': case 'N': next_hat(s); break;
        case 'r': case 'R': reset_shape(s); break;
        case 'l': case 'L': s.lights_on = !s.lights_on; break;
        case 'p': case 'P':
            s.particles_on = !s.particles_on;
            if (s.sparks) s.api->particle_emitter_set_emitting(s.sparks, s.particles_on ? 1 : 0);
            break;
        case 'b': case 'B': {
            static const float spots[][2] = {{1.5f, 0.9f}, {-1.6f, 0.7f}, {0.2f, 1.9f}};
            static int spot = 0;
            if (s.world) stamp_decal(s, spots[spot][0], spots[spot][1]);
            spot = (spot + 1) % 3;
            break;
        }
        default: break;
    }
}

/* ------------------------------------------------------------------ headless */

static void ensure_character(const char *char_dir) {
    myx_character_store *st = myx_character_store_open(char_dir);
    if (!st) return;
    if (myx_character_store_count(st) == 0) {
        myx_character *c = myx_character_create("Player");
        if (c) {
            myx_character_set_hat(c, MYX_HAT_COWBOY);
            myx_character_store_save(st, 0, c);
            myx_character_store_set_active(st, 0);
            myx_character_destroy(c);
        }
    }
    myx_character_store_close(st);
}

static void usage() {
    printf("myx_studio - Myoxmyox avatar lab and renderer showcase\n"
           "usage: myx_studio [options]\n"
           "  --frames N       render N frames headless, then exit\n"
           "  --out FILE.png   write a PNG screenshot (headless)\n"
           "  --width W        framebuffer width  (default 800, headless)\n"
           "  --height H       framebuffer height (default 500, headless)\n"
           "  --keys STR       scripted keys fed one per frame (headless)\n"
           "  --hat NAME       none|cowboy|head_cube|top_hat|cap|crown\n"
           "  --char-height F  avatar height scale (0.5..2.0)\n"
           "  --char-width F   avatar width scale  (0.5..2.0)\n"
           "  --char-head F    avatar head scale   (0.5..2.0)\n"
           "  --char-legs F    avatar leg scale    (0.5..2.0)\n"
           "  --save-root DIR  save directory     (default .myoxmyox_studio/saves)\n"
           "  --char-dir DIR   character directory (default .myoxmyox_studio/characters)\n"
           "  --help           show this help\n"
           "With no --frames/--out, studio runs interactively in a truecolor terminal.\n");
}

/* ------------------------------------------------------------------ terminal */

static volatile sig_atomic_t g_stop = 0;
static void on_signal(int) { g_stop = 1; }

static void render_ansi(const Studio &s, const uint8_t *rgba, int w, int h, std::string &out) {
    (void)s;
    out.clear();
    out += "\x1b[H";
    int prev_fg = -1, prev_bg = -1;
    for (int y = 0; y + 1 < h; y += 2) {
        for (int x = 0; x < w; x++) {
            const uint8_t *top = &rgba[((size_t)y * w + x) * 4];
            const uint8_t *bot = &rgba[((size_t)(y + 1) * w + x) * 4];
            int fg = (top[0] << 16) | (top[1] << 8) | top[2];
            int bg = (bot[0] << 16) | (bot[1] << 8) | bot[2];
            char esc[48];
            if (fg != prev_fg) {
                int n = snprintf(esc, sizeof(esc), "\x1b[38;2;%d;%d;%dm", top[0], top[1], top[2]);
                out.append(esc, (size_t)n);
                prev_fg = fg;
            }
            if (bg != prev_bg) {
                int n = snprintf(esc, sizeof(esc), "\x1b[48;2;%d;%d;%dm", bot[0], bot[1], bot[2]);
                out.append(esc, (size_t)n);
                prev_bg = bg;
            }
            out += "\xE2\x96\x80"; /* upper half block: fg = top pixel, bg = bottom */
        }
    }
    out += "\x1b[0m";
}

static double monotonic_seconds() {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + (double)ts.tv_nsec * 1e-9;
}

static int run_interactive(Studio &s, myx_game_entry_info &entry) {
    if (!isatty(STDIN_FILENO) || !isatty(STDOUT_FILENO)) {
        fprintf(stderr, "myx_studio: interactive mode needs a terminal; use --frames/--out for headless mode\n");
        return 2;
    }
    struct termios orig, raw;
    if (tcgetattr(STDIN_FILENO, &orig) != 0) return 2;
    raw = orig;
    raw.c_lflag &= ~(tcflag_t)(ICANON | ECHO);
    raw.c_iflag &= ~(tcflag_t)(IXON | ICRNL);
    raw.c_cc[VMIN] = 0;
    raw.c_cc[VTIME] = 0;
    tcsetattr(STDIN_FILENO, TCSANOW, &raw);
    signal(SIGINT, on_signal);
    signal(SIGTERM, on_signal);
    fputs("\x1b[?25l\x1b[2J", stdout);
    fflush(stdout);

    int cur_w = 0, cur_h = 0;
    double last = monotonic_seconds();
    std::vector<uint8_t> pixels;
    std::string frame_out;
    while (!s.quit && !g_stop) {
        struct winsize ws;
        int cols = 100, rows = 30;
        if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
            cols = ws.ws_col; rows = ws.ws_row;
        }
        if (cols < 20) cols = 20;
        if (cols > 180) cols = 180;
        if (rows < 10) rows = 10;
        if (rows > 60) rows = 60;
        int fw = cols, fh = rows * 2;
        if (fw != cur_w || fh != cur_h) {
            if (myx_runtime_resize(s.rt, fw, fh) == 0) {
                cur_w = fw; cur_h = fh;
                pixels.assign((size_t)fw * fh * 4, 0);
                fputs("\x1b[2J", stdout);
            } else {
                break;
            }
        }
        double now = monotonic_seconds();
        double dt = now - last;
        last = now;
        if (dt < 0.001) dt = 0.001;
        if (dt > 0.10) dt = 0.10;
        if (myx_runtime_tick(s.rt, &entry, &s, dt) < 0) break;
        if (myx_runtime_read_pixels(s.rt, pixels.data(), cur_w, cur_h) != 0) break;
        render_ansi(s, pixels.data(), cur_w, cur_h, frame_out);
        fwrite(frame_out.data(), 1, frame_out.size(), stdout);
        fflush(stdout);

        unsigned char buf[64];
        ssize_t n;
        while ((n = read(STDIN_FILENO, buf, sizeof(buf))) > 0) {
            for (ssize_t i = 0; i < n; i++) {
                unsigned char ch = buf[i];
                if (ch == 27 && i + 2 < n && buf[i + 1] == '[') {
                    unsigned char c2 = buf[i + 2];
                    if (c2 >= 'A' && c2 <= 'D') {
                        static const int map[4] = {1002, 1003, 1001, 1000}; /* up down right left */
                        handle_key(s, map[c2 - 'A']);
                    }
                    i += 2;
                } else if (ch == 27) {
                    s.quit = 1;
                } else {
                    handle_key(s, ch);
                }
            }
        }
        double frame_time = monotonic_seconds() - now;
        if (frame_time < 1.0 / 30.0) {
            struct timespec ts;
            double remain = 1.0 / 30.0 - frame_time;
            ts.tv_sec = 0;
            ts.tv_nsec = (long)(remain * 1e9);
            nanosleep(&ts, nullptr);
        }
    }
    fputs("\x1b[0m\x1b[?25h\n", stdout);
    fflush(stdout);
    tcsetattr(STDIN_FILENO, TCSANOW, &orig);
    return 0;
}

/* ------------------------------------------------------------------ main */

} /* namespace */

int main(int argc, char **argv) {
    int frames = 0;
    std::string out_path;
    int width = 800, height = 500;
    std::string keys;
    std::string save_root = ".myoxmyox_studio/saves";
    std::string char_dir = ".myoxmyox_studio/characters";
    std::string hat_arg;
    float char_height = -1, char_width = -1, char_head = -1, char_legs = -1;
    bool headless = false;

    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto next = [&](const char *opt) -> const char * {
            if (i + 1 >= argc) {
                fprintf(stderr, "myx_studio: %s needs a value\n", opt);
                exit(2);
            }
            return argv[++i];
        };
        if (a == "--help" || a == "-h") { usage(); return 0; }
        else if (a == "--frames") { frames = atoi(next("--frames")); headless = true; }
        else if (a == "--out") { out_path = next("--out"); headless = true; }
        else if (a == "--width") { width = atoi(next("--width")); }
        else if (a == "--height") { height = atoi(next("--height")); }
        else if (a == "--keys") { keys = next("--keys"); }
        else if (a == "--hat") { hat_arg = next("--hat"); }
        else if (a == "--char-height") { char_height = (float)atof(next("--char-height")); }
        else if (a == "--char-width") { char_width = (float)atof(next("--char-width")); }
        else if (a == "--char-head") { char_head = (float)atof(next("--char-head")); }
        else if (a == "--char-legs") { char_legs = (float)atof(next("--char-legs")); }
        else if (a == "--save-root") { save_root = next("--save-root"); }
        else if (a == "--char-dir") { char_dir = next("--char-dir"); }
        else { fprintf(stderr, "myx_studio: unknown option %s (try --help)\n", a.c_str()); return 2; }
    }
    if (out_path.empty() && frames <= 0 && !headless) { /* interactive */ }
    if (width < 64) width = 64;
    if (height < 48) height = 48;
    if (width > 4096) width = 4096;
    if (height > 4096) height = 4096;
    if (frames <= 0) frames = 1;

    myx::posix::install_platform_services();
    ensure_character(char_dir.c_str());
    myx_runtime *rt = myx_runtime_create(save_root.c_str(), char_dir.c_str());
    if (!rt) {
        fprintf(stderr, "myx_studio: could not create runtime (save root %s)\n", save_root.c_str());
        return 3;
    }
    if (myx_runtime_load_active_character(rt) != 0)
        fprintf(stderr, "myx_studio: warning: no active character found; using defaults\n");
    myx_runtime_set_game_id(rt, "org.myoxmyox.studio");
    if (myx_runtime_resize(rt, width, height) != 0) {
        fprintf(stderr, "myx_studio: could not resize framebuffer to %dx%d\n", width, height);
        width = myx_runtime_width(rt);
        height = myx_runtime_height(rt);
    }

    Studio s;
    s.rt = rt;
    s.api = myx_runtime_api(rt);
    s.width = width;
    s.height = height;
    if (!s.api || !s.api->material_create_ex || !s.api->mesh_torus || !s.api->camera_orbit ||
        !s.api->lighting_set_point || !s.api->get_frame_stats) {
        fprintf(stderr, "myx_studio: runtime does not provide the 0.4.0 API tail\n");
        myx_runtime_destroy(rt);
        return 3;
    }

    myx_character *ch = active_char(s);
    if (ch) {
        if (!hat_arg.empty()) {
            myx_hat h = MYX_HAT_NONE;
            if (hat_arg == "cowboy") h = MYX_HAT_COWBOY;
            else if (hat_arg == "head_cube") h = MYX_HAT_HEAD_CUBE;
            else if (hat_arg == "top_hat") h = MYX_HAT_TOP_HAT;
            else if (hat_arg == "cap") h = MYX_HAT_CAP;
            else if (hat_arg == "crown") h = MYX_HAT_CROWN;
            else if (hat_arg != "none") {
                fprintf(stderr, "myx_studio: unknown hat '%s'\n", hat_arg.c_str());
                myx_runtime_destroy(rt);
                return 2;
            }
            myx_character_set_hat(ch, h);
        }
        myx_body_shape bs;
        myx_character_get_body_shape(ch, &bs);
        if (char_height > 0) bs.height = clampf(char_height, 0.5f, 2.0f);
        if (char_width > 0) bs.width = clampf(char_width, 0.5f, 2.0f);
        if (char_head > 0) bs.head = clampf(char_head, 0.5f, 2.0f);
        if (char_legs > 0) bs.legs = clampf(char_legs, 0.5f, 2.0f);
        myx_character_set_body_shape(ch, &bs);
    }
    refresh_shape(s);

    myx_game_entry_info entry = {};
    entry.struct_size = sizeof(entry);
    entry.entry_abi_version = MYX_ENTRY_ABI_VERSION;
    entry.game_id = "org.myoxmyox.studio";
    entry.display_name = "Myoxmyox Studio";
    entry.version_major = 0; entry.version_minor = 4; entry.version_patch = 0;
    entry.on_render = on_render;
    entry.on_update = on_update;

    s.api->set_overlay(draw_overlay, &s);
    if (!rebuild_scene(s)) {
        fprintf(stderr, "myx_studio: could not build the studio scene\n");
        myx_runtime_destroy(rt);
        return 4;
    }
    refresh_shape(s);

    int rc = 0;
    if (!headless) {
        rc = run_interactive(s, entry);
    } else {
        size_t ki = 0;
        for (int i = 0; i < frames; i++) {
            if (i > 0 && ki < keys.size()) handle_key(s, (unsigned char)keys[ki++]);
            if (myx_runtime_tick(rt, &entry, &s, 1.0 / 30.0) < 0) {
                fprintf(stderr, "myx_studio: tick failed at frame %d\n", i);
                rc = 5;
                break;
            }
        }
        if (rc == 0) {
            myx_frame_stats st = {};
            st.struct_size = sizeof(st);
            s.api->get_frame_stats(&st);
            int visible = st.visible_pixels;
            printf("studio: frames=%d %dx%d backend=%s visible_pixels=%d update_ms=%.2f render_ms=%.2f decals=%d\n",
                   frames, myx_runtime_width(rt), myx_runtime_height(rt),
                   myx_runtime_backend_name(rt), visible, (double)st.update_ms,
                   (double)st.render_ms, s.world ? s.api->decal_count(s.world) : 0);
            if (visible <= 0) {
                fprintf(stderr, "myx_studio: nothing was rendered\n");
                rc = 6;
            }
            if (rc == 0 && !out_path.empty()) {
                if (myx_runtime_write_screenshot(rt, out_path.c_str()) != 0) {
                    fprintf(stderr, "myx_studio: could not write screenshot to %s\n", out_path.c_str());
                    rc = 7;
                } else {
                    printf("studio: wrote %s\n", out_path.c_str());
                }
            }
        }
    }
    myx_runtime_destroy(rt);
    return rc;
}
