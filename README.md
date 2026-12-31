# Myoxmyox

This is le Roblox ripoff, like what the description says!!!

Myoxmyox is currently in **pre-alpha**. The project is still early, and the terminal workflow below uses the development tools that exist today. There is not yet a single `myox` command.

Contributions are welcome, **especially** since I have limited resources to work on this project.

## Use Myoxmyox from a terminal

These examples are for a desktop Linux development environment with the dependencies listed in [docs/building.md](docs/building.md).

### 1. Get the source and build the engine

```bash
git clone https://github.com/aaiauea/myoxmyox.git
cd myoxmyox

cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

### 2. Run the example game

Pack the example game into a `.myxm` package, then launch it with the desktop host:

```bash
python3 tools/myxm-pack --game examples/hello_character \
  --out build/hello_character.myxm

./build/host_launcher --run build/hello_character.myxm
```

Run a specific number of frames and save a screenshot:

```bash
./build/host_launcher --run build/hello_character.myxm \
  --frames 300 \
  --out build/hello_character.png
```

The host launcher validates the package, extracts the host-compatible game binary, and runs the game in a supervised child process. The frame count controls how long the demo loop runs; it is not an interactive real-time game session yet.

### Graphical entry point: Myoxmyox Studio

`myx_studio` is an avatar lab and renderer showcase that needs no window
system. In a truecolor terminal it renders live with ANSI half blocks and
reads keys from the terminal; headless it renders frames and writes a PNG:

```bash
./build/myx_studio                       # interactive terminal studio
./build/myx_studio --frames 30 --out build/studio.png \
  --width 960 --height 600               # headless screenshot
./build/myx_studio --frames 10 --keys "TNNB" --hat crown --char-height 1.5 \
  --out build/studio_alt.png             # scripted keys and character setup
```

Use `A/D` and `W/S` to orbit, `-/+` to zoom, `T/G`, `Y/H`, `U/J`, `I/K` to
resize height/width/head/legs, `N` for the next hat, `R` to reset, `L` for
lights, `P` for particles, `B` to stamp a decal, `Space` to pause motion and
`Q` to quit. See [docs/studio.md](docs/studio.md) for the scene, controls and
headless options.

### 3. Inspect and validate game packages

Print package metadata and verify its integrity:

```bash
python3 tools/myxm-inspect build/hello_character.myxm
```

Check whether a package can be opened by the desktop host:

```bash
./build/host_launcher --check build/hello_character.myxm
```

The inspector also accepts an explicit ABI identifier:

```bash
python3 tools/myxm-inspect --abi 1 build/hello_character.myxm
```

ABI identifiers: `0` = `arm64-v8a`, `1` = `x86_64`, and `2` = `armeabi-v7a`. The desktop host defaults to its configured host ABI.

### 4. Run the test suite

```bash
ctest --test-dir build --output-on-failure
```

### 5. Build the Android app

On a machine with the Android SDK and NDK installed:

```bash
cd platform/android
./gradlew assembleDebug
```

See [docs/building.md](docs/building.md) for complete build requirements, Android setup, and CI details.

## 0.4.0 graphics and API overhaul

Version 0.4.0 adds a set of new Game API capabilities and a Studio entry
point. The append-only Game API tail (check `struct_size`) now has procedural
meshes (`mesh_sphere`, `mesh_cylinder`, `mesh_cone`, `mesh_torus`), shading
modes, material opacity and blend controls, PNG textures, node transform and
parent helpers, camera placement/orbit/FOV, editable lights, and frame timing
statistics (`get_frame_stats`). The 2D renderer gains vertical gradients,
rounded rectangles and antialiased rings. See
[docs/graphics-overhaul.md](docs/graphics-overhaul.md).

## Physics and raycasting

V0.1 ships the first physics foundation: box and sphere rigidbodies (mass,
position/rotation, linear and angular velocity, gravity, damping, restitution,
friction, static and kinematic modes) with a fixed-timestep impulse solver that
the runtime advances automatically every frame from the frame delta time,
maximum-distance rope constraints, and raycasting against scene geometry
(ray/AABB, ray/sphere, ray/triangle; nearest-hit and all-hits; correct normals
under rotation and non-uniform scaling). All of it is implemented in this
repository — no third-party physics engine — and exposed through the append-only
Game API tail. See [docs/physics.md](docs/physics.md) for the API, behaviour and
current limitations.

## Current CLI scope

The commands above are the current developer-facing workflow: configure/build, package, run the desktop demo, inspect/check packages, test, and build Android. Commands such as `myox new`, `myox install`, `myox list`, and an interactive `myox launch` are **not implemented yet** and are not presented as working commands.

## Project status

This project is in pre-alpha. The goal is an Android-first, single-player game platform with a game launcher, character editor, and game API. Features and commands are subject to change as development continues.

## License

GNU General Public License v3.0 only. See [LICENSE](LICENSE).
