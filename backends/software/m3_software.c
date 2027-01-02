/*
 * m3_software.c - Mini3 software reference backend (CPU rasterizer).
 *
 * Pipeline per draw:
 *   composite = proj * view * model (computed once per draw)
 *   per triangle: clip-space transform, view-space normal, flat/gouraud
 *   shading, rasterization with z-buffer
 *
 * Limitations (deliberate, for a reference backend):
 *   - no backface culling
 *   - no depth test precision beyond float32
 *   - fixed coordinate space: clip -> ndc -> screen (OpenGL-style, ndc z in [-1,1])
 */
#include "m3_software.h"
#include "mini3/m3_viewport.h"
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <stdio.h>

#define M3_MAX_VERTICES 65536

/* ------------------------------------------------------------------ */
/* Opaque resources                                                    */
/* ------------------------------------------------------------------ */

typedef struct {
    size_t vertex_count;
    size_t index_count;
    m3_vec3* positions;   /* local space */
    m3_vec3* normals;     /* local space, or NULL if none */
    float* colors;        /* 3 per vertex, or NULL if none */
    float* uvs;
    float* alphas;        /* 1 per vertex, or NULL if none */
    uint32_t* indices;
} sw_geometry;

typedef struct {
    m3_shading_mode mode;
} sw_shader;

/* ------------------------------------------------------------------ */
/* Backend                                                             */
/* ------------------------------------------------------------------ */

struct m3_software {
    int width;
    int height;
    float clear_r, clear_g, clear_b;
    float* buffer;       /* 3 floats per pixel */
    float* zbuffer;      /* 1 float per pixel; inf = empty */
    float (*clips)[4];   /* reusable clip-space transform storage */
    size_t clips_capacity;
    float* shadow_map;   /* normalized light-space depth 0..1, row 0 = top */
    int shadow_size;     /* allocated square shadow-map size, 0 when none */
};

/* Shadow map sampling state for one main-pass draw. */
typedef struct {
    const float* map;
    int size;
    m3_mat4 view_proj;
    float bias;
    int pcf_samples;
} sw_shadow_ctx;

/* ------------------------------------------------------------------ */
/* Resource create/destroy                                             */
/* ------------------------------------------------------------------ */

static sw_geometry* sw_geometry_create(const m3_mesh* mesh) {
    if (!mesh) return NULL;
    size_t vc = m3_mesh_vertex_count(mesh);
    size_t ic = m3_mesh_index_count(mesh);
    if (vc == 0 || ic == 0 || vc > M3_MAX_VERTICES) return NULL;
    sw_geometry* g = malloc(sizeof(sw_geometry));
    if (!g) return NULL;
    g->vertex_count = vc;
    g->index_count = ic;
    g->positions = malloc(sizeof(m3_vec3) * vc);
    g->indices = malloc(sizeof(uint32_t) * ic);
    g->normals = NULL;
    g->colors = NULL;
    g->uvs = NULL;
    g->alphas = NULL;
    if (!g->positions || !g->indices) { free(g->positions); free(g->indices); free(g->normals); free(g->colors); free(g->uvs); free(g->alphas); free(g); return NULL; }
    memcpy(g->positions, m3_mesh_positions(mesh), sizeof(m3_vec3) * vc);
    memcpy(g->indices, m3_mesh_indices(mesh), sizeof(uint32_t) * ic);
    const m3_vec3* normals = m3_mesh_normals(mesh);
    if (normals) {
        g->normals = malloc(sizeof(m3_vec3) * vc);
        if (!g->normals) { free(g->positions); free(g->indices); free(g); return NULL; }
        memcpy(g->normals, normals, sizeof(m3_vec3) * vc);
    }
    const float* colors = m3_mesh_colors(mesh);
    if (colors) {
        g->colors = malloc(sizeof(float) * 3 * vc);
        if (!g->colors) { free(g->positions); free(g->normals); free(g->indices); free(g); return NULL; }
        memcpy(g->colors, colors, sizeof(float) * 3 * vc);
    }
    const float* uvs = m3_mesh_uvs(mesh);
    if (uvs) {
        g->uvs = malloc(sizeof(float) * 2 * vc);
        if (!g->uvs) {
            free(g->positions); free(g->normals); free(g->colors);
            free(g->indices); free(g); return NULL;
        }
        memcpy(g->uvs, uvs, sizeof(float) * 2 * vc);
    }
    const float* alphas = m3_mesh_alphas(mesh);
    if (alphas) {
        g->alphas = malloc(sizeof(float) * vc);
        if (!g->alphas) {
            free(g->positions); free(g->normals); free(g->colors); free(g->uvs);
            free(g->indices); free(g); return NULL;
        }
        memcpy(g->alphas, alphas, sizeof(float) * vc);
    }
    return g;
}

static void sw_geometry_destroy(sw_geometry* g) {
    if (!g) return;
    free(g->positions);
    free(g->normals);
    free(g->colors);
    free(g->uvs);
    free(g->alphas);
    free(g->indices);
    free(g);
}

/* ------------------------------------------------------------------ */
/* Shading                                                             */
/* ------------------------------------------------------------------ */

/* Blinn-Phong highlight for one light. `l` is the unit vector from the
 * surface toward the light, `view` the unit vector from the surface toward
 * the camera, `attenuation` the light's distance falloff (1 for directional
 * lights). Half vector H = normalize(L + V); highlight = pow(max(N.H, 0),
 * shininess) * strength * light color * attenuation. A zero strength disables
 * specular entirely, preserving the historical diffuse-only output. */
static void sw_specular_add(m3_vec3 n, m3_vec3 l, m3_vec3 view, float shininess,
                            float strength, m3_vec3 light_color, float attenuation,
                            m3_vec3 spec_color, float* spec) {
    if (!(strength > 0.0f)) return;
    m3_vec3 half;
    if (!m3_vec3_normalize(m3_vec3_add(l, view), &half)) return;
    float ndh = m3_vec3_dot(n, half);
    if (ndh <= 0.0f) return;
    float base = ndh >= 1.0f ? 1.0f : ndh;
    float k = powf(base, shininess) * strength * attenuation;
    if (!isfinite(k)) return;
    spec[0] += k * light_color.x * spec_color.x;
    spec[1] += k * light_color.y * spec_color.y;
    spec[2] += k * light_color.z * spec_color.z;
}

/* Illumination at a world-space position; loops have fixed bounded caps.
 * out_diffuse receives ambient + Lambert diffuse; out_specular receives the
 * additive Blinn-Phong highlights (all zero when strength is 0). */
