# Path-tracer reference picture

A reference and photo tool, not a game mode. With `MC2_PT_REFERENCE=1`, a paused battle shows the running average of path-traced samples of the ray scene
(`vk_rt_scene`) in place of the raster picture; `pt shot <samples> <file>` (dev shell, `MC2_DEV_SHELL=1`) or the toy option `--pt-shot <samples> <file>`
gathers that many samples per pixel at the current view, writes a 32-bit float PFM (linear RGB, rows bottom to top) and returns to the normal picture.
Switch unset and no shot pending: nothing is registered, allocated or submitted. Multiplayer is refused (`isPaused()` is false there, the command says so).
A card without ray query prints one `[PT v1] unavailable` line and does nothing else.

Code: `GameOS/gameos/vulkan_pt_reference.{h,cpp}`, `shaders/vulkan/pt_reference.comp.slang`; the pure sampling part (hash, cosine and sun-disc draws, the named
constants) is `RenderCore/pt_sampling.h`, pinned by `tests/unit/test_pt_sampling.cpp`. The shader repeats those formulas line for line.

## What is in the picture

A three-bounce Lambertian reference of the frozen proxy scene: the terrain tiles and every static prop of the ray scene. Movers live in a per-frame TLAS
that the reference does not bind, so they are absent (neither seen nor casting shadows).

- Camera ray through a random point of the pixel (box filter over the pixel; the average is linear, the game's tone mapping follows).
- Every hit: the cut-out test of `rt_scene_probe.comp.slang` (alpha at `frac(uv) * uvScale`, kept when `>= alphaCut`), so leaves and fences cast and
  receive leaf-shaped light.
- Matte surface. Props: the albedo texel of the prop's colour-prop array (mip 0) at the hit's uv. Terrain: the named grey `kGroundAndMoverAlbedo`
  = 0.5 (no colour at a hit yet).
- Sun, once per path vertex: one shadow ray to a uniform point of a 0.53 degree disc, radiance `E / solid angle` with `kSunIrradiance = pi`, so a white
  surface facing the sun has radiance 1. The sky has no sun disc, so the sun is counted by the shadow ray only.
- Indirect: cosine-weighted bounce, throughput times albedo (`cos / pdf * albedo / pi`). Vertex 0 is the camera hit, then 3 bounces; the ray leaving the
  last vertex only collects sky. No Russian roulette.
- Miss: a constant sky `kSkyRadiance` = (0.25, 0.33, 0.50).
- Geometric normals: props from the VBO triangle through the instance transform; terrain and movers from the plane of three parallel rays through the same
  triangle (fallback: up for terrain, facing the ray for movers). Normals face the ray.
- Random numbers: a counter hash of (pixel, sample, bounce, dimension); the same view on the same card gives the same picture.
- Accumulation: RGBA32F sum plus sample count; sample 0 overwrites, so a reset needs no clear. Reset on a camera, scene snapshot, sun or size change. The
  average is resolved only when a sweep over all tiles is complete.

## What is not in the picture

- Finite depth: energy after the third bounce is dropped (the picture is darker than an unbounded path tracer in enclosed places); this is truncation, not
  roulette.
- Grey terrain and movers (0.5); no terrain texture, no mover paint.
- The sky is one constant colour, not the game's sky picture and not a sky model; it lights the scene only through the bounce rays.
- No emitters (lamps, muzzle flashes, fires), no water, no effects, no particles, no decals, no fog, no transmission through leaves (a leaf is matte and
  opaque where the alpha test keeps it).
- Trees with a procedural canopy (the tree-only instances of a mission such as mc2_03): their leaves are analytic candidates of the sun-shadow tree query, which
  this picture does not run, so those trees are not in it at all (trunk and leaves). Props whose leaves are alpha-cut triangles (fences, shrubs, the toy forest)
  are in.
- Foliage is the static snapshot: no sway, and only the geometry the ray scene holds.
- None of the raster's material model (specular, normal maps, roughness, AO, shadow maps): a hit is a matte surface with a geometric normal.
- A sample of the prop texture is taken at mip 0 without footprint filtering; the accumulation over sub-pixel jitter is the filter.
- The albedo arrays are read as linear colour; if they are sRGB-encoded views the sampler already returns linear values, otherwise props are slightly dark
  or bright in the mid tones.

## Tiles and the 20 ms rule

This PC lost the device on long submits. Every PT submit (including the resolve and the readback copy) is one blocking one-shot holding `batch` tiles of
`tile` x `tile` pixels, timed on the wall clock around the submit. Start: one 128x128 tile; the batch doubles while a submit stays under 3 ms and halves above
8 ms (tiles differ in cost by several times, so a doubled batch can cost more than twice); tiles drop to 64x64 when one 128 tile is over 8 ms. A submit reaching 20 ms at 64x64 with a batch of 1, or any submit reaching 50 ms, stops the picture
with a log line. No dispatch is larger than one tile. Scene-build submits (`rt_scene blas/tlas`) are other code and are logged by it, not here.
Log line: `[PT v1] tile= batch= ms_max= samples= rays= camera= bounce= sun= normal= gather_ms= submits=`; `normal` are the differential rays of the terrain
and mover normals. Vulkan gives no per-submit deadline guarantee; `ms_max` is the observed maximum.

## Convergence

Defined as the linear RMSE of a picture against a higher-sample picture of the same view. The hash has no seed switch, so the higher-sample picture shares its
first samples with the shorter ones; the RMSE therefore understates the error of a fully independent reference (an independent seed is not built). 1024
samples must sit closer to the reference than 256, and 256 closer than 64.
