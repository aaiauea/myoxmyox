/*
 * test_software_render.c - end-to-end software renderer tests.
 *
 * Renders the rotating, lit cube through the FULL mini3 pipeline:
 * scene -> frame -> software backend -> framebuffer -> checks.
 */
#include <stdio.h>
#include <string.h>
#include <math.h>
#include "test.h"
#include "mini3/m3_renderer.h"
#include "../backends/software/m3_software.h"

#define REF_W 96
#define REF_H 96

/* Builds the rotating-lit-cube scene and renders one frame.
   The caller owns the returned backend (and must destroy it later).
   Captures: the rotation angle and the shared scene/camera/z for transparency. */
static m3_software* render_cube(float rotation_deg, m3_shading_mode mode) {
    const m3_renderer_interface* renderer = m3_software_renderer_get_interface();

    m3_scene* scene = m3_scene_create();
    m3_mesh* mesh = m3_mesh_cube(1.0f);
    m3_material* material = m3_material_create(M3_VEC3(0.85f, 0.55f, 0.45f), mode);
    m3_node* cube = m3_scene_add_node(scene, "cube");
    m3_node_set_drawable(cube, mesh, material);
    m3_node_set_rotation_euler(cube, 0.0f, rotation_deg * M3_PI / 180.0f, 0.0f);

    m3_camera* camera = m3_camera_create(45.0f, 1.0f, 0.1f, 100.0f);
    m3_camera_look_at(camera, M3_VEC3(0.0f, 1.4f, 4.0f), M3_VEC3(0.0f, 0.0f, 0.0f), M3_VEC3(0.0f, 1.0f, 0.0f));

    m3_lighting lights;
    m3_lighting_init(&lights);
    m3_lighting_set_ambient(&lights, M3_VEC3(0.22f, 0.22f, 0.3f));
    m3_lighting_add_directional(&lights, M3_VEC3(0.4f, 1.0f, 0.6f), M3_VEC3(1.0f, 0.95f, 0.9f));

    m3_frame frame;
    m3_frame_build(&frame, scene, camera, &lights);

    m3_software* backend = (m3_software*)renderer->create(NULL, NULL);
    renderer->set_viewport(backend, 0, 0, REF_W, REF_H);
    void* geometry = renderer->create_geometry(backend, mesh);
    void* shader = renderer->create_shader(backend, mode);
    renderer->begin_frame(backend, &frame);
    for (size_t i = 0; i < frame.draw_count; i++) {
        renderer->submit(backend, &frame, &frame.draws[i], geometry, shader);
    }
    renderer->end_frame(backend, &frame);

    m3_frame_free(&frame);
    renderer->destroy_geometry(backend, geometry);
    renderer->destroy_shader(backend, shader);
    /* caller owns the backend */
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
    m3_camera_destroy(camera);
    m3_scene_destroy(scene);
    (void)frame;
    return backend;
}

/* Destroy any backend helper state. The software backend owns the framebuffer. */
static void destroy_backend(m3_software* backend) {
    const m3_renderer_interface* renderer = m3_software_renderer_get_interface();
    /* resources were already freed; just free the backend */
    renderer->destroy(backend);
}

static float pixel_brightness(m3_software* backend, int x, int y) {
    float rgb[3] = { 0, 0, 0 };
    m3_software_get_pixel(backend, x, y, rgb);
    return (rgb[0] + rgb[1] + rgb[2]) / 3.0f;
}

static size_t differing_pixels(m3_software* a, m3_software* b) {
    int w, h;
    m3_software_viewport_size(a, &w, &h);
    size_t diff = 0;
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            float ra[3], rb[3];
            m3_software_get_pixel(a, x, y, ra);
            m3_software_get_pixel(b, x, y, rb);
            float d = fabsf(ra[0] - rb[0]) + fabsf(ra[1] - rb[1]) + fabsf(ra[2] - rb[2]);
            if (d > 0.02f) diff++;
        }
    }
    return diff;
}

typedef struct {
    const m3_mesh* mesh;
    const m3_material* material;
} software_test_draw;

/* Submit test geometry through the real CPU backend, with a simple camera
   looking down -Z. The framebuffer and projection are fixed for determinism. */
static m3_software* render_test_draws(const software_test_draw* items, size_t count,
                                      m3_mat4 projection) {
    const m3_renderer_interface* renderer = m3_software_renderer_get_interface();
    m3_software* backend = (m3_software*)renderer->create(NULL, NULL);
    if (!backend) return NULL;
    if (!renderer->set_viewport(backend, 0, 0, REF_W, REF_H)) {
        renderer->destroy(backend);
        return NULL;
    }

    m3_frame frame = {0};
    frame.view = m3_mat4_identity();
    frame.proj = projection;
    m3_lighting_init(&frame.lights);
    m3_lighting_set_ambient(&frame.lights, M3_VEC3(1.0f, 1.0f, 1.0f));
    renderer->begin_frame(backend, &frame);

    for (size_t i = 0; i < count; i++) {
        void* geometry = renderer->create_geometry(backend, items[i].mesh);
        void* shader = renderer->create_shader(backend, m3_material_shading(items[i].material));
        if (!geometry || !shader) {
            renderer->destroy_geometry(backend, geometry);
            renderer->destroy_shader(backend, shader);
            renderer->end_frame(backend, &frame);
            renderer->destroy(backend);
            return NULL;
        }
        m3_draw_item draw = {
            .mesh = items[i].mesh,
            .material = items[i].material,
            .model = m3_mat4_identity(),
        };
        renderer->submit(backend, &frame, &draw, geometry, shader);
        renderer->destroy_geometry(backend, geometry);
        renderer->destroy_shader(backend, shader);
    }

    renderer->end_frame(backend, &frame);
    return backend;
}

