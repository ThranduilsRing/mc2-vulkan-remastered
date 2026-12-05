# Release campaign inventory

Set `MC2_CAMPAIGN_SOURCES` to a directory containing the original inputs under
the paths below. Extract the Omnitech installers with innoextract and the Wolfman
Clickteam installers with cicdec into the named directories. Use `cicdec -v 24`
for the WRC and TCE installers. Use the original
installed content for the named base folders. The release builder runs the
campaign importer against a disposable copy of stock gamedata and packages the
selected campaign FITs and their compatibility dependencies. Each source size
refers to the original download, or the encompassing archive where indicated.

The first table is also the release selection. Keep the source and FIT columns
in backticks. Source dates use the original campaign content or readme.

| Prepared source path | FIT stem | In-game title | Author | Original source and size | Campaign redistribution terms |
| --- | --- | --- | --- | --- | --- |
| `MechCommanderOmnitech` | `campaign` | Exodus (Omnitech, 2012-08) | Vlada "Magic" Stevanovic | MCOsetup628.exe, 455,631,776 B | MCO |
| `MechCommanderOmnitech` | `mw2mercs` | MechWarrior 2 Mercenaries (Omnitech, 2014-11) | Vlada "Magic" Stevanovic | MCOsetup628.exe, 455,631,776 B | MCO |
| `MC2X-CVE-G` | `main_campaign` | Carver V (MC2X, R08) | Microsoft / FASA; Wolfman (MC2X edition) | MC2X-CVE-G.exe, 1,035,539,884 B | Wolfman |
| `MCO-Carver5` | `carver v original` | Carver V (Omnitech, 2002-01) | Microsoft / FASA; Omnitech team | Carver5OForMCOsetup.exe, 53,038,416 B | MCO |
| `MC2-Exodus` | `exodus` | Exodus (MC2, v1.1) | Vlada "Magic" Stevanovic | Exodus_Campaign_11.exe in Magic_MC2_archive.zip, 49,120,406 B shared | informal community norm: release with attribution |
| `MC2-MagicExpansion` | `campaign` | Magic Expansion (MC2, 2003-07) | Vlada "Magic" Stevanovic | Magic_MC2_archive.zip, 49,120,406 B shared | informal community norm: release with attribution |
| `MC2X-REAP3` | `reap3_campaign` | REAP3 (MC2X, R66) | Wolfman | MC2X-REAP3-G.exe, 1,077,278,503 B | Wolfman |
| `CarverVRedux.2/app` | `carver5redux` | Carver V - Marik Intervention (Omnitech, v2) | The extracted installer gives no author (attribution to verify) | CarverVRedux.2.exe, 130,633,798 B | informal community norm: release with attribution |
| `ClanEagleForMCOsetup/app` | `eagle_2.01` | Clan Eagle (Omnitech, v2.01) | TopAce | ClanEagleForMCOsetup.exe, 19,924,052 B | MCO + adaptation note |
| `ClanWarsForMCOsetup/app` | `clan wars` | Clan Wars (Omnitech, 2015-07) | nicosuave | ClanWarsForMCOsetup.exe, 12,071,849 B | MCO |
| `DayOfHeroesForMCOsetup.1/app` | `day of heroes` | Day of Heroes (Omnitech, v3) | MCO team (installer publisher, attribution to verify) | DayOfHeroesForMCOsetup.1.exe, 17,230,421 B | informal community norm: release with attribution |
| `DesertFoxForMCOsetup/app` | `desertfox` | Desert Fox (Omnitech, 2003-09) | Mechlab | DesertFoxForMCOsetup.exe, 4,494,352 B | MCO + adaptation note |
| `LaskosLegionForMCOsetup/app` | `laksos legion` | Lasko's Legion (Omnitech, 2011-07) | Mechlab | LaskosLegionForMCOsetup.exe, 13,777,149 B | MCO + adaptation note |
| `MercStarForMCOsetup/app` | `mercenarys star` | Mercenary's Star (Omnitech, 2012-10) | Mechlab | MercStarForMCOsetup.exe, 6,293,987 B | MCO + adaptation note |
| `VolstandForMCOsetup/app` | `volstand` | The Liberation of Volstand (Omnitech, 2012-08) | Head Hunter 001 | VolstandForMCOsetup.exe, 9,627,615 B | MCO + adaptation note |
| `WolfDragoonsForMCOsetup/app` | `wolfsdragoons` | Wolf's Dragoons (Omnitech, 2011-05) | Mechlab | WolfDragoonsForMCOsetup.exe, 26,740,083 B | MCO + adaptation note |
| `borderworlds-v1.4/mc2_DarkGray_Borderworlds/mc2x` | `campaign_dark_gray_borderworlds` | Dark Gray - Border Worlds (MC2X, v1.4) | Till 'rollin' Maginot and Hiaz | mc2_DarkGray_Borderworlds_v1.4.zip, 441,880,474 B | informal community norm: release with attribution |
| `driftwood-r03` | `main_campaign` | Driftwood (MC2X, R03) | Wolfman | MC2X-DWE-G.exe, 866,196,768 B | Wolfman |
| `mothers-clan` | `main_campaign` | Mother's Clan (MC2X, R05) | Wolfman | MC2X-MCE-G.exe, 717,589,234 B | Wolfman |
| `reap-original` | `reap_campaign` | REAP PMC Projects (MC2X, R52) | Wolfman | MC2X-REAP-G.exe, 888,902,805 B | Wolfman |
| `reap2` | `reap2_campaign` | REAP2 (MC2X, R55) | Wolfman | MC2X-REAP2-G.exe, 1,143,650,361 B | Wolfman |
| `wolfman-MC2X-DEE` | `campaign` | Dead End (MC2X, Revision 06) | Wolfman | wolfman-MC2X-DEE.exe, 437,836,717 B | Wolfman |
| `wolfman-MC2X-HPE` | `campaign` | The Houdini Project (MC2X, Revision 02) | Wolfman | wolfman-MC2X-HPE.exe, 367,175,023 B | Wolfman |
| `wolfman-MC2X-RWC` | `campaign` | Rebirth of the White Company (MC2X, Revision 04) | StarFox and Wolfman | wolfman-MC2X-RWC.exe, 321,278,407 B | Wolfman |
| `tce-v24` | `campaign` | Dark Rain (MC2X TCE, Revision 03) | Wolfman | wolfman-MC2X-TCE.exe, 506,624,279 B | Wolfman |
| `tce-v24` | `mc2xtest1` | Pictures of a Rebellion (MC2X TCE, Revision 03) | Wolfman | wolfman-MC2X-TCE.exe, 506,624,279 B | Wolfman |
| `tangomaster` | `main_campaign` | TangoMaster (MC2X, Revision 05) | Wolfman | wolfman-MC2X-TME-G.exe, 666,117,138 B | Wolfman |
| `uprise` | `main_campaign` | Uprise (MC2X, Revision 01) | Wolfman | wolfman-MC2X-URE-G.exe, 905,471,982 B | Wolfman |
| `wrc-v24` | `main_campaign` | Warlords of the Rim Colonies (MC2X, Revision 05) | Wolfman | wolfman-MC2X-WRC-G.exe, 868,949,905 B | Wolfman |
| `DarkRain` | `dark rain_campaign` | Dark Rain (legacy MC2, 2006-01) | Wolfman | Magic_MC2_archive.zip, 49,120,406 B shared | informal community norm: release with attribution |
| `PicturesOfARebeliion` | `pictures of a rebellion` | Pictures of a Rebellion (legacy MC2, Revision 3) | Wolfman | Magic_MC2_archive.zip, 49,120,406 B shared | informal community norm: release with attribution |
| `TangoMaster-legacy` | `tangomaster_campaign` | TangoMaster (legacy MC2, Revision 03) | Wolfman | Magic_MC2_archive.zip, 49,120,406 B shared | informal community norm: release with attribution |
| `Keid-V` | `ycr` | Young Clan Rebellion (Keid V, 2026-06) | SirRunOn | Keid V.zip, 15,538,202 B | informal community norm: release with attribution |

**MCO** quotes from `MCO EULA.txt` and `MCO EULA campaigns.txt`.

> * Sell, rent, lease, or use the program or any part thereof in any commercial context.
> * Remove, disable or circumvent any proprietary notices or labels contained on or within the Program.

The quoted bullets follow the heading “YOU SHALL NOT”. The included Microsoft
Shared Source licence also states, “Microsoft grants you a limited,
non-exclusive, worldwide, royalty-free copyright license to use, reproduce and
distribute the Art Assets on a non-commercial basis only.”

**Adaptation note** from the identified MCO campaign readmes.

> All files are changed without permission from original author(s).
>
> If the original author(s) think that this is inappropriate, we will remove
> the campaign and download link to this campaign.

**Wolfman** quotes from the MC2X readmes. The newer editions substitute the
package name for “wolfman-MC2X”.

> wolfman-MC2X is for non-commercial enterprise only !
>
> Read Microsoft's Shared Source Limited Permissive License for use of MechCommander® 2 carefully.

## Copies and editions

| Group | Copies found | Selection and evidence |
| --- | --- | --- |
| Exodus | Stock v1.1, Omnitech 628, three MCOsetup628 downloads, installed exodus-dca4afc8 and exodus-fdb13205, raw mcosetup628(1) | Keep stock and Omnitech editions. The stock readme says patched to 1.1 in June 2002. The Omnitech FITs date to 2012 and 2014 and include a distinct Mercenaries campaign. |
| Carver V | Stock game, Magic Expansion, MCO Carver5 original, Marik Intervention, MC2X CVE-G, MC2R Carver V Enhanced archives | Keep the selected compatibility editions and the base stock entry. The MC2R Enhanced archives are remaster development inputs, owner to confirm. |
| Driftwood | Older MC2X-DWE, installed MC2X-DWE and driftwood-560360be, full DWE-G downloads | Keep DWE-G R03. Its February 2020 readme identifies the revised 20-mission campaign. |
| Mother's Clan | Older MC2X-MCE, installed MC2X-MCE and mother-s-clan-f4fe2232, full MCE-G | Keep MCE-G R05, explicitly revised in the October 2018 readme. |
| TangoMaster | Magic archive Revision 03, installed TangoMaster, TCE, standalone TME-G and installed tangomaster-6ecc13d3 | Keep the legacy MC2 build and standalone MC2X build. Prefer the later standalone MC2X package over the TCE entry, owner to confirm. |
| Dark Rain and Pictures of a Rebellion | Magic archive, installed DarkRain and PicturesOfARebeliion, standalone installers, TCE entries | Keep the legacy MC2 and MC2X TCE editions. Prefer the supplied Magic archive and TCE sources, owner to confirm. |
| Metropolitan | MC2X CVE-G, DEE tutorial, HPE tutorial, MCE test FIT, Border Worlds test FIT, several generated Test Mission Collection FITs, and MC2X design builds | Exclude test campaign entries from New Campaign. Keep mission assets where the selected importer includes them. |
| Desert Fox | DesertFoxForMCOsetup, raw desertfoxformcosetup, and desert-fox-478ca2f8 | Keep one import from the installer. Same campaign FIT stem and 2003-09 source FIT date. |
| REAP | REAP-G, REAP2-G, REAP3-G, installed reap-pmc-projects, reap2 and reap3 | Keep all three campaigns. Their source FITs start different missions, reap01, m01 and reap3m01. |

BattleTech 2018 and MW5 content is outside the release. Sample mods, probes,
test campaign entries and raw source installs stay out of the campaign ZIPs.
The stage packages each selected campaign's imported compatibility dependency.

## Duplicate assets removed in the release cut

| Duplicate | Shipped copy | Bytes saved | Provider check |
| --- | --- | ---: | --- |
| Root FST archives | `paks/stock.mc2pak` | 262,442,831 | The release copies the active stock pak unchanged. The cut checks each FST source fingerprint and member inventory against that pak. |
| Loose pak overrides identical to stock | `paks/stock.mc2pak` | 0 | The cut checks matching paths by size and SHA-256. This cut found no identical override to remove. |
| Disk files identical to pak members | Base paks | 51,946,300 | The cut compares size and SHA-256 across the pak providers before omitting the disk copy. |
| Campaign files identical to base content | Base pak or remaining base file | 43,464,200 | The cut compares SHA-256 with the base and any other bundled campaign copies at the same path before omitting the campaign copy. |

A native importer would need the legacy archive readers, campaign conversion,
compatibility builders, validation and safe installation now supplied by the
Python tooling. The release build still needs the importer and Pillow. Players
only need them to auto-import additional raw campaigns.

## Content warnings and their causes

`tools/campaign_content_check.py <mods dir> --base <stock data/objects>` lists the engine's two load-time content
warnings for every campaign without launching the game. The importer then repairs each campaign it imports, inside that
campaign only (`repair_chassis_refs`):

| Warning | Cause | Importer rule |
| --- | --- | --- |
| missing variant (Clan Eagle, Clan Wars, Volstand, Wolf's Dragoons) | The campaign was written for the Omnitech base, whose chassis tables of stock-named mechs (Atlas, Vulture, Hollander and others) carry more variants than the stock game's. The MCO compatibility layer only carries the mechs stock lacks. | The campaign receives the Omnitech chassis table when it has the referenced variants. |
| missing variant (MC2X campaigns: Rommel, Jenner IIC, HFD Elemental) | The original download has no such variant either; the engine already uses variant zero. | The mission reference becomes variant zero, so the load is silent and identical. |
| orphan ammo 205 (Clan Wars, Eagle, Day of Heroes, Desert Fox, Lasko, Mercenary's Star, Volstand, Wolf's Dragoons) | Omnitech chassis carry Machine Gun ammo, but the stock component table the MCO layer runs on retired the Machine Gun (row 105), so the ammo has no weapon and the engine already zeroes it. | The ammo item becomes an empty slot. |

Open: the MCO layer runs on the stock component table, so Omnitech-only components (Machine Gun, double heat sinks,
several launchers) stay retired. Carrying the Omnitech table would restore them but changes every MCO campaign.