static void sw_light_rgb(const m3_lighting* lights, m3_vec3 n, m3_vec3 position,
                         m3_vec3 view, m3_vec3 spec_color, float spec_strength,
                         float shininess, float* out_diffuse, float* out_specular) {
    float r=lights->ambient.x,g=lights->ambient.y,b=lights->ambient.z;
    float sr=0.0f, sg=0.0f, sb=0.0f;
    size_t nd=lights->directional_count<M3_MAX_DIRECTIONAL_LIGHTS?lights->directional_count:M3_MAX_DIRECTIONAL_LIGHTS;
    for(size_t i=0;i<nd;i++) {
        const m3_vec3 d=lights->directional[i].direction;
        const m3_vec3 c=lights->directional[i].color;
        float ndl=m3_vec3_dot(n,d);
        if(ndl>0){r+=ndl*c.x;g+=ndl*c.y;b+=ndl*c.z;}
        float spec[3]={0,0,0};
        sw_specular_add(n,d,view,shininess,ndl>0?spec_strength:0.0f,c,1.0f,spec_color,spec);
        sr+=spec[0];sg+=spec[1];sb+=spec[2];
    }
    size_t np=lights->point_count<M3_MAX_POINT_LIGHTS?lights->point_count:M3_MAX_POINT_LIGHTS;
    for(size_t i=0;i<np;i++) {
        const m3_point_light* p=&lights->point[i]; m3_vec3 delta=m3_vec3_sub(p->position,position); float d=m3_vec3_len(delta);
        m3_vec3 l; if(!m3_vec3_normalize(delta,&l)) continue;
        float ndl=m3_vec3_dot(n,l); if(ndl<=0) continue;
        float den=p->constant_attenuation+p->linear_attenuation*d+p->quadratic_attenuation*d*d;
        if(den<=1e-20f || !isfinite(den)) continue;
        float atten=1.0f/den;
        float k=ndl*atten; r+=k*p->color.x;g+=k*p->color.y;b+=k*p->color.z;
        float spec[3]={0,0,0};
        sw_specular_add(n,l,view,shininess,spec_strength,p->color,atten,spec_color,spec);
        sr+=spec[0];sg+=spec[1];sb+=spec[2];
    }
    out_diffuse[0]=r;out_diffuse[1]=g;out_diffuse[2]=b;
    out_specular[0]=sr;out_specular[1]=sg;out_specular[2]=sb;
}

/* Shadow map lookup. Returns 1.0 when lit and 0.0 when fully shadowed; PCF
 * averages a k x k kernel around the fragment. Fragments outside the
 * orthographic light frustum are treated as lit (1.0). */
static float sw_shadow_factor(const sw_shadow_ctx* ctx, float wx, float wy, float wz) {
    if (!ctx || !ctx->map || ctx->size <= 0) return 1.0f;
    const m3_mat4* m = &ctx->view_proj;
    float x = m->m[0] * wx + m->m[4] * wy + m->m[8] * wz + m->m[12];
    float y = m->m[1] * wx + m->m[5] * wy + m->m[9] * wz + m->m[13];
    float z = m->m[2] * wx + m->m[6] * wy + m->m[10] * wz + m->m[14];
    if (!isfinite(x) || !isfinite(y) || !isfinite(z)) return 1.0f;
    if (x < -1.0f || x > 1.0f || y < -1.0f || y > 1.0f || z < -1.0f || z > 1.0f) return 1.0f;
    float u = x * 0.5f + 0.5f;
    float v = y * 0.5f + 0.5f;
    float frag_depth = z * 0.5f + 0.5f;
    int size = ctx->size;
    int k = ctx->pcf_samples < 1 ? 1 : ctx->pcf_samples;
    int half = k / 2;
    /* Row 0 of the shadow map is ndc_y = +1 (the rasterizer flips y). */
    int base_x = (int)floorf(u * (float)size);
    int base_y = (int)floorf((1.0f - v) * (float)size);
    float lit = 0.0f, total = 0.0f;
    for (int dy = -half; dy < -half + k; dy++) {
        int ty = base_y + dy;
        if (ty < 0) ty = 0; else if (ty >= size) ty = size - 1;
        for (int dx = -half; dx < -half + k; dx++) {
            int tx = base_x + dx;
            if (tx < 0) tx = 0; else if (tx >= size) tx = size - 1;
            float map_depth = ctx->map[ty * size + tx];
            lit += (frag_depth - ctx->bias > map_depth) ? 0.0f : 1.0f;
            total += 1.0f;
        }
    }
    return total > 0.0f ? lit / total : 1.0f;
}

/* Contribution of the shadow-casting directional light at one vertex: the
 * Lambert diffuse and Blinn-Phong specular terms that shadowing attenuates. */
static void sw_light_shadow_contrib(const m3_lighting* lights, int light_index,
                                    m3_vec3 n, m3_vec3 view, m3_vec3 diffuse,
                                    m3_vec3 spec_color, float spec_strength, float shininess,
                                    const float vertex_color[3], float out[3]) {
    out[0] = out[1] = out[2] = 0.0f;
    if (!lights || light_index < 0 || (size_t)light_index >= lights->directional_count ||
        (size_t)light_index >= M3_MAX_DIRECTIONAL_LIGHTS) return;
    const m3_vec3 d = lights->directional[light_index].direction;
    const m3_vec3 c = lights->directional[light_index].color;
    float ndl = m3_vec3_dot(n, d);
    if (ndl > 0.0f) {
        out[0] += diffuse.x * ndl * c.x * vertex_color[0];
        out[1] += diffuse.y * ndl * c.y * vertex_color[1];
        out[2] += diffuse.z * ndl * c.z * vertex_color[2];
    }
    float spec[3] = { 0, 0, 0 };
    sw_specular_add(n, d, view, shininess, ndl > 0.0f ? spec_strength : 0.0f, c, 1.0f, spec_color, spec);
    out[0] += spec[0]; out[1] += spec[1]; out[2] += spec[2];
}

/* Clamp to [0,1]. */
static inline float sw_clamp01(float x) { return x < 0.0f ? 0.0f : (x > 1.0f ? 1.0f : x); }

/* ------------------------------------------------------------------ */
/* Frame                                                               */
/* ------------------------------------------------------------------ */

static void sw_render_shadow_pass(m3_software* backend, const m3_frame* frame);

static void sw_begin_frame(void* backend_ptr, const m3_frame* frame) {
    m3_software* backend = (m3_software*)backend_ptr;
    if (!backend || !backend->buffer) return;
    int n = backend->width * backend->height;
    for (int i = 0; i < n; i++) {
        backend->buffer[i*3]=backend->clear_r; backend->buffer[i*3+1]=backend->clear_g;
        backend->buffer[i*3+2]=backend->clear_b; backend->zbuffer[i]=2.0f;
    }
    /* Sky is a color-buffer background only: it never writes depth. */
    if(frame && frame->skybox && backend->width>0 && backend->height>0) {
        m3_mat4 inv_view; float px=frame->proj.m[0], py=frame->proj.m[5];
        if(m3_mat4_inverse(frame->view,&inv_view) && isfinite(px)&&isfinite(py)&&fabsf(px)>1e-12f&&fabsf(py)>1e-12f) {
            m3_skybox_desc description;
            float solid[3];
            int use_solid = m3_skybox_describe(frame->skybox,&description) &&
                            description.kind==M3_SKYBOX_SOLID &&
                            m3_skybox_sample(frame->skybox,M3_VEC3(0,0,-1),solid);
            if(use_solid) {
                float r=sw_clamp01(solid[0]),g=sw_clamp01(solid[1]),b=sw_clamp01(solid[2]);
                for(int i=0;i<n;i++) {
                    backend->buffer[i*3]=r;backend->buffer[i*3+1]=g;backend->buffer[i*3+2]=b;
                }
            } else {
                for(int y=0;y<backend->height;y++) for(int x=0;x<backend->width;x++) {
                    float nx=2.0f*((float)x+0.5f)/(float)backend->width-1.0f;
                    float ny=1.0f-2.0f*((float)y+0.5f)/(float)backend->height;
                    m3_vec3 ray; if(!m3_vec3_normalize(M3_VEC3(nx/px,ny/py,-1.0f),&ray)) ray=M3_VEC3(0,0,-1);
                    m3_vec3 world=m3_mat4_transform_direction(inv_view,ray); float rgb[3];
                    if(m3_skybox_sample(frame->skybox,world,rgb)) {
                        int i=(y*backend->width+x)*3;
                        backend->buffer[i]=sw_clamp01(rgb[0]);backend->buffer[i+1]=sw_clamp01(rgb[1]);backend->buffer[i+2]=sw_clamp01(rgb[2]);
                    }
                }
            }
        }
    }
    /* Depth is rendered from the directional light before any main-pass draw,
       so every receiver sees the complete shadow map. */
    sw_render_shadow_pass(backend, frame);
}

