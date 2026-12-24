# Between-mission screens a campaign mod brings itself

A mod may replace a screen between two missions of its solo campaign by a page of its own: `data/ui/shell/<screen>.fit`, with its pictures and
texts beside it. The game draws the page full screen and does what its buttons say; prices, limits and refusals stay in our logistics code
(`code/campaign_shell.cpp`). No page = our own screen. Never used in multiplayer, in a single mission or in a career.

Screens: `selection`, `briefing`, `purchase`, `mechbay`, `pilots`, and `result` (shown after a mission, before our salvage and pilot pages or in their place).
The 'Mech lab is always ours. A page that cannot be read, or that no button leaves, is not used; the log says why (`[CAMPAIGN_SHELL]`).

## File

`[Shell]`: `l Width`, `l Height` (the size all places are given in; the page keeps its shape in the middle of the window), `st Background` (picture),
`st Font` (one of our interface fonts), `l Music` (tune number, else the mission's), `st Include` (another page whose items lie under this one's),
`st Skip` (the screen to go to at once when only one mission can be chosen).

`l Salvage = 1` on `result`: the page settles the mission as linear campaigns do. Every enemy 'Mech left standing is yours free of charge, new ranks are
set, the page also comes after a lost mission and before the closing film, and our salvage and pilot pages stay away.

A linear campaign's purchase files may say `b OnlyThese = TRUE` in `[Mechs]`: the shop then sells their list and none of our additions,
also with Purchase All, which then offers everything the campaign's own files list. Block `[Variants]`, `st Variant0`, ...: a listed chassis that has a
variant named here is sold in the named variants only, also one that its chassis file marks `hidden`.

The campaign file of a linear campaign: `l Places` in a mission's block (units it takes, up to 12); block `[Linear]`: `b VehiclesOnce = TRUE` (a vehicle
is gone after the mission it was used in). A purchase file may list vehicle files in `[Mechs]` too; the campaign then sells them whatever the player's rules say.

`start.fit` in the same folder gives a new campaign its force: in the block named like the first mission `st Unit0` (chassis file, or `first|second`),
`l Variant0` (variant number of that chassis), `st Pilot0` (warrior file), up to 11, and `l CBills`. The units stand in the first force groups.

Chassis the stock table does not know: `data/defs/purchase/chassis.fit`, block `[Chassis]`, `st Unit0` (file in data/objects) and `l FitID0` (its type in the
mod's object2.pak). They can then be sold, owned, salvaged and saved like any other. A type given here wins over the table's.

`[Item0]`, `[Item1]`, ... without a gap, drawn in this order, each with `st Type` and `l X`, `l Y`, `l W`, `l H`:

| Type | Draws |
|---|---|
| `image` | `st Art`; `st ArtOver` while the mouse is on it |
| `button` | like `image`, with `st Text` on it |
| `text` | `st Text`, or the file `st File`. `l Size` (height), `l Align` (0 left, 1 right, 2 centre), `l Color` (RGB). With a `st Name` it scrolls. A line may begin with its own colour: `#ff8000 words`, centred `#ff8000\|words` |
| `rect` | a filled box in `l Color` |
| `bar` | `st Text` is the value, of `l Max` or as `40/85`; `st Art` or `l Color` |
| `map` | the mission's map with numbered objectives (`l Size`, `l Color`) |
| `model` | the picked unit, turning |
| `list` | one cell per entry of `st Source`: `l Cols`, `l RowW`, `l RowH`. The items with `st Row = "<list name>"` are drawn in every cell, placed from its corner |

`st Show`: the item is there only when the rule holds: `{pilot}` (not empty, not 0), `!{pilot}`, `{var.tab}=op`.

`{key}` in `Text`, `File`, `Art` and `Show` is filled in: `cbills`, `weight`, `limit`, `tons.0|4|8` (a force group), `mission`, `missionname`, `description`,
`note` (why the last click was refused), `screen`, `canlaunch`, `won`, `reward`, `lost.enemy|enemymechs|enemypilots|own|ownmechs`, `var.<name>`; in a list cell the
entry's keys; `sel.<key>` = the same of the picked entry.

| Source | Entries | Keys |
|---|---|---|
| `missions` | missions to choose | `name`, `file`, `current` |
| `market`, `market:mechs`, `market:vehicles` | units for sale | `mech`, `chassis`, `mechfile`, `class`, `tons`, `cost`, `armor`, `speed`, `jump`, `payload`, `affordable` |
| `units`, `units:mechs`, `units:vehicles`, `bay`, `lance`, `lance:0`, `lance:4`, `lance:8` | all own units, those not deployed, the twelve places, the four of one force group | as `market`, and the pilot's; `closed` on a place the mission does not have |
| `pilots`, `flown` | pilots to choose, pilots of the last mission | `pilot`, `pilotfile`, `rank`, `gunnery`, `piloting`, `kills`, `mech`, `dead` |
| `objectives` | the mission's objectives; on `result` an entry with only `secondary` stands before the first secondary one | `name`, `number`, `primary`, `reward`, `done` |
| `salvage` | 'Mechs won in the last mission (`Salvage = 1`) | as `market` |

All have `selected`.

`st Action`: `go:<screen>`, `launch`, `next` (only on `result`), `mainmenu`, `mission` (choose the picked one), `buy`, `sell`, `deploy`, `remove`, `refit` (our 'Mech lab), `assign` (picked
pilot to the unit picked before), `set:<name>=<value>` (a `var.`), `up:<name>`, `down:<name>` (scroll). On a list, `again:<action>` acts on the second click.

Pictures: PNG or TGA in `data/ui/shell/`. No file outside that folder is opened.
