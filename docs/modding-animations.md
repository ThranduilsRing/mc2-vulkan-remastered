<!-- doc-status: current | reviewed:2026-12-08 -->
# Replace a mech animation

A mod can replace any animation clip of a mech, such as its walk, run, idle or hit reactions, without rebuilding the engine. You either drop a clip in under the stock file name, or point one gesture of one mech at your own clip with an `anims.json` entry. New clips can come from Blender through glTF and `tools/mech_import/gltf_to_agl.py`.

TODO(screenshot): a stock Mad Cat walking next to the same mech with a replaced `Walk` clip, low camera angle, both mid-stride.

## Requirements

| Need | Version and notes |
|---|---|
| The game | Release 0.1.3 or newer, with the `modkit` folder |
| Python | 3.14 or newer, standard library only, for `gltf_to_agl.py` |
| Blender | 5.1, only if you author a new clip; export it as glTF binary (`.glb`) |
| Where commands run | The `modkit` folder; the game's mods are in `..\mods\` |

## Concepts

- **Per-node clip.** A mech animation is a list of keyframes per mesh node: one rotation per frame, and a position per frame on the root. It is not a skinned skeleton and not a vertex morph. The clip binds to nodes by name (`_TG_Animation`, `mclib/msl.cpp`).
- **`.ase` and `.agl`.** `.ase` is the 3ds Max ASCII export the original clips came from. `.agl` is the binary form, version `0xBADDECAF`. `gltf_to_agl.py` writes `.agl`.
- **Gesture.** Each mech has 25 gestures. Each one loads the clip `<base><suffix>`, where the suffix comes from `MechAnimationNames` in `mclib/mech3d.h`. A missing clip is not an error: the mech holds still for that gesture and moves on.
- **Gesture block.** The mech's `.ini` has a `[Gestures<N>]` block per gesture with speeds, a start frame and the foot-down frames. The blocks are indexed by frame, so a replacement clip must keep the stock frame count.
- **Mod overlay.** Files under `mods/<id>/data/` replace the game's files of the same path when the mod is mounted. See [modding-guide.md](modding-guide.md).

## Walkthrough

### 1. Find the clip name

The clip name is the mech's base name plus the gesture suffix:

| Gesture | Suffix | Example file |
|---|---|---|
| Stand | *(empty)* | `madcat.ase` |
| Stand to park | `StandToPark` | `madcatStandToPark.ase` |
| Park to stand | `ParkToStand` | `madcatParkToStand.ase` |
| Stand to walk | `STtoWK` | `madcatSTtoWK.ase` |
| Walk; reverse plays it backwards | `Walk` | `madcatWalk.ase` |
| Walk to run | `WKtoRN` | `madcatWKtoRN.ase` |
| Run | `Run` | `madcatRun.ase` |
| Run to walk | `RNToWK` | `madcatRNToWK.ase` |
| Stand to reverse | `WKtoST` | `madcatWKtoST.ase` |
| Limp left / right | `LimpLeft` / `LimpRight` | `madcatLimpLeft.ase` |
| Idle fidget | `Idle` | `madcatIdle.ase` |
| Fall backward / forward | `FallBackward` / `FallForward` | `madcatFallForward.ase` |
| Hit front / back / left / right | `HitFront` / `HitBack` / `HitLeft` / `HitRight` | `madcatHitFront.ase` |
| Jump | `Jump` | `madcatJump.ase` |
| Get up from back / front | `GetupBack` / `GetupFront` | `madcatGetupBack.ase` |
| Destroyed, backward / forward | `FallBackwardDam` / `FallForwardDam` | `madcatFallForwardDam.ase` |

The base is the mech's `.ini` file name in `data/tgl/`. An imported chassis with `[Import] Source` and `AnimHost = "<mech>"` takes its clips from the host mech's names instead (`mclib/mech3d_type.cpp`); see [howto/add-a-mech.md](howto/add-a-mech.md).

### 2. Make the clip

