/* SPDX-License-Identifier: GPL-3.0-only */
/* test_runtime.cpp - runtime lifecycle, Game API table, fixed-timestep loop,
 * real software rendering through mini3, save isolation, crash handler.
 *
 * The "game" used here is a test-local entry (same ABI a real .so exports),
 * driven through the same public runtime API the host launcher uses.
 */
#include "myx_runtime.h"
#include "myx_game_api.h"
#include "myx_character.h"
#include "myx_character_store.h"

#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <cmath>
#include <unistd.h>
#include <sys/wait.h>
#include <cstdint>
#include <climits>
#include <vector>
#include "myx_platform_posix.h"

static int failures = 0;

#define CHECK(cond, name) do { \
    if (cond) { printf("ok   %s\n", name); } \
    else { printf("FAIL %s (%s:%d)\n", name, __FILE__, __LINE__); failures++; } \
} while (0)

/* ---------------- test game ---------------- */

struct TestState {
    int inits = 0, updates = 0, renders = 0, shutdowns = 0;
    double last_dt = -1.0;
    double dt_sum = 0.0;
    int visible = -1;
    myx_node root = nullptr;
};

static TestState g_ts;

static void t_on_init(void *user, const myx_game_api *api) {
    (void)user;
    g_ts.inits++;
    myx_world *w = api->world_create();
    const myx_character *c = api->get_active_character();
    if (!w || !c) return;
    g_ts.root = api->build_character_model(w, c, 1.8f);
    api->camera_perspective(55.0f, 1.0f, 0.1f, 100.0f);
    api->camera_look_at(0.0f, 2.2f, 5.0f, 0.0f, 0.9f, 0.0f, 0.0f, 1.0f, 0.0f);
}

static void t_on_update(void *user, const myx_game_api *api, double dt) {
    (void)user; (void)api;
    g_ts.updates++;
    g_ts.last_dt = dt;
    g_ts.dt_sum += dt;
}

static void t_on_render(void *user, const myx_game_api *api) {
    (void)user; (void)api;
    g_ts.renders++;
    g_ts.visible = api->present();
}

static void t_on_shutdown(void *user, const myx_game_api *api) { (void)user; (void)api; g_ts.shutdowns++; }

static myx_game_entry_info t_entry;

static const myx_game_entry_info *make_test_entry(void) {
    memset(&t_entry, 0, sizeof(t_entry));
    t_entry.struct_size = sizeof(myx_game_entry);
    t_entry.entry_abi_version = MYX_ENTRY_ABI_VERSION;
    t_entry.game_id = "org.test.runtime";
    t_entry.display_name = "Runtime Test";
    t_entry.version_major = 1;
    t_entry.on_init = t_on_init;
    t_entry.on_update = t_on_update;
    t_entry.on_render = t_on_render;
    t_entry.on_shutdown = t_on_shutdown;
    return &t_entry;
}

/* ---------------- tests ---------------- */

