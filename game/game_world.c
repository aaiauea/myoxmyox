#include "game/game_world.h"
#include <math.h>

void game_world_create(game_world_t* w) {
    if (!w) return;
    w->scene = m3_scene_create();
    w->baseplate_mesh = m3_mesh_plane(24.0f, 24.0f);
    w->baseplate_mat = m3_material_create(M3_VEC3(0.35f,0.45f,0.35f), M3_SHADING_FLAT);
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
    m3_mesh_destroy(w->baseplate_mesh);
    m3_scene_destroy(w->scene);
    w->scene = 0;
}

void game_world_sync_player(game_world_t* w, const game_player_t* p) {
    if (!w || !w->player_node || !p) return;
    m3_node_set_position(w->player_node, p->position);
    m3_node_set_rotation_euler(w->player_node, 0.0f, p->yaw, 0.0f);
}
