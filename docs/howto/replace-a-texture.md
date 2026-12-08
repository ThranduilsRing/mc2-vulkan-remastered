# How do I replace a stock texture?

Goal: swap one texture of the base game for your own image, from a mod, without touching the game files.

Worked example: give the hangar in mission 1 orange and grey hazard stripes.

## You need

- The released game, installed. You never edit its files.
- Python 3 with Pillow (`py -3 -m pip install Pillow`) for the example script. Any image editor that saves 32-bit TGA also works.
- The example files in `docs/howto/examples/replace-a-texture/` of `modkit` (see "Before you start" in the [index](README.md)): `make_texture.py` and `mod/mod.json`.

## How it works

A mod is a folder in `mods/`. A file in the mod shadows the file with the same path in the base game. The whole file is replaced. Nothing is merged.

Building and prop textures live under `data/tgl/128/`. The file name is the texture name. A name that starts with `a_` has an alpha channel. The stock hangar texture is `data/tgl/128/a_hangar`. It is 128 x 128 pixels, 8-bit RGBA.

Stock textures ship inside `.mc2pak` archives, as `<name>.tga.ktx2`. You do not need to unpack them. A loose `<name>.tga` in a mod shadows the stock one.

## Worked example

1. Create the mod folders in your game folder:

   ```
   mods/howto-hangar-texture/mod.json
   mods/howto-hangar-texture/data/tgl/128/
   ```

2. Put this in `mod.json`:

   ```json
   {
     "id": "howto-hangar-texture",
     "name": "How-to: hangar texture",
     "description": "Replaces the hangar texture with hazard stripes."
   }
   ```

3. Make the texture. At 128 pixels it matches the stock size:

   ```
   py -3 docs/howto/examples/replace-a-texture/make_texture.py <game>/mods/howto-hangar-texture/data/tgl/128/a_hangar.tga 128
   ```

   The script writes an opaque 128 x 128 TGA. A 512 x 512 file (`... a_hangar.tga 512`) also works and looks sharper up close.

4. Start the game with the mod active. Either set the folder name before you start:

   ```
   set MC2_ACTIVE_MOD=howto-hangar-texture
   mc2.exe
   ```

   Use the environment variable for this example. Picking the mod in the MODS column of the Game Rules screen mounts it, but a mod switched on there is an add-on for the stock campaign, and the game keeps the stock texture of stock buildings and props (the log says `stock-props guard: kept 1 stock data/tgl prop/building file(s)`), so the hangar stays plain. A terrain layer ([add-a-detail-texture.md](add-a-detail-texture.md)) is not held back this way. See [package-a-mod.md](package-a-mod.md).

5. Load mission 1 (`mc2_01`). The hangar sits beside the mech yard.

## Check it worked

The hangar is striped. Other buildings keep their stock textures.

![The mission 1 hangar with orange and grey stripes](images/replace-a-texture.jpg)

To see the engine pick up the file, start with `MC2_LOG_FILE_RESOLVE=1`. The log lists each mod file the game opened.

## Common mistakes

- Wrong file name. The name must match the stock name exactly: `a_hangar.tga`, not `hangar.tga`.
- Wrong folder. It is `data/tgl/128/`, below `mods/<id>/`. A `data` folder next to `mods` does nothing.
- Only one of several variants changed. A building has separate textures for its damaged states (`a_hangardam`, `a_hangardamx`, and so on). Replace each one you want to change. The intact hangar uses `a_hangar`.
- No alpha where one is needed. Textures with an `a_` prefix are drawn with alpha. Save them as 32-bit TGA with the alpha channel you want.
- The mod is not active. Check the folder name against `MC2_ACTIVE_MOD`, and that `mod.json` is valid JSON.

## Limits

- Only the loose TGA route was tried. A pre-compressed `.ktx2` next to the TGA (BC7 for colour, BC5 for normals, with mips) is the form the game's own packs use. A loose KTX2 sidecar in a mod was not tried for this page.
- Whole-file replacement only. You cannot change a part of a texture. You supply the full image.
- The texture keeps the stock UV layout. A new picture must fit the stock mesh. To change the shape too, see [add-a-prop.md](add-a-prop.md).
- A mod folder is loose files. For one file to share, see [package-a-mod.md](package-a-mod.md).
