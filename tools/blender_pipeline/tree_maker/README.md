# Procedural tree maker

Build a broadleaf, conifer or palm from one JSON preset. The host Python process bakes the UV-space material maps. Background Blender creates the meshes, exports the GLBs, reimports them, and uses Cycles on four CPU threads for the impostor captures and proof renders. The default invocation processes all three example presets.

## Generate the examples

Run in PowerShell from the assigned worktree. The authoring host uses Python 3 with NumPy and Pillow 10.1 or later. The command below was exercised with Blender 5.1.1. The checker itself uses the Python standard library.

```powershell
Set-Location 'A:/Games/mc2-slot01'
$maker = 'tools/blender_pipeline/tree_maker'
$blender = 'C:/Program Files/Blender Foundation/Blender 5.1/blender.exe'
$assets = 'G:/mc2-release-inputs/tree-maker-1'
$scratch = 'G:/mc2-tmp/tree-maker-1'
$proof = 'G:/mc2-proofs/tree-maker-1/species_sheet.png'
New-Item -ItemType Directory -Force $scratch | Out-Null
$env:TEMP = $scratch
$env:TMP = $scratch
$env:PYTHONDONTWRITEBYTECODE = '1'
py -3 A:/Games/mc2-ops/idle_run.py -- py -3 -B "$maker/generate.py" --blender $blender --output $assets --scratch $scratch --sheet $proof
```

To build a single example, use the same variables and command with a preset. Dropping the sheet skips the proof views. Each species still needs its two far-card renders.

```powershell
py -3 A:/Games/mc2-ops/idle_run.py -- py -3 -B "$maker/generate.py" --blender $blender --output "$scratch/single" --scratch "$scratch/single-work" --preset "$maker/presets/palm.json"
```

The GLBs and lossless PNGs land under `<output>/<species>/`. Each package includes a measured `manifest.json`. The root `SHA256SUMS` covers the assets and manifests. Intermediate proof frames, framing data and Blender logs stay under the scratch directory. Use a fresh output root for experiments with a different texture pyramid so old mip files cannot enter the new package.

## Author a preset

Copy one of the three files in [presets](presets/). The complete field constraints are in [preset.schema.json](preset.schema.json).

| Setting | Effect |
|---|---|
| `species`, `form`, `seed` | Output directory identifier, branching algorithm (`broadleaf`, `pine`, `palm`), integer random seed. |
| `trunk.height`, `radius`, `lean` | Height and base radius in metres. Lean controls horizontal displacement as a fraction of height. |
| `branches.count`, `spread` | Number of primary limbs, pine whorl branches or palm fronds, and their radial reach in metres. |
| `leaf_card_set.color`, `scale` | RGB bytes and spray size multiplier. Each form supplies four seeded atlas cells of broadleaf sprays, needle shoots or palm leaflets. |
| `bark_material.color` | Base bark RGB bytes. The material bake uses tileable furrows or palm rings and derives a tangent-space normal from the relief. |
| `target_triangles` | Four descending ceilings. Mesh levels allocate trunk and branches first and use the remainder for bent leaf strips. The two far quads require four triangles. |
| `texture_sizes.bark`, `leaf`, `far` | Square power-of-two sizes for the two UV bakes and the impostor captures. The first three mesh levels embed the material maps at full, half and quarter size. |
| `max_bytes` | Limit for all GLBs plus all exported PNGs, including duplicated embedded images and loose mip files. Manifest and root checksum text are additional disk bytes. |

The bark and leaf albedo, tangent-space normal and opacity maps are procedural UV bakes. They use periodic functions and rasterized leaf shapes, with a full mip pyramid down to one pixel. Leaf albedo also embeds alpha for portable glTF MASK materials. Coarser normal mips are renormalized. Colour and opacity mips use box filtering; coverage-preserving compressed cutouts need a separate engine texture cook.

The four-triangle impostor uses two orthographic RGBA views of LOD0. The quads are trimmed to the canopy bounds and intersect along the leaning trunk. Each view includes colour and opacity mip chains and uses a glTF unlit material with lighting fixed at capture time. The far material does not use normals. Day/night relighting, in-game LOD selection and engine-space scale remain integration work. The proof sheet shows triangle edges on the full card surfaces, including their transparent areas.

## Check a package

The checker rebuilds the inventory from the supplied preset, validates PNG chunk lengths and CRCs, and reads indexed triangle counts and embedded image sizes from each GLB. It checks every required mip, rejects extra assets and verifies the per-file SHA-256 measurements in the manifest. The manifest format is in [manifest.schema.json](manifest.schema.json).

```powershell
foreach ($species in 'broadleaf','conifer','palm') {
    py -3 -B "$maker/budget.py" "$assets/$species" --preset "$maker/presets/$species.json"
    if ($LASTEXITCODE) { throw "Budget check failed for $species" }
}
py -3 A:/Games/mc2-ops/idle_run.py -- py -3 -B scripts/run_scripts_tests.py --no-cache --jobs 1 test_tree_maker
```

For a repeatability check, run the three-species command using a second output and scratch directory. Compare the two root checksum files. Byte reproducibility was checked with the same Blender executable, CPU settings, Pillow and NumPy versions. Blender and its exporter may change their output across versions.

The generator, geometry rules and texture patterns are original repository code. It uses the installed Blender application and its glTF add-on. Blender documents ownership of user-generated artwork in its [licensing FAQ](https://www.blender.org/support/faq/).