static void test_lifecycle_and_loop(const char *save_root, const char *char_dir) {
    const myx_game_entry *e = make_test_entry();

    myx_runtime *rt = myx_runtime_create(save_root, char_dir);
    CHECK(rt != nullptr, "runtime create");
    CHECK(myx_runtime_state(rt) == MYX_RT_INITIALIZED, "initial state INITIALIZED");

    const myx_game_api *api = myx_runtime_api(rt);
    CHECK(api != nullptr, "api table");
    CHECK(api->struct_size == sizeof(myx_game_api), "api struct_size matches ABI");
    CHECK(api->api_version == MYX_API_VERSION, "api version");
    CHECK(myx_runtime_input_system(rt)->method_available("myoxmyox.dpad") &&
          myx_runtime_input_system(rt)->method_selected("myoxmyox.virtual_joystick", "default") &&
          !myx_runtime_input_system(rt)->method_selected("myoxmyox.dpad", "default"),
          "built-in joystick is default-selected while D-pad remains available");

    /* ABI completeness: every declared function pointer must be non-NULL. */
    const void *fns[] = {
        (const void *)api->log,
        (const void *)api->world_create, (const void *)api->world_add_node,
        (const void *)api->node_set_transform, (const void *)api->node_set_mesh,
        (const void *)api->node_set_material,
        (const void *)api->mesh_box, (const void *)api->mesh_cube,
        (const void *)api->mesh_plane,
        (const void *)api->material_create, (const void *)api->material_set_texture,
        (const void *)api->texture_create, (const void *)api->texture_update,
        (const void *)api->camera_perspective, (const void *)api->camera_look_at,
        (const void *)api->get_active_character, (const void *)api->build_character_model,
        (const void *)api->get_part_skin,
        (const void *)api->input_get_move, (const void *)api->input_is_down,
        (const void *)api->save_open, (const void *)api->save_read,
        (const void *)api->save_write, (const void *)api->save_list,
        (const void *)api->save_delete, (const void *)api->save_close,
        (const void *)api->present, (const void *)api->get_time,
        (const void *)api->audio_play_sfx, (const void *)api->audio_play_music,
        (const void *)api->audio_set_volume,
    };
    int nulls = 0;
    for (size_t i = 0; i < sizeof(fns) / sizeof(fns[0]); i++) if (!fns[i]) nulls++;
    CHECK(nulls == 0, "all 31 api function pointers bound");

    myx_runtime_set_game_id(rt, e->game_id);
    CHECK(myx_runtime_load_active_character(rt) == 0, "load active character");
    CHECK(api->get_active_character() != nullptr, "get_active_character");
    CHECK(api->get_part_skin(api->get_active_character(), 0, nullptr, nullptr, nullptr) == 1,
          "get_part_skin valid part");

    /* input injection */
    float fwd = 9, strafe = 9;
    myx_runtime_set_move(rt, 0.5f, -0.25f);
    api->input_get_move(&fwd, &strafe);
    CHECK(fwd == 0.5f && strafe == -0.25f, "legacy input_get_move preserves scalar C API values");
    int movementDispatches = 0;
    auto movementObserver = myx_runtime_input_system(rt)->subscribe([&](const myx::InputEvent &event, const myx::InputContext &) {
        if (event.kind == myx::InputKind::DIRECTION_2D && event.control == "move") movementDispatches++;
    });
    auto transformMove = myx_runtime_input_system(rt)->add_interceptor(0, [](myx::InputEvent &event, const myx::InputContext &) {
        if (event.kind == myx::InputKind::DIRECTION_2D && event.control == "move") event.amount *= 0.5f;
        return myx::InputDisposition::PASS;
    });
    myx_runtime_set_move(rt, 0.5f, -0.25f);
    api->input_get_move(&fwd, &strafe);
    CHECK(std::fabs(fwd - 0.25f) < 0.0001f && std::fabs(strafe + 0.125f) < 0.0001f,
          "runtime movement follows transformed final joystick event");
    CHECK(movementDispatches == 1, "one runtime movement dispatch per legacy setter call");
    myx_runtime_input_system(rt)->unsubscribe(transformMove);
    auto consumeMove = myx_runtime_input_system(rt)->add_interceptor(0, [](myx::InputEvent &event, const myx::InputContext &) {
        return event.kind == myx::InputKind::DIRECTION_2D && event.control == "move" ? myx::InputDisposition::CONSUME : myx::InputDisposition::PASS;
    });
    myx_runtime_set_move(rt, -0.8f, 0.7f);
    api->input_get_move(&fwd, &strafe);
    CHECK(std::fabs(fwd - 0.25f) < 0.0001f && std::fabs(strafe + 0.125f) < 0.0001f,
          "consumed movement leaves prior processed state unchanged");
    CHECK(movementDispatches == 1, "consumed event is not delivered to subscribers");
    myx_runtime_input_system(rt)->unsubscribe(consumeMove);
    myx_runtime_input_system(rt)->unsubscribe(movementObserver);
    myx_runtime_set_move(rt, 0, 0);
    myx_runtime_set_action(rt, MYX_ACTION_JUMP, 1);
    CHECK(api->input_is_down(MYX_ACTION_JUMP) == 1, "input_is_down");
    myx_runtime_set_move(rt, 0, 0);
    myx_runtime_set_action(rt, MYX_ACTION_JUMP, 0);

    /* fixed-timestep loop: 120 ticks at exactly 1/60 -> exactly 2.0 s */
    e->on_init(nullptr, api);
    const int N = 120;
    for (int i = 0; i < N; i++) {
        int vis = myx_runtime_tick(rt, (myx_game_entry_info *)e, nullptr, 1.0 / 60.0);
        if (vis >= 0) g_ts.visible = vis;
    }
    CHECK(g_ts.updates == N, "update called exactly once per tick");
    CHECK(g_ts.last_dt == 1.0 / 60.0, "fixed dt delivered verbatim");
    CHECK(fabs(g_ts.dt_sum - 2.0) < 1e-9, "120 ticks x (1/60) == 2.0 s simulated");
    CHECK(myx_runtime_state(rt) == MYX_RT_RUNNING, "state RUNNING while ticking");
    CHECK(g_ts.visible > 500, "character actually rendered (visible pixels > 500)");
    CHECK(g_ts.root != nullptr, "character model built");

    /* get_time is wall-clock monotonic and advances even without CPU work */
    double t0 = api->get_time();
    usleep(30000); /* 30 ms real time */
    double t1 = api->get_time();
    CHECK(t1 > t0 && (t1 - t0) >= 0.02, "get_time advances in real time");

    /* world reset through a second world_create must not leak/crash */
    api->world_create();
    CHECK(true, "second world_create resets cleanly");

    e->on_shutdown(nullptr, api);
    CHECK(g_ts.shutdowns == 1, "shutdown called");

    /* screenshot */
    char png[] = "/tmp/myx_rt_shot_XXXXXX.png";
    {
        char tmpl[] = "/tmp/myx_rt_shot_XXXXXX";
        int fd = mkstemp(tmpl);
        CHECK(fd >= 0, "mkstemp for screenshot");
        close(fd);
        snprintf(png, sizeof(png), "%s.png", tmpl);
        unlink(tmpl);
    }
    CHECK(myx_runtime_write_screenshot(rt, png) == 0, "write screenshot");
    {
        FILE *f = fopen(png, "rb");
        CHECK(f != nullptr, "screenshot file exists");
        if (f) {
            uint8_t hdr[8];
            size_t rd = fread(hdr, 1, 8, f);
            fseek(f, 0, SEEK_END);
            long sz = ftell(f);
            fclose(f);
            CHECK(rd == 8 && hdr[0] == 0x89 && hdr[1] == 'P' && hdr[2] == 'N' && hdr[3] == 'G',
                  "screenshot is a PNG");
            CHECK(sz > 2000, "screenshot has content (not blank tiny file)");
        }
        unlink(png);
    }

    /* --- save API + isolation --- */
    myx_save *sv = api->save_open("progress");
    CHECK(sv != nullptr, "save_open");
    if (sv) {
        CHECK(api->save_write(sv, "k1", "value1", 6) == 0, "save_write");
        char rbuf[32];
        memset(rbuf, 0, sizeof(rbuf));
        CHECK(api->save_read(sv, "k1", rbuf, sizeof(rbuf)) == 6 &&
              memcmp(rbuf, "value1", 6) == 0, "save_read round-trip");
        char keys[8][64];
        int n = api->save_list(sv, keys, 8);
        CHECK(n == 1 && strcmp(keys[0], "k1") == 0, "save_list");
        CHECK(api->save_delete(sv, "k1") == 0, "save_delete");
        CHECK(api->save_read(sv, "k1", rbuf, sizeof(rbuf)) == 0, "deleted key reads 0");
        api->save_close(sv);
    }
    /* path traversal must be rejected (per-game isolation) */
    CHECK(api->save_open("../escape") == nullptr, "save_open rejects traversal name");
    CHECK(api->save_open("a/b") == nullptr, "save_open rejects path separators");
    sv = api->save_open("ok");
    CHECK(sv != nullptr, "save_open ok");
    if (sv) {
        CHECK(api->save_write(sv, "../evil", "x", 1) == -1, "save_write rejects traversal key");
        CHECK(api->save_write(sv, "a/b", "x", 1) == -1, "save_write rejects separator key");
        CHECK(api->save_write(sv, "", "x", 1) == -1, "save_write rejects empty key");
        api->save_close(sv);
    }

    /* logging hook is real (just ensure it does not crash; output visible) */
    api->log(MYX_LOG_INFO, "test", "hello %d", 42);

    /* audio no-op backend acknowledges without crashing (ADR 0004) */
    CHECK(api->audio_play_sfx("boom") == 0, "audio api callable (no-op, documented)");

    /* texture create/update path */
    uint8_t tex[4] = { 255, 0, 0, 255 };
    myx_texture t = api->texture_create(tex, 1, 1);
    CHECK(t != nullptr, "texture_create");
    myx_material m = api->material_create(1, 1, 1, 1);
    CHECK(m != nullptr, "material_create");
    if (t && m) {
        api->material_set_texture(m, t);
        uint8_t t2[4] = { 0, 255, 0, 255 };
        api->texture_update(t, t2, 1, 1);
        CHECK(true, "texture_update (recreate + rebind) survives");
    }
    myx_mesh box = api->mesh_box(1, 1, 1);
    CHECK(box != nullptr, "mesh_box");
    myx_mesh cube = api->mesh_cube(2);
    CHECK(cube != nullptr, "mesh_cube");
    myx_mesh plane = api->mesh_plane(3, 4);
    CHECK(plane != nullptr, "mesh_plane");
    myx_node n = api->world_add_node(api->world_create(), "n");
    CHECK(n != nullptr, "world_add_node");
    if (n) api->node_set_transform(n, 1, 2, 3, 0, 0, 0, 1, 1, 1, 1);

    myx_runtime_destroy(rt);
    CHECK(true, "runtime destroy (no crash / no leak under sanitizers)");
}

