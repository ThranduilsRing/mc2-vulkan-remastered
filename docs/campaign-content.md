# Campaign content: how campaign mods are found, mounted and remembered

A campaign mod is a folder under `mods/` that brings its own campaign file and missions, and, when it is a converted MechCommander 1 or
MechWarrior 4 campaign, its own between-mission pages and rules. This page is the engine side for developers. The page file format is in
`docs/campaign-shell.md`, the community importer in `docs/modding/IMPORT-CAMPAIGNS.md`, making a campaign in `docs/howto/add-a-campaign.md`.

## Found: what lies in `mods/`
- The front end scans `mods/` and lists the campaign mods under New Campaign (`docs/howto/add-a-campaign.md`, "How it works"). The engine
  counts a mod as a campaign when its `mod.json` says `"type": "campaign"`, or has a `campaign` field, or has a `data/campaign` or `data/campaigns`
  folder (`BuildModLayers` in `mclib/vfs.cpp` uses the test to leave campaigns out of the always-mounted packs).
- `mc2::mods::catalogue` (`mclib/campaign_mod_catalogue.h`) lists the add-ons: every folder with a `mod.json` that is not a campaign, not
  `hidden`, not `sample_*`, not an auto pack (`autoPack` in `mclib/campaign_mods.h`), not a bundled kit and not a texture pack. `files`
  collects what an add-on and its dependencies ship; `needs` lists the packs it asks for; `addsUnits` says whether it brings mechs or vehicles.
- `ReadModJson` (`mclib/vfs.cpp`) reads `id`, `name`, `dependencies`, `capabilities`, `type`, `campaign` and `description` with a small string
  reader, not a JSON parser; the file may grow to 1 MB. An `id` that is not one folder name makes the `mod.json` count as missing; such a dependency is dropped.
- Packs that are not a player's pick (`installedAssets`, through `mc2purchase::mountInstalled`) mount under a campaign mod, unless the player chose packs by hand
  (`@chosen-packs`); in a stock campaign only when chosen in `MC2_MOD_DEPS` or bundled (`mountForStock`, `code/purchase_catalog.h`). In name order.

## Loaded: one active mod and its layers (`mclib/vfs.cpp`)
- The engine does not pick a mod when a campaign is chosen: `MC2_ACTIVE_MOD` names the folder. `ActivateCampaignMod`, `ActivateModForMission` and
  `DeactivateMod` are empty functions kept for their callers.
- `InitModSearchPaths` calls `BuildModLayers` and then swaps the new index, priorities, capabilities and active id into the globals in one step
  (`mc2::vfs::internal::publishModLayers`), so a lookup during a mount never sees a half-filled index. The replaced set stays alive until the next mount (`g_retiredLayers`).
- Which layers: the `dependencies` of the active mod's `mod.json`, then the ids in `MC2_MOD_DEPS` (comma or semicolon separated), then
  `expandDependencies` (`mclib/campaign_mods.h`) puts each dependency's own dependencies right below it, then the installed packs. Without a `mod.json`
  the folder name is the id and the dependencies come from `MC2_MOD_DEPS` only (the log says `[mod] no mod.json for ...`). Without `MC2_ACTIVE_MOD`
  the stock campaign runs, with the add-ons of `MC2_MOD_DEPS` or none (`[mod] base game mode`).
- Order, highest first (`state.priority`): the scratch layer `mods/<active>/.scratch/data/` (with `MC2_SCRATCH` on; never cached), the active mod
  (0), dependency 0 (1), dependency 1 (2) and so on, then the game's own `data/`, the FastFiles and the CD. `IndexModData` walks each `data/` folder
  and keeps the first file it sees for a key (lower-case, `/` separators); names starting with `.` are skipped; a mod that loses a file is recorded in `shadowedBy`.
- Each mod's file list is cached in `mods/<id>/.modindex-cache` (`TryLoadModCache`, `IndexModDataCached`). `ComputeModDataSignature` compares
  the file count and the newest time stamp, so an edit or an added file rebuilds the cache; `MC2_REBUILD_MOD_CACHE=1` forces a rebuild.
- A stock campaign with packs gets two guards: the stock-AI guard drops every pack `data/missions/*.abx` (the stock brain libraries stay stock),
  and the stock-props guard (`replacesStockProp` in `mclib/campaign_mods.h`) drops pack models of stock buildings and props; a packed pack entry is refused the same way (`refusesPackedStockProp`).
- The log of a mount: `[mod] load order (lowest to highest priority): base < ... < <active>`, `[1/N] active '<id>': <n> files`,
  `[i/N] dep '<id>': <n> new files`, `dep '<id>' not found at ..., skipping`, `ready: active='<id>' total=<n> files`, and `[mod] conflict:` lines for the findings of `classifyModConflicts` (`mclib/mod_conflict.h`), at most 20, then a count line.
