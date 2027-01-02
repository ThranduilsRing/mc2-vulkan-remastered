# RT scene contract

The ray-traced scene (`GameOS/gameos/vk_rt_scene.h/.cpp`) is one TLAS per frame that ray-query consumers bind. This page is the contract they rely on.
The code comments in `vk_rt_scene.h` are the reference; this page summarises them.

## TLAS contents

| Kind | BLAS | Instances | Mask | A hit can find |
|---|---|---|---|---|
| Terrain | one BLAS per 16x16-cell tile (coarse grid or the 4x fine grid, same diagonal rule as the raster), one geometry each | one per tile, identity transform | static | ground kind, the colour map colour at the hit position, up as normal |
| Static props | one BLAS per prop type, **one geometry per non-empty packet**, over the shared colour-prop VBO (40-byte vertices, position at +0, normal at +12, uv at +24) | one per registry instance whose raster object ID fits 24 bits | static | prop or cutout kind, face normal, smooth normal, albedo colour and alpha, roughness and metallic of the raster material |
| Movers (mechs, vehicles) | refit BLAS per mover, rebuilt every frame | one per live mover | mover | mover kind only: no colour, the reversed ray as normal (see "Movers" below) |

Tree sway is not applied. Props without a recipe and IDs that do not fit are dropped and counted (`dropped=`), never aliased.

## IDs

- `instanceCustomIndex` is the raster **object ID**, the same value the object-ID guide writes. Terrain is `kTerrainObjectId`. Movers use the reserved mech range.
- `instanceShaderBindingTableRecordOffset` holds the instance's **first material row**. No SBT is bound (ray query only), so the field is free.
- A hit's material row = SBT record offset + geometry index.

## Material lookup

`MaterialRow` (48 bytes, std430 twin in `shaders/vulkan/rt_scene_probe.comp.slang`): `albedoLayer, flags, alphaCut, materialId, uvScaleX, uvScaleY, firstIndex, packet`.

| Rows | Content |
|---|---|
| 0 | movers (`kMatMover`, untextured) |
| 1 .. 1+P-1 | prop rows, type by type in build order, packet order inside a type. `albedoLayer` = the colour-prop island's layer for the packet; `materialId` = the raster `PropMaterialGpu` index; `packet` = the global packet |
| 1+P .. | one row per terrain tile, row = `terrainRowBase(P) + tile ID`; `materialId` = `packet` = the tile ID (`kMatTerrain`) |

Flags: `kMatAlphaOn` (layer indexes the alpha-ON array, else alpha-OFF), `kMatCutout`, `kMatTerrain`, `kMatMover`, `kMatProp`.

The prop uv of a hit: `uvIndex[firstIndex + 3*prim + k]` gives the three VBO vertices; interpolate their uv at +24 with the hit barycentrics, then `fract(uv) * uvScale` on the row's layer at mip 0 (the raster's crop and cut, `color_prop_tier1.frag`).

### Surface record

`shaders/vulkan/include/rt_hit_surface.slang` turns a committed hit into a `HitSurface` (`surfaceAt`): position, face normal, shading normal, colour, alpha, roughness, metallic, kind (ground, prop, cutout, mover) and row. The consumer declares the ray query and a push block, fills `SurfaceParams` and keeps bindings 0..2; bindings 3..14 are `kSceneProbeBindings`. Sun shadow shaders bind none of it.

- Props: the face normal comes from the three world positions (VBO +0) through the instance's ObjectToWorld; the shading normal interpolates the vertex normals (VBO +12, Stuff space like the position, the same matrix) through its inverse transpose. Both flip together to the ray's side. Colour and alpha are the albedo at the interpolated uv, `fract(uv) * uvScale`, mip 0; an untextured row is white. The vertex multiplier and the detail maps are not applied. Roughness and metallic are `roughnessFactor` / `metallicFactor` of the `PropMaterialGpu` row `materialId` (binding 13, `mc2_color_prop_island_get_material_table`, read within the frame; the island retires the buffer through the frame fence when the next map replaces it).
- Ground: the terrain island's colour map (binding 14, `mc2_vk_terrain_get_colormap`), sampled by the terrain shader's own mapping `((x - left), (top - y)) * oneOverWorldUnits` at mip 0. The world cache (`vulkan_terrain_cache`) is a camera-centred clipmap that is not resident at an arbitrary ray hit, so it is not used. No per-triangle data reaches the shader, so the ground normal is up.
- Movers: NOT DONE. Every mover geometry shares row 0 (`moverMaterialRow`, untextured). A row per mover geometry moves `terrainRowBase` and breaks `moverRowsCompatible` (a held mover TLAS would address other rows), and a zero instance contribution plus geometry index could alias prop rows. The cheapest way: a separate mover surface table keyed by the mover's TLAS instance custom index and geometry index (its own binding, not the row table), filled from `record_ray_movers` with the run's texture slot and the uv stream of the bind-pose VBO (the skinned output has no uv); it needs a lifetime-safe feed of the mech island's textures, which is a change in the mech island files.