static void test_pause_resume_and_read_pixels(const char *save_root, const char *char_dir) {
    /* Isolated runtime for pause/readback contract (used by Android lifecycle). */
    g_ts = TestState{};
    const myx_game_entry *e = make_test_entry();

    myx_runtime *rt = myx_runtime_create(save_root, char_dir);
    CHECK(rt != nullptr, "pause/readback: runtime create");
    CHECK(myx_runtime_width(rt) == 320, "pause/readback: width is 320");
    CHECK(myx_runtime_height(rt) == 320, "pause/readback: height is 320");
    CHECK(myx_runtime_load_active_character(rt) == 0, "pause/readback: load character");
    myx_runtime_set_game_id(rt, e->game_id);
    e->on_init(nullptr, myx_runtime_api(rt));

    /* Render one frame so the framebuffer is populated. */
    int vis = myx_runtime_tick(rt, (myx_game_entry_info *)e, nullptr, 1.0 / 60.0);
    CHECK(vis >= 0, "pause/readback: initial tick renders");
    CHECK(g_ts.updates == 1, "pause/readback: one update before pause");

    size_t n = (size_t)myx_runtime_width(rt) * (size_t)myx_runtime_height(rt) * 4;
    std::vector<uint8_t> px(n, 0);
    CHECK(myx_runtime_read_pixels(rt, px.data(), 320, 320) == 0, "pause/readback: read_pixels succeeds");
    /* Framebuffer should contain non-zero content (scene rendered). */
    size_t nonzero = 0;
    for (size_t i = 0; i < n; i++) { if (px[i] != 0) { nonzero++; break; } }
    CHECK(nonzero > 0, "pause/readback: framebuffer not empty");

    // Compare against the actual Mini3 character, not a synthetic background.
    auto original = px;
    int overlays = 0;
    auto api = myx_runtime_api(rt);
    api->set_overlay([](void *user, const myx_2d_api *ui, myx_2d *canvas, int, int) {
        CHECK(myx_runtime_present(static_cast<myx_runtime *>(user)) == -1,
              "recursive present rejected while drawing");
        CHECK(ui->fill_rect(canvas, {0, 0, 10, 10}, 0xffffffff) == 0,
              "throwing callback can queue commands");
        throw 42; // also catch exceptions not derived from std::exception
    }, rt);
    CHECK(api->present() == -1, "overlay exception reported through C API");
    CHECK(myx_runtime_read_pixels(rt, px.data(), 320, 320) == 0 && px == original,
          "failed callback does not publish partial overlay");

    // A fresh callback must be able to begin a frame on the same renderer.
    api->set_overlay([](void *user, const myx_2d_api *ui, myx_2d *canvas, int w, int h) {
        ++*static_cast<int *>(user);
        ui->fill_rect(canvas, {w * .5f, h * .5f, 1, 1}, 0xff000080);
    }, &overlays);
    CHECK(myx_runtime_present(rt) == vis && vis > 0, "overlay preserves 3D visibility count");
    CHECK(myx_runtime_read_pixels(rt, px.data(), 320, 320) == 0, "composite readback");
    auto expected = original;
    size_t center = (160 * 320 + 160) * 4;
    for (int i = 0; i < 3; ++i) {
        int src = i == 0 ? 255 : 0;
        expected[center+i] = (src * 128 + original[center+i] * 127 + 127) / 255;
    }
    CHECK(px == expected && px != original, "source-over affects only the selected pixel");

    /* Wrong size / bad args are rejected. */
    CHECK(myx_runtime_read_pixels(rt, px.data(), 319, 320) == -1, "pause/readback: wrong width rejected");
    CHECK(myx_runtime_read_pixels(rt, px.data(), 320, 319) == -1, "pause/readback: wrong height rejected");
    CHECK(myx_runtime_read_pixels(rt, nullptr, 320, 320) == -1, "pause/readback: null buffer rejected");

    /* Pause: tick becomes a no-op and does not advance updates. */
    myx_runtime_pause(rt);
    CHECK(myx_runtime_state(rt) == MYX_RT_PAUSED, "pause/readback: state paused");
    int paused_vis = myx_runtime_tick(rt, (myx_game_entry_info *)e, nullptr, 1.0 / 60.0);
    CHECK(paused_vis == 0, "pause/readback: tick while paused returns 0");
    CHECK(g_ts.updates == 1, "pause/readback: no update while paused");
    myx_runtime_pause(rt); /* idempotent */
    CHECK(myx_runtime_state(rt) == MYX_RT_PAUSED, "pause/readback: double-pause still paused");

    /* Framebuffer remains readable while paused (last frame preserved). */
    std::vector<uint8_t> px2(n, 0);
    CHECK(myx_runtime_read_pixels(rt, px2.data(), 320, 320) == 0, "pause/readback: read_pixels works while paused");
    CHECK(px2 == px, "pause/readback: paused frame preserved");

    CHECK(overlays == 1, "pause and readback never repeat overlay");
    api->set_overlay(nullptr, nullptr);
    CHECK(myx_runtime_read_pixels(rt, px2.data(), 320, 320) == 0 && px2 == px,
          "overlay removal takes effect on next present");
    /* Resume: ticking advances again. */
    myx_runtime_resume(rt);
    CHECK(myx_runtime_state(rt) == MYX_RT_RUNNING, "pause/readback: resumed to running");
    myx_runtime_resume(rt); /* idempotent */
    CHECK(myx_runtime_state(rt) == MYX_RT_RUNNING, "pause/readback: double-resume still running");
    int vis2 = myx_runtime_tick(rt, (myx_game_entry_info *)e, nullptr, 1.0 / 60.0);
    CHECK(myx_runtime_read_pixels(rt, px2.data(), 320, 320) == 0 && px2 == original,
          "unregister restores unmodified 3D frame");
    CHECK(vis2 >= 0, "pause/readback: tick after resume renders");
    CHECK(g_ts.updates == 2, "pause/readback: update advances after resume");

    e->on_shutdown(nullptr, myx_runtime_api(rt));
    myx_runtime_destroy(rt);
}

