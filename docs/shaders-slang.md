# Writing shaders in Slang

Owner ruling 2026-10-17: new shaders are Slang. Existing GLSL migrates later (VK-path only; GL is
being deleted). Toolchain: `slangc` from the Vulkan SDK (same source as glslangValidator and
spirv-cross; `shader_common.find_tool`). Minimum version pinned in `tools/slang/SLANG_VERSION`
(2026.8); the version used is recorded in `spirv_package.json` under `tools.slangc`.

## Add a shader
1. Write `shaders/vulkan/<name>.<stage>.slang` (stage = `vert`, `frag` or `comp`). The CMake
   bake and `tools/check_vk_shaders.py` discover these files automatically and compile `main`,
   with a `[shader("vertex"|"fragment"|"compute")]` attribute. CMake emits the runtime path
   `build*/shaders/vulkan/<name>.<stage>.spv`; a GLSL/Slang output collision is an error.
   Both slangc and spirv-cross are required when Slang sources exist; the version pin applies.
2. Add a pilot to `tools/shader_offline_build/pilots.json` pointing the stage at the `.slang`
   file (see `scripts/tests/fixtures/slang/pilots.json`). Optional keys: `entries`
   (`{"frag": "myEntry"}`), `spirv` (profile, default `spirv_1_5`).
   Stages can share one source file with different entries. For multiple entries of the same
   stage, use separate program records pointing at that file (unique program names).
   Variant `defines` are passed as `-DNAME` / `-DNAME=value`, without shell expansion.
3. Build: `py -3 tools/shader_offline_build/build_variants.py` (`--check` verifies without
   writing). Output: `shaders/spv/<base>.<stage>.<variant>.<id>.spv`, sidecar JSON (with
   `language: "slang"`), `spirv_index.json` and `spirv_package.json`, same layout as GLSL.
   `scripts/check_shader_interface.py` (contract row `shader_interface`) detects stale artifacts.

## Conventions shared with the GLSL
- Target is SPIR-V 1.5 (`-profile spirv_1_5`, `tools/shader_offline_build/slang_compile.py`),
  matching `glslangValidator -V --target-env vulkan1.2`.
- Always give explicit `[[vk::binding(binding, set)]]` on every resource. Use set 0 unless the
  pipeline layout (`scripts/check-vk-pipeline-layout.py`, `docs/render-binding-registry.md`)
  says otherwise. Do not rely on slangc's inferred bindings.
- UBO = `ConstantBuffer<T>` (std140); SSBO = `StructuredBuffer` / `RWStructuredBuffer`
  (std430). Keep C++ mirrors in sync through `gpu_abi` (`tools/gpu_abi_gen.py`) like GLSL
  blocks. Prefer float4 / explicit pad fields and verify reflected layout; do not assume
  float3 has a 16-byte size. Compilation explicitly requests column-major matrices.
- Texture + sampler may be a combined sampler (`Sampler2D<float4>`), preserving a GLSL
  `sampler2D` descriptor, or separate objects (`Texture2D` + `SamplerState`), reflected as
  `texture2D` / `sampler` entries in the sidecar `samplers` list with `set` and `binding`.
  GLSL `noperspective` varyings are spelled `noperspective` in Slang (`nointerpolation`
  would emit SPIR-V `Flat`, a different decoration).
- GLSL `mix(a, b, t)` is `lerp(a, b, t)` in Slang; a GLSL bool-vector `mix` select is spelled
  with per-component ternaries. Integer textures are combined samplers too:
  `Sampler2D<uint4>` preserves a GLSL `usampler2D` descriptor.
- Matrix constructors differ: GLSL `mat3(a,b,c, d,e,f, g,h,i)` fills columns, Slang's
  `float3x3(...)` fills rows. Transpose the scalar order (`float3x3(a,d,g, b,e,h, c,f,i)`) to
  keep the same matrix; `-matrix-layout-column-major` covers buffer storage only. Verify the
  multiply in disassembly (Slang may emit `OpVectorTimesMatrix` over transposed storage where
  glslang emits `OpMatrixTimesVector`; per-component results must agree).
- Third-party dual-language headers (e.g. `3rdparty/smaa/SMAA.hlsl`) are consumed unchanged
  through their custom-shading-language porting layer (`SMAA_CUSTOM_SL` plus local
  `SMAATexture2D`/`SMAASample*` macros over `Sampler2D<float4>`), not through `-allow-glsl`.
- Buffer/push-constant matrices: plain `float4x4` emits SPIR-V `RowMajor` storage.
  Spell the member `row_major float4x4` to emit `ColMajor`, matching the GLSL `mat4`
  CPU upload byte-for-byte; Slang then reads the HLSL matrix value as the transpose
  of the GLSL matrix, so transpose it back at the use site (`mul(transpose(m), v)`;
  a GLSL `transpose(m) * v` becomes plain `mul(m, v)`). Verify per-component
  constituents in disassembly against the GLSL `OpMatrixTimesVector` form.
