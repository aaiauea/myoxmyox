#include "game/game_camera.h"
#include <math.h>

void game_camera_init(game_camera_t* c, m3_camera* cam, float distance) {
    c->cam = cam;
    c->yaw = 0.0f;
    c->pitch = 0.35f;
    c->distance = distance;
    c->target_height = 0.6f;
    c->min_pitch = -0.6f;
    c->max_pitch = 1.2f;
}

void game_camera_update(game_camera_t* c, m3_vec3 player_pos, const game_input_t* in, float dt) {
    (void)dt;
    if (!c || !c->cam) return;
    if (in) {
        c->yaw += in->look_dx;
        c->pitch += in->look_dy;
        if (c->pitch < c->min_pitch) c->pitch = c->min_pitch;
        if (c->pitch > c->max_pitch) c->pitch = c->max_pitch;
    }
    m3_vec3 target = M3_VEC3(player_pos.x, player_pos.y + c->target_height, player_pos.z);
    float cp = cosf(c->pitch);
    float sp = sinf(c->pitch);
    m3_vec3 eye = M3_VEC3(
        target.x + c->distance * cp * sinf(c->yaw),
        target.y + c->distance * sp,
        target.z + c->distance * cp * cosf(c->yaw)
    );
    m3_camera_look_at(c->cam, eye, target, M3_VEC3(0.0f,1.0f,0.0f));
}

float game_camera_yaw(const game_camera_t* c) {
    return c ? c->yaw : 0.0f;
}
