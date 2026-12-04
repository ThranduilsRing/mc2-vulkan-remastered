<!-- doc-status: current | reviewed:2026-12-03 -->
# mech_import_harness — game-free mech importer harness

Exercise the mech GLB/FBX importer from the CLI **without launching MC2**. Turns
the dev loop from `edit → build game → deploy → smoke → maybe-see-broken-mech`
into `edit → run harness → inspect/validate (→ export-pose) → only then launch`.

Meta-fix `MECH-IMPORT-HARNESS-1`. The harness is the rig the skeletal importer
(Stage 2) is developed against.

## Slices

- **1A — inspect + validate.** Assimp-only. Reads the raw `aiScene` (skeleton, bones,
  inverse-bind matrices, weights, animation clips) and reports / validates source-data
  correctness.
- **1B — FK + pose dump** (implemented): `pose` runs the shared MC2 skeleton/FK conversion
  (`mclib/mech_skel_import.cpp`, the same TU the game importer links) and writes a posed
  **OBJ** to open in Blender. Cross-checked against `tools/mech_import/fk_bake.py` (numeric oracle).
- **1C — game parity** (implemented): `gpu-bones` dumps, as JSON, the `GpuMechBone[]` payload
  built by the same shared functions, so a green harness guarantees a correct in-game skin.

The harness links `assimp::assimp` plus `mclib/mech_skel_import.cpp` (Assimp + std only, no TG types,
gameos or renderer).

## Build (standalone — does NOT touch the game's build64/)

```
cmake -S tools/mech_import_harness -B build64-harness -G "Visual Studio 17 2022" -A x64
cmake --build build64-harness --config RelWithDebInfo --target mech_import_harness
```

## Use

```
build64-harness/RelWithDebInfo/mech_import_harness.exe inspect  <model.glb|.fbx>
build64-harness/RelWithDebInfo/mech_import_harness.exe validate <model.glb|.fbx>
build64-harness/RelWithDebInfo/mech_import_harness.exe pose      <model.glb|.fbx> --clip <name> --frame <n> [--out <pose.obj>] [--compare-rest]
build64-harness/RelWithDebInfo/mech_import_harness.exe gpu-bones <model.glb|.fbx> (--clip <name> --frame <n> | --rest) [--out <bones.json>]
```

`inspect` prints geometry, materials, skeleton (bones / root / parent hierarchy /
inverse-bind det+finite), animation clips (duration / tps / channels), and weight
stats (weighted-vertex count, max weights/vertex, per-vertex weight-sum range).

`validate` exits **nonzero** on: no skeleton; no weights; bone→missing node; NaN
bind matrix; non-invertible bind matrix (det~0); per-vertex weight sum off 1.0;
clip channel → missing node; NaN/extreme vertex positions; load failure.

## Notes

- Loads with **no post-processing** so it reports the RAW authored data
  (Triangulate / JoinIdenticalVertices would mutate counts and weights).
- Source GLBs come from `FBX2glTF -i <fbx> -o out -b` (see `tools/mech_import`).
  FBX2glTF can drop the center torso in its own output, but the assembled mech is
  reconstructed via skeleton FK downstream — `inspect` reports what's actually in
  the file so converter bugs are visible here first.
