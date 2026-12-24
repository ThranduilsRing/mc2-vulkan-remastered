# Add a detail texture

This example changes the fine surface relief of the ground with your own terrain detail normal layer. It replaces the beach sand layer with a grid of round bumps, so the effect is easy to see. The same steps replace any of the terrain's eight detail layers: grass, dirt, rock, forest floor and the others.

![Round bumps on the beach sand along the water's edge in mission 1, low angle](images/add-a-detail-texture.jpg)

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed |
| Python | 3.14 or newer, with NumPy (`py -3 -m pip install numpy`) |
| Example files | `docs/howto/examples/add-a-detail-texture/make_detail_layer.py` in the `modkit` folder |
| Checker (optional) | `tools/mc2mod/mc2mod.py` in the `modkit` folder |
| Where to run commands | a Command Prompt in the `modkit` folder (see "Before you start" in the [index](README.md)). `..` is then your game folder |

## Concepts

- **The detail stack.** The terrain draws a stack of detail normal layers over the map's colour. The stack is one array texture. Every layer is 2048 x 2048, 8-bit RGBA, with 12 mip levels, stored as KTX2.
- **Layer files.** Each layer is one file, and a file at the same path in a mod replaces it:

  | Layer | Ground | File |
  |---|---|---|
  | 0 to 5 | the stock materials | `data/textures/mat0_normal.ktx2` to `mat5_normal.ktx2` |
  | 1 | grass: the turf layer, unless a mod supplies `mat1_normal` | `data/terrain_layers/grass_turf_normal.ktx2` |
  | 2 | dirt: the sand and gravel layer, unless a mod supplies `mat2_normal` | `data/terrain_layers/dirt_sand_normal.ktx2` |
  | 6 | ground under forest | `data/terrain_layers/forest_floor_normal.ktx2` |
  | 7 | beach sand (only used when layer 6 loads) | `data/terrain_layers/beach_sand_normal.ktx2` |

- **What the pixels mean.** RGB is the tangent-space normal (a flat layer is RGB `128, 128, 255`). Layer 7 also uses alpha as a grain value.

## Walkthrough

### 1. Make the mod folder

```
mkdir ..\mods\howto-detail-layer\data\terrain_layers
```

Save this as `..\mods\howto-detail-layer\mod.json`:

```json
{ "id": "howto-detail-layer", "name": "How-to: detail layer", "description": "Replaces the beach sand detail normal with a bump grid." }
```

### 2. Make the layer

`make_detail_layer.py` draws a dome every 128 pixels, turns its slope into normals and builds the full mip chain:

```python
SIZE, BUMP = 2048, 128
...
def bump_normals():
    c = (np.arange(SIZE) % BUMP + 0.5) / BUMP * 2 - 1          # -1..1 inside each cell
    x, y = np.meshgrid(c, c)
    r2 = np.minimum(x * x + y * y, 1.0)
    height = np.sqrt(1.0 - r2)                                  # a round dome per cell
    gx, gy = np.gradient(height * 0.18 * BUMP / 2)              # slope, steep enough to see
    n = np.stack([-gx * 4, -gy * 4, np.ones_like(gx)], axis=-1)
    n /= np.linalg.norm(n, axis=-1, keepdims=True)
    rgb = np.clip((n * 0.5 + 0.5) * 255 + 0.5, 0, 255).astype(np.uint8)
    return np.dstack([rgb, np.full((SIZE, SIZE, 1), 255, np.uint8)])
```

Write it under the stock layer 7 name:

```
py -3 docs/howto/examples/add-a-detail-texture/make_detail_layer.py ../mods/howto-detail-layer/data/terrain_layers/beach_sand_normal.ktx2
```

It prints `wrote ... 2048x2048 RGBA8, 12 mips`. The file is about 22 MB, because it is not block-compressed.

### 3. Check the layer before you start the game (optional)

```
py -3 tools/mc2mod/mc2mod.py check --deploy .. --active howto-detail-layer
```

It prints nothing and exits 0 when the layer is usable. A layer the game would reject gives a line such as `ERROR terrain detail layer [howto-detail-layer] data/terrain_layers/beach_sand_normal.ktx2 is 1024x2048, needs 2048x2048: the game will not use it` and exit code 1.

### 4. Start the game with the mod

In a Command Prompt in the game folder:

```
set MC2_ACTIVE_MOD=howto-detail-layer
mc2.exe
```

Load mission 1 and look at the sand at the water's edge. Switching the mod on in the **MODS** column of the Game Rules screen works too: terrain layers are not held back the way stock prop textures are.

## How it works

When a mission loads, the game builds the detail stack. For each layer it opens the layer's file through the mod index, so your `beach_sand_normal.ktx2` is read instead of the stock one. Layers 6 and 7 are optional extras on top of the six stock layers: layer 7 is taken only when layer 6 loaded, and without it the beach keeps the dirt relief. If a layer does not match the others in size, format or mip count, the whole stack is retried without it, the stock layer is used, and the log says why.

## Check it worked

A band of round bumps runs along the shoreline, where the beach sand layer is drawn. Farther inland the ground keeps its stock relief.

A rejected layer shows nothing on screen. Start with `mc2.exe >stderr.log 2>&1` and look for:

```
[MOD] ERROR terrain detail layer 7 '...' not used: .... Layers must match the stock 2048x2048 layers; the game falls back to its own.
```

## Best practices

**Do**
- Make every layer exactly 2048 x 2048, RGBA8, with all 12 mips.
- Put layers 6 and 7 in `data/terrain_layers/` and layers 0 to 5 in `data/textures/`.
- Run `mc2mod.py check` after every change to a layer.

**Don't**
- Replace layer 7 and expect it on a map with no layer 6: the beach layer needs the forest layer, which the game ships.
- Edit `data/terrain_materials.json` for this: the game does not read it today.

**Debugging**
- No change in game and no `[MOD] ERROR` line: check the `[mod] [1/1] active 'howto-detail-layer'` line, and the file path under `data/`.
- After adding files to a mod that was loaded before, start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1`.

## Limits

- Detail layers exist for the terrain only. A prop's surface detail is its own texture and an optional normal map in its material. See [add-a-prop.md](add-a-prop.md).
- You replace the layers the game has. You cannot add a ninth layer or tie a new layer to a ground type from a mod.
- The example layer is uncompressed (about 22 MB). A block-compressed (BC5) normal layer was not tried for this page.

## Verification

- Steps 1, 2 and 4 were run in game on a development build of 2026-12-08: control and mod captures of the mission 1 beach differ as in the picture above, and the log had no `[MOD] ERROR` line.
- In 0.1.3 this mod was switched on from the **MODS** column of the Game Rules screen, mounted at **LAUNCH**, and its bumps showed in the mission.
- Step 3 and `make_detail_layer.py` were run on 2026-12-08, with a good layer and with a layer whose header said 1024 wide.

## Related

- [replace-a-texture.md](replace-a-texture.md): replace a building or prop texture
- [package-a-mod.md](package-a-mod.md): mod layout, switching a mod on, sharing it
