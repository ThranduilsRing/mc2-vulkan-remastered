# Import a community campaign

The MechCommander Omnitech, Wolfman MC2X and Magic communities made many campaigns for the original game. The importer copies a downloaded campaign into this game's `mods` folder, converts what needs converting, and adds it to the **New Campaign** list. It never runs the old installer and never changes your download, so keep the original files.

TODO(screenshot): the New Campaign list showing an imported campaign, saved as `docs/modding/import-campaigns-new-campaign.jpg`

## Requirements

| What | Version |
|---|---|
| MechCommander 2: Vulkan Remaster | an installed release, with `tools\import_campaign.py` in the game folder |
| Python | 3.14 or newer, from python.org, with the Windows `py` launcher |
| Pillow | `py -3 -m pip install Pillow` |
| innoextract | only for the `.exe` installer downloads: the Windows ZIP from https://constexpr.org/innoextract/, with `innoextract.exe` on PATH or beside `mc2.exe` |
| Where you run the commands | a Command Prompt in the game folder, beside `mc2.exe` |

The importer checks Python and Pillow first and says what is missing.

## Concepts

- **A campaign becomes a mod.** Each import makes one folder in `mods\` with a `.campaign-import.json` receipt. The game lists it under **New Campaign**.
- **Compatibility bases.** Omnitech campaigns need `mco-compat` and Wolfman campaigns need `mc2x-compat`. You make them by importing `MCOsetup628.exe` and `MC2X-CVE-G` first. The game picks the right base from the campaign's manifest.
- **Three kinds of download.** A ZIP or an installed campaign folder imports directly. An Inno Setup `.exe` installer needs innoextract. A 7z or RAR file must be extracted first.
- **Not every campaign is tested.** The [campaign status table](campaign-import-status.md) says which ones were imported and played.

## Walkthrough

In the commands below, replace `<your Downloads folder>` and `<your Campaigns folder>` with the folders where you saved the downloads or installed the old campaigns. Every command also accepts a separate installed folder in place of the `.exe`.

### 1. Download the campaigns

Get them from these catalogs; the file names to look for are in the table in step 3.

- https://www.moddb.com/mods/mechcommander-omnitech/downloads
- https://www.moddb.com/mods/wolfman-mc2x/downloads
- https://www.wolfman-x.net/

If you install an old campaign instead of extracting it, install each one into its own new folder. Never install one over this game's folder or over another campaign.

### 2. Import the compatibility bases

From the game folder:

```bat
py -3 tools\import_campaign.py "<your Downloads folder>\MCOsetup628.exe"
py -3 tools\import_campaign.py "<your Campaigns folder>\MC2X-CVE-G"
```

The first makes `mco-compat` and also imports Omnitech's Exodus campaign (`campaign`) and MechWarrior 2 Mercenaries (`mw2mercs`). The second makes `mc2x-compat` and imports MC2X Carver V. Each prints a summary whose `"status"` is `installed`.

### 3. Import the campaigns you want

| Campaign download or folder | Command, from the game folder |
|---|---|
| Omnitech Carver V original | `py -3 tools\import_campaign.py "<your Downloads folder>\Carver5OForMCOsetup.exe"` |
| Omnitech Modified Carver V | `py -3 tools\import_campaign.py "<your Downloads folder>\CarverVRedux.2.exe"` |
| Wolf Dragoons | `py -3 tools\import_campaign.py "<your Downloads folder>\WolfDragoonsForMCOsetup.exe"` |
| Liberation of Volstand | `py -3 tools\import_campaign.py "<your Downloads folder>\VolstandForMCOsetup.exe"` |
| Mercenaries Star | `py -3 tools\import_campaign.py "<your Downloads folder>\MercStarForMCOsetup.exe"` |
| Desert Fox | `py -3 tools\import_campaign.py "<your Downloads folder>\DesertFoxForMCOsetup.exe"` |
| Day of Heroes | `py -3 tools\import_campaign.py "<your Downloads folder>\DayOfHeroesForMCOsetup.1.exe"` |
| Clan Eagle | `py -3 tools\import_campaign.py "<your Downloads folder>\ClanEagleForMCOsetup.exe"` |
| Laskos Legion | `py -3 tools\import_campaign.py "<your Campaigns folder>\Laskos Legion"` |
| Clan Wars | `py -3 tools\import_campaign.py "<your Campaigns folder>\Clan Wars"` |
| Dead End | `py -3 tools\import_campaign.py "<your Downloads folder>\wolfman-MC2X-DEE.exe"` |
| Driftwood | `py -3 tools\import_campaign.py "<your Downloads folder>\wolfman-MC2X-DWE.exe"` |
| Houdini Project | `py -3 tools\import_campaign.py "<your Downloads folder>\wolfman-MC2X-HPE.exe"` |
| Mother's Clan | `py -3 tools\import_campaign.py "<your Downloads folder>\wolfman-MC2X-MCE.exe"` |
| Rebirth of the White Company | `py -3 tools\import_campaign.py "<your Downloads folder>\wolfman-MC2X-RWC.exe"` |
| TCE: Dark Rain, Pictures of a Rebellion, TangoMaster | `py -3 tools\import_campaign.py "<your Downloads folder>\wolfman-MC2X-TCE.exe"` |
| UpRise | `py -3 tools\import_campaign.py "<your Campaigns folder>\MC2X-URE-G"` |
| TangoMaster standalone edition | `py -3 tools\import_campaign.py "<your Campaigns folder>\MC2X-TME-G"` |
| REAP | `py -3 tools\import_campaign.py "<your Campaigns folder>\MC2X-REAP"` |
| REAP3 | `py -3 tools\import_campaign.py "<your Campaigns folder>\MC2X-REAP3"` |
| Corona Crisis / design test missions | `py -3 tools\import_campaign.py "<your Campaigns folder>\MC2X"` |
| Original Magic Exodus (campaign and `mc2_patch.exe` in one separate install) | `py -3 tools\import_campaign.py "<your Campaigns folder>\Magic-Exodus"` |
| Magic unofficial expansion (full separate install) | `py -3 tools\import_campaign.py "<your Campaigns folder>\Magic-Expansion"` |
| Legacy Dark Rain | `py -3 tools\import_campaign.py "<your Downloads folder>\Magic_MC2_archive\DarkRain"` |
| Legacy Pictures of a Rebellion | `py -3 tools\import_campaign.py "<your Downloads folder>\Magic_MC2_archive\PicturesOfARebeliion"` |
| Legacy TangoMaster | `py -3 tools\import_campaign.py "<your Downloads folder>\Magic_MC2_archive\TangoMaster"` |

If your game folder has `import-campaign.bat`, you can drag a ZIP or folder onto it instead, or double-click it and paste the path without quotes. It changes to the game folder itself, so an `innoextract.exe` beside it is found. Read the result before you close the window.

### 4. Start the campaign

Start the game, open **New Campaign** and pick the imported campaign. The **Game Rules** screen that follows starts it. No restart is needed after an import.

## How it works

The importer reads the download, checks that the first mission's `.fit` and `.pak` files are there, and writes a mod folder named after the campaign, such as `mods\<campaign-name>-<8 hex digits>\`, with a `.campaign-import.json` receipt. It prints a summary like this:

```json
{
  "status": "installed",
  "mod": "<campaign-name>-<8 hex digits>",
  "campaigns": [ ... ]
}
```

Importing the same download again prints `"status": "unchanged"` and makes no second copy. A different version of the same campaign, or an import folder you edited, is refused.

You can also drop an extracted campaign folder straight into `mods\`. When the game starts and finds a folder in `mods\` with neither a `mod.json` nor a `.campaign-import.json`, it runs `tools\import_campaign.py --auto` in the background and writes its output to `campaign-auto.log`. The command line is then only needed for `.exe` installers or to see the result yourself.

## Check it worked

- The command prints `"status": "installed"` or `"status": "unchanged"`, and exit code 0.
- A new folder with a `.campaign-import.json` file is in `mods\`.
- The campaign is in the **New Campaign** list.

## Best practices

**Do**
- Import `MCOsetup628.exe` and `MC2X-CVE-G` before the campaigns that need them.
- Keep your original downloads; the importer reads them and never changes them.
- Before you replace a campaign with a new version, back up your saves and move that campaign's folder out of `mods\`.

**Don't**
- Don't install an old campaign over this game's folder or over another campaign.
- Don't delete a compatibility base while an imported campaign still uses it.
- Don't import a story outline or a patch without its full campaign; it is not a complete download. A lone mission from the Single Missions list is installed by hand, as described above.

**Debugging**
- `Import failed: ...` names the missing file and the download it should come from. Download or extract that file again. If the missing file is compatibility content, import the full `MCOsetup628.exe` (Omnitech) or `MC2X-CVE-G` (Wolfman) first.
- `Expected a ZIP or campaign folder ...` on an `.exe`: innoextract is not on PATH or beside `mc2.exe`.
- `Refusing to replace unmanaged mod: ...`: a folder with the same name exists without a receipt. Move it out of `mods\`.
- A campaign dropped into `mods\` did not appear: read `campaign-auto.log` in the game folder.

## Install a single mission from the Single Missions list

The Single Missions list also shows missions from the mc2x.net catalogue that are **not installed** (the row says `not installed, opens the web page`). **OK** on such a row only opens the download page; the download is a Windows installer that the importer cannot open, and you must not run it. Install the mission by hand:

1. Download the installer from the page into a new, empty folder. Do not run it.
2. Open it with cicdec (https://github.com/Bioruebe/cicdec/releases), the way [release-campaigns.md](../release-campaigns.md) does: `cicdec.exe "<installer>.exe" "<new empty folder>"`. Add `-v 24` if cicdec cannot find the version.
3. Copy the mission folder from the result into `mods\` in the game folder. **Name it as the list does, not as the installer does.** The list's name is the `mod_id` of that row in `data\defs\ui\mc2x_catalogue.json`: the installer's name with spaces changed to `_` (`1 Hour 2 Fame` becomes `1_Hour_2_Fame`). 42 of the 61 listed names differ from the installer's name this way.
4. Import the MC2X compatibility base first (step 2 above); every listed mission needs `mc2x-compat`.
5. Start the game. A row whose `mods\<name>` folder exists is shown as installed and loads like any other mission.

## Limits

- The importer checks the files the first mission needs, not every model or script in every mission.
- 7z and RAR downloads must be extracted by hand first.
- Some editions in the table could not be downloaded for testing; a row in the table is not a claim that the edition works. Check the [campaign status table](campaign-import-status.md).

## Verification

This page was checked against `tools\import_campaign.py` and the game's start-up code: the requirements check, the innoextract lookup, the `installed` and `unchanged` results and the background `--auto` import were read in the source. The imports themselves were not rerun for this rewrite; the [campaign status table](campaign-import-status.md) records which campaigns were imported and played.

## Related

- [campaign-import-status.md](campaign-import-status.md): which campaigns were tested, and how far
- [modding-guide.md](../modding-guide.md): how mods are laid out and switched on
- [howto/add-a-campaign.md](../howto/add-a-campaign.md): make your own campaign
