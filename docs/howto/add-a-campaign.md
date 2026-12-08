<!-- doc-status: current | howto-b 2026-12-07 | status: partly verified -->
# How do I add a campaign?

Goal: make a campaign of one operation with one mission (the mission from [add-a-mission.md](add-a-mission.md)) that the game can list and start.

Related pages: [add-a-mission.md](add-a-mission.md), [add-a-mech.md](add-a-mech.md), [add-a-pilot.md](add-a-pilot.md), [change-game-rules.md](change-game-rules.md), [package-a-mod.md](package-a-mod.md).

## You need

- Everything from [add-a-mission.md](add-a-mission.md). The campaign file is built by the same script, `make_mission_mod.py`.
- The stock campaign file for reference: `data/campaign/campaign.fit` (and `tutorial.fit`) in `paks/stock.mc2pak`.

## How a campaign is made of files

- A campaign mod is a mod folder whose `mod.json` has `"type": "campaign"` and which ships `data/campaign/<name>.fit`. Other mod types (`assets`) change data but never appear as a campaign.
- The campaign `.fit` has a `[Campaign]` block (`GroupCount`, starting `CBills`, `NameID`, `FinalVideo`), one `[GroupN]` block per operation (`NumberToComplete`, `MissionCount`, `OperationFile`, `Video`, `Tune`) and one `[GroupNMissionM]` block per mission (`FileName` is the mission stem, `Mandatory`, `PurchaseFile`, and the `PlayLogistics`, `PlaySalvage`, `PlayPilotPromotion`, `PlayPurchasing`, `PlaySelection` screens).
- `dependencies` in `mod.json` pull in the other mods (here the weapons and the Werewolf variant) when the campaign is chosen.
- Campaign add-ons can also be switched on beside a stock campaign: their ids are kept in the game rules (`Mods`), see [change-game-rules.md](change-game-rules.md).

## Worked example

The example is the one built in [add-a-mission.md](add-a-mission.md): `make_mission_mod.py` writes `mods/howto-campaign/data/campaign/howto.fit`:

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
b PlayLogistics = 0 ... (all the Play* screens off, so it starts at once)
```

1. Build the mod (the command in [add-a-mission.md](add-a-mission.md), step 2).
2. Put `howto-weapons`, `howto-werewolf` and `howto-campaign` into `<game>/mods/`.
3. Start the game and open New Campaign. A campaign mod with a `data/campaign/*.fit` is listed there by its `mod.json` name ("How-to example: Howto Ridge"). Choose it, accept the Game Rules dialog that follows, and the first mission starts.

## Check it worked

What I did verify: the mission of the campaign runs with the campaign mod active and its two dependencies mounted, with 0 content errors (screenshot in [add-a-mission.md](add-a-mission.md)).

What I did not verify: the campaign appearing in the New Campaign list and running from the menu. The test harness starts missions directly and never opens that screen, so step 3 above is from the code and the repository's own example notes, not from a menu session.

## Common mistakes

- `"type": "assets"` in `mod.json` for something meant to be picked as a campaign.
- The `FileName` in `[Group0Mission0]` not matching the mission stem (including case).
- `OperationFile` pointing at a name that does not exist: it names the operation briefing art; the example reuses the stock first operation.
- A mission whose `PurchaseFile` is missing: the purchase screen then has nothing to sell.
- The dependency mods are not in `mods/`: the campaign will not start or starts with default weapons.

## Limits

- One operation, one mission in the example. More groups and missions follow the same pattern; I did not build them.
- Videos, briefing art and the campaign name string (`NameID`) are stock ids in the example. A custom name needs a string table entry (see how [add-a-weapon.md](add-a-weapon.md) ships its strings).
- Story text and mission objectives in the briefing screens are not covered.