/* Clip-space transform via the composite matrix (point, w=1). */
static void sw_clip_transform(m3_mat4 composite, m3_vec3 local, float out[4]) {
    float x = composite.m[0] * local.x + composite.m[4] * local.y + composite.m[8] * local.z + composite.m[12];
    float y = composite.m[1] * local.x + composite.m[5] * local.y + composite.m[9] * local.z + composite.m[13];
    float z = composite.m[2] * local.x + composite.m[6] * local.y + composite.m[10] * local.z + composite.m[14];
    float w = composite.m[3] * local.x + composite.m[7] * local.y + composite.m[11] * local.z + composite.m[15];
    out[0] = x; out[1] = y; out[2] = z; out[3] = w;
}

typedef struct {
    float clip[4];
    float color[3];
    float uv[2];
    float alpha;
    float world[3];   /* world-space position (for shadow lookup) */
    float direct[3];  /* contribution of the shadow-casting directional light */
} sw_vertex;

static int sw_vertex_is_finite(const sw_vertex* vertex) {
    for (int i = 0; i < 4; i++) if (!isfinite(vertex->clip[i])) return 0;
    for (int i = 0; i < 3; i++) if (!isfinite(vertex->color[i])) return 0;
    for (int i = 0; i < 2; i++) if (!isfinite(vertex->uv[i])) return 0;
    for (int i = 0; i < 3; i++) if (!isfinite(vertex->world[i])) return 0;
    for (int i = 0; i < 3; i++) if (!isfinite(vertex->direct[i])) return 0;
    if (!isfinite(vertex->alpha)) return 0;
    return 1;
}

static int sw_same_vertex(const sw_vertex* a, const sw_vertex* b) {
    for (int i = 0; i < 4; i++) if (a->clip[i] != b->clip[i]) return 0;
    for (int i = 0; i < 3; i++) if (a->color[i] != b->color[i]) return 0;
    for (int i = 0; i < 2; i++) if (a->uv[i] != b->uv[i]) return 0;
    if (a->alpha != b->alpha) return 0;
    return 1;
}

/* Clip position and perspective-correct UVs use the homogeneous edge
   parameter t. Gouraud color is intentionally screen-linear in the rasterizer,
   so convert t to the projected edge fraction before interpolating it. */
static int sw_interpolate_vertex(const sw_vertex* a, const sw_vertex* b, double clip_t,
                                 sw_vertex* out) {
    if (clip_t <= 0.0) {
        *out = *a;
        return 1;
    }
    if (clip_t >= 1.0) {
        *out = *b;
        return 1;
    }
    for (int i = 0; i < 4; i++)
        out->clip[i] = (float)((1.0 - clip_t) * (double)a->clip[i] + clip_t * (double)b->clip[i]);

    /* For clip point (1-t)A+tB, screen fraction from A to B is
       s=t*wB/w(t). Using t for colors would disagree with the rasterizer's
       affine screen-space Gouraud interpolation whenever endpoint w differs. */
    if (out->clip[3] == 0.0f) return 0;
    double screen_t = clip_t * (double)b->clip[3] / (double)out->clip[3];
    if (!isfinite(screen_t)) return 0;
    for (int i = 0; i < 3; i++)
        out->color[i] = (float)((1.0 - screen_t) * (double)a->color[i] + screen_t * (double)b->color[i]);
    out->alpha = (float)((1.0 - screen_t) * (double)a->alpha + screen_t * (double)b->alpha);
    for (int i = 0; i < 2; i++)
        out->uv[i] = (float)((1.0 - clip_t) * (double)a->uv[i] + clip_t * (double)b->uv[i]);
    for (int i = 0; i < 3; i++) {
        out->world[i] = (float)((1.0 - clip_t) * (double)a->world[i] + clip_t * (double)b->world[i]);
        out->direct[i] = (float)((1.0 - screen_t) * (double)a->direct[i] + screen_t * (double)b->direct[i]);
    }
    return sw_vertex_is_finite(out);
}

/* A convex triangle clipped by one half-space gains at most one vertex.
   Thus three initial vertices plus six clip planes require at most nine. */
#define SW_CLIP_MAX_VERTICES (3 + 6)

typedef enum {
    SW_CLIP_LEFT,
    SW_CLIP_RIGHT,
    SW_CLIP_BOTTOM,
    SW_CLIP_TOP,
    SW_CLIP_NEAR,
    SW_CLIP_FAR
} sw_clip_plane;

static double sw_clip_distance(const sw_vertex* vertex, sw_clip_plane plane) {
    const double x = vertex->clip[0], y = vertex->clip[1];
    const double z = vertex->clip[2], w = vertex->clip[3];
    switch (plane) {
        case SW_CLIP_LEFT:   return x + w;
        case SW_CLIP_RIGHT:  return w - x;
        case SW_CLIP_BOTTOM: return y + w;
        case SW_CLIP_TOP:    return w - y;
        case SW_CLIP_NEAR:   return z + w;
        case SW_CLIP_FAR:    return w - z;
    }
    return -1.0;
}

static void sw_clip_snap_to_plane(sw_vertex* vertex, sw_clip_plane plane) {
    /* Make generated vertices exactly satisfy the active plane, avoiding
       round-off excursions that could reappear in later clipping passes. */
    switch (plane) {
        case SW_CLIP_LEFT:   vertex->clip[0] = -vertex->clip[3]; break;
        case SW_CLIP_RIGHT:  vertex->clip[0] =  vertex->clip[3]; break;
        case SW_CLIP_BOTTOM: vertex->clip[1] = -vertex->clip[3]; break;
        case SW_CLIP_TOP:    vertex->clip[1] =  vertex->clip[3]; break;
        case SW_CLIP_NEAR:   vertex->clip[2] = -vertex->clip[3]; break;
        case SW_CLIP_FAR:    vertex->clip[2] =  vertex->clip[3]; break;
    }
}

static int sw_clip_append(sw_vertex polygon[SW_CLIP_MAX_VERTICES], size_t* count,
                          const sw_vertex* vertex) {
    if (*count > 0 && sw_same_vertex(&polygon[*count - 1], vertex)) return 1;
    if (*count >= SW_CLIP_MAX_VERTICES) return 0;
    polygon[(*count)++] = *vertex;
    return 1;
}

/* One Sutherland-Hodgman pass. Positions and UVs use the homogeneous edge
   parameter; Gouraud colors are converted to the projected edge parameter by
   sw_interpolate_vertex to preserve the renderer's screen-linear convention. */