The material table and the uv-index buffer are published with the TLAS and retire with it (frame-fenced). Prop rows are only appended, so a held mover TLAS keeps valid rows.

## Flags and alpha cutouts

- A packet is a **cutout** when the raster cuts it: an alpha-ON packet always, an alpha-OFF packet when it is alpha-tested and textured (`packetIsCutout`). Vegetation and fences are cutouts.
- Cutout geometries are built without `VK_GEOMETRY_OPAQUE_BIT_KHR`. Every other geometry (terrain, opaque props, movers) is OPAQUE.
- A consumer must run the any-hit equivalent in its `rayQueryProceedEXT` loop: for a candidate triangle, commit it unless its row has `kMatCutout` and the albedo alpha at the hit is below `alphaCut` (0.5). `rt_scene_probe.comp.slang` is the reference loop.
- Shadow-style consumers may use `gl_RayFlagsOpaqueEXT` only if they accept that leaves block like solid quads.
- A prop type built before the colour-prop material feed is ready (bounded wait, `kMatWaitCalls`) is untextured and opaque; the ledger line says `why=props_untextured`.

## Budgets and ledger

Every publish logs one `[VK_RT_SCENE] publish ...` line: TLAS instances, terrain tiles, props, types, dropped, BLAS / compacted / TLAS / scratch / instance bytes, `material_bytes` (table + uv indices), `material_rows`, `cutout_rows`, `total_bytes`, build calls and build ms. `total_bytes` includes `material_bytes`. Static BLAS are compacted when that saves at least 10%.

## Selftest

`MC2_VK_RT_SELFTEST=1` runs two probes after each publish (the material probe waits for the colour-prop material table and the terrain colour map, and FAILs with `reason=albedo_arrays ground_color= prop_table=` if they do not come):

- `probe result props=...`: the object-ID probe, a ray straight down at each probed instance origin. It reports `occluded_by` / `behind_found` on a miss. A ray at the origin can miss the mesh (hollow or offset models) or hit another object first, so an occasional miss there is a probe-geometry limit, not a TLAS fault.
- `material result={PASS|FAIL} props= vegetation= terrain= holes= false_holes= opaque_diffs= prim_info= rows= rays=`: rays aimed along the normal of each type's largest opaque and cutout triangle that has no coplanar twin and whose ray span sits clearly above the CPU terrain heightfield (the type's next candidate otherwise), upward rays under terrain tiles, and a 16x16 barycentric grid over vegetation triangles traced alpha-tested and forced opaque. PASS needs every probe to report the expected instance, row, layer and packet, at least one hole, and no difference on non-cutout rows. The triangle index is information only: a hit on another triangle of the same instance and row passes and is logged as `material info` (counted in `prim_info`). A hit on another instance or row is a `material miss` and fails. The line also carries `surface_props=ok/n normal_bad= face_bad= surface_ground=ok/n ground_mean= surface_movers=not_done`: prop hits need a unit shading normal on the side of the face normal, a face normal within 0.99 of the CPU triangle, colour, alpha, roughness and metallic in range; ground hits the ground kind and a colour in range. The texel values have no CPU copy (the arrays are GPU-only, the terrain map is cooked on upload), so they are range-checked, not compared. `rt_scene_probe_check.py` (removed 2026-12-23) parses the line.

## AMD rules

- No SBT is bound: ray query only. The SBT offset field carries the material row and must fit 24 bits (asserted).
- Compaction is forbidden with `ALLOW_UPDATE` on the AMD proprietary driver (mover BLAS are refit, never compacted).
- Non-opaque geometry costs candidate-loop iterations on RDNA: keep cutouts to packets the raster really cuts.
- Bind the alpha arrays with a NEAREST / CLAMP sampler at mip 0 in the probe so the result does not depend on filtering.

## Buffer alignment rule

The driver's memory requirements do not promise the alignment an RT build needs: on the RX 7900 XTX a host-visible buffer reports 4, and VMA packs it
straight behind an odd-sized neighbour (the prop TLAS instance array landed at `addr % 16 = 8` and `12`, so `recordTlasBuild` refused it). Every buffer
whose device address a build consumes therefore asks VMA for the alignment itself, through the `minAlignment` argument of `OwnedBuffer::create*`
(`vmaCreateBufferWithAlignment`):

| Buffer | Alignment |
|---|---|
| TLAS instance arrays (static snapshot, per-frame mover, selftest) | `kInstanceAddressAlignment` (16) |
| AS storage | `kAsStorageAlignment` (256) |
| Build scratch | `minAccelerationStructureScratchOffsetAlignment` from the RT caps; batched sub-range offsets are aligned up to it (`scratchBatchPlan`) |

Never pad a neighbour or offset inside an over-allocated buffer to fix an address. A failed record names the check and its values on the
`FAIL ... stage=... why=...` line (`takeLastRecordFailure`).