- Multi-target fragment outputs are a return struct with `SV_Target0`/`SV_Target1`
  members (locations follow the target index). GLSL `gl_FragCoord` is an
  `SV_Position` fragment input; `texelFetch(s, px, 0)` is `s.Load(int3(px, 0))` on
  the combined sampler; `textureGrad` is `SampleGrad`; `dFdx`/`dFdy` are
  `ddx`/`ddy`; `fract` is `frac`.
- Fixed-size arrays inside buffer structs (and `StructuredBuffer<T>` elements) are
  emitted by slangc as a wrapper struct `_Array_* { data[N] }` around the SPIR-V
  array type, where glslang puts the array type directly on the member. Offsets,
  strides and block sizes are identical; `spirv-cross --reflect` nesting differs,
  so an `abi()` compare across the two front ends must flatten the wrapper
  (batch 04: impact SSBO `float4 v[8]`, cloud `fowCircles[64]`).
- Slang prunes entry inputs and globals the body never reads; glslang retains an
  unused `uniform` block through `spirv-opt` (batch 04: legacy_shape frag's
  LegacyFrameUBO binding 0). Keep such a dead descriptor identical by naming it
  through an exact identity -- `(x < x || y < y) ? 0.0 : 1.0` is 1.0 for every
  float including NaN, so multiplying by it cannot change a pixel. Unused entry
  inputs need no retention: the shipping `spirv-opt` step drops them from the
  GLSL baseline too, so the optimized artifacts still compare equal.
- Storage images need explicit format: `[[vk::image_format("rgba16f")]] RWTexture2D<float4>`
  (batch 05: shadow-bake scratch images) to match GLSL `layout(rgba16f)`. slangc emits the
  `OpTypeImage` Depth operand 2 where glslang emits 0 (storage) / 1 (shadow sampler);
  `spirv-val --target-env vulkan1.2` accepts both and reflected formats/bindings match.
- A GLSL `sampler2DShadow` ports as combined `Sampler2D<float4>` + `SampleCmpLevelZero(uv, ref)`,
  which emits a depth (Dref) image on the same single descriptor -- spirv-cross reflects it as
  `sampler2D`, not `sampler2DShadow` (batch 05). Slang `Gather` emits plain `OpImageGather`
  plus the `ImageGatherExtended` capability where glslang emits no capability (gated in
  `vk_pipeline_warm`; the terrain baked fragment already requires it). Shared-include compute
  passes that must keep unused bindings multiply outputs by the identity above per store.
- Buffer device addresses in push constants: a GLSL `buffer_reference` push member ports as the
  native Slang physical-storage pointer member (`AlphaRow* rows;`, batch 05); spirv-cross
  reflects the member nesting differently from glslang's runtime-array wrapper, with identical
  offsets/stride. There is no `SV_DrawID` semantic; load the SPIR-V `DrawIndex` built-in with
  `spirv_asm { result : $$uint = OpLoad builtin(DrawIndex:uint) }` (DrawParameters, as in GLSL).
- Nonzero descriptor sets need generated explicit twins (batch 06): `tools/gpu_abi_gen.py`
  emits `terrain_frame_ubo_vk_set1.slang` / `environment_ubo_vk_set1.slang` (bindings
  `(0, 1)` / `(26, 1)`, set-1 matrices `row_major` for ColMajor GLSL storage) because the
  bake checker requires numeric `[[vk::binding(b, s)]]` literals -- never a set macro.
  `include/terrain_frame_vk_set1.slang` carries the rest of the set-1 terrain resources;
  the mover-shadow seam stays set 0, exactly as `mover_shadow.glsl` declares it. Batch 07 adds
  the set-3 twins the same way (`terrain_frame_ubo_vk_set3.slang` / `environment_ubo_vk_set3.slang`
  generated, `include/terrain_frame_vk_set3.slang` with the full mover port at `row_major`).
  Batch 09 uses the set-1 terrain declarations after including the set-0 environment
  (binding 26), matching GLSL include order. The generated mech instance and object light
  records preserve std430 layout. Each light transform wraps one row_major matrix so
  slangc emits ColMajor even in an array. The mech set-2 table retains the runtime image
  array, 16 separate samplers and the unused single array texture reflected by glslang.
  The preview wrapper defines MECH_PREVIEW and omits terrain and motion.
  For mech_depth and mech_tier1 vertices the compiler wrapper restores Invariant
  on BuiltIn Position before optimization. The pinned slangc omits it on SV_Position.
- GLSL define-variant aliases (`-DVFX_INDEXED=1`, `-DVEGETATION_SHADE_EARLY_TESTS=1`, RT):
  thin Slang wrappers (`vfx_indexed.vert.slang` etc.) `#define` the macro and `#include` the
  base `.slang`, so the CMake Slang glob emits the same `.spv` names with no define plumbing
  (batch 07). `[earlydepthstencil]` on `main` emits `EarlyFragmentTests`. A wrapper that needs
  the RT bridge carries the `// slang-allow-glsl` marker (as `terrain_tier1_baked_rt.frag.slang`
  does); non-RT variants stay fully native. The bridge's `sunVboLoad` can be spelled in the
  wrapper with the `rt_scene_probe` `OpBitcast` form to avoid an `Int64` capability the GLSL
  `buffer_reference` baseline does not carry (batch 07).