static size_t sw_clip_polygon_plane(const sw_vertex* input, size_t input_count,
                                    sw_vertex output[SW_CLIP_MAX_VERTICES],
                                    sw_clip_plane plane) {
    if (input_count == 0) return 0;
    size_t output_count = 0;
    size_t previous = input_count - 1;
    double previous_distance = sw_clip_distance(&input[previous], plane);
    if (!isfinite(previous_distance)) return 0;
    int previous_inside = previous_distance >= 0.0;

    for (size_t current = 0; current < input_count; current++) {
        double current_distance = sw_clip_distance(&input[current], plane);
        if (!isfinite(current_distance)) return 0;
        int current_inside = current_distance >= 0.0;
        if (previous_inside != current_inside) {
            double denominator = previous_distance - current_distance;
            if (!isfinite(denominator) || denominator == 0.0) return 0;
            double clip_t = previous_distance / denominator;
            if (!isfinite(clip_t)) return 0;
            if (clip_t < 0.0) clip_t = 0.0;
            if (clip_t > 1.0) clip_t = 1.0;
            sw_vertex intersection;
            if (!sw_interpolate_vertex(&input[previous], &input[current], clip_t,
                                       &intersection)) return 0;
            sw_clip_snap_to_plane(&intersection, plane);
            if (!sw_vertex_is_finite(&intersection) ||
                !sw_clip_append(output, &output_count, &intersection)) return 0;
        }
        if (current_inside &&
            !sw_clip_append(output, &output_count, &input[current])) return 0;
        previous = current;
        previous_distance = current_distance;
        previous_inside = current_inside;
    }
    if (output_count > 1 && sw_same_vertex(&output[0], &output[output_count - 1]))
        output_count--;
    return output_count;
}

static size_t sw_clip_triangle(const sw_vertex triangle[3],
                               sw_vertex polygon[SW_CLIP_MAX_VERTICES]) {
    sw_vertex scratch[SW_CLIP_MAX_VERTICES];
    memcpy(polygon, triangle, sizeof(sw_vertex) * 3);
    size_t count = 3;
    for (int plane = SW_CLIP_LEFT; plane <= SW_CLIP_FAR && count; plane++) {
        count = sw_clip_polygon_plane(polygon, count, scratch, (sw_clip_plane)plane);
        memcpy(polygon, scratch, sizeof(sw_vertex) * count);
    }
    return count;
}

static void sw_rasterize_triangle(m3_software* backend, int width, int height,
                                  const m3_texture* texture, m3_blend_mode blend_mode,
                                  float opacity, const sw_vertex triangle[3],
                                  const sw_shadow_ctx* shadow) {
    float inv_w[3], ndc_x[3], ndc_y[3], ndc_z[3], sx[3], sy[3];
    for (int i = 0; i < 3; i++) {
        if (!sw_vertex_is_finite(&triangle[i]) || !(triangle[i].clip[3] > 0.0f)) return;
        inv_w[i] = 1.0f / triangle[i].clip[3];
        if (!isfinite(inv_w[i])) return;
        ndc_x[i] = triangle[i].clip[0] * inv_w[i];
        ndc_y[i] = triangle[i].clip[1] * inv_w[i];
        ndc_z[i] = triangle[i].clip[2] * inv_w[i];
        if (!isfinite(ndc_x[i]) || !isfinite(ndc_y[i]) || !isfinite(ndc_z[i])) return;
        sx[i] = (ndc_x[i] * 0.5f + 0.5f) * (float)width;
        sy[i] = (1.0f - (ndc_y[i] * 0.5f + 0.5f)) * (float)height;
        if (!isfinite(sx[i]) || !isfinite(sy[i])) return;
    }

    /* Reject wholly offscreen bounds before converting to int, then clamp the
       finite bounds so even extreme but valid projected coordinates are safe. */
    float min_screen_x = fminf(fminf(sx[0], sx[1]), sx[2]);
    float max_screen_x = fmaxf(fmaxf(sx[0], sx[1]), sx[2]);
    float min_screen_y = fminf(fminf(sy[0], sy[1]), sy[2]);
    float max_screen_y = fmaxf(fmaxf(sy[0], sy[1]), sy[2]);
    if (max_screen_x < 0.0f || min_screen_x >= (float)width ||
        max_screen_y < 0.0f || min_screen_y >= (float)height) return;
    int minx = (int)floorf(fmaxf(min_screen_x, 0.0f));
    int maxx = (int)ceilf(fminf(max_screen_x, (float)(width - 1)));
    int miny = (int)floorf(fmaxf(min_screen_y, 0.0f));
    int maxy = (int)ceilf(fminf(max_screen_y, (float)(height - 1)));
    if (minx > maxx || miny > maxy) return;

    /* Two edge functions replace the per-pixel dot-product solve. They are
       initialized at the first pixel and updated by additions across the
       scanline and between rows. The squared area retains the legacy
       degeneracy threshold. */
    double v0x = (double)sx[1] - sx[0], v0y = (double)sy[1] - sy[0];
    double v1x = (double)sx[2] - sx[0], v1y = (double)sy[2] - sy[0];
    double area = v0x * v1y - v0y * v1x;
    double denominator = area * area;
    if (!isfinite(denominator) || fabs(denominator) < 1e-12) return;
    double edge0_row = v1x * ((double)miny + 0.5 - sy[0]) -
                       v1y * ((double)minx + 0.5 - sx[0]);
    double edge1_row = v0x * ((double)miny + 0.5 - sy[0]) -
                       v0y * ((double)minx + 0.5 - sx[0]);

    for (int y = miny; y <= maxy;
         ++y, edge0_row += v1x, edge1_row += v0x) {
        double edge0 = edge0_row, edge1 = edge1_row;
        for (int x = minx; x <= maxx;
             ++x, edge0 -= v1y, edge1 -= v0y) {
            double lw1 = -edge0 / area;
            double lw2 = edge1 / area;
            double lw0 = 1.0 - lw1 - lw2;
            if (!isfinite(lw0) || !isfinite(lw1) || !isfinite(lw2) ||
                lw0 < -0.001 || lw1 < -0.001 || lw2 < -0.001) continue;

            float cr = (float)(triangle[0].color[0] * lw0 + triangle[1].color[0] * lw1 + triangle[2].color[0] * lw2);
            float cg = (float)(triangle[0].color[1] * lw0 + triangle[1].color[1] * lw1 + triangle[2].color[1] * lw2);
            float cb = (float)(triangle[0].color[2] * lw0 + triangle[1].color[2] * lw1 + triangle[2].color[2] * lw2);
            float ca = (float)(triangle[0].alpha * lw0 + triangle[1].alpha * lw1 + triangle[2].alpha * lw2) * opacity;

            /* NDC z is already divided by clip w. Unlike ordinary varyings,
               projected depth is affine in screen space and must not be
               perspective-corrected a second time. */
            float depth = (float)(lw0 * ndc_z[0] + lw1 * ndc_z[1] + lw2 * ndc_z[2]);
            if (!isfinite(cr) || !isfinite(cg) || !isfinite(cb) || !isfinite(ca) || !isfinite(depth)) continue;

            int pixel_idx = y * width + x;
            if (depth < backend->zbuffer[pixel_idx]) {
                /* World position and UVs are perspective-corrected varyings. */
                double perspective_denominator = lw0 * inv_w[0] + lw1 * inv_w[1] + lw2 * inv_w[2];
                if (shadow && perspective_denominator > 1e-12) {
                    double wx_num = lw0 * inv_w[0] * triangle[0].world[0] +
                                    lw1 * inv_w[1] * triangle[1].world[0] +
                                    lw2 * inv_w[2] * triangle[2].world[0];
                    double wy_num = lw0 * inv_w[0] * triangle[0].world[1] +
                                    lw1 * inv_w[1] * triangle[1].world[1] +
                                    lw2 * inv_w[2] * triangle[2].world[1];
                    double wz_num = lw0 * inv_w[0] * triangle[0].world[2] +
                                    lw1 * inv_w[1] * triangle[1].world[2] +
                                    lw2 * inv_w[2] * triangle[2].world[2];
                    float wx = (float)(wx_num / perspective_denominator);
                    float wy = (float)(wy_num / perspective_denominator);
                    float wz = (float)(wz_num / perspective_denominator);
                    float factor = sw_shadow_factor(shadow, wx, wy, wz);
                    if (factor < 1.0f) {
                        /* Attenuate only the shadow-casting light's direct term;
                           ambient, emissive, point lights and other directional
                           lights keep their contribution. */
                        float dr = (float)(triangle[0].direct[0] * lw0 + triangle[1].direct[0] * lw1 + triangle[2].direct[0] * lw2);
                        float dg = (float)(triangle[0].direct[1] * lw0 + triangle[1].direct[1] * lw1 + triangle[2].direct[1] * lw2);
                        float db = (float)(triangle[0].direct[2] * lw0 + triangle[1].direct[2] * lw1 + triangle[2].direct[2] * lw2);
                        cr = cr - dr + dr * factor;
                        cg = cg - dg + dg * factor;
                        cb = cb - db + db * factor;
                    }
                }
                if (texture && perspective_denominator > 1e-12) {
                    double u_numerator = lw0 * inv_w[0] * triangle[0].uv[0] +
                                         lw1 * inv_w[1] * triangle[1].uv[0] +
                                         lw2 * inv_w[2] * triangle[2].uv[0];
                    double v_numerator = lw0 * inv_w[0] * triangle[0].uv[1] +
                                         lw1 * inv_w[1] * triangle[1].uv[1] +
                                         lw2 * inv_w[2] * triangle[2].uv[1];
                    float u = (float)(u_numerator / perspective_denominator);
                    float v = (float)(v_numerator / perspective_denominator);
                    if (!isfinite(u) || !isfinite(v)) continue;
                    float rgba[4];
                    m3_texture_sample(texture, u, v, rgba);
                    cr *= rgba[0]; cg *= rgba[1]; cb *= rgba[2];
                    if (blend_mode == M3_BLEND_ALPHA) ca *= rgba[3];
                }
                if (!isfinite(cr) || !isfinite(cg) || !isfinite(cb) || !isfinite(ca)) continue;
                cr = sw_clamp01(cr); cg = sw_clamp01(cg); cb = sw_clamp01(cb);
                if (blend_mode == M3_BLEND_ALPHA) {
                    /* Transparent draws test depth but never write it, so
                     * overlapping decals/particles stack in submission order
                     * instead of occluding each other. Decal depth bias is
                     * baked into their world geometry. */
                    float a = ca < 0.0f ? 0.0f : (ca > 1.0f ? 1.0f : ca);
                    if (a <= 0.0f) continue;
                    float inv = 1.0f - a;
                    backend->buffer[pixel_idx * 3 + 0] = sw_clamp01(cr * a + backend->buffer[pixel_idx * 3 + 0] * inv);
                    backend->buffer[pixel_idx * 3 + 1] = sw_clamp01(cg * a + backend->buffer[pixel_idx * 3 + 1] * inv);
                    backend->buffer[pixel_idx * 3 + 2] = sw_clamp01(cb * a + backend->buffer[pixel_idx * 3 + 2] * inv);
                } else {
                    backend->zbuffer[pixel_idx] = depth;
                    backend->buffer[pixel_idx * 3 + 0] = cr;
                    backend->buffer[pixel_idx * 3 + 1] = cg;
                    backend->buffer[pixel_idx * 3 + 2] = cb;
                }
            }
        }
    }
}

