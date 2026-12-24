<!-- doc-status: current | reviewed:2026-12-03 -->
# MechCommander 2 (Vulkan remaster) — Starter Guide

A modernized, Vulkan build of MechCommander 2 that plays the original campaign plus a
large library of community campaigns (MC2X / MCO). This guide takes you from download to
playing, and is honest about what works and what isn't fully verified yet.

---

## 1. Get the build

- Download `mc2-base-pt1.zip` and `mc2-base-pt2.zip` from the [0.1.4 page](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/tag/vulkan-0.1.4)
  and the update from the [latest release](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest).
  Extract the base zips into one empty folder, then the update last. The result contains `mc2.exe`, `data/`,
  `mods/`, and `shaders/`.
- Windows 64-bit only for 0.2.0; Linux and macOS stay on 0.1.4. A GPU and current driver supporting **Vulkan 1.2** with the required
  features (see the Requirements section of RELEASE_README.md) are needed; there is no
  OpenGL fallback.
- Unzip somewhere with a real path (avoid OneDrive/temp). The folder is self-contained.

> You only need the base build to play **stock** MC2. Community campaigns are added with the
> portable **Import CLI** (section 4).

---

## 2. Launch

- Run **`mc2.exe`**; it opens the main menu. **New Campaign** lists the stock and
  installed campaigns; its Game Rules screen picks add-ons and cheats. Starting a
  campaign from another mod switches to it without a restart.
- Open **Options** for graphics and display settings.

---

## 3. Settings (before you play)

- **Graphics…** — Display resolution, **Enable VSync**, **Limit frame rate** / Frame Rate
  cap, and **Crisp near shadows**. Pick your monitor resolution; cap the frame rate if you
  want quieter fans.
- **Engine Options…** — runtime feature toggles (these are `options.cfg` keys, see `Gates/preferences_cfg.h`; the `MC2_*` environment gates are developer kill-switches).
  Defaults are safe; leave them unless you know what you're changing.
- **Cheats** — optional. `Infinite money` and `Salvage all` for a relaxed/sandbox run.

> Tip: the 3D scene renders at your window's own aspect ratio; widescreen reports are
> tracked in issue #45 (see section 7).

---

## 4. Import a community campaign

1. Have the original campaign installed somewhere (a normal MC2 / MC2X / MCO install — the
   folder that contains `data/` and/or the `.fst` archives).
2. Install Python 3.14 or newer and Pillow (`py -3 -m pip install Pillow`).
3. From the game folder run `py -3 tools/import_campaign.py "SOURCE" --deploy .`.
   Linux: use `python3` in place of `py -3`. Ctrl+C cancels. Read warnings and missing-file counts before playing.
4. Start the game: the new campaign appears under **New Campaign**.
   Legacy installer EXEs must first be extracted/installed into a separate source folder.

After importing, open **New Campaign** again and start the campaign. Black terrain means a mission is
missing its colormap; import that campaign again from its original install.

---

## 5. Play

1. Main menu -> **New Campaign**, pick a campaign.
2. (Optional) toggle add-ons and cheats on the Game Rules screen.
3. Click **Launch**.
   Before you start a second campaign, save the first one under your own name.
4. In the Mech Bay: buy/assemble your lance, assign pilots, and **Launch Mission**. Support
   vehicles and copters auto-receive a vehicle pilot (they don't consume a roster
   mech-pilot), so they don't block launch.

---

## 6. What to expect

- The stock campaign; with both campaign archives also 33 community campaigns (MC2X and MCO).
- Modernized rendering: tessellated PBR terrain, dynamic shadows, post-processing, HDRI
  skies. Original gameplay/missions intact.

---

## 7. What is NOT verified / known limitations

These are cosmetic or edge-case items — campaigns are playable despite them:

- **Pilot-ready (deploy) screen skill/rank icons** can render at the wrong scale on some
  imported campaigns (a fit/atlas-geometry mismatch). The AVAILABLE-PILOTS list icons are
  fixed; the deploy-screen ones are still being addressed. Pilots/skills function correctly
  — only the icon art may look off.
- **Widescreen**: the 3D scene renders at the window's native aspect ratio (set
  `MC2_CAMERA_ASPECT_NATIVE=0` for the old stretched 4:3 look). The HUD is centred on
  screens wider than 16:9. Remaining reports are tracked in issue #45.
- **MC2X string tables**: a few imported MC2X campaigns can show `<missing-string>` labels
  for some names/stat text (string-overlay stage in progress). Gameplay unaffected.
- **MechCommanderOmnitech & some MC2X campaigns**: a couple don't auto-advance under the
  test harness but boot and play normally when driven by hand.
- **MC2-Exodus** ships corrupt mission scripts. It needs the opt-in flag
  `MC2_ABL_SKIP_ERRORED_MODULES=1` (skips the broken script) to run cleanly; without it, it
  can crash on certain missions. All other campaigns run with this flag **off** (the
  default) — leaving it off preserves working campaign AI.
- Per-mission cosmetic issues on a few older mod maps (magenta dirt roads,
  transition-seam bleed) noted but not blocking.

---

## 8. Troubleshooting

- **Black terrain on a campaign** → that campaign is missing its colormaps. Re-import it
  (section 4) from its original install.
- **Generic/wrong mech icons** → re-import the campaign (its icon atlas wasn't carried in).
- **A campaign crashes on mission load** → if it's Exodus (or a campaign with known-corrupt
  scripts), set `MC2_ABL_SKIP_ERRORED_MODULES=1`. Otherwise capture the crash and report.
- **The import tool can't find the game** → pass `--deploy <folder>`, the folder that holds `mc2.exe`.
- **Stale after an update** → close the game fully before re-deploying/importing (a running
  `mc2.exe` can't be overwritten).