static m3_mesh* make_triangle_mesh(const m3_vec3 positions[3]) {
    const uint32_t indices[3] = {0, 1, 2};
    m3_mesh_desc desc = {0};
    desc.positions = positions;
    desc.indices = indices;
    desc.vertex_count = 3;
    desc.index_count = 3;
    return m3_mesh_create(&desc);
}

static m3_mesh* make_colored_triangle_mesh(const m3_vec3 positions[3], const float colors[9]) {
    const uint32_t indices[3] = {0, 1, 2};
    m3_mesh_desc desc = {0};
    desc.positions = positions;
    desc.colors = colors;
    desc.indices = indices;
    desc.vertex_count = 3;
    desc.index_count = 3;
    return m3_mesh_create(&desc);
}

static m3_mesh* make_textured_triangle_mesh(const m3_vec3 positions[3], const float uvs[6]) {
    const uint32_t indices[3] = {0, 1, 2};
    m3_mesh_desc desc = {0};
    desc.positions = positions;
    desc.uvs = uvs;
    desc.indices = indices;
    desc.vertex_count = 3;
    desc.index_count = 3;
    return m3_mesh_create_with_uvs(&desc);
}

/* With a 90-degree vertical FOV and square viewport, local x/y = NDC x/y * d. */
static m3_mesh* make_triangle_at_depths(const float depths[3], const float ndc_xy[3][2]) {
    m3_vec3 positions[3];
    for (int i = 0; i < 3; i++) {
        positions[i] = M3_VEC3(ndc_xy[i][0] * depths[i],
                               ndc_xy[i][1] * depths[i], -depths[i]);
    }
    return make_triangle_mesh(positions);
}

static m3_mat4 test_projection(void) {
    return m3_mat4_perspective(90.0f, 1.0f, 0.1f, 10.0f);
}

TEST(software_render_near_plane_keeps_inside_triangle) {
    const m3_vec3 positions[3] = {
        {-0.5f, -0.5f, -1.0f}, {0.5f, -0.5f, -1.0f}, {0.0f, 0.5f, -1.0f}
    };
    m3_mesh* mesh = make_triangle_mesh(positions);
    m3_material* material = m3_material_create(M3_VEC3(1.0f, 0.0f, 0.0f), M3_SHADING_FLAT);
    CHECK(mesh != NULL && material != NULL);
    if (!mesh || !material) {
        m3_mesh_destroy(mesh);
        m3_material_destroy(material);
        return;
    }
    const software_test_draw item = {mesh, material};
    m3_software* backend = render_test_draws(&item, 1, test_projection());
    CHECK(backend != NULL);
    if (backend) {
        float rgb[3];
        CHECK(m3_software_nontrivial_pixel_count(backend) > 0);
        CHECK(m3_software_get_pixel(backend, REF_W / 2, REF_H / 2, rgb));
        CHECK(rgb[0] > 0.9f && rgb[1] < 0.1f && rgb[2] < 0.1f);
        destroy_backend(backend);
    }
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
}

TEST(software_render_near_plane_clips_crossing_triangle) {
    /* The third vertex is on the eye plane (clip w == 0), outside the near
       half-space. The two visible edges must be cut at z_clip = -w_clip
       before any perspective division. */
    const m3_vec3 positions[3] = {
        {-0.5f, -0.5f, -1.0f}, {0.5f, -0.5f, -1.0f}, {0.1f, 0.2f, 0.0f}
    };
    m3_mesh* mesh = make_triangle_mesh(positions);
    m3_material* material = m3_material_create(M3_VEC3(1.0f, 0.0f, 0.0f), M3_SHADING_FLAT);
    CHECK(mesh != NULL && material != NULL);
    if (!mesh || !material) {
        m3_mesh_destroy(mesh);
        m3_material_destroy(material);
        return;
    }
    const software_test_draw item = {mesh, material};
    m3_software* backend = render_test_draws(&item, 1, test_projection());
    CHECK(backend != NULL);
    if (backend) {
        float inside[3], outside[3];
        CHECK(m3_software_nontrivial_pixel_count(backend) > 0);
        CHECK(m3_software_get_pixel(backend, REF_W / 2, 60, inside));
        CHECK(inside[0] > 0.9f && inside[1] < 0.1f && inside[2] < 0.1f);
        /* The clipped trapezoid ends above this pixel; the w==0 input vertex
           must never be perspective-divided into invalid screen coordinates. */
        CHECK(m3_software_get_pixel(backend, REF_W / 2, 80, outside));
        CHECK_NEAR(outside[0], 0.03f, 0.0001f);
        CHECK_NEAR(outside[1], 0.03f, 0.0001f);
        CHECK_NEAR(outside[2], 0.04f, 0.0001f);
        int w, h;
        m3_software_viewport_size(backend, &w, &h);
        int finite_frame = 1;
        for (int y = 0; y < h; y++) {
            for (int x = 0; x < w; x++) {
                float rgb[3];
                if (!m3_software_get_pixel(backend, x, y, rgb) ||
                    !isfinite(rgb[0]) || !isfinite(rgb[1]) || !isfinite(rgb[2]))
                    finite_frame = 0;
            }
        }
        CHECK(finite_frame);
        destroy_backend(backend);
    }
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
}