Copy a clip from a mech of the same chassis family (the node names must match), or export one from glTF. The exporter's own help, from `tools/mech_import/gltf_to_agl.py`:

```
py -3 tools/mech_import/gltf_to_agl.py walk.glb howto_boxwalkerWalk.agl [--animation Walk] [--fps 30] [--frames 31]

Rules the file must follow (checked, with a message, before anything is written):
  * the animation targets nodes by name; rotation channels become the per-frame rotation, a translation channel on
    a node becomes its per-frame position (stock clips only position the root)
  * interpolation LINEAR or STEP (CUBICSPLINE is refused); scale channels are ignored with a warning
  * the rest pose of the rig (node rotations in the glb) is identity, as stock rigs are: a clip rotation REPLACES
    the rest rotation, it is not added to it
  * --frames must equal the frame count of the stock clip the mech's `Gestures` block in the .ini names, because
    the gesture table is frame-indexed; the default is the clip length at --fps (30)
```

On success it prints `[GLTF_TO_AGL] wrote <out>: <N> node tracks, <F> frames at 30 fps`.

### 3. Put the clip in the mod

**By name.** Name the file after the stock clip and put it under `data/tgl/`. This replaces that gesture for every mech that uses the name:

```
mods/my-anims/mod.json
mods/my-anims/data/tgl/madcatWalk.agl
```

**By `anims.json`.** To change one gesture of one mech, and keep your own file name, add a manifest. The engine reads this one from the active mod only. Every field is required; `type` must be `anim` and `fallback` must be `stock` (`mclib/anim_override_registry.cpp`):

```json
{
  "overrides": [
    {
      "type": "anim",
      "replaces": "mech:madcat",
      "gesture": "Walk",
      "source": "my_strut.ase",
      "fallback": "stock"
    }
  ]
}
```

Save it as `mods/my-anims/data/anim_overrides/anims.json`, with `my_strut.ase` beside it. `replaces` is `mech:<base>` and `gesture` is a suffix from the table, both case-insensitive. `source` is a relative `.ase` or `.agl` name, with no drive and no `..`.

With an `.agl` source, ship it twice: beside the manifest (`data/anim_overrides/my_strut.agl`), where the engine checks that the clip exists, and as `data/tgl/my_strut.agl`, where the loader reads binary clips. Read in code (`mclib/mech3d_type.cpp`, `mclib/msl_anim.cpp`); not run.

### 4. Make the mod active

A minimal `mod.json`:

```json
{ "schema": "mc2-mod/1", "id": "my-anims", "name": "My animations", "version": "1.0.0", "dependencies": [] }
```

A clip swapped by name loads whenever the mod is mounted, as the active mod or as an add-on. An `anims.json` is read from the active mod only: the one named by `ActiveMod` in `options.cfg`, or by `MC2_ACTIVE_MOD=my-anims` set before starting `mc2.exe` (read in code). How mods are mounted is in [howto/package-a-mod.md](howto/package-a-mod.md). To undo the change, remove the file or switch the mod off.

## How it works

For each gesture, `mclib/mech3d_type.cpp` asks the `anims.json` registry for a remap, keyed by the mech's `.ini` name and the suffix. With a remap it loads `<manifest folder>/<source>`; without one it loads `data/tgl/<base><suffix>`. It loads only if an `.ase` or `.agl` of that name exists.

`TG_AnimateShape::LoadTGMultiShapeAnimationFromASE` (`mclib/msl_anim.cpp`) then picks the file:

```cpp
	FullPathFileName binaryFileName;
	binaryFileName.init(tglPath,name,".agl");

	if( !forceMakeBinary )
	{
		if (fileExists(binaryFileName) && !fileExists(fileName))
		{
			File binFile;

			long result = binFile.open(binaryFileName);
```

