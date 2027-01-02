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
    m3_material* material = malloc(sizeof(m3_material))
