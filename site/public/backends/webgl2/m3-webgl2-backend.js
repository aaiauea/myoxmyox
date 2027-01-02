/*
 * m3-webgl2-backend.js - Mini3 WebGL2 backend (browser reference implementation)
 *
 * Implements the same renderer contract as the native backends, but on top of
 * the browser's WebGL2. It is intentionally small and readable — the WebGL 2
 * mechanics themselves are the reference for writing other backends.
 *
 * Context state contract:
 *   This backend owns the WebGL context state while in use, including during
 *   resource setup. Calls may overwrite texture/buffer/VAO/program bindings,
 *   the active texture unit and render state; they do not save/restore shared
 *   context state. External GL users must restore default pixel-unpack state
 *   before uploads (UNPACK_ALIGNMENT may differ), and reestablish their own
 *   state afterward. createTexture temporarily sets/restores UNPACK_ALIGNMENT
 *   for tightly packed RGB rows; that is not a general state-preservation API.
 *
 * Design:
 *   - flat shading: fragment-shader face normal via dFdx/dFdy (ES 3.00)
 *   - Gouraud shading: per-vertex lighting in the vertex shader
 *   - per-draw uniforms (model, viewProj, normal matrix, lights) uploaded
 *   - shaders are cached per shading mode and created lazily
 *
 * This backend is NOT wired to the C core inside this demo; it is written
 * against the same contract. The demo JS scene is the browser-side mirror of
 * the native demo. (A wasm build of the C core provides the Rust/C-native
 * equivalent — see docs/WEBGL2_DEMO.md.)
 */

export const TEXTURE_FORMAT = Object.freeze({ RGB8: 'rgb8', RGBA8: 'rgba8' });
export const TEXTURE_FILTER = Object.freeze({ NEAREST: 'nearest', LINEAR: 'linear' });
export const TEXTURE_WRAP = Object.freeze({ REPEAT: 'repeat', CLAMP: 'clamp' });

export const SHADING = Object.freeze({ FLAT: 'flat', GOURAUD: 'gouraud', UNLIT: 'unlit' });
export const BLEND = Object.freeze({ OPAQUE: 0, ALPHA: 1 });

/* ================================================================== */
/* Shaders (GLSL ES 3.00)                                              */
/* ================================================================== */

const MAX_DIRECTIONAL = 4;
const MAX_POINT = 8;
const MAX_PCF_SAMPLES = 4;

/* Directional shadow map uniforms and lookup. Mirrors the software backend:
 * an orthographic light-space matrix maps world positions to NDC and depth is
 * normalized to 0..1. Fragments outside the light frustum count as lit. */
const SHADOW_UNIFORMS_GLSL = `
uniform bool uShadowEnabled;
uniform sampler2D uShadowMap;
uniform mat4 uShadowViewProj;
uniform float uShadowBias;
uniform int uShadowPCF;
uniform vec2 uShadowTexelSize;
uniform int uShadowLightIndex;
`;
const SHADOW_FUNC_GLSL = `
float computeShadow(vec3 worldPos) {
    if (!uShadowEnabled) return 1.0;
    vec3 lp = (uShadowViewProj * vec4(worldPos, 1.0)).xyz;
    if (lp.x < -1.0 || lp.x > 1.0 || lp.y < -1.0 || lp.y > 1.0 || lp.z < -1.0 || lp.z > 1.0) return 1.0;
    vec2 uv = lp.xy * 0.5 + 0.5;
    float fragDepth = lp.z * 0.5 + 0.5;
    int k = uShadowPCF < 1 ? 1 : uShadowPCF;
    int halfK = k / 2;
    float lit = 0.0;
    float total = 0.0;
    for (int dy = -${MAX_PCF_SAMPLES}; dy <= ${MAX_PCF_SAMPLES}; dy++) {
        if (dy < -halfK || dy >= -halfK + k) continue;
        for (int dx = -${MAX_PCF_SAMPLES}; dx <= ${MAX_PCF_SAMPLES}; dx++) {
            if (dx < -halfK || dx >= -halfK + k) continue;
            vec2 suv = clamp(uv + vec2(float(dx), float(dy)) * uShadowTexelSize, 0.0, 1.0);
            float mapDepth = texture(uShadowMap, suv).r;
            lit += (fragDepth - uShadowBias > mapDepth) ? 0.0 : 1.0;
            total += 1.0;
        }
    }
    return total > 0.0 ? lit / total : 1.0;
}
`;

/* Shared lighting GLSL. Evaluates ambient + Lambert diffuse + Blinn-Phong
 * specular for up to 4 directional and 8 attenuated point lights. Mirrors the
 * software backend's terms; a zero specular strength preserves the legacy
 * diffuse-only output exactly. */
const LIGHTING_GLSL = `
uniform vec3 uAmbient;
uniform int uDirCount;
uniform vec3 uDirDir[${MAX_DIRECTIONAL}];
uniform vec3 uDirColor[${MAX_DIRECTIONAL}];
uniform int uPointCount;
uniform vec3 uPointPos[${MAX_POINT}];
uniform vec3 uPointColor[${MAX_POINT}];
uniform vec3 uPointAtten[${MAX_POINT}];
uniform vec3 uSpecular;
uniform float uSpecStrength;
uniform float uShininess;

void accumulateLight(vec3 n, vec3 worldPos, vec3 cameraPos, vec3 l, vec3 color, float attenuation,
                     inout vec3 diffuse, inout vec3 specular) {
    float ndl = dot(n, l);
    if (ndl > 0.0) {
        diffuse += ndl * color * attenuation;
        if (uSpecStrength > 0.0) {
            vec3 v = normalize(cameraPos - worldPos);
            vec3 h = normalize(l + v);
            float ndh = max(dot(n, h), 0.0);
            specular += pow(ndh, uShininess) * uSpecStrength * attenuation * color * uSpecular;
        }
    }
}

void computeLighting(vec3 n, vec3 worldPos, vec3 cameraPos, float shadowFactor, out vec3 diffuse, out vec3 specular) {
    diffuse = uAmbient;
    specular = vec3(0.0);
    for (int i = 0; i < ${MAX_DIRECTIONAL}; i++) {
        if (
