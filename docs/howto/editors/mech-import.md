# Convert a mech model with fk_bake

`fk_bake.py` turns a skinned mech GLB (a model whose parts are placed by its skeleton) into one static, assembled, textured GLB at game size. This page bakes a tiny two-box demo model. To put a new mech into the game, with a walk, follow [add-a-mech.md](../add-a-mech.md): it uses a different route (a new mesh on a stock skeleton).

TODO(screenshot): `DemoMech.glb` open in a glTF viewer, showing the torso box and the arm box in their assembled positions.

## Requirements

| What | Detail |
|---|---|
| The tools | The `modkit` folder of the release, or a source checkout. `tools/mech_import/` and the demo script are in both. |
| Python | Python 3 with NumPy (`py -3 -m pip install numpy`). Both the demo script and `fk_bake.py` need it. |
| A model of your own (later) | A skinned GLB. If it is an FBX, convert it first with FBX2glTF: `FBX2glTF -i model.fbx -o model -b`. |

## Concepts

- **Skinned model.** Ripped mech models store each part around the origin, and only the skeleton moves the parts into place. Imported as they are, the parts pile up at the origin.
- **Baking.** `fk_bake.py` reads the skeleton, moves every vertex to its rest pose once, drops damage and UI meshes, scales the model to the height you ask for and writes one static GLB.
- **Static output.** The baked model has no working skeleton. A mech that walks in game uses the route in [add-a-mech.md, Part 2](../add-a-mech.md#part-2-a-new-chassis-on-a-stock-skeleton) instead.

## Using the tool

Run both commands from the `modkit` folder (or the checkout folder).

### 1. Make the demo model

```
py -3 docs/howto/examples/editors/mech-import/make_demo_skinned_glb.py DemoSkinned.glb
```

It writes `DemoSkinned.glb`: a torso box and an arm box on a two-bone skeleton.

### 2. Bake it

```
py -3 tools/mech_import/fk_bake.py --src DemoSkinned.glb --out_glb DemoMech.glb --target_height 6
```

It prints:

```
[FK_BAKE] kept 1 meshes, 16 verts, 24 tris; scaled x2.0 -> dims [5.8, 6.0, 2.4]
[FK_BAKE] wrote DemoMech.glb
```

### 3. Your own model

Run the same bake on your GLB. The other options:

| Option | What it does |
|---|---|
| `--target_height` | Height of the finished model, in game units (default `25.44`). |
| `--albedo your_albedo.png` | Embeds the colour texture. The image keeps the file's name, and the game derives the `.tga` name from it. |
| `--normal`, `--emissive` | The same for the normal and glow maps (PNG). |
| `--drop` | Comma-separated name fragments; meshes whose names contain one are left out. The default is `blip,uix,_dmg,_explode`; a value you give replaces it. |
| `--embed_max` | Largest edge of an embedded texture, in pixels (default `512`). |
| `--out` | Also writes the geometry as an OBJ file, for a quick look. |

## How it works

The tool computes each joint's rest-pose position from the skeleton, skins every vertex once with those positions, drops the meshes `--drop` names, scales the result to `--target_height` and writes one mesh. The output carries no skeleton and no animation clips.

## Check it worked

`DemoMech.glb` exists, the tool printed the two `[FK_BAKE]` lines above, and the model is 6 units high. Open it in any glTF viewer: both boxes sit in their assembled positions, not at the origin.

## Best practices

**Do**
- Run the commands from the folder the paths are written for (here, the `modkit` folder).
- Convert FBX files with FBX2glTF.

**Don't**
- Import the raw skinned GLB without baking it: the parts pile up at the origin.
- Flip the UV V axis. The source and the output use the same convention.
- Use Blender's FBX importer on ripped FBX files: it can crash on them.

**Debugging**
- `No module named numpy`: install NumPy for the `py -3` you run.
- A file-not-found error on `--src`: you are in another folder; give the full path.

## Limits

- The output is a static mesh with no skeleton or clips, so it cannot walk.
- Weapon mounts are not part of the bake.
- Using a baked mesh in game (an `[Import]` block in the mech's `.ini`, the GLB and its `.tga` in `data/tgl/`) is described in `tools/mech_import/README.md` and was not tried for this page. In a mod those files go under the mod's own `data/tgl/`, as [add-a-mech.md](../add-a-mech.md) shows. Only the highest level of detail of a mech uses the import.

## Verification

- Run for this page: both commands above, with the output shown (exit code 0). A bare output name such as `DemoMech.glb` works.
- Not run: loading a baked mech in game.

## Related

- [add-a-mech.md](../add-a-mech.md): a new variant, or a new chassis that walks
- [Editors and tools index](README.md)
