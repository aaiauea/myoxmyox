#include "game/game_world.h"
#include <math.h>

/* Procedural checkerboard for the baseplate: RGB8, 64x64, 8x8 cells. */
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

void game_world_create(game_world_t* w) {
    if (!w) return;
    w->scene = m3_scene_create();
    w->baseplate_mesh = m3_mesh_plane(24.0f, 24.0f);
    w->baseplate_mat = m3_material_create(M3_VEC3(1.0f,1.0f,1.0f), M3_SHADING_FLAT);
    w->baseplate_texture = make_baseplate_texture();
    m3_material_set_texture(w->baseplate_mat, w->baseplate_texture);
    w->baseplate_node = m3_scene_add_node(w->scene, "baseplate");
    m3_node_set_drawable(w->baseplate_node, w->baseplate_mesh, w->baseplate_mat);

    w->player_mesh = m3_mesh_cube(0.8f);
    w->player_mat = m3_material_create(M3_VEC3(0.85f,0.55f,0.45f), M3_SHADING_FLAT);
    w->player_node = m3_scene_add_node(w->scene, "player");
    m3_node_set_drawable(w->player_node, w->player_mesh, w->player_mat);
}

void game_world_destroy(game_world_t* w) {
    if (!w) return;
    m3_material_destroy(w->player_mat);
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
