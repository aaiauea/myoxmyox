/*
 * m3_material.c - Mini3 material implementation.
 */
#include "mini3/m3_material.h"
#include <math.h>
#include <stdlib.h>

struct m3_material {
    m3_vec3 diffuse;
    m3_shading_mode mode;
    m3_vec3 emissive;
    const m3_texture* texture;
    m3_blend_mode blend_mode;
    float opacity;
};

m3_material* m3_material_create(m3_vec3 diffuse, m3_shading_mode mode) {
    if (mode != M3_SHADING_FLAT && mode != M3_SHADING_GOURAUD && mode != M3_SHADING_UNLIT) return NULL;
    m3_material* material = malloc(sizeof(m3_material));
    if (!material) return NULL;
    material->diffuse = diffuse;
    material->mode = mode;
    material->emissive = M3_VEC3(0.0f, 0.0f, 0.0f);
    material->texture = NULL;
    material->blend_mode = M3_BLEND_OPAQUE;
    material->opacity = 1.0f;
    return material;
}

void m3_material_destroy(m3_material* material) { free(material); }

m3_vec3 m3_material_diffuse(const m3_material* material) {
    return material ? material->diffuse : M3_VEC3(0, 0, 0);
}

m3_shading_mode m3_material_shading(const m3_material* material) {
    return material ? material->mode : M3_SHADING_FLAT;
}

void m3_material_set_emissive(m3_material* material, m3_vec3 color) {
    if (material) material->emissive = color;
}
m3_vec3 m3_material_emissive(const m3_material* material) {
    return material ? material->emissive : M3_VEC3(0,0,0);
}

const char* m3_shading_mode_name(m3_shading_mode mode) {
    switch (mode) {
        case M3_SHADING_FLAT: return "flat";
        case M3_SHADING_GOURAUD: return "gouraud";
        case M3_SHADING_UNLIT: return "unlit";
        default: return "unknown";
    }
}

void m3_material_set_texture(m3_material* material, const m3_texture* texture) {
    if (material) material->texture = texture;
}
const m3_texture* m3_material_texture(const m3_material* material) {
    return material ? material->texture : NULL;
}

void m3_material_set_blend_mode(m3_material* material, m3_blend_mode mode) {
    if (!material) return;
    material->blend_mode = (mode == M3_BLEND_ALPHA) ? M3_BLEND_ALPHA : M3_BLEND_OPAQUE;
}
m3_blend_mode m3_material_blend_mode(const m3_material* material) {
    return material ? material->blend_mode : M3_BLEND_OPAQUE;
}
int m3_material_set_opacity(m3_material* material, float opacity) {
    if (!material || !isfinite(opacity)) return 0;
    material->opacity = opacity < 0.0f ? 0.0f : (opacity > 1.0f ? 1.0f : opacity);
    return 1;
}
float m3_material_opacity(const m3_material* material) {
    return material ? material->opacity : 1.0f;
}
