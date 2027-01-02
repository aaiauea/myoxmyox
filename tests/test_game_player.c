#include "test.h"
#include "game/game_player.h"
#include "mini3/m3_math.h"
#include <math.h>
#include <string.h>

static game_collider_t make_ramp(void) {
    game_collider_t c;
    c.type = GAME_COLLIDER_RAMP;
    c.position = M3_VEC3(0.0f, 0.0f, 5.0f);
    c.size = M3_VEC3(4.0f, 1.2f, 4.0f);
    return c;
}

static void step(game_player_t* p, game_collider_t* colliders, int count,
                float mx, float mz, float dt, int jump) {
    game_input_t in;
    memset(&in, 0, sizeof(in));
    in.move_x = mx;
    in.move_z = mz;
    if (jump) in.jump = 1;
    game_player_update(p, &in, 0.0f, dt, colliders, count);
}

static void settle(game_player_t* p, game_collider_t* ramp) {
    for (int i = 0; i < 5; i++) step(p, ramp, 1, 0.0f, 0.0f, 1.0f/60.0f, 0);
}

TEST(ramp_ascending) {
    game_player_t p;
    game_player_init(&p, M3_VEC3(-1.5f, 1.0f, 5.0f));
    p.on_ground = 1;
    game_collider_t ramp = make_ramp();
    settle(&p, &ramp);
    for (int i = 0; i < 20; i++) {
        step(&p, &ramp, 1, 1.0f, 0.0f, 1.0f/60.0f, 0);
    }
    CHECK(p.position.x > -0.5f);
    float t = (p.position.x + 2.0f) / 4.0f;
    if (t < 0) t = 0; if (t > 1) t = 1;
    CHECK_NEAR(p.position.y, 0.4f + 1.2f * t, 0.2f);
    CHECK(p.on_ground == 1);
}

TEST(ramp_descending) {
    game_player_t p;
    game_player_init(&p, M3_VEC3(1.5f, 1.0f, 5.0f));
    p.on_ground = 1;
    game_collider_t ramp = make_ramp();
    settle(&p, &ramp);
    for (int i = 0; i < 20; i++) {
        step(&p, &ramp, 1, -1.0f, 0.0f, 1.0f/60.0f, 0);
    }
    CHECK(p.position.x < 0.5f);
    float t = (p.position.x + 2.0f) / 4.0f;
    if (t < 0) t = 0; if (t > 1) t = 1;
    CHECK_NEAR(p.position.y, 0.4f + 1.2f * t, 0.2f);
    CHECK(p.on_ground == 1);
}

TEST(ramp_sideways) {
    game_player_t p;
    game_player_init(&p, M3_VEC3(0.0f, 1.0f, 5.0f));
    p.on_ground = 1;
    game_collider_t ramp = make_ramp();
    settle(&p, &ramp);
    float start_y = p.position.y;
    for (int i = 0; i < 20; i++) {
        step(&p, &ramp, 1, 0.0f, 1.0f, 1.0f/60.0f, 0);
    }
    CHECK(fabsf(p.position.y - start_y) < 0.2f);
    CHECK(p.on_ground == 1);
}

TEST(ramp_boundaries_no_snap) {
    game_player_t p;
    game_player_init(&p, M3_VEC3(0.0f, 0.5f, 2.0f)); /* off ramp */
    game_collider_t ramp = make_ramp();
    for (int i = 0; i < 20; i++) {
        step(&p, &ramp, 1, 0.0f, 0.0f, 1.0f/60.0f, 0);
    }
    CHECK_NEAR(p.position.y, 0.4f, 0.05f);
}

TEST(ramp_jump) {
    game_player_t p;
    game_player_init(&p, M3_VEC3(0.0f, 1.0f, 5.0f));
    p.on_ground = 1;
    game_collider_t ramp = make_ramp();
    settle(&p, &ramp);
    step(&p, &ramp, 1, 0.0f, 0.0f, 1.0f/60.0f, 1);
    CHECK(p.on_ground == 0);
    for (int i = 0; i < 60; i++) {
        step(&p, &ramp, 1, 0.0f, 0.0f, 1.0f/60.0f, 0);
    }
    CHECK(p.on_ground == 1);
}

TEST(cube_collision_preserved) {
    game_player_t p;
    game_player_init(&p, M3_VEC3(4.0f, 0.5f, 3.0f));
    p.on_ground = 1;
    game_collider_t c;
    c.type = GAME_COLLIDER_CUBE;
    c.position = M3_VEC3(4.0f, 0.4f, 3.0f);
    c.size = M3_VEC3(1.6f, 0.8f, 1.6f);
    p.position.x = 4.0f;
    p.position.z = 3.0f;
    p.position.y = 0.4f;
    step(&p, &c, 1, 0.0f, 0.0f, 1.0f/60.0f, 0);
    CHECK(p.position.y >= 0.39f);
}

TEST_MAIN(
    RUN(ramp_ascending),
    RUN(ramp_descending),
    RUN(ramp_sideways),
    RUN(ramp_boundaries_no_snap),
    RUN(ramp_jump),
    RUN(cube_collision_preserved)
);
