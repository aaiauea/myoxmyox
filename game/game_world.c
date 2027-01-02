#include "game/game_world.h"
#include <math.h>
#include <string.h>

/* ---- shared texture layout ---- */
enum { ATLAS_TILE = 96, ATLAS_COLS = 3, ATLAS_ROWS = 2, ATLAS_W = 288, ATLAS_H = 192 };

/* ---- baseplate checkerboard: RGB8, 64x64, 8x8 cells ---- */
static m3_texture* make_baseplate_texture(void) {
    enum { TEX_SIZE = 64, CELL = 8 };
    static uint8_t pixels[TEX_SIZE * TEX_SIZE * 3];
    const uint8_t light[3] = { 115, 158, 90 };
    const uint8_t dark[3]  = { 92, 132, 72 };
    for (int y = 0; y < TEX_SIZE; y++) {
        for (int x = 0; x < TEX_SIZE; x++) {
            const uint8_t* c = (((x / CELL) + (y / CELL)) & 1) ? light : dark;
            size_t i = ((size_t)y * TEX_SIZE + (size_t)x) * 3;
            pixels[i + 0] = c[0];
            pixels[i + 1] = c[1];
            pixels[i + 2] = c[2];
        }
    }
    m3_texture_desc desc = { pixels, TEX_SIZE, TEX_SIZE, M3_TEXTURE_RGB8 };
    m3_texture* texture = m3_texture_create(&desc);
    if (texture) {
        m3_texture_set_filter(texture, M3_TEXTURE_FILTER_NEAREST);
        m3_texture_set_wrap(texture, M3_TEXTURE_WRAP_REPEAT);
    }
    return texture;
}

/* ---- labeled cube face atlas ---- */

/* 5x7 font, only the letters used by the face labels. Each row is 5 bits,
 * leftmost pixel at bit 4. */