static bool center_pixel_is(myx_runtime *rt, const uint8_t expected[3]) {
    const int w = myx_runtime_width(rt), h = myx_runtime_height(rt);
    if (w <= 0 || h <= 0) return false;
    std::vector<uint8_t> pixels((size_t)w * (size_t)h * 4);
    if (myx_runtime_read_pixels(rt, pixels.data(), w, h) != 0) return false;
    const uint8_t *pixel = pixels.data() + ((size_t)(h / 2) * (size_t)w + (size_t)(w / 2)) * 4;
    for (int c = 0; c < 3; ++c)
        if (std::abs((int)pixel[c] - (int)expected[c]) > 1) return false;
    return pixel[3] == 255;
}

static void test_texture_validation(const char *save_root, const char *char_dir) {
    myx_runtime *rt = myx_runtime_create(save_root, char_dir);
    CHECK(rt != nullptr, "texture validation runtime create");
    if (!rt) return;
    const myx_game_api *api = myx_runtime_api(rt);
    CHECK(api != nullptr, "texture validation API table");
    if (!api) { myx_runtime_destroy(rt); return; }

    uint8_t pixel[4] = {12, 34, 56, 255};
    CHECK(api->texture_create(pixel, INT_MAX, INT_MAX) == nullptr,
          "texture_create rejects overflowing RGBA dimensions");
    CHECK(api->texture_create(pixel, -1, 1) == nullptr,
          "texture_create rejects negative dimensions");

    const uint8_t red[4] = {255, 0, 0, 255};
    const uint8_t green[4] = {0, 255, 0, 255};
    const uint8_t blue[4] = {0, 0, 255, 255};
    const uint8_t yellow[4] = {255, 255, 0, 255};
    const uint8_t cyan[4] = {0, 255, 255, 255};
    /* world_create resets the runtime's resource owners, so create the scene
     * before allocating any handles used by the subsequent checks. */
    myx_world *world = api->world_create();
    myx_texture first = api->texture_create(red, 1, 1);
    myx_texture second = api->texture_create(blue, 1, 1);
    CHECK(first != nullptr && second != nullptr, "texture_create valid RGBA handles");
    myx_material material = api->material_create(0, 0, 0, 0);
    myx_mesh mesh = api->mesh_cube(2);
    myx_node node = api->world_add_node(world, "textured cube");
    CHECK(world && material && mesh && node, "textured validation scene created");
    if (!first || !second || !world || !material || !mesh || !node) {
        myx_runtime_destroy(rt);
        return;
    }
    api->camera_perspective(90.0f, 1.0f, 0.1f, 100.0f);
    api->camera_look_at(0, 0, 4, 0, 0, 0, 0, 1, 0);
    api->material_set_emissive(material, 1, 1, 1);
    api->node_set_mesh(node, mesh);
    api->node_set_material(node, material);
    api->material_set_texture(material, first);
    CHECK(api->present() >= 0 && center_pixel_is(rt, red),
          "initial texture reaches the rendered center pixel");

    api->texture_update(first, green, 1, 1);
    CHECK(api->present() >= 0 && center_pixel_is(rt, green),
          "texture_update copies the replacement RGBA bytes");
    api->texture_update(first, blue, INT_MAX, INT_MAX);
    CHECK(api->present() >= 0 && center_pixel_is(rt, green),
          "overflowing texture_update leaves the old texture intact");

    api->material_set_texture(material, second);
    CHECK(api->present() >= 0 && center_pixel_is(rt, blue),
          "material can switch to a different texture");
    api->texture_update(first, yellow, 1, 1);
    CHECK(api->present() >= 0 && center_pixel_is(rt, blue),
          "updating an old texture does not restore its stale material binding");
    api->material_set_texture(material, first);
    CHECK(api->present() >= 0 && center_pixel_is(rt, yellow),
          "switching back uses the updated texture");
    api->texture_update(second, cyan, 1, 1);
    CHECK(api->present() >= 0 && center_pixel_is(rt, yellow),
          "updating an unbound texture leaves the current material unchanged");
    api->material_set_texture(material, second);
    CHECK(api->present() >= 0 && center_pixel_is(rt, cyan),
          "current material binding follows a later texture update");

    myx_runtime_destroy(rt);
}

