# Character customization

Characters are blocky humanoids with six body parts (head, torso, left/right
arm, left/right leg), a painted skin per part, a hat with a tint, and a
**body shape** in the style of Roblox avatar scaling.

## Body shape (`myx_body_shape`)

Each field is a multiplier around `1.0` (the default character):

| Field | Effect | Range |
|---|---|---|
| `height` | overall body height (all parts scale vertically and off the ground) | 0.5 .. 2.0 |
| `width` | torso, arm and leg width | 0.5 .. 1.8 |
| `depth` | torso, arm and leg depth | 0.5 .. 1.8 |
| `head` | head size on all axes (the hat scales with it) | 0.5 .. 2.0 |
| `arms` | arm length only | 0.5 .. 2.0 |
| `legs` | leg length only | 0.5 .. 2.0 |

Values are clamped to the range; `NaN` falls back to `1.0`. The model is built
from the ground (`y = 0`) up, so a taller or shorter character still stands on
its feet. `scale` passed to `build_character_model(world, character, scale)`
is the height in world units when `height == 1.0`.

### C API (`character/myx_character.h`)

```c
myx_body_shape shape = { 1.4f, 0.9f, 1.0f, 1.2f, 1.0f, 1.1f };
myx_character_set_body_shape(c, &shape);   /* clamped, undoable */
myx_character_set_height(c, 0.8f);          /* convenience: only height */
myx_character_get_body_shape(c, &shape);
float fields[MYX_BODY_FIELDS];              /* height,width,depth,head,arms,legs */
myx_character_get_body_fields(c, fields);
myx_character_set_body_fields(c, fields);
```

Body changes are part of undo/redo and are saved with the character (format
version 2). Version 1 characters still load and get the default shape.

### Game API (`myx_game_api.h`, tail — check `struct_size`)

```c
float shape[6];
api->character_get_body_shape(api->get_active_character(), shape);
api->character_set_body_shape(api->get_active_character(),
                              1.6f, 0.8f, 1.1f, 1.3f, 0.9f, 1.2f);
myx_node root = api->build_character_model(world, api->get_active_character(), 1.8f);
```

The setter edits the runtime-owned active character in place (clamped, undoable).
Call `build_character_model` again to rebuild the model with the new shape; the
old model nodes stay in the world until the game replaces the world.

## Hats

`MYX_HAT_NONE`, `MYX_HAT_COWBOY`, `MYX_HAT_HEAD_CUBE` (the original V0.1 hats),
plus `MYX_HAT_TOP_HAT`, `MYX_HAT_CAP`, `MYX_HAT_CROWN`. Hats use the hat tint
and follow the head size and height. The cap visor points toward `-Z`.

## Skins and colors

Each part has a 32x32 RGBA skin that is the part's texture, so body colors and
face/clothing details are painted with the existing skin editor operations
(`draw_pixel`, `fill`, `erase_pixel`, `clear_part`, mirroring, undo/redo).

## Host harness flags

`host_launcher --run game.myxm` accepts these character overrides for testing
(not persisted):

```text
--char-height H  --char-width W  --char-depth D
--char-head S    --char-arms A   --char-legs L
--char-hat none|cowboy|head_cube|top_hat|cap|crown
```

The launcher prints a `Character:` line with the effective hat and shape.
