# Shadow Mapping

Mini3 supports optional directional shadow maps. Shadows are disabled by
default; with shadows disabled all backends keep their legacy output.

## Public API

- `m3_shadow_settings` (`include/mini3/m3_shadow.h`):
  - `enabled`, `light_index`, `map_size`, `bias`, `pcf_samples`.
  - `m3_shadow_settings_init()`, `m3_shadow_settings_set_map_size()`,
    `m3_shadow_settings_set_bias()`, `m3_shadow_settings_set_pcf_samples()`.
- `m3_frame_set_shadows(frame, settings)` enables/updates shadows for a frame.
  Returns 1 when a shadow pass is active.
- `m3_draw_item.cast_shadows` / `receive_shadows`.
- `m3_material_set_cast_shadows()` / `m3_material_set_receive_shadows()`.
- `m3_node_set_cast_shadows()` / `m3_node_set_receive_shadows()`.
- Software inspection: `m3_software_shadow_map_size()`,
  `m3_software_read_shadow_map()`.

## Behavior

- One directional light per frame casts shadows (selected by `light_index`).
- Orthographic light-space projection fitted to caster bounds.
- Only that light's Lambert diffuse and Blinn-Phong specular are attenuated;
  ambient, emissive, point lights, and other directional lights are unchanged.
- PCF: `pcf_samples = 1` gives hard shadows; larger values use an NxN box
  filter. Out-of-frustum fragments are treated as lit.
- Depth bias reduces shadow acne.

## Limitations

- Single directional light; no cascaded, point, or spot shadows.
- Orthographic projection only.
- Box PCF only; no percentage-closer soft shadows beyond the kernel.
- WebGL2 shadow pass creates temporary geometry per caster draw.
