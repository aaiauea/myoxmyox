/*
 * m3_frame.c - Mini3 frame builder (the rendering abstraction).
 *
 * Walks the scene graph, and for each drawable node appends a draw:
 *   { mesh, material, world_matrix }
 * and simultaneously copies the camera view/projection matrices and the
 * lighting model into the frame.
 */
#include "mini3/m3_frame.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <float.h>

typedef struct {
    m3_frame* frame;
    int ok;
} m3_frame_builder_ctx;

static int m3_frame_grow(m3_frame* frame, size_t needed) {
    if (needed <= frame->capacity) return 0;
    size_t new_cap = frame->capacity == 0 ? 16 : frame->capacity * 2;
    while (new_cap < needed) new_cap *= 2;
    m3_draw_item* draws = realloc(frame->draws, sizeof(m3_draw_item) * new_cap);
    if (!draws) return -1;
    frame->draws = draws;
    frame->capacity = new_cap;
    return 0;
}

int m3_frame_append(m3_frame* frame, const m3_mesh* mesh, const m3_material* material,
                    m3_mat4 model) {
    if (!frame || !mesh || !material) return -1;
    size_t need = frame->draw_count + 1;
    if (m3_frame_grow(frame, need) != 0) return -1;
    frame->draws[frame->draw_count].mesh = mesh;
    frame->draws[frame->draw_count].material = material;
    frame->draws[frame->draw_count].model = model;
    frame->draws[frame->draw_count].cast_shadows = m3_material_cast_shadows(material);
    frame->draws[frame->draw_count].receive_shadows = m3_material_receive_shadows(material);
    frame->draw_count++;
    return 0;
}

static void m3_frame_visit(m3_node* node, void* user) {
    /* The frame is built from the scene, so drawable nodes each become draws. */
    m3_frame_builder_ctx* ctx = (m3_frame_builder_ctx*)user;
    m3_mesh* mesh = m3_node_mesh(node);
    m3_material* material = m3_node_material(node);
    if (!mesh || !material) return;
    if (ctx->ok == -1) return;
    m3_mat4 world = m3_node_world(node);
    if (m3_frame_append(ctx->frame, mesh, material, world) != 0) {
        ctx->ok = -1;
        return;
    }
    /* Node and material flags combine: both must allow the action. */
    m3_draw_item* draw = &ctx->frame->draws[ctx->frame->draw_count - 1];
    draw->cast_shadows = m3_node_cast_shadows(node) && m3_material_cast_shadows(material);
    draw->receive_shadows = m3_node_receive_shadows(node) && m3_material_receive_shadows(material);
}

int m3_frame_build(m3_frame* out, m3_scene* scene, const m3_camera* camera,
                   const m3_lighting* lighting) {
    if (!out || !scene || !camera) return 0;
    memset(out, 0, sizeof(m3_frame));
    m3_frame_builder_ctx ctx = { out, 0 };
    m3_scene_walk(scene, m3_frame_visit, &ctx);
    if (ctx.ok != 0) {
        m3_frame_free(out);
        return 0;
    }
    out->view = m3_camera_view(camera);
    out->proj = m3_camera_projection(camera);
    if (lighting) {
        memcpy(&out->lights, lighting, sizeof(m3_lighting));
    } else {
        m3_lighting_init(&out->lights);
    }
    return 1;
}

void m3_frame_set_skybox(m3_frame* frame, const m3_skybox* skybox) {
    if (frame) frame->skybox = skybox;
}

void m3_frame_free(m3_frame* frame) {
    if (!frame) return;
    free(frame->draws);
    frame->draws = NULL;
    frame->draw_count = 0;
    frame->capacity = 0;
}

/* World-space AABB over all caster draws. Returns 1 if any vertex was seen. */
static int frame_caster_bounds(const m3_frame* frame, m3_vec3* out_min, m3_vec3* out_max) {
    int any = 0;
    m3_vec3 mn = M3_VEC3(0, 0, 0), mx = M3_VEC3(0, 0, 0);
    for (size_t i = 0; i < frame->draw_count; i++) {
        const m3_draw_item* draw = &frame->draws[i];
        if (!draw->cast_shadows || !draw->mesh) continue;
        const m3_vec3* positions = m3_mesh_positions(draw->mesh);
        size_t count = m3_mesh_vertex_count(draw->mesh);
        if (!positions || count == 0) continue;
        /* Compute the local AABB once (cheap, no matrix), then transform only
           its 8 corners. This is a conservative fit but avoids transforming
           every vertex of every caster on every frame. */
        m3_vec3 lmin = positions[0], lmax = positions[0];
        int lany = 0;
        for (size_t v = 0; v < count; v++) {
            if (!isfinite(positions[v].x) || !isfinite(positions[v].y) || !isfinite(positions[v].z)) continue;
            if (!lany) { lmin = positions[v]; lmax = positions[v]; lany = 1; continue; }
            if (positions[v].x < lmin.x) lmin.x = positions[v].x;
            if (positions[v].y < lmin.y) lmin.y = positions[v].y;
            if (positions[v].z < lmin.z) lmin.z = positions[v].z;
            if (positions[v].x > lmax.x) lmax.x = positions[v].x;
            if (positions[v].y > lmax.y) lmax.y = positions[v].y;
            if (positions[v].z > lmax.z) lmax.z = positions[v].z;
        }
        if (!lany) continue;
        for (int corner = 0; corner < 8; corner++) {
            m3_vec3 lp = M3_VEC3((corner & 1) ? lmax.x : lmin.x,
                                 (corner & 2) ? lmax.y : lmin.y,
                                 (corner & 4) ? lmax.z : lmin.z);
            m3_vec3 p = m3_mat4_transform_point(draw->model, lp);
            if (!isfinite(p.x) || !isfinite(p.y) || !isfinite(p.z)) continue;
            if (!any) { mn = p; mx = p; any = 1; continue; }
            if (p.x < mn.x) mn.x = p.x;
            if (p.y < mn.y) mn.y = p.y;
            if (p.z < mn.z) mn.z = p.z;
            if (p.x > mx.x) mx.x = p.x;
            if (p.y > mx.y) mx.y = p.y;
            if (p.z > mx.z) mx.z = p.z;
        }
    }
    if (any) { *out_min = mn; *out_max = mx; }
    return any;
}