- Who asks: `ResolveModFileSource` gives the loose path of a data file and whether the active mod owns it (`editable`); `LookupModPriority` and
  `LookupModOwner` read the same index; `ModDisplayName` reads the mod's `mod.json`. `MC2_LOG_FILE_RESOLVE=1` prints each mod-layer hit, `=2` every resolution and a JSONL trace to `MC2_RESOLVE_TRACE_FILE`.
- Capabilities: the `capabilities` of each mounted id (`ModHasCapability`, `ModOwnerHasCapability`, `ModCapabilityMounted`); a mod with a `data/defs/equipment` folder also gets `equipment_add`.
- Private imports: the capability `private_import` marks files made from the player's own copy of MechCommander 1 or MechWarrior 4. `ReadModJson`
  adds it when the description says "converted on this pc from the player's own", "not for redistribution" or "do not share.", and `modHasCapabilityLocked`
  treats every id `mc1_campaign` or `mw4_*` as one, so older converter output is covered too. `mc2::vfs::privateImport` is what multiplayer asks before it sends only a checksum of a file.

## What a converted MechCommander 1 campaign adds (`mc1_campaign`)
- The engine knows it by the mod id: `PlayerFrontEnd::activeModId() == "mc1_campaign"` in `code/campaign_shell.cpp`.
- Pages under `data/ui/shell/` (below). `open` runs `serviceBars` on `briefing` and `mechbay`: a condition bar without an action gets `mend:armor`,
  `mend:internal` or `mend:engine`, and a drag on it repairs (`Screen::activate`). `cardAction` turns the verb `refit` of old cards into `repair`.
- `Screen::act`: `mainmenu` goes to the campaign's own menu page (`page:menu`), not to ours; `set:ask=sell` and `set:ask=buy` are refused with a note
  when no reserve unit is picked or the unit is not affordable; on `purchase` the verb `assign` does nothing (old imports: the shop roster is inspection only).
- `Screen::companyMenu` is the campaign's own menu: `new` and `quit` ask first; `opening` plays `mc1_opening` (missing: "Reimport with OPENING.SMK.");
  `save` writes at once through `mc2::saveLogisticsFile`; `load` opens a save only when its `ActiveMod` is `mc1_campaign` and its `ModDeps` equal the
  active add-ons ("Load other mods from the title screen."); a finished campaign answers "Campaign complete. Pick an earlier save."
- `jumpingSkill` (`code/campaign_shell.h`) reads the jumping skill of a pilot whose file starts with `mc1_` from `data/ui/shell/jumping_<pilot>.txt`.
- `grantStart` gives the force of `data/ui/shell/start.fit`: in the block named like the first mission, `Pilot<n>`, `Unit<n>` (a chassis file, or
  `first|second` for the first one this install has), `Variant<n>`, up to 12 units, each in the next force group, then `CBills`. The log says `[CAMPAIGN_SHELL] start units=<n> cbills=<n>`.
- Rules the campaign file brings in `[Linear]` (`LogisticsMissionInfo::init` in `code/logisticsmissioninfo.cpp`, the `Linear` struct in
  `code/logisticsmissioninfo.h`): `VehiclesOnce` and `BonusPer5Tons`; with `SaveExtra = TRUE` also `Damage`, `Wounds`, `Stock`, `PartStore`, `PackageLab`,
  `StartParts`, `HealRested`, `HealUsed`, `RepairArmor`, `RepairStructure`, `RepairEngine` (money values are cut at 100,000). What each does: `docs/campaign-shell.md`.
- `LogisticsData::addStock` (`code/campaign_extra.cpp`) adds the pieces of the purchase files once per campaign stage (`[Stock]` blocks; with a
  package lab the `[LooseParts]` offers), so a save from an earlier stage catches up.
- A final save is an archive: `LogisticsMissionInfo::load` refuses it with `CAMPAIGN_SAVE_FINISHED` when a part-store campaign has no mission left.

