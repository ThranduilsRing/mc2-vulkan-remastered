# Between-mission screens a campaign mod brings itself

A mod may replace a screen between two missions of its solo campaign by a page of its own: `data/ui/shell/<screen>.fit`, with its pictures and
texts beside it. The game draws the page full screen and does what its buttons say; prices, limits and refusals stay in our logistics code
(`code/campaign_shell.cpp`). No page = our own screen. Never used in multiplayer, in a single mission or in a career.

Screens: `selection`, `briefing`, `purchase`, `mechbay`, `pilots`, and `result` (shown after a mission, before our salvage and pilot pages or in their place).
The 'Mech lab is always ours. A page that cannot be read, or that no button leaves, is not used; the log says why (`[CAMPAIGN_SHELL]`).

## File

`[Shell]`: `l Width`, `l Height` (the size all places are given in; the page keeps its shape in the middle of the window), `st Background` (picture),
`st Font` (one of our interface fonts), `l Music` (tune number, else the mission's), `st Include` (another page whose items lie under this one's),
`st Skip` (the screen to go to at once when only one mission can be chosen), `st Start` (an action done when the page opens, if the rule `st StartShow` holds),
`st Escape` (the action of the Escape key, else `mainmenu`), `st Edit` (typed letters go into this `var.`), `st Bullet` (stands before each part in `short` ... `other`).

A page that names a picture the mod does not have is not used, our own screen comes instead. A picture named with a `{key}` may be missing; `st Alt` of an `image`
gives the words for its place.

`letters.fit` in the same folder brings the original's own letters for all pages: `[Letters0]`, ... each with `l Height`, `l Cell`, `st Art` (16 x 16 square cells of
`Cell` pixels at any scale, white on see-through) and `st Widths0` to `st Widths3` (two hexadecimal digits for each of 64 characters). The nearest height is taken.

Mouse, keys and pad: the arrow keys go from one clickable place to the next, Enter clicks, Escape leaves, the wheel scrolls what lies under the mouse.

`l Salvage = 1` on `result`: the page settles the mission as linear campaigns do. Every enemy 'Mech left standing is yours free of charge, new ranks are
set, the page also comes after a lost mission and before the closing film, and our salvage and pilot pages stay away.

A linear campaign's purchase files may say `b OnlyThese = TRUE` in `[Mechs]`: the shop then sells their list and none of our additions,
also with Purchase All, which then offers everything the campaign's own files list. Block `[Variants]`, `st Variant0`, ...: a listed chassis that has a
variant named here is sold in the named variants only, also one that its chassis file marks `hidden`.

The campaign file of a linear campaign: `l Places` in a mission's block (units it takes, up to 12); block `[Linear]`: `b VehiclesOnce = TRUE` (a vehicle
is gone after the mission it was used in), `l BonusPer5Tons` (paid after a won mission for every 5 tons under the drop limit; key `bonus` on the result page).
With `b SaveExtra = TRUE` it may also say `b Damage`, `b Wounds`, `b Stock` = TRUE:
- Damage: what a 'Mech lost stays until it is repaired; `l RepairArmor`, `l RepairStructure`, `l RepairEngine` = the price of one point or hit. Actions
  `repair`, `repairall`; keys `damaged`, `repaircost`, `cond.armor`, `cond.internal`, `cond.engine` (percent left) of a unit, `repairallcost`. It lowers the price of a sale.
- Wounds: a pilot keeps them; `l HealUsed`, `l HealRested` = points healed after each won mission. Keys `wounds`, `health` (6 = well).
- Stock: the shop sells only the pieces of the block `[Stock]` of the purchase files (`st Unit0` = variant name, `l Count0`); a stage of the campaign adds those of its missions once; key `avail`.

Only `SaveExtra` changes the save: one block `[CampaignExtra]` (code/campaign_extra.h). Without it the save is what it always was. A missing or damaged block
never refuses a load. A game older than this drops the block when it saves again: then units are whole and pilots well. Say so in the mod's own text.
A campaign with `SaveExtra` that is rebuilt with other groups refuses the saves of its older layout, with a message: the save's picked mission (`MissionFileName`)
must be one of the missions of the save's group, else nothing is loaded (a finished campaign names none).

