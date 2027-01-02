# Validation census: every message of every layer setting, by id

sync_errors: 0

Date 2027-01-01, commit 61ef55b30d (built on this PC), AMD Radeon RX 7900 XTX, VK_LAYER_KHRONOS_validation spec 1.4.350 impl 1. The census is read-only
with respect to engine code: every fault below is a follow-up, none was fixed here.

## How it was counted

Presets the switch MC2_VULKAN_VALIDATION offers (`resolveValidationPreset`, GameOS/gameos/vulkan_context.cpp:374-418): `0`/`off`; `1`/`core`/empty (core layer
only); `sync` (core + VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION, plus layer settings validate_sync and syncval_message_extra_properties);
`gpu-assisted`; `best-practices` (feature + validate_best_practices + the AMD set through VK_LAYER_ENABLES, duplicate limit 100000); `debug-printf`; anything
else falls back to `core`. Every preset sets `duplicate_message_limit` 200 except best-practices, so **counts of 200 are lower bounds** (cap-limited). All three
wanted arms are reachable by the switch.

The merge gate's preset is `sync` (scripts/merge_gate.py:1107, :1109: tier1 and tier1-full). Its fixture is the tier1 smoke on mc2_01 and mc2_10 from the 0.4
deploy; these runs used the same preset on mc2_03, patch and vegetation, not on that fixture, so nothing here is called a merge-gate regression.

Canary: every run logged `id=canary_fired text="VUID-VkBufferCreateInfo-size-00912"` and `layer_enabled` (preset, layer 1.4.350, settings and dup_limit as
tabled). Canary events are not in any count below. `validation_errors=0` at device creation in all nine runs.

Runs: sync and best-practices arms: toy `mc2_toy_scene --scene patch|vegetation --frames 600 --headless --res 1920x1080` and `scripts/run_smoke.py
--mission mc2_03 --duration 30` with MC2_WIDTH=1920 MC2_HEIGHT=1080, both with MC2_OPTIONS_OVERRIDE=vsync=0 (logs show extent=1920x1080,
present_mode=IMMEDIATE). run_smoke caps a run at 30 s, not 90 s; the game loads 28-37 s, so about 1482 (sync) and 262 (best-practices) frames. The
gpu-assisted arms are extra to the order and were run first, before the 1080p/VSync-off setting was found: toy 1280x720 and mc2_03 854x480, present mode
FIFO_LATEST_READY (the message ids do not depend on it; counts of the per-frame ids do). Nine starts in the tables, six more at 1080p; every one has the
canary line. Raw logs: E:/mc2-live/proofs/2543-validation-census (the 1080p logs are the `-1080p` files). The AMD-checks teardown witness line was not in
the logs; the AMD id `BestPractices-AMD-ClearAttachment-ClearImage-color` (604 in the toy, 456 in mc2_03) fired, which is what the witness looks for.

## Errors

| scene | preset | id | count | first object / pass | meaning |
| --- | --- | --- | --- | --- | --- |
| patch | gpu-assisted | SharedMemoryDataRace-RaceOnStore | >=200 (cap) | VKIsl.Water.WaveField.Rows, `gSpec` | GPU-AV reports a shared-memory store racing a load in local invocation 64 |
| vegetation | gpu-assisted | SharedMemoryDataRace-RaceOnStore | >=200 (cap) | VKIsl.Props.Cull, `sScan` | the same class in the prop-cull prefix scan |
| mc2_03 | gpu-assisted | SharedMemoryDataRace-RaceOnStore | >=200 (cap) | VKIsl.Water.WaveField.Rows, `gSpec` | as patch; smoke graded the run red (vk_validation_error) |

Zero errors with `sync` on patch, vegetation and mc2_03, and zero with best-practices on all three.

## Tables (warnings; counts per run, cap-limited ones marked >=)

"per frame" = repeats every frame or every dispatch (count grows with run length).

### sync (patch / vegetation / mc2_03)