TEST(software_render_near_plane_clips_positive_w_crossing_triangle) {
    /* This vertex has positive w but is still in front of the near plane.
       Clipping trims the visible triangle to y >= about 60 pixels; merely
       checking w or projecting it uncut would fill the clear pixel at y=52. */
    const m3_vec3 positions[3] = {
        {-0.5f, -0.5f, -1.0f}, {0.5f, -0.5f, -1.0f}, {0.0f, 0.0f, -0.05f}
    };
    m3_mesh* mesh = make_triangle_mesh(positions);
    m3_material* material = m3_material_create(M3_VEC3(0.0f, 1.0f, 0.0f), M3_SHADING_FLAT);
    CHECK(mesh != NULL && material != NULL);
    if (!mesh || !material) {
        m3_mesh_destroy(mesh);
        m3_material_destroy(material);
        return;
    }
    const software_test_draw item = {mesh, material};
    m3_software* backend = render_test_draws(&item, 1, test_projection());
    CHECK(backend != NULL);
    if (backend) {
        float inside[3], outside[3];
        CHECK(m3_software_nontrivial_pixel_count(backend) > 0);
        CHECK(m3_software_get_pixel(backend, REF_W / 2, 66, inside));
        CHECK(inside[1] > 0.9f && inside[0] < 0.1f && inside[2] < 0.1f);
        CHECK(m3_software_get_pixel(backend, REF_W / 2, 52, outside));
        CHECK_NEAR(outside[0], 0.03f, 0.0001f);
        CHECK_NEAR(outside[1], 0.03f, 0.0001f);
        CHECK_NEAR(outside[2], 0.04f, 0.0001f);
        destroy_backend(backend);
    }
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
}

TEST(software_render_near_clip_preserves_screen_linear_gouraud_color) {
    /* The projected corners are (24,72), (72,72), (48,24), while their clip
       w values are 1, 2, and 0.05. The third vertex is before the near plane.
       With Gouraud's existing screen-linear convention, colors at retained
       pixels must still lie on the original projected triangle's color plane. */
    const m3_vec3 positions[3] = {
        {-0.5f, -0.5f, -1.0f}, {1.0f, -1.0f, -2.0f}, {0.0f, 0.025f, -0.05f}
    };
    const float colors[9] = {
        1.0f, 0.0f, 0.0f, /* red at projected corner (24,72) */
        0.0f, 1.0f, 0.0f, /* green at projected corner (72,72) */
        0.0f, 0.0f, 1.0f  /* blue at projected corner (48,24) */
    };
    m3_mesh* mesh = make_colored_triangle_mesh(positions, colors);
    m3_material* material = m3_material_create(M3_VEC3(1.0f, 1.0f, 1.0f), M3_SHADING_GOURAUD);
    CHECK(mesh != NULL && material != NULL);
    if (!mesh || !material) {
        m3_mesh_destroy(mesh);
        m3_material_destroy(material);
        return;
    }

    const software_test_draw item = {mesh, material};
    m3_software* backend = render_test_draws(&item, 1, test_projection());
    CHECK(backend != NULL);
    if (backend) {
        const int samples[2][2] = {{47, 52}, {47, 68}};
        for (int i = 0; i < 2; i++) {
            int x = samples[i][0], y = samples[i][1];
            float rgb[3];
            CHECK(m3_software_get_pixel(backend, x, y, rgb));

            /* For this projected isosceles triangle: lambda_blue=(72-py)/48,
               lambda_green-lambda_red=(px-48)/24. This is independent of
               the clipped fan triangulation and gives the expected Gouraud
               color both near the generated edge (y=52) and deeper inside
               the retained, formerly unclipped portion (y=68). */
            double px = (double)x + 0.5, py = (double)y + 0.5;
            double lambda_blue = (72.0 - py) / 48.0;
            double green_minus_red = (px - 48.0) / 24.0;
            double lambda_red = (1.0 - lambda_blue - green_minus_red) * 0.5;
            double lambda_green = (1.0 - lambda_blue + green_minus_red) * 0.5;
            CHECK_NEAR(rgb[0], (float)lambda_red, 0.002f);
            CHECK_NEAR(rgb[1], (float)lambda_green, 0.002f);
            CHECK_NEAR(rgb[2], (float)lambda_blue, 0.002f);
        }
        destroy_backend(backend);
    }
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
}

