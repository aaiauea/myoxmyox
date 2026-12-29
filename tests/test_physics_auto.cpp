/* SPDX-License-Identifier: GPL-3.0-only */
/* test_physics_auto.cpp - automatic (runtime-driven) physics stepping.
 *
 * A game is driven through the same public runtime entry points the launcher
 * uses, but never calls physics_step() unless a test asks it to. The suite
 * verifies that
 *   - the runtime advances physics every frame with the frame's delta time,
 *   - gravity acts during normal gameplay,
 *   - transforms are synchronized before on_render() (verified by raycasting),
 *   - results are stable across 30/60/144/240 fps and jittered deltas,
 *   - pausing stops the simulation and leaves no simulation debt,
 *   - manual physics_step() still works and never double-steps,
 *   - pathological frame spikes are clamped and do not accumulate debt.
 */
#ifdef NDEBUG
#undef NDEBUG
#endif

#include "myx_runtime.h"
#include "myx_game_api.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

static int g_failures = 0;

#define CHECK(cond, name) do { \
    if (cond) { std::printf("ok   %s\n", name); } \
    else { std::printf("FAIL %s (%s:%d)\n", name, __FILE__, __LINE__); ++g_failures; } \
} while (0)

#define CHECK_NEAR(actual, expected, eps, name) do { \
    const double _a = (double)(actual), _e = (double)(expected); \
    if (std::fabs(_a - _e) <= (eps)) { std::printf("ok   %s\n", name); } \
    else { \
        std::printf("FAIL %s: got %.6f expected %.6f (eps %.6f) (%s:%d)\n", \
                    name, _a, _e, (double)(eps), __FILE__, __LINE__); \
        ++g_failures; \
    } \
} while (0)

namespace {

constexpr double kStep = 1.0 / 60.0;   /* default fixed physics timestep */

/* Availability of the automatic-stepping tail on older runtimes. */
bool has_auto_tail(const myx_game_api* api) {
    return api && api->struct_size >= offsetof(myx_game_api, get_delta_time) +
                                         sizeof(api->get_delta_time);
}

/* ---- the test "game" ---- */

struct AutoGame {
    const myx_game_api* api = nullptr;
    myx_world* world = nullptr;
    myx_node ball_node = nullptr;
    myx_body ball = nullptr;

    bool manual_step = false;   /* on_update calls physics_step() itself */
    int updates = 0;
    int renders = 0;
    int manual_calls = 0;

    double update_dt = -1.0;    /* dt handed to on_update */
    double seen_delta = -1.0;   /* api->get_delta_time() inside on_update */

    float render_ball_y = -1.0f;  /* body position read inside on_render */
    float render_hit_y = -1.0f;   /* raycast hit against the synced node */
    bool render_hit_ball = false;
};

void game_update(void* user, const myx_game_api* api, double dt) {
    AutoGame* g = static_cast<AutoGame*>(user);
    ++g->updates;
    g->update_dt = dt;
    g->seen_delta = api->get_delta_time ? (double)api->get_delta_time() : -1.0;
    if (g->manual_step && g->world) {
        api->physics_step(g->world, (float)dt);
        ++g->manual_calls;
    }
}

void game_render(void* user, const myx_game_api* api) {
    AutoGame* g = static_cast<AutoGame*>(user);
    ++g->renders;
    g->render_ball_y = -1.0f;
    g->render_hit_y = -1.0f;
    g->render_hit_ball = false;
    if (!g->ball || !g->world) return;

    float p[3] = {0.0f, 0.0f, 0.0f};
    api->body_get_position(g->ball, p);
    g->render_ball_y = p[1];

    /* The node's mesh is a unit cube, so if the runtime synchronized the node
     * from the body before this callback the ray hits its top face. */
    myx_ray ray;
    std::memset(&ray, 0, sizeof(ray));
    ray.struct_size = sizeof(ray);
    ray.origin[1] = 50.0f;
    ray.direction[1] = -1.0f;
    myx_raycast_hit hit;
    std::memset(&hit, 0, sizeof(hit));
    hit.struct_size = sizeof(hit);
    if (api->world_raycast(g->world, &ray, &hit) == 1) {
        g->render_hit_ball = (hit.object == g->ball_node);
        g->render_hit_y = hit.point[1];
    }
}

/* A runtime + world with (optionally) a static floor and a dynamic sphere. */
struct Fixture {
    myx_runtime* rt = nullptr;
    const myx_game_api* api = nullptr;
    myx_world* world = nullptr;
    AutoGame game;
    myx_game_entry_info entry;

