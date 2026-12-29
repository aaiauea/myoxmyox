# ADR 0002: Live skin-texture updates through mini3

- Status: Accepted
- Date: 2026-12-06
- Context

  The character skin editor edits six RGBA8 textures live, and the 3D preview
  must reflect changes immediately. mini3's `m3_texture` is **immutable**:
  `m3_texture_create()` copies the pixel buffer and there is no
  `m3_texture_update()` / `m3_texture_set_pixels()` function.

- Decision

  Myoxmyox owns a small texture wrapper layer (`TextureWrap` in
  `runtime/myx_runtime.cpp`, created/tracked alongside the world). When a
  texture's pixels change, the wrapper creates a fresh `m3_texture` from the
  new pixels and destroys the previous one, then re-attaches it to the current
  `m3_material` binding (the material only borrows the texture; destroying the
  material does not destroy the texture). One current material↔texture binding
  is recorded per material so `myx_texture_update` (Game API) can re-attach
  after recreation without restoring a stale binding. The runtime also
  invalidates the old backend texture handle before destroying its source.

- Consequences

  - Cost per edit is a small source allocation/copy plus Mini3's snapshot
    allocation/copy (default 32×32×4 = 4 KiB per part). This is negligible for
    interactive editing and for the six-part character.
  - This must be revisited if/when mini3 gains a runtime texture-upload API; the
    wrapper isolates the rest of the codebase from that change.
  - Documented as an explicit workaround in `docs/mini3-integration.md`.

- References

  - `third_party/mini3/include/mini3/m3_texture.h` (`m3_texture_create`, no
    update fn).
  - Wrapper: `TextureWrap` + `api_texture_update` in `runtime/myx_runtime.cpp`.
