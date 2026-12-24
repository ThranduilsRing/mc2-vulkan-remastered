# Your own MechCommander 1 or MechWarrior 4 as a campaign

**For MechCommander 1, install the campaigns download first** (`mc2-campaigns`, both parts): some of the 'Mechs come from it.
MechWarrior 4 needs only the base game.

You need your own full install of the old game:

- MechCommander 1 or MechCommander Gold: 43 missions, with MC1's shop, pilots and screens.
- MechWarrior 4: Mercenaries: six of its contracts, with its 'Mechs, vehicles and buildings.

Nothing of either game is in this folder. The tool reads your copy, never changes it, and writes only into this game's `mods` folder.
What it makes is for you alone: do not share it.

## Once: Python

1. Install Python 3.14 or newer from <https://www.python.org/downloads/>.
2. Open a Command Prompt and type: `py -3 -m pip install numpy Pillow scipy pygltflib`

## Then

1. Close the game.
2. Double-click `convert_mc1.bat` or `convert_mw4.bat` in this folder (`modkit\tools`).
3. The tool looks for the old game on your drives and asks which one to use. You can also type the folder.
4. Wait. It says what it is doing. MC1 downloads ten free ground textures (CC0, polyhaven.com, about 40 MB) the first time.
5. Start the game, New Campaign, and choose the new campaign.

If something is missing, the tool says what, and changes nothing. If it stops in the middle, your game is as before, and
`mods\convert_mc1.log` or `mods\convert_mw4.log` holds the details for a bug report.

## Again, and away

- After an update of the game, run the same file again: the campaign is made new and takes the place of the old one.
- To remove a campaign, delete its folders in `mods`: `mc1_campaign`, or `mw4_campaign`, `mw4_mechs`, `mw4_objects`, `mw4_vehicles`.
  `mods\_converting_textures` holds the downloaded textures.

From a Command Prompt in the `modkit` folder: `py -3 tools/convert_game.py mc1 "D:\Old Games\MechCommander" --yes`
(`--game "<folder>"` names the folder with `mc2.exe` if it is not the one above `modkit`).
