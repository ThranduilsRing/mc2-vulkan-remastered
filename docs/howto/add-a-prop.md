# Add a prop

This example shows your own mesh and texture in place of a stock building or prop. A water tower with four legs, a blue tank and a red cone roof replaces the lookout tower in mission 1. The example script writes every file, so you can read a complete, working prop mod before you build your own in a modelling tool.

![The blue water tower with a red roof standing on the shore where the lookout tower was, mission 1, low angle](images/add-a-prop.jpg)

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed |
| Python | 3.14 or newer. The example needs nothing else |
| Example files | `docs/howto/examples/add-a-prop/make_prop.py` in the `modkit` folder |
| Where to run commands | a Command Prompt in the `modkit` folder (see "Before you start" in the [index](README.md)). `..` is then your game folder |

## Concepts

- **Two halves of a prop.** The object definition is the game-logic half: footprint, hit points, collision, what the map stores. The mesh and texture are the picture half.
- **Render override.** A mod can replace the picture half of a stock prop with a record in `data/model_overrides/models.json`. The object definition stays as it was.
- **Appearance name.** The map holds the prop's appearance name, such as `lookouttower`. Every prop of that name in every map gets the new mesh.

## Walkthrough

### 1. Find the appearance name

Start the game with the trace on and load the mission:

```
set MC2_DEV=1
set MC2_MODOVERRIDE_TRACE=1
mc2.exe >stderr.log 2>&1
```

`stderr.log` has one `[MODOVERRIDE_TRACE] staticProp '<name>'` line for each prop type the mission loads. Mission 1 has `[MODOVERRIDE_TRACE] staticProp 'lookouttower'`.

### 2. Make the mod

```
py -3 docs/howto/examples/add-a-prop/make_prop.py ../mods/howto-prop lookouttower
```

It prints `wrote ..\mods\howto-prop: 192 verts, 84 tris, glTF bounds [-15.0, -54.0, -15.0]..[15.0, 0, 15.0]` and writes:

```
mods/howto-prop/mod.json
mods/howto-prop/data/model_overrides/models.json
mods/howto-prop/data/model_overrides/howto_tower/howto_tower.glb
mods/howto-prop/data/tgl/128/howto_tower.tga
```

### 3. The mesh

The mesh is glTF binary (`.glb`): triangles only, UV coordinates, one or more materials. The game reads a mod mesh with x and y negated, so a prop authored with glTF Y from `-height` to `0` stands on the ground from `0` to `+height`. `make_prop.py` builds every box that way:

```python
def box(pos, nrm, uv, idx, x0, x1, y0, y1, z0, z1, panel):
    """Axis-aligned box; y values are 'height above ground', stored as glTF y = -height."""
    u0, u1 = PANEL[panel]
    uc = (u0 + u1) / 2
    gy0, gy1 = -y1, -y0           # glTF y (down is positive height)
```

Size the mesh in the modelling tool: one metre is 5.01 world units, and the game does not scale it for you.

### 4. The texture

The glTF image name picks the game texture: an image called `howto_tower.png` is loaded as `howto_tower.tga`. From `make_prop.py`:

```python
            # The image NAME picks the game texture: howto_tower.png -> data/tgl/128/howto_tower.tga
            "materials": [{"name": name, "doubleSided": True,
                           "pbrMetallicRoughness": {"baseColorTexture": {"index": 0}, "metallicFactor": 0.0, "roughnessFactor": 1.0}}],
            "textures": [{"source": 0}], "images": [{"uri": name + ".png"}]}
```

The texture is a 64 x 64 TGA with three colour panels: legs, tank, roof. A name that starts with `a_` is drawn with alpha.

### 5. The record

`make_prop.py` writes this record into `data/model_overrides/models.json`:

```python
    record = {"type": "model", "class": "staticProp", "replaces": f"staticProp:{stock}",
              "source": "howto_tower/howto_tower.glb", "renderOnly": True, "scale": 1.0, "fallback": "stock"}
```

