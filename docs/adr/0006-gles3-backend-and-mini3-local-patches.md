# ADR 0006: Optional GLES3 backend and reviewed Mini3 local patches

- Status: Accepted
- Date: 2026-12-29
- Supersedes: ADR 0005

## Context

Upstream Mini3 provides the renderer vtable but no native Android/desktop GLES
backend. Myoxmyox needs a GPU path on Android without making GPU support a
requirement for the host or for devices which cannot create an ES 3 context.
The current vendored tree also contains a small set of Myoxmyox-local changes
needed by the software and skybox integrations. ADR 0005's statement that the
vendored tree is read-only no longer describes that tree.

## Decision

1. Keep Mini3's `m3_renderer_interface` as the scene/draw contract. Myoxmyox
   owns the optional GLES3 implementation in `renderer/gles/` and the platform
   EGL adapter in `platform/android/app/src/main/jni/`. The host continues to
   select the in-memory software backend by default. Android tries GLES3 and
   explicitly selects software before destroying a GPU context on failure.
2. The Game API remains a C function table with optional, `struct_size`-guarded
   tails. Backend selection is a native runtime extension, not a Game API ABI
   change.
3. The Mini3 base revision remains `45e4569653ac35c8ee864de38dbd7ba422d0a3da`.
   The only local production-source patches are the files enumerated in
   `docs/mini3-integration.md`: software rasterization/readback helpers and
   read-only skybox introspection. They are Myoxmyox local modifications under
   Mini3's MIT license, not an upstream commit, merge, or pushed change. All
   other vendored Mini3 production files remain at the base revision.
4. Future Mini3 updates must be reviewed against this patch list. A downstream
   consumer must not describe the patched tree as an unmodified upstream
   checkout or silently replace the local base with a newer upstream HEAD.

## Consequences

- Host rendering and tests remain executable without a GPU.
- Android can present through EGL/GLES3 when a compatible context and shader
  resources are available; otherwise it retains the portable software path.
  Fake-GL tests are not a substitute for SDK linking or device validation.
- The local Mini3 patch surface is explicit and reviewable. Skybox face
  textures remain borrowed and must outlive their users; the introspection API
  does not transfer ownership.

## References

- `docs/mini3-integration.md`
- `renderer/myx_render_backend.h`
- `renderer/gles/m3_gles_backend.c`
- `platform/android/README.md`


## Update: Mini3 0.2.0 (December 2026)

The local Mini3 patches described above were contributed upstream in Mini3
v0.2.0 (commit `21f60e978a38bcaaf573472b6f9cd772c29feb24`), together with
resolution/DPI foundations and Blinn-Phong specular. `third_party/mini3` is
now a verbatim sync with no local patches; see `docs/mini3-integration.md`.
