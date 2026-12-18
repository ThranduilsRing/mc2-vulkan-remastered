<!-- doc-status: current | reviewed:2026-12-18 -->
# Place a VTOL and a dropship in a mission

This sample makes a new mission, "Rotor Ridge", as an edited copy of the stock first mission `mc2_01`. Its second and third player mechs become a VTOL (`VTOL2`) and a dropship (`Leopard`), placed as ordinary mission parts, and a patrol brain of their own sends both on a 400 unit leg. No engine change and no test command is involved: the mission data alone places the units and moves them.

![A Leopard dropship and a VTOL2 in flight over Rotor Ridge, each with its own shadow](images/non-mech-units.jpg)

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2 Vulkan Remaster with the `compat-core` pack installed (see Limits) |
| Python | 3.14 or newer (`py -3 --version`) |
| Scripts | `docs/howto/examples/non-mech-units/make_nonmech_mission.py` and `docs/howto/examples/add-a-mission/extract_stock.py`, in the `modkit` folder |
| Where to run | A Command Prompt in the `modkit` folder. `..` is then the game folder |

## Concepts

- **Non-mech units are mech rows.** In the pack's `data/art/Buildings.csv` a VTOL, a dropship or a stock helicopter is a row of type `MECH` with `SPECIAL TYPE` `HELICOPTER`. Its `FitID` column is the object number a mission part names, and its `File Name` column is the part's `CSVFile`.
- **A mission part is a block of the mission `.fit`.** See [add-a-mission.md](add-a-mission.md) for the file set and [add-a-mech.md](add-a-mech.md) for object numbers.
- **A brain moves a unit that nobody orders.** Each part has a warrior block with a `Brain`: an ABL finite state machine in `data/missions/warriors/<brain>.abl`.

## Walkthrough

### 1. Extract the stock mission and its patrol brain

```
py -3 docs/howto/examples/add-a-mission/extract_stock.py .. work data/missions/mc2_01.fit data/missions/mc2_01.abl data/missions/mc2_01.pak data/textures/mc2_01.lst data/textures/mc2_01.burnin.tga.ktx2 data/missions/warriors/mc2_01_pat1_1.abl
```

### 2. Find the object numbers

`VTOL2` is object `1292` and `Leopard` is object `1259` in `compat-core`. Another pack can number them differently: read the `FitID` column of its `data/art/Buildings.csv`.

### 3. Build the mod

```
py -3 docs/howto/examples/non-mech-units/make_nonmech_mission.py work ..\mods\howto-nonmech
```

For each unit the script rewrites a part and the warrior block before it. From the script:

```python
UNITS = (
    (2, 3, 1292, "vtol2", 2368.0, -1941.0, -1541.0),
    (3, 4, 1259, "leopard", 2538.0, -2069.0, -1669.0),
)
```

The resulting part for the VTOL:

```
[Part2]
ul ObjectNumber = 1292
b PlayerPart = FALSE
st CSVFile = "vtol2"
```

and its warrior:

```
[Warrior2]
st Profile = "PMWRegular"
st Brain = "howto_nonmech_patrol"
```

`howto_nonmech_patrol.abl` is the stock Centipede patrol with two changes: the patrol points are `(2368, -1941)` and `(2368, -1541)`, and the patrol starts at once instead of waiting for the mission script's `patrol1_triggered` flag.

### 4. Run it

```
set MC2_ACTIVE_MOD=howto-nonmech
mc2.exe
```

The mod depends on `compat-core`, so the pack is mounted with it. Start the mission "Rotor Ridge".

## Check it worked

With the developer harness (source checkout only), `list all` prints every mover and its position. The run of this page, at a 30 frames per second fixed step:

```
[f=93]   id=513 name=VTOL    pos=(2368.0,-1941.3,395.4) hp=1.000
[f=453]  id=513 name=VTOL    pos=(2365.5,-1586.6,395.4) hp=1.000
[f=93]   id=514 name=Leopard pos=(2492.2,-2021.3,398.0) hp=1.000
[f=453]  id=514 name=Leopard pos=(2368.6,-1656.4,394.2) hp=1.000
```

360 frames is 12 s: the VTOL moved 355 units and the Leopard 385 units. At frame 1053 (32 s after the first reading) both are still near the far end of the leg, at y -1588 and y -1656.

## Best practices

**Do**
- Copy a stock mission and change parts, as [add-a-mission.md](add-a-mission.md) does.
- Set `PlayerPart = FALSE` for a unit a brain drives.

**Don't**
- Do not leave `Brain = "PBrain"` on a unit you want to patrol: that is the player brain and it waits for orders.

**Debugging**
- A unit that appears but stays still: the brain name does not match an `.abl` in `data/missions/warriors/`, or the brain waits for a mission-script flag.

## Limits

- The units come from the `compat-core` pack, which is built from the owner's own MCO installation. It is not shipped. VTOLs from MW5 and BT2018 are likewise private packs and are not part of this page.
- The patrol is the stock brain's: it attacks an enemy it sees, as the stock patrols do.

## Verification

Run on the Vulkan build at commit `0cfb6635ca` with `compat-core` from the lane install, 3840x2160, camera at 25 degrees: both units spawned with `hp=1.000`, rendered with shadows (picture above) and moved. The 20 second window of the brief is covered by the 12 s and 32 s readings above. A release build was not run.

## Related

- [add-a-mission.md](add-a-mission.md)
- [add-a-mech.md](add-a-mech.md)