TEST(software_render_near_plane_rejects_fully_outside_triangle) {
    /* Positive w is not enough: all vertices are closer than the near plane. */
    const m3_vec3 positions[3] = {
        {-0.05f, -0.05f, -0.05f}, {0.05f, -0.05f, -0.05f}, {0.0f, 0.05f, -0.05f}
    };
    m3_mesh* mesh = make_triangle_mesh(positions);
    m3_material* material = m3_material_create(M3_VEC3(1.0f, 0.0f, 0.0f), M3_SHADING_FLAT);
    CHECK(mesh != NULL && material != NULL);
    if (!mesh || !material) {
        m3_mesh_destroy(mesh);
        m3_material_destroy(material);
        return;
    }
    const software_test_draw item = {mesh, material};
    m3_software* backend = render_test_draws(&item, 1, test_projection());
    CHECK(backend != NULL);
    if (backend) {
        CHECK(m3_software_nontrivial_pixel_count(backend) == 0);
        destroy_backend(backend);
    }
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
}

TEST(software_render_near_clip_interpolates_texture_coordinates) {
    const m3_vec3 positions[3] = {
        {-0.5f, -0.5f, -1.0f}, {0.5f, -0.5f, -1.0f}, {0.0f, 0.0f, 0.05f}
    };
    const float uvs[6] = {0.0f, 0.5f, 1.0f, 0.5f, 0.5f, 0.5f};
    const uint8_t texels[6] = {255, 0, 0, 0, 255, 0}; /* red then green */
    m3_texture* texture = m3_texture_create(&(m3_texture_desc){
        .pixels = texels, .width = 2, .height = 1, .format = M3_TEXTURE_RGB8
    });
    m3_mesh* mesh = make_textured_triangle_mesh(positions, uvs);
    m3_material* material = m3_material_create(M3_VEC3(1.0f, 1.0f, 1.0f), M3_SHADING_FLAT);
    CHECK(texture != NULL && mesh != NULL && material != NULL);
    if (!texture || !mesh || !material) {
        m3_texture_destroy(texture);
        m3_mesh_destroy(mesh);
        m3_material_destroy(material);
        return;
    }
    m3_texture_set_wrap(texture, M3_TEXTURE_WRAP_CLAMP);
    m3_material_set_texture(material, texture);
    const software_test_draw item = {mesh, material};
    m3_software* backend = render_test_draws(&item, 1, test_projection());
    CHECK(backend != NULL);
    if (backend) {
        float rgb[3];
        /* At this clipped-polygon sample, perspective-correct u is just above
           0.5, so nearest filtering must select the green texel. */
        CHECK(m3_software_get_pixel(backend, 56, 77, rgb));
        CHECK(rgb[1] > 0.9f && rgb[0] < 0.1f);
        destroy_backend(backend);
    }
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
    m3_texture_destroy(texture);
}

TEST(software_render_homogeneous_side_plane_clipping) {
    /* Identity clip transform makes the six homogeneous boundaries explicit. */
    const m3_vec3 triangles[4][3] = {
        {{-2.0f, 0.0f, 0.0f}, {0.7f, -0.8f, 0.0f}, {0.7f, 0.8f, 0.0f}},
        {{ 2.0f, 0.0f, 0.0f}, {-0.7f, 0.8f, 0.0f}, {-0.7f, -0.8f, 0.0f}},
        {{0.0f,  2.0f, 0.0f}, {-0.8f, -0.7f, 0.0f}, {0.8f, -0.7f, 0.0f}},
        {{0.0f, -2.0f, 0.0f}, {0.8f, 0.7f, 0.0f}, {-0.8f, 0.7f, 0.0f}}
    };
    const int samples[4][2] = {{2, 48}, {93, 48}, {48, 2}, {48, 93}};
    m3_material* material = m3_material_create(M3_VEC3(1.0f, 0.0f, 0.0f), M3_SHADING_FLAT);
    CHECK(material != NULL);
    if (!material) return;
    for (int i = 0; i < 4; i++) {
        m3_mesh* mesh = make_triangle_mesh(triangles[i]);
        CHECK(mesh != NULL);
        if (!mesh) continue;
        software_test_draw item = {mesh, material};
        m3_software* backend = render_test_draws(&item, 1, m3_mat4_identity());
        CHECK(backend != NULL);
        if (backend) {
            float rgb[3];
            CHECK(m3_software_get_pixel(backend, samples[i][0], samples[i][1], rgb));
            CHECK(rgb[0] > 0.9f && rgb[1] < 0.1f);
            destroy_backend(backend);
        }
        m3_mesh_destroy(mesh);
    }
    m3_material_destroy(material);
}

