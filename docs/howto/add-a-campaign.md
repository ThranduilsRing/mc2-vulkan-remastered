<!-- doc-status: current | reviewed:2026-12-08 -->
# Add a campaign

This sample turns the mission from [add-a-mission.md](add-a-mission.md) into a campaign of one operation with one mission, which the game lists under **New Campaign**. A campaign is one FIT file that groups missions into operations and says which screens play between them; a campaign mod ships that file and the missions it names.

TODO(screenshot): the New Campaign list showing "How-to example: Howto Ridge". No capture exists yet.

## Requirements

| What | Version or place |
|---|---|
| Everything from [add-a-mission.md](add-a-mission.md) | The same script, `make_mission_mod.py`, writes the campaign file |
| The three example mods | `howto-weapons`, `howto-werewolf` and `howto-campaign` in the game's `mods` folder |
| For reference | the stock `data/campaign/campaign.fit` and `tutorial.fit`, which `extract_stock.py` can pull from `paks/stock.mc2pak` |

## Concepts

- **Campaign mod.** A mod whose `mod.json` has `"type": "campaign"` and which ships `data/campaign/<name>.fit`. Add-on mods (`"type": "assets"`) change data and are switched on in the **MODS** column of the Game Rules screen; they are never listed as campaigns.
- **Campaign file.** `[Campaign]` holds `GroupCount`, the starting `CBills`, `NameID` and `FinalVideo`. Each operation is a `[GroupN]` block (`NumberToComplete`, `MissionCount`, `OperationFile`, `Video`, `Tune`), and each mission a `[GroupNMissionM]` block (`FileName` is the mission stem, `Mandatory`, `PurchaseFile`, and the `PlayLogistics`, `PlaySalvage`, `PlayPilotPromotion`, `PlayPurchasing` and `PlaySelection` screens).
- **Dependencies.** The campaign mod's `dependencies` mount the mods it needs (here the weapons and the Werewolf variant) when the campaign is chosen.

## Walkthrough

### 1. Build the mod

Run step 2 of [add-a-mission.md](add-a-mission.md). Besides the mission, `make_mission_mod.py` writes `data/campaign/howto.fit`:

```
[Campaign]

l GroupCount = 1
l CBills = 60000
l NameID = 60021
st FinalVideo = ""

[Group0]

l NumberToComplete = 1
l MissionCount = 1
st OperationFile = "MCL_CM_op1_1"
st Video = ""
l Tune = 22

[Group0Mission0]

st FileName = "howto_01"
b Mandatory = TRUE
st PurchaseFile = "howto_purchase"
b PlayLogistics = 0
b PlaySalvage = 0
b PlayPilotPromotion = 0
b PlayPurchasing = 0
b PlaySelection = 0
```

All the `Play*` screens are off, so the mission starts at once. `OperationFile` reuses the stock first operation's briefing art, and `NameID` is a stock string.

### 2. Install the mods

Put `howto-weapons`, `howto-werewolf` and `howto-campaign` in the game's `mods` folder. The `mod.json` of `howto-campaign`:

```json
{
  "id": "howto-campaign",
  "name": "How-to example: Howto Ridge",
  "type": "campaign",
  "version": "1.0.0",
  "description": "One mission with a new Werewolf variant.",
  "dependencies": [
    "howto-weapons",
    "howto-werewolf"
  ]
}
```

### 3. Start it

Start the game and open **New Campaign**. The campaign mod is listed there; choose it, accept the Game Rules screen that follows, and the first mission starts.

## How it works

At start-up the front end scans `mods/` (`GuiRuntime/PlayerFrontEnd.cpp`) and notes which mods carry `.fit` files in `data/campaign/`. Choosing a campaign mod makes it the active mod with its dependencies mounted, and the game reads the campaign file: operation by operation, mission by mission, playing the screens the `Play*` flags allow. `PurchaseFile` names the purchase list for the screens before the mission.

## Check it worked

The campaign's mission runs with the campaign mod active and both dependencies mounted, with 0 content errors ([add-a-mission.md](add-a-mission.md), "Check it worked").

## Best practices

**Do**
- Match `FileName` in each `[GroupNMissionM]` to the mission stem exactly, including case.
- Ship a purchase file for every mission that plays the purchase screen.
- Put every mod the campaign needs in its `dependencies`.

**Don't**
- Set `"type": "assets"` on a mod meant to be picked as a campaign.
- Point `OperationFile` at a name that does not exist; reuse a stock one until you have your own briefing art.

**Debugging**
- The campaign starts with stock weapons: a dependency mod is missing from `mods/`.
- An empty purchase screen: the mission's `PurchaseFile` is missing.

## Limits

- The example has one operation with one mission. More groups and missions follow the same pattern; none were built.
- Videos, briefing art and the campaign name (`NameID`) are stock ids. A custom name needs a string, shipped the way [add-a-weapon.md](add-a-weapon.md) ships its strings.
- Story text and briefing objectives are not covered.

## Verification

- Verified: the campaign's mission runs through the test harness with the campaign mod and its two dependencies mounted, with 0 content errors, on a 0.1.2-era test install.
- Not verified: the campaign in the **New Campaign** list and a start from the menu. The harness starts missions directly and never opens that screen, so step 3 and "How it works" are read from the code.

## Related

- [add-a-mission.md](add-a-mission.md): the mission and the script that writes this campaign.
- [add-a-mech.md](add-a-mech.md), [add-a-pilot.md](add-a-pilot.md), [change-game-rules.md](change-game-rules.md).
- [package-a-mod.md](package-a-mod.md): mod types, load order and switching mods on.
