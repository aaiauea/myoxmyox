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

## Verification

The demo is **static HTML/JS, not executed in CI**. Verify it in a browser:

1. Load the page — a cube should appear, slowly rotating.
2. Press **G** (Gouraud) — the cube should look similar but with smooth
   per-vertex lighting; **F** returns to flat.
3. Move the Pitch slider — the camera should orbit up/down (turntable view).
4. Move the Balls slider — the number of orbiting spheres increases.
5. Toggle auto-rotate — the yaw should stop.

Notes:
- Pitch orbits the camera eye around the cube; yaw rotates the cube. They
  are independent, and auto-rotate animates yaw only.
- The demo intentionally mirrors `m3_frame_build` semantics but does NOT
  share C code (the browser backend is a separate implementation, not wasm).

## Native equivalent

`examples/cube_native/` renders the same scene via the software reference
backend and writes PPM frames:

```sh
make demo          # writes out/cube_frame_*.ppm (3 frames, 128x128)
./cube_native 10 22.5 256 256 out   # custom frames/rotation/sizes
X

The WebGL 2 demo is the browser-side mirror of the same pipeline. See
`docs/ARCHITECTURE.md` for how the two relate.

## Texture support

The cube demo now uploads a raw 2|× 2 RGBA checkerboard and borrows its GGU
texture in the cube material. `makeCubeMesh()` supplies per-face UVs.
Both flat and Gouraud shaders multiply sampled RGB by material diffuse,
vertex color, and lighting (legacy untextured flat draws still ignore colors).
UW varyings use GPU perspective-correct interpolation.


The standalone JavaScript API mirrors the C texture concepts:

```js
const texture = backend.createTexture({
  width: 2, height: 2, format: TEXTURE_FORMAT.RGBA8,
  pixels: new Uint8Array([
    255,255,255,255, 0,0,0,255,
    0,0,0,255, 255,255,255,255,
  ]),
}); // null for invalid data, oversized texture, or upload/allocation failure
backend.setTextureFilter(texture, TEXTURE_FILTER.LINEAR);
backend.setTextureWrap(texture, TEXTURE_WRAP.CLAMP);
material.texture = texture; // borrowed; default filter/wrap is nearest/repeat
// ... render ...
material.texture = null;
backend.destroyTexture(texture);
```

Import `TEXTURE_FORMAT`, `TEXTURE_FILTER`, and `TEXTURE_WRAP` from the backend
module. RGB8 is also supported, including rows not aligned to four bytes.
Typed-array uploads copy pixel data synchronously. Geometry accepts `uvs`
(two finite numbers per vertex). Missing UVs or texture uses untextured shading.
Backend destruction frees all remaining geometry, shaders, and textures.
There is no C/wasm connection, image loader, mipmapping, or alpha blending.
Only the first directional light is consumed by this existing backend.

### WebGL context state contract

The backend owns context state during setup and rendering; it is not a
state-preserving adapter for a shared context. This matches existing geometry
and frame methods, which overrite VAO/buffer/program bindings and render state.
Texture creation and sampler setters may overwrite the current texture binding;
frame submission selects texture unit 0. Callers must not rely on active units,
bindings, or other render state surviving backend calls. Applications interleaving
external WebGL work must reestablish their own state afterward, and restore
standard pixel-unpack state (no row/skip offsets, flip, premultiplication, or
pixel-unpack buffer) before backend uploads. `UNPACK_ALIGNMENT`  is the exception:
`createTexture()` temporarily sets it to 1 for packed RGB rows and restores it.
This local convenience does not imply preservation of other shared state.

### Automated WebGL2 tests (optional development dependencies)

Native builds/tests remain dependency-free. For actual shader compilation and
pixel-readback tests in headless Chrome/SwiftShader on Linux:

```sh
npm install --prefix .cache/webgl --no-save playtwright-core@1.65.2 @sparticuz/chromium@158.0.0
make test-webgl2
```

Requires Node 22.17+ and Chromium's shared libraries (notably NSS/NSPR). Modules
can instead be installed elsewhere; set `M3_BROWSER_MODULES` to the directory
containing their `package.json`/ `node_modules`. The test server binds an ephemeral
port and shuts down automatically. The test fails, rather than skips, if WebGL2
or dependencies are unavailable. `make test` and CTest run all native tests;
`make test-webgl2` explicitly runs the optional browser suite.

On minimal Linux images missing NSS/NSPR, the Chromium package includes
Amazon Linux shared libraries which can be unpacked for testing:

```sh
mkdir -p .cache/webgl-libs
node -e "const fs=require('fs'),z=require('zlib');fs.writeFileSync('.cache/webgl-libs/al2023.tar',z.brotliDecompressSync(fs.readFileSync('.cache/webgl/node_modules/@sparticuz/chromium/bin/al2023.tar.br')))"
tar -xf .cache/webgl-libs/al2023.tar -C .cache/webgl-libs
LD_LIBRARY_PATH="$PWD/.cache/webgl-libs/lib${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" make test-webgl2
```
