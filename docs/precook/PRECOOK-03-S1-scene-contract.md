# PRECOOK-03 slice 1: skinned-mech aiScene read contract

Audit; the only C++ change is the shared flag constant (S1 correction). Anchors verified against origin/main e97156a252 (HEAD of this branch). Line numbers are
`mclib/assimp_importer.cpp` (AI) and `mclib/mech_skel_import.cpp` (MS) at that sha.

## S0: state of main
- PRECOOK-02 pieces are on main: `tools/precook_pack.py`, `precookHasSource` (mclib/content_ir.cpp:298, VFS probe hook :310).
- No cooked skinned blob exists: `git grep -n "MC2PSKN\|skinned.*cook" origin/main -- mclib tools` is empty.
- Skinned imports bypass the static cache: AI:2508-2513 (`!bake.active` gates `loadCached`; `staticParameters` only when `!bake.active`).
  The skinned path always runs `Assimp::Importer::ReadFile` (AI:2369).

## Assimp post-processing (exact)
`mc2mechanim::kImportPostProcessFlags` (mclib/assimp_import_flags.h, used by AI:~2369): `aiProcess_Triangulate | aiProcess_GenSmoothNormals | aiProcess_JoinIdenticalVertices | aiProcess_ValidateDataStructure | aiProcess_SortByPType`.
A cooked blob must store the post-processed data (JoinIdenticalVertices merges verts, GenSmoothNormals fills mNormals on triangle meshes).
Triangulate only splits polygons: it does NOT drop points or lines, and SortByPType only SEPARATES meshes by primitive type
(each aiMesh carries one type); nothing removes them because `AI_CONFIG_PP_SBP_REMOVE` is never set. So after ReadFile a scene may hold
point meshes (faces of 1 index) and line meshes (2 indices) next to the triangle meshes, and only triangle meshes have 3-index faces.
Cooker rule: filter nontriangle meshes EXPLICITLY (test `mPrimitiveTypes`), and keep the scene-mesh index mapping: node `mMeshes[]`,
`skelMeshDropped` and Part `meshIndex` refer to scene mesh indices, so filtering must not renumber meshes (keep a placeholder entry)
or must record a scene-index to blob-index remap that every consumer applies. Today's consumers already skip nontriangle faces
(skin_rig_extract.cpp keeps node mesh indices and per-mesh parts). Cooking runs the same ReadFile once and serializes the result;
the flag set and Assimp version are part of the blob key.
Fixture: tests/unit/test_precook_scene_contract.cpp imports an in-memory glTF (triangles + line + point) through the shared flag set and
asserts separate meshes with 3/2/1-index faces. Limit: the glTF importer already emits one mesh per primitive, so this fixture proves the
contract but is NOT sensitive to dropping Triangulate/SortByPType (mutation run: still passes). Polygon (quad) input needs an importer
not enabled here (OBJ), so flag-sensitivity is NOT RUN.
Also part of the key: the IO dependency digests (`ContentIO::dependencies`, AI:80-100), because a glTF can pull sidecar .bin/images.

## (a) Field table (skinned path)
Phase: L = load-time only (inside the import function; the scene could be freed after), R = runtime (scene kept alive in `ImportedAnimEntry`: `e.imp` + `e.scene`, AI:1378-1380, session lifetime).

