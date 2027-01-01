<!-- doc-status: current | reviewed:2026-12-03 -->
# MechCommander 2 (Vulkan remaster) — Starter Guide

A modernized, Vulkan build of MechCommander 2 that plays the original campaign plus a
large library of community campaigns (MC2X / MCO). This guide takes you from download to
playing, and is honest about what works and what isn't fully verified yet.

---

## 1. Get the game

**What you need:** Windows 10 or 11 (64-bit) and a graphics card with a current Vulkan 1.2 driver. 6 GB of video
memory is advised; with 4 GB use High up to 1440p, with 2 to 3 GB use Low at 1080p, with integrated graphics use Low and
have 16 GB of RAM. About 18 GB of free disk space while unpacking. Linux and Apple Silicon Macs: experimental packages
on the same page.

**Which files**, all from the [latest release](https://github.com/ThranduilsRing/mc2-vulkan-remastered/releases/latest),
extracted in this order into ONE new, empty folder (not Program Files, not OneDrive):

| Order | File | |
|---|---|---|
| 1 | `mc2-base-pt1.zip` | needed |
| 2 | `mc2-base-pt2.zip` | needed |
| 3 | `mc2-campaigns-pt1.zip`, `mc2-campaigns-pt2.zip` | 33 community campaigns, optional |
| 4 | `mc2-update-0.2.5.zip` | needed, always last; replace files when asked |

Later updates: **UPDATE** in the main menu.

**Windows may say "Windows protected your PC".** The program is not signed yet. Choose **More info**, then **Run anyway**,
but only for a file from the page above; `SHA256SUMS.txt` there lets you check it.

**Where your saves are:** in your user folder, `.mechcommander2\savegame` (type `%USERPROFILE%\.mechcommander2\savegame`
into the Explorer). Options and mods are in the game folder. **To remove the game**, delete the game folder; delete
`.mechcommander2` too only if you no longer want your saves.

> You only need the base build to play **stock** MC2. Community campaigns are added with the
> portable **Import CLI** (section 4).

---

## 2. Launch

- Run **`mc2.exe`**. The first start prepares the shaders and takes longer than later ones. Then the main menu opens. **New Campaign** lists the stock and
  installed campaigns; its Game Rules screen picks add-ons and cheats. Starting a
  campaign from another mod switches to it without a restart.
- Open **Options** for graphics and display settings.

---

## 3. Settings (before you play)

- **Options > Graphics** — **Resolution**, **VSync**, **Frame rate limit** and **Shadow quality**.
  Pick your monitor resolution; limit the frame rate if you want quieter fans.
- **Cheats** — optional, in the **MODS** column of Game Rules: **Infinite money** and **Salvage everything**.

> Tip: the 3D scene renders at your window's own aspect ratio; widescreen reports are
> tracked in issue #45 (see section 7).

---

## 4. Import a community campaign

1. Have the original campaign installed somewhere (a normal MC2 / MC2X / MCO install — the
   folder that contains `data/` and/or the `.fst` archives).
2. Install Python 3.14 or newer and Pillow (`py -3 -m pip install Pillow`).
3. From the game folder run `py -3 tools/import_campaign.py "SOURCE" --deploy .`.
   Linux and macOS: use `python3` in place of `py -3`. Ctrl+C cancels. Read warnings and missing-file counts before playing.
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

**Joystick / HOTAS (experimental).** Options, CONTROLS page, row "JOYSTICK / HOTAS (EXPERIMENTAL)": switch it ON and
bind turn, aim up/down, torso twist, throttle (a lever: back = stop, forward = full run) and the buttons by moving the
axis or pressing the button. It adds to keyboard and mouse in pilot mode only (a hat on the stick twists the torso);
set leg steering to Keys to turn the legs with the stick. We had no real stick, throttle or pedals to test with, only
SDL's virtual devices: please report the device name and what went wrong.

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
- **Widescreen**: the 3D scene renders at the window's native aspect ratio. The HUD is centred on
  screens wider than 16:9. Remaining reports are tracked in issue #45.
- **MC2X string tables**: a few imported MC2X campaigns can show `<missing-string>` labels
  for some names/stat text (string-overlay stage in progress). Gameplay unaffected.
- **MechCommanderOmnitech & some MC2X campaigns**: a couple don't auto-advance under the
  test harness but boot and play normally when driven by hand.
- **MC2-Exodus** ships corrupt mission scripts. It can crash on certain
  missions; save before each one.
- Per-mission cosmetic issues on a few older mod maps (magenta dirt roads,
  transition-seam bleed) noted but not blocking.

---

## 8. Troubleshooting

- **Black terrain on a campaign** → that campaign is missing its colormaps. Re-import it
  (section 4) from its original install.
- **Generic/wrong mech icons** → re-import the campaign (its icon atlas wasn't carried in).
- **A campaign crashes on mission load** → MC2-Exodus has broken scripts of its own and
  can crash. For any other campaign, please report the crash.
- **The import tool can't find the game** → pass `--deploy <folder>`, the folder that holds `mc2.exe`.
- **Stale after an update** → close the game fully before re-deploying/importing (a running
  `mc2.exe` can't be overwritten).