| id | sev | patch | veg | mc2_03 | first object / pass | meaning |
| --- | --- | --- | --- | --- | --- | --- |
| Loader_Message | warning | 6 | 6 | 6 | instance | third-party GalaxyOverlayVkLayer name breaks loader naming policy (not ours) |
| WARNING-Shader-OutputNotConsumed | warning | 40 | 40 | 46 | vkCreateGraphicsPipelines | a vertex attribute at location 3 is not read by the vertex shader (pipeline creation, once per pipeline) |
| Undefined-Value-ShaderOutputNotConsumed-DynamicRendering | warning | 0 | 0 | >=200 (per frame) | VKIsl.Water.Reflection | the water-reflection fragment shader writes `GBuffer1` (location 1) but the rendering info has no attachment for it |

### gpu-assisted (patch / vegetation / mc2_03)

| id | sev | patch | veg | mc2_03 | first object / pass | meaning |
| --- | --- | --- | --- | --- | --- | --- |
| Loader_Message | warning | 6 | 6 | 6 | instance | as above |
| VALIDATION-SETTINGS | warning | 2 | 2 | 2 | vkCreateInstance | GPU-AV plus core checks is slow; expected, the preset adds to core |
| WARNING-GPU-Assisted-Validation | warning | 3 | 3 | 3 | vkGetPhysicalDeviceProperties2 | layer-internal: it reserves 160 bytes of descriptor-heap range |
| WARNING-Setting-Limit-Adjusted | warning | 2 | 2 | 2 | vkCreateDevice | the layer forces features on (fragment/vertex stores and atomics, memory model) |
| WARNING-Shader-OutputNotConsumed | warning | 40 | 40 | 46 | vkCreateGraphicsPipelines | as above |
| Undefined-Value-ShaderOutputNotConsumed-DynamicRendering | warning | 0 | 0 | >=200 (per frame) | VKIsl.Water.Reflection | as above |
| SharedMemoryDataRace-RaceOnStore | error | >=200 (per dispatch) | >=200 (per dispatch) | >=200 (per dispatch) | see Errors | see Errors |

### best-practices (patch / vegetation / mc2_03; exact counts, limit 100000)

| id | patch | veg | mc2_03 | first object / pass | meaning |
| --- | --- | --- | --- | --- | --- |
| Loader_Message | 6 | 6 | 6 | instance | as above |
| VALIDATION-SETTINGS | 2 | 2 | 2 | vkCreateInstance | the engine's VK_LAYER_ENABLES (AMD set) is the deprecated way; mixing with the new settings lets the old win |
| BestPractices-vkBindBufferMemory-small-dedicated-allocation | 7 | 7 | 61 | vkBindBufferMemory | small buffers got their own memory block |
| BestPractices-vkBindImageMemory-small-dedicated-allocation | 0 | 0 | 3 | vkBindImageMemory | the same for images |
| BestPractices-AMD-CreatePipelinesLayout-KeepLayoutSmall | 100 | 101 | 106 | vkCreatePipelineLayout | pipeline layouts larger than AMD's preferred root size (creation time) |
| WARNING-Shader-OutputNotConsumed | 40 | 40 | 46 | vkCreateGraphicsPipelines | as above |
| BestPractices-SyncObjects-HighNumberOfFences | 2 | 2 | 2 | vkCreateFence | four fences, layer prefers three |
| BestPractices-AMD-vkImage-DontUseStorageRenderTargets | 3 | 3 | 5 | vkCreateImage | render targets that also carry STORAGE usage |
| BestPractices-AMD-vkImage-DontUseMutableRenderTargets | 2 | 2 | 2 | vkCreateImage | render targets with MUTABLE_FORMAT |
| BestPractices-AMD-LocalWorkgroup-Multiple64 | 2 | 2 | 2 | vkCreateComputePipelines | a 1x1x1 compute workgroup |
| BestPractices-SpirvDeprecated_WorkgroupSize | 4 | 4 | 8 | vkCreateComputePipelines | old WorkgroupSize built-in |
| BestPractices-AMD-ClearAttachment-ClearImage-color | 604 | 604 | 456 | vkCmdClearColorImage | clears through vkCmdClearColorImage (per frame) |
| BestPractices-AMD-ClearAttachment-ClearImage-depth-stencil | 2 | 2 | 2 | vkCmdClearDepthStencilImage | the same for depth |
| BestPractices-AMD-UpdateDescriptors-AvoidCopyingDescriptors | 1807 | 1807 | 1437 | vkUpdateDescriptorSets | descriptor copies (per frame) |
| BestPractices-Pipeline-SortAndBind | 600 (water.pipe, VKIsl.Water) | 600 | 866 (present.compositeLean) | vkCmdBindPipeline | a pipeline bound twice in a frame (per frame) |
| BestPractices-PushConstants | 528 | 528 | 54 | VKIsl.Terrain.DepthPrepass | pipeline range is 16 bytes, 8 are pushed (per frame) |
| BestPractices-PipelineBarrier-readToReadBarrier | 2 | 2 | 62 | vkCmdPipelineBarrier | read-to-read barrier |
| BestPractices-ImageMemoryBarrier-TransitionUndefinedToReadOnly | 2 | 2 | 2 | water.wavePackets | UNDEFINED to read-only layout transition |
| BestPractices-ImageBarrierAccessLayout | 0 | 0 | 1072 (per frame) | shared.scene.normal | MEMORY_READ/WRITE access mask on a colour-attachment layout |
| BestPractices-AMD-vkImage-AvoidGeneral | 0 | 0 | 2 | shadow.bake.tileLevels, VKIsl.Shadow.BakeDirty | GENERAL layout on an image without STORAGE usage |
| BestPractices-Error-Result | 0 | 0 | 36 | vkAllocateMemory | returned VK_ERROR_OUT_OF_DEVICE_MEMORY (mc2_03 only; the run had 262 frames at 9 fps under this preset) |
| Undefined-Value-ShaderOutputNotConsumed-DynamicRendering | 0 | 0 | 634 (per frame) | VKIsl.Water.Reflection | as above |