| Object.field | Reads (file:line) | Phase |
|---|---|---|
| scene.mNumMeshes / mMeshes | AI:742-747, 758, 2399-2400, 2449, 2539 | L; R at AI:1429, 1577 |
| mesh.mNumVertices, mVertices | AI:782, 796-799, 2457 (extent), 1580-1583 | L + **R per frame** (rebake, AI:1577-1590) |
| mesh.mNormals | AI:553, 800 | L + **R per frame** (AI:1584) |
| mesh.mNumFaces, mFaces[].mNumIndices, mIndices | AI:744, 813-819 | L |
| mesh.mTextureCoords[0] | AI:830-835 | L |
| mesh.mMaterialIndex | AI:789, 2542 | L |
| mesh.mName | AI:535, 745, 2451, 2541 (`skelMeshDropped`) | L |
| mesh.mNumBones, mBones[0] (only bone 0 is used; more raises `noteUnsupportedSkin`) | AI:540-547, 746-765, 2452 | L |
| bone.mName, bone.mOffsetMatrix | AI:544-547, 765-770, 2456; MS:118-124 (all bones, de-dup, first-encounter order) | L |
| bone.mWeights | not read | n/a |
| mesh.mTextureCoords[1] | AI:495 is the non-skinned instance path only | n/a |
| scene.mRootNode; node.mName, mTransformation, mChildren, mNumChildren, mParent | MS:98-100 (`mapParents`), 166-169 (`flatten`), 180, 195-196, 234, 278-320; AI:2513, 2564, 2592 | L (BuildSkeleton, BuildPlan, sockets); **R per frame** `mTransformation` for nodes with no channel (MS:385, 426, 487) |
| node.mNumMeshes / mMeshes | AI:345-348 (`FindNodeForMesh`), 2264-2272, 2330-2343 | L (non-skinned and helper path; skinned merge ignores node-mesh binding) |
| node.mMetaData keys `mc2_anim_node`, `mc2_helper`, `mc2_pivot_tg_wu`, plus socket keys in `CollectContentSockets` (AI:2299-2325) | AI:586-591, 2269, 2299, 2330, 2574 | L. `CollectContentSockets(scene->mRootNode)` runs on the skinned path too (AI:2513). Needs a key/type/value dump of `aiMetadata`, not only HasKey |
| scene.mNumAnimations / mAnimations[].mName, mDuration, mTicksPerSecond | AI:1064-1069 (`clipDurationSec`, called at AI:1191, 1385-1397, 1453, 1964-1978, 2011-2042, 2225), AI:1091-1092; MS:201-203, 261-268, 370-373 | L (BuildPlan) + **R** (`clipDurationSec` per clip switch and per frame) |
| anim.mNumChannels, mChannels[].mNodeName | MS:204-209 | L (BuildPlan table) |
| channel.mPositionKeys / mRotationKeys / mScalingKeys + counts, key.mTime, key.mValue | MS:60-70, 89, 304-306 via `clip::sampleVec3/sampleQuat` (mclib/clip_sample.h:83, 100: mTime, mValue, and in/out tangent values for non-linear modes) | **R per frame** |
| scene.mNumMaterials / mMaterials[i] | AI:467-468 (non-skinned list), 2542-2544 (skinned: base-texture choice) | L |
| material: `GetTexture(BASE_COLOR,0)`, `GetTexture(DIFFUSE,0)`, `AI_MATKEY_NAME`, `AI_MATKEY_BASE_COLOR`, `AI_MATKEY_COLOR_DIFFUSE`, string key `$mat.gltf.alphaMode` | AI:379-446, 789, 2543 | L |
| scene.mNumTextures / mTextures[idx]->mFilename (embedded `*N` image names) | AI:397-400 | L |
| `Assimp::Importer` object (`GetScene`, `GetErrorString`) | AI:1372-1380, 2380; retained as `e.imp` | R (ownership only) |

Non-scene inputs of the same load (not part of the blob): `PackageDeclaresAtlasStack` and `LoadMechPackage` (AI:1387) read the mech package files, not aiScene.

## Per-frame vs load-time summary
- Per frame: `mesh->mVertices/mNormals` (the rebake re-skins from the bind mesh, AI:1577-1590), channel key arrays (`EvaluateClip*`), node `mTransformation` for unanimated nodes, `mDuration/mTicksPerSecond` via `clipDurationSec`.
- Everything else is read once during import. If the rebake and clip sampler were repointed at serialized structs, the aiScene could be freed right after load; today it lives for the session.
- Pointer identity: `SkelPlan` holds `const aiScene*`, `std::vector<const aiNode*> nodes` and `std::vector<std::vector<const aiNodeAnim*>> chanByNode` (MS:~145-155). `ImportedAnimEntry` holds `const aiScene*`. Part records already use `meshIndex`. The plan "must not outlive the scene" (mech_skel_import.h, BuildPlan).