typedef struct { char ch; uint8_t rows[7]; } glyph_t;
static const glyph_t glyphs[] = {
    { 'A', { 0x0E, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
    { 'B', { 0x1E, 0x11, 0x11, 0x1E, 0x11, 0x11, 0x1E } },
    { 'C', { 0x0F, 0x10, 0x10, 0x10, 0x10, 0x10, 0x0F } },
    { 'E', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x1F } },
    { 'F', { 0x1F, 0x10, 0x10, 0x1E, 0x10, 0x10, 0x10 } },
    { 'G', { 0x0E, 0x11, 0x10, 0x17, 0x11, 0x11, 0x0E } },
    { 'H', { 0x11, 0x11, 0x11, 0x1F, 0x11, 0x11, 0x11 } },
    { 'I', { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x1F } },
    { 'K', { 0x11, 0x12, 0x14, 0x18, 0x14, 0x12, 0x11 } },
    { 'L', { 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x1F } },
    { 'M', { 0x11, 0x1B, 0x15, 0x15, 0x11, 0x11, 0x11 } },
    { 'N', { 0x11, 0x19, 0x15, 0x13, 0x11, 0x11, 0x11 } },
    { 'O', { 0x0E, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
    { 'P', { 0x1E, 0x11, 0x11, 0x1E, 0x10, 0x10, 0x10 } },
    { 'R', { 0x1E, 0x11, 0x11, 0x1E, 0x14, 0x12, 0x11 } },
    { 'T', { 0x1F, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04 } },
    { 'U', { 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x0E } },
};

static void draw_label(uint8_t* atlas, int tile_x, int tile_y, const char* text,
                       const uint8_t fg[3], int scale) {
    int n = (int)strlen(text);
    if (n <= 0) return;
    int text_w = (n * 6 - 1) * scale;
    int text_h = 7 * scale;
    int ox = tile_x + (ATLAS_TILE - text_w) / 2;
    int oy = tile_y + (ATLAS_TILE - text_h) / 2;
    for (int i = 0; i < n; i++) {
        const glyph_t* g = NULL;
        for (size_t k = 0; k < sizeof(glyphs) / sizeof(glyphs[0]); k++) {
            if (glyphs[k].ch == text[i]) { g = &glyphs[k]; break; }
        }
        if (!g) continue;
        int base_x = ox + i * 6 * scale;
        for (int r = 0; r < 7; r++) {
            for (int c = 0; c < 5; c++) {
                if (!(g->rows[r] & (0x10 >> c))) continue;
                for (int sy = 0; sy < scale; sy++) {
                    for (int sx = 0; sx < scale; sx++) {
                        int px = base_x + c * scale + sx;
                        int py = oy + r * scale + sy;
                        size_t idx = ((size_t)py * ATLAS_W + (size_t)px) * 3;
                        atlas[idx + 0] = fg[0];
                        atlas[idx + 1] = fg[1];
                        atlas[idx + 2] = fg[2];
                    }
                }
            }
        }
    }
}

/* 3x2 tiles: 0 FRONT, 1 BACK, 2 LEFT, 3 RIGHT, 4 TOP, 5 BOTTOM. */
static m3_texture* make_player_texture(void) {
    static uint8_t pixels[ATLAS_W * ATLAS_H * 3];
    static const char* const labels[6] = { "FRONT", "BACK", "LEFT", "RIGHT", "TOP", "BOTTOM" };
    static const uint8_t bg[6][3] = {
        { 235, 150, 120 }, { 130, 170, 235 }, { 140, 205, 140 },
        { 240, 215, 110 }, { 230, 230, 235 }, { 195, 150, 220 }
    };
    static const uint8_t fg[6][3] = {
        { 40, 20, 15 }, { 15, 25, 50 }, { 15, 40, 15 },
        { 50, 40, 10 }, { 30, 30, 35 }, { 35, 15, 50 }
    };
    for (int t = 0; t < 6; t++) {
        int tx = (t % ATLAS_COLS) * ATLAS_TILE;
        int ty = (t / ATLAS_COLS) * ATLAS_TILE;
        for (int y = 0; y < ATLAS_TILE; y++) {
            for (int x = 0; x < ATLAS_TILE; x++) {
                size_t i = ((size_t)(ty + y) * ATLAS_W + (size_t)(tx + x)) * 3;
                pixels[i + 0] = bg[t][0];
                pixels[i + 1] = bg[t][1];
                pixels[i + 2] = bg[t][2];
            }
        }
        draw_label(pixels, tx, ty, labels[t], fg[t], 2);
    }
    m3_texture_desc desc = { pixels, ATLAS_W, ATLAS_H, M3_TEXTURE_RGB8 };
    m3_texture* texture = m3_texture_create(&desc);
    if (texture) {
        m3_texture_set_filter(texture, M3_TEXTURE_FILTER_NEAREST);
        m3_texture_set_wrap(texture, M3_TEXTURE_WRAP_CLAMP);
    }
    return texture;
}

/* Cube with per-face UVs: face order +X, -X, +Y, -Y, +Z, -Z. Corners are
 * bottom-left, bottom-right, top-right, top-left as seen from outside. */
static m3_mesh* make_labeled_cube_mesh(float side) {
    float s = side * 0.5f;
    const float corner_sets[6][4][3] = {
        { {  s, -s,  s }, {  s, -s, -s }, {  s,  s, -s }, {  s,  s,  s } }, /* +X RIGHT */
        { { -s, -s, -s }, { -s, -s,  s }, { -s,  s,  s }, { -s,  s, -s } }, /* -X LEFT */
        { { -s,  s,  s }, {  s,  s,  s }, {  s,  s, -s }, { -s,  s, -s } }, /* +Y TOP */
        { { -s, -s, -s }, {  s, -s, -s }, {  s, -s,  s }, { -s, -s,  s } }, /* -Y BOTTOM */
        { { -s, -s,  s }, {  s, -s,  s }, {  s,  s,  s }, { -s,  s,  s } }, /* +Z FRONT */
        { {  s, -s, -s }, { -s, -s, -s }, { -s,  s, -s }, {  s,  s, -s } }, /* -Z BACK */
    };
    static const float face_normals[6][3] = {
        { 1, 0, 0 }, { -1, 0, 0 }, { 0, 1, 0 }, { 0, -1, 0 }, { 0, 0, 1 }, { 0, 0, -1 }
    };
    static const int tile_col[6] = { 0, 2, 1, 2, 0, 1 };
    static const int tile_row[6] = { 1, 0, 1, 1, 0, 0 };
    static const float corner_uv[4][2] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };

    m3_vec3 positions[24];
    m3_vec3 normals[24];
    float colors[24 * 3];
    float uvs[24 * 2];
    uint32_t indices[36];
    for (int f = 0; f < 6; f++) {
        for (int c = 0; c < 4; c++) {
            int v = f * 4 + c;
            positions[v] = M3_VEC3(corner_sets[f][c][0], corner_sets[f][c][1], corner_sets[f][c][2]);
            normals[v] = M3_VEC3(face_normals[f][0], face_normals[f][1], face_normals[f][2]);
            colors[v * 3 + 0] = 1.0f;
            colors[v * 3 + 1] = 1.0f;
            colors[v * 3 + 2] = 1.0f;
            /* V=0 is the first texture row; flip the vertical corner so labels
             * read upright on the face. */
            uvs[v * 2 + 0] = ((float)tile_col[f] + corner_uv[c][0]) / (float)ATLAS_COLS;
            uvs[v * 2 + 1] = ((float)tile_row[f] + (1.0f - corner_uv[c][1])) / (float)ATLAS_ROWS;
        }
        int b = f * 4;
        int i = f * 6;
        indices[i + 0] = (uint32_t)(b + 0);
        indices[i + 1] = (uint32_t)(b + 1);
        indices[i + 2] = (uint32_t)(b + 2);
        indices[i + 3] = (uint32_t)(b + 0);
        indices[i + 4] = (uint32_t)(b + 2);
        indices[i + 5] = (uint32_t)(b + 3);
    }
    m3_mesh_desc desc = { 0 };
    desc.positions = positions;
    desc.normals = normals;
    desc.colors = colors;
    desc.uvs = uvs;
    desc.indices = indices;
    desc.vertex_count = 24;
    desc.index_count = 36;
    return m3_mesh_create_with_uvs(&desc);
}

void game_world_create(game_world_t* w) {
    if (!w) return;
    w->scene = m3_scene_create();
    w->baseplate_mesh = m3_mesh_plane(24.0f, 24.0f);
    w->baseplate_mat = m3_material_create(M3_VEC3(1.0f,1.0f,1.0f), M3_SHADING_FLAT);
    w->baseplate_texture = make_baseplate_texture();
    m3_material_set_texture(w->baseplate_mat, w->baseplate_texture);
    w->baseplate_node = m3_scene_add_node(w->scene, "baseplate");
    m3_node_set_drawable(w->baseplate_node, w->baseplate_mesh, w->baseplate_mat);
    m3_node_set_cast_shadows(w->baseplate_node, 0);
    m3_node_set_receive_shadows(w->baseplate_node, 1);

    w->player_mesh = make_labeled_cube_mesh(0.8f);
    w->player_mat = m3_material_create(M3_VEC3(1.0f,1.0f,1.0f), M3_SHADING_FLAT);
    w->player_texture = make_player_texture();
    m3_material_set_texture(w->player_mat, w->player_texture);
    w->player_node = m3_scene_add_node(w->scene, "player");
    m3_node_set_drawable(w->player_node, w->player_mesh, w->player_mat);
    m3_node_set_cast_shadows(w->player_node, 1);
    m3_node_set_receive_shadows(w->player_node, 1);

    /* colliders: two cubes + one ramp */
    w->collider_count = 3;
    /* cube 0 */
    w->colliders[0].type = GAME_COLLIDER_CUBE;
    w->colliders[0].position = M3_VEC3(4.0f, 0.4f, 3.0f);
    w->colliders[0].size = M3_VEC3(1.6f, 0.8f, 1.6f);
    w->collider_meshes[0] = m3_mesh_cube(1.0f);
    w->collider_mats[0] = m3_material_create(M3_VEC3(0.75f,0.75f,0.75f), M3_SHADING_FLAT);
    w->collider_nodes[0] = m3_scene_add_node(w->scene, "collider0");
    m3_node_set_position(w->collider_nodes[0], w->colliders[0].position);
    m3_node_set_scale(w->collider_nodes[0], M3_VEC3(1.6f,0.8f,1.6f));
    m3_node_set_drawable(w->collider_nodes[0], w->collider_meshes[0], w->collider_mats[0]);
    m3_node_set_cast_shadows(w->collider_nodes[0], 1);
    m3_node_set_receive_shadows(w->collider_nodes[0], 1);

    /* cube 1 */
    w->colliders[1].type = GAME_COLLIDER_CUBE;
    w->colliders[1].position = M3_VEC3(-3.0f, 0.4f, -2.0f);
    w->colliders[1].size = M3_VEC3(1.2f, 0.8f, 1.2f);
    w->collider_meshes[1] = m3_mesh_cube(1.0f);
    w->collider_mats[1] = m3_material_create(M3_VEC3(0.75f,0.75f,0.75f), M3_SHADING_FLAT);
    w->collider_nodes[1] = m3_scene_add_node(w->scene, "collider1");
    m3_node_set_position(w->collider_nodes[1], w->colliders[1].position);
    m3_node_set_scale(w->collider_nodes[1], M3_VEC3(1.2f,0.8f,1.2f));
    m3_node_set_drawable(w->collider_nodes[1], w->collider_meshes[1], w->collider_mats[1]);
    m3_node_set_cast_shadows(w->collider_nodes[1], 1);
    m3_node_set_receive_shadows(w->collider_nodes[1], 1);

    /* ramp */
    w->colliders[2].type = GAME_COLLIDER_RAMP;
    w->colliders[2].position = M3_VEC3(0.0f, 0.0f, 5.0f);
    w->colliders[2].size = M3_VEC3(4.0f, 1.2f, 4.0f);
    w->collider_meshes[2] = m3_mesh_cube(1.0f);
    w->collider_mats[2] = m3_material_create(M3_VEC3(0.65f,0.55f,0.4f), M3_SHADING_FLAT);
    w->collider_nodes[2] = m3_scene_add_node(w->scene, "collider2");
    m3_node_set_position(w->collider_nodes[2], M3_VEC3(0.0f, 0.6f, 5.0f));
    m3_node_set_scale(w->collider_nodes[2], M3_VEC3(4.0f, 1.2f, 4.0f));
    m3_node_set_drawable(w->collider_nodes[2], w->collider_meshes[2], w->collider_mats[2]);
    m3_node_set_cast_shadows(w->collider_nodes[2], 1);
    m3_node_set_receive_shadows(w->collider_nodes[2], 1);
}

void game_world_destroy(game_world_t* w) {
    if (!w) return;
    for (int i = 0; i < w->collider_count; i++) {
        if (w->collider_meshes[i]) m3_mesh_destroy(w->collider_meshes[i]);
        if (w->collider_mats[i]) m3_material_destroy(w->collider_mats[i]);
    }
    m3_material_destroy(w->player_mat);
    m3_texture_destroy(w->player_texture);
    m3_mesh_destroy(w->player_mesh);
    m3_material_destroy(w->baseplate_mat);
    m3_texture_destroy(w->baseplate_texture);
    m3_mesh_destroy(w->baseplate_mesh);
    m3_scene_destroy(w->scene);
    w->scene = 0;
}

void game_world_sync_player(game_world_t* w, const game_player_t* p) {
    if (!w || !w->player_node || !p) return;
    m3_node_set_position(w->player_node, p->position);
    m3_node_set_rotation_euler(w->player_node, 0.0f, p->yaw, 0.0f);
}
