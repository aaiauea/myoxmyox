/* Backend-independent sky/environment description. Cubemap face textures are
 * borrowed and must remain alive while the skybox/frame is used. */
#ifndef M3_SKYBOX_H
#define M3_SKYBOX_H
#include "mini3/m3_texture.h"
#include "mini3/m3_math.h"
typedef struct m3_skybox m3_skybox;
typedef enum { M3_CUBEMAP_POSITIVE_X=0, M3_CUBEMAP_NEGATIVE_X, M3_CUBEMAP_POSITIVE_Y,
               M3_CUBEMAP_NEGATIVE_Y, M3_CUBEMAP_POSITIVE_Z, M3_CUBEMAP_NEGATIVE_Z } m3_cubemap_face;
/* Solid and vertical-gradient environment constructors. */
m3_skybox* m3_skybox_create_solid(m3_vec3 color);
m3_skybox* m3_skybox_create_gradient(m3_vec3 bottom, m3_vec3 top);
/* Face order: +X, -X, +Y, -Y, +Z, -Z. All six faces must be square textures. */
m3_skybox* m3_skybox_create_cubemap(const m3_texture* const faces[6]);
void m3_skybox_destroy(m3_skybox* skybox);
/* Rotates the environment in world space; identity by default. */
void m3_skybox_set_rotation(m3_skybox* skybox, m3_quat rotation);
m3_quat m3_skybox_rotation(const m3_skybox* skybox);
/* Sample along a normalized world-space ray. RGB output, no allocation. */
int m3_skybox_sample(const m3_skybox* skybox, m3_vec3 world_direction, float rgb[3]);
#endif