int m3_frame_set_shadows(m3_frame* frame, const m3_shadow_settings* settings) {
    if (!frame) return 0;
    frame->shadow_pass = 0;
    frame->shadow_view = m3_mat4_identity();
    frame->shadow_proj = m3_mat4_identity();
    if (!settings) {
        m3_shadow_settings_init(&frame->shadows);
        return 0;
    }
    frame->shadows = *settings;
    if (!settings->enabled) return 0;

    size_t light_count = frame->lights.directional_count;
    if (light_count == 0) return 0;
    if (light_count > M3_MAX_DIRECTIONAL_LIGHTS) light_count = M3_MAX_DIRECTIONAL_LIGHTS;
    int light_index = settings->light_index;
    if (light_index < 0) light_index = 0;
    if ((size_t)light_index >= light_count) light_index = (int)light_count - 1;
    frame->shadows.light_index = light_index;

    m3_vec3 light_dir;
    if (!m3_vec3_normalize(frame->lights.directional[light_index].direction, &light_dir))
        return 0;

    m3_vec3 bmin, bmax;
    if (!frame_caster_bounds(frame, &bmin, &bmax)) return 0;

    m3_vec3 center = M3_VEC3((bmin.x + bmax.x) * 0.5f, (bmin.y + bmax.y) * 0.5f,
                             (bmin.z + bmax.z) * 0.5f);
    m3_vec3 extent = m3_vec3_sub(bmax, bmin);
    float radius = 0.5f * m3_vec3_len(extent);
    if (!(radius > 1e-4f)) radius = 1e-4f;

    /* Pick a stable up vector that is not parallel to the light direction. */
    m3_vec3 up = M3_VEC3(0.0f, 1.0f, 0.0f);
    if (fabsf(m3_vec3_dot(light_dir, up)) > 0.99f) up = M3_VEC3(0.0f, 0.0f, 1.0f);

    /* The light sits along its direction (surface -> light) beyond the scene. */
    float light_distance = radius * 2.0f + 1.0f;
    m3_vec3 eye = m3_vec3_add(center, m3_vec3_scale(light_dir, light_distance));
    m3_mat4 view = m3_mat4_look_at(eye, center, up);

    /* Fit the orthographic box to the caster AABB corners in light space. */
    float min_x = FLT_MAX, max_x = -FLT_MAX;
    float min_y = FLT_MAX, max_y = -FLT_MAX;
    float min_z = FLT_MAX, max_z = -FLT_MAX;
    for (int corner = 0; corner < 8; corner++) {
        m3_vec3 p = M3_VEC3((corner & 1) ? bmax.x : bmin.x,
                            (corner & 2) ? bmax.y : bmin.y,
                            (corner & 4) ? bmax.z : bmin.z);
        m3_vec3 lp = m3_mat4_transform_point(view, p);
        if (lp.x < min_x) min_x = lp.x;
        if (lp.x > max_x) max_x = lp.x;
        if (lp.y < min_y) min_y = lp.y;
        if (lp.y > max_y) max_y = lp.y;
        if (lp.z < min_z) min_z = lp.z;
        if (lp.z > max_z) max_z = lp.z;
    }
    float span_x = max_x - min_x, span_y = max_y - min_y;
    float pad = 0.05f * fmaxf(span_x, span_y) + 1e-3f;
    float margin = 0.1f * radius + 0.01f;
    float near_plane = -max_z - margin;
    float far_plane = -min_z + margin;
    if (near_plane < 0.01f) near_plane = 0.01f;
    if (far_plane <= near_plane) far_plane = near_plane + 1.0f;

    frame->shadow_view = view;
    frame->shadow_proj = m3_mat4_orthographic(min_x - pad, max_x + pad,
                                               min_y - pad, max_y + pad,
                                               near_plane, far_plane);
    frame->shadow_pass = 1;
    return 1;
}
