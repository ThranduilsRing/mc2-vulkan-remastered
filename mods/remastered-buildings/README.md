# Remastered Buildings (experimental)

An opt-in add-on that draws 231 stock MC2 buildings, walls, gates, fences and turrets as PBR glTF models: bevelled
geometry, normal and ORM (occlusion/roughness/metallic) maps, window and door light sockets, and three levels of detail
(`lod0` near, `lod1` at 350 world units, `lod2` at 700). The list is in [buildings.txt](buildings.txt).

* **Off by default.** Stock play never loads it. Switch it on in **Options > Graphics > Remastered buildings** and restart. The **MODS** column of
  the **Game Rules** screen (New Campaign) works too; to switch it off, clear both. Or start the game with `MC2_MOD_DEPS=remastered-buildings`.
* **Render-only.** Collision, covered cells, pathing, line of sight, the minimap footprint and damage stay stock.
  The destroyed building is drawn stock (`destroyed=stock`), so a destroyed remastered building swaps to the stock rubble.
* **Experimental.** The meshes were hand-reviewed one by one in 2026-10, but the pack was retired as a default feature on
  2026-12-02 and has not been tuned against the current renderer since. Expect odd lighting, texture seams and
  low-detail edge cases. Report what you see.

## Getting the built mod

The built files (693 glTF models, 1,990 KTX2 textures, about 1.9 GB) are too large for git and are not stored in this
folder (`data/` is git-ignored). Release package: `remastered-buildings-0.1.0.mc2mod` (about 635 MB).

```
py -3 tools/mc2mod/mc2mod.py install remastered-buildings-0.1.0.mc2mod --deploy <game folder>
```

or unzip it so that `<game folder>/mods/remastered-buildings/mod.json` and `.../data/model_overrides/models.json` exist.

## Source: how the models were made

The Blender generator is not in this folder. It is in the git history of ThranduilsRing/mc2-vulkan-remaster: tag
`archive/scifi-kit-2026-12-02` (folders `tools/scifi_kit/` and `data/kit/`) holds the original, and commit `797fd43d7a` holds the
version that runs on its own, with the steps to rebuild or add a building (`mods/remastered-buildings/source/` and this README).

## Licence and credits

* The generator code and the generated meshes are original work of the MC2 Vulkan Remaster project. They were fitted to the
  bounding boxes, pivots and feature counts of the stock buildings but contain no stock mesh, UV or texture data.
  (Statement of the original author notes in `source/docs/scifi-kit-content-handoff.md`; not independently re-audited for this
  release.)
* Concrete detail uses CC0 material scans from Poly Haven and ambientCG.
* The stock buildings these replace are Microsoft's MechCommander 2 under its shared-source terms; BattleTech is a trademark
  of its owners. This add-on needs the game's own data to run and is not a standalone asset pack.
* Licence of the code and meshes in this folder: same as the repository (see `release/notices/LICENSES.md` there). Confirm before
  redistributing the built `data/` separately from the game.

## Known look issues (seen 2026-12-08, mc2_01 airport, low-oblique)

* The hangar has an arched roof where the stock one is gabled (silhouette differs; collision stays stock).
* Corrugated barricades render near-white where stock is blue-grey.
* Overall the remakes read flatter and slightly darker than stock textures; the owner has not signed off the look.

## Verification record

See the hand-back of lane `remastered-buildings-1` (2026-12-08): package SHA-256 `ad6217a3...`, 2,684 data files checked
against the pinned manifest `source/data/kit/industrial-kit.json` with no mismatch.