- If the `.ase` exists, it is parsed every time, and a binary copy is written to `data/tgl/<name>.agl`.
- The `.agl` is loaded only when there is no `.ase` and the version is `0xBADDECAF`.
- The binary is always looked for in `data/tgl/`, which is why an `.agl`-only remap needs the second copy.

The registry reads the game's `data/anim_overrides/anims.json`, then merges `mods/<active mod>/data/anim_overrides/anims.json`; a mod entry wins over a base entry with the same mech and gesture. It prints to stderr:

| Line | Meaning |
|---|---|
| `[ANIMOVERRIDE] base registry: N override(s)` | the game's own manifest had entries |
| `[ANIMOVERRIDE] mod '<id>': N override(s) merged (total N)` | your manifest was read |
| `[ANIMOVERRIDE] dropped '<mech>/<gesture>': <why>` | an entry was skipped, for example `type!=anim`, `fallback!=stock`, `unsafe/non-.ase/.agl source path` or `duplicate key (first entry wins)` |
| `[ANIMOVERRIDE] parse error in <file>: ...` | the manifest is not valid JSON |

A bad entry is skipped and the rest still load; nothing here stops a mission from starting.

## Check it worked

1. From the game folder, with your mod active, start the game with logging on:

   ```
   set MC2_LOG=1
   mc2.exe >stderr.log 2>&1
   ```

2. With `anims.json`, look in `stderr.log` for `[ANIMOVERRIDE] mod 'my-anims': 1 override(s) merged (total 1)` and no `dropped` line.
3. Start a mission with the mech, make it perform the gesture, and watch it from a low camera angle. A swap by name prints no log line, so the motion itself is the check.

## Best practices

**Do**
- Keep the stock frame count, and keep the foot-down frames where the `[Gestures<N>]` block expects them. Footprints are placed on those frames (`mclib/mech3d_geometry.cpp`).
- Check node names against the target mech before you export. `tools/mech_import/tgl_nodes.py` lists them.
- Prefer `anims.json` when you change one mech, so other mechs that share a name or an `AnimHost` keep their clips.

**Don't**
- Don't ship an `.agl` where the game or another mod has an `.ase` of the same name: the `.ase` wins.
- Don't use an absolute path or `..` in `source`; the entry is dropped.
- Don't expect a scale channel to do anything; scale is ignored.

**Debugging**
- The mech freezes on one gesture: the clip was not found, or its nodes do not match. Check the file name, the folder, and for `.agl` both copies.
- The `anims.json` line is missing: the mod is not the active one, or `MC2_LOG` is not set.
- Footprints land in the wrong place or the gesture chain stutters: the frame count or the foot-down frames do not match the gesture block.

## Limits

- A rigid imported chassis (`[Import] Source=<glb>`) takes its geometry from the glb, not its animations. Its clips come from `.ase`/`.agl` files, so convert them with `gltf_to_agl.py`. The skinned import path in `mclib/assimp_importer.cpp` plays the clips stored in its own glb; this page does not cover it.
- A new skeleton needs its own `[Gestures<N>]` blocks in the `.ini`, written by hand.
- `anims.json` remaps whole clips per gesture. It cannot blend clips, retarget a clip to different node names, or add gestures.

## Verification

- Offline at release 0.1.3 code: the chassis builder tests (source repository only) pass (13 tests), which covers `gltf_to_agl.py` through the add-a-mech chassis builder. The exporter help is quoted from the script.
- Read in code only: the load order, the `.ase`/`.agl` rule, the `data/tgl/` binary lookup, the manifest fields and the log lines.
- Not run for this page: a clip swap in game, by name or by `anims.json`.

## Related

- [howto/add-a-mech.md](howto/add-a-mech.md): build a chassis on a borrowed skeleton, with its own walk clip.
- [modding-guide.md](modding-guide.md): the mod folder, `mod.json` and the overlay.
- [modding-effects.md](modding-effects.md): weapon and explosion effects, which are separate from the animations.
- [gosfx-modder-dropin-path.md](gosfx-modder-dropin-path.md): which effect a weapon plays.
