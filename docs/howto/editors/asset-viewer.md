# Look at a model or texture with the asset viewer

The asset viewer is a separate program that browses the game's props, mechs, vehicles, trees and textures and draws the selected model, so you can check an asset before you put it in a mod. This page builds it, starts it in the game folder and browses the stock static props.

![The asset viewer with the Static Props list open and a prop drawn in the right pane](../images/asset-viewer-props.jpg)

## Requirements

| What | Detail |
|---|---|
| The game | Release 0.1.3 or later, installed. |
| The viewer | `mc2_asset_viewer.exe`. It is **not** in the release zips. Build it from a source checkout (below). |
| To build it | Windows, Visual Studio 2022 Build Tools (MSVC v143) and the Vulkan SDK, as `docs/BUILD-WIN.md` in the source repository lists. |
| Graphics card | One that runs the game. |

## Concepts

- **A viewer, not an editor.** It shows assets; it does not change or save them.
- **It finds the game data beside itself.** It looks for `data/` next to its own exe and in the folder it was started from, so it belongs in the game folder.
- **Stock assets are packed.** The game's own art lives inside the archives in `paks/` (`.mc2pak` files), not as loose files. The Textures page lists loose files only.

## Using the tool

### 1. Build it

From a source checkout, the Ninja build makes the viewer along with the game (from `docs/BUILD-WIN.md`):

```
py -3 scripts/configure_ninja.py --no-compile-cache --build
```

The default targets are `mc2` and `mc2_asset_viewer`. The viewer lands in `build64-ninja/out/tools/asset_viewer/`, with a `shaders_vk/` folder of compiled preview shaders next to it.

### 2. Copy it into the game folder

Copy `mc2_asset_viewer.exe` **and** its `shaders_vk/` folder into the game folder, next to `mc2.exe`. Without `shaders_vk/` the 3D preview cannot draw.

### 3. Browse the props

1. Start `mc2_asset_viewer.exe` from the game folder.
2. In the left column, under **Asset types**, click **Static Props**.
3. Pick a prop in the middle list. The right pane draws the model.

The left column also lists **Textures**, **Materials**, **Mechs**, **Vehicles**, **Trees**, **Terrain Materials** and **VFX**, and under **Tools**: **Mod Workbench**, **Mod Package** and **Archives**.

### 4. Look at your own textures

Click **Textures**. Type a folder in **Folder** (or use **Browse...**) and click **Load**. The list shows the `.png`, `.jpg`, `.jpeg`, `.bmp`, `.tga` and `.ktx2` files in that folder. A folder with none says `No supported textures (...) here.`

## How it works

The viewer reads the same data layout as the game (`data/tgl`, `data/art` and the object tables) from the folder it runs in, and draws models with its own small Vulkan renderer whose shaders are the files in `shaders_vk/`.

## Check it worked

The **Static Props** list is filled and the right pane draws the selected model, as in the picture above.

## Best practices

**Do**
- Keep the viewer and `shaders_vk/` in the game folder.
- Put your own textures in a folder of their own and load that folder.

**Don't**
- Expect stock art as loose files. Clicking a stock entry on the Textures page such as `data/art/gui/mcl_mm_12.png` fails with `Failed to load image (not found or decode error): can't fopen`, because that file is packed.

**Debugging**
- If the window opens but models stay blank, check that `shaders_vk/` is next to the exe.

## Limits

- It views assets. It does not edit or save them.
- **Mod Workbench**, **Mod Package** and **Archives** were not tried for this page. To pack and install a mod, use `mc2mod.py` as [package-a-mod.md](../package-a-mod.md) shows.

## Verification

- Run on an install of a 0.1.2-era build: start, **Static Props**, pick and draw a prop (picture above); the Textures page with an empty folder and with a stock entry (the two messages quoted).
- Read in code, not run: the build output folder, `shaders_vk/`, the supported texture types and the three **Tools** pages.

## Related

- [replace-a-texture.md](../replace-a-texture.md): put your own texture in the game
- [add-a-prop.md](../add-a-prop.md): add a prop
- [Editors and tools index](README.md)
