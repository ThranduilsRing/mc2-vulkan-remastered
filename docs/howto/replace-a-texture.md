# Replace a texture

This example swaps one texture of the base game for your own image, from a mod, without touching the game's files. It paints the hangar of mission 1 with orange and grey hazard stripes. The same steps work for any building, prop or other texture the game loads by name: put a file with the stock name at the stock path inside your mod.

![The mission 1 hangar painted with orange and grey stripes, seen from the mech yard at a low angle](images/replace-a-texture.jpg)

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed |
| Python | 3.14 or newer (`py -3 --version`) |
| Pillow | `py -3 -m pip install Pillow`. Any image editor that saves 32-bit TGA works instead |
| Example files | `docs/howto/examples/replace-a-texture/` in the `modkit` folder: `make_texture.py` and `mod/mod.json` |
| Where to run commands | a Command Prompt in the `modkit` folder (see "Before you start" in the [index](README.md)). `..` is then your game folder |

## Concepts

- **File shadowing.** A mod is a folder in `mods/`. A file in the mod's `data/` replaces the base file with the same path, whole. See [package-a-mod.md](package-a-mod.md).
- **Texture names.** Building and prop textures live under `data/tgl/128/`. The file name is the texture name. A name that starts with `a_` is drawn with alpha.
- **Loose beats packed.** Stock textures ship inside the `.mc2pak` archives as `<name>.tga.ktx2`. You do not unpack them: a loose `<name>.tga` in your mod shadows the stock one.

## Walkthrough

### 1. Make the mod folder

```
mkdir ..\mods\howto-hangar-texture\data\tgl\128
copy docs\howto\examples\replace-a-texture\mod\mod.json ..\mods\howto-hangar-texture\
```

The `mod.json` from `docs/howto/examples/replace-a-texture/mod/mod.json` names the mod:

```json
{
  "id": "howto-hangar-texture",
  "name": "How-to: hangar texture",
  "description": "Replaces the hangar texture with hazard stripes."
}
```

Keep `id` equal to the folder name.

### 2. Make the texture

The stock hangar texture is `data/tgl/128/a_hangar`, 128 x 128 pixels, 8-bit RGBA. `make_texture.py` draws diagonal stripes at the size you ask for:

```python
img = Image.new("RGBA", (size, size))
px = img.load()
band = max(size // 8, 2)
for y in range(size):
    for x in range(size):
        orange = ((x + y) // band) % 2 == 0
        px[x, y] = (235, 120, 20, 255) if orange else (40, 40, 44, 255)
img.save(out, format="TGA")
```

Write it under the stock name, at the stock size:

```
py -3 docs/howto/examples/replace-a-texture/make_texture.py ../mods/howto-hangar-texture/data/tgl/128/a_hangar.tga 128
```

It prints `wrote ../mods/howto-hangar-texture/data/tgl/128/a_hangar.tga 128 x 128`. A 512 x 512 file (`... a_hangar.tga 512`) also works and looks sharper up close.

### 3. Start the game with the mod

Open a Command Prompt in the game folder:

```
set MC2_ACTIVE_MOD=howto-hangar-texture
mc2.exe
```

Load mission 1 (`mc2_01`). The hangar stands beside the mech yard.

Use `MC2_ACTIVE_MOD` for this example, not the **MODS** column of the Game Rules screen. A mod switched on there is an add-on for the stock campaign, and in that mode the game keeps the stock textures of stock buildings and props, so the hangar stays plain.

## How it works

At start-up the game indexes the files of the active mod. Every time it opens a file it looks in that index first, then in the base game. The hangar model (`data/tgl/hangar.tgl`) asks for `A_Hangar.tga`; the index finds `mods/howto-hangar-texture/data/tgl/128/a_hangar.tga`, so the stock `a_hangar.tga.ktx2` in the archive is never read.

In stock-campaign add-on mode (the MODS column) a guard removes mod files that would re-skin stock props and buildings. The log then says:

```
[mod] stock-props guard: kept 1 stock data/tgl prop/building file(s) over pack overrides
```

## Check it worked

The hangar is striped. The other buildings keep their stock textures.

To see the file being picked up, start with the resolve log on and keep the output:

```
set MC2_ACTIVE_MOD=howto-hangar-texture
set MC2_DEV=1
set MC2_LOG_FILE_RESOLVE=1
mc2.exe >stderr.log 2>&1
```

`stderr.log` then holds lines such as:

```
[mod] [1/1] active 'howto-hangar-texture': 1 files
[mod] ready: active='howto-hangar-texture' total=1 files
[mod-hit] [howto-hangar-texture] data/tgl/128/a_hangar.tga -> ...\mods\howto-hangar-texture/data/tgl/128/a_hangar.tga
```

The numbers can be higher if other mods or packs are mounted with yours.

## Best practices

**Do**
- Use the stock name exactly: `a_hangar.tga`, not `hangar.tga`.
- Save `a_` textures as 32-bit TGA with the alpha you want.
- Replace every texture the building uses if you want it changed in every state: the damaged hangar uses `a_hangardam` and `a_hangardamx`, and the far level of detail (used beyond a distance of 1000) uses `a_hangarl1`.

**Don't**
- Put `data/` next to `mods/`. It goes inside the mod: `mods/<id>/data/tgl/128/`.
- Expect the change through the MODS column for stock buildings and props (see step 3).

**Debugging**
- No `[mod] [1/1] active` line: the folder name and `MC2_ACTIVE_MOD` differ, or `mod.json` is not valid JSON.
- No `[mod-hit]` line for your file: the path or name under `data/` is wrong.
- You added files to a mod that was already loaded once: start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1`.

## Limits

- Whole-file replacement only. You supply the full image; you cannot patch part of a texture.
- The texture keeps the stock UV layout, so a new picture must fit the stock mesh. To change the shape too, see [add-a-prop.md](add-a-prop.md).
- Only the loose TGA route was tried. A pre-compressed `.ktx2` in a mod (BC7 for colour, BC5 for normals, with mips, the form the game's own packs use) was not tried.

## Verification

- Steps 1 to 3 were run on a test install built from the source on 2026-12-07 (before 0.1.3) with `MC2_ACTIVE_MOD`: the log showed the `[mod-hit]` line above, and the picture above was taken in mission 1.
- In 0.1.3 the MODS column route was driven with another mod. It showed that stock buildings keep their stock look in that mode, which is why this page uses `MC2_ACTIVE_MOD`.
- The stock texture name and size were read from the shipped `stock.mc2pak`. `make_texture.py` was run on 2026-12-08.

## Related

- [package-a-mod.md](package-a-mod.md): mod layout, load order, sharing a mod as one file
- [add-a-prop.md](add-a-prop.md): replace the mesh of a building or prop, not only its texture
- [add-a-detail-texture.md](add-a-detail-texture.md): the terrain's detail normal layers
