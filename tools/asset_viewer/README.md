<!-- doc-status: current | reviewed:2026-10-17 -->
# mc2_asset_viewer (stage 1: texture/asset shell)

Standalone modder tool. Stage 1 = app shell + folder-path browser + texture preview +
`PreviewSurface` seam + asset-type sidebar (Textures live; rest deferred).

**Not a mission editor.** This tool is for assets/modding only (textures,
materials, meshes, VFX, manifests, validation, cooking, packaging). Mission
layout, triggers, objectives, camera paths, and unit placement stay with MC2's
existing mission editor.

## Vulkan (step 3.7, 2026-10-17)

The viewer draws through Vulkan only: `tools/common` (`mc2_tool_vk`) is the SDL3 Vulkan window + swapchain + ImGui-on-Vulkan shell and
a small offscreen layer (textures RGBA8/BC7, targets, one-draw-per-descriptor-set pipelines). The previews (`MeshPreview3D`, the PBR
`MaterialPreviewPBR`, `TexturePreview2D`) render with GLSL 450 shaders in `shaders_vk/`, compiled by glslangValidator at build time to
`shaders_vk/*.spv` next to the exe. There is no OpenGL dependency.

- **Launch and screenshot:** `py -3 scripts/run_tool_capture.py asset_viewer --out x.png --cwd <install> -- --view props data/tgl/2civliving.tgl`
  (`--view textures <file> | materials | props <name.tgl> | workbench`), background, lease-taking, `--validation` for the layer.
- The retired GL engine-shader preview and its shader-include smoke were removed.
- **Removed with the GL context:** the GL render smokes (`--smoke`, `--smoke-ktx`, `--smoke-preview`, `--smoke-backend`, `--smoke-texload`,
  `--smoke-render`, `--smoke-tangent`, `--smoke-fit-load`, `--smoke-mesh-render`, `--smoke-backend-a-compile|render|fallback|uvv`). The CPU-only
  smokes (loaders, workbench, validation, manifests) are unchanged; the screenshot runner replaces the render ones.

## Build

`mc2_asset_viewer` is part of the normal build; the dependencies (SDL3 through vcpkg,
everything else vendored) are described in [BUILD-WIN.md](../../docs/BUILD-WIN.md).

```bat
py -3 scripts/configure_ninja.py --no-compile-cache --build    # builds mc2 and mc2_asset_viewer
py -3 scripts/ninja_build.py mc2_asset_viewer                  # later rebuilds
```

The exe is written under `<build-tree>/out/tools/asset_viewer/` (with the Visual Studio
generator, in a `RelWithDebInfo` subfolder).

## Running

The exe needs its runtime DLLs (`SDL3.dll` and the other DLLs the engine ships) on PATH or
co-located; copy the exe beside the engine DLLs (or add that dir to PATH) before
running. When deployed into a game install the DLLs are already present.

Usage: launch the exe, type a folder path into the **Folder** field, click
**Load**, and select a texture from the list. PNG/JPG decode is Windows-only
(WIC); BMP/TGA via hand-rolled parsers.

## Smoke

```bash
mc2_asset_viewer.exe --smoke tests/fixtures/asset_viewer   # prints [smoke] PASS, exit 0
```
Regenerate the fixture with `python tests/fixtures/asset_viewer/make_fixture.py`.

## Deferred (stages 2-3 + later)

RenderCore link, lit PBR material preview, real model preview, FIT material
parsing, validation flags ("explain what failed"), texture cooking, KTX2 display,
mod packaging. The `PreviewSurface` seam (`draw(const ImVec2&)`) is shaped so a
RenderCore-backed `PreviewSurface` slots in without a rewrite. **SimpleCamera is
assumed dead** (mech-bay render regression, tracked separately) — stage 3 uses
RenderCore.

**Stage-1.5 debt:** extract a shared `tools/common/MC2AppShell` (SDL/Vulkan/ImGui
bring-up) consumed by both `ui_editor` and `mc2_asset_viewer` (greybeard meta-fix;
retires the SDL-attribute / ImGui-backend skew bug class).

Reuses @Methuselas's `ui_editor/UiEditorImageCache.cpp` + `GameOS/gameos/utils/Image.cpp`.

## KTX2 textures (RGBA8 + BC7)

The browser now lists and previews `.ktx2` files alongside PNG/JPG/TGA/BMP.
Supported KTX2 formats: uncompressed RGBA8 (unorm/sRGB) and stored BC7
(unorm/sRGB). The preview follows the file's KTX color-space metadata
(sRGB vs linear).

> BC7 preview requires a GPU and driver that can sample BC7 textures in Vulkan.
> On devices without it, BC7 files show a friendly "unsupported" message
> instead of a preview. RGBA8 KTX2 always previews.

> The asset viewer follows KTX color-space metadata for preview only. This does
> not change the in-game static-prop BC7 runtime policy, which is audited
> separately.

Not yet supported (deferred): DDS, Basis/supercompressed KTX2, CPU BC7
transcoding, asset cooking.