    Fixture() {
        std::memset(&entry, 0, sizeof(entry));
        entry.struct_size = sizeof(entry);
        entry.entry_abi_version = MYX_ENTRY_ABI_VERSION;
        entry.game_id = "org.myoxmyox.test.physicsauto";
        entry.display_name = "physics auto test";
        entry.on_update = game_update;
        entry.on_render = game_render;
    }

    ~Fixture() { myx_runtime_destroy(rt); }

    bool setup(bool with_floor, float ball_y, bool with_ball = true) {
        rt = myx_runtime_create("/tmp/myx-auto-saves", "/tmp/myx-auto-chars");
        if (!rt) return false;
        myx_runtime_load_active_character(rt);
        api = myx_runtime_api(rt);
        if (!api) return false;
        world = api->world_create();
        if (!world) return false;
        api->camera_perspective(50.0f, 1.0f, 0.1f, 200.0f);
        api->camera_look_at(0.0f, 6.0f, 14.0f, 0.0f, 2.0f, 0.0f, 0.0f, 1.0f, 0.0f);

        game.api = api;
        game.world = world;

        if (with_floor) {
            myx_node floor_node = api->world_add_node(world, "floor");
            api->node_set_mesh(floor_node, api->mesh_box(20.0f, 1.0f, 20.0f));
            api->node_set_material(floor_node, api->material_create(0.35f, 0.5f, 0.35f, 1));
            /* box centred at y = -0.5 -> top face at y = 0 */
            api->node_set_transform(floor_node, 0.0f, -0.5f, 0.0f,
                                    0.0f, 0.0f, 0.0f, 1.0f, 1.0f, 1.0f, 1.0f);
            api->body_create_box(world, floor_node, 10.0f, 0.5f, 10.0f, 0.0f);
        }
        if (with_ball) {
            game.ball_node = api->world_add_node(world, "ball");
            api->node_set_mesh(game.ball_node, api->mesh_cube(1.0f));
            api->node_set_material(game.ball_node,
                                   api->material_create(0.9f, 0.45f, 0.2f, 1));
            game.ball = api->body_create_sphere(world, game.ball_node, 0.5f, 1.0f);
            if (!game.ball) return false;
            api->body_set_position(game.ball, 0.0f, ball_y, 0.0f);
        }
        return true;
    }

    void tick(double dt, int frames = 1) {
        for (int i = 0; i < frames; ++i)
            myx_runtime_tick(rt, &entry, &game, dt);
    }

    float ball_y() {
        float p[3] = {0.0f, 0.0f, 0.0f};
        if (game.ball) api->body_get_position(game.ball, p);
        return p[1];
    }

