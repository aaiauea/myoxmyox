/*
 * m3_shadow.c - directional shadow map settings.
 */
#include "mini3/m3_shadow.h"
#include <math.h>

void m3_shadow_settings_init(m3_shadow_settings* settings) {
    if (!settings) return;
    settings->enabled = 0;
    settings->light_index = M3_SHADOW_DEFAULT_LIGHT_INDEX;
    settings->map_size = M3_SHADOW_DEFAULT_MAP_SIZE;
    settings->bias = M3_SHADOW_DEFAULT_BIAS;
    settings->pcf_samples = M3_SHADOW_DEFAULT_PCF_SAMPLES;
}

int m3_shadow_settings_set_map_size(m3_shadow_settings* settings, int size) {
    if (!settings || size < M3_SHADOW_MIN_MAP_SIZE || size > M3_SHADOW_MAX_MAP_SIZE) return 0;
    settings->map_size = size;
    return 1;
}

int m3_shadow_settings_set_bias(m3_shadow_settings* settings, float bias) {
    if (!settings || !isfinite(bias)) return 0;
    settings->bias = bias;
    return 1;
}

int m3_shadow_settings_set_pcf_samples(m3_shadow_settings* settings, int samples) {
    if (!settings || samples < 1 || samples > M3_SHADOW_MAX_PCF_SAMPLES) return 0;
    settings->pcf_samples = samples;
    return 1;
}
