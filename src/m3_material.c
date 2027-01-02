/*
 * m3_material.c - Mini3 material implementation.
 */
#include "mini3/m3_material.h"
#include <math.h>
#include <stdlib.h>
#include <math.h>

struct m3_material {
    m3_vec3 diffuse;
    m3_shading_mode mode;
    m3_vec3 emissive;
    const m3_texture* texture;
    m3_blend_mode blend_mode;
    float opacity;
    m3_vec3 specular;
    float specular_strength;
    float shininess;
    int cast_shadows;
    int receive_shadows;
};

m3_material* m3_material_create(m3_vec3 diffuse, m3_shading_mode mode) {
    if (mode != M3_SHADING_FLAT && mode != M3_SHADING_GOURAUD && mode != M3_SHADING_UNLIT) return NULL;
    m3_material* material = malloc(sizeof(m3_material));
    if (!material) return NULL;
    material->diffuse = diffuse;
    material->mode = mode;
    material->emissive = M3_VEC3(0.0f, 0.0f, 0.0f);
    material->texture = NULL;
    material->specular = M3_VEC3(0.0f, 0.0f, 0.0f);
    material->specular_strength = 0.0f;
    material->shininess = M3_MATERIAL_DEFAULT_SHININESS;
    material->blend_mode = M3_BLEND_OPAQUE;
    material->opacity = 1.0f;
    material->specular = M3_VEC3(0.0f, 0.0f, 0.0f);
    material->specular_strength = 0.0f;
    material->shininess = M3_MATERIAL_DEFAULT_SHININESS;
    material->cast_shadows = 1;
    material->receive_shadows = 1;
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

void m3_material_set_cast_shadows(m3_material* material, int enabled) {
    if (material) material->cast_shadows = enabled ? 1 : 0;
}
int m3_material_cast_shadows(const m3_material* material) {
    return material ? material->cast_shadows : 0;
}
void m3_material_set_receive_shadows(m3_material* material, int enabled) {
    if (material) material->receive_shadows = enabled ? 1 : 0;
}
int m3_material_receive_shadows(const m3_material* material) {
    return material ? material->receive_shadows : 0;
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

void m3_material_set_specular(m3_material* material, m3_vec3 color) {
    if (!material) return;
    if (!isfinite(color.x) || !isfinite(color.y) || !isfinite(color.z)) return;
    material->specular = color;
}
m3_vec3 m3_material_specular(const m3_material* material) {
    return material ? material->specular : M3_VEC3(0.0f, 0.0f, 0.0f);
}
void m3_material_set_specular_strength(m3_material* material, float strength) {
    if (!material || !isfinite(strength) || strength < 0.0f) return;
    material->specular_strength = strength;
}
float m3_material_specular_strength(const m3_material* material) {
    return material ? material->specular_strength : 0.0f;
}
void m3_material_set_shininess(m3_material* material, float shininess) {
    if (!material || !isfinite(shininess)) return;
    material->shininess = shininess < 1.0f ? 1.0f : shininess;
}
float m3_material_shininess(const m3_material* material) {
    return material ? material->shininess : M3_MATERIAL_DEFAULT_SHININESS;
}
