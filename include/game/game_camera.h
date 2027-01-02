#ifndef GAME_CAMERA_H
#define GAME_CAMERA_H

#include "mini3/m3_camera.h"
#include "mini3/m3_math.h"
#include "game/game_input.h"

typedef struct {
    m3_camera* cam;
    float yaw;
    float pitch;
    float distance;
    float target_height;
    float min_pitch;
    float max_pitch;
} game_camera_t;

void game_camera_init(game_camera_t* c, m3_camera* cam, float distance);
void game_camera_update(game_camera_t* c, m3_vec3 player_pos, const game_input_t* in, float dt);
float game_camera_yaw(const game_camera_t* c);

#endif /* GAME_CAMERA_H */