    float sim_time() { return api->physics_simulated_time(world); }
};

/* ---------------- automatic stepping and gravity ---------------- */

void test_auto_stepping_and_gravity() {
    Fixture f;
    CHECK(f.setup(true, 4.0f), "fixture created");
    if (!f.world) return;
    CHECK(has_auto_tail(f.api), "game api exposes the automatic-stepping tail");
    CHECK(f.api->physics_auto_step_enabled(f.world) == 1,
          "automatic stepping is enabled by default");
    CHECK_NEAR(f.sim_time(), 0.0f, 1e-9, "no simulation time before the first tick");

    const float start_y = f.ball_y();
    CHECK_NEAR(start_y, 4.0f, 1e-6, "sphere starts where it was placed");

    /* 90 frames at 1/60 without a single physics_step() call. */
    f.tick(kStep, 90);
    CHECK(f.game.updates == 90, "on_update ran once per frame");
    CHECK(f.game.manual_calls == 0, "the game never called physics_step");
    CHECK_NEAR(f.sim_time(), 1.5, 0.02, "runtime advanced physics for 1.5 s");
    CHECK(f.ball_y() < start_y - 3.0f, "gravity pulled the sphere down");
    CHECK_NEAR(f.ball_y(), 0.5f, 0.05,
               "sphere rests one radius above the floor (auto-stepped)");
}

/* ---------------- frame delta time ---------------- */

void test_delta_time_exposure() {
    Fixture f;
    CHECK(f.setup(false, 30.0f), "delta-time fixture created");
    if (!f.world) return;

    f.tick(1.0 / 30.0);
    CHECK_NEAR(f.game.update_dt, 1.0 / 30.0, 1e-12, "on_update receives the frame delta");
    CHECK_NEAR(f.game.seen_delta, 1.0 / 30.0, 1e-5, "get_delta_time matches on_update dt");
    CHECK_NEAR(f.api->get_delta_time(), 1.0 / 30.0, 1e-5,
               "get_delta_time is readable outside the callbacks");

    f.tick(0.0);
    CHECK_NEAR(f.game.update_dt, 0.0, 1e-12, "zero delta is delivered as zero");
    CHECK_NEAR(f.api->get_delta_time(), 0.0, 1e-6, "zero delta reported");

    f.tick(1.0 / 144.0);
    CHECK_NEAR(f.api->get_delta_time(), 1.0 / 144.0, 1e-5, "144 fps delta reported");

    /* Pathological spike: clamped to 0.25 s for the game and the physics. */
    f.tick(5.0);
    CHECK_NEAR(f.game.update_dt, 0.25, 1e-12, "frame spike clamped before on_update");
    CHECK_NEAR(f.api->get_delta_time(), 0.25, 1e-6, "frame spike clamped for get_delta_time");

    /* Negative / NaN deltas cannot travel back in time. */
    f.tick(-1.0);
    CHECK_NEAR(f.api->get_delta_time(), 0.0, 1e-6, "negative delta is treated as zero");
    f.tick(std::nan(""));
    CHECK_NEAR(f.api->get_delta_time(), 0.0, 1e-6, "NaN delta is treated as zero");
}

/* ---------------- transforms are synchronized before rendering ---------------- */

void test_render_sees_updated_transforms() {
    Fixture f;
    CHECK(f.setup(true, 6.0f), "render-sync fixture created");
    if (!f.world) return;

    bool consistent = true;
    bool moved = false;
    for (int i = 0; i < 30; ++i) {
        f.tick(kStep);
        if (!f.game.render_hit_ball) { consistent = false; break; }
        /* The node's cube top sits at body_y + 0.5; a stale (pre-physics) node
         * would report the starting height instead. */
        if (std::fabs((double)f.game.render_hit_y -
                      ((double)f.game.render_ball_y + 0.5)) > 1e-3)
            consistent = false;
        if (f.game.render_ball_y < 5.9f) moved = true;
    }
    CHECK(moved, "physics moved the body while rendering");
    CHECK(consistent, "on_render saw the node synchronized from the body");
    CHECK(f.game.render_ball_y < 5.5f, "rendered transform tracks the falling body");
}

/* ---------------- frame-rate independence ---------------- */

float free_fall_after_one_second(float dt, int frames, bool set_fixed) {
    Fixture f;
    if (!f.setup(false, 100.0f)) return -1.0f;
    if (set_fixed) f.api->physics_set_fixed_timestep(f.world, 1.0f / 120.0f, 8);
    f.game.manual_step = false;
    for (int i = 0; i < frames; ++i) f.tick(dt);
    return f.ball_y();
}

void test_frame_rate_stability() {
    const float y30 = free_fall_after_one_second(1.0 / 30.0, 30, false);
    const float y60 = free_fall_after_one_second(1.0 / 60.0, 60, false);
    const float y144 = free_fall_after_one_second(1.0 / 144.0, 144, false);
    const float y240 = free_fall_after_one_second(1.0 / 240.0, 240, false);

    /* Jittered deltas: irregular frame times totalling one second. */
    float yjitter = -1.0f;
    float sim_jitter = -1.0f;
    {
        Fixture f;
        if (f.setup(false, 100.0f)) {
            static const double pattern[] = {1.0 / 50.0, 1.0 / 120.0, 1.0 / 40.0,
                                             1.0 / 90.0, 1.0 / 70.0, 1.0 / 55.0};
            double total = 0.0;
            int i = 0;
            while (total < 1.0 - 1e-9) {
                double dt = pattern[i++ % 6];
                if (total + dt > 1.0) dt = 1.0 - total;
                f.tick(dt);
                total += dt;
            }
            yjitter = f.ball_y();
            sim_jitter = f.sim_time();
        }
    }

    const float ys[4] = {y30, y60, y144, y240};
    float lo = ys[0], hi = ys[0];
    for (float y : ys) { if (y < lo) lo = y; if (y > hi) hi = y; }
    CHECK(hi - lo < 0.02f, "30/60/144/240 fps agree within 2 cm");
    /* A jittered frame consumes the same fixed substeps; at most one substep of
     * motion can differ because the accumulator keeps its remainder. */
    CHECK_NEAR(sim_jitter, 1.0, kStep + 1e-3,
               "jittered frame deltas consume the expected simulation time");
    CHECK(std::fabs(yjitter - y60) < 0.2f,
          "jittered frame deltas agree with the fixed frame rates");

    /* Semi-implicit Euler drops g*(t^2/2 + t*dt/2) for n equal substeps. */
    const double expected = 100.0 - 9.81 * (0.5 + (1.0 / 60.0) / 2.0);
    CHECK_NEAR(y60, expected, 0.02, "free fall matches the fixed-substep solution");

    const float yfast = free_fall_after_one_second(1.0 / 60.0, 60, true);
    const double expected_fast = 100.0 - 9.81 * (0.5 + (1.0 / 120.0) / 2.0);
    CHECK_NEAR(yfast, expected_fast, 0.02,
               "automatic stepping honours a custom fixed timestep");
}

/* ---------------- pause / resume ---------------- */

void test_pause_stops_simulation() {
    Fixture f;
    CHECK(f.setup(true, 8.0f), "pause fixture created");
    if (!f.world) return;

    f.tick(kStep, 30);
    const float y_before = f.ball_y();
    const float sim_before = f.sim_time();
    const int updates_before = f.game.updates;
    CHECK(sim_before > 0.4f, "physics advanced before the pause");

    myx_runtime_pause(f.rt);
    CHECK(myx_runtime_state(f.rt) == MYX_RT_PAUSED, "runtime paused");
    f.tick(kStep, 120);
    CHECK(f.game.updates == updates_before, "paused ticks do not update the game");
    CHECK_NEAR(f.ball_y(), y_before, 1e-6, "paused physics does not move the body");
    CHECK_NEAR(f.sim_time(), sim_before, 1e-6, "paused physics does not advance");
    CHECK_NEAR(f.api->get_delta_time(), 0.0, 1e-6, "paused frame delta is zero");

    myx_runtime_resume(f.rt);
    CHECK(myx_runtime_state(f.rt) == MYX_RT_RUNNING, "runtime resumed");
    CHECK_NEAR(f.api->get_delta_time(), 0.0, 1e-6, "resume starts with a zero delta");

    f.tick(kStep);
    const float sim_after = f.sim_time();
    CHECK_NEAR(sim_after - sim_before, kStep, 0.005,
               "one frame after resume advances exactly one frame (no debt)");
    CHECK(std::fabs(f.ball_y() - y_before) < 0.2f,
          "resume does not fast-forward the paused interval");
}

/* ---------------- manual stepping and no double stepping ---------------- */

struct RunResult {
    float sim_time = -1.0f;
    float ball_y = -1.0f;
    int steps_returned = 0;
};

RunResult run_scenario(bool manual, bool auto_step, int frames, double dt) {
    RunResult r;
    Fixture f;
    if (!f.setup(true, 6.0f)) return r;
    f.game.manual_step = manual;
    if (!auto_step) f.api->physics_set_auto_step(f.world, 0);
    for (int i = 0; i < frames; ++i) f.tick(dt);
    r.sim_time = f.sim_time();
    r.ball_y = f.ball_y();
    return r;
}

void test_manual_stepping_and_no_double_step() {
    const int frames = 60;
    const RunResult auto_only = run_scenario(false, true, frames, kStep);
    const RunResult manual_only = run_scenario(true, false, frames, kStep);
    const RunResult both = run_scenario(true, true, frames, kStep);
    const RunResult disabled = run_scenario(false, false, frames, kStep);

    CHECK_NEAR(auto_only.sim_time, 1.0, 0.02, "automatic stepping simulates 1 s");
    CHECK_NEAR(manual_only.sim_time, 1.0, 0.02, "manual stepping simulates 1 s");
    CHECK_NEAR(both.sim_time, 1.0, 0.02,
               "manual + automatic stepping does not double-step");
    CHECK_NEAR(both.sim_time, auto_only.sim_time, 0.02,
               "manual stepping produces the same timing as automatic");
    CHECK_NEAR(both.ball_y, auto_only.ball_y, 1e-3,
               "manual stepping produces the same motion as automatic");

    CHECK_NEAR(disabled.sim_time, 0.0, 1e-6,
               "disabling automatic stepping without manual calls freezes physics");
    CHECK_NEAR(disabled.ball_y, 6.0, 1e-6, "frozen world does not move");

    /* The API still reports and honours the switch. */
    Fixture f;
    if (f.setup(false, 3.0f)) {
        CHECK(f.api->physics_auto_step_enabled(f.world) == 1, "auto stepping on by default");
        f.api->physics_set_auto_step(f.world, 0);
        CHECK(f.api->physics_auto_step_enabled(f.world) == 0, "auto stepping can be disabled");
        f.api->physics_set_auto_step(f.world, 1);
        CHECK(f.api->physics_auto_step_enabled(f.world) == 1, "auto stepping can be re-enabled");

        /* Manual stepping still returns the substep count a game expects. */
        const int steps = f.api->physics_step(f.world, 1.0f / 30.0f);
        CHECK(steps == 2, "manual physics_step still runs 2 substeps for a 1/30 frame");
        CHECK_NEAR(f.sim_time(), 2.0 * kStep, 1e-4,
                   "manual physics_step advanced exactly its own substeps");
    }
}

/* ---------------- frame spikes and simulation debt ---------------- */

void test_spike_clamping() {
    Fixture f;
    CHECK(f.setup(false, 40.0f), "spike fixture created");
    if (!f.world) return;

    f.tick(30.0); /* absurd stall: clamped to 0.25 s, then capped at 8 substeps */
    CHECK(f.sim_time() <= 8.0f * (float)kStep + 1e-3f,
          "substep cap bounds the catch-up work of a stalled frame");
    CHECK_NEAR(f.sim_time(), 8.0 * kStep, 1e-3,
               "a stalled frame advances at most the clamped 0.25 s (capped)");

    const float sim_after_spike = f.sim_time();
    f.tick(kStep, 10);
    CHECK_NEAR(f.sim_time() - sim_after_spike, 10.0 * kStep, 0.02,
               "no simulation debt is carried into later frames");
    CHECK(std::isfinite(f.ball_y()) && f.ball_y() > 30.0f,
          "body stays sane after the spike");
}

/* ---------------- diagnostics ---------------- */

void test_diagnostics_mention_auto_stepping() {
    myx_runtime* rt = myx_runtime_create("/tmp/myx-auto-saves", "/tmp/myx-auto-chars");
    CHECK(rt != nullptr, "runtime created for diagnostics");
    if (!rt) return;
    char* diag = myx_runtime_diagnostics(rt);
    CHECK(diag != nullptr && std::strstr(diag, "automatic per frame") != nullptr,
          "diagnostics report automatic physics stepping");
    free(diag);
    myx_runtime_destroy(rt);
}

} /* namespace */

int main() {
    test_auto_stepping_and_gravity();
    test_delta_time_exposure();
    test_render_sees_updated_transforms();
    test_frame_rate_stability();
    test_pause_stops_simulation();
    test_manual_stepping_and_no_double_step();
    test_spike_clamping();
    test_diagnostics_mention_auto_stepping();

    if (g_failures == 0) {
        std::printf("physics_auto: all checks passed\n");
        return 0;
    }
    std::printf("physics_auto: %d check(s) failed\n", g_failures);
    return 1;
}
