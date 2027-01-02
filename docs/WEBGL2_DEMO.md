# WebGL 2 Browser Demo

`demo/webgl2/index.html` is a static page that renders a rotating, lit cube
plus orbiting spheres through the same renderer contract as the native
backends (mock / software). No build step — the page is served as-is.

## Quick start

```sh
# Serve from the repository root (the page imports the backend JS via a
# relative path, so repo-root serving keeps the module graph intact):
python3 -m http.server 8080
# then open:
#   http://localhost:8080/demo/webgl2/
```

Or open `demo/webgl2/index.html` directly in a browser (file:// URLs often
block module imports — serve it instead if so).

Requirements: a modern browser with WebGL 2 (Chrome, Edge, Firefox, Safari
16.4+). No build tools, no native extensions.

## What it shows

- Rotating, lit cube (flat + Gouraud shading; the backend also adds unlit)
- Specular highlights, up to 4 directional and 8 attenuated point lights,
  emissive and alpha-blended materials (see `docs/SPECULAR.md`)
- Orbiting spheres (same pipeline, per-draw model matrices)
- A fully self-contained implementation of the renderer contract in JS
  (`backends/webgl2/m3-webgl2-backend.js`)
- Keyboard shortcuts: F = flat, G = Gouraud, R = reset, space = auto-rotate