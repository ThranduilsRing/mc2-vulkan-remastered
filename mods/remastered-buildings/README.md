# Remastered Buildings (experimental)

An opt-in add-on that draws 231 stock MC2 buildings, walls, gates, fences and turrets as PBR glTF models: bevelled
geometry, normal and ORM (occlusion/roughness/metallic) maps, window and door light sockets, and three levels of detail
(`lod0` near, `lod1` at 350 world units, `lod2` at 700). The list is in [buildings.txt](buildings.txt).

* **Off by default.** Stock play never loads it. Switch it on in the **MODS** column of the **Game Rules** screen
  (New Campaign), or start the game with `MC2_MOD_DEPS=remastered-buildings`.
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

[source/](source/) is the generator, kept as it stood when it was removed from the game repository (git tag
`archive/scifi-kit-2026-12-02` of ThranduilsRing/mc2-vulkan-remaster, folders `tools/scifi_kit/` and `data/kit/`).

| Folder | What |
|---|---|
| `source/tools/scifi_kit/art/` | The per-building builders (`intent_*.py`, `arch_props.py`, `ind_parts.py`, ...), the bake and LOD pipeline (`blend.py`, `bake.py`, `meshopt_lods.py`), checks (`lint.py`, `footprint.py`, `clearance.py`, `counts.py`), and `BUILDING.md`, the worked example |
| `source/tools/scifi_kit/art/assets/` | Per-building `*.shape.json`, `*.params.json`, `*.analysis.json` measured from the stock buildings (barracks, hangar, greenhouse, grain storage, industrial complex, posts, tents, walls ...) and `fit_scales.json` |
| `source/tools/scifi_kit/rules/buildings.json`, `style/battletech.json` | Rules and the BattleTech colour/material style the first generator pass used |
| `source/tools/scifi_kit/blender_build.py`, `kit.py`, `parts.py`, `core.py` | The first-generation procedural Blender kit |
| `source/data/kit/` | `industrial-kit.json` pins every built file by SHA-256 and names the bake tag of each building; `vehicle-kit.json` is the vehicle pack |
| `source/docs/` | The original design and hand-off notes |
| `source/scripts/kit_payload.py` | How the old game deploy verified and installed the pack |
| `source/rebuild.py`, `source/shim/`, `source/tools/blender_pipeline/` | Added for this mod: run the generator without the full game repository |

### Rebuild a building

Needs Blender 5.1 (the pinned reference is `BLENDER_VERSION` in `art/run.py`; this was checked with 5.1.1), Python 3.10 or
newer with `numpy Pillow scipy psutil`, and a checkout of the MC2 repository for `console_child.py`, `blender_runner.py`
and the glTF content pipeline.

```
py -3 -m pip install numpy Pillow scipy psutil
cd mods/remastered-buildings/source
set MC2_BLENDER_THREADS=4
py -3 rebuild.py --repo <mc2 checkout> bake smallfueltank --output-root <out folder>
```

`bake` writes `<out>/<building>/pbr/` with the three LOD glTF files and the baked PNG atlases. Cycles runs on the CPU by
default (`BLENDER_CYCLES_DEVICE=GPU` to use a GPU). Checked 2026-12-08: `smallfueltank` baked in 245 s on a 4-thread CPU,
giving three LOD glTF files that embed PNG atlases (about 12 MB each; the shipped, cooked files are about 1 MB because the
cook step re-encodes textures as KTX2). To turn the output into mod files: write each LOD into `data/model_overrides/<name>/pristine_intact_lod<N>.glb`, convert the atlases to KTX2
(`detail/<slot>_normal.ktx2`, `<slot>_orm.ktx2`; BC5 for normals), and add the entry to `data/model_overrides/models.json`
(see an existing entry; format described in `docs/modding/examples/building-import/README.md` of the game repository).

Not portable yet: the generator reads machine-local inputs that are NOT in this repository. See
`source/tools/scifi_kit/art/BUILDING.md`, "Prerequisites": decoded stock JSON (`tgl_decode.py` makes it from a game install),
`inventory.csv`, and optional CC0 material grain (`material_sources.py`, falls back to procedural). The full original
bake tree (about 2.7 GB of IR JSON and every intermediate bake) is kept by the maintainer, not shipped.

### Add a building

1. Find the stock appearance name (`MC2_MODOVERRIDE_TRACE=1 MC2_LOG=1`, look for `staticProp '<name>'`).
2. Measure the stock building (`tgl_decode.py`, `inventory.py`) and write an `ASSETS['<name>']` entry in `art/intent.py`
   (builder function, palette, size class, expected feature counts); write the builder in an `intent_*.py` family file out of
   `ind_parts.py` pieces. `BUILDING.md` walks through `smallfueltank`.
3. `rebuild.py ... check <name>` (dimensions, counts, footprint, clearance), then `bake <name>`.
4. Add the models.json entry and the files, pack with `tools/mc2mod/mc2mod.py pack`.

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
