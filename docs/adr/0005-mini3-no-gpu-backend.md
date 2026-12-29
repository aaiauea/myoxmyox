# ADR 0005: mini3 lacks a native GPU backend — host uses the CPU backend

- Status: Superseded by ADR 0006 (2026-12-29)
- Date: 2026-12-06

> This is the historical decision record. The optional GLES3 implementation
> and the explicitly enumerated local Mini3 patches are governed by
> [ADR 0006](0006-gles3-backend-and-mini3-local-patches.md). In particular,
> the read-only consequence below is not a description of the current vendored
> tree; see `docs/mini3-integration.md` for the patch inventory.

- Context

  mini3 (`aaiauea/mini3`) is the mandated rendering backend. Inspection of its
  public API shows three backends: `mock` (call recorder, tests only),
  `software` (CPU reference rasterizer to an in-memory framebuffer, PPM export),
  and `webgl2` (a JavaScript backend for browsers). There is **no native
  OpenGL/Vulkan/AGL backend** for Android or desktop.

- Decision

  - For the host/desktop prototype and CI, Myoxmyox uses the mini3 **software**
    backend. It is a real, dependency-free CPU rasterizer (perspective-correct,
    z-buffered, flat + Gouraud shading) that renders into an in-memory
    framebuffer; Myoxmyox reads pixels out and converts them to PNG for the
    desktop harness / screenshots. This makes the entire pipeline
    (scene → frame → render) genuinely executable and testable without a GPU.
  - On Android, the **same software backend is the documented functional
    fallback** (correct but slow, unsuitable for shipping). The recommended
    production path is to implement a mini3 **GLES backend** (a new backend
    implementing `m3_renderer_interface` with `GLSurfaceView`) and select it by
    build target. That backend is out of scope for V0.1 and is the recommended
    next step.
  - Myoxmyox's renderer abstraction (`renderer/myx_renderer.*`) selects the
    backend via a `MYX_BACKEND_*` macro, so the GLES backend can be dropped in
    later without touching game/runtime code.

- Consequences

  - The V0.1 host prototype is CPU-rendered; performance targets (60 FPS) are
    therefore a documented aspiration for the GLES backend, not something the
    software backend can meet. We say so plainly.
  - mini3 must NOT be modified; Myoxmyox wraps it. The vendored copy is
    read-only (see `third_party/mini3` + `THIRD_PARTY_NOTICES`).

- References

  - Full capability report: `docs/mini3-integration.md`.
  - Backend selection: `renderer/myx_renderer.cpp`.
