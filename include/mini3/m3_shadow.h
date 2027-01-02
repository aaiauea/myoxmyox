/*
 * m3_shadow.h - Mini3 directional shadow map settings
 *
 * Shadow maps are optional. When disabled (the default), all backends keep
 * their legacy rendering output exactly. When enabled, a backend renders the
 * scene depth from one directional light's point of view into a square depth
 * map, then uses that map to darken the direct lighting of receivers.
 *
 * The shadow-casting light is chosen by `light_index` from the frame's
 * directional lights. The light-space projection is orthographic and is fit
 * automatically to the world-space bounds of the shadow casters (draw items
 * with cast_shadows enabled). Only that directional light's Lambert diffuse
 * and Blinn-Phong specular terms are shadowed; ambient, emissive, point
 * lights and the other directional lights stay unchanged.
 *
 * Backends implement the depth pass and shadow sampling. The core computes
 * the light-space view/projection matrices in m3_frame_set_shadows().
 */
#ifndef M3_SHADOW_H
#define M3_SHADOW_H

#define M3_SHADOW_DEFAULT_MAP_SIZE 512
#define M3_SHADOW_MIN_MAP_SIZE 16
#define M3_SHADOW_MAX_MAP_SIZE 4096
#define M3_SHADOW_DEFAULT_BIAS 0.002f
#define M3_SHADOW_DEFAULT_PCF_SAMPLES 3
#define M3_SHADOW_MAX_PCF_SAMPLES 8
#define M3_SHADOW_DEFAULT_LIGHT_INDEX 0

typedef struct m3_shadow_settings {
    int   enabled;       /* 0 = off (legacy output), 1 = on */
    int   light_index;   /* directional light that casts; clamped to light count */
    int   map_size;      /* square depth map resolution in texels */
    float bias;          /* normalized depth bias (0..1 range of light-space depth) */
    int   pcf_samples;   /* 1 = hard shadows; >1 = NxN PCF kernel (max 8) */
} m3_shadow_settings;

/* Disabled, light 0, 512 map, bias 0.002, 3x3 PCF (soft). */
void m3_shadow_settings_init(m3_shadow_settings* settings);

/* Validated setters. Return 1 on success, 0 on invalid input (state unchanged). */
int m3_shadow_settings_set_map_size(m3_shadow_settings* settings, int size);
int m3_shadow_settings_set_bias(m3_shadow_settings* settings, float bias);
int m3_shadow_settings_set_pcf_samples(m3_shadow_settings* settings, int samples);

#endif /* M3_SHADOW_H */
