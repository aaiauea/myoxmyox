#define _POSIX_C_SOURCE 200809L
#include <sys/stat.h>
#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#include "mini3/m3_renderer.h"
#include "mini3/m3_camera.h"
#include "mini3/m3_light.h"
#include "mini3/m3_viewport.h"
#include "mini3/m3_frame.h"
#include "mini3/m3_shadow.h"
#include "backends/software/m3_software.h"

#include "game/game_player.h"
#include "game/game_camera.h"
#include "game/game_world.h"
#include "game/game_input.h"

static void print_usage(const char* argv0) {
    fprintf(stderr, "Usage: %s [frames] [width] [height] [outdir]\n", argv0);
}

int main(int argc, char** argv) {
    int frames = 60;
    int width = 320;
    int height = 240;
    const char* outdir = "out_player";

    int oi = 1;
    if (argc > oi) frames = atoi(argv[oi++]);
    if (argc > oi) width = atoi(argv[oi++]);
    if (argc > oi) height = atoi(argv[oi++]);
    if (argc > oi) outdir = argv[oi++];

    if (frames <= 0 || width <= 0 || height <= 0) { print_usage(argv[0]); return 1; }

    const m3_renderer_interface* renderer = m3_software_renderer_get_interface();

    game_world_t world;
    game_world_create(&world);

    m3_camera* cam = m3_camera_create(50.0f, (float)width/(float)height, 0.1f, 100.0f);
    game_camera_t gcam;
    game_camera_init(&gcam, cam, 6.0f);

    game_player_t player;
    game_player_init(&player, M3_VEC3(0.0f, 0.5f, 0.0f));

    m3_lighting lights;
    m3_lighting_init(&lights);
    m3_lighting_set_ambient(&lights, M3_VEC3(0.25f,0.25f,0.3f));
    m3_lighting_add_directional(&lights, M3_VEC3(0.4f,1.0f,0.6f), M3_VEC3(1.0f,0.95f,0.9f));

    m3_software* backend = (m3_software*)renderer->create(NULL, NULL);
    if (!backend) { fprintf(stderr, "backend fail\n"); return 1; }
    renderer->set_viewport(backend, 0, 0, width, height);

    /* geometry resources for baseplate and player */
    void* base_geo = renderer->create_geometry(backend, world.baseplate_mesh);
    void* base_shd = renderer->create_shader(backend, M3_SHADING_FLAT);
    void* player_geo = renderer->create_geometry(backend, world.player_mesh);
    void* player_shd = renderer->create_shader(backend, M3_SHADING_FLAT);
    void* collider_geos[8];
    for (int ci = 0; ci < world.collider_count; ci++) {
        collider_geos[ci] = renderer->create_geometry(backend, world.collider_meshes[ci]);
    }
    void* collider_shd = renderer->create_shader(backend, M3_SHADING_FLAT);

    mkdir(outdir, 0755);

    const float dt = 1.0f/60.0f;
    for (int t = 0; t < frames; t++) {
        game_input_t in = {0};
        /* scripted input */
        if (t < frames/2) in.move_z = 1.0f;
        if (t == 20 || t == 45) in.jump = 1;
        in.look_dx = 0.005f; /* slow camera orbit */

        game_player_update(&player, &in, game_camera_yaw(&gcam), dt, world.colliders, world.collider_count);
        game_player_clamp(&player, 11.0f, 11.0f);
        game_camera_update(&gcam, player.position, &in, dt);
        game_world_sync_player(&world, &player);

        m3_frame frame;
        if (m3_frame_build(&frame, world.scene, cam, &lights) != 1) { fprintf(stderr,"frame fail\n"); continue; }

        m3_shadow_settings sh;
        m3_shadow_settings_init(&sh);
        sh.enabled = 1;
        m3_shadow_settings_set_map_size(&sh, 512);
        m3_shadow_settings_set_bias(&sh, 0.005f);
        m3_shadow_settings_set_pcf_samples(&sh, 2);
        m3_frame_set_shadows(&frame, &sh);

        renderer->begin_frame(backend, &frame);
        for (size_t i = 0; i < frame.draw_count; i++) {
            const m3_draw_item* d = &frame.draws[i];
            void* geo = NULL; void* shd = player_shd;
            if (d->mesh == world.baseplate_mesh) { geo = base_geo; shd = base_shd; }
            else if (d->mesh == world.player_mesh) { geo = player_geo; shd = player_shd; }
            else {
                for (int ci = 0; ci < world.collider_count; ci++) {
                    if (d->mesh == world.collider_meshes[ci]) { geo = collider_geos[ci]; shd = collider_shd; break; }
                }
            }
            if (geo) renderer->submit(backend, &frame, d, geo, shd);
        }
        renderer->end_frame(backend, &frame);

        char path[1024];
        snprintf(path, sizeof(path), "%s/player_%03d.ppm", outdir, t);
        m3_software_write_ppm(backend, path);
        printf("frame %d pos=(%.2f,%.2f,%.2f) ground=%d -> %s\n", t, player.position.x, player.position.y, player.position.z, player.on_ground, path);

        m3_frame_free(&frame);
    }

    renderer->destroy_geometry(backend, base_geo);
    renderer->destroy_shader(backend, base_shd);
    for (int ci = 0; ci < world.collider_count; ci++) renderer->destroy_geometry(backend, collider_geos[ci]);
    renderer->destroy_shader(backend, collider_shd);
    renderer->destroy_geometry(backend, player_geo);
    renderer->destroy_shader(backend, player_shd);
    m3_software_destroy(backend);
    game_world_destroy(&world);
    m3_camera_destroy(cam);
    return 0;
}
