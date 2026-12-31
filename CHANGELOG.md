# Changelog

## 0.3.1 (unreleased)

- Character customization, Roblox-style: avatar body shape (`height`, `width`,
  `depth`, `head`, `arms`, `legs`; defaults 1.0, clamped) stored on the
  character, undoable, saved in character format v2 (v1 still loads), applied
  by `build_character_model` so parts and hats scale from the ground up.
- New hats: top hat, cap, crown (with the existing cowboy and head cube).
- Game API tail: `character_get_body_shape`, `character_set_body_shape`.
- Character C API: `myx_character_set_body_shape`, `_get_body_shape`,
  `_set_body_fields`, `_get_body_fields`, `_set_height`,
  `_default_body_shape`.
- Host launcher: `--char-height/--char-width/--char-depth/--char-head/
  --char-arms/--char-legs/--char-hat` overrides and a `Character:` printout.
- Docs: `docs/character-customization.md`.

## 0.3.0

- Mini3 dependency migrated from `45e4569` (0.1.0, 8 local patches) to
  v0.2.0 (`21f60e978a38bcaaf573472b6f9cd772c29feb24`). `third_party/mini3` is
  a verbatim sync; local patches and the `myx_quat_math.h` workaround are
  removed.
- Resolution/DPI: `myx_runtime_resize`, `myx_runtime_set_display_density`,
  `myx_runtime_set_logical_size`, `myx_runtime_display_info_get`,
  `myx_runtime_pointer_to_logical/_to_ndc`, `myx::MyxDisplay`,
  `MyxRenderer::resize`. Arbitrary framebuffer sizes and runtime resizes in the
  software and GLES3 backends; camera aspect follows physical pixels.
- Android: `surfaceChanged` queues surface size/density to the render thread;
  the EGL/GLES target is resized in place (renderbuffer storage reallocated,
  framebuffer name reused); touch coordinates mapped to logical/NDC.
- Specular: Game API `material_set_specular`,
  `material_set_specular_strength`, `material_set_shininess`; implemented in
  the GLES3 shaders with camera position, directional and point lights.
- Host launcher: `--width/--height/--density` options and display info output.
- Tests: `display_specular` plus upstream `mini3_resolution_specular`.

## 0.2.0
- Previous release (CI fixes, release version detection).
