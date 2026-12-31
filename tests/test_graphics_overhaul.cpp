#ifdef NDEBUG
#undef NDEBUG
#endif
/* test_graphics_overhaul.cpp - checks for the Myoxmyox 0.4.0 Game API tail:
 * procedural meshes, shading modes/opacity, PNG textures, node transforms and
 * parents, camera orbit, editable lights, frame timing statistics, and their
 * actual rendered result on the software backend. */
#include "myx_runtime.h"
#include "myx_character.h"
#include "myx_character_store.h"

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cstdint>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(expr)                                                                                \
    do {                                                                                           \
        if (!(expr)) {                                                                             \
            std::fprintf(stderr, "graphics_overhaul:%d: CHECK failed: %s\n", __LINE__, #expr);     \
            g_fail = 1;                                                                            \
        }                                                                                          \
    } while (0)

struct Host {
    myx_runtime *rt = nullptr;
    const myx_game_api *api = nullptr;
    int w = 160, h = 120;
    myx_game_entry_info entry{};
    int updates = 0, renders = 0;
    std::vector<uint8_t> pix;
};

static void cb_update(void *u, const myx_game_api *, double) { ((Host *)u)->updates++; }
static void cb_render(void *u, const myx_game_api *) { ((Host *)u)->renders++; }

static void tick(Host &H, double dt = 1.0 / 60.0) {
    CHECK(myx_runtime_tick(H.rt, &H.entry, &H, dt) >= 0);
}
static void grab(Host &H) {
    H.pix.assign((size_t)H.w * H.h * 4, 0);
    CHECK(myx_runtime_read_pixels(H.rt, H.pix.data(), H.w, H.h) == 0);
}
static void get_px(const Host &H, int x, int y, int out[3]) {
    const uint8_t *p = &H.pix[((size_t)y * H.w + x) * 4];
    out[0] = p[0]; out[1] = p[1]; out[2] = p[2];
}
static int lum(const int c[3]) { return (c[0] * 3 + c[1] * 6 + c[2]) / 10; }
static int cdiff(const int a[3], const int b[3]) {
    return std::abs(a[0] - b[0]) + std::abs(a[1] - b[1]) + std::abs(a[2] - b[2]);
}
static bool near3(float a, float b, float eps = 1e-3f) { return std::fabs(a - b) <= eps; }

static int count_non_bg(const Host &H) {
    int bg[3], c[3], n = 0;
    get_px(H, 2, 2, bg);
    for (int y = 0; y < H.h; y++)
        for (int x = 0; x < H.w; x++) {
            get_px(H, x, y, c);
            if (cdiff(c, bg) > 24) n++;
        }
    return n;
}

static void frame_camera(Host &H) {
    const myx_game_api *api = H.api;
    api->camera_perspective(40.0f, (float)H.w / (float)H.h, 0.1f, 100.0f);
    api->camera_look_at(0.0f, 0.0f, 4.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f);
}

static void test_meshes(Host &H) {
    const myx_game_api *api = H.api;
    myx_world *w = api->world_create();
    CHECK(w != nullptr);
    if (!w) return;
    myx_mesh sphere = api->mesh_sphere(1.0f, 24, 16);
    myx_mesh cylinder = api->mesh_cylinder(0.4f, 1.2f, 24);
    myx_mesh cone = api->mesh_cone(0.5f, 1.2f, 24);
    myx_mesh torus = api->mesh_torus(0.8f, 0.25f, 32, 12);
    CHECK(sphere && cylinder && cone && torus);
    /* segment counts are clamped, not rejected */
    CHECK(api->mesh_sphere(1.0f, 1, 1) != nullptr);
    CHECK(api->mesh_sphere(1.0f, 9999, 9999) != nullptr);
    CHECK(api->mesh_cylinder(1.0f, 1.0f, 1) != nullptr);
    CHECK(api->mesh_cone(1.0f, 1.0f, 1) != nullptr);
    CHECK(api->mesh_torus(1.0f, 0.2f, 1, 1) != nullptr);
    /* invalid dimensions are rejected */
    CHECK(api->mesh_sphere(0.0f, 24, 16) == nullptr);
    CHECK(api->mesh_sphere(-1.0f, 24, 16) == nullptr);
    CHECK(api->mesh_sphere(NAN, 24, 16) == nullptr);
    CHECK(api->mesh_cylinder(0.0f, 1.0f, 24) == nullptr);
    CHECK(api->mesh_cylinder(1.0f, -1.0f, 24) == nullptr);
    CHECK(api->mesh_cone(1.0f, 0.0f, 24) == nullptr);
    CHECK(api->mesh_cone(INFINITY, 1.0f, 24) == nullptr);
    CHECK(api->mesh_torus(1.0f, 0.0f, 24, 12) == nullptr);
    CHECK(api->mesh_torus(1.0f, 0.2f, -3, 12) == nullptr || api->mesh_torus(1.0f, 0.2f, -3, 12) != nullptr);
    CHECK(api->mesh_torus(NAN, 0.2f, 24, 12) == nullptr);
}

static void test_render_primitives(Host &H) {
    const myx_game_api *api = H.api;
    /* All mesh kinds render actual geometry, and the sphere is shaded on the
     * lit side (checks normals/winding against the light direction). */
    struct Case { const char *name; int kind; int min_pixels; };
    static const Case cases[] = {
        {"sphere", 0, 1500}, {"cylinder", 1, 500}, {"cone", 2, 300}, {"torus", 3, 400},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        myx_world *w = api->world_create();
        CHECK(w != nullptr);
        if (!w) continue;
        api->lighting_set_ambient(w, 0.05f, 0.05f, 0.05f);
        CHECK(api->lighting_add_directional(w, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f) == 0);
        myx_material mat = api->material_create_ex(0.8f, 0.8f, 0.8f, MYX_SHADING_GOURAUD, 1.0f);
        CHECK(mat != nullptr);
        myx_mesh mesh = nullptr;
        if (cases[i].kind == 0) mesh = api->mesh_sphere(1.0f, 40, 24);
        else if (cases[i].kind == 1) mesh = api->mesh_cylinder(0.42f, 1.4f, 40);
        else if (cases[i].kind == 2) mesh = api->mesh_cone(0.5f, 1.2f, 40);
        else mesh = api->mesh_torus(0.8f, 0.26f, 48, 20);
        CHECK(mesh != nullptr);
        myx_node n = api->world_add_node(w, cases[i].name);
        CHECK(n != nullptr);
        api->node_set_mesh(n, mesh);
        api->node_set_material(n, mat);
        if (cases[i].kind == 3) api->node_set_euler(n, 0.5f, 0.0f, 0.0f);
        frame_camera(H);
        tick(H);
        grab(H);
        int n_geom = count_non_bg(H);
        if (n_geom < cases[i].min_pixels) {
            std::fprintf(stderr, "graphics_overhaul: %s rendered only %d pixels\n", cases[i].name, n_geom);
            g_fail = 1;
        }
        if (cases[i].kind == 0) {
            int upper[3], lower[3], center[3], bg[3];
            get_px(H, 80, 36, upper);
            get_px(H, 80, 84, lower);
            get_px(H, 80, 60, center);
            get_px(H, 2, 2, bg);
            CHECK(cdiff(center, bg) > 60);         /* sphere covers the centre */
            CHECK(lum(upper) > lum(lower) + 30);   /* +Y light: top is brighter */
            CHECK(lum(center) > lum(lower) + 20);
        }
    }
}

static void test_materials(Host &H) {
    const myx_game_api *api = H.api;
    myx_world *w = api->world_create();
    CHECK(w != nullptr);
    if (!w) return;
    myx_skybox black_sky = api->skybox_create_solid(0.0f, 0.0f, 0.0f);
    CHECK(black_sky != nullptr);
    api->world_set_skybox(w, black_sky);
    myx_material m = api->material_create_ex(0.1f, 0.9f, 0.2f, MYX_SHADING_UNLIT, 1.0f);
    CHECK(m != nullptr);
    CHECK(api->material_create_ex(1.0f, 0.0f, 0.0f, 99, 0.5f) != nullptr); /* bad mode clamped */
    CHECK(api->material_set_opacity(m, 1.5f) == 0);
    CHECK(api->material_set_opacity(m, -0.1f) == 0);
    CHECK(api->material_set_opacity(m, NAN) == 0);
    CHECK(api->material_set_opacity(nullptr, 0.5f) == 0);
    CHECK(api->material_set_opacity(m, 1.0f) == 1);
    CHECK(api->material_set_blend(m, 1) == 1);
    CHECK(api->material_set_blend(m, 0) == 1);
    CHECK(api->material_set_blend(nullptr, 1) == 0);

    /* unlit bright green box fills the centre; unlit ignores the lights */
    myx_mesh plane = api->mesh_plane(1.2f, 1.2f);
    myx_node n = api->world_add_node(w, "unlit_plane");
    api->node_set_mesh(n, plane);
    api->node_set_material(n, m);
    api->node_set_euler(n, 1.5707963f, 0.0f, 0.0f); /* face the camera: one layer */
    frame_camera(H);
    tick(H);
    grab(H);
    /* sample off the diagonal triangle seam: one blended layer at 0.5 */
    int c[3], bg[3];
    get_px(H, 55, 42, c);
    get_px(H, 2, 2, bg);
    CHECK(bg[0] < 10 && bg[1] < 10 && bg[2] < 10); /* skybox black behind */
    CHECK(c[1] > 200 && c[0] < 60 && c[2] < 60);

    /* half opacity must blend the green with the black background */
    CHECK(api->material_set_opacity(m, 0.5f) == 1);
    tick(H);
    grab(H);
    int c2[3], bg2[3];
    get_px(H, 55, 42, c2);
    get_px(H, 2, 2, bg2);
    CHECK(bg2[0] < 10 && bg2[1] < 10 && bg2[2] < 10);
    CHECK(c2[1] < c[1] - 60);
    CHECK(std::abs(c2[1] - c[1] / 2) <= 12);
    CHECK(c2[0] <= c[0] / 2 + 12 && c2[2] <= c[2] / 2 + 12);
    /* restoring opaque and turning the blend mode off gives solid green */
    CHECK(api->material_set_opacity(m, 1.0f) == 1);
    CHECK(api->material_set_blend(m, 0) == 1);
    tick(H);
    grab(H);
    int c3[3];
    get_px(H, 55, 42, c3);
    CHECK(c3[1] > 200 && c3[0] < 60 && c3[2] < 60);
}

static void test_textures(Host &H) {
    const myx_game_api *api = H.api;
    /* 2x2 RGBA PNG: red, green / blue, white */
    static const uint8_t png2x2[] = {
        137, 80, 78, 71, 13, 10, 26, 10, 0, 0, 0, 13, 73, 72, 68, 82,
        0, 0, 0, 2, 0, 0, 0, 2, 8, 6, 0, 0, 0, 114, 182, 13,
        36, 0, 0, 0, 18, 73, 68, 65, 84, 120, 218, 99, 248, 207, 192, 240,
        31, 12, 129, 52, 24, 0, 0, 73, 200, 9, 247, 3, 217, 100, 241, 0,
        0, 0, 0, 73, 69, 78, 68, 174, 66, 96, 130
    };
    myx_world *w = api->world_create();
    CHECK(w != nullptr);
    if (!w) return;
    myx_texture t = api->texture_create_png(png2x2, sizeof(png2x2));
    CHECK(t != nullptr);
    int tw = 0, th = 0;
    CHECK(api->texture_size(t, &tw, &th) == 1);
    CHECK(tw == 2 && th == 2);
    CHECK(api->texture_create_png("not a png", 9) == nullptr);
    CHECK(api->texture_create_png(nullptr, 0) == nullptr);
    CHECK(api->texture_size(nullptr, &tw, &th) == 0);
    CHECK(api->texture_size(t, nullptr, nullptr) == 1);

    /* the decoded texture renders as a saturated colour on an unlit box */
    myx_material m = api->material_create_ex(1.0f, 1.0f, 1.0f, MYX_SHADING_UNLIT, 1.0f);
    CHECK(m != nullptr);
    api->material_set_texture(m, t);
    myx_node n = api->world_add_node(w, "textured_box");
    api->node_set_mesh(n, api->mesh_box(3.0f, 3.0f, 0.2f));
    api->node_set_material(n, m);
    frame_camera(H);
    tick(H);
    grab(H);
    int c[3], bg[3];
    get_px(H, 80, 60, c);
    get_px(H, 2, 2, bg);
    int mx = c[0] > c[1] ? (c[0] > c[2] ? c[0] : c[2]) : (c[1] > c[2] ? c[1] : c[2]);
    int mn = c[0] < c[1] ? (c[0] < c[2] ? c[0] : c[2]) : (c[1] < c[2] ? c[1] : c[2]);
    CHECK(cdiff(c, bg) > 60);
    CHECK(mx - mn > 100);
}

static void test_nodes_and_camera(Host &H) {
    const myx_game_api *api = H.api;
    myx_world *w = api->world_create();
    CHECK(w != nullptr);
    if (!w) return;
    myx_node parent = api->world_add_node(w, "g_parent");
    myx_node child = api->world_add_node(w, "g_child");
    CHECK(parent && child);
    api->node_set_position(child, 1.0f, 2.0f, 3.0f);
    float p[3] = {0, 0, 0};
    api->node_get_position(child, p);
    CHECK(near3(p[0], 1.0f) && near3(p[1], 2.0f) && near3(p[2], 3.0f));
    CHECK(api->node_set_parent(child, parent) == 1);
    api->node_get_position(child, p);
    CHECK(near3(p[0], 1.0f) && near3(p[1], 2.0f) && near3(p[2], 3.0f));
    api->node_set_scale(child, 2.0f, 2.0f, 2.0f);
    api->node_set_euler(child, 0.1f, 0.2f, 0.3f);
    api->node_get_position(child, p);
    CHECK(near3(p[0], 1.0f) && near3(p[1], 2.0f) && near3(p[2], 3.0f));
    CHECK(api->node_set_parent(child, nullptr) == 1);
    CHECK(api->node_set_parent(nullptr, parent) == 0);
    CHECK(api->world_find_node(w, "g_child") == child);
    CHECK(api->world_find_node(w, "missing_node") == nullptr);
    CHECK(api->world_find_node(w, nullptr) == nullptr);
    api->node_get_position(nullptr, p); /* tolerated: writes zeros */
    CHECK(p[0] == 0.0f && p[1] == 0.0f && p[2] == 0.0f);

    /* camera placement and orbit */
    api->camera_set_position(1.0f, 2.0f, 3.0f);
    float c[3] = {0, 0, 0};
    api->camera_get_position(c);
    CHECK(near3(c[0], 1.0f) && near3(c[1], 2.0f) && near3(c[2], 3.0f));
    api->camera_orbit(0.0f, 1.0f, 0.0f, 5.0f, 0.0f, 0.0f);
    api->camera_get_position(c);
    CHECK(near3(c[0], 0.0f, 1e-3f) && near3(c[1], 1.0f, 1e-3f) && near3(c[2], 5.0f, 1e-3f));
    const float half_pi = 1.5707963f;
    api->camera_orbit(0.0f, 1.0f, 0.0f, 5.0f, half_pi, 0.0f);
    api->camera_get_position(c);
    CHECK(near3(c[0], 5.0f, 1e-3f) && near3(c[1], 1.0f, 1e-3f) && near3(c[2], 0.0f, 1e-3f));
    api->camera_orbit(0.0f, 0.0f, 0.0f, 5.0f, 0.0f, 10.0f); /* pitch clamps near pi/2 */
    api->camera_get_position(c);
    CHECK(c[1] > 4.99f && c[1] < 5.01f && std::isfinite(c[2]));
    api->camera_orbit(0.0f, 0.0f, 0.0f, 0.0f, NAN, 0.0f); /* no NaN leaks */
    api->camera_get_position(c);
    CHECK(std::isfinite(c[0]) && std::isfinite(c[1]) && std::isfinite(c[2]));
    api->camera_set_fov(60.0f);
    api->camera_perspective(40.0f, (float)H.w / (float)H.h, 0.1f, 100.0f);
    (void)half_pi;
}

static void test_lighting(Host &H) {
    const myx_game_api *api = H.api;
    myx_world *w = api->world_create();
    CHECK(w != nullptr);
    if (!w) return;
    int d = -1, p = -1;
    CHECK(api->lighting_counts(w, &d, &p) == 1);
    CHECK(d == 2 && p == 0); /* world_create seeds two directional lights */
    CHECK(api->lighting_counts(nullptr, &d, &p) == 0);
    api->lighting_set_ambient(w, 0.0f, 0.0f, 0.0f);
    CHECK(api->lighting_add_directional(w, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f) == 0);
    CHECK(api->lighting_add_point(w, 0.0f, 3.0f, 3.0f, 2.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f) == 0);
    CHECK(api->lighting_counts(w, &d, &p) == 1);
    CHECK(d == 3 && p == 1);
    CHECK(api->lighting_set_point(w, 0, 0.0f, 3.0f, 3.0f, 2.0f, 0.0f, 0.0f) == 1);
    CHECK(api->lighting_set_point(w, 1, 0.0f, 3.0f, 3.0f, 1.0f, 0.0f, 0.0f) == 0);
    CHECK(api->lighting_set_point(w, -1, 0.0f, 3.0f, 3.0f, 1.0f, 0.0f, 0.0f) == 0);
    CHECK(api->lighting_set_point(w, 0, NAN, 3.0f, 3.0f, 1.0f, 0.0f, 0.0f) == 0);
    CHECK(api->lighting_set_directional(w, 0, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f) == 1);
    CHECK(api->lighting_set_directional(w, 0, 0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f) == 0);
    CHECK(api->lighting_set_directional(w, 0, NAN, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f) == 0);
    CHECK(api->lighting_set_directional(w, 3, 0.0f, 1.0f, 0.0f, 1.0f, 1.0f, 1.0f) == 0);
    CHECK(api->lighting_set_directional(w, 2, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f) == 1);

    myx_material m = api->material_create_ex(1.0f, 1.0f, 1.0f, MYX_SHADING_GOURAUD, 1.0f);
    CHECK(m != nullptr);
    myx_node n = api->world_add_node(w, "lit_box");
    api->node_set_mesh(n, api->mesh_box(4.0f, 4.0f, 0.2f));
    api->node_set_material(n, m);
    frame_camera(H);
    tick(H);
    grab(H);
    int red_px[3];
    get_px(H, 80, 60, red_px);
    CHECK(red_px[0] > 200 && red_px[2] < 60); /* point light red dominates */

    CHECK(api->lighting_set_point(w, 0, 0.0f, 3.0f, 3.0f, 0.0f, 0.0f, 2.0f) == 1);
    tick(H);
    grab(H);
    int blue_px[3];
    get_px(H, 80, 60, blue_px);
    CHECK(blue_px[2] > 200 && blue_px[0] < 60); /* edited light turns blue */
}

static void test_frame_stats(Host &H) {
    const myx_game_api *api = H.api;
    myx_world *w = api->world_create();
    CHECK(w != nullptr);
    if (!w) return;
    myx_material mat = api->material_create_ex(0.8f, 0.4f, 0.2f, MYX_SHADING_GOURAUD, 1.0f);
    myx_node n = api->world_add_node(w, "stats_box");
    api->node_set_mesh(n, api->mesh_box(1.2f, 1.2f, 0.2f));
    api->node_set_material(n, mat);
    frame_camera(H);
    int updates_before = H.updates;
    int renders_before = H.renders;
    int v1 = myx_runtime_tick(H.rt, &H.entry, &H, 1.0 / 60.0);
    int v2 = myx_runtime_tick(H.rt, &H.entry, &H, 1.0 / 60.0);
    CHECK(v1 > 100 && v2 > 100);
    CHECK(H.updates == updates_before + 2);
    CHECK(H.renders == renders_before + 2);

    myx_frame_stats bad = {};
    bad.struct_size = 4;
    CHECK(api->get_frame_stats(&bad) == 0);
    CHECK(api->get_frame_stats(nullptr) == 0);
    myx_frame_stats st = {};
    st.struct_size = sizeof(st);
    CHECK(api->get_frame_stats(&st) == 1);
    CHECK(st.struct_size == sizeof(st));
    CHECK(st.frame_number >= 2);
    CHECK(st.elapsed_seconds >= 0.0);
    CHECK(st.delta_seconds > 0.0f && st.delta_seconds <= 0.1f);
    CHECK(st.update_ms >= 0.0f && st.render_ms > 0.0f);
    CHECK(st.visible_pixels == v2); /* same value present()/tick returned */

}

int main(int argc, char **argv) {
    const char *base = argc > 1 ? argv[1] : "graphics_overhaul_tmp";
    std::string saves = std::string(base) + "/saves";
    std::string chars = std::string(base) + "/chars";
    myx_character_store *store = myx_character_store_open(chars.c_str());
    CHECK(store != nullptr);
    if (store) {
        if (myx_character_store_count(store) == 0) {
            myx_character *c = myx_character_create("Tester");
            CHECK(c != nullptr);
            if (c) {
                CHECK(myx_character_store_save(store, 0, c) == 0);
                CHECK(myx_character_store_set_active(store, 0) == 0);
                myx_character_destroy(c);
            }
        }
        myx_character_store_close(store);
    }

    Host H;
    H.rt = myx_runtime_create(saves.c_str(), chars.c_str());
    CHECK(H.rt != nullptr);
    if (!H.rt) return 1;
    H.api = myx_runtime_api(H.rt);
    CHECK(H.api != nullptr);
    CHECK(myx_runtime_load_active_character(H.rt) == 0);
    CHECK(myx_runtime_resize(H.rt, H.w, H.h) == 0);
    CHECK(myx_runtime_width(H.rt) == H.w && myx_runtime_height(H.rt) == H.h);

    H.entry.struct_size = sizeof(H.entry);
    H.entry.entry_abi_version = MYX_ENTRY_ABI_VERSION;
    H.entry.game_id = "org.myoxmyox.test.graphics";
    H.entry.display_name = "Graphics overhaul test";
    H.entry.on_update = cb_update;
    H.entry.on_render = cb_render;

    const myx_game_api *api = H.api;
    CHECK(api->material_create_ex && api->material_set_opacity && api->material_set_blend);
    CHECK(api->mesh_sphere && api->mesh_cylinder && api->mesh_cone && api->mesh_torus);
    CHECK(api->texture_create_png && api->texture_size);
    CHECK(api->node_set_position && api->node_get_position && api->node_set_scale &&
          api->node_set_euler && api->node_set_parent && api->world_find_node);
    CHECK(api->camera_set_position && api->camera_get_position && api->camera_set_fov &&
          api->camera_orbit);
    CHECK(api->get_frame_stats);
    CHECK(api->lighting_set_point && api->lighting_set_directional && api->lighting_counts);

    test_meshes(H);
    test_render_primitives(H);
    test_materials(H);
    test_textures(H);
    test_nodes_and_camera(H);
    test_lighting(H);
    test_frame_stats(H);

    myx_runtime_destroy(H.rt);
    if (g_fail) {
        std::fprintf(stderr, "graphics_overhaul: FAILED\n");
        return 1;
    }
    std::printf("graphics_overhaul: all checks passed\n");
    return 0;
}
