# How do I convert a mech model for the game?

Goal: turn a skinned mech GLB into a static, assembled GLB the game can import.

Status: the conversion with `fk_bake.py` is **verified by doing** on a tiny original model. Loading a converted mech in game was **not performed**.

For the full steps to add a mech to the game, follow [add-a-mech.md](../add-a-mech.md). This page covers only the conversion tool.

## You need

- The `modkit` folder of the release (or a source checkout). `tools/mech_import` is in both.
- Python 3 with NumPy.
- Your own mech model. If it is an FBX, convert it to a skinned GLB first with FBX2glTF (`FBX2glTF -i model.fbx -o model -b`).

## What it does

Ripped mech models store each part around the origin, and only the skeleton moves the parts into place. If you import the raw mesh you get a pile at the origin. `fk_bake.py` reads the skeleton, moves every vertex to its rest pose once, drops damage and UI meshes, scales the model to game size and writes one textured static GLB.

## Worked example: a two-box mech

1. Make the demo model. The script is in `docs/howto/examples/editors/mech-import/`:

   ```
   py -3 make_demo_skinned_glb.py DemoSkinned.glb
   ```

   It writes a torso box and an arm box on a two-bone skeleton.

2. Bake it:

   ```
   py -3 tools/mech_import/fk_bake.py --src DemoSkinned.glb --out_glb out/DemoMech.glb --target_height 6
   ```

3. Add `--albedo your_albedo.png` when you have a texture. The embedded image keeps the albedo's name, and the game derives the `.tga` name from it. `--normal` and `--emissive` work the same way.

## Check it worked

`out/DemoMech.glb` is written (the tool prints kept 1 meshes, 16 verts, 24 tris, and scales it to 6 high) and holds both boxes in their assembled positions. Open it in any glTF viewer. I did not capture a screenshot of it.

## Use it in game

From the tool's own README. I did not perform these steps:

1. Copy the GLB to `data/tgl/`.
2. Copy the albedo `.tga` to `data/tgl/`.
3. Add this to the mech's `data/tgl/<mech>.ini`:

   ```
   [Import]
   st Source = "DemoMech"
   ```

Only the highest detail level of a mech with this block uses the importer.

## Common mistakes

- An output name with no folder part (`--out_glb DemoMech.glb`). The tool crashes. Write it as `out/DemoMech.glb`.
- Importing the raw GLB without baking it. The parts pile up at the origin.
- Flipping the UV V axis. Source and output use the same convention.
- Using Blender's FBX importer on ripped FBX files. It can crash. Use FBX2glTF.

## Limits

- Animation clips ride along in the converted file, but the game does not play them from the import yet.
- Weapon mounts are a separate piece of work.
- Only the highest detail level uses the import.

Back to the [editors index](README.md).
