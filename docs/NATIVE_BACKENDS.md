# Writing a new native backend

## 1. What a backend is

A backend implements `m3_renderer_interface` (see `include/mini3/m3_renderer.h`).
It owns no scene, camera, or math state — only GPU/CPU resources and the
rendering logic that consumes a `m3_frame`.

## 2. The contract

| Slot | Semantics |
|---|---|
| `create(backend, ...)` | Allocate backend state |
| `destroy(backend)` | Free it |
| `set_viewport(x,y,w,h)` | Update drawable region; reject invalid |
| `create_geometry(mesh)` | Upload mesh (positions, normals, uvs, indices) |
| `destroy_geometry(geometry)` | Free it |
| `create_shader(mode)` | Return NULL if `mode` is unsupported. Cache by mode internally |
| `begin_frame(frame)` | Set up the render pass: clear, depth test, viewport, pass `frame.view/proj` as uniforms (backend-private) |
| `submit(frame, draw, geometry, shader)` | Draw ONE draw item: model + normal matrix, material (diffuse/emissive/specular/blend/opacity), ambient, directional and point lights, alpha blending |
| `end_frame(frame)` | Submit the frame (present, or for CPU backends: leave the buffer ready for `*_get_pixel`) |

Return codes: `create*` return NULL on failure; `set_viewport` may return
bool; `begin_frame` / `submit` / `end_frame` return void.

## 3. Pipeline shape

```
frame.view/proj ──matrix4 ──> viewProj = proj * view
for each draw: model (world matrix) ──> clip through proj * view * model
                │ (vertex shader)
                └── vertex position ──> rasterization
                └── normal matrix (transpose(inverse(upper3x3(model))))
                └── lighting: ambient + diffuse (directional + attenuated point)
                          + specular (Blinn-Phong, normalized L and V, H = L+V)
                          per-vertex or per-fragment (Gouraud vs flat); unlit skips it
```

Depth: `proj` maps near→-1, far→+1 (GL conventions).

## 4. Reference backends (stepping stones)

- `backends/mock/m3_mock_backend.c` — zero-cost contract checker; used by
  the renderer-interface test. Start here to understand the contract.
- `backends/software/m3_software.c` — full CPU reference rasterizer:
  perspective-correct depth, flat + Gouraud, z-buffer, PPM export.
  Read this to understand what a correct backend actually does
  (barycentric interpolation, perspective correction, depth test).
- `backends/webgl2/m3-webgl2-backend.js` — the browser implementation,
  same contract, GLSL. Read it to see how the same shape maps to
  the GPU.

## 5. Checklist for the new backend

- [ ] Compiles against the core headers only
- [ ] Implements every vtable slot with the semantics above
- [ ] `create_geometry` handles meshes with re-tessellated normals
- [ ] `create_shader` handles flat, Gouraud and unlit (or returns NULL for
      an unsupported mode)
- [ ] Specular, point lights, alpha blending and runtime resize behave like
      the software and WebGL2 reference backends
- [ ] No backend-specific code in the core (nothing in `src/` may reference
      this backend)
- [ ] A test in `tests/` exercising the backend end-to-end
- [ ] Documented usage in `docs/` mirroring the native cube demo
- [ ] README updated to list the new backend
