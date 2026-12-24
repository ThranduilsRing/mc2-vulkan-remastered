<!-- doc-status: current | reviewed:2026-12-08 -->
# Replace a texture and a sound

This "hello world" mod replaces two stock files with files of the same name: the mouse-cursor sprite sheet `data/art/cursors1.tga`, tinted green, and the music track `data/sound/music27.wav`, replaced by a short synthesized chime. It shows the simplest kind of mod: a file under the mod's `data/` folder is used instead of the stock file at the same path. Two small scripts in the example make both files, so you can see how they were made.

TODO(screenshot): the main menu with the mod on and the green cursor over a button, next to the same view in stock colours.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed. `<game>` below is its folder |
| A source checkout | This repository. The example folders under `docs/modding/examples/` are not in the modkit |
| Python | 3.14 or newer (`py -3 --version`) |
| Pillow | Only to re-make the texture: `py -3 -m pip install Pillow` |
| Where to run | Repository commands: a Command Prompt at the repository root. Game commands: a Command Prompt in `<game>` |

## Concepts

- **Same path, mod wins.** The game looks in the active mod's `data/` folder before the stock data, file by file ([getting-started.md](../getting-started.md#3-whole-file-shadowing-and-priority)).
- **Stock textures are cooked.** In `paks/stock.mc2pak` the cursor sheet is stored as `data/art/cursors1.tga.ktx2`, but the game asks for `data/art/cursors1.tga`. A plain `.tga` in a mod at that path replaces it.
- **Colour key.** Cursor art marks its transparent pixels with alpha 0. Keep those pixels as they are.

## Walkthrough

### 1. Look at the payload

```
mod/
  mod.json
  data/
    art/
      cursors1.tga        <- the cursor sheet, tinted green
    sound/
      music27.wav         <- the chime
  source/                 <- not read by the game
    cursors1_stock.tga    <- the stock sheet, 128x128 RGBA
    recolor_cursor.py     <- stock sheet -> green sheet
    make_chime.py         <- writes the chime .wav (standard library only)
```

`mod/mod.json`:

```json
{
  "id": "hello-texture-sound",
  "name": "Hello World: Texture + Sound Override",
  "version": "1.0.0",
  "type": "campaign",
  "description": "Tutorial mod: recolors the mouse cursor sprite sheet and demonstrates (and documents the limits of) a sound-file override."
}
```

The `description` is out of date: both overrides work.

### 2. Make the files (optional)

From `docs\modding\examples\texture-override\mod\source`:

```
py -3 recolor_cursor.py
py -3 make_chime.py
```

`recolor_cursor.py` prints `wrote <...>\mod\data\art\cursors1.tga (128x128, RGBA)` and leaves fully transparent pixels alone. `make_chime.py` writes a 0.9-second 44100 Hz mono 16-bit chime. Both give files identical to the ones in the folder.

### 3. Install it and start the game

```
xcopy /e /i /y docs\modding\examples\texture-override\mod <game>\mods\hello-texture-sound
```

Or install the packed copy in this folder:

```
py -3 tools/mc2mod/mc2mod.py install docs/modding/examples/texture-override/dist/hello-texture-sound-1.0.0.mc2mod --deploy <game>
```

Then, in a Command Prompt in `<game>`:

```
set MC2_ACTIVE_MOD=hello-texture-sound
mc2.exe
```

Move the mouse: every cursor state shares the one sheet, so all of them are green. The chime plays wherever the game plays `music27`.

To go back to the stock game in the same window, run `set MC2_ACTIVE_MOD=` and start `mc2.exe` again.

## How it works

- `MouseCursorData::initCursors` reads `data/art/cursors.fit` (`artPath` is `data/art/`; at 800 pixels wide or less it reads `cursorsa.fit`). `[Cursor0]` has `FileName = "Cursors1"`, which becomes `data/art/cursors1.tga`, and the texture manager opens it through `File::open` (`mclib/file.cpp`), which asks the mod layer first. The game also builds the Windows cursor from that texture, so the system cursor turns green too.
- Streamed music and sound go through the same `File::open`: `MusicStream::open` and the streaming wave reader both use it, so `data/sound/music27.wav` in a mod replaces the stock track. `tests/unit/test_audio_backend.cpp` checks that order ("ModAudio/streamed audio resolves stock < mod").

## Check it worked

```
set MC2_ACTIVE_MOD=hello-texture-sound
set MC2_LOG=1
set MC2_DEV=1
set MC2_LOG_FILE_RESOLVE=1
mc2.exe >stderr.log 2>&1
```

Without `MC2_LOG` the game discards its log output. At the main menu, `stderr.log` has:

```
[mod] [1/<n>] active 'hello-texture-sound': 2 files
[mod-hit] [hello-texture-sound] data/art/cursors1.tga -> <the file under mods\hello-texture-sound>
```

and, once the track plays, a `[mod-hit]` line for `data/sound/music27.wav`.

## Best practices

**Do**
- Keep the size and format of the stock file: here 128x128 RGBA.
- Keep the stock file and the script that made yours, as this example does, so you can make it again.

**Don't**
- Don't paint over fully transparent pixels in cursor art; they mark where the cursor is see-through.
- Don't overwrite files in the game folder or its paks. Put the replacement in a mod.

**Debugging**
- No `[mod-hit]` line: check the folder name, the path under `data/`, and `MC2_ACTIVE_MOD`.
- A mod saved as `ActiveMod` in `options.cfg` is used when `MC2_ACTIVE_MOD` is not set. The `[mod] [1/<n>] active` line names the mod that is mounted.
- After adding or renaming files in a mod that was loaded before, start once with `set MC2_DEV=1` and `set MC2_REBUILD_MOD_CACHE=1` ([the index cache](../getting-started.md#the-index-cache)).

## Limits

- At 800 pixels wide or less the game reads `cursorsa.fit`, whose sheets this mod does not replace.
- `mod.json` says `"type": "campaign"` but the mod has no campaign file, so the game's menus do not list it. Start it with `MC2_ACTIVE_MOD`.
- `mc2mod.py install` prints a "MATCHED-TUPLE ADVISORY" that lists `exe_sha256` and the shaders as ABSENT. It checks the install's staging folder, which never holds them, so the advisory says nothing about your game folder.

## Verification

- `recolor_cursor.py` and `make_chime.py` were run on 2026-12-08; both outputs were byte-identical to the files in `mod/data/`.
- `pack` of `mod/` on 2026-12-08 matched `dist/hello-texture-sound-1.0.0.mc2mod` (sha256 `10a36636...`), and `install`/`uninstall` into an empty folder worked.
- `paks/stock.mc2pak` of a current install holds `data/art/cursors.fit` and `data/art/cursors1.tga.ktx2`.
- The streamed-audio order is covered by `tests/unit/test_audio_backend.cpp`.
- Not run: the game with this mod. The green cursor and the chime were not seen or heard.

## Related

- First time? For textures start with [replace-a-texture.md](../../../howto/replace-a-texture.md), which replaces a building texture and was checked in the game. For sounds start with [add-a-sound.md](../../../howto/add-a-sound.md), which replaces the same `music27` track. Use this page for the smallest possible mod with both.
- [getting-started.md](../getting-started.md): mod folders, packing and the log lines.
- [mechanism-map.md](../mechanism-map.md#mod-overlay-core): how the game picks a file.
