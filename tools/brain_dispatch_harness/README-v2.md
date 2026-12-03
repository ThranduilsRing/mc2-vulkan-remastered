<!-- doc-status: current | reviewed:2026-12-03 -->
# brain_dispatch_harness V2

**BRAIN-DISPATCH-HARNESS-V2** — extends the v1 offline harness to exercise `executeSpecialBody_Apply` + `commitBrainIntents` against a fake `TacOrderSink`, proving the effect-order contract for all 6 effect verbs offline.

The `MC2_BRAIN_*` feature gates are retired (`Gates/retired_names.json`). The harness runs one pass under the TechBrain policy (`g_policy` in `dispatch_wrapper.cpp`), where the intent queue and commit are always on; the old gate-OFF inline-commit pass no longer exists. Read the 'gate-OFF' / 'gate-ON' / 'A/B' wording below as the historical design of the verb checks, not as runtime switches.

## What is now proven offline

| Claim | How proven |
|---|---|
| gate-OFF: each effect verb calls `setGeneralTacOrder` directly, correct code | `RecordingMechWarrior::setGeneralTacOrder` records into `TacOrderSink`; asserted per-verb |
| gate-ON: same orders reach `setGeneralTacOrder` via `emitBrainIntent` → `commitBrainIntents` | `getBrainRuntime()` returns real `MechBrainRuntime`; `commitBrainIntents` drains intent buffer → same sink |
| A/B identity: gate-OFF order == gate-ON committed order for all 6 verbs | same `apply_expectation` assertions pass in both gate states |
| ATTACK guards: bad-WID / self / friendly → NO order | `ConfigurableGameObjectManager` drives the three guard scenarios |
| ATTACK valid enemy → ATTACK_OBJECT(targetWID) issued once | Enemy object added to fake table with different team pointer |
| NaN-coord MOVETO → no order issued | NaN fixture + `expected_count=0` assertion |
| Once-guard: single effect verb produces exactly 1 order per Apply+Commit run | `expected_count=1` on `once-guard-powerdown` fixture |

## What still needs smoke (real mc2.exe)

- Engine survival: `Mover::handleTacticalOrder` receiving the orders from real warrior
- `ObjectManager` live lookup (real WIDs, real team assignments)
- Per-mission `dispatchEffectApplied` / `ejectEffectApplied` flags on `MechBrainRuntime` (`code/mech_brain_runtime.h`, set by the engine's warrior brain code: once-guards, not in dispatch.cpp)
- Chained-body effects (CALL-CHAIN-1B, not yet implemented)

## Stub surface (symbols + count)

**7 stub files** (6 v1 + 1 new, in `stubs/`):

| Stub file | Symbols provided | Purpose |
|---|---|---|
| `stubs/objmgr_stub.cpp` | `ObjectManager` (global `GameObjectManagerPtr`) | V1: returns nullptr for all lookups |
| `stubs/tacorder_stub.cpp` | `TacticalOrder::operator new/delete` | Custom allocator stubs |
| `stubs/inifile_stub.cpp` | `FitIniFile::open`, `seekBlock`, `readIdString` | Legacy FIT parser stubs |
| `stubs/brain_tick_stub.cpp` | `getBrainTickIndex()`, `getBrainTimeMs()`, `harnessSetBrainTimeMs()` | Tick index returns 0 (`emitBrainIntent` stamp); settable brain time for WAIT deadline tests |
| `stubs/tac_order_sink.cpp` (+ `tac_order_sink.h`) | `g_activeSink` (global `TacOrderSink*`) | **V2 new**: recording warrior writes here |
| `stubs/recording_warrior.h` | `RecordingMechWarrior` class | **V2 new**: records orders + returns real `MechBrainRuntime` |
| `stubs/configurable_objmgr.h` | `ConfigurableGameObjectManager`, `FakeGameObject` | **V2 new**: fake object table for ATTACK guard tests |

Header stubs (shadow engine headers, no `.cpp` required):
- `warrior.h` — `MechWarrior` base (virtual `setGeneralTacOrder`, `getTeam`, `getWatchID`, `getBrainRuntime`)
- `objmgr.h` — `GameObjectManager` base + `ObjectManager` extern
- `tacordr.h` — full `TacticalOrder` + enums
- `gameobj.h` — `GameObject` + `Team` + `GameObjectPtr`
- `inifile.h` — `FitIniFile` stub
- `dstd.h`, `platform_str.h`, `stuff_vector3d.h`, `contact.h`, `dcontact.h`, `mover.h` — engine primitive stubs (all under `stubs/include/`)

## Running

### Build (harness only, no mc2.exe relink):

```powershell
cmake -S tools/brain_dispatch_harness -B build64-brain-harness `
    -G "Visual Studio 17 2022" -A x64 `
    -DREPO_ROOT="<repo-checkout>"
cmake --build build64-brain-harness --config RelWithDebInfo
```

`REPO_ROOT` is required (absolute path of the worktree whose `code/` sources are linked).

### Parse / bodyHasX / TraceOnly checks (default mode):

```powershell
.\build64-brain-harness\RelWithDebInfo\brain_dispatch_harness.exe `
    --manifest tests/fixtures/brain_runtime/manifest.json `
    --fixture-dir tests/fixtures/brain_runtime
```

### Apply + commit order assertions (`--apply-mode`):

```powershell
py -3 scripts/run_brain_apply_ab.py        # runs the harness exe with --apply-mode
# or directly:
.\build64-brain-harness\RelWithDebInfo\brain_dispatch_harness.exe `
    --manifest tests/fixtures/brain_runtime/manifest.json `
    --fixture-dir tests/fixtures/brain_runtime --apply-mode
```

`run_brain_apply_ab.py` takes `--harness-exe`, `--manifest-path` and `--fixture-dir` overrides.
Other harness flags: `--json`, `--fitwriter-selftest`.

## Apply expectation schema (manifest.json)

```json
"apply_expectation": {
  "expected_order_code": "TACTICAL_ORDER_GUARD",   // or "NONE"
  "expected_count": 1,                             // 0 = guard fires, 1+ = order(s) issued
  "expected_target_wid": 77,                       // ATTACK_OBJECT only
  "expected_waypoint": [100.0, 200.0, 0.0],        // MOVETO_POINT only
  "attack_role": "enemy",                          // "enemy"|"self"|"friendly"|"absent"
  "attack_fake_obj_wid": 77                        // WID of fake obj to insert in table
}
```

Fixtures without `apply_expectation` skip apply assertions (v1 checks only).
