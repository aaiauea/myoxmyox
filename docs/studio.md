# Myoxmyox Studio (`myx_studio`)

`myx_studio` is a graphical entry point for Myoxmyox: an avatar lab and
renderer showcase. It needs no X11/SDL window. The desktop build produces it
next to `host_launcher`:

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
./build/myx_studio
```

In a terminal it renders with ANSI truecolor half blocks (the framebuffer is
`columns × rows*2` pixels) and reads keys from raw `termios` stdin. Without a
terminal, or with `--frames`/`--out`, it runs headless and can write a PNG.

## Scene

The scene is built only through the public Game API and 2D API:

- gradient skybox, a checker-textured reflective floor, a showcase ring,
  pedestal and trim ring;
- the active character (`build_character_model`), rotating on the pedestal;
- primitive showcase: sphere, cylinder, cone, torus and a translucent glass
  block, each with specular highlights (the torus and cone animate);
- an unlit emissive orb that circles the avatar and carries a moving warm
  point light; a cool point light on the other side and a warm key light;
- a textured particle fountain with a soft round sprite;
- three raycast-projected ring decals at start; `B` stamps more;
- HUD panels drawn with the 2D API: gradient rounded panels, slider bars
  (gradient fill in a rounded track), key badges, ring icon and a built-in
  5×7 bitmap font (ASCII 32–90, lowercase folded to uppercase).

Changing the avatar (shape or hat) rebuilds the world (about 70 ms on the
software backend at 800×500) while keeping camera, time and toggle state.

## Interactive controls

| Key | Action |
| --- | --- |
| `A`/`D` or arrows | orbit yaw |
| `W`/`S` or up/down | orbit pitch |
| `-`/`+` | zoom out/in |
| `T`/`G` | height +/− 0.1 (0.5..2.0) |
| `Y`/`H` | width +/− 0.1 |
| `U`/`J` | head +/− 0.1 |
| `I`/`K` | legs +/− 0.1 |
| `N` | next hat |
| `R` | reset body shape |
| `L` | lights on/off (raises ambient when off) |
| `P` | particle emission on/off |
| `B` | stamp a decal at the next spot |
| `Space` | pause/resume animation |
| `Q`, `Esc`, Ctrl-C | quit |

`Ctrl-C` and `SIGTERM` restore the terminal state. Terminal resizes are
detected on the next frame and the framebuffer/camera aspect follow.

The HUD is responsive: wide terminals (≥ 760 wide) show the info and
controls panels side by side; medium widths show the info panel and a short
key hint pill; small screens (< 420×250) switch to a 1× font and a compact
text panel.

The interactive modes were exercised through the headless renderer and PNG
inspection in tests; the raw-terminal input loop was not driven by an
interactive terminal in the automated suite.

## Headless mode

```bash
./build/myx_studio --frames 30 --out build/studio.png --width 960 --height 600
./build/myx_studio --frames 10 --keys "TNNB" --out build/alt.png \
  --hat crown --char-height 1.5 --char-width 1.2
```

Options:

| Option | Meaning |
| --- | --- |
| `--frames N` | render N frames (1/30 s steps) and exit |
| `--out FILE.png` | write the final frame as PNG |
| `--width W`, `--height H` | framebuffer size (default 800×500) |
| `--keys STR` | feed one key per frame after the first frame |
| `--hat none\|cowboy\|head_cube\|top_hat\|cap\|crown` | set the active character's hat |
| `--char-height/--char-width/--char-head/--char-legs F` | shape overrides (0.5..2.0) |
| `--save-root DIR`, `--char-dir DIR` | runtime save and character directories (default `.myoxmyox_studio/...`) |
| `--help` | usage |

If the character directory is empty, Studio creates a default "Player" with
a cowboy hat. Headless mode prints one summary line:

```
studio: frames=6 480x300 backend=mini3-software visible_pixels=144000 update_ms=0.01 render_ms=44.10 decals=4
```

Studio does not persist avatar edits back to the character store; it is a
viewer and lab. The default runtime backend is the deterministic software
renderer; a GPU backend can be set by embedding the same code through
`myx_runtime_set_backend`.

## Tests

`tests/test_studio.py` (ctest `studio`) runs headless at 480×300 with scripted
keys `TNB`, verifies the summary (`visible_pixels`, `decals=4`), decodes the
PNG (CRC, dimensions, filters) and checks colour variety and brightness; it
also checks the compact layout at 120×64, command-line character options, a
bad hat name and an unknown option.