## What a converted MechWarrior 4 campaign adds (`mw4_*`)
- The engine knows it by the id `mw4_campaign` (`code/campaign_shell.cpp`); `campaignName` (`code/net/session.cpp`) shows any `mw4_*` pack as "MW4".
- The result page: the contract is paid as a whole (`reward_ = objectivePayment` when the mission's own verdict is a win), a visible secondary
  objective may be worth nothing, and each objective on the map gets a number (`debriefMarker`). `debriefContinue` gives older debrief pages a Continue
  button. `debriefRetry` makes a lost contract retryable: the page starts no victory actions, its exits become `retry;next`, the button reads "Retry", and "Go On (no pay)" appears when skipping is allowed.
- Two hidden objective titles are read in `LogisticsData::setMissionCompleted` (`code/logisticsdata_save.cpp`), only with `SaveExtra`: a successful
  objective titled "MW4 event" puts its description into `extra.mw4Events` (a failed one takes it out); a successful objective titled "MW4 grant" puts the variant it names into the inventory.
- The selection page begins with the view reset (`Screen::begin` clears `var.view`), and `commandCenter` removes the second button that older pages put over each shortcut when no contract was taken.
- A finished company is an archive: `LogisticsData::validateCampaignSave` refuses it with `CAMPAIGN_SAVE_FINISHED` unless the career block is active.

## Its own save block: `[CampaignExtra]`
- Only a campaign with `SaveExtra = TRUE` in `[Linear]` writes it. `LogisticsData::save` (`code/logisticsdata_save.cpp`) places it after the
  inventory blocks and before the career block. `LogisticsData::saveExtra` (`code/campaign_extra.cpp`) returns at once without the flag, so such a save is what an older build wrote.
- What goes in: the damaged 'Mechs (`extra.mechs`: lost armour, structure or engine, with the inventory entry number and the variant key), the
  wounds of hurt pilots (`extra.wounds`), the shop stock (`extra.stock`), the part store (`extra.parts`), the part offers (`extra.offers`,
  `offerStages`), the stock stages, the last weight bonus, the MW4 events, and, built for the save only, the force group slot of every inventory entry
  (`slots`), for each inventory unit whose save key differs from its name, that key (`profiles`) and the original design of each refit (`refits`).
- The lines come from `mc2::extra::write` (`code/campaign_extra.h`): `l Version`, `l StockStages`, `l LastBonus`, `st Event<n>`, `st Profile<n>`,
  `st Refit<n>`, `st Slot<n>`, `st Mech<n>`, `st Pilot<n>`, `st Shop<n>`, `st Store<n>`, `l OfferStages`, `st Offer<n>`, `l StoreGiven`, `st Value<n>`
  (the campaign's own notes; a long one takes several lines), then the lines of a newer build kept as they were (`unread`).
- Reading: `LogisticsData::readExtra` takes the raw text with `mc2::career::captureRaw` and is called in `LogisticsData::load` after the pilots and
  before the inventory, so the saved designs exist when the inventory is matched; `LogisticsData::applyExtra` runs after the inventory and puts the
  slots, the damage and the wounds on the loaded units. `mc2::extra::read` (`code/campaign_extra.h`) takes the block apart.
- Policy (`code/campaign_extra.h`): a missing or damaged block never refuses a load (a line that cannot be used counts in `bad` and gets its default;
  the log says "campaign extra: ... lines could not be used"); a line never grows a field, new data gets a new key; no line is longer than 240
  characters; lines this build does not know are written back, up to 64 KB (`maxUnread`), more is dropped with a log line. A save without the block
  starts with every unit whole, every pilot well, and the start parts given once (`LogisticsData::giveStartParts`).
- Rebuilt campaigns: with `SaveExtra`, outside the home campaign, `LogisticsMissionInfo::load` accepts a save only when its picked mission (`MissionFileName`) is one of the
  missions of the save's group (a finished campaign names none), else it is refused with `CAMPAIGN_SAVE_OTHER_LAYOUT`.
- The mod layers a save ran under are in `[General]`: `LogisticsData::save` writes `ActiveMod` and `ModDeps` (`PlayerFrontEnd::saveModField`,
  `mc2::mods::dependencies`). `LogisticsMissionInfo::load` opens the save's `CampaignFile` and runs `init` on it, so the `[Linear]` rules of the installed campaign file count.

## The page files
- `data/ui/shell/<screen>.fit` (`kDir` in `code/campaign_shell.cpp`). `nameOfCell` maps the places of our between-mission screens to names:
  `selection`, `briefing`, `purchase`, `mechbay`, `pilots`; the 'Mech lab (`loadout`) is never a mod's.
- `mc2::shell::open(name, lost)` returns nothing, and our own screen is used, when the name is empty, in multiplayer, without campaign rules, in a
  single mission or in a career. Otherwise `readWhole` reads the page: `readPage` (`code/campaign_shell.h`) takes `[Shell]` and `[Item0]`, `[Item1]` ...
  up to the first missing number; `st Include` lays a shared part under the page's own items (`include`); `letters.fit` beside it brings the original's letters (`readLetters`).
- A page is not used, and the log says why with `[CAMPAIGN_SHELL]`, when it cannot be read, when a picture it names outright (a name without `{`)
  is missing from the folder, or when no button leaves it (`hasWayOut`: `next` on `result`; `launch`, `mainmenu`, `go:` or `page:` elsewhere; `loading`
  is display only). `inFolder` keeps every picture, text file and included page inside the mod's `data/ui/shell`.
- The screen is `Screen` (`code/campaign_shell.cpp`): `act` runs the action of a click (`go`, `retry`, `skip`, `next`, `mainmenu`, `set`, `init`,
  `add`, `pay`, `page`, `menu`, `delete`, ...), several separated by `;` one after the other; `pay` without the money stops the chain (`refused_`).
  Every price, limit and refusal comes from `LogisticsData`; the page file decides nothing about the game.
- Our front end asks back through `takeJump` (where a finished shell screen goes next) and `takeMenuChoice` (what the campaign's menu page asked of
  our main menu). The keys, item types, lists and actions are listed in `docs/campaign-shell.md`.
