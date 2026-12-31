# Changelog

## 0.2.0

Rendering foundations overhaul. Existing flat/Gouraud diffuse output is
preserved; the new features are additive.

### Resolution and DPI
- New `mini3/m3_viewport.h` / `src/m3_viewport.c`: physical framebuffer size,
  logical UI size, density scale, aspect ratio, coordinate conversion, and
  `m3_viewport_apply_camera()`.
- Any practical framebuffer size: portrait, landscape, square, ultrawide,
  unusual ratios and runtime resizes.
- `m3_camera_set_viewport_size(camera, width, height)`; camera setters now
  ignore invalid (zero/negative/non-finite/out-of-range) values.
- `m3_renderer_resize()` and validated `m3_renderer_set_viewport()`; capability
  bits `M3_RENDERER_CAP_*` and `m3_renderer_capabilities()`.
- Software backend: no reallocation when the size is unchanged; new buffers are
  initialized to the clear color/depth; accepts sizes up to
  `M3_MAX_VIEWPORT_DIMENSION` (previous limit was 8192).
- WebGL2 backend: validated `setViewport()` and `resize()`.

### Specular lighting
- Blinn-Phong specular material properties: `m3_material_set_specular()`,
  `_set_specular_strength()`, `_set_shininess()` and getters. Defaults:
  black color, strength 0 (off), shininess 32.
- Directional and point-light highlights, point-light attenuation, and
  camera-dependent highlights in the software and WebGL2 backends.
- Point lights (up to 8), emissive, unlit shading and alpha blending in the
  WebGL2 backend, matching the software backend.

### Other
- `m3_quat_mul` fixed to the Hamilton product (matches matrix composition and
  keeps unit quaternions unit).
- Absorbed previously Myoxmyox-local engine features: per-vertex mesh alpha
  (`m3_mesh_create_full`, `m3_mesh_alphas`), `M3_SHADING_UNLIT`, material blend
  mode/opacity, skybox introspection (`m3_skybox_describe`), software
  `m3_software_read_rgba`, reusable clip storage and solid-sky fast path.
- New tests: `tests/test_resolution_specular.c`. New example:
  `examples/specular_native/`. `make` now writes artifacts under `build/`.

## 0.1.0
- Initial public engine: core, software + mock + WebGL2 backends, lighting,
  skyboxes, smoothed normals, custom camera matrices.
