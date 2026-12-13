# ADR 0006: Surface sizing, touch affordances, and native GPU backend status

The Android host now forwards the actual surface width/height to the runtime.
The runtime resizes Mini3's renderer viewport and updates the active camera
aspect ratio; the Android bitmap is recreated only when its dimensions differ.
The existing 2D presentation remains independently letterboxed to preserve
content proportions. Runtime callers may use `myx_runtime_resize` directly.

Android currently draws a translucent virtual stick and jump affordance over
the presented frame. The stick and jump each track pointer IDs independently,
so a second finger can activate jump while the first steers. This first control
set is fixed to responsive corner anchors; configurable game-defined control
layouts and per-control visibility have not been added yet.

The software backend remains the selected backend. Its black framebuffer clear
uses a bulk zero-fill; non-black clears still use a component loop. A borrowed
packed RGB-float view avoids a virtual function call per pixel during RGBA
conversion. The view remains valid only until backend resize or destruction.

## Explicitly incomplete

There is no native OpenGL ES backend or EGL context/surface lifecycle in this
revision. The renderer wrapper still creates the Mini3 software backend and
Android still copies CPU pixels to a bitmap. The Android SurfaceView is acquired
as a Java Canvas surface, not passed to native EGL. Replacing that path safely
requires coordinating EGL creation/current-thread ownership, surface recreation,
context loss, GPU resource teardown/re-upload, and a GPU present path while
retaining software readback for host/tests. No GPU implementation is claimed.

The Android touch affordance is host-side Canvas drawing, not game 2D API
rendering; action registration/custom layouts and directional controls beyond
the stick/jump button remain future work. This ADR records remaining scope so
the first surface/touch/software improvements are not mistaken for completion
of the requested GPU/mobile foundation.
