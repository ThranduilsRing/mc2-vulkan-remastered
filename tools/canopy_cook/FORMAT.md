# Canopy provider cook

Build `canopy_cook` in the game CMake build with Assimp enabled. With tests enabled, build `canopy_cook_tests` too.
Run once for the entire provider. For example, from the tool directory on Windows

```powershell
.\canopy_cook.exe new-trees textures tc1_1 island_tree_01/pristine_intact_lod0.glb tc1_2 island_tree_03/pristine_intact_lod0.glb
.\canopy_cook_tests.exe new-trees
```

Use one or more appearance and GLB pairs, once per appearance. The other profiles are `tc1_3` (jacaranda_tree) and `tc1_4` (tree_small_02).
Choose the matching profile. It sets the scan range, front convention, LOD budgets and distances.
Supply the high-poly CC0 tree in the flat, static MC2 content pipeline GLB 2 layout, in legacy tree units and axes.
Use the original detailed mesh with individual blades. Already clustered cell cards lose the source UV islands.
The tool consumes indexed triangles with float positions, normals and UV0, uint16 or uint32 indices, one masked leaf material and two opaque wood materials.
Resolve the three base colour image basenames in the supplied directory. Uncompressed true-colour 24/32-bit TGA takes priority over the same filename with `.ktx2` appended (RGBA8, stored or Zstandard).
Supply loose textures up to 4096 per side. Each published texture and GLB must fit the reader's 64 MiB limit including headers.
Arbitrary Blender scenes, external buffers, embedded images, rigging and node transforms are outside this profile.

The parent directory must exist. The output and its `.partial` sibling must be absent.
An error returns nonzero. A successful cook renames the staging directory and reports lengths, heights, bytes, and wood triangles before/after exact collapsed-side removal.
Only the provider's data tree is emitted. Mount policy, mod metadata, attribution and distribution rights remain with the pack author.
Outputs use no timestamps or absolute paths. Reproducibility is scoped to identical inputs, argument order, build and platform.

## Version 2

* Under `data/model_overrides`, `models.json` lists four GLBs per family with the authored distances. Each has trunk/branch wood and a masked crown, with V3 vertex colours. Textures live in `data/tgl/1024`.
* `canopy.json` binds the models manifest, GLBs, textures and L0/L1 post-import packets as in version 1. A cook using only the original profiles selects only `mc2_01`. Version 2 adds a top-level `pictures` digest and two `fits` per chain, in level order. Each fit stores count, digest, mean blade length and mean centre height in model units. Digests use the unsigned MC2 content hash for change detection. They do not authenticate a pack.
* `tc1_N.L.leaves` contains count little-endian 40-byte records followed by count uint32 split visibility words. Each record holds nine binary16 components (centre, full width, half length), sign and tetrahedron, three V3 stations, scan/tints/kite width, and local mean lighting. The shader derives four affine weights from the tetrahedron and position. No absolute vertex or instance offsets are stored.
* `pictures.bin` holds nine mip-major levels, 128 RGBA8 layers per level starting at 128 by 256. Colour and cutout use the assigned scan number. Normal XY, roughness and occupancy use scan + 32. Unassigned layers are zero. A draw pass must share one atlas digest.
* Wood reduction is baked into each GLB. Map loading derives its far index stream from the imported wood using the same `appendWood` rule checked during the cook. No separate wood cache or view impostor is required.

Run `canopy_cook_tests` without arguments for the synthetic cook and rejection cases. Give it the new provider root for a registry and reimport check. An optional second directory with the original restored `.leaves` files prints measured comparisons and checks the reference digests. The command does not start the game.

## Opaque needle and leaf profiles

Any of these profiles adds `mc2_03`, `mc2_24` and `mc2_23` to the provider. Their `models.json` records require `canopyOnly: true`.
Selection requires updated trees, restored leaves, canopy support and a matching version 2 companion for the mission.
Variants share the primary's distances (380, 840, 1650). A validated alternate from the same manifest takes one out of three placement hash buckets.

| Primary | Source | Optional alternate |
| --- | --- | --- |
| pine1 | fir B (small) | pine_c (small pine A) |
| pine2 | fir A | fir_b (fir B) |
| pine3 | fir A (tall) | |
| oak1, oak2, oak3 | poplar 1, 2, 3 | poplar4 for oak3 |
| maple1, maple2, maple3 | white poplar 1, 2, 3 | white4 for maple3 |

When all four poplars and Pine3 are present, the cook adds a separate `mix.mc2_03.pine3` list.
The placement hash gives Pine3 weight 16 and each listed poplar weight 1.
The Tree Maker fallback skips live crowns on dead pines, oaks, maples and birches.

Prepare the art before cooking. Split the sprays into wood and individual blades in source space. Keep the trunk and woody shoots in the two opaque meshes.
The MASK slot identifies the crown. Supply two fully opaque 128 by 256 colour tiles side by side. Each blade uses four private vertices in root, wing, tip, opposite wing order and relative indices 0 1 2 0 2 3. Root U selects the tile at the half-sheet boundary.
The cook derives the centre and axes from opposite points. Each output diamond folds both wings back by 15% of full width. All four GLBs carry the fold, including the levels drawn without a visibility buffer.

The middle budget lives in `TreeCanopy.h`. L2 and L3 take a quarter and a sixteenth of that budget. When changing art, check the family radius and exposure values in `fitSolid` against matched source renders at all levels.
The GLB sheet stores a pair of tiles per level. For L0/L1 mode 5 uses the same exposure in tag bits 16 through 23, divided by 128. It samples colour from the scan array and uses opaque visibility at every distance.

Family directories are stable v2 identifiers. In particular, supply fir A for `pine3` even though the output
directory is still `pine_b_cells`. Supply the unscaled, untinted high-detail inputs with the lower woody shoots.
The cook fits wood and crown to stock height and lowers the first branches before fitting the individual needles.
The L0 caps in table order (primary then alternate) are 54k, 47k, 77k, 56k and 77k blades.
L0 and L1 needles have length/width ratios of 13 and 12. L2 and L3 represent groups of needles.
Rebuild the provider together so the GLBs, leaf streams, texture sheets, scan mips and packet digests agree.
Compare the stand at all four levels, including ordinary L2/L3.

## Optional bare wood

Append `snag:<key>` model records to the finished provider's models.json, then update
`canopy.json` field `models` with the fastHash of the new bytes. Keep the living chains intact.
The leaf cooker handles the living profiles only. Run the provider check again after assembly.

| Stock names | Equal-weight keys in placement order |
|---|---|
| pine1dead through pine3dead | pine, fir, young_pine, young_fir |
| oak1dead through oak3dead and maple1dead through maple3dead | island, jacaranda, small |
| birch1dead through birch3dead and birchclump1dead | poplar, small, poplar_b |
| willow1dead through willow3dead | leaning, island, jacaranda |

Use a normal render-only model record with stock fallback, `upAxis` set to `y`,
one opaque wood slot (v2, slot 0) and one static GLB mesh per level. Put its bark TGA beside it.
Keep the foot at the origin and use the same units for all levels. The first mesh fits the whole
chain to stock height. Declare L1 through L3 at 400, 800 and 1200 with no per-level material override.
The batcher may move these switches closer to meet its projected triangle budget.
For distant wood, reduce attached shoots in order of subtree area. Widen survivors to preserve
projected area and check the rasterized union separately for shoots and for the entire tree.

Updated Trees selects these families outside the editor on any mission, independent of Restored Leaves.
An explicit tree override takes precedence. Missing records, split providers or a failed mesh import
disable the entire family for that appearance. The stock damage shape remains separate.