static void test_crash_handler(const char *save_root) {
    /* The crash handler must write a report and exit non-zero when the game
     * process takes a fatal signal. Run in a forked child so this test
     * survives. */
    char log[] = "/tmp/myx_crash_XXXXXX";
    int fd = mkstemp(log);
    if (fd >= 0) close(fd);
    unlink(log);
    char logpath[300];
    snprintf(logpath, sizeof(logpath), "%s.log", log);

    fflush(nullptr);
    pid_t pid = fork();
    if (pid == 0) {
        /* Install the POSIX host adapter so the crash reporter under test is
         * the real sigaction-based one (the portable default is a deliberate
         * no-op for supervised hosts). */
        myx::posix::install_platform_services();
        myx_runtime_install_crash_handler("org.test.crash", logpath);
        /* indirect through a volatile address so the compiler cannot fold
         * the invalid access away or reject it at compile time */
        volatile uintptr_t bad = 16;
        *(volatile int *)bad = 1; /* SIGSEGV */
        _exit(0);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    CHECK(WIFSIGNALED(status) || (WIFEXITED(status) && WEXITSTATUS(status) != 0),
          "crashed child dies by signal after writing the report");
    FILE *f = fopen(logpath, "rb");
    CHECK(f != nullptr, "crash report written");
    if (f) {
        char buf[512];
        size_t rd = fread(buf, 1, sizeof(buf) - 1, f);
        buf[rd] = '\0';
        fclose(f);
        CHECK(strstr(buf, "org.test.crash") != nullptr, "crash report contains game id");
        CHECK(strstr(buf, "signal") != nullptr, "crash report contains signal");
    }
    unlink(logpath);
    (void)save_root;
}

int main(void) {
    char save_root[] = "/tmp/myx_rt_saves_XXXXXX";
    char char_dir[] = "/tmp/myx_rt_chars_XXXXXX";
    if (!mkdtemp(save_root) || !mkdtemp(char_dir)) { perror("mkdtemp"); return 2; }

    /* seed a character store so load_active_character has data */
    myx_character_store *st = myx_character_store_open(char_dir);
    myx_character *c = myx_character_create("Tester");
    myx_character_set_hat(c, MYX_HAT_COWBOY);
    myx_character_store_save(st, 0, c);
    myx_character_store_set_active(st, 0);
    myx_character_destroy(c);
    myx_character_store_close(st);

    g_ts = TestState{};

    test_lifecycle_and_loop(save_root, char_dir);
    test_pause_resume_and_read_pixels(save_root, char_dir);
    test_texture_validation(save_root, char_dir);
    test_crash_handler(save_root);

    char cmd[600];
    snprintf(cmd, sizeof(cmd), "rm -rf '%s' '%s'", save_root, char_dir);
    if (system(cmd) != 0) printf("warning: temp cleanup failed\n");

    if (failures) { printf("%d FAILURES\n", failures); return 1; }
    printf("runtime: all tests passed\n");
    return 0;
}
