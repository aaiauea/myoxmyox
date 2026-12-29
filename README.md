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
