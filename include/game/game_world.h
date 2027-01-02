#ifndef GAME_WORLD_H
#define GAME_WORLD_H

#include "mini3/m3_scene.h"
#include "mini3/m3_geometry.h"
#include "mini3/m3_material.h"
#include "mini3/m3_math.h"
#include "game/game_player.h"

typedef struct {
    m3_scene* scene;
    m3_mesh* baseplate_mesh;
    m3_material* baseplate_mat;
    m3_texture* baseplate_texture;
    m3_node* baseplate_node;
    m3_mesh* player_mesh;
    m3_material* player_mat;
    m3_texture* player_texture;
    m3_node* player_node;
} game_world_t;

void game_world_create(game_world_t* w);
void game_world_destroy(game_world_t* w);
void game_world_sync_player(game_world_t* w, const game_player_t* p);

#endif /* GAME_WORLD_H */