## (b) Minimal serializable struct list
Decision (Option B vs pointer-to-index): **do not reconstruct an aiScene.** Building real `aiNode`/`aiMesh`/`aiAnimation` objects would keep the ownership and lifetime questions (Assimp frees its own allocations, the objects are interlinked by raw pointers). Define plain data `mc2::skin::Rig` that owns everything by value, and make `SkelPlan` and the rebake read it. `SkelPlan::nodes` becomes a flat vector of `NodeRec` (already preorder with `parent[]`, so the index scheme exists), `chanByNode` becomes `std::vector<std::vector<int32_t>>` (index into the clip's channels, -1 = none). The Rig outlives every plan by construction (plan holds `shared_ptr<const Rig>`).

```
NodeRec     { string name; float rest16[16] (row-major mTransformation); int32 parent; }   // preorder, parent before child
MetaRec     { int32 node; string key; kind; payload }    // mc2_anim_node, mc2_helper, mc2_pivot_tg_wu and socket keys only
KeyV3       { double time; float v[3]; }   KeyQ { double time; float q[4]; }   (+ per-key interpolation data if clip_sample.h reads it)
ChannelRec  { int32 node; vector<KeyV3> pos, scl; vector<KeyQ> rot; }
ClipRec     { string name; double duration; double ticksPerSecond; vector<ChannelRec> channels; }
BoneRec     { string name; float offset16[16]; }                       // BuildSkeleton output, first-encounter order
PartRec     { string meshName; int32 boneIdx; uint32 numBones; uint32 materialIdx; vector<float> pos, nrm, uv0; vector<uint32> idx; }
MaterialRec { string name; string baseTextureName (already resolved through DeriveMC2TextureName incl. embedded *N); float baseColor[4]; bool alphaMask; }
Header      { magic MC2PSKN1; Assimp version; flags; source digests }
```
Name-to-node and name-to-channel tables (MS:178-216) are built at cook time, so BuildPlan becomes a copy. Same-name semantics must be kept: the LAST node with a name owns the bone, the LAST channel with a name wins (MS:178-180).

Vertex data is stored post-processed and un-transformed. The bake math (`off * v`, scale, axis, `toMC2Pos`) stays in the loader, so the blob carries no tuning parameters (scale, axis, `MC2_MECH_SKEL_HEIGHT`, forced clip/pose are all read at load, AI:2400-2470, and cannot enter the blob key).

## (c) What a reconstructed scene must still provide
With the struct list above, nothing beyond field reads is needed: no Assimp internals, no importer metadata, no `aiScene*` passed to other consumers. All `e.scene` / `e.imp` users are field reads or `clipDurationSec`, which take `const aiScene*` and must be re-signatured to `const Rig&` (AI:1064, 1091, 1191, 1385-1397, 1453, 1964-2042, 2225). That is a mechanical retype, but it touches about 25 call sites in the animation runtime. The `aiMatrix4x4` math (`rowMajorToAi`, `AS1`, `invMWrest`, `buildAffineAxis`) can stay (value type; Assimp headers remain a build dependency of the loader). `clip::sampleVec3/sampleQuat` is templated on `aiVectorKey/aiQuatKey`; the Rig either stores those same key structs or gets a second instantiation.

Verdict: **not blocked on Assimp internals; size L, split.** Open risks:
1. Rebake and `clipDurationSec` use the live scene: the retype is the bulk of the work.
2. `aiMetadata` value types for sockets (AI:2299-2325) were enumerated by key name only; slice 2 must dump types and values.
3. A skinned cook needs a cook-time ReadFile per mech (same pack tooling as `precook_pack.py`), plus a loader path that falls back to ReadFile when the blob is stale.
4. Interpolation modes: `clip_sample.h` handles non-linear modes with in/out tangents; the channel record must carry them.

## (d) Proposed slice 2 and follow-ups
- **Slice 2 (one 20-40 min lane): schema + round trip test only.** Add `mclib/skin_rig.h/.cpp` (structs above, binary write/read, magic `MC2PSKN1`), a `Rig` extractor from `const aiScene*` (field list in (a), flags above), and a unit test: load a small fixture GLB, extract, serialize, deserialize, compare field by field against the scene (bone first-encounter order, channel tables, metadata). No loader change, no runtime change, no look change. Not blocked.
- Slice 3 (M): `SkelPlan` built from `Rig`; proved identical by a bone-parity test over all clips/frames incl. blend and rest.
- Slice 4 (M): rebake and `clipDurationSec` retyped to `Rig`; scene freed after load.
- Slice 5 (M): cooker (`tools/precook_pack.py` skinned branch) and loader fast path with stale fallback.
The item is **L, split** into these slices; Ember's 26-40 h estimate is consistent with the sum.

## Baseline measurement
**NOT RUN.** This slot has no build tree and a pack-covered smoke (build, deploy, MW5/BT2018 packs) does not fit the ~60 min lane; no instrumentation was added. Nothing was measured, so the "under 0.5 s per mission" kill was not evaluated and the item must not be dropped on this lane's evidence.

Reproducible protocol for a later lane:
1. Build at the commit under test; install with the MW5/BT2018 skinned packs (same pack set before/after).
2. `MC2_DIAG_TAGS=MECH_IMPORT,LOAD_LAPS`, cold start, fixed mission, no other game running; discard the first run, record 3 runs.
3. Per mech: `[MECH_IMPORT] timing '<path>'` (AI:2657-2658) gives `Assimp ReadFile` ms and import total ms. Mission level: `[LOAD_LAPS v1]` `assimp_ms` (counts only ReadFile, AI:2376, skinned and any static cache miss), `convert_ms`, `build_ms` (content_ir.cpp:513). `precook_hits` marks pack-covered statics, so the skinned share is the sum of per-mech lines, not `assimp_ms` alone.
4. Report the median of 3 with sha, log path, MEASURED. Apply the 500 ms kill to the sum of per-mech `import total` over the mission's mechs.
