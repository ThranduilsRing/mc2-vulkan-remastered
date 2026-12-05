# macOS profiling kit (Apple Silicon, KosmicKrisp)

Verified on an M1 MacBook Air with the Command Line Tools only (no Xcode). The game renders Vulkan through KosmicKrisp (Vulkan on Metal).

| Tool | Works | Command |
|---|---|---|
| Engine GPU pass timers | yes | `MC2_VK_GPU_TIMESTAMPS=1 python3.13 scripts/run_smoke.py --mission mc2_01 --skip-intro --keep-logs --duration 30 --exe ~/mc2/install/mc2`, then read the `[VK_GPU_PASSES v1]` lines in the smoke `mc2_01.log` (window mean per 120 frames). |
| Tracy (CPU and GPU zones) | yes | The Mac build only listens on localhost and only when `TRACY_PORT` is set. Run the smoke with `TRACY_PORT=8086`; from the PC `ssh -N -L 8086:127.0.0.1:8086 <mac>`, then `tracy-capture.exe -a 127.0.0.1 -p 8086 -s 12 -f -o x.tracy` and `tracy-csvexport.exe x.tracy`. |
| `sample` / `spindump` | yes | `sample <pid> 5 -file /tmp/s.txt` (CPU stacks, no sudo). |
| Xcode Instruments, `xctrace` (Metal System Trace) | no | Needs a full Xcode install; `xctrace` is only a shim on the Command Line Tools. |
| `powermetrics --samplers gpu_power` | no | Needs sudo with a password. Thermal state: `pmset -g therm` (reported no throttling in every run). |
| Metal Performance HUD (`MTL_HUD_ENABLED=1`) | not tested | The smoke window is offscreen, so the HUD is not visible. |

## Reading the pass table on Metal
- KosmicKrisp samples timestamps at encoder boundaries, so scopes recorded inside a render pass read 0.000 and their time lands in the next scope's `gap:` row or in `Frame.unattributed`. About half the frames report dropped samples; the window means stay usable.
- A smoke window of 854x480 points renders at 1708x960 pixels (2x Retina backing), not 2560x1600.

## Baseline (3f14761de, scale 1.0, 30 s smoke, window means in ms)
- mc2_01: 29 fps (p1 19). GPU span 36.6: Terrain 22.8, Present.Composite 2.3 (+3.1 gap), Water 2.0, SMAA 1.8, Terrain.Refl 1.3, Props 0.9. CPU is not the limit: Present.Acquire waits 32 of the 35.6 ms frame while CPU work is about 5 ms.
- mc2_10: 17 fps (p1 13). Terrain 35.7, Props 11.9, Terrain.Refl 10.9, Shadow.BakeDirty 3.4.

## Where the terrain pass goes (mc2_01, scale 1.0, one variable per run, Terrain ms)
Baseline 22.8. Early-out debug modes: albedo only 2.4, detail normal only 9.6. Shader ablations: no hex tiling 12.0, hex tiling with 1 of 3 vertices 15.9, no detail normal 7.7, no shoreline block 18.7 (the waterRun probe alone 0.8), no ground-AO tap forcing 20.2, no cliff material 20.3, trilinear terrain filtering 19.0, isotropic LOD taps 18.9. No change: removing the debug-view discard, a cheaper hash, a cheaper rotation, manual loop unroll, skipping zero-weight hex taps, `MC2_SHADOW_MOVER_SAMPLES=1`. The pass is fragment-shading bound (about 14 ns per pixel at 1708x960; 0.7 scale gives 14.0 ms) and tracks the number of hex-tiled detail taps. The cooked detail-normal array is RGBA8 (vkFormat 37, 2048x2048 x7 layers, 12 mips), not BC7.