static float (*sw_clip_storage(m3_software* backend, size_t vertex_count))[4] {
    if (vertex_count > backend->clips_capacity) {
        if (vertex_count > SIZE_MAX / sizeof(float[4])) return NULL;
        float (*clips)[4] = (float (*)[4])realloc(
            backend->clips, sizeof(float[4]) * vertex_count);
        if (!clips) return NULL;
        backend->clips = clips;
        backend->clips_capacity = vertex_count;
    }
    return backend->clips;
}

/* Depth-only rasterizer for the shadow map. Writes normalized depth
 * (ndc_z * 0.5 + 0.5); row 0 corresponds to light-space top. */
static void sw_rasterize_shadow_triangle(m3_software* backend, int size,
                                         const sw_vertex triangle[3]) {
    float inv_w[3], ndc_x[3], ndc_y[3], ndc_z[3], sx[3], sy[3];
    for (int i = 0; i < 3; i++) {
        if (!sw_vertex_is_finite(&triangle[i]) || !(triangle[i].clip[3] > 0.0f)) return;
        inv_w[i] = 1.0f / triangle[i].clip[3];
        if (!isfinite(inv_w[i])) return;
        ndc_x[i] = triangle[i].clip[0] * inv_w[i];
        ndc_y[i] = triangle[i].clip[1] * inv_w[i];
        ndc_z[i] = triangle[i].clip[2] * inv_w[i];
        if (!isfinite(ndc_x[i]) || !isfinite(ndc_y[i]) || !isfinite(ndc_z[i])) return;
        sx[i] = (ndc_x[i] * 0.5f + 0.5f) * (float)size;
        sy[i] = (1.0f - (ndc_y[i] * 0.5f + 0.5f)) * (float)size;
        if (!isfinite(sx[i]) || !isfinite(sy[i])) return;
    }
    float min_screen_x = fminf(fminf(sx[0], sx[1]), sx[2]);
    float max_screen_x = fmaxf(fmaxf(sx[0], sx[1]), sx[2]);
    float min_screen_y = fminf(fminf(sy[0], sy[1]), sy[2]);
    float max_screen_y = fmaxf(fmaxf(sy[0], sy[1]), sy[2]);
    if (max_screen_x < 0.0f || min_screen_x >= (float)size ||
        max_screen_y < 0.0f || min_screen_y >= (float)size) return;
    int minx = (int)floorf(fmaxf(min_screen_x, 0.0f));
    int maxx = (int)ceilf(fminf(max_screen_x, (float)(size - 1)));
    int miny = (int)floorf(fmaxf(min_screen_y, 0.0f));
    int maxy = (int)ceilf(fminf(max_screen_y, (float)(size - 1)));
    if (minx > maxx || miny > maxy) return;

    double v0x = (double)sx[1] - sx[0], v0y = (double)sy[1] - sy[0];
    double v1x = (double)sx[2] - sx[0], v1y = (double)sy[2] - sy[0];
    double area = v0x * v1y - v0y * v1x;
    double denominator = area * area;
    if (!isfinite(denominator) || fabs(denominator) < 1e-12) return;
    double edge0_row = v1x * ((double)miny + 0.5 - sy[0]) -
                       v1y * ((double)minx + 0.5 - sx[0]);
    double edge1_row = v0x * ((double)miny + 0.5 - sy[0]) -
                       v0y * ((double)minx + 0.5 - sx[0]);
    for (int y = miny; y <= maxy; ++y, edge0_row += v1x, edge1_row += v0x) {
        double edge0 = edge0_row, edge1 = edge1_row;
        for (int x = minx; x <= maxx; ++x, edge0 -= v1y, edge1 -= v0y) {
            double lw1 = -edge0 / area;
            double lw2 = edge1 / area;
            double lw0 = 1.0 - lw1 - lw2;
            if (!isfinite(lw0) || !isfinite(lw1) || !isfinite(lw2) ||
                lw0 < -0.001 || lw1 < -0.001 || lw2 < -0.001) continue;
            float depth = (float)(lw0 * ndc_z[0] + lw1 * ndc_z[1] + lw2 * ndc_z[2]);
            if (!isfinite(depth)) continue;
            float depth01 = depth * 0.5f + 0.5f;
            if (depth01 < 0.0f || depth01 > 1.0f) continue;
            int idx = y * size + x;
            if (depth01 < backend->shadow_map[idx]) backend->shadow_map[idx] = depth01;
        }
    }
}

