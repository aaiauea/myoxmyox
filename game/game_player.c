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

void game_player_update(game_player_t* p, const game_input_t* in, float camera_yaw, float dt,
                        const game_collider_t* colliders, int collider_count) {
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
    float ground = p->radius;
    p->on_ground = 0;
    if (p->position.y < ground) {
        p->position.y = ground;
        if (p->velocity.y < 0.0f) p->velocity.y = 0.0f;
        p->on_ground = 1;
    }

    /* colliders */
    for (int ci = 0; ci < collider_count; ci++) {
        const game_collider_t* c = &colliders[ci];
        if (c->type == GAME_COLLIDER_CUBE) {
            float hx = c->size.x * 0.5f, hy = c->size.y * 0.5f, hz = c->size.z * 0.5f;
            float cx = c->position.x, cy = c->position.y, cz = c->position.z;
            float dx = p->position.x - cx;
            float dy = p->position.y - cy;
            float dz = p->position.z - cz;
            float qx = dx; if (qx < -hx) qx = -hx; if (qx > hx) qx = hx;
            float qy = dy; if (qy < -hy) qy = -hy; if (qy > hy) qy = hy;
            float qz = dz; if (qz < -hz) qz = -hz; if (qz > hz) qz = hz;
            float closestX = cx + qx, closestY = cy + qy, closestZ = cz + qz;
            float diffX = p->position.x - closestX;
            float diffY = p->position.y - closestY;
            float diffZ = p->position.z - closestZ;
            float dist = sqrtf(diffX*diffX + diffY*diffY + diffZ*diffZ);
            if (dist == 0.0f) { diffY = 1.0f; dist = 1.0f; }
            if (dist < p->radius) {
                float push = p->radius - dist;
                float nx = diffX / dist, ny = diffY / dist, nz = diffZ / dist;
                p->position.x += nx * push;
                p->position.y += ny * push;
                p->position.z += nz * push;
                float vdot = p->velocity.x * nx + p->velocity.y * ny + p->velocity.z * nz;
                if (vdot < 0.0f) {
                    p->velocity.x -= vdot * nx;
                    p->velocity.y -= vdot * ny;
                    p->velocity.z -= vdot * nz;
                }
                if (ny > 0.5f) p->on_ground = 1;
            }
        } else if (c->type == GAME_COLLIDER_RAMP) {
            float w = c->size.x, h = c->size.y, d = c->size.z;
            float minX = c->position.x - w * 0.5f;
            float maxX = c->position.x + w * 0.5f;
            float minZ = c->position.z - d * 0.5f;
            float maxZ = c->position.z + d * 0.5f;
            float baseY = c->position.y;
            float px = p->position.x;
            float pz = p->position.z;
            int insideX = (px >= minX && px <= maxX);
            int insideZ = (pz >= minZ && pz <= maxZ);
            if (insideX && insideZ) {
                float t = (px - minX) / w;
                if (t < 0.0f) t = 0.0f;
                if (t > 1.0f) t = 1.0f;
                float topY = baseY + t * h;
                float groundY = topY + p->radius;
                /* Sinking or resting on the slope: snap up. */
                if (p->position.y < groundY) {
                    p->position.y = groundY;
                    if (p->velocity.y < 0.0f) p->velocity.y = 0.0f;
                    p->on_ground = 1;
                } else if (p->velocity.y <= 0.0f &&
                           (p->position.y - groundY) <= 0.35f) {
                    p->position.y = groundY;
                    if (p->velocity.y < 0.0f) p->velocity.y = 0.0f;
                    p->on_ground = 1;
                }
            } else {
                /* Side collision: only when below the slope surface, so the
                   player can walk off the top without sticking. */
                float cx = px; if (cx < minX) cx = minX; if (cx > maxX) cx = maxX;
                float cz = pz; if (cz < minZ) cz = minZ; if (cz > maxZ) cz = maxZ;
                float dx = px - cx, dz = pz - cz;
                float dist = sqrtf(dx*dx + dz*dz);
                if (dist > 0.0f && dist < p->radius) {
                    float t = (cx - minX) / w;
                    if (t < 0.0f) t = 0.0f;
                    if (t > 1.0f) t = 1.0f;
                    float edgeHeight = baseY + t * h;
                    if ((p->position.y - p->radius) < edgeHeight - 1e-3f) {
                        float push = p->radius - dist;
                        float nx = dx / dist, nz = dz / dist;
                        p->position.x += nx * push;
                        p->position.z += nz * push;
                        float vdot = p->velocity.x * nx + p->velocity.z * nz;
                        if (vdot < 0.0f) {
                            p->velocity.x -= vdot * nx;
                            p->velocity.z -= vdot * nz;
                        }
                    }
                }
            }
        }
    }
}

void game_player_clamp(game_player_t* p, float half_x, float half_z) {
    if (!p) return;
    if (p->position.x > half_x) p->position.x = half_x;
    if (p->position.x < -half_x) p->position.x = -half_x;
    if (p->position.z > half_z) p->position.z = half_z;
    if (p->position.z < -half_z) p->position.z = -half_z;
}
