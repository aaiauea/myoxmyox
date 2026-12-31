# Specular lighting (Blinn-Phong)

Mini3 evaluates ambient, Lambert diffuse, emissive and Blinn-Phong specular.
Specular is an engine feature, implemented by the maintained backends.

## Material

```c
m3_material* m = m3_material_create(M3_VEC3(0.2f, 0.2f, 0.25f), M3_SHADING_GOURAUD);
m3_material_set_specular(m, M3_VEC3(1.0f, 0.95f, 0.9f)); /* highlight color */
m3_material_set_specular_strength(m, 0.8f);              /* >= 0 */
m3_material_set_shininess(m, 48.0f);                     /* >= 1, clamped */
```

Defaults keep old output: specular color black, strength `0` (disabled),
shininess `32` (`M3_MATERIAL_DEFAULT_SHININESS`). Setters ignore non-finite
input; NULL materials are tolerated.

## Lighting

Materials and lights add up as:

```
color = diffuse * (ambient + sum(Lambert * lightColor * attenuation))
      * vertexColor * texture
      + sum(specTerm) + emissive
specTerm = specularColor * strength * lightColor * attenuation
         * pow(max(dot(N, H), 0), shininess)
H = normalize(normalize(toLight) + normalize(cameraPos - worldPos))
```

- Directional lights: attenuation is 1; the light direction is used as-is.
- Point lights: `toLight = normalize(position - worldPos)`, attenuation is
  `1 / (constant + linear * d + quadratic * d * d)`.
- Specular only appears where diffuse light is positive (`dot(N, L) > 0`).
- The view vector uses the camera world position (translation of
  `inverse(frame.view)`), so highlights change when the camera moves.
- Normals use the model matrix's inverse-transpose normal matrix and are
  normalized; flat mode evaluates one normal per face at the centroid, Gouraud
  mode evaluates per vertex and interpolates. Unlit mode has no lighting.
- Existing `m3_frame`/`m3_lighting` structs are unchanged. No new light field
  is needed; a light's color drives both its diffuse and specular terms.

## Backends

| Backend | Specular | Point lights | Unlit | Alpha blend |
|---|---|---|---|---|
| Software (`backends/software`) | Yes | Yes (up to 8) | Yes | Yes |
| WebGL2 (`backends/webgl2`) | Yes | Yes (up to 8) | Yes | Yes |
| Mock (`backends/mock`) | Records draws; no pixels | n/a | Accepts mode | n/a |

Known backend differences that are architectural, not accidental:

- The WebGL2 JS backend is a standalone browser mirror; it is not bound to the
  C core by wasm and does not render skyboxes or PPM/readback helpers.
- The mock backend intentionally performs no shading.
- The software backend clamps only when writing output; colors can exceed 1
  during shading (HDR-like light intensities).
