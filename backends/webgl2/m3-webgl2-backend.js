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
const POINT_SHADOW_UNIFORMS_GLSL = `
uniform bool uPointShadowEnabled;
uniform sampler2D uPointShadowMap;
uniform mat4 uPointShadowViewProj;
uniform float uPointShadowBias;
uniform int uPointShadowPCF;
uniform vec2 uPointShadowTexelSize;
uniform int uPointShadowLightIndex;
`;
const POINT_SHADOW_FUNC_GLSL = `
float computePointShadow(vec3 worldPos) {
    if (!uPointShadowEnabled) return 1.0;
    vec3 lp = (uPointShadowViewProj * vec4(worldPos, 1.0)).xyz;
    if (lp.x < -1.0 || lp.x > 1.0 || lp.y < -1.0 || lp.y > 1.0 || lp.z < -1.0 || lp.z > 1.0) return 1.0;
    vec2 uv = lp.xy * 0.5 + 0.5;
    float fragDepth = lp.z * 0.5 + 0.5;
    int k = uPointShadowPCF < 1 ? 1 : uPointShadowPCF;
    int halfK = k / 2;
    float lit = 0.0;
    float total = 0.0;
    for (int dy = -${MAX_PCF_SAMPLES}; dy <= ${MAX_PCF_SAMPLES}; dy++) {
        if (dy < -halfK || dy >= -halfK + k) continue;
        for (int dx = -${MAX_PCF_SAMPLES}; dx <= ${MAX_PCF_SAMPLES}; dx++) {
            if (dx < -halfK || dx >= -halfK + k) continue;
            vec2 suv = clamp(uv + vec2(float(dx), float(dy)) * uPointShadowTexelSize, 0.0, 1.0);
            float mapDepth = texture(uPointShadowMap, suv).r;
            lit += (fragDepth - uPointShadowBias > mapDepth) ? 0.0 : 1.0;
            total += 1.0;
        }
    }
    return total > 0.0 ? lit / total : 1.0;
}
`;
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
        if (i >= uDirCount) break;
        float attenuation = (i == uShadowLightIndex) ? shadowFactor : 1.0;
        accumulateLight(n, worldPos, cameraPos, uDirDir[i], uDirColor[i], attenuation, diffuse, specular);
    }
    for (int i = 0; i < ${MAX_POINT}; i++) {
        if (i >= uPointCount) break;
        vec3 delta = uPointPos[i] - worldPos;
        float dist = length(delta);
        if (dist <= 0.0) continue;
        vec3 l = delta / dist;
        vec3 a = uPointAtten[i];
        float den = a.x + a.y * dist + a.z * dist * dist;
        if (den <= 1e-20) continue;
        float pointShadow = (i == uPointShadowLightIndex) ? computePointShadow(worldPos) : 1.0;
        accumulateLight(n, worldPos, cameraPos, l, uPointColor[i], (1.0 / den) * pointShadow, diffuse, specular);
    }
}
`;

const FLAT_VERTEX = `#version 300 es
layout(location=3) in vec2 aUV;
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec3 aColor;
out highp vec2 vUV;
out vec3 vVertexColor;
out vec3 vWorldPos;
uniform mat4 uModel;
uniform mat4 uViewProj;
void main() {
    vUV = aUV;
    vec4 worldPos = uModel * vec4(aPos, 1.0);
    gl_Position = uViewProj * worldPos;
    vWorldPos = worldPos.xyz;
    vVertexColor = aColor;
}`;

const FLAT_FRAGMENT = `#version 300 es
precision highp float;
in highp vec2 vUV;
in vec3 vWorldPos;
in vec3 vVertexColor;
uniform sampler2D uTexture;
uniform bool uTextured;
uniform vec3 uDiffuse;
uniform vec3 uEmissive;
uniform vec3 uCameraPos;
uniform float uOpacity;
${SHADOW_UNIFORMS_GLSL}
${POINT_SHADOW_UNIFORMS_GLSL}
${SHADOW_FUNC_GLSL}
${POINT_SHADOW_FUNC_GLSL}
${LIGHTING_GLSL}
out vec4 outColor;
void main() {
    vec3 fdx = dFdx(vWorldPos);
    vec3 fdy = dFdy(vWorldPos);
    vec3 n = normalize(cross(fdx, fdy));
    float shadowFactor = computeShadow(vWorldPos);
    vec3 diffuseLight, specular;
    computeLighting(n, vWorldPos, uCameraPos, shadowFactor, diffuseLight, specular);
    vec4 texel = uTextured ? texture(uTexture, vUV) : vec4(1.0);
    /* Legacy flat shading uses vertex colors only when textured. */
    vec3 vc = uTextured ? vVertexColor : vec3(1.0);
    vec3 color = uDiffuse * diffuseLight * vc * texel.rgb + specular + uEmissive;
    outColor = vec4(color, texel.a * uOpacity);
}`;

const GOURAUD_VERTEX = `#version 300 es
layout(location=3) in vec2 aUV;
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec3 aColor;
out highp vec2 vUV;
out vec3 vColor;
out float vAlpha;
uniform mat4 uModel;
uniform mat4 uViewProj;
uniform mat4 uNormalMat;
uniform vec3 uDiffuse;
uniform vec3 uEmissive;
uniform vec3 uCameraPos;
uniform float uOpacity;
${SHADOW_UNIFORMS_GLSL}
${POINT_SHADOW_UNIFORMS_GLSL}
${SHADOW_FUNC_GLSL}
${POINT_SHADOW_FUNC_GLSL}
${LIGHTING_GLSL}
void main() {
    vUV = aUV;
    vAlpha = uOpacity;
    vec4 worldPos = uModel * vec4(aPos, 1.0);
    gl_Position = uViewProj * worldPos;
    vec3 worldNormal = normalize((uNormalMat * vec4(aNormal, 0.0)).xyz);
    float shadowFactor = computeShadow(worldPos.xyz);
    vec3 diffuseLight, specular;
    computeLighting(worldNormal, worldPos.xyz, uCameraPos, shadowFactor, diffuseLight, specular);
    vColor = uDiffuse * diffuseLight * aColor + specular + uEmissive;
}`;

const GOURAUD_FRAGMENT = `#version 300 es
precision highp float;
in highp vec2 vUV;
in vec3 vColor;
in float vAlpha;
uniform sampler2D uTexture;
uniform bool uTextured;
out vec4 outColor;
void main() {
    vec4 texel = uTextured ? texture(uTexture, vUV) : vec4(1.0);
    outColor = vec4(vColor * texel.rgb, texel.a * vAlpha);
}`;

const UNLIT_VERTEX = `#version 300 es
layout(location=3) in vec2 aUV;
layout(location=0) in vec3 aPos;
layout(location=1) in vec3 aNormal;
layout(location=2) in vec3 aColor;
out highp vec2 vUV;
out vec3 vColor;
out float vAlpha;
uniform mat4 uModel;
uniform mat4 uViewProj;
uniform vec3 uDiffuse;
uniform vec3 uEmissive;
uniform float uOpacity;
void main() {
    vUV = aUV;
    gl_Position = uViewProj * uModel * vec4(aPos, 1.0);
    vColor = uDiffuse * aColor + uEmissive;
    vAlpha = uOpacity;
}`;

const UNLIT_FRAGMENT = `#version 300 es
precision highp float;
in highp vec2 vUV;
in vec3 vColor;
in float vAlpha;
uniform sampler2D uTexture;
uniform bool uTextured;
out vec4 outColor;
void main() {
    vec4 texel = uTextured ? texture(uTexture, vUV) : vec4(1.0);
    outColor = vec4(vColor * texel.rgb, texel.a * vAlpha);
}`;

/* ================================================================== */
/* Mat4 helpers (column-major, financial: m[4*col + row])              */
/* ================================================================== */

function mat4Identity() {
    const m = new Float32Array(16);
    m[0] = 1; m[5] = 1; m[10] = 1; m[15] = 1;
    return m;
}

function mat4Multiply(a, b) {
    const out = new Float32Array(16);
    for (let c = 0; c < 4; c++) {
        for (let r = 0; r < 4; r++) {
            out[4 * c + r] =
                a[4 * 0 + r] * b[4 * c + 0] +
                a[4 * 1 + r] * b[4 * c + 1] +
                a[4 * 2 + r] * b[4 * c + 2] +
                a[4 * 3 + r] * b[4 * c + 3];
        }
    }
    return out;
}

function mat4Translation(tx, ty, tz) {
    const m = mat4Identity();
    m[12] = tx; m[13] = ty; m[14] = tz;
    return m;
}

function mat4Scale(sx, sy, sz) {
    const m = mat4Identity();
    m[0] = sx; m[5] = sy; m[10] = sz;
    return m;
}

function mat4RotationEuler(pitch, yaw, roll) {
    /* q = yaw(Y) * pitch(X) * roll(Z), row-major-spec implemented carefully
       to match the C engine. */
    const hy = Math.sin(yaw * 0.5), sy = Math.cos(yaw * 0.5);
    const hp = Math.sin(pitch * 0.5), sp = Math.cos(pitch * 0.5);
    const hr = Math.sin(roll * 0.5), sr = Math.cos(roll * 0.5);
    /* qx (pitch), qy (yaw), qz (roll) quaternion mul: q = qy * qx * qz */
    const qx = { x: hp, y: 0, z: 0, w: sp };
    const qy = { x: 0, y: hy, z: 0, w: sy };
    const qz = { x: 0, y: 0, z: hr, w: sr };
    const q1 = quatMul(qy, qx);
    const q = quatMul(q1, qz);
    return quatToMat4(q);
}

function quatMul(a, b) {
    /* Hamilton product a * b (b applied first); matches the C core. */
    return {
        x: a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        y: a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        z: a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        w: a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z,
    };
}

function quatToMat4(q) {
    /* q normalized for safety */
    const len = Math.sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (len < 1e-12) return mat4Identity();
    const x = q.x / len, y = q.y / len, z = q.z / len, w = q.w / len;
    const m = new Float32Array(16);
    m[0] = 1 - 2 * (y * y + z * z);
    m[1] = 2 * (x * y + w * z);
    m[2] = 2 * (x * z - w * y);
    m[4] = 2 * (x * y - w * z);
    m[5] = 1 - 2 * (x * x + z * z);
    m[6] = 2 * (y * z + w * x);
    m[8] = 2 * (x * z + w * y);
    m[9] = 2 * (y * z - w * x);
    m[10] = 1 - 2 * (x * x + y * y);
    m[15] = 1;
    return m;
}

function mat4Perspective(fovDeg, aspect, near, far) {
    const f = 1.0 / Math.tan((fovDeg * Math.PI / 180.0) * 0.5);
    const m = new Float32Array(16);
    m[0] = f / aspect;
    m[5] = f;
    m[10] = (far + near) / (near - far);
    m[11] = -1.0;
    m[14] = 2.0 * far * near / (near - far);
    return m;
}

function mat4LookAt(eye, target, up) {
    /* right-handed, looking down -z */
    let f = [target[0] - eye[0], target[1] - eye[1], target[2] - eye[2]];
    const fl = Math.hypot(f[0], f[1], f[2]);
    if (fl < 1e-12) { f = [0, 0, -1]; } else { f = [f[0] / fl, f[1] / fl, f[2] / fl]; }
    let r = [f[1] * up[2] - f[2] * up[1], f[2] * up[0] - f[0] * up[2], f[0] * up[1] - f[1] * up[0]];
    const rl = Math.hypot(r[0], r[1], r[2]);
    if (rl < 1e-12) r = [1, 0, 0]; else r = [r[0] / rl, r[1] / rl, r[2] / rl];
    const u = [r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]];

    const m = new Float32Array(16);
    m[0] = r[0]; m[1] = u[0]; m[2] = -f[0];
    m[4] = r[1]; m[5] = u[1]; m[6] = -f[1];
    m[8] = r[2]; m[9] = u[2]; m[10] = -f[2];
    m[12] = -(r[0] * eye[0] + r[1] * eye[1] + r[2] * eye[2]);
    m[13] = -(u[0] * eye[0] + u[1] * eye[1] + u[2] * eye[2]);
    m[14] = f[0] * eye[0] + f[1] * eye[1] + f[2] * eye[2];
    m[15] = 1;
    return m;
}

/* General 4x4 inverse (column-major). Returns null for singular matrices. */
function mat4Inverse(m) {
    const a00 = m[0], a01 = m[1], a02 = m[2], a03 = m[3];
    const a10 = m[4], a11 = m[5], a12 = m[6], a13 = m[7];
    const a20 = m[8], a21 = m[9], a22 = m[10], a23 = m[11];
    const a30 = m[12], a31 = m[13], a32 = m[14], a33 = m[15];
    const b00 = a00 * a11 - a01 * a10, b01 = a00 * a12 - a02 * a10;
    const b02 = a00 * a13 - a03 * a10, b03 = a01 * a12 - a02 * a11;
    const b04 = a01 * a13 - a03 * a11, b05 = a02 * a13 - a03 * a12;
    const b06 = a20 * a31 - a21 * a30, b07 = a20 * a32 - a22 * a30;
    const b08 = a20 * a33 - a23 * a30, b09 = a21 * a32 - a22 * a31;
    const b10 = a21 * a33 - a23 * a31, b11 = a22 * a33 - a23 * a32;
    const det = b00 * b11 - b01 * b10 + b02 * b09 + b03 * b08 - b04 * b07 + b05 * b06;
    if (!Number.isFinite(det) || Math.abs(det) < 1e-20) return null;
    const id = 1.0 / det;
    const out = new Float32Array(16);
    out[0] = (a11 * b11 - a12 * b10 + a13 * b09) * id;
    out[1] = (a02 * b10 - a01 * b11 - a03 * b09) * id;
    out[2] = (a31 * b05 - a32 * b04 + a33 * b03) * id;
    out[3] = (a22 * b04 - a21 * b05 - a23 * b03) * id;
    out[4] = (a12 * b08 - a10 * b11 - a13 * b07) * id;
    out[5] = (a00 * b11 - a02 * b08 + a03 * b07) * id;
    out[6] = (a32 * b02 - a30 * b05 - a33 * b01) * id;
    out[7] = (a20 * b05 - a22 * b02 + a23 * b01) * id;
    out[8] = (a10 * b10 - a11 * b08 + a13 * b06) * id;
    out[9] = (a01 * b08 - a00 * b10 - a03 * b06) * id;
    out[10] = (a30 * b04 - a31 * b02 + a33 * b00) * id;
    out[11] = (a21 * b02 - a20 * b04 - a23 * b00) * id;
    out[12] = (a11 * b07 - a10 * b09 - a12 * b06) * id;
    out[13] = (a00 * b09 - a01 * b07 + a02 * b06) * id;
    out[14] = (a31 * b01 - a30 * b03 - a32 * b00) * id;
    out[15] = (a20 * b03 - a21 * b01 + a22 * b00) * id;
    return out;
}

/* Upper 3x3 of a mat4 assumed to carry TRS; we only need the normal matrix,
 * which is transpose(inverse(upper 3x3)). */
function upper3x3(m) {
    /* row-major: [m[0], m[4], m[8]], [m[1], m[5], m[9]], [m[2], m[6], m[10]] */
    return [
        m[0], m[4], m[8],
        m[1], m[5], m[9],
        m[2], m[6], m[10],
    ];
}

function inverseTranspose3x3(rows) {
    const [a, b, c] = [rows[0], rows[1], rows[2]];
    const [d, e, f] = [rows[3], rows[4], rows[5]];
    const [g, h, i] = [rows[6], rows[7], rows[8]];
    const A = e * i - f * h;
    const B = c * h - b * i;
    const C = b * f - c * e;
    const D = f * g - d * i;
    const E = a * i - c * g;
    const F = c * d - a * f;
    const G = d * h - e * g;
    const H = b * g - a * h;
    const I = a * e - b * d;
    const det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    if (Math.abs(det) < 1e-12) return upper3x3Identity();
    const inv = 1.0 / det;
    const invm = [
        A * inv, B * inv, C * inv,
        D * inv, E * inv, F * inv,
        G * inv, H * inv, I * inv,
    ];
    /* normal matrix = transpose of inverse */
    return [
        invm[0], invm[3], invm[6],
        invm[1], invm[4], invm[7],
        invm[2], invm[5], invm[8],
    ];
}

function upper3x3Identity() {
    return [1, 0, 0, 0, 1, 0, 0, 0, 1];
}

/* ================================================================== */
/* Backend                                                             */
/* ================================================================== */

export class WebGL2Backend {
    constructor(gl) {
        if (!gl || typeof gl.getExtension !== 'function') {
            throw new Error('WebGL2Backend requires a WebGL2 render context');
        }
        if (!gl.getParameter) throw new Error('Not a WebGL context');
        this.gl = gl;
        this.viewport = { x: 0, y: 0, width: 0, height: 0 };
        this.clearColor = [0.03, 0.03, 0.04, 1.0];
        this._shaders = {};
        this._geometries = new Set();
        this._textures = new Set();
        this._vaoCounter = 0;
        this._currentProgram = null;
        this._shadowSize = 0;
        this._shadowTexture = null;
        this._shadowFBO = null;
        this._pointShadowSize = 0;
        this._pointShadowTexture = null;
        this._pointShadowFBO = null;
        this._shadowDepthShader = null;
        this._geometryCache = new Map();
    }

    /* --- contract: viewport --- */
    setViewport(x, y, width, height) {
        /* Same validation as the C core: integer, non-negative origin, positive
         * size, and no dimensions beyond practical framebuffer limits. */
        if (![x, y, width, height].every(Number.isInteger)) return false;
        if (x < 0 || y < 0 || width <= 0 || height <= 0) return false;
        if (width > 32768 || height > 32768 || width * height > 64 * 1024 * 1024) return false;
        this.viewport = { x, y, width, height };
        this.gl.viewport(x, y, width, height);
        return true;
    }

    /* Runtime resize policy: the WebGL2 drawing buffer belongs to the canvas,
     * so the caller sizes the canvas (physical pixels) and then calls
     * setViewport(0, 0, width, height). This helper validates and applies it. */
    resize(width, height) {
        return this.setViewport(0, 0, width, height);
    }

    /* --- contract: geometry --- */
    createGeometry(mesh) {
        const gl = this.gl;
        if (!mesh || !mesh.positions || !mesh.indices || mesh.vertexCount === 0) return null;

        const vertexCount = mesh.vertexCount;
        if (!Number.isInteger(vertexCount) || vertexCount < 1 ||
            !Number.isInteger(mesh.indexCount) || mesh.indexCount < 3 || mesh.indexCount % 3 ||
            mesh.positions.length !== vertexCount * 3 || mesh.indices.length !== mesh.indexCount ||
            (mesh.normals && mesh.normals.length !== vertexCount * 3) ||
            (mesh.colors && mesh.colors.length !== vertexCount * 3) ||
            (mesh.uvs && mesh.uvs.length !== vertexCount * 2)) return null;
        for (const data of [mesh.positions, mesh.normals, mesh.colors, mesh.uvs]) {
            if (data && Array.from(data).some(v => !Number.isFinite(v) || !Number.isFinite(Math.fround(v)))) return null;
        }
        if (Array.from(mesh.indices).some(i => !Number.isInteger(i) || i < 0 || i >= vertexCount)) return null;
        const uvs = new Float32Array(mesh.uvs || vertexCount * 2);
        const positions = mesh.positions instanceof Float32Array ? mesh.positions : new Float32Array(mesh.positions);
        let normals;
        if (mesh.normals instanceof Float32Array) normals = mesh.normals;
        else if (mesh.normals) normals = new Float32Array(mesh.normals);
        else {
            normals = new Float32Array(vertexCount * 3);
            for (let i = 0; i < vertexCount; i++) {
                normals[i * 3 + 0] = 0; normals[i * 3 + 1] = 1; normals[i * 3 + 2] = 0;
            }
        }
        let colors;
        if (mesh.colors instanceof Float32Array) colors = mesh.colors;
        else if (mesh.colors) colors = new Float32Array(mesh.colors);
        else {
            colors = new Float32Array(vertexCount * 3).fill(1);
        }
        const indices = mesh.indices instanceof Uint32Array ? mesh.indices : new Uint32Array(mesh.indices);

        const vao = gl.createVertexArray();
        const bufPos = gl.createBuffer();
        const bufNorm = gl.createBuffer();
        const bufColor = gl.createBuffer();
        const bufIndex = gl.createBuffer();
        const bufUV = gl.createBuffer();
        const buffers = [bufPos, bufNorm, bufColor, bufIndex, bufUV];
        if (!vao || buffers.some(b => !b)) {
            for (const b of buffers) if (b) gl.deleteBuffer(b);
            if (vao) gl.deleteVertexArray(vao);
            return null;
        }

        gl.bindVertexArray(vao);

        gl.bindBuffer(gl.ARRAY_BUFFER, bufPos);
        gl.bufferData(gl.ARRAY_BUFFER, positions, gl.STATIC_DRAW);
        gl.enableVertexAttribArray(0);
        gl.vertexAttribPointer(0, 3, gl.FLOAT, false, 0, 0);

        gl.bindBuffer(gl.ARRAY_BUFFER, bufNorm);
        gl.bufferData(gl.ARRAY_BUFFER, normals, gl.STATIC_DRAW);
        gl.enableVertexAttribArray(1);
        gl.vertexAttribPointer(1, 3, gl.FLOAT, false, 0, 0);

        gl.bindBuffer(gl.ARRAY_BUFFER, bufColor);
        gl.bufferData(gl.ARRAY_BUFFER, colors, gl.STATIC_DRAW);
        gl.enableVertexAttribArray(2);
        gl.vertexAttribPointer(2, 3, gl.FLOAT, false, 0, 0);

        gl.bindBuffer(gl.ARRAY_BUFFER, bufUV);
        gl.bufferData(gl.ARRAY_BUFFER, uvs, gl.STATIC_DRAW);
        gl.enableVertexAttribArray(3);
        gl.vertexAttribPointer(3, 2, gl.FLOAT, false, 0, 0);

        /* the element buffer binding is VAO state: upload while the VAO is
           still bound, so the index buffer is recorded on this VAO */
        gl.bindBuffer(gl.ELEMENT_ARRAY_BUFFER, bufIndex);
        gl.bufferData(gl.ELEMENT_ARRAY_BUFFER, indices, gl.STATIC_DRAW);

        gl.bindVertexArray(null);

        const geometry = {
            vao,
            buffers,
            hasUVs: !!mesh.uvs,
            vertexCount: mesh.vertexCount,
            indexCount: mesh.indexCount,
            indexType: gl.UNSIGNED_INT,
        };
        this._geometries.add(geometry);
        return geometry;
    }

    destroyGeometry(geometry) {
        if (!geometry) return;
        const gl = this.gl;
        for (const buf of geometry.buffers) gl.deleteBuffer(buf);
        gl.deleteVertexArray(geometry.vao);
        this._geometries.delete(geometry);
    }

    /* Raw pixel upload, copied synchronously by WebGL. Material references are
     * borrowed backend handles; detach before destroying. No mipmaps or blending. */
    createTexture(desc) {
        const gl = this.gl;
        if (!desc || !(desc.pixels instanceof Uint8Array) ||
            !Number.isInteger(desc.width) || !Number.isInteger(desc.height) ||
            desc.width <= 0 || desc.height <= 0 ||
            !Object.values(TEXTURE_FORMAT).includes(desc.format)) return null;
        const channels = desc.format === TEXTURE_FORMAT.RGB8 ? 3 : 4;
        const bytes = desc.width * desc.height * channels;
        const max = gl.getParameter(gl.MAX_TEXTURE_SIZE);
        if (!Number.isSafeInteger(bytes) || bytes !== desc.pixels.length ||
            desc.width > max || desc.height > max) return null;
        const handle = gl.createTexture();
        if (!handle) return null;
        const texture = { handle, width: desc.width, height: desc.height, format: desc.format,
            filter: TEXTURE_FILTER.NEAREST, wrap: TEXTURE_WRAP.REPEAT };
        const alignment = gl.getParameter(gl.UNPACK_ALIGNMENT);
        gl.bindTexture(gl.TEXTURE_2D, handle);
        gl.pixelStorei(gl.UNPACK_ALIGNMENT, 1); // RGB rows need not be 4-byte aligned
        const rgb = channels === 3;
        gl.texImage2D(gl.TEXTURE_2D, 0, rgb ? gl.RGB8 : gl.RGBA8, desc.width, desc.height,
            0, rgb ? gl.RGB : gl.RGBA, gl.UNSIGNED_BYTE, desc.pixels);
        gl.pixelStorei(gl.UNPACK_ALIGNMENT, alignment);
        this._textures.add(texture);
        this.setTextureFilter(texture, texture.filter);
        this.setTextureWrap(texture, texture.wrap);
        if (gl.getError() !== gl.NO_ERROR) { this.destroyTexture(texture); return null; }
        return texture;
    }

    setTextureFilter(texture, filter) {
        if (!this._textures.has(texture) || !Object.values(TEXTURE_FILTER).includes(filter)) return false;
        const gl = this.gl;
        gl.bindTexture(gl.TEXTURE_2D, texture.handle);
        const f = filter === TEXTURE_FILTER.LINEAR ? gl.LINEAR : gl.NEAREST;
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, f);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, f);
        texture.filter = filter;
        return true;
    }

    setTextureWrap(texture, wrap) {
        if (!this._textures.has(texture) || !Object.values(TEXTURE_WRAP).includes(wrap)) return false;
        const gl = this.gl;
        gl.bindTexture(gl.TEXTURE_2D, texture.handle);
        const w = wrap === TEXTURE_WRAP.CLAMP ? gl.CLAMP_TO_EDGE : gl.REPEAT;
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, w);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, w);
        texture.wrap = wrap;
        return true;
    }

    destroyTexture(texture) {
        if (!this._textures.delete(texture)) return;
        this.gl.deleteTexture(texture.handle);
        texture.handle = null;
    }

    /* --- contract: shaders --- */
    createShader(mode) {
        if (mode !== SHADING.FLAT && mode !== SHADING.GOURAUD && mode !== SHADING.UNLIT) return null;
        if (this._shaders[mode]) return this._shaders[mode];

        const gl = this.gl;
        const vs = mode === SHADING.FLAT ? FLAT_VERTEX
                 : mode === SHADING.GOURAUD ? GOURAUD_VERTEX : UNLIT_VERTEX;
        const fs = mode === SHADING.FLAT ? FLAT_FRAGMENT
                 : mode === SHADING.GOURAUD ? GOURAUD_FRAGMENT : UNLIT_FRAGMENT;

        const vsSrc = vs;
        const fsSrc = fs;

        const vsObj = gl.createShader(gl.VERTEX_SHADER);
        if (!vsObj) return null;
        gl.shaderSource(vsObj, vsSrc);
        gl.compileShader(vsObj);
        if (!this._isCompiled(vsObj)) { this._logShaderError('VERTEX_SHADER', vsObj, gl); gl.deleteShader(vsObj); return null; }

        const fsObj = gl.createShader(gl.FRAGMENT_SHADER);
        if (!fsObj) { gl.deleteShader(vsObj); return null; }
        gl.shaderSource(fsObj, fsSrc);
        gl.compileShader(fsObj);
        if (!this._isCompiled(fsObj)) { this._logShaderError('FRAGMENT_SHADER', fsObj, gl); gl.deleteShader(fsObj); gl.deleteShader(vsObj); return null; }

        const program = gl.createProgram();
        if (!program) { gl.deleteShader(vsObj); gl.deleteShader(fsObj); return null; }
        gl.attachShader(program, vsObj);
        gl.attachShader(program, fsObj);
        gl.linkProgram(program);
        gl.deleteShader(vsObj);
        gl.deleteShader(fsObj);

        if (!this._isLinked(program)) { gl.deleteProgram(program); return null; }

        const shader = {
            mode,
            program,
            uniforms: {
                uTexture: gl.getUniformLocation(program, 'uTexture'),
                uTextured: gl.getUniformLocation(program, 'uTextured'),
                uModel: gl.getUniformLocation(program, 'uModel'),
                uViewProj: gl.getUniformLocation(program, 'uViewProj'),
                uNormalMat: gl.getUniformLocation(program, 'uNormalMat'),
                uDiffuse: gl.getUniformLocation(program, 'uDiffuse'),
                uEmissive: gl.getUniformLocation(program, 'uEmissive'),
                uSpecular: gl.getUniformLocation(program, 'uSpecular'),
                uSpecStrength: gl.getUniformLocation(program, 'uSpecStrength'),
                uShininess: gl.getUniformLocation(program, 'uShininess'),
                uCameraPos: gl.getUniformLocation(program, 'uCameraPos'),
                uOpacity: gl.getUniformLocation(program, 'uOpacity'),
                uAmbient: gl.getUniformLocation(program, 'uAmbient'),
                uDirCount: gl.getUniformLocation(program, 'uDirCount'),
                uDirDir: gl.getUniformLocation(program, 'uDirDir'),
                uDirColor: gl.getUniformLocation(program, 'uDirColor'),
                uPointCount: gl.getUniformLocation(program, 'uPointCount'),
                uPointPos: gl.getUniformLocation(program, 'uPointPos'),
                uPointColor: gl.getUniformLocation(program, 'uPointColor'),
                uPointAtten: gl.getUniformLocation(program, 'uPointAtten'),
                uShadowEnabled: gl.getUniformLocation(program, 'uShadowEnabled'),
                uShadowMap: gl.getUniformLocation(program, 'uShadowMap'),
                uShadowViewProj: gl.getUniformLocation(program, 'uShadowViewProj'),
                uShadowBias: gl.getUniformLocation(program, 'uShadowBias'),
                uShadowPCF: gl.getUniformLocation(program, 'uShadowPCF'),
                uShadowTexelSize: gl.getUniformLocation(program, 'uShadowTexelSize'),
                uShadowLightIndex: gl.getUniformLocation(program, 'uShadowLightIndex'),
                uPointShadowEnabled: gl.getUniformLocation(program, 'uPointShadowEnabled'),
                uPointShadowMap: gl.getUniformLocation(program, 'uPointShadowMap'),
                uPointShadowViewProj: gl.getUniformLocation(program, 'uPointShadowViewProj'),
                uPointShadowBias: gl.getUniformLocation(program, 'uPointShadowBias'),
                uPointShadowPCF: gl.getUniformLocation(program, 'uPointShadowPCF'),
                uPointShadowTexelSize: gl.getUniformLocation(program, 'uPointShadowTexelSize'),
                uPointShadowLightIndex: gl.getUniformLocation(program, 'uPointShadowLightIndex'),
            },
        };
        this._shaders[mode] = shader;
        return shader;
    }

    _isCompiled(shaderObj) {
        try { return this.gl.getShaderParameter(shaderObj, this.gl.COMPILE_STATUS) === true; }
        catch (_) { return false; }
    }

    _logShaderError(kind, shaderObj, gl) {
        const info = gl.getShaderInfoLog(shaderObj);
        console.error(`[WebGL2Backend] ${kind} failed to compile: ${info}`);
    }

    _isLinked(program) {
        try { return this.gl.getProgramParameter(program, this.gl.LINK_STATUS) === true; }
        catch (_) { return false; }
    }

    destroyShader(shader) {
        if (!shader) return;
        this.gl.deleteProgram(shader.program);
        if (shader.mode && this._shaders[shader.mode] === shader) delete this._shaders[shader.mode];
    }

    /* --- shadow helpers --- */
    _shadowFrameSettings(frame) {
        const shadows = (frame && (frame.shadows || frame.shadow)) || {};
        const pass = !!(frame && (frame.shadow_pass || frame.shadowPass));
        const enabled = pass || !!shadows.enabled;
        const size = Number.isInteger(shadows.map_size) ? shadows.map_size
                  : (Number.isInteger(shadows.mapSize) ? shadows.mapSize : 512);
        const bias = Number.isFinite(shadows.bias) ? shadows.bias : 0.002;
        const pcf = Number.isInteger(shadows.pcf_samples) ? shadows.pcf_samples
                  : (Number.isInteger(shadows.pcfSamples) ? shadows.pcfSamples : 3);
        const lightIndex = Number.isInteger(shadows.light_index) ? shadows.light_index
                         : (Number.isInteger(shadows.lightIndex) ? shadows.lightIndex : 0);
        const view = frame && (frame.shadow_view || frame.shadowView) || mat4Identity();
        const proj = frame && (frame.shadow_proj || frame.shadowProj) || mat4Identity();
        return { enabled: enabled && pass, pass, size: Math.max(1, size), bias, pcf: Math.max(1, pcf), lightIndex, view, proj };
    }

    _drawCastShadows(draw) {
        if (!draw) return true;
        const v = draw.cast_shadows ?? draw.castShadows;
        return v === undefined ? true : !!v;
    }

    _drawReceiveShadows(draw) {
        if (!draw) return true;
        const v = draw.receive_shadows ?? draw.receiveShadows;
        return v === undefined ? true : !!v;
    }

    _ensureShadowResources(size) {
        const gl = this.gl;
        if (this._shadowSize === size && this._shadowTexture && this._shadowFBO) return;
        if (this._shadowFBO) gl.deleteFramebuffer(this._shadowFBO);
        if (this._shadowTexture) gl.deleteTexture(this._shadowTexture);
        this._shadowFBO = gl.createFramebuffer();
        this._shadowTexture = gl.createTexture();
        gl.bindTexture(gl.TEXTURE_2D, this._shadowTexture);
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.DEPTH_COMPONENT24, size, size, 0, gl.DEPTH_COMPONENT, gl.UNSIGNED_INT, null);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
        gl.bindFramebuffer(gl.FRAMEBUFFER, this._shadowFBO);
        gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.DEPTH_ATTACHMENT, gl.TEXTURE_2D, this._shadowTexture, 0);
        const status = gl.checkFramebufferStatus(gl.FRAMEBUFFER);
        if (status !== gl.FRAMEBUFFER_COMPLETE) console.error('Shadow FBO incomplete:', status);
        gl.drawBuffers([gl.NONE]);
        gl.readBuffer(gl.NONE);
        gl.bindFramebuffer(gl.FRAMEBUFFER, null);
        this._shadowSize = size;
    }

    _ensurePointShadowResources(size) {
        const gl = this.gl;
        if (this._pointShadowSize === size && this._pointShadowTexture && this._pointShadowFBO) return;
        if (this._pointShadowFBO) gl.deleteFramebuffer(this._pointShadowFBO);
        if (this._pointShadowTexture) gl.deleteTexture(this._pointShadowTexture);
        this._pointShadowFBO = gl.createFramebuffer();
        this._pointShadowTexture = gl.createTexture();
        gl.bindTexture(gl.TEXTURE_2D, this._pointShadowTexture);
        gl.texImage2D(gl.TEXTURE_2D, 0, gl.DEPTH_COMPONENT24, size, size, 0, gl.DEPTH_COMPONENT, gl.UNSIGNED_INT, null);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MIN_FILTER, gl.NEAREST);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_MAG_FILTER, gl.NEAREST);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_S, gl.CLAMP_TO_EDGE);
        gl.texParameteri(gl.TEXTURE_2D, gl.TEXTURE_WRAP_T, gl.CLAMP_TO_EDGE);
        gl.bindFramebuffer(gl.FRAMEBUFFER, this._pointShadowFBO);
        gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.DEPTH_ATTACHMENT, gl.TEXTURE_2D, this._pointShadowTexture, 0);
        gl.drawBuffers([gl.NONE]);
        gl.readBuffer(gl.NONE);
        gl.bindFramebuffer(gl.FRAMEBUFFER, null);
        this._pointShadowSize = size;
    }

    _ensureDepthShader() {
        if (this._shadowDepthShader) return this._shadowDepthShader;
        const gl = this.gl;
        const vsSrc = `#version 300 es
        layout(location=0) in vec3 aPos;
        uniform mat4 uMVP;
        void main() { gl_Position = uMVP * vec4(aPos, 1.0); }`;
        const fsSrc = `#version 300 es
        void main() { }`;
        const vs = gl.createShader(gl.VERTEX_SHADER);
        gl.shaderSource(vs, vsSrc); gl.compileShader(vs);
        const fs = gl.createShader(gl.FRAGMENT_SHADER);
        gl.shaderSource(fs, fsSrc); gl.compileShader(fs);
        const prog = gl.createProgram();
        gl.attachShader(prog, vs); gl.attachShader(prog, fs);
        gl.linkProgram(prog);
        gl.deleteShader(vs); gl.deleteShader(fs);
        this._shadowDepthShader = { program: prog, uMVP: gl.getUniformLocation(prog, 'uMVP') };
        return this._shadowDepthShader;
    }

    _renderShadowPass(frame) {
        const settings = this._shadowFrameSettings(frame);
        if (!settings.enabled || !frame) return;
        const gl = this.gl;
        const size = settings.size;
        this._ensureShadowResources(size);
        gl.bindFramebuffer(gl.FRAMEBUFFER, this._shadowFBO);
        gl.viewport(0, 0, size, size);
        gl.enable(gl.DEPTH_TEST);
        gl.depthFunc(gl.LESS);
        gl.clear(gl.DEPTH_BUFFER_BIT);

        const depthShader = this._ensureDepthShader();
        gl.useProgram(depthShader.program);
        const viewProj = mat4Multiply(settings.proj, settings.view);

        const draws = Array.isArray(frame.draws) ? frame.draws : [];
        for (const draw of draws) {
            if (!this._drawCastShadows(draw)) continue;
            const mesh = draw.mesh;
            if (!mesh) continue;
            let geo = this._geometryCache.get(mesh);
            if (!geo) {
                geo = this.createGeometry(mesh);
                if (!geo) continue;
                this._geometryCache.set(mesh, geo);
            }
            const model = draw.model || mat4Identity();
            const mvp = mat4Multiply(viewProj, model);
            gl.bindVertexArray(geo.vao);
            gl.uniformMatrix4fv(depthShader.uMVP, false, mvp);
            gl.drawElements(gl.TRIANGLES, geo.indexCount, geo.indexType, 0);
        }
        gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    }

    _renderPointShadowPass(frame) {
        const settings = this._pointShadowFrameSettings(frame);
        if (!settings.enabled || !frame) return;
        const gl = this.gl;
        const size = settings.size;
        this._ensurePointShadowResources(size);
        gl.bindFramebuffer(gl.FRAMEBUFFER, this._pointShadowFBO);
        gl.viewport(0, 0, size, size);
        gl.enable(gl.DEPTH_TEST);
        gl.depthFunc(gl.LESS);
        gl.clear(gl.DEPTH_BUFFER_BIT);
        const depthShader = this._ensureDepthShader();
        gl.useProgram(depthShader.program);
        const viewProj = mat4Multiply(settings.proj, settings.view);
        const draws = Array.isArray(frame.draws) ? frame.draws : [];
        for (const draw of draws) {
            if (!this._drawCastShadows(draw)) continue;
            const mesh = draw.mesh;
            if (!mesh) continue;
            let geo = this._geometryCache.get(mesh);
            if (!geo) {
                geo = this.createGeometry(mesh);
                if (!geo) continue;
                this._geometryCache.set(mesh, geo);
            }
            const model = draw.model || mat4Identity();
            const mvp = mat4Multiply(viewProj, model);
            gl.bindVertexArray(geo.vao);
            gl.uniformMatrix4fv(depthShader.uMVP, false, mvp);
            gl.drawElements(gl.TRIANGLES, geo.indexCount, geo.indexType, 0);
        }
        gl.bindFramebuffer(gl.FRAMEBUFFER, null);
    }

    _pointShadowFrameSettings(frame) {
        const s = (frame && (frame.point_shadow || frame.pointShadow)) || {};
        const enabled = !!(frame && (frame.point_shadow_pass || frame.pointShadowPass || s.enabled));
        const size = Number.isInteger(s.map_size) ? s.map_size : (Number.isInteger(s.mapSize) ? s.mapSize : 256);
        const bias = Number.isFinite(s.bias) ? s.bias : 0.01;
        const pcf = Number.isInteger(s.pcf_samples) ? s.pcf_samples : (Number.isInteger(s.pcfSamples) ? s.pcfSamples : 1);
        const lightIndex = Number.isInteger(s.light_index) ? s.light_index : (Number.isInteger(s.lightIndex) ? s.lightIndex : 0);
        const view = (frame && (frame.point_shadow_view || frame.pointShadowView)) || mat4Identity();
        const proj = (frame && (frame.point_shadow_proj || frame.pointShadowProj)) || mat4Identity();
        return { enabled, size: Math.max(1, size), bias, pcf: Math.max(1, pcf), lightIndex, view, proj };
    }

    /* --- contract: frame management --- */
    beginFrame(frame) {
        this._renderShadowPass(frame);
        this._renderPointShadowPass(frame);
        const gl = this.gl;
        const v = this.viewport;
        gl.viewport(v.x, v.y, v.width, v.height);
        gl.enable(gl.DEPTH_TEST);
        gl.depthFunc(gl.LESS);
        const c = this.clearColor;
        gl.clearColor(c[0], c[1], c[2], c[3]);
        gl.clear(gl.COLOR_BUFFER_BIT | gl.DEPTH_BUFFER_BIT);
    }

    submit(frame, draw, geometry, shader) {
        if (!frame || !draw || !geometry || !shader) return false;
        const gl = this.gl;

        const model = draw.model || mat4Identity();
        const view = frame.view || mat4Identity();
        const proj = frame.proj || mat4Identity();
        const viewProj = mat4Multiply(proj, view);
        const normalMat3 = inverseTranspose3x3(upper3x3(model));
        /* normal matrix as mat4 (upper 3x3 + identity bottom-right) */
        const normalMat = [
            normalMat3[0], normalMat3[3], normalMat3[6], 0,
            normalMat3[1], normalMat3[4], normalMat3[7], 0,
            normalMat3[2], normalMat3[5], normalMat3[8], 0,
            0, 0, 0, 1,
        ];
        const invView = mat4Inverse(view);
        const cameraPos = invView ? [invView[12], invView[13], invView[14]] : [0, 0, 0];

        const material = draw.material || {};
        const u = shader.uniforms || {};
        gl.useProgram(shader.program);
        this._currentProgram = shader.program;
        gl.bindVertexArray(geometry.vao);
        gl.uniformMatrix4fv(u.uViewProj, false, viewProj);
        gl.uniformMatrix4fv(u.uModel, false, model);
        if (shader.mode === SHADING.GOURAUD) {
            gl.uniformMatrix4fv(u.uNormalMat, false, normalMat);
        }
        const diffuse = material.diffuse ? this._vec3(material.diffuse) : [1, 1, 1];
        gl.uniform3f(u.uDiffuse, diffuse[0], diffuse[1], diffuse[2]);
        const emissive = material.emissive ? this._vec3(material.emissive) : [0, 0, 0];
        gl.uniform3f(u.uEmissive, emissive[0], emissive[1], emissive[2]);
        const specular = material.specular ? this._vec3(material.specular) : [0, 0, 0];
        gl.uniform3f(u.uSpecular, specular[0], specular[1], specular[2]);
        const specStrength = Number.isFinite(material.specularStrength) ? Math.max(0, material.specularStrength) : 0;
        const shininess = Number.isFinite(material.shininess) ? Math.max(1, material.shininess) : 32;
        gl.uniform1f(u.uSpecStrength, specStrength);
        gl.uniform1f(u.uShininess, shininess);
        gl.uniform3f(u.uCameraPos, cameraPos[0], cameraPos[1], cameraPos[2]);
        const opacity = Number.isFinite(material.opacity) ? Math.min(1, Math.max(0, material.opacity)) : 1;
        gl.uniform1f(u.uOpacity, opacity);

        const texture = material.texture;
        const textured = geometry.hasUVs && this._textures.has(texture);
        gl.activeTexture(gl.TEXTURE0);
        gl.bindTexture(gl.TEXTURE_2D, textured ? texture.handle : null);
        gl.uniform1i(u.uTexture, 0);
        gl.uniform1i(u.uTextured, textured ? 1 : 0);

        /* Lights: ambient + up to 4 directional and 8 attenuated point lights.
         * With no frame lights the historical ambient/directional fallback is
         * used so legacy demos keep their look. */
        const lights = frame.lights;
        const ambient = this._vec3(lights && lights.ambient ? lights.ambient : [0.2, 0.2, 0.25]);
        gl.uniform3f(u.uAmbient, ambient[0], ambient[1], ambient[2]);

        const dirDirs = [];
        const dirColors = [];
        const pointPos = [];
        const pointColors = [];
        const pointAttens = [];
        if (lights && Array.isArray(lights.directional)) {
            for (const l of lights.directional.slice(0, MAX_DIRECTIONAL)) {
                const d = this._vec3(l.direction);
                const len = Math.hypot(d[0], d[1], d[2]) || 1;
                dirDirs.push(d[0] / len, d[1] / len, d[2] / len);
                const c = this._vec3(l.color);
                dirColors.push(c[0], c[1], c[2]);
            }
        } else if (!lights) {
            dirDirs.push(0.4 / 1.22477, 1.0 / 1.22477, 0.6 / 1.22477);
            dirColors.push(1.0, 0.95, 0.9);
        }
        if (lights && Array.isArray(lights.point)) {
            for (const p of lights.point.slice(0, MAX_POINT)) {
                const pos = this._vec3(p.position);
                const c = this._vec3(p.color);
                const ca = Number.isFinite(p.constantAttenuation ?? p.constant_attenuation) ? (p.constantAttenuation ?? p.constant_attenuation) : 1;
                const la = Number.isFinite(p.linearAttenuation ?? p.linear_attenuation) ? (p.linearAttenuation ?? p.linear_attenuation) : 0;
                const qa = Number.isFinite(p.quadraticAttenuation ?? p.quadratic_attenuation) ? (p.quadraticAttenuation ?? p.quadratic_attenuation) : 0;
                pointPos.push(pos[0], pos[1], pos[2]);
                pointColors.push(c[0], c[1], c[2]);
                pointAttens.push(Math.max(0, ca), Math.max(0, la), Math.max(0, qa));
            }
        }
        gl.uniform1i(u.uDirCount, dirDirs.length / 3);
        gl.uniform3fv(u.uDirDir, new Float32Array(dirDirs));
        gl.uniform3fv(u.uDirColor, new Float32Array(dirColors));
        gl.uniform1i(u.uPointCount, pointPos.length / 3);
        gl.uniform3fv(u.uPointPos, new Float32Array(pointPos));
        gl.uniform3fv(u.uPointColor, new Float32Array(pointColors));
        gl.uniform3fv(u.uPointAtten, new Float32Array(pointAttens));

        /* Shadow uniforms for this draw (receiver control disables shadowing). */
        const shadowSettings = this._shadowFrameSettings(frame);
        const receive = this._drawReceiveShadows(draw);
        const shadowEnabled = shadowSettings.enabled && receive;
        gl.uniform1i(u.uShadowEnabled, shadowEnabled ? 1 : 0);
        if (shadowEnabled) {
            gl.activeTexture(gl.TEXTURE1);
            gl.bindTexture(gl.TEXTURE_2D, this._shadowTexture);
            gl.uniform1i(u.uShadowMap, 1);
            const svp = mat4Multiply(shadowSettings.proj, shadowSettings.view);
            gl.uniformMatrix4fv(u.uShadowViewProj, false, svp);
            gl.uniform1f(u.uShadowBias, shadowSettings.bias);
            gl.uniform1i(u.uShadowPCF, shadowSettings.pcf);
            const ts = 1.0 / Math.max(1, shadowSettings.size);
            gl.uniform2f(u.uShadowTexelSize, ts, ts);
            gl.uniform1i(u.uShadowLightIndex, shadowSettings.lightIndex);
        }
        /* Point shadow uniforms. */
        const pointShadowSettings = this._pointShadowFrameSettings(frame);
        const pointShadowEnabled = pointShadowSettings.enabled;
        gl.uniform1i(u.uPointShadowEnabled, pointShadowEnabled ? 1 : 0);
        if (pointShadowEnabled) {
            gl.activeTexture(gl.TEXTURE2);
            gl.bindTexture(gl.TEXTURE_2D, this._pointShadowTexture);
            gl.uniform1i(u.uPointShadowMap, 2);
            const psvp = mat4Multiply(pointShadowSettings.proj, pointShadowSettings.view);
            gl.uniformMatrix4fv(u.uPointShadowViewProj, false, psvp);
            gl.uniform1f(u.uPointShadowBias, pointShadowSettings.bias);
            gl.uniform1i(u.uPointShadowPCF, pointShadowSettings.pcf);
            const pts = 1.0 / Math.max(1, pointShadowSettings.size);
            gl.uniform2f(u.uPointShadowTexelSize, pts, pts);
            gl.uniform1i(u.uPointShadowLightIndex, pointShadowSettings.lightIndex);
        }
        gl.activeTexture(gl.TEXTURE0);

        /* Alpha blending: alpha materials blend and do not write depth. */
        const blended = material.blendMode === 'alpha' || material.blend_mode === BLEND.ALPHA || material.blend_mode === 1;
        if (blended) {
            gl.enable(gl.BLEND);
            gl.blendFunc(gl.SRC_ALPHA, gl.ONE_MINUS_SRC_ALPHA);
            gl.depthMask(false);
        } else {
            gl.disable(gl.BLEND);
            gl.depthMask(true);
        }

        gl.drawElements(gl.TRIANGLES, geometry.indexCount, geometry.indexType, 0);

        gl.depthMask(true);
        gl.disable(gl.BLEND);
        gl.bindVertexArray(null);
        return true;
    }

    _vec3(v) {
        if (!v) return [0, 1, 0];
        return [v.x ?? v[0] ?? 0, v.y ?? v[1] ?? 0, v.z ?? v[2] ?? 0];
    }

    endFrame(frame) {
        /* In a browser, the current draw is presented by the compositor each
           frame — nothing to do here; the frame's job is done via begin/submit. */
        void frame;
    }

    destroy() {
        for (const shader of Object.values(this._shaders || {})) {
            this.gl.deleteProgram(shader.program);
        }
        this._shaders = {};
        for (const geometry of [...this._geometries]) {
            this.destroyGeometry(geometry);
        }
        for (const texture of [...this._textures]) this.destroyTexture(texture);
        if (this._shadowFBO) this.gl.deleteFramebuffer(this._shadowFBO);
        if (this._shadowTexture) this.gl.deleteTexture(this._shadowTexture);
        if (this._pointShadowFBO) this.gl.deleteFramebuffer(this._pointShadowFBO);
        if (this._pointShadowTexture) this.gl.deleteTexture(this._pointShadowTexture);
        if (this._shadowDepthShader) this.gl.deleteProgram(this._shadowDepthShader.program);
        this._currentProgram = null;
    }
}

/* ================================================================== */
/* Convenience: build a mesh description                               */
/* ================================================================== */

export function makeCubeMesh(halfExtent) {
    const h0 = -halfExtent, h1 = halfExtent;
    const size = halfExtent * 2;
    /* 24-vert cube (per-face split), white colors, face normals */
    const corners = [];
    const normals = [];
    const colors = [];
    const uvs = [];
    const faces = [
        { n: [1, 0, 0], corners: [[h1, h0, h0], [h1, h1, h0], [h1, h1, h1], [h1, h0, h1]] },
        { n: [-1, 0, 0], corners: [[h0, h0, h1], [h0, h1, h1], [h0, h1, h0], [h0, h0, h0]] },
        { n: [0, 1, 0], corners: [[h0, h1, h0], [h0, h1, h1], [h1, h1, h1], [h1, h1, h0]] },
        { n: [0, -1, 0], corners: [[h0, h0, h1], [h0, h0, h0], [h1, h0, h0], [h1, h0, h1]] },
        { n: [0, 0, 1], corners: [[h0, h0, h1], [h1, h0, h1], [h1, h1, h1], [h0, h1, h1]] },
        { n: [0, 0, -1], corners: [[h1, h0, h0], [h0, h0, h0], [h0, h1, h0], [h1, h1, h0]] },
    ];
    for (const face of faces) {
        uvs.push(0,0, 1,0, 1,1, 0,1);
        for (const c of face.corners) {
            corners.push(c[0], c[1], c[2]);
            normals.push(face.n[0], face.n[1], face.n[2]);
            colors.push(1, 1, 1);
        }
    }
    const indices = [];
    for (let f = 0; f < 6; f++) {
        const base = f * 4;
        indices.push(base + 0, base + 1, base + 2, base + 0, base + 2, base + 3);
    }
    return {
        uvs,
        positions: corners,
        normals,
        colors,
        indices,
        vertexCount: corners.length / 3,
        indexCount: indices.length,
        size,
    };
}
