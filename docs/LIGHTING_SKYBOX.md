# Lighting and skyboxes

Mini3 adds backend-independent scene-light and skybox descriptions; the native
software rasterizer evaluates them without a GPU or additional dependency.
The renderer vtable is unchanged. A backend that consumes `m3_frame` can read
`frame->lights` and `frame->skybox`; the software backend implements all of it,
and the standalone WebGL2 backend (0.2.0) now also evaluates multiple
directional lights, attenuated point lights, specular, emissive and unlit
shading. The WebGL2 backend still does not render skyboxes. Specular details
are in [SPECULAR.md](SPECULAR.md).

## Lighting

`m3_lighting_init(&lights)` initializes black ambient and empty directional
and point-light lists. This intentionally leaves prior default behavior intact:
no implicit light is introduced. Set ambient with
`m3_lighting_set_ambient(&lights, M3_VEC3(r,g,b))`. Colors are linear RGB;
values above one are permitted and are clamped only when the software backend
writes its final framebuffer.

Up to `M3_MAX_DIRECTIONAL_LIGHTS` directional lights, and `M3_MAX_POINT_LIGHTS`
point lights can be added. Directional unit vectors point from
a surface toward the light (world space) and are normalized on insertion:

```c
m3_lighting_init(&lights);
m3_lighting_set_ambient(&lights, M3_VEC3(0.12f, 0.12f, 0.16f));
m3_lighting_add_directional(&lights, M3_VEC3(0.4f, 1.0f, 0.6f),
                             M3_VEC3(0.9f, 0.85f, 0.8f));
m3_lighting_add_point(&lights, M3_VEC3(1, 2, 0), M3_VEC3(2, 1.5f, 1),
                      1.0f, 0.08f, 0.02f);
```

Point intensity uses `1 / (constant + linear*d + quadratic*d*d)`, with `d`
the world-space distance from the shaded point to the light. Coefficients must
be finite, nonnegative, and not all zero. Add functions return zero on success
and -1 for invalid input or a full fixed-capacity array. Contributions use Lambert diffuse `max(dot(normal, lightDirection), 0)` plus
optional Blinn-Phong specular (material specular color/strength/shininess,
camera-dependent; disabled by default) — there are no shadows. Flat mode evaluates at the face centroid; Gouraud evaluates
at each vertex and interpolates as before. Positions use the model transform
and normals use its inverse-transpose normal matrix, then normalize.

`m3_material_set_emissive(material, color)` adds an emission term independent
of scene illumination; new materials default to black emission. Existing
materials and calls remain source-compatible. The software backend retains the
existing flat/Gouraud and vertex-color behavior otherwise.

## Skyboxes

`include/mini3/m3_skybox.h` offers `m3_skybox_create_solid(color)`,
`m3_skybox_create_gradient(bottom, top)`, and
`m3_skybox_create_cubemap(faces)`. Cubemap array order is +X, -X, +Y, -Y, +Z,
-Z. Faces must be non-null, square, and identically sized. Face-local orientation
is documented in the header/source. Cubemap face textures are **borrowed**;
keep them alive until the skybox and every frame using it are finished. Skybox
objects own only their configuration, and are destroyed with
`m3_skybox_destroy()`.

`m3_skybox_set_rotation()` rotates the environment (identity by default).
Attach it to a frame using `m3_frame_set_skybox(&frame, skybox)`. The pointer is
borrowed and may be set after `m3_frame_build()`. The software backend renders
one background sample per pixel from the inverse camera view orientation and
perspective projection. Camera translation has no effect. The sky background
is drawn before scene geometry and never writes or changes depth; a null
skybox keeps the historical solid clear color.

The sky sampler uses each face texture's nearest/linear filter and clamps
sampling at that face's boundary (without modifying the borrowed texture's wrap
setting). Sampling is deterministic and allocation-free. Linear filtering
interpolates within a face; it does not fetch neighboring faces, so low-resolution
or high-contrast cubemap edges can still show seams. Use consistent edge texels
when seamless joins matter. No image loader, HDR format,
alpha blending, tone mapping, or GPU requirement is introduced.

## Compatibility and limitations

The renderer interface/vtable and existing function signatures are unchanged.
The additions are source-compatible for normal users who initialize public
structs through `m3_lighting_init`, `{0}`, or `m3_frame_build`. However,
`m3_lighting` and `m3_frame` have grown; consumers must rebuild, and this is not
binary ABI-compatible with prebuilt code. Code that manually
initialized only
the old fields of `m3_lighting` must initialize the full value before use.
Directional and point light positions/directions are world-space; there are no
scene-attached light nodes. As of 0.2.0 the WebGL2 backend implements point
lights, specular, emissive and unlit shading; skyboxes remain software-only.
Other custom backends can retain their old behavior or implement these frame
fields independently.
