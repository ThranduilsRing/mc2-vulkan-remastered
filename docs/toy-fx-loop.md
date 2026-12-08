# Tuning FX looks in the toy scene (toy-fx loop)

One look try used to be a full game lane: build, install, launch, load a mission, capture (about TRY_GAME per try, see "Measured" below).
In the toy it is: save the shader (or the tuning file), read the next picture (about TRY_TOY). Then confirm once in the game.

## What the toy draws

`mc2_toy_scene --fx LIST` fires the stock beam weapons on a loop (`mlaser, laser, mpulse, pulse, blue`, or `all`; several are drawn as parallel
lanes). The bolt definitions are the game's own: each shot reads its `BeamProjectileData` from `data/objects/object2.pak` (packets 456, 457,
463, 465, 888 = effects.csv rows 12, 15, 13, 16), builds the same `FxPacket` the game's extract builds and calls `WeaponBolt::drawPacket`.
The beam then goes through the game's real path: `gos_tube_ribbon_enqueue` -> `gos_tube_ribbon_flush_deferred` inside a
`gos_vfx_native_batch_begin/end` pair (gamecam order) -> the VFX island and `shaders/vulkan/vfx_particle.*` (built as `vfx_indexed` too).
Nothing about the look is reimplemented in `tools/toy_scene/toy_fx.cpp`; it only supplies the geometry the game's weapon update supplies
(axis +- bulge width, the weapon's wiggle, the UV scroll) and a loop clock.

Scene, light and camera are the toy's: `--scene patch --preset day|dusk|night|mc2_01 --camera low|close|yaw,elev,dist --res WxH`.
The lighting preset drives the terrain and the post chain (fog, tone map, bloom) the beam is composited into.

## Hot reload

```
mc2_toy_scene --scene patch --fx laser,pulse --preset night --camera low --ui --watch-src A:/path/to/worktree/shaders/vulkan --fx-tune tune.txt
```

* Shaders: with `--watch-src` (or `--tune`) a save of `vfx_particle.vert/.frag` or an include recompiles the **Vfx** group (`vfx_particle` and
  `vfx_indexed`, both stages) with glslangValidator + spirv-opt, checks the descriptor/push-constant interface is unchanged, and swaps the modules at a
  frame boundary. The window keeps running; the console prints `toy_scene watch compile_done_ms=...`.
* Tuning file: `--fx-tune FILE` re-reads `key=value` lines when the file changes: `vfx.brightness`, `vfx.additive`, `vfx.alpha`, `vfx.agefade`,
  `vfx.soft`, `vfx.softdist`, `vfx.lit`, `vfx.litstrength` (the game's `gos_vfx_set*` scalars).
* Beam body constants (`beam_vfx.h` radius, span) are `constexpr` in the game; the look inside the tube (lumps, seams, tint) is in the fragment
  shader, so it is covered by shader reload.

## Look sheets

```
py -3 tools/toy_scene/fx_sheet.py --exe <mc2_toy_scene> --cwd <install-like dir> --out <dir> --fx all --presets day,night --res 1920x1080,4096x2160 --strip 8
py -3 tools/toy_scene/fx_sheet.py ... --ab "base=" "wide=--env NAME=VALUE" --ab-spv "base=" "new=<spv dir>"
```

Writes one PNG per preset x camera (`low`, `close`) x resolution, `contact.png` (all of them tiled), `strip.png` (N consecutive frames of the first
shot, `--seq-dt` apart) and, with `--ab`, `ab.png` (each variant side by side: extra toy args and/or a shader directory through `MC2_VULKAN_SPV_DIR`).

On the box: `py -3 tools/box_run.py --gpu auto -- "toyfx:laser,pulse:day,night:1920x1080,4096x2160:8"`; the sheets land under the run's report dir (`toyfx/`).
On the PC use the 2070 only (`--gpu 2070`, `MC2_VK_DEVICE=2070`), headless and offscreen.

## The loop for a look lane

1. Start the toy once with `--watch-src` on your worktree's `shaders/vulkan`, at the look you are tuning (night + low is the hard one).
2. Edit, save, read the new frame. Use `fx_sheet.py` for the whole shot set and `--ab` against the previous revision.
3. When a change is accepted: **one** PC build and **one** in-game capture to confirm (the toy is not the game, see "Differences").
4. Hand back with the toy sheet and the game capture side by side.

## Differences from the game (parity)

PARITY_TABLE

## Measured

TIMES
