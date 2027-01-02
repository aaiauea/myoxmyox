#ifndef GAME_PLAYER_H
#define GAME_PLAYER_H

#include "mini3/m3_math.h"
#include "game/game_input.h"

typedef enum { GAME_COLLIDER_CUBE = 0, GAME_COLLIDER_RAMP = 1 } game_collider_type_t;
typedef struct { int type; m3_vec3 position; m3_vec3 size; } game_collider_t;

typedef struct {
    m3_vec3 position;
    m3_vec3 velocity;
    int     on_ground;
    float   yaw;          /* facing angle, radians */
    float   radius;
    float   height;
    /* tuning */
    float   move_speed;
    float   jump_speed;
    float   gravity;
} game_player_t;

void game_player_init(game_player_t* p, m3_vec3 start);
/* Advance physics + movement by dt seconds using input. camera_yaw is the
 * current camera yaw so movement is camera-relative. */
void game_player_update(game_player_t* p, const game_input_t* in, float camera_yaw, float dt,
                        const game_collider_t* colliders, int collider_count);
/* Keep the player inside an axis-aligned region (baseplate bounds). */
void game_player_clamp(game_player_t* p, float half_x, float half_z);

#endif /* GAME_PLAYER_H */