More on vehicles: A purchase file may list vehicle files in `[Mechs]` too; the campaign then sells them whatever the player's rules say.

`start.fit` in the same folder gives a new campaign its force: in the block named like the first mission `st Unit0` (chassis file, or `first|second`),
`l Variant0` (variant number of that chassis), `st Pilot0` (warrior file), up to 11, and `l CBills`. The units stand in the first force groups.

Chassis the stock table does not know: `data/defs/purchase/chassis.fit`, block `[Chassis]`, `st Unit0` (file in data/objects) and `l FitID0` (its type in the
mod's object2.pak). They can then be sold, owned, salvaged and saved like any other. A type given here wins over the table's.

`[Item0]`, `[Item1]`, ... without a gap, drawn in this order, each with `st Type` and `l X`, `l Y`, `l W`, `l H`:

| Type | Draws |
|---|---|
| `image` | `st Art`; `st ArtOver` while the mouse is on it |
| `button` | like `image`, with `st Text` on it |
| `text` | `st Text`, or the file `st File`. `l Size` (height), `l Align` (0 left, 1 right, 2 centre), `l Color` (RGB). With a `st Name` it scrolls. A line may begin with its own colour: `#ff8000 words`, centred `#ff8000\|words`, on a band `#ffffff@006000 words`. `l Shadow = 1`: a dark edge. No such file: `st Text` |
| `rect` | a filled box in `l Color`, `l Alpha` (0 to 255) |
| `bar` | `st Text` (or `st File`) is the value, of `l Max` or as `40/85`; `st Art` or `l Color`. One higher than wide fills from below |
| `map` | `st Art` when the mod has it (its markers are drawn in), else the mission's map with numbered objectives (`l Size`, `l Color`) |
| `movie` | the film of the current operation, once by itself; `replay` starts it again |
| `thumb` | the moving part of a scroll bar for the list or text `st Source` |
| `model` | the picked unit, turning |
| `list` | one cell per entry of `st Source`: `l Cols`, `l RowW`, `l RowH`. The items with `st Row = "<list name>"` are drawn in every cell, placed from its corner. `st Drag` (picture that follows the mouse) lets its entries be dragged, `st Drop = "ready>deploy;own>sell"` says what an entry of another list does when let go here, `st Right` is the action of a right click |

`st Show`: the item is there only when the rule holds: `{pilot}` (not empty, not 0), `!{pilot}`, `{var.tab}=op`, or several with `&` between them.

`{key}` in `Text`, `File`, `Art` and `Show` is filled in: `cbills`, `weight`, `limit`, `tons.0|4|8` (a force group), `mission`, `missionname`, `description`,
`note` (why the last click was refused), `onlysale` (`vehicles` when the shop sells vehicles and no 'Mech, else empty; for `st Start`), `screen`, `canlaunch`, `won`, `reward`, `lost.enemy|enemymechs|enemypilots|own|ownmechs`, `clock`, `movie`, `newmovie` (not seen yet), `var.<name>`; in a list cell the
entry's keys; `sel.<key>` = the same of the picked entry.

| Source | Entries | Keys |
|---|---|---|
| `missions` | missions to choose | `name`, `file`, `current` |
| `market`, `market:mechs`, `market:vehicles` | units for sale | `mech`, `chassis`, `mechfile`, `class`, `tons`, `cost`, `armor`, `speed`, `jump`, `load`, `variant` (number in its file), `payload` (parts, one per line), `counted` (the same as `4 Laser`), `short`, `medium`, `long`, `other` (by reach), `affordable` |
| `units`, `units:mechs`, `units:vehicles`, `bay`, `lance`, `lance:0`, `lance:4`, `lance:8` | all own units, those not deployed, the twelve places, the four of one force group | as `market`, and the pilot's; `closed` on a place the mission does not have |
| `pilots`, `flown` | pilots to choose, pilots of the last mission | `pilot`, `callsign` (capitals), `pilotfile`, `rank`, `gunnery`, `piloting`, `kills`, `mech`, `dead`; `flown` also `mechfile`, `variant` |
| `saves` | saved games, newest first | `file`, `savetime`; the picked one also `savemission`, `savemissionfile`, `savecbills`, `savemod` (its `[General] ActiveMod`: `mc1_campaign` = Resource Points; `-` = stock; a save from before the record: the mounted mod) |
| `objectives` | the mission's objectives; on `result` an entry with only `secondary` stands before the first secondary one | `name`, `number`, `primary`, `reward`, `done` |
| `salvage` | 'Mechs won in the last mission (`Salvage = 1`) | as `market` |

All have `selected`.

`st Action`: `go:<screen>`, `launch`, `next` (only on `result`), `mainmenu`, `mission` (choose the picked one), `buy`, `sell`, `deploy`, `remove`, `refit` (our 'Mech lab), `assign` (picked
pilot to the unit picked before), `set:<name>=<value>` (a `var.`), `up:<name>`, `down:<name>` (scroll). On a list, `again:<action>` acts on the second click.
Several actions with `;` between them follow each other. `replay` starts the film again.

`page:<name>` shows another page of the mod in this one's place, as the original's own menu; `go:` leaves it. `menu:new|solo|multiplayer|options|quit` lets our main menu do
it. `menu:load` loads the picked entry of `saves`; `menu:save` saves under `var.savename`, and sets `var.ask` to `over` first when that name exists; `delete` sets
`var.ask` to `delete`. The page asks the question then and gives the same action again for yes, `set:ask=` for no.

## Tables and values that stay

A list may have `st Where`, a rule as in `Show` with the entry's keys: only entries it holds for are listed. `{week}<={keep.week}` compares numbers.

`st Source = "table:<name>"` lists the rows of `data/ui/shell/<name>.fit`: `[Table]` with `st Keys = "id,cost"`, then `[Row0]`, `[Row1]`, ... with a text for each
key. The rows of `missions.fit` add their keys to the entries of `missions` with the same `file`.

`{keep.<name>}` is a value the campaign keeps, also in its saves when the campaign file says `b SaveExtra = TRUE` in `[Linear]`. An older game drops it when it
saves again. Actions: `set:keep.week=3`, `init:keep.week=0` (only when it has no value), `add:keep.week=1`; the same for a page's own `var.` values, without `var.`.
`pay:<n>` takes money; when there is not enough, `{note}` says so and the rest of the chain is not done. `{key}` in an action is filled in.

`{#cbills}` is any number with commas. `st Help` on an item is the text of `{hover}` while the mouse is on it. `st Font` names letters of `letters.fit`
(`st Name` there, several sizes of one name are allowed) for one item.

Pictures: PNG or TGA in `data/ui/shell/`. No file outside that folder is opened.

## Pilots and parts by drag (MC1 'Mech Bay)
- List sources: `pilots:free` (pilots not sitting in a 'Mech) and `parts` (the part store: `part`, `count`, `weight`).
- Verbs: `unseat` (selected 'Mech loses its pilot), `swap` (drop a portrait on another card: the two pilots change seats; vehicles keep their crew), `takepart` (payload line to the store), `fitpart` (store row to the picked or dropped-on 'Mech), `movepart` (payload line to another 'Mech). A refusal stands in `note`.
- A handle inside a list entry (`Name="face"`, `Name="load"`) with `Drag` and `Right` has its own drag and right click; the `load` handle names the bullet line under the mouse.
- Store: `[Linear]` keys `PartStore = TRUE` (needs `SaveExtra`) and `StartParts = "2 SRM pack, 1 Laser"`; the store is `st Store<n> = "<count> <name>"` plus `l StoreGiven = 1` in `[CampaignExtra]`. With a store, a 'Mech's fit is by weight only (20% of the chassis maximum + 7 + parts), one sensor, one ECM; armor is fixed.
- Not done in this round: the Ready Area (15 ready units) reserve flag and the Purchasing Components list.