## Resolution tiers + display sizing

When the current folder sits in a set of numeric sibling folders (e.g.
`data/tgl/{128,256,512}` or `data/textures/{64,128,256}`), a **Resolution** row
appears with a button per available tier. Switching tiers keeps the selected
texture (same filename) and reloads it at the new resolution. Only tiers that
exist on disk are shown.

The preview now fits each texture to the view area (1.00× = fit); the zoom slider
multiplies that. Switching resolution tiers — or opening a higher-resolution
texture — no longer changes the on-screen size, only the detail.

## Static Props (model preview)

Select **Static Props** in the sidebar to browse and preview the 2,030 props
registered in `tgl.fst`. The left panel shows a filterable list of `.tgl` archive
names; clicking one loads it and renders it on a lit turntable in the inspector
panel.

The prop is rendered with its real albedo texture (looked up from the deploy root
via TglMeshLoader). Use the orbit and zoom controls to inspect the model from any
angle.

> **Preview mode: approximate.** The viewer renders with a self-contained
> Vulkan phong/albedo shader. The retired GL engine-shader mode is unavailable.



## Materials (Stage 2)

Select **Materials** in the sidebar to preview a PBR material on a lit sphere.
Assign up to four slots via **Browse...**: Base Color (sRGB), Normal (linear),
ORM (linear; R=AO, G=Roughness, B=Metallic), Emissive (sRGB). Use the View and
Light controls to orbit, zoom, and rotate the directional light.

> **Preview mode: Local PBR approximation, not exact MC2 shader.** The viewer
> renders with a self-contained Cook-Torrance shader (Backend B). MC2 has no
> standalone ORM material shader to mirror, so this preview is approximate and
> must not be treated as pixel-exact to in-game rendering.

## Mod Workbench S5 panels

S5 extends the Mod Workbench with a stock-roster picker, appearance-key roster,
LOD-chain panel, texture-set panel, a record/health strip, and two export paths.

### Stock roster picker

A filterable list of every `.tgl` entry in `tgl.fst` (sourced via ModelBrowser).
Click any row to bind that stock model as the workbench reference; hover a row
to see its full resolved path in a tooltip. The bound stock model renders in the
left (reference) half of the side-by-side preview.

### Appearance-key roster

Source: unique `st FileName` / `st FileNameN` values scanned from
`<deploy>/data/tgl/*.ini`. The roster is built on first open and rebuilt by the
**Refresh roster** button. A filterable combo-box lets you pick the appearance
key that this record will register under.

The **Verified** indicator is derived, not a manual checkbox. It shows green when
the selected key matches a roster entry (scanned from the ini files) or matches
an explicit stock-picker selection; it is amber otherwise. The intent is to flag
records whose appearance key was typed by hand and does not correspond to any
deployed asset ini, which may indicate a typo or a key that is not yet in the
deploy tree.

### LOD-chain panel

A table with one row per LOD level. Columns: LOD index / Source GLB path /
Transition distance / Status / row-order controls (Up / Down / Remove). The
**Add LOD** button appends a new empty row. Row order drives the LOD index: rows
are automatically re-indexed by their table position, so reordering via Up/Down
is enough to renumber all LODs.

Advisory WARNs (non-blocking) are raised for:

- Transition distances that are not strictly ascending (LOD N switches closer
  than LOD N-1).
- The first LOD's distance not being 0 (LOD0 should activate at distance 0).
- LOD0-only records (no coarser fallback; flagged as informational).

### Texture-set panel

Four named slots: **Base Color** (sRGB), **Normal** (linear), **ORM** (linear;
R=AO, G=Roughness, B=Metallic), **Emissive** (sRGB). Each slot has a Browse
button and shows the file's resolved path. An unresolved or missing path raises
a `texture-missing` WARN in the validation summary. Texture WARNs are advisory
and never block export.

### Record/health strip

A single summary line shown at the top of the workbench panel:

```
key:<key>  stock:<name>  appearance:<verified|unverified>  LODs:<n>  BLOCKs:<n>  WARNs:<n>
```

Tokens use ASCII only. The strip is a quick at-a-glance health indicator;
details (per-field messages) are shown in the full validation list below it.

### Export paths

Two export paths are available simultaneously; neither is gated on the other.

**Export Draft Bundle** writes `<out_dir>/<id>/model.glb` and
`<out_dir>/<id>/models.generated.json`. It never touches the central manifest.
Use this to produce a self-contained draft bundle for inspection, redistribution,
or manual review before committing to the central registry.

**Append/Merge to Central models.json** merges the current record into the
shared `models.json` at the deploy root. The merge logic: existing records for
other IDs are preserved exactly; the record for the current ID is replaced (or
appended if absent). A `.bak` copy of the previous models.json is written before
any mutation. The write is atomic (temp-file + rename). After writing, the file
is round-trip parsed to verify the JSON is valid. The operation is safe and
reversible: restore the `.bak` to undo.

> **Side-by-side preview uses the approximate Vulkan preview.**