/* Render scene depth from the shadow-casting directional light. Runs at the
 * start of the frame so receivers always sample a complete map. */
static void sw_render_shadow_pass(m3_software* backend, const m3_frame* frame) {
    if (!backend || !frame || !frame->shadow_pass || !frame->shadows.enabled) return;
    int size = frame->shadows.map_size;
    if (size < M3_SHADOW_MIN_MAP_SIZE) size = M3_SHADOW_MIN_MAP_SIZE;
    if (size > M3_SHADOW_MAX_MAP_SIZE) size = M3_SHADOW_MAX_MAP_SIZE;
    if (backend->shadow_size != size) {
        float* map = realloc(backend->shadow_map, sizeof(float) * (size_t)size * (size_t)size);
        if (!map) return;
        backend->shadow_map = map;
        backend->shadow_size = size;
    }
    if (!backend->shadow_map) return;
    size_t count = (size_t)size * (size_t)size;
    for (size_t i = 0; i < count; i++) backend->shadow_map[i] = 1.0f;

    m3_mat4 view_proj = m3_mat4_multiply(frame->shadow_proj, frame->shadow_view);
    for (size_t di = 0; di < frame->draw_count; di++) {
        const m3_draw_item* draw = &frame->draws[di];
        if (!draw->cast_shadows || !draw->mesh) continue;
        const m3_vec3* positions = m3_mesh_positions(draw->mesh);
        const uint32_t* indices = m3_mesh_indices(draw->mesh);
        size_t vertex_count = m3_mesh_vertex_count(draw->mesh);
        size_t index_count = m3_mesh_index_count(draw->mesh);
        if (!positions || !indices || vertex_count == 0 || index_count == 0 ||
            vertex_count > M3_MAX_VERTICES) continue;
        m3_mat4 mvp = m3_mat4_multiply(view_proj, draw->model);
        float (*clips)[4] = sw_clip_storage(backend, vertex_count);
        if (clips) {
            for (size_t v = 0; v < vertex_count; v++)
                sw_clip_transform(mvp, positions[v], clips[v]);
            for (size_t t = 0; t + 2 < index_count; t += 3) {
                uint32_t tri_indices[3] = { indices[t], indices[t + 1], indices[t + 2] };
                if (tri_indices[0] >= vertex_count || tri_indices[1] >= vertex_count ||
                    tri_indices[2] >= vertex_count) continue;
                sw_vertex tri[3] = {0};
                for (int k = 0; k < 3; k++) {
                    memcpy(tri[k].clip, clips[tri_indices[k]], sizeof(tri[k].clip));
                    tri[k].alpha = 1.0f;
                }
                sw_vertex polygon[SW_CLIP_MAX_VERTICES];
                size_t polygon_count = sw_clip_triangle(tri, polygon);
                if (polygon_count < 3) continue;
                for (size_t i = 1; i + 1 < polygon_count; i++) {
                    sw_vertex clipped[3] = { polygon[0], polygon[i], polygon[i + 1] };
                    sw_rasterize_shadow_triangle(backend, size, clipped);
                }
            }
        }
    }
}