`source` is relative to the `models.json` folder. `type`, `renderOnly`, `scale` and `fallback` must have exactly these values.

### 6. Start the game with the mod

In a Command Prompt in the game folder:

```
set MC2_ACTIVE_MOD=howto-prop
set MC2_DEV=1
set MC2_MODOVERRIDE_TRACE=1
mc2.exe >stderr.log 2>&1
```

Load mission 1.

## How it works

At start-up the game checks each record in the mod's `models.json`. It keeps a record only if `type` is `"model"`, `renderOnly` is `true`, `fallback` is `"stock"`, `scale` is `1.0` and `replaces` is `<class>:<name>` with the class `staticProp`, `tree` or `vehicle` (an optional `class` field must agree). Anything else is dropped with a `[MODOVERRIDE] dropped '<key>': <reason>` line.

When the mission loads `lookouttower`, the game imports `howto_tower.glb` in place of the stock mesh. It looks for each texture beside the model, then in the `model_overrides` folder, then in `data/tgl/128/`.

## Check it worked

The tower beside the water is blue with a red roof on four thin legs, upright at the stock tower's place.

`stderr.log` has:

```
[MODOVERRIDE] staticProp 'lookouttower': render override applied (condition=pristine destroyed=stock)
[MODOVERRIDE_TEX] slot=0 name='howto_tower.tga' -> gosHandle=...
```

## Best practices

**Do**
- Take the name after `staticProp:` from the trace, not from a mesh file name.
- Author glTF Y from `-height` to `0`, and size the mesh at 5.01 units per metre.
- Keep the texture name equal to the glTF image name, with `.tga`.

**Don't**
- Change `scale`: any value but `1.0` drops the record.
- Expect a new footprint or collision: those stay the stock prop's.

**Debugging**
- Prop upside down or in the ground: the mesh was authored with Y from `0` to `height`.
- Prop black or untextured: the log has `[MODOVERRIDE_TEX] ERROR model '...howto_tower.glb' texture 'howto_tower.tga' (or its .ktx2) not found; searched: ...` with the folders it tried.
- Record ignored: look for a `[MODOVERRIDE] dropped` line at start-up. It names the reason.
- After adding files to a mod that was loaded before, start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1`.

## Limits

- This replaces how a stock prop looks. It does not add a new kind of object: footprint, collision, hit points and damage states stay the stock prop's, and the damaged and destroyed looks stay stock.
- A new object type needs new entries in the game's object tables (`data/objects/object2.pak`, `data/art/buildings.csv`), written with tools from the source repository. That was not done for this page.
- Placing a prop in a mission is done in the Mission Editor and saved into the mission's `.pak`; the `.fit` mission file lists units only. Placing was not tried for this page.
- Every prop of the replaced name changes, in every map.
- There is no per-prop detail layer; a prop's surface detail is its own texture. See [add-a-detail-texture.md](add-a-detail-texture.md).

## Verification

- Steps 2 to 6 were run in game on development builds of 2026-12-07 and 2026-12-08: the log showed both lines above, and the picture above was taken in mission 1. A second run with the TGA removed showed the `[MODOVERRIDE_TEX] ERROR ... not found` line.
- Step 1's trace lines were read from a run of mission 1 with the trace on.
- `make_prop.py` was run on 2026-12-08 and wrote the files and counts listed in step 2.
- Not tried in the 0.1.3 release itself, and not through the MODS column (in that mode stock props keep their stock look; see [replace-a-texture.md](replace-a-texture.md)).

## Related

- [replace-a-texture.md](replace-a-texture.md): change only the texture of a stock prop
- [add-a-tree.md](add-a-tree.md): the same render override for trees
- [editors/mission-editor.md](editors/mission-editor.md): place objects in a mission
- [package-a-mod.md](package-a-mod.md): share the mod
