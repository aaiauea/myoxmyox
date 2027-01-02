#include "game/game_player.h"
#include <math.h>

void game_player_init(game_player_t* p, m3_vec3 start) {
    p->position = start;
    p->velocity = M3_VEC3(0,0,0);
    p->on_ground = 0;
    p->yaw = 0.0f;
    p->radius = 0.4f;
    p->height = 1.0f;
    p->move_speed = 4.0f;
    p->jump_speed = 6.0f;
    p->gravity = -18.0f;
}

void game_player_update(game_player_t* p, const game_input_t* in, float camera_yaw, float dt) {
    if (!p || !in) return;
    if (dt <= 0.0f) return;

    /* movement direction in world space, relative to camera yaw */
    float mx = in->move_x;
    float mz = in->move_z;
    float len = sqrtf(mx*mx + mz*mz);
    if (len > 1.0f) { mx /= len; mz /= len; len = 1.0f; }

    /* The camera sits behind the player at +dist*(sin yaw, cos yaw), so the
       screen-forward direction is the opposite: -(sin yaw, cos yaw). */
    float cy = cosf(camera_yaw);
    float sy = sinf(camera_yaw);
    float wx = mx * cy - mz * sy;
    float wz = -mx * sy - mz * cy;

    /* horizontal velocity toward target */
    p->velocity.x = wx * p->move_speed * len;
    p->velocity.z = wz * p->move_speed * len;

    /* Facing follows the current horizontal velocity, with a smooth turn.
       When the player is not moving, the last heading is kept. */
    float speed_xz = sqrtf(p->velocity.x * p->velocity.x + p->velocity.z * p->velocity.z);
    if (speed_xz > 0.05f) {
        float target_yaw = atan2f(p->velocity.x, p->velocity.z);
        float diff = target_yaw - p->yaw;
        while (diff > M3_PI) diff -= 2.0f * M3_PI;
        while (diff < -M3_PI) diff += 2.0f * M3_PI;
        p->yaw += diff * (1.0f - expf(-12.0f * dt));
    }

    /* jump */
    if (in->jump && p->on_ground) {
        p->velocity.y = p->jump_speed;
        p->on_ground = 0;
    }

    /* gravity */
    p->velocity.y += p->gravity * dt;

    /* integrate */
    p->position.x += p->velocity.x * dt;
    p->position.y += p->velocity.y * dt;
    p->position.z += p->velocity.z * dt;

    /* ground collision */
    float ground = p->height * 0.5f;
    if (p->position.y < ground) {
        p->position.y = ground;
        if (p->velocity.y < 0.0f) p->velocity.y = 0.0f;
        p->on_ground = 1;
    } else {
        p->on_ground = 0;
    }
}

void game_player_clamp(game_player_t* p, float half_x, float half_z) {
    if (!p) return;
    if (p->position.x > half_x) p->position.x = half_x;
    if (p->position.x < -half_x) p->position.x = -half_x;
    if (p->position.z > half_z) p->position.z = half_z;
    if (p->position.z < -half_z) p->position.z = -half_z;
}