- Wave/subgroup ops (batch 06): a `// slang-profile: spirv_1_3` line opts the shader in;
  `WaveActiveSum(flag)` / `WaveIsFirstLane()` emit the same `OpGroupNonUniformIAdd` Reduce
  and `OpGroupNonUniformElect` as GLSL `subgroupAdd` / `subgroupElect`. GLSL `barrier()` is
  `GroupMemoryBarrierWithGroupSync()`; GLSL device-scope `memoryBarrier()` is
  `AllMemoryBarrier()` (both carry the following group sync where the GLSL paired them).
- Wave ballots (batch 07): `WaveActiveBallot(pred)` returns the 128-bit mask; count and
  exclusive rank come from `countbits` over the mask words below the lane (`vegetation_
  cull_common.slang` helpers). There is no slangc spelling for GLSL `subgroupInclusiveAdd`:
  the inclusive scan is the exact integer sum of `WaveReadLaneAt` over lower lanes plus own.
  `gl_SubgroupID` / `gl_NumSubgroups` are `lid / WaveGetLaneCount()` and the ceiling form.
  GLSL `inversesqrt` is `rsqrt` (same `OpFrsqrt`). `memoryBarrierBuffer()` is
  `DeviceMemoryBarrier()`; a device-scope acquire-release `atomicAdd` ports as
  `InterlockedAdd` between the same device barriers (slangc has no scoped spelling).
- A GLSL SSBO `{ uint culled; uint visible[]; }` ports as `RWStructuredBuffer<uint>` with
  word 0 = culled and `visible[i]` at word `1 + i` (batch 06): slangc rejects a
  trailing-runtime-array struct in a StructuredBuffer as non-addressable, and the word
  layout is byte-identical either way.
- Bake, variant build and artifact checks reject implicit or duplicate descriptors and check
  set-0 UBO/SSBO slots against `binding-slot-occupancy.json`. Slots are multiplexed per pass;
  a registered slot alone does not establish pipeline compatibility. Other sets retain their
  Vulkan identity. `repo_query.py binding --conflicts` includes Slang uses (nonzero sets use
  namespaces such as `vk_set1_ubo`); register consumers when adding engine resources.
- Bake and variant builds compare reflected structs named for existing `gpu_abi` C++/GLSL
  types against their authoritative headers: member names/types, offsets, array dimensions
  and strides, and matrix layout. Reuse those names for shared types; private renamed copies
  cannot be recognized. New shared types still need annotated C++ headers in `gpu_abi_gen.py`.
- Source hashes include the transitive local `import` and literal `#include` closure, with
  portable relative paths. Resolve modules relative to the importing file or entry file;
  dotted imports map to directories. Cycles are safe; unresolved imports fail. Conditional
  imports are tracked conservatively, even in inactive branches. CMake conservatively
  depends on shader modules/includes and ABI headers, so edits cause a fresh bake.

## Limits (not supported yet)
- Stages: vert, frag, comp only. No geometry/tess/mesh/ray.
- CMake and the directory compile gate use `main`; named entries/variants use the pilot
  builder. No macro-expanded includes, external module search paths or precompiled modules.
- Adding a shader still requires a consuming engine pipeline with the matching descriptor
  layout; this tooling does not create pipelines or migrate existing GLSL.

Tests: `py -3 -B -m pytest scripts/tests/test_slang_build.py --capture=sys -p no:tmpdir -p no:cacheprovider -q`.

## First engine Slang shaders: the native compute producers (step 3.4P)
`shaders/vulkan/terrain_lighting.comp.slang`, `water_cull_pack.comp.slang`, `water_draw_args.comp.slang` are consumed by
`GameOS/gameos/vk_native_producers.cpp` (pipelines through `vk_compute_pipeline.h`, RAII on `vk_owned.h`). Notes from writing them:
- CMake bakes `*.comp.slang` with no pilot entry; `pilots.json` is only for the runtime-variant GLSL builder.
- Set-0 UBO/SSBO slots must already exist in `binding-slot-occupancy.json` (the bake rejects an unregistered slot, e.g. UBO 4). The three shaders
  reuse registered slots (UBO 2/3, SSBO 0-4) instead of registering new ones; a shader needing a new slot must regenerate the occupancy file.
- The ABI check only covers structs named like existing `gpu_abi` types; the producer structs (`WaterRecipe`, `WaterThinRecord`, `LightingParams`)
  have no `gpu_abi` entry, so their C++ mirrors are guarded by `static_assert(sizeof)` and the startup self-test / parity frames, not by the bake.
- A matrix uniform is passed as four `float4` columns (the raw 16 floats of the GL `GL_FALSE` upload) and multiplied by hand; this avoids any
  row/column-major question between Slang's `mul` and the engine's matrices.
- `uint`/`int` uniforms are fine in a `ConstantBuffer` (the GL `uniform uint` crash does not exist here); pack them as `int4` to keep std140 trivial.