TEST(software_render_homogeneous_rejects_all_six_outside_planes) {
    const m3_vec3 triangles[6][3] = {
        {{-3.0f, -0.2f, 0.0f}, {-2.0f, 0.5f, 0.0f}, {-2.0f, -0.5f, 0.0f}},
        {{ 2.0f, -0.2f, 0.0f}, { 3.0f, 0.5f, 0.0f}, { 2.0f, -0.5f, 0.0f}},
        {{-0.2f, -3.0f, 0.0f}, { 0.5f, -2.0f, 0.0f}, {-0.5f, -2.0f, 0.0f}},
        {{-0.2f,  2.0f, 0.0f}, { 0.5f,  3.0f, 0.0f}, {-0.5f,  2.0f, 0.0f}},
        {{-0.2f, -0.2f, -3.0f}, {0.5f, -0.2f, -2.0f}, {-0.5f, 0.2f, -2.0f}},
        {{-0.2f, -0.2f,  2.0f}, {0.5f, -0.2f,  3.0f}, {-0.5f, 0.2f,  2.0f}}
    };
    m3_material* material = m3_material_create(M3_VEC3(1.0f, 0.0f, 0.0f), M3_SHADING_FLAT);
    CHECK(material != NULL);
    if (!material) return;
    for (int i = 0; i < 6; i++) {
        m3_mesh* mesh = make_triangle_mesh(triangles[i]);
        CHECK(mesh != NULL);
        if (!mesh) continue;
        software_test_draw item = {mesh, material};
        m3_software* backend = render_test_draws(&item, 1, m3_mat4_identity());
        CHECK(backend != NULL);
        if (backend) {
            CHECK(m3_software_nontrivial_pixel_count(backend) == 0);
            destroy_backend(backend);
        }
        m3_mesh_destroy(mesh);
    }
    m3_material_destroy(material);
}

TEST(software_render_homogeneous_clip_handles_multi_plane_polygon) {
    /* This triangle crosses all four side planes; clipping yields a six-vertex
       convex polygon, not a triangle or quad. Fan triangulation must cover it. */
    const m3_vec3 positions[3] = {
        {-0.02664584f,  1.47269368f, 0.0f},
        {-1.27052178f, -1.33444187f, 0.0f},
        { 2.64660821f, -1.19219642f, 0.0f}
    };
    m3_mesh* mesh = make_triangle_mesh(positions);
    m3_material* material = m3_material_create(M3_VEC3(0.0f, 1.0f, 0.0f), M3_SHADING_FLAT);
    CHECK(mesh != NULL && material != NULL);
    if (!mesh || !material) {
        m3_mesh_destroy(mesh);
        m3_material_destroy(material);
        return;
    }
    software_test_draw item = {mesh, material};
    m3_software* backend = render_test_draws(&item, 1, m3_mat4_identity());
    CHECK(backend != NULL);
    if (backend) {
        CHECK(m3_software_nontrivial_pixel_count(backend) > 7000);
        for (int y = 0; y < REF_H; y++) {
            for (int x = 0; x < REF_W; x++) {
                float rgb[3];
                CHECK(m3_software_get_pixel(backend, x, y, rgb));
                CHECK(isfinite(rgb[0]) && isfinite(rgb[1]) && isfinite(rgb[2]));
            }
        }
        destroy_backend(backend);
    }
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
}

TEST(software_render_far_plane_clips_crossing_triangle) {
    const m3_vec3 positions[3] = {
        {-0.8f, -0.8f, 0.0f}, {0.8f, -0.8f, 0.0f}, {0.0f, 0.8f, 2.0f}
    };
    m3_mesh* mesh = make_triangle_mesh(positions);
    m3_material* material = m3_material_create(M3_VEC3(0.0f, 0.0f, 1.0f), M3_SHADING_FLAT);
    CHECK(mesh != NULL && material != NULL);
    if (!mesh || !material) {
        m3_mesh_destroy(mesh);
        m3_material_destroy(material);
        return;
    }
    software_test_draw item = {mesh, material};
    m3_software* backend = render_test_draws(&item, 1, m3_mat4_identity());
    CHECK(backend != NULL);
    if (backend) {
        float retained[3], beyond_far_edge[3];
        CHECK(m3_software_get_pixel(backend, 48, 58, retained));
        CHECK(retained[2] > 0.9f);
        CHECK(m3_software_get_pixel(backend, 48, 20, beyond_far_edge));
        CHECK_NEAR(beyond_far_edge[0], 0.03f, 0.0001f);
        CHECK_NEAR(beyond_far_edge[1], 0.03f, 0.0001f);
        CHECK_NEAR(beyond_far_edge[2], 0.04f, 0.0001f);
        destroy_backend(backend);
    }
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
}