## The three lists

Real faults (fix through a follow-up order; none is one line with no picture effect, so none was fixed here):
- Undefined-Value-ShaderOutputNotConsumed-DynamicRendering: the water-reflection pass (`VKIsl.Water.Reflection`) draws a fragment shader that writes GBuffer1
  into a rendering with no matching colour attachment; `sync` shows it per frame on mc2_03, so the merge gate's tier1 row sees it as a warning. Fix: the
  pipeline's colour-attachment formats or the shader output; a picture effect is possible. 1-2 h.
- BestPractices-Error-Result (vkAllocateMemory returned VK_ERROR_OUT_OF_DEVICE_MEMORY 36 times in mc2_03 at 1080p under best-practices, once at 854x480; the preset raises memory use): whether
  those allocations are handled needs a read of the callers. 1-2 h.

Accepted by reason:
- Loader_Message: third-party overlay layer on this machine.
- VALIDATION-SETTINGS (both): a consequence of the preset (GPU-AV plus core; AMD set through the environment).
- WARNING-GPU-Assisted-Validation, WARNING-Setting-Limit-Adjusted: the layer's own notes about itself.
- WARNING-Shader-OutputNotConsumed: unused vertex attribute 3 at pipeline creation; harmless, a shared vertex layout.
- All BestPractices-* AMD and generic performance advice (ClearImage, descriptor copies, SortAndBind, PushConstants, small dedicated allocations,
  KeepLayoutSmall, fences, storage/mutable render targets, Multiple64, SpirvDeprecated_WorkgroupSize, readToReadBarrier, TransitionUndefinedToReadOnly,
  ImageBarrierAccessLayout, AvoidGeneral): performance hints, not faults by this order's rule; each needs its own perf order.

Not understood:
- SharedMemoryDataRace-RaceOnStore, shaders/vulkan/water_wave_fft.comp.slang (`gSpec`, line 21) and shaders/vulkan/color_prop_cull.comp.slang
  (`sScan`, lines 36-60). The prefix scan reads, syncs, writes, syncs (lines 47-58) and looks correctly barriered; the layer could not show shader source.
  This may be a GPU-AV false positive or a missing barrier between the last write and the next loop's `sScan[lid] = flag`. Needs a run with shader debug
  info. 2-3 h. It runs only under gpu-assisted, so the merge gate's `sync` rows do not see it.

## Other platforms

Linux and Mac were not run. The same toy command applies with the platform's own binary, for example
`MC2_VULKAN_VALIDATION=best-practices ./mc2_toy_scene --scene patch --frames 600 --headless`, and
`MC2_VULKAN_VALIDATION=sync py -3 scripts/run_smoke.py --mission mc2_03 --duration 30 --exe <exe>`.
