# How do I look at a mesh or texture before I use it?

Goal: open the asset viewer and browse the game's static props.

Status: opening the viewer and the Static Props list is **verified by doing**. Loading a texture folder failed in my run, so texture viewing is **partly done** (see below).

## You need

- The released game, 0.1.3 or later, plus `mc2_asset_viewer.exe`. The release zips do **not** include the viewer: it is built from the source tree (Windows, the `mc2_asset_viewer` target of the CMake/Ninja build, output `out/tools/asset_viewer/mc2_asset_viewer.exe` in the build folder). Copy it into the game folder next to `mc2.exe`.
- A graphics card that runs the game.

## Start it

Run `mc2_asset_viewer.exe` from the game folder, after you have copied it there. Do not run it from another folder, it looks for the game data beside itself.

## Worked example: browse the props

1. Start `mc2_asset_viewer.exe`.
2. In the left column, under **Asset types**, click **Static Props**.
3. Pick a prop in the middle list. The right pane shows the model.

The left column also lists Textures, Materials, Mechs, Vehicles, Trees, Terrain Materials and VFX. Under **Tools** it has Mod Workbench, Mod Package and Archives.

![Asset viewer, Static Props list](../images/asset-viewer-props.jpg)

## Check it worked

The prop list is filled and the right pane draws the selected model.

## Textures

The **Textures** page has a Folder box and a **Load** button. It lists `.png`, `.jpg`, `.jpeg` and `.bmp` files from a loose folder. When I pointed it at a folder that held none, it said "No supported textures". When I clicked a stock entry such as `data/art/gui/mcl_mm_12.png`, it failed with "can't fopen", because stock art lives inside `.fst` archives, not as loose files. Put your own `.png` in a folder and load that folder.

## Common mistakes

- Expecting stock art to appear as loose files. It is packed in the `.fst` archives.
- Running the viewer from another folder.

## Limits

- It views assets. It does not edit or save them.
- Mod Workbench and Mod Package are described in [package-a-mod.md](../package-a-mod.md). I did not run them for this page.

Back to the [editors index](README.md).
