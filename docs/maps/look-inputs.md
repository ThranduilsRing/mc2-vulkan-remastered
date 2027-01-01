<!-- doc-status: current | reviewed:2027-01-01 -->
# What every look feature reads from a map

READ at base de8678f77c; the writer is `tools/mapgen/mission_writer.py` in the tools checkout (line numbers there are `mw:N`). A map's name is the stem of its `.fit`/`.pak` (`canopy::currentMission`, lowercase; `Terrain::terrainName` for the sidecars). The writer copies eight blocks from stock mc2_01 (`mw:219`: cameras, water, terrain, artillery, missionsettings, weather, thesky, music) and writes terrain, objects, movement and tacmap packets (`mw:313`).

## Places where a feature is chosen by name (the real gaps, first)

| # | Place | Listed names | A new name gets | Smallest cure (one line) |
|---|---|---|---|---|
| 1 | `Gates/ground_looks.h:12` `snowMap()` gates snow cover, snow on roads, melt layer (`:17`, `:21`; `vulkan_terrain_island_images.cpp:868`) | mc2_15, mc2_18, mc2_20 | no snow, ever (mc2_03 and mc2_10 carry snow in the pictures but are not listed either) | a fit key `[TerrainMaterials] Snow = TRUE` read beside `Biome` (`terrain_init.cpp:1318`); `snowMap()` keeps the list as the fallback |
| 2 | `RenderCore/TreeCanopy.h:63` `standIn()`, used at `objmgr_io.cpp:435`, `bdactor_type.cpp:916` | oaks become conifers on mc2_18, mc2_20 only | broadleaf oaks on snow | none in the game: the writer picks conifer type ids for a snow map (nothing to read) |
| 3 | `model_override_registry.cpp:472` conifer/fir mix | mc2_06, mc2_16, mc2_m09 are fir-dominant | default 72 conifer : 19 fir : 9 open pine | none needed; a fit key `TreeMix` only if a fir map is wanted |
| 4 | `model_override_registry.cpp:666` `canopy.json` `missions` list, `:748` `mix` (cook test lists mc2_01, 03, 23, 24: `tools/canopy_cook/provider.cpp:156,175,220`) | the installed `mods/remastered-trees/.../canopy.json` has NO list | every map gets the remastered canopy; the day a list is cooked, an unlisted name throws, is caught (`:734`) and draws stock trees | keep the cooked file without a `missions` list (it is so today); a test row that fails when one appears |
| 5 | `mclib/terrain_init.cpp:1380` material profile `SAND_M24` (dirt window for bright sand) | mc2_24 | legacy profile | `[TerrainMaterials] SandGround = TRUE` in the sidecar `<name>.biome.fit` (`:1402`) already exists: the writer must write that sidecar |
| 6 | `RenderCore/AirfieldWear.h:22` `kAwMissions` (8 slots, `static_assert` at `:24`), shader `airfield_sites.slang:7` | mc2_01, 16, 14, 11, m04, m05, 06 | no paved rectangle; only pads wider than 13 cells wear (`airfield_wear_table.h:79`) | a sidecar with the rectangle per map; the table cannot grow past 8 |
| 7 | `mclib/mission_light_profile.h:68` night scale | mc2_10 | the default night profile 0.65/0.6/0.55 (`:66`) | none: the default is meant |
| 8 | `data/visual_tuning.json:31-60` per-mission overrides, read at `visual_tuning_profile.cpp:317` | mc2_01, 03, 10, 17, 24, gaea_peaks_01 | the base block (shadow softness, IBL, fog) | none: base block; `waterAtoll` (mc2_01) is the one water look a new map misses |
| 9 | `data/missions/<name>.weather.json` (`MissionEnvironmentAdapter.cpp:57`) and `<name>.beauty/` (below) | sidecars exist for stock names only | falls back (see rows); nothing refuses | the pack carries the sidecar under the new name |
| 10 | `data/biomes/<set>.fit` (desert x6, moon) | set name in `[TerrainMaterials] Biome` | unknown set: "base look", logged (`terrain_init.cpp:1321`) | ship a temperate and a snow set file, or write no `Biome` |

The season table (`results/season-biome-by-map-1230.txt`) and the tree table (`results/1503-tree-set-by-map.txt`) are by stock name and GUESS; the only code reading either is rows 1 to 4. The vegetation palette `data/vegetation/palettes/mc2_01.json` has no C++ reader (no hit for "palettes" in GameAdapters, GameOS, mclib, RenderCore).

## One row per feature

