/*
 * m3_light.h - Mini3 deterministic diffuse lighting model.
 * Colors are linear RGB and may exceed 1 for HDR-like intensities. Directions
 * and positions are in world space. The software backend clamps only at output.
 */
#ifndef M3_LIGHT_H
#define M3_LIGHT_H
#include "mini3/m3_math.h"
#include <stddef.h>
#define M3_MAX_DIRECTIONAL_LIGHTS 4
#define M3_MAX_POINT_LIGHTS 8

typedef struct { m3_vec3 direction; /* surface -> light, world space */ m3_vec3 color; } m3_directional_light;
typedef struct {
    m3_vec3 position; /* world space */
    m3_vec3 color;
    float constant_attenuation;
    float linear_attenuation;
    float quadratic_attenuation;
} m3_point_light;
typedef struct {
    size_t directional_count;
    m3_directional_light directional[M3_MAX_DIRECTIONAL_LIGHTS];
    m3_vec3 ambient;
    size_t point_count;
    m3_point_light point[M3_MAX_POINT_LIGHTS];
} m3_lighting;

/* Initializes no lights and black ambient (preserving legacy output). */
void m3_lighting_init(m3_lighting* lighting);
void m3_lighting_set_ambient(m3_lighting* lighting, m3_vec3 color);
/* Direction points from the surface toward the light and is normalized. */
int m3_lighting_add_directional(m3_lighting* lighting, m3_vec3 direction, m3_vec3 color);
/* Attenuation is 1/(constant + linear*d + quadratic*d*d). At least one
 * coefficient must be positive; invalid values are rejected. */
int m3_lighting_add_point(m3_lighting* lighting, m3_vec3 position, m3_vec3 color,
                          float constant_attenuation, float linear_attenuation,
                          float quadratic_attenuation);
#endif
