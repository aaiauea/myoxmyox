# Myoxmyox

**Myoxmyox is a Roblox-inspired game platform prototype.** The current
playable slice is a small third-person character scene built on the Mini3
rendering core, with a native software-rendered demo and a touch-first WebGL 2
browser demo.

The project is in early development. The player scene is a foundation to build
on, not a finished game platform.

## What works today

- A third-person player controller with camera-relative movement, gravity,
  jumping, and smooth character facing.
- An orbiting follow camera with adjustable pitch and drag-to-look input.
- A checkerboard baseplate and a labeled, textured cube character.
- A native C demo using the software renderer.
- A browser demo using the WebGL 2 backend, with desktop and mobile controls.
- A renderer-agnostic C11 rendering core (Mini3) with scene graphs, meshes,
  materials, textures, cameras, lighting, and software/mock/WebGL 2 backends.

## Try the player scene

### Browser

From the repository root, start a local web server:

```sh
python3 -m http.server 8080
```

Open [http://localhost:8080/demo/player_web/](http://localhost:8080/demo/player_web/)
in a WebGL 2-capable browser.

**Controls**
- Desktop: WASD to move, Space to jump, and drag to look around.
- Touch: use the on-screen joystick to move, drag to look, and tap JUMP.

### Native software-rendered demo

Build and run the scripted player scene:

```sh
make player-demo
```

The demo writes numbered PPM frames into `out_player/`. You can adjust the
frame count and output dimensions by invoking the built executable directly:

```sh
mkdir -p build
cc -std=c11 -Wall -Wextra -O2 -I include -I tests -I backends -I . \
  examples/player_native/main.c \
  backends/software/m3_software.c \
  src/m3_math.c src/m3_scene.c src/m3_geometry.c src/m3_material.c \
  src/m3_texture.c src/m3_light.c src/m3_skybox.c src/m3_camera.c \
  src/m3_renderer.c src/m3_frame.c src/m3_viewport.c \
  game/game_player.c game/game_camera.c game/game_world.c \
  -lm -o build/player_native

./build/player_native 60 640 360 out_player
```

## Build and test

Requirements: a C11 compiler and Make. The native tests and software demos
depend only on the C library and the math library.

Run the native test suites:

```sh
make test
```

Build the native renderer demos:

```sh
make demo
make texture-demo
make specular-demo
make player-demo
```

The optional WebGL 2 backend browser tests require Node.js and the browser-test
dependencies described in [docs/WEBGL2_DEMO.md](docs/WEBGL2_DEMO.md):

```sh
make test-webgl2
```

CMake is also supported:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
ctest --test-dir build --output-on-failure
```

## Project layout

```
include/game/       Myoxmyox player, camera, input, and world interfaces
game/               Myoxmyox gameplay implementation
examples/player_native/
                    Native scripted player-scene demo
demo/player_web/    Touch-first browser player scene
include/mini3/      Mini3 public rendering interfaces
src/                Mini3 renderer-agnostic C11 core
backends/mock/      Test backend
backends/software/  CPU software renderer
backends/webgl2/    Browser WebGL 2 renderer
demo/webgl2/        Mini3 renderer showcase
examples/           Native renderer examples
tests/              Native and browser regression tests
docs/               Renderer architecture and backend documentation
```

## Mini3 rendering core

Myoxmyox currently uses the Mini3 rendering core for its scene graph, geometry,
materials, textures, cameras, lighting, and rendering backends. Mini3's
renderer is designed to keep the core independent of the rendering backend;
the same game scene can be rendered by the native software backend or the
browser's WebGL 2 backend.

See [docs/WEBGL2_DEMO.md](docs/WEBGL2_DEMO.md) for browser backend details and
[docs/NATIVE_BACKENDS.md](docs/NATIVE_BACKENDS.md) for the native backend
interface.

## Status

Myoxmyox is a work in progress. The current milestone is a small playable
third-person scene and the foundations needed to grow it into a game platform.
Expect APIs, controls, and project structure to change as development
continues.

## License

Myoxmyox is licensed under the **GNU General Public License v3.0 only**; see
[LICENSE](LICENSE). Portions derived from the upstream Mini3 project retain
their MIT license notice; see [LICENSE-MINI3](LICENSE-MINI3).
