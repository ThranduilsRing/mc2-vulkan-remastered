# Box exit, part 1: sanitizers and sync validation on the owner PC

The vast.ai box rows `unit-san` and `syncval:imgui|resize|canary` run locally. No box, no sudo, no system installs.
MW5/BT data never leaves the PC. Cooks and nvprof are box-exit-2 and stay box-only.

| Row | One command (repo root) | Pass means | Planted-fault proof |
|---|---|---|---|
| unit-san (ASan+UBSan) | `py -3 tools/unit_san.py asan-ubsan` | doctest tier rc 0, 0 `runtime error` / `ERROR: AddressSanitizer` | `py -3 tools/unit_san.py --self-test` |
| unit-san (TSan) | `py -3 tools/unit_san.py tsan` | rc 0, 0 `WARNING: ThreadSanitizer` | same `--self-test` (data_race) |
| syncval:imgui | `py -3 tools/local_syncval.py imgui --install <install> --waive-2070-baseline` | layer live, F opens the ImGui demo (window grab changes), 0 non-waived validation errors, 0 SYNC-HAZARD | canary below |
| syncval:resize | `py -3 tools/local_syncval.py resize --install <install> --waive-2070-baseline` | client resized 1100x700 then 1500x900, readback TGA size equals measured client size, 0 non-waived errors | `local_canary.py` runs it with `--planted` |
| syncval:canary | `py -3 tools/local_canary.py --install <install>` | with the producer-handoff barrier patched out, the layer reports SYNC-HAZARD (PASS), then `resize --planted` grades FAIL and says DETECTED, tree is reset and the clean exe rebuilt and redeployed | built in |

All of them are also reachable as `py -3 tools/pc_run.py <row>` (`unit-san`, `unit-san:tsan`, `syncval:imgui`, `syncval:resize`, `syncval:canary`).

## unit_san (WSL Ubuntu)
- Needs WSL distro `Ubuntu-24.04` with clang-20, lld, libc++-20, cmake, ninja and the sanitizer runtimes (already installed).
- Everything else lives under `~/mc2-san` (user space only): `tools` (micromamba env with zip/unzip/autotools/bison/flex/python for the vcpkg SDL3 build),
  `src` (checksum rsync of `git archive HEAD`, or of `git stash create` for a dirty tree), `b-<mode>` build trees, `overlay/sdl3`.
- SDL3 comes from the repo's pinned vcpkg (`scripts/provision_deps.py`); on Ubuntu it needs `-DSDL_X11_XTEST=OFF`, which the tool applies by an overlay port
  (`VCPKG_OVERLAY_PORTS=~/mc2-san/overlay`, made automatically from the pinned port). First provisioning takes about 5 min of configure plus the SDL build; later runs are incremental.
- The test list excludes `tests/unit/box_exclude.txt` (LP64 and data-dependent cases), same as the box row.
- `--self-test` compiles one deliberate fault at a time (`tests/unit/test_san_fault.cpp`, CMake `MC2_SAN_FAULT=heap_uaf|signed_overflow|data_race`) and requires the matching sanitizer to report it, then requires a clean build to report nothing.
- This is the doctest tier only. The whole-game `MC2_TSAN` Linux build (CMakeLists.txt) is not part of this lane and stays box-only until box-exit-2.
- Real TSan findings are reported, never suppressed.

## syncval on Windows
- `local_syncval.py` launches `mc2.exe` through `smoke_lib.nofocus.spawn` (host game lease, offscreen window, no focus) on the RTX 2070 with `MC2_VULKAN_VALIDATION=sync`. Run `whose_mc2.py` first; exit 3 means stop.
- imgui evidence is a composited `PrintWindow` grab of the offscreen window (the engine readback is taken before the overlay and cannot show it); the F key is injected with `MC2_UI_SCRIPT`.
- resize evidence is `GetClientRect` against the TGA header size, two steps.
- Findings present on main (6e89071d4) on the 2070 with VVL 1.4.350 are real engine issues, not harness faults. `--waive-2070-baseline` waives them by name and prints how many lines were waived; anything else is red:

| VUID | Arm | Count seen | Meaning |
|---|---|---|---|
| VUID-vkCmdDispatch-imageLayout-00344 | imgui, resize | ~200 | shadow.bake.maskTop sampled as SHADER_READ_ONLY while TRANSFER_DST |
| VUID-VkShaderModuleCreateInfo-pCode-08740 | imgui, resize | 3 | ImageGatherExtended used, shaderImageGatherExtended not enabled |
| VUID-VkDeviceAddress-size-11364 | resize | ~200 | device address range too small |
| VUID-vkCmdDraw-None-09600 | resize | 2 | resize-triggered image layout mismatch |

  Drop the flag once these are fixed; `tests/syncval/known_vuids.json` stays empty on purpose.
- Install: `py -3 scripts/make-isolated-deploy.py --from G:/mc2-installs/_lean-seed --to G:/mc2-installs/<name> --allow-new-target`, then `py -3 scripts/deploy_payload.py <install> --ninja --allow-new-target --skip-kit` (commit first).

## Status at hand-back (2026-12-10)
- Planted faults: heap_uaf, signed_overflow (asan-ubsan) and data_race (tsan) are all DETECTED; syncval canary DETECTED.
- Clean asan-ubsan: 0 sanitizer findings with the suppressions in `tests/unit/ubsan.supp` (legacy MLR function-pointer type mismatch; vendored enet/zstd). The last full clean run predates the `job_system_harness/fatal_if_aborts_and_traces` exclusion (it crashed the parent with 0 findings); re-run to confirm rc 0.
- Clean tsan: RED, real. 20 reports in `tests/unit/test_deferred_destroy.cpp` "concurrent retire and collect obey Render ownership transfers" (`vk_deferred_destroy.h`, `vk_completion_tracker.h`): the ownership handoff between two threads is a `std::barrier`; either libc++'s barrier is not modelled by TSan (false positive) or the handoff is unsynchronized. Not suppressed; needs a human call.