static void sw_submit(void* backend_ptr, const m3_frame* frame, const m3_draw_item* draw,
                      void* geometry_ptr, void* shader_ptr) {
    m3_software* backend = (m3_software*)backend_ptr;
    sw_geometry* geometry = (sw_geometry*)geometry_ptr;
    sw_shader* shader = (sw_shader*)shader_ptr;
    if (!backend || !backend->buffer || !backend->zbuffer || !frame || !draw ||
        !geometry || !shader) return;
    const m3_material* material = draw->material;
    if (!material) return;
    m3_vec3 diffuse = m3_material_diffuse(material);
    m3_vec3 emissive = m3_material_emissive(material);
    const m3_texture* texture = geometry->uvs ? m3_material_texture(material) : NULL;

    /* composite = proj * view * model */
    m3_mat4 view_model = m3_mat4_multiply(frame->view, draw->model);
    m3_mat4 composite = m3_mat4_multiply(frame->proj, view_model);
    m3_mat4 normal_mat = m3_mat4_normal_matrix(draw->model);

    /* Camera world position (translation of inverse(view)) for specular. */
    m3_vec3 camera_pos = M3_VEC3(0.0f, 0.0f, 0.0f);
    m3_mat4 inv_view;
    if (m3_mat4_inverse(frame->view, &inv_view))
        camera_pos = m3_mat4_translation_of(inv_view);
    const m3_vec3 spec_color = m3_material_specular(material);
    const float spec_strength = m3_material_specular_strength(material);
    const float shininess = m3_material_shininess(material);

    /* Shadow map state for this draw (receivers only; unlit draws ignore
       shadows because they have no lighting terms to attenuate). */
    int shadow_light = -1;
    sw_shadow_ctx shadow_ctx;
    const sw_shadow_ctx* shadow = NULL;
    if (frame->shadow_pass && frame->shadows.enabled && draw->receive_shadows &&
        shader->mode != M3_SHADING_UNLIT && backend->shadow_map && backend->shadow_size > 0) {
        size_t nd = frame->lights.directional_count;
        if (nd > M3_MAX_DIRECTIONAL_LIGHTS) nd = M3_MAX_DIRECTIONAL_LIGHTS;
        int li = frame->shadows.light_index;
        if (li >= 0 && (size_t)li < nd) {
            shadow_light = li;
            shadow_ctx.map = backend->shadow_map;
            shadow_ctx.size = backend->shadow_size;
            shadow_ctx.view_proj = m3_mat4_multiply(frame->shadow_proj, frame->shadow_view);
            shadow_ctx.bias = frame->shadows.bias;
            shadow_ctx.pcf_samples = frame->shadows.pcf_samples;
            shadow = &shadow_ctx;
        }
    }

    int width = backend->width, height = backend->height;
    if (width <= 0 || height <= 0) return;

    size_t vertex_count = geometry->vertex_count;
    float (*clips)[4] = sw_clip_storage(backend, vertex_count);
    if (!clips) return;
    for (size_t i = 0; i < vertex_count; i++)
        sw_clip_transform(composite, geometry->positions[i], clips[i]);

    for (size_t t = 0; t + 2 < geometry->index_count; t += 3) {
        uint32_t indices[3] = {
            geometry->indices[t], geometry->indices[t + 1], geometry->indices[t + 2]
        };
        if (indices[0] >= vertex_count || indices[1] >= vertex_count ||
            indices[2] >= vertex_count) continue;

        sw_vertex triangle[3] = {0};
        int valid = 1;
        for (int k = 0; k < 3; k++) {
            uint32_t index = indices[k];
            memcpy(triangle[k].clip, clips[index], sizeof(triangle[k].clip));
            triangle[k].alpha = geometry->alphas ? geometry->alphas[index] : 1.0f;
            if (geometry->uvs) {
                triangle[k].uv[0] = geometry->uvs[(size_t)index * 2];
                triangle[k].uv[1] = geometry->uvs[(size_t)index * 2 + 1];
            }
            for (int c = 0; c < 4; c++)
                if (!isfinite(triangle[k].clip[c])) valid = 0;
            if (!isfinite(triangle[k].uv[0]) || !isfinite(triangle[k].uv[1])) valid = 0;
        }
        if (!valid) continue;

        /* Shade original vertices first. The clipping stage then interpolates
           these varyings at each generated near-plane vertex. */
        if (shader->mode == M3_SHADING_UNLIT) {
            for (int k = 0; k < 3; k++) {
                uint32_t index = indices[k];
                float vc[3] = {1.0f, 1.0f, 1.0f};
                if (geometry->colors) {
                    vc[0] = geometry->colors[(size_t)index * 3];
                    vc[1] = geometry->colors[(size_t)index * 3 + 1];
                    vc[2] = geometry->colors[(size_t)index * 3 + 2];
                }
                triangle[k].color[0] = diffuse.x * vc[0] + emissive.x;
                triangle[k].color[1] = diffuse.y * vc[1] + emissive.y;
                triangle[k].color[2] = diffuse.z * vc[2] + emissive.z;
            }
        } else if (shader->mode == M3_SHADING_FLAT) {
            m3_vec3 local_pos[3] = {
                geometry->positions[indices[0]],
                geometry->positions[indices[1]],
                geometry->positions[indices[2]]
            };
            m3_vec3 edge1 = m3_vec3_sub(local_pos[1], local_pos[0]);
            m3_vec3 edge2 = m3_vec3_sub(local_pos[2], local_pos[0]);
            m3_vec3 local_normal = m3_vec3_cross(edge1, edge2);
            m3_vec3 world_normal = m3_mat4_transform_direction(normal_mat, local_normal);
            m3_vec3 n;
            if (!m3_vec3_normalize(world_normal, &n)) n = M3_VEC3(0.0f, 1.0f, 0.0f);
            m3_vec3 centroid=M3_VEC3((local_pos[0].x+local_pos[1].x+local_pos[2].x)/3.0f,
                                     (local_pos[0].y+local_pos[1].y+local_pos[2].y)/3.0f,
                                     (local_pos[0].z+local_pos[1].z+local_pos[2].z)/3.0f);
            m3_vec3 world_pos=m3_mat4_transform_point(draw->model,centroid);
            m3_vec3 view_dir;
            if(!m3_vec3_normalize(m3_vec3_sub(camera_pos,world_pos),&view_dir)) view_dir=M3_VEC3(0,0,1);
            float intensity[3], specular[3];
            sw_light_rgb(&frame->lights,n,world_pos,view_dir,spec_color,spec_strength,shininess,intensity,specular);
            for(int k=0;k<3;k++) {
                triangle[k].color[0]=diffuse.x*intensity[0]+specular[0]+emissive.x;
                triangle[k].color[1]=diffuse.y*intensity[1]+specular[1]+emissive.y;
                triangle[k].color[2]=diffuse.z*intensity[2]+specular[2]+emissive.z;
            }
            if (shadow) {
                float white[3] = { 1.0f, 1.0f, 1.0f };
                float contrib[3];
                sw_light_shadow_contrib(&frame->lights, shadow_light, n, view_dir, diffuse,
                                        spec_color, spec_strength, shininess, white, contrib);
                for (int k = 0; k < 3; k++) {
                    triangle[k].world[0] = world_pos.x;
                    triangle[k].world[1] = world_pos.y;
                    triangle[k].world[2] = world_pos.z;
                    triangle[k].direct[0] = contrib[0];
                    triangle[k].direct[1] = contrib[1];
                    triangle[k].direct[2] = contrib[2];
                }
            }
        } else {
            for (int k = 0; k < 3; k++) {
                uint32_t index = indices[k];
                const m3_vec3* local_normal_s = geometry->normals ? &geometry->normals[index] : NULL;
                m3_vec3 local_normal;
                if (local_normal_s) {
                    local_normal = *local_normal_s;
                } else {
                    m3_vec3 edge1 = m3_vec3_sub(geometry->positions[indices[1]],
                                                geometry->positions[indices[0]]);
                    m3_vec3 edge2 = m3_vec3_sub(geometry->positions[indices[2]],
                                                geometry->positions[indices[0]]);
                    local_normal = m3_vec3_cross(edge1, edge2);
                }
                m3_vec3 world_normal = m3_mat4_transform_direction(normal_mat, local_normal);
                m3_vec3 n;
                if (!m3_vec3_normalize(world_normal, &n)) n = M3_VEC3(0.0f, 1.0f, 0.0f);
                m3_vec3 world_pos=m3_mat4_transform_point(draw->model,geometry->positions[index]);
                m3_vec3 view_dir;
                if(!m3_vec3_normalize(m3_vec3_sub(camera_pos,world_pos),&view_dir)) view_dir=M3_VEC3(0,0,1);
                float intensity[3], specular[3];
                sw_light_rgb(&frame->lights,n,world_pos,view_dir,spec_color,spec_strength,shininess,intensity,specular);
                float vertex_color[3] = {1.0f, 1.0f, 1.0f};
                if (geometry->colors) {
                    vertex_color[0] = geometry->colors[(size_t)index * 3];
                    vertex_color[1] = geometry->colors[(size_t)index * 3 + 1];
                    vertex_color[2] = geometry->colors[(size_t)index * 3 + 2];
                }
                triangle[k].color[0] = diffuse.x * intensity[0] * vertex_color[0] + specular[0] + emissive.x;
                triangle[k].color[1] = diffuse.y * intensity[1] * vertex_color[1] + specular[1] + emissive.y;
                triangle[k].color[2] = diffuse.z * intensity[2] * vertex_color[2] + specular[2] + emissive.z;
                if (shadow) {
                    triangle[k].world[0] = world_pos.x;
                    triangle[k].world[1] = world_pos.y;
                    triangle[k].world[2] = world_pos.z;
                    float contrib[3];
                    sw_light_shadow_contrib(&frame->lights, shadow_light, n, view_dir, diffuse,
                                            spec_color, spec_strength, shininess, vertex_color, contrib);
                    triangle[k].direct[0] = contrib[0];
                    triangle[k].direct[1] = contrib[1];
                    triangle[k].direct[2] = contrib[2];
                }
            }
        }

        /* Preserve legacy flat shading: vertex colors only modulate flat draws
           when a texture is present. */
        if (texture && shader->mode == M3_SHADING_FLAT && geometry->colors) {
            for (int k = 0; k < 3; k++) {
                size_t color_index = (size_t)indices[k] * 3;
                for (int c = 0; c < 3; c++) {
                    triangle[k].color[c] *= geometry->colors[color_index + (size_t)c];
                    triangle[k].direct[c] *= geometry->colors[color_index + (size_t)c];
                }
            }
        }

        sw_vertex polygon[SW_CLIP_MAX_VERTICES];
        size_t polygon_count = sw_clip_triangle(triangle, polygon);
        if (polygon_count < 3) continue;

        /* The clipped convex polygon is triangulated as a fan. */
        for (size_t i = 1; i + 1 < polygon_count; i++) {
            sw_vertex clipped_triangle[3] = {polygon[0], polygon[i], polygon[i + 1]};
            sw_rasterize_triangle(backend, width, height, texture,
                                  m3_material_blend_mode(material),
                                  m3_material_opacity(material), clipped_triangle, shadow);
        }
    }
}

/* ------------------------------------------------------------------ */
/* Frame management                                                    */
/* ------------------------------------------------------------------ */

static void sw_end_frame(void* backend_ptr, const m3_frame* frame) {
    (void)backend_ptr;
    (void)frame;
    /* nothing to finalize: the framebuffer is valid for inspection/export */
    (void)0;
}

/* ------------------------------------------------------------------ */
/* Lifecycle                                                           */
/* ------------------------------------------------------------------ */

static void* sw_create(void* user, const m3_renderer_caps* caps) {
    (void)user; (void)caps;
    m3_software* backend = calloc(1, sizeof(m3_software));
    if (!backend) return NULL;
    backend->width = 0;
    backend->height = 0;
    backend->clear_r = 0.03f;
    backend->clear_g = 0.03f;
    backend->clear_b = 0.04f;
    backend->buffer = NULL;
    backend->zbuffer = NULL;
    return (void*)backend;
}

