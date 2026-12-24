<!-- doc-status: current | reviewed:2026-12-08 -->
# Example mods

Each folder here holds a small, complete data mod (`mod/`) and a task page (`README.md`) that explains it. They are in the source checkout only, not in the modkit. Every example installs as a normal mod under `<game>/mods/<id>/` and is started with `MC2_ACTIVE_MOD`; none of them edits the game folder. Read [getting-started.md](getting-started.md) first; it sets up a mod and shows the log lines every page uses.

The task pages in [docs/howto](../../howto/README.md) cover several of the same jobs with samples that were run in the game. Where both exist, the line under each example says which one to start with.

## Concepts

- **Variant or mesh.** A new loadout of a stock mech is a table edit ([variant-add](variant-add/README.md)). A new look is a model import ([mech-import](mech-import/README.md)). They are separate and can be combined.
- **Whole files.** Each example ships whole stock files with its changes. Two mods that ship the same file cannot be combined.
- **Not listed in the menus.** Every example's `mod.json` says `"type": "campaign"`, but none ships a campaign file, so the game's menus list none of them. Start each with `set MC2_ACTIVE_MOD=<id>`.

## The examples, easiest first

| # | Example | Mod id | What it changes | First time? Start with |
|---|---|---|---|---|
| 1 | [texture-override](texture-override/README.md) | `hello-texture-sound` | The cursor texture and a music track | [replace-a-texture.md](../../howto/replace-a-texture.md), [add-a-sound.md](../../howto/add-a-sound.md) |
| 2 | [weapon-edit](weapon-edit/README.md) | `weapon-edit-example` | The PPC's damage, one cell of `compbas.csv` | [add-a-weapon.md](../../howto/add-a-weapon.md) |
| 3 | [weapon-add](weapon-add/README.md) | `weapon-add` | A new weapon in a free `compbas.csv` row, with its name | [add-a-weapon.md](../../howto/add-a-weapon.md) |
| 4 | [mission-edit](mission-edit/README.md) | `mission-edit-example` | Time limit, resource points, an objective and enemy colours of mission 1 | [add-a-mission.md](../../howto/add-a-mission.md) |
| 5 | [variant-add](variant-add/README.md) | `variant-add-example` | A fourth Atlas variant | Part 1 of [add-a-mech.md](../../howto/add-a-mech.md) |
| 6 | [building-import](building-import/README.md) | `building-import` | The hangar drawn as a glTF box | [replace-a-texture.md](../../howto/replace-a-texture.md) for a new look without a new shape |
| 7 | [tree-import](tree-import/README.md) | `tree-import-example` | The `oak1` tree drawn as a glTF leaf card | [add-a-tree.md](../../howto/add-a-tree.md) |
| 8 | [mech-import](mech-import/README.md) | `mech-import-example` | The Warhammer drawn as a glTF placeholder | Part 2 of [add-a-mech.md](../../howto/add-a-mech.md) |
| 9 | [imgui-editing](imgui-editing/README.md) | `imgui-tuning-demo` | Tuned exposure and shadows for mission 1, saved from the in-game panels | [visual-tuning-profiles.md](../../visual-tuning-profiles.md) |

Examples 6 to 8 need extra variables only for their logs (`MC2_MODOVERRIDE_TRACE`, `MC2_DIAG_TAGS`, both with `MC2_DEV=1`); example 8 also needs `MC2_DEV=1` and `MC2_ASSIMP_MECH_IMPORT=1`, because its `mod.json` does not declare `imported_mechs`.

## Verification

- On 2026-12-08 every `mod/` folder was packed with `mc2mod.py pack` and checked with `verify-lite`; the hashes match the ones on each page, and `texture-override/dist/` matches its folder.
- The scripts that make the example files (`recolor_cursor.py`, `make_chime.py`, and the three `.glb` generators) were run; each gave files identical to the committed ones.
- The table and `.fit` payloads were compared with `paks/stock.mc2pak` of a current install; each differs only where its page says.
- None of the examples was run in the game for this review.

## Related

- [getting-started.md](getting-started.md): mod folders, packing and log lines.
- [mechanism-map.md](mechanism-map.md): where the game reads each kind of data.
- [docs/howto](../../howto/README.md): task pages with samples run in the game, including [add-a-campaign.md](../../howto/add-a-campaign.md) for a campaign of your own.
