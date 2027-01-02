/*
 * m3_material.h - Mini3 materials and shading modes
 *
 * A material is a tiny bundle of "look" parameters. Three modes are supported
 * (flat/faceted, Gouraud vertex-lit, unlit). Materials carry no shader source
 * or GPU-specific state -- the backend owns shading; the core only passes the
 * mode, colors and borrowed texture through the renderer contract.
 *
 * Lighting terms: ambient + diffuse (per light), Blinn-Phong specular (per
 * light, camera dependent), emissive (independent of lights).
 */
#ifndef M3_MATERIAL_H
#define M3_MATERIAL_H

#include "mini3/m3_math.h"
#include "mini3/m3_texture.h"

typedef enum {
    M3_SHADING_FLAT = 0,   /* faceted: per-face normal */
    M3_SHADING_GOURAUD = 1, /* per-vertex lit, interpolated */
    M3_SHADING_UNLIT = 2   /* unlit: diffuse * vertex color + emissive */
} m3_shading_mode;

/* How a draw's fragment alpha is combined with the framebuffer. Opaque is
 * the historical behavior: the fragment replaces the destination. Alpha
 * blends (SRC_ALPHA, ONE_MINUS_SRC_ALPHA) and does not write depth in the
 * bundled backends, so transparent draws must be submitted after the opaque
 * geometry they cover. Local Myoxmyox extension (particles/decals). */
typedef enum {
    M3_BLEND_OPAQUE = 0,
    M3_BLEND_ALPHA = 1
} m3_blend_mode;

typedef struct m3_material m3_material;

/* diffuse: 0..1 RGB. mode: flat or Gouraud. */
m3_material* m3_material_create(m3_vec3 diffuse, m3_shading_mode mode);
void         m3_material_destroy(m3_material* material);

m3_vec3          m3_material_diffuse(const m3_material* material);
m3_shading_mode  m3_material_shading(const m3_material* material);
/* Additive emission, independent of scene lighting. Defaults to black. */
void m3_material_set_emissive(m3_material* material, m3_vec3 color);
m3_vec3 m3_material_emissive(const m3_material* material);

/* Borrowed reference, initially NULL. No ownership transfer or refcounting.
 * Keep the texture alive until detached from ALL materials and no draw uses it.
 * Destroying a material never destroys its texture. NULL detaches. */
void m3_material_set_texture(m3_material* material, const m3_texture* texture);
const m3_texture* m3_material_texture(const m3_material* material);

/* Shadow participation. Defaults: cast = 1, receive = 1. These flags only
 * matter when shadow mapping is enabled on the frame; with shadows disabled
 * they are ignored and rendering output is unchanged. Node-level flags
 * (m3_node_set_cast_shadows / m3_node_set_receive_shadows) are combined with
 * these when a frame is built from a scene. */
void m3_material_set_cast_shadows(m3_material* material, int enabled);
int  m3_material_cast_shadows(const m3_material* material);
void m3_material_set_receive_shadows(m3_material* material, int enabled);
int  m3_material_receive_shadows(const m3_material* material);

/* ---- Blinn-Phong specular ----
 * Specular is additive on top of the diffuse/ambient/emissive terms and is
 * evaluated against each light's color and the camera view direction. It is
 * off by default (strength 0) so materials created before this feature keep
 * their exact diffuse look. The intent is: an environment where defaults
 * produce no highlight, and a caller opts in with these setters.
 *
 *   specular_color : RGB tint of the highlight (default black)
 *   strength       : scalar multiplier, >= 0 (default 0 = disabled)
 *   shininess      : Blinn-Phong exponent, >= 1 (default 32)
 *
 * Setters clamp/validate: non-finite input is ignored. NULL materials are
 * tolerated by every setter and getter. */
#define M3_MATERIAL_DEFAULT_SHININESS 32.0f
void    m3_material_set_specular(m3_material* material, m3_vec3 color);
m3_vec3 m3_material_specular(const m3_material* material);
void    m3_material_set_specular_strength(m3_material* material, float strength);
float   m3_material_specular_strength(const m3_material* material);
void    m3_material_set_shininess(m3_material* material, float shininess);
float   m3_material_shininess(const m3_material* material);

/* Alpha blending state. Defaults: M3_BLEND_OPAQUE, opacity 1.0 (legacy
 * behavior unchanged). Opacity multiplies per-vertex alpha and texture
 * alpha; it is clamped to [0,1]. Setters tolerate NULL materials. */
void m3_material_set_blend_mode(m3_material* material, m3_blend_mode mode);
m3_blend_mode m3_material_blend_mode(const m3_material* material);
int m3_material_set_opacity(m3_material* material, float opacity); /* 1 ok, 0 invalid */
float m3_material_opacity(const m3_material* material);

/* Human-readable name (e.g. "flat", "gouraud") — useful for shader selection. */
const char*      m3_shading_mode_name(m3_shading_mode mode);

#endif /* M3_MATERIAL_H */