| Feature | Reads (file/block/key, reader file:line) | When missing | Writer today |
|---|---|---|---|
| Trees | pak objects packet: stock tree type ids (`objmgr_io.cpp:435`); model per name `bdactor_type.cpp:910-984` (`canopy.json`, `resolveTreeMaker`); decoration offset `<name>.beauty/tree_decorations.json` (`bdactor_tree_static.cpp:404`) | stock model; no decoration copy | YES: objects from the layout with stock ids (`mw:311`); trees placed by `suburban_forest.py`; no decoration file |
| Plants | `data/missions/<name>.plants`, layers grass/bushes/stones (`VegetationAdapter.cpp:187`, `plant_override.h:1`) | automatic layout, one log line on a broken file | NO file (automatic is right) |
| Grass | vertex `type` code of the pak terrain packet picks the biome of each clump (`VegetationAdapter.cpp:385-388`); schema files `data/vegetation/schemas/*.json` (`:251`); option `GroundGrass` and biome `GroundGrass` (`gos_vegetation.cpp:174`) | no biome set: temperate recipe; a desert/moon set has no meadow unless `GroundGrass` | type codes only on the suburban_forest recipe (`mw:189-190`); the flat recipe copies one stock grass vertex (`mw:173`) |
| Ground materials | pak vertex `type` and `texture` words; `[ColorMap] ColorMapName` (`terrain.cpp:390`) plus `<name>.tga` and `.burnin.tga`; `[TerrainMaterials] Biome` (`terrain_init.cpp:1318`); `AuthoredOnly` (`:1392`); `terrtxm2_load.cpp:130,324` | stock colour map name; base look | types, colormap and burnin only for suburban_forest (`mw:237`, `suburban_forest.py:246`); no `[TerrainMaterials]`, no `.biome.fit` |
| Asphalt roads | pak vertex overlay kind PAVED_ROAD / DAMAGED_ROAD / X_DAMAGED_PAVED / RUNWAY builds `roadTiles` (`terrain_init.cpp:1440-1452`); bit 1048576 (`ground_looks.h:29`); `vulkan_terrain_island_run.cpp:504`, `vulkan_terrain_island_images.cpp:866` | empty tiles: no asphalt layer, plain ground | NO: texture word `0xffff0000`, no overlay (`mw:193`); report says "planned roads/cement are not texture-baked" (`mw:385`); roads exist only as movement flags (`0x02000000`) |
| Cliffs | slope from the pak heights and normals; biome `CliffAlbedo`/`CliffNra` (`terrain_init.cpp:1354`); slope bits 512/2048 only on sets with stony earth (`vulkan_terrain_island_run.cpp:491`); `TalusBlocks` | stock cliff textures | heights and normals only for the low-relief recipe (`mw:62,188-190`, relief <= 32 wu); hills are refused (`mw:5`); no cliff key |
| Shores | pak water flag per vertex and `[Water] Elevation`; `<name>.beauty/shoreline_mask.png` (`terrain_init.cpp:580`), `shore_field.r16f` (`:698`), `visual_height_4x.r32` (`:786`), `gameplay_height.sig` (`:69`: a mismatch skips all four) | "pure elevation bands, no mask modulator" (logged `:596`); the field loader returns false | water flag yes (`mw:189-190`); no `.beauty` folder |
| Water | `[Water]` block: `Elevation`, `Frequency` and the rest, `gosASSERT` when the block is missing (`terrain.cpp:952`); optional `OpenSea`, `RiverReverse` (`:963`); `terrain_init.cpp` water feeds | assert in a debug build; `OpenSea` -1 = the rule; `RiverReverse` 0 | copied from mc2_01; `Elevation` set, `ShallowDepth` 4 and `Ampliture` 1 for the forest recipe (`mw:226-231`); flat recipe sets -10000 (no water) |
| Weather | `data/missions/<name>.weather.json` (`MissionEnvironmentAdapter.cpp:57`), else fit `[Weather]` (`weather.cpp:107`, defaults 500 drops, rain 0); `camera.cpp:646` for the first light | no block: `weatherActive` false, no rain | the mc2_01 `[Weather]` block, copied; no sidecar |
| Time of day | fit `[Cameras]` light and ambient colours and `LightDirPitch` (`camera.cpp:275-357`); `[TheSky] SkyNumber` 1 to 21, default 1 (`mission_init.cpp:485`, `mission.h:199`); night profile (row 7 above); burn-in colour map for prelit ground | default sky 1; camera defaults | mc2_01's cameras and sky (sky 4: `render_options.h:138`) copied; only position and scale set (`mw:222`); every generated map is mc2_01's afternoon |

## A generated map must carry

1. A name that no name-keyed list needs: rows 1, 5, 6 of the gap table are cured by keys and sidecars, never by adding the name to a list.
2. `[TerrainMaterials]` with `Biome` (or none) and, for sand, `SandGround`; plus `Snow = TRUE` once the reader exists (gap 1).
3. The `.biome.fit` sidecar when the ground is sand or authored-only.
4. Terrain type codes in every pak vertex, so grass and ground pick their biome (not one copied grass vertex).
5. Overlay records (PAVED_ROAD) for the planned roads in the vertex texture word; without them no asphalt is drawn.
6. `[ColorMap]` name, the colour map and its burn-in texture for every recipe, not only the forest one.
7. `[Water]` with `Elevation`, `ShallowDepth`, `Ampliture`; a water flag on the wet vertices.
8. A `<name>.beauty/` folder (shoreline mask, shore field, visual height, signature) or the accepted fallback "elevation bands".
9. `[Cameras]` light fields and `[TheSky] SkyNumber` chosen by a time-of-day key, not copied from mc2_01.
10. `[Weather]` chosen by a key, or a `<name>.weather.json` in the pack.
11. Conifer tree ids on a snow map and no `missions` list in `canopy.json`.
12. No `.plants` file: automatic plants are the default.
