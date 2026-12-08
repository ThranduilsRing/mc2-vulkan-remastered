# Tree gameplay and replacement art

The original tree shape remains gameplay authority, as for buildings (`docs/stock-building-gameplay.md`). A render
override (a tree-maker chain, a `data/model_overrides` tree record, or a mod tree record) only owns raster geometry.
Helpers: `mclib/tree_sim_bounds.h`; `TreeAppearanceType::hasTreeRenderOverride`.

`TreeAppearance::treeShape` is the RENDER clone. Sim code never reads it: it reads `getRadius()`, `markLOS` or the type's
`getTreeCollisionShape(0)`.

| Consumer | Source |
| --- | --- |
| `TreeAppearance::init` OBB radius (`bdactor_tree.cpp`) | Stock LOD0 box and root centre (`getStockRootNodeCenter`, measured once per type) when an override exists; otherwise the instance shape, unchanged. |
| `TreeAppearance::setObjectParameters` chain pick | Raises the radius to the STOCK extent, not the chain's. |
| `TreeAppearance::getRadius` (`bdactor.h`) | Stock extent (stock `treeDmgShape` when destroyed or disabled) when an override exists. Feeds `TerrainObject::getAppearRadius` and every `lineOfSight` call (`gameobj.cpp`, `warrior_target.cpp`, `contact.cpp`). |
| `TreeAppearance::markLOS` | Already stock for the sim status. |
| `TreeAppearance::markTerrain` | Editor mission save (`EditorData_save.cpp`, `SPECIAL_FOREST`): forest flag and per-cell LOS height persist into the mission file, so it reads the stock shape. |
| CPU angular cull, registration, pilot chase camera (`pilot_drive.cpp` reads the `treeShape` box) | Render shape, unchanged (visual). |
| GPU cull records | Mechs, vehicles and turrets only (`objmgr_update.cpp`); no tree reaches them. |

Known timing: `getRadius` keys off the presentation `status`, not `simStatus_`, so a destroyed tree changes radius when the
presentation pass applies it. That is the same timing as Classic (D); the pin does not change it.

Intended sim change: Classic plus a mod tree record. Its render extent used to reach line of sight; it no longer does.
Editor picking (the type box) is unchanged.

## Proof rows

- `test_tree_sim_bounds` (unit): radius identical with and without an override; destroyed uses the stock damage shape.
- Across runs, with `MC2_DIAG_TAGS=TREE_BOUNDS,TREE_LOS,TREE_MARK`: `[TREE_LOS v1] sim_hash`, the `sim=` column of
  `[TREE_BOUNDS v1]` and `[TREE_MARK v1] cells_hash` equal for Classic, Remastered and Remastered plus a mod pack;
  `[SIMID v1]` equal Classic vs Remastered (`MC2_OPTIONS_OVERRIDE=UpdatedTrees=1`).
