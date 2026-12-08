<!-- doc-status: current | mod-pages-1 2026-12-08 | status: verified by doing (build ff9fab9be): the example mod's layer 7 replacement changes the sand in game, control and mod PNGs in G:/mc2-proofs/mod-pages-1/detail_ctl and detail_mod, no [MOD] ERROR lines in the log -->
# How do I add a terrain detail texture?

Goal: change the fine surface relief of the ground (sand, grass, dirt) with your own detail normal layer.

Worked example: replace the beach sand layer with a grid of round bumps, so the effect is easy to see.

## You need

- The released game, installed.
- Python 3 with numpy (`py -3 -m pip install numpy`), for the example script.
- `docs/howto/examples/add-a-detail-texture/make_detail_layer.py` from the `modkit` folder (see "Before you start" in the [index](README.md)). Run it from the `modkit` folder, with your game folder in the paths.

## Background

The terrain draws a stack of detail normal layers on top of the map's colour. The stack is one array texture. Every layer is 2048 x 2048, 8-bit RGBA, with 12 mip levels, stored as KTX2. A layer that does not match is rejected, and the game falls back to its own layers.

The layers come from these files:

| Layer | Ground | File |
|---|---|---|
| 0 to 5 | the stock materials | `data/textures/mat0_normal.ktx2` to `mat5_normal.ktx2` |
| 1 | grass (replaced by the turf layer unless a mod supplies `mat1_normal`) | `data/terrain_layers/grass_turf_normal.ktx2` |
| 2 | dirt | `data/terrain_layers/dirt_sand_normal.ktx2` |
| 6 | ground under forest | `data/terrain_layers/forest_floor_normal.ktx2` |
| 7 | beach sand (needs layer 6) | `data/terrain_layers/beach_sand_normal.ktx2` |

In a normal layer, RGB is the tangent-space normal. Layer 7 also uses alpha as a grain value.

The stock layers ship inside the game's `.mc2pak` archives; the release also keeps some as loose files (for example `data/terrain_layers/beach_sand_normal.ktx2`). Either way, a loose file at the same path in a mod shadows the stock one.

## Worked example

1. Make the folders:

   ```
   mods/howto-detail-layer/mod.json
   mods/howto-detail-layer/data/terrain_layers/
   ```

   `mod.json`:

   ```json
   { "id": "howto-detail-layer", "name": "How-to: detail layer", "description": "Replaces the beach sand detail normal with a bump grid." }
   ```

2. Make the layer. The file is about 22 MB, because it is not block-compressed:

   ```
   py -3 docs/howto/examples/add-a-detail-texture/make_detail_layer.py <game>/mods/howto-detail-layer/data/terrain_layers/beach_sand_normal.ktx2
   ```

   The script writes a 2048 x 2048 RGBA8 KTX2 with 12 mips. It holds round bumps, 128 pixels apart.

3. Start the game with `MC2_ACTIVE_MOD=howto-detail-layer` and load mission 1. Look at the sand at the water's edge.

## Check it worked

A band of round bumps runs along the shoreline, where the beach sand layer is drawn. Farther inland the ground keeps the stock dirt and sand relief. Layer 7 is a beach layer, so it shows only on the beach.

![Round bumps on the beach sand at the water's edge](images/add-a-detail-texture.jpg)

## Common mistakes

- Wrong size or format. A layer must be exactly 2048 x 2048, RGBA8, with the full mip chain. Anything else is rejected and the stock layer is used. The game logs `[MOD] ERROR terrain detail layer N '<file>' not used: ...` with the numbers to fix, and `mc2mod.py check` prints an `ERROR terrain detail layer` line and exits 1. It does not say so on screen.
- Wrong folder. Layers 6 and 7 are in `data/terrain_layers/`. Layers 0 to 5 are in `data/textures/`.
- Layer 7 without layer 6. The beach layer is only used when the forest layer loads. Both ship with the game, so replacing only layer 7 is fine.
- A flat layer. A normal layer with no relief is RGB `128, 128, 255`.
- Huge file. Uncompressed 2048 x 2048 with mips is about 22 MB. Compressed layers are smaller. See [replace-a-texture.md](replace-a-texture.md).

## Limits

- Detail layers exist for terrain only. There is no per-mod detail layer for props. A prop's surface detail is its own texture plus an optional normal map in its material slot. See [add-a-prop.md](add-a-prop.md).
- You replace the layers the game has. You cannot add a ninth layer, or tie a new layer to a ground type from a mod.
- `data/terrain_materials.json` is not read for this today. Edits to it change nothing.
- The example layer is uncompressed. A block-compressed normal layer (BC5) was not tried for this page.