TEST(software_render_side_clip_preserves_screen_linear_gouraud_color) {
    const m3_vec3 positions[3] = {
        {-2.0f, 0.0f, 0.0f}, {0.5f, -0.8f, 0.0f}, {0.5f, 0.8f, 0.0f}
    };
    const float colors[9] = {1.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    m3_mesh* mesh = make_colored_triangle_mesh(positions, colors);
    m3_material* material = m3_material_create(M3_VEC3(1.0f, 1.0f, 1.0f), M3_SHADING_GOURAUD);
    CHECK(mesh != NULL && material != NULL);
    if (!mesh || !material) {
        m3_mesh_destroy(mesh);
        m3_material_destroy(material);
        return;
    }
    software_test_draw item = {mesh, material};
    m3_software* backend = render_test_draws(&item, 1, m3_mat4_identity());
    CHECK(backend != NULL);
    if (backend) {
        float rgb[3];
        CHECK(m3_software_get_pixel(backend, 48, 48, rgb));
        /* Screen-space barycentrics of this sample in the unclipped original
           triangle are approximately (0.1958, 0.4086, 0.3956). */
        CHECK_NEAR(rgb[0], 0.1958f, 0.003f);
        CHECK_NEAR(rgb[1], 0.4086f, 0.003f);
        CHECK_NEAR(rgb[2], 0.3956f, 0.003f);
        destroy_backend(backend);
    }
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
}

TEST(software_render_side_clip_preserves_uv_interpolation) {
    const m3_vec3 positions[3] = {
        {-2.0f, 0.0f, 0.0f}, {0.5f, -0.8f, 0.0f}, {0.5f, 0.8f, 0.0f}
    };
    const float uvs[6] = {0.0f, 0.5f, 1.0f, 0.5f, 1.0f, 0.5f};
    const uint8_t texels[6] = {255, 0, 0, 0, 255, 0};
    m3_texture* texture = m3_texture_create(&(m3_texture_desc){
        .pixels = texels, .width = 2, .height = 1, .format = M3_TEXTURE_RGB8
    });
    m3_mesh* mesh = make_textured_triangle_mesh(positions, uvs);
    m3_material* material = m3_material_create(M3_VEC3(1.0f, 1.0f, 1.0f), M3_SHADING_FLAT);
    CHECK(texture != NULL && mesh != NULL && material != NULL);
    if (!texture || !mesh || !material) {
        m3_texture_destroy(texture);
        m3_mesh_destroy(mesh);
        m3_material_destroy(material);
        return;
    }
    m3_texture_set_wrap(texture, M3_TEXTURE_WRAP_CLAMP);
    m3_material_set_texture(material, texture);
    software_test_draw item = {mesh, material};
    m3_software* backend = render_test_draws(&item, 1, m3_mat4_identity());
    CHECK(backend != NULL);
    if (backend) {
        float rgb[3];
        /* At x=12 the original affine UV is just above 0.5; nearest sampling
           must therefore select the green texel after the left-side clip. */
        CHECK(m3_software_get_pixel(backend, 12, 48, rgb));
        CHECK(rgb[1] > 0.9f && rgb[0] < 0.1f);
        destroy_backend(backend);
    }
    m3_material_destroy(material);
    m3_mesh_destroy(mesh);
    m3_texture_destroy(texture);
}

TEST(software_render_clipped_geometry_depth_is_draw_order_independent) {
    const m3_vec3 far_positions[3] = {
        {-0.8f, -0.8f, 0.8f}, {0.8f, -0.8f, 0.8f}, {0.0f, 0.8f, 1.5f}
    };
    const m3_vec3 near_positions[3] = {
        {-0.8f, -0.8f, 0.2f}, {0.8f, -0.8f, 0.2f}, {0.0f, 0.8f, 0.2f}
    };
    m3_mesh* far_mesh = make_triangle_mesh(far_positions);
    m3_mesh* near_mesh = make_triangle_mesh(near_positions);
    m3_material* far_material = m3_material_create(M3_VEC3(0.0f, 0.0f, 1.0f), M3_SHADING_FLAT);
    m3_material* near_material = m3_material_create(M3_VEC3(1.0f, 0.0f, 0.0f), M3_SHADING_FLAT);
    CHECK(far_mesh != NULL && near_mesh != NULL && far_material != NULL && near_material != NULL);
    if (!far_mesh || !near_mesh || !far_material || !near_material) {
        m3_mesh_destroy(far_mesh);
        m3_mesh_destroy(near_mesh);
        m3_material_destroy(far_material);
        m3_material_destroy(near_material);
        return;
    }
    const software_test_draw far_then_near[2] = {{far_mesh, far_material}, {near_mesh, near_material}};
    const software_test_draw near_then_far[2] = {{near_mesh, near_material}, {far_mesh, far_material}};
    m3_software* a = render_test_draws(far_then_near, 2, m3_mat4_identity());
    m3_software* b = render_test_draws(near_then_far, 2, m3_mat4_identity());
    CHECK(a != NULL && b != NULL);
    if (a && b) {
        float a_rgb[3], b_rgb[3], clipped_out[3];
        CHECK(m3_software_get_pixel(a, 48, 70, a_rgb));
        CHECK(m3_software_get_pixel(b, 48, 70, b_rgb));
        CHECK(a_rgb[0] > 0.9f && a_rgb[2] < 0.1f);
        CHECK(b_rgb[0] > 0.9f && b_rgb[2] < 0.1f);
        CHECK(m3_software_get_pixel(a, 48, 20, clipped_out));
        CHECK(clipped_out[0] > 0.9f && clipped_out[2] < 0.1f);
    }
    destroy_backend(a);
    destroy_backend(b);
    m3_material_destroy(far_material);
    m3_material_destroy(near_material);
    m3_mesh_destroy(far_mesh);
    m3_mesh_destroy(near_mesh);
}

TEST(software_render_depth_test_overlapping_triangles) {
    const float ndc_xy[3][2] = {{-0.5f, -0.5f}, {0.5f, -0.5f}, {0.0f, 0.5f}};
    const float near_depths[3] = {1.0f, 1.0f, 1.0f};
    const float far_depths[3] = {2.0f, 2.0f, 2.0f};
    m3_mesh* near_mesh = make_triangle_at_depths(near_depths, ndc_xy);
    m3_mesh* far_mesh = make_triangle_at_depths(far_depths, ndc_xy);
    m3_material* near_material = m3_material_create(M3_VEC3(1.0f, 0.0f, 0.0f), M3_SHADING_FLAT);
    m3_material* far_material = m3_material_create(M3_VEC3(0.0f, 0.0f, 1.0f), M3_SHADING_FLAT);
    CHECK(near_mesh != NULL && far_mesh != NULL && near_material != NULL && far_material != NULL);
    if (!near_mesh || !far_mesh || !near_material || !far_material) {
        m3_mesh_destroy(near_mesh);
        m3_mesh_destroy(far_mesh);
        m3_material_destroy(near_material);
        m3_material_destroy(far_material);
        return;
    }

    const software_test_draw far_then_near[2] = {
        {far_mesh, far_material}, {near_mesh, near_material}
    };
    const software_test_draw near_then_far[2] = {
        {near_mesh, near_material}, {far_mesh, far_material}
    };
    m3_software* a = render_test_draws(far_then_near, 2, test_projection());
    m3_software* b = render_test_draws(near_then_far, 2, test_projection());
    CHECK(a != NULL && b != NULL);
    if (a && b) {
        float a_rgb[3], b_rgb[3];
        CHECK(m3_software_get_pixel(a, REF_W / 2, REF_H / 2, a_rgb));
        CHECK(m3_software_get_pixel(b, REF_W / 2, REF_H / 2, b_rgb));
        CHECK(a_rgb[0] > 0.9f && a_rgb[2] < 0.1f);
        CHECK(b_rgb[0] > 0.9f && b_rgb[2] < 0.1f);
    }
    destroy_backend(a);
    destroy_backend(b);
    m3_material_destroy(near_material);
    m3_material_destroy(far_material);
    m3_mesh_destroy(near_mesh);
    m3_mesh_destroy(far_mesh);
}

TEST(software_render_perspective_depth_is_screen_linear) {
    /* All vertices share this projected footprint, but lie at distances 1, 2,
       and 4. Near the center pixel, affine NDC depth is about 0.903. A
       constant-depth triangle at 1.5 (NDC about 0.886) must therefore win
       there. Applying perspective correction to the already-divided NDC
       values yields about 0.869 and incorrectly lets the varying-depth
       triangle win instead. */
    const float ndc_xy[3][2] = {{-0.6f, -0.3f}, {0.6f, -0.3f}, {0.0f, 0.6f}};
    const float varying_depths[3] = {1.0f, 2.0f, 4.0f};
    const float constant_depths[3] = {1.5f, 1.5f, 1.5f};
    m3_mesh* varying_mesh = make_triangle_at_depths(varying_depths, ndc_xy);
    m3_mesh* constant_mesh = make_triangle_at_depths(constant_depths, ndc_xy);
    m3_material* varying_material = m3_material_create(M3_VEC3(0.0f, 0.0f, 1.0f), M3_SHADING_FLAT);
    m3_material* constant_material = m3_material_create(M3_VEC3(1.0f, 0.0f, 0.0f), M3_SHADING_FLAT);
    CHECK(varying_mesh != NULL && constant_mesh != NULL &&
          varying_material != NULL && constant_material != NULL);
    if (!varying_mesh || !constant_mesh || !varying_material || !constant_material) {
        m3_mesh_destroy(varying_mesh);
        m3_mesh_destroy(constant_mesh);
        m3_material_destroy(varying_material);
        m3_material_destroy(constant_material);
        return;
    }

    const software_test_draw items[2] = {
        {varying_mesh, varying_material}, {constant_mesh, constant_material}
    };
    m3_software* backend = render_test_draws(items, 2, test_projection());
    CHECK(backend != NULL);
    if (backend) {
        float rgb[3];
        CHECK(m3_software_get_pixel(backend, REF_W / 2 - 1, REF_H / 2 - 1, rgb));
        CHECK(rgb[0] > 0.9f && rgb[2] < 0.1f);
        destroy_backend(backend);
    }
    m3_material_destroy(varying_material);
    m3_material_destroy(constant_material);
    m3_mesh_destroy(varying_mesh);
    m3_mesh_destroy(constant_mesh);
}

TEST(software_render_cube_draws) {
    m3_software* backend = render_cube(0.0f, M3_SHADING_FLAT);
    CHECK(backend != NULL);
    int w, h;
    m3_software_viewport_size(backend, &w, &h);
    CHECK(w == REF_W && h == REF_H);

    size_t nontriv = m3_software_nontrivial_pixel_count(backend);
    CHECK(nontriv > (size_t)(REF_W * REF_H / 40)); /* cube covers a few percent */

    /* center of the cube should be lit brightly */
    float center = pixel_brightness(backend, REF_W / 2, REF_H / 2);
    CHECK(center > 0.2f);

    destroy_backend(backend);
}

TEST(software_render_rotation_changes_frame) {
    m3_software* a = render_cube(0.0f, M3_SHADING_FLAT);
    m3_software* b = render_cube(45.0f, M3_SHADING_FLAT);
    CHECK(a != NULL && b != NULL);
    size_t diff = differing_pixels(a, b);
    CHECK(diff > (size_t)(REF_W * REF_H / 100)); /* rotation must visibly change the frame */
    destroy_backend(a);
    destroy_backend(b);
}

TEST(software_render_flat_vs_gouraud) {
    m3_software* flat = render_cube(0.0f, M3_SHADING_FLAT);
    m3_software* gouraud = render_cube(0.0f, M3_SHADING_GOURAUD);
    CHECK(flat != NULL && gouraud != NULL);

    size_t nontriv_flat = m3_software_nontrivial_pixel_count(flat);
    size_t nontriv_gouraud = m3_software_nontrivial_pixel_count(gouraud);
    CHECK(nontriv_flat > 0);
    CHECK(nontriv_gouraud > 0);

    /* the two shading modes must render the cube (visible pixels) and
       both brighten the center */
    float flat_center = pixel_brightness(flat, REF_W / 2, REF_H / 2);
    float gouraud_center = pixel_brightness(gouraud, REF_W / 2, REF_H / 2);
    CHECK(flat_center > 0.0f);
    CHECK(gouraud_center > 0.0f);

    destroy_backend(flat);
    destroy_backend(gouraud);
}

TEST(software_render_lit_vs_sky) {
    /* cube area should be bright; far corners should be dark sky */
    m3_software* backend = render_cube(0.0f, M3_SHADING_FLAT);
    int w, h;
    m3_software_viewport_size(backend, &w, &h);
    float center = pixel_brightness(backend, w / 2, h / 2);
    float corner_l = pixel_brightness(backend, 2, 2);
    float corner_r = pixel_brightness(backend, w - 3, h - 3);
    CHECK(center > 0.3f);
    CHECK(corner_l < 0.1f);
    CHECK(corner_r < 0.1f);
    destroy_backend(backend);
}

TEST(software_render_ppm_export) {
    m3_software* backend = render_cube(30.0f, M3_SHADING_FLAT);
    CHECK(backend != NULL);
    int w, h;
    m3_software_viewport_size(backend, &w, &h);
    CHECK(w == REF_W && h == REF_H);

    const char* path = "/tmp/mini3_test_render.ppm";
    CHECK(m3_software_write_ppm(backend, path) == 1);
    destroy_backend(backend);

    /* verify header of the produced PPM */
    FILE* f = fopen(path, "rb");
    CHECK(f != NULL);
    char header[32] = { 0 };
    if (f) {
        size_t n = fread(header, 1, sizeof(header) - 1, f);
        header[n] = 0;
        fclose(f);
    }
    CHECK(strncmp(header, "P6\n", 3) == 0);
    CHECK(strstr(header + 3, "96 96") != NULL);
}

TEST_MAIN(RUN(software_render_cube_draws), RUN(software_render_rotation_changes_frame),
          RUN(software_render_flat_vs_gouraud), RUN(software_render_lit_vs_sky),
          RUN(software_render_ppm_export),
          RUN(software_render_near_plane_keeps_inside_triangle),
          RUN(software_render_near_plane_clips_crossing_triangle),
          RUN(software_render_near_plane_clips_positive_w_crossing_triangle),
          RUN(software_render_near_clip_preserves_screen_linear_gouraud_color),
          RUN(software_render_near_plane_rejects_fully_outside_triangle),
          RUN(software_render_near_clip_interpolates_texture_coordinates),
          RUN(software_render_homogeneous_side_plane_clipping),
          RUN(software_render_homogeneous_rejects_all_six_outside_planes),
          RUN(software_render_homogeneous_clip_handles_multi_plane_polygon),
          RUN(software_render_far_plane_clips_crossing_triangle),
          RUN(software_render_side_clip_preserves_screen_linear_gouraud_color),
          RUN(software_render_side_clip_preserves_uv_interpolation),
          RUN(software_render_clipped_geometry_depth_is_draw_order_independent),
          RUN(software_render_depth_test_overlapping_triangles),
          RUN(software_render_perspective_depth_is_screen_linear));