static void sw_destroy(void* backend_ptr) {
    m3_software* backend = (m3_software*)backend_ptr;
    if (!backend) return;
    free(backend->buffer);
    free(backend->zbuffer);
    free(backend->clips);
    free(backend->shadow_map);
    free(backend);
}

static bool sw_set_viewport(void* backend_ptr, int32_t x, int32_t y, int32_t w, int32_t h) {
    (void)x; (void)y;
    m3_software* backend = (m3_software*)backend_ptr;
    if (!backend) return false;
    if (w <= 0 || h <= 0 ||
        w > M3_MAX_VIEWPORT_DIMENSION || h > M3_MAX_VIEWPORT_DIMENSION ||
        (uint64_t)w * (uint64_t)h > (uint64_t)M3_MAX_VIEWPORT_PIXELS) return false;
    /* Runtime resize to the same size keeps the existing buffers and
     * contents: no allocation, no flicker. */
    if (w == backend->width && h == backend->height && backend->buffer && backend->zbuffer)
        return true;
    int n = w * h;
    float* buffer = malloc(sizeof(float) * 3 * n);
    float* zbuffer = malloc(sizeof(float) * n);
    if (!buffer || !zbuffer) { free(buffer); free(zbuffer); return false; }
    free(backend->buffer);
    free(backend->zbuffer);
    backend->buffer = buffer;
    backend->zbuffer = zbuffer;
    backend->width = w;
    backend->height = h;
    /* A viewport is a valid framebuffer even before the first draw. Initialize
     * it to the same clear color/depth used by sw_begin_frame so an early
     * readback never exposes uninitialized memory. */
    for (int i = 0; i < n; ++i) {
        buffer[i * 3] = backend->clear_r;
        buffer[i * 3 + 1] = backend->clear_g;
        buffer[i * 3 + 2] = backend->clear_b;
        zbuffer[i] = 2.0f;
    }
    return true;
}

static void* sw_create_geometry(void* backend_ptr, const m3_mesh* mesh) {
    (void)backend_ptr;
    return sw_geometry_create(mesh);
}

static void sw_destroy_geometry(void* backend_ptr, void* geometry) {
    (void)backend_ptr;
    sw_geometry_destroy((sw_geometry*)geometry);
}

static void* sw_create_shader(void* backend_ptr, m3_shading_mode mode) {
    (void)backend_ptr;
    if (mode != M3_SHADING_FLAT && mode != M3_SHADING_GOURAUD && mode != M3_SHADING_UNLIT) return NULL;
    sw_shader* shader = malloc(sizeof(sw_shader));
    if (!shader) return NULL;
    shader->mode = mode;
    return shader;
}

static void sw_destroy_shader(void* backend_ptr, void* shader) {
    (void)backend_ptr;
    free(shader);
}

/* ------------------------------------------------------------------ */
/* Interface                                                           */
/* ------------------------------------------------------------------ */

const m3_renderer_interface m3_software_renderer = {
    .create = sw_create,
    .destroy = sw_destroy,
    .set_viewport = sw_set_viewport,
    .create_geometry = sw_create_geometry,
    .destroy_geometry = sw_destroy_geometry,
    .create_shader = sw_create_shader,
    .destroy_shader = sw_destroy_shader,
    .begin_frame = sw_begin_frame,
    .submit = sw_submit,
    .end_frame = sw_end_frame,
};

const m3_renderer_interface* m3_software_renderer_get_interface(void) {
    return &m3_software_renderer;
}

/* ------------------------------------------------------------------ */
/* Public helpers                                                      */
/* ------------------------------------------------------------------ */

m3_software* m3_software_create(void) { return (m3_software*)sw_create(NULL, NULL); }
void m3_software_destroy(m3_software* backend) { sw_destroy(backend); }

size_t m3_software_viewport_size(const m3_software* backend, int* w, int* h) {
    if (!backend) return 0;
    if (w) *w = backend->width;
    if (h) *h = backend->height;
    return (size_t)backend->width * backend->height;
}

int m3_software_get_pixel(const m3_software* backend, int x, int y, float rgb[3]) {
    if (!backend || x < 0 || y < 0 || x >= backend->width || y >= backend->height) return 0;
    int idx = y * backend->width + x;
    rgb[0] = backend->buffer[idx * 3 + 0];
    rgb[1] = backend->buffer[idx * 3 + 1];
    rgb[2] = backend->buffer[idx * 3 + 2];
    return 1;
}

int m3_software_read_rgba(const m3_software* backend, uint8_t* out_rgba,
                          int width, int height) {
    if (!backend || !out_rgba || width <= 0 || height <= 0 ||
        width != backend->width || height != backend->height || !backend->buffer)
        return 0;
    size_t row_bytes = (size_t)width * 4;
    if ((size_t)height > SIZE_MAX / row_bytes) return 0;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const float* source = backend->buffer +
                ((size_t)y * (size_t)width + (size_t)x) * 3;
            uint8_t* pixel = out_rgba + (size_t)y * row_bytes + (size_t)x * 4;
            pixel[0] = (uint8_t)(sw_clamp01(source[0]) * 255.0f);
            pixel[1] = (uint8_t)(sw_clamp01(source[1]) * 255.0f);
            pixel[2] = (uint8_t)(sw_clamp01(source[2]) * 255.0f);
            pixel[3] = 255;
        }
    }
    return 1;
}

size_t m3_software_nontrivial_pixel_count(const m3_software* backend) {
    if (!backend || !backend->buffer) return 0;
    size_t count = 0;
    int n = backend->width * backend->height;
    for (int i = 0; i < n; i++) {
        float r = backend->buffer[i * 3 + 0];
        float g = backend->buffer[i * 3 + 1];
        float b = backend->buffer[i * 3 + 2];
        if (fabsf(r - backend->clear_r) > 0.02f || fabsf(g - backend->clear_g) > 0.02f ||
            fabsf(b - backend->clear_b) > 0.02f)
            count++;
    }
    return count;
}

int m3_software_write_ppm(const m3_software* backend, const char* path) {
    if (!backend || !path || !backend->buffer) return 0;
    FILE* f = fopen(path, "wb");
    if (!f) return 0;
    fprintf(f, "P6\n%d %d\n255\n", backend->width, backend->height);
    int n = backend->width * backend->height;
    for (int i = 0; i < n; i++) {
        uint8_t r = (uint8_t)(sw_clamp01(backend->buffer[i * 3 + 0]) * 255.0f);
        uint8_t g = (uint8_t)(sw_clamp01(backend->buffer[i * 3 + 1]) * 255.0f);
        uint8_t b = (uint8_t)(sw_clamp01(backend->buffer[i * 3 + 2]) * 255.0f);
        fwrite(&r, 1, 1, f);
        fwrite(&g, 1, 1, f);
        fwrite(&b, 1, 1, f);
    }
    fclose(f);
    return 1;
}

int m3_software_shadow_map_size(const m3_software* backend) {
    return (backend && backend->shadow_map) ? backend->shadow_size : 0;
}

int m3_software_read_shadow_map(const m3_software* backend, float* out_depth, int size) {
    if (!backend || !out_depth || !backend->shadow_map || size <= 0 ||
        size != backend->shadow_size) return 0;
    memcpy(out_depth, backend->shadow_map, sizeof(float) * (size_t)size * (size_t)size);
    return 1;
}
