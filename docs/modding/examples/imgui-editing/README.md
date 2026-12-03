<!-- doc-status: current | reviewed:2026-12-03 -->
# Example: Live-Tuning With the In-Game ImGui Panels

> **AVAILABILITY**
> - **Classification: this is a LIVE-TOOLS tutorial, not a distributable mod.** Parts 1 and 3 (tuning + persisting) produce one small `data/`-tree file you *can* ship inside a mod overlay. Part 2 ("add your own panel") is C++ engine-source work — it needs a rebuild and **cannot** ship as a `.mc2mod` package at all. See [`getting-started.md`](../getting-started.md) §1 for the data-mod-vs-engine-source distinction.
> - **Works on:** this checkout, **provided `mc2.exe` was built with `-DMC2_IMGUI=ON`** (the CMake option `MC2_IMGUI` in the top-level `CMakeLists.txt` defaults **OFF**; the editor requires it ON). If your own build was configured without that flag, every hotkey in this doc is a no-op and there's nothing to fix on the data side — you need a different build.
> - **Runtime gates (both read through the gate table, both default ON — you only ever need to set them to `0` to turn something off):**
>   - `MC2_IMGUI` — master runtime switch for the whole ImGui layer (`GuiRuntime/GuiRuntime.cpp`). Unset or non-`"0"` = on.
>   - `MC2_IMGUI_INSPECTOR` — gates the Object Inspector (`GuiRuntime/EditorInspector.cpp`). Unset or non-`"0"` = on. (If you've seen other docs say this one is opt-in/off-by-default, that's wrong: the gate-table row is `Lead0Kill`, default true.)
> - **Hotkeys** (work in the live game, `mc2.exe` — not editor-only): `Ctrl+Shift+G` Graphics Options (and the **GPU Passes** window), `Ctrl+Shift+I` Object Inspector, `Ctrl+Shift+F` Renderer Features, `Ctrl+Shift+P` Frame Inspector, `Ctrl+Shift+T` Tune Mode, `Ctrl+Shift+LMB` pick an object for the inspector.
> - **Two unrelated gates sometimes confused with this feature:** `MC2_EQUIPMENT_ADD` and `MC2_UNIT_PROFILE_DATA`. They exist in the gate table but are experimental, default off, and have nothing to do with ImGui; mentioned here only because stray copy-paste from other example docs is an easy mistake.

Prerequisite reading: [`getting-started.md`](../getting-started.md) (mod folder anatomy, `MC2_ACTIVE_MOD`, the in-game mod picker, `mc2mod.py`) and [`mechanism-map.md`](../mechanism-map.md) (this doc's row is "In-game debug UI" near the bottom).

---

## Part 1 — Using the shipped panels to preview/tune your mod live

### 1.1 Open the panels

1. Launch `mc2.exe` (with or without a mod active — the panels work in both base game and any mod, since they're pure engine UI, not `data/`-tree content) and get into a mission.
2. Press **`Ctrl+Shift+G`** — opens **Graphics Options**. This is the big one: 16 collapsing sections covering water quality, ground lighting, post-process, terrain, draw packets, render passes, terrain tuning, static-prop tuning, mechs, water, VFX tuning, HUD, a GBuffer readiness readout, an env-gate readout, debug overlays, and the Visual Tuning Profile controls you'll use in 1.3.
3. Press **`Ctrl+Shift+F`** — opens **Renderer Features**, a standalone read-only table of every `RenderCore::kFeatureTable` entry (`RenderCore/RendererFeatureRegistry.h`, generated from the gate table): feature id, its env var, default state, and live status. Hover a feature name for its one-line doc string. The same window hosts the scene debug view (Lit, Untextured, Albedo only, Normals, Lighting only, Wireframe, plus category toggles). The table is *just* a readout — nothing in it is editable, it's for figuring out what a given `MC2_*` var currently controls before you go set it.
4. Aim your cursor at a mech or static prop and press **`Ctrl+Shift+LMB`** — opens the **Object Inspector**, pre-populated with the object under the cursor (render-object handle, world position, mesh/material handles, LOD, and for props a full `MaterialGpu` dump: albedo/normal/metallic-roughness/emissive texture handles + flags + PBR factors). Terrain picks show world position, tile, cell and terrain type (no `RenderWorld` lookup for terrain). There's also a **Copy All** button that formats the whole panel to your clipboard — handy for pasting into a bug report or an asset-cook debugging session.

The windows float independently in the game (docking is an editor-only feature) and stay open until you close them with the same chord or the window's own close button.

### 1.2 Worked example — tuning exposure and terrain look for a mission

This walks through controls that map onto the payload in this folder.

1. Load mission `mc2_01` (or any mission — the technique is identical).
2. `Ctrl+Shift+G` → expand **Post-Process** → drag the **Exposure** slider. The whole scene brightens or darkens live. For shadow softness and the other grade controls, open **Tune Mode** (`Ctrl+Shift+T`): it shows the scene in a central viewport with tunable panels docked around it, and its **Save** writes the same `visual_tuning.json` described below. `Escape` leaves Tune Mode.
3. Back in Graphics Options, expand **Terrain Tuning** (a large collapsed-by-default section). Try:
   - **Phong Smoothing** — flat linear terrain shading versus fully Phong-smoothed. Most visible on hilly ground.
   - **Material Tint Colors** — `ColorEdit3` swatches per surface material (rock/grass/dirt), mixed with the colormap.
   - **Per-Material Tiling** — UV repeat multiplier per material; useful if a replacement texture tiles at the wrong frequency.
4. **What you should see:** the scene reacts the instant you drag a control (no restart, no reload).

### 1.3 Persist your tuning

This is the part that turns a live session into something you can actually ship. **Not every control in the panel persists the same way** — mixing them up is the #1 way to lose your tuning on next launch. Verified by reading `GameOS/gameos/visual_tuning_profile.cpp` and the Graphics Options code directly, not assumed from the UI.

#### Tier A — keys covered by `data/visual_tuning.json` (recommended path)

The **Visual Tuning Profile** section at the bottom of Graphics Options is a file-backed system (`MISSION-VISUAL-TUNING-1`, described in [`docs/visual-tuning-profiles.md`](../../../visual-tuning-profiles.md); that doc's key table lags the code, so treat the code as the reference). Short version:

- The profile is **mod-aware.** `visual_tuning_profile.cpp` reads `data/visual_tuning.json` through the same resolver as every other `data/` asset, so a copy at `mods/<your-id>/data/visual_tuning.json` is picked up when your mod is active (the provider shows as `mod:<owner>` in the log). The older advice that this file bypasses the mod overlay and needs a launch script is obsolete.
- Optionally, `MC2_VISUAL_TUNING_FILE=<path>` names an extra **session** profile that is read after the mounted one and wins over it. It is read at mission load; set it before launch.
- On each mission load the file's `"defaults"` block is applied, then the `"missions".<name>` block. The vocabulary is roughly a hundred keys: `exposure`, `shadowSoftness`, `grade*`, `sun*`, `cloud*`, `atmo*`, `valleyFog*`, `terrainNormal*`, `terrainMat*`, `terrainClass*`, `water*`, `shore*`, VFX and mech strengths, and more. Values are range-checked; unknown keys and invalid values produce diagnostics rather than a crash. The file carries a `schemaVersion` and a `colorContract`. **Any control you dragged that maps to one of these keys is covered; everything else in the panel is not (see Tiers B/C below).**
- Precedence, highest wins: **ImGui live slider > env-var session overrides (for the few keys that have one, e.g. `MC2_WATER_SKYTINT`, `MC2_MECH_SPECULAR_STRENGTH`) > `MC2_VISUAL_TUNING_FILE` > mounted `data/visual_tuning.json` mission block > its defaults block > engine default.**
- Click **Set as Mission Defaults** in the section (it appears once a mission is loaded). It snapshots the current values and writes them into `"missions"."<active mission>"` in the file shown under **File:**, atomically (a `.tmp` file is renamed over the target). **Reset to Profile** re-applies the file; live sliders override it again as you drag.

To turn the result into something shippable:

- **Simple (works):** copy the resulting `data/visual_tuning.json` into `mods/<your-id>/data/visual_tuning.json`. This is the normal whole-file-shadow pattern (per `getting-started.md` §3).
- **Explicit session file (optional):** set `MC2_VISUAL_TUNING_FILE` to your mod's file before launch if you want it to win over a base-game or dependency copy, or to point the save button at a specific path. `launch-with-tuning.py` in this folder's payload does exactly that.

This example's payload (`mod/data/visual_tuning.json` in this folder) is a **hand-trimmed** example — it only lists the 2 keys changed for `mc2_01` (`exposure`, `shadowSoftness`), to keep the example readable. That's legal: any key the file omits falls back to the lower layers, and keys are processed independently. A real **Set as Mission Defaults** click writes the full set of current values — don't be surprised when your own file is much longer than this example's.

#### Tier B — saved to `options.cfg`

A few Graphics Options controls (for example the **Water quality** combos at the top) are saved to the player's `options.cfg` rather than to `visual_tuning.json`. They persist per player, not per mod or mission, and are not shippable in a mod. The in-game mod picker also stores the chosen mod (`ActiveMod`, `ModDeps`) there; the old `launcher_env.json` is migrated into `options.cfg` the first time the game runs.

#### Tier C — session only

Everything else is a plain runtime value the control flips for the current process only: for example **Terrain Draw**, **Terrain Wireframe**, most **Terrain Tuning** controls that are not in the Tier-A vocabulary, **Static Prop Tuning**'s roughness override, and the debug and pass switches in **Render Passes**. The older `MC2_HDR_POST`, `MC2_BLOOM`, `MC2_SSAO` and `MC2_SCREEN_SHADOW` variables are not in the gate table any more, so do not tell players to set them. If you need one of these to default a certain way every launch, that is an engine-source change (a new gate row and reader) — out of scope for a data mod.

**Rule of thumb:** if a control's value ends up in the **Visual Tuning Profile** key count after you touch it, it's Tier A — ship it via `data/visual_tuning.json`. If it is a water-quality or similar player setting it is Tier B. Otherwise assume Tier C and don't promise persistence you can't deliver.

---

## Part 2 — Adding your own panel (documentation only — requires a C++ rebuild)

**This section is reference material for code-comfortable modders. Nothing in this tutorial's payload edits engine code — do not apply this snippet as part of following this doc.** Per [`mechanism-map.md`](../mechanism-map.md) ("Panel dispatch" row): *"Hardcoded C++ call list ... no data-driven panel registry exists."* There is no plugin system, no `data/`-tree panel description format, nothing you can drop into a mod. A new panel is a genuine engine-source change: it needs `GuiRuntime/CMakeLists.txt` to know about a new `.cpp`, and a full `mc2` rebuild.

### Where it hangs off `GuiRuntime::Render()`

`GuiRuntime::Render()` (`GuiRuntime/GuiRuntime.cpp`) currently calls these draw functions, in order, before `ImGui::Render()`:

```cpp
// GuiRuntime/GuiRuntime.cpp, inside GuiRuntime::Render()
EditorInspector::drawImGui();
GraphicsOptionsWindow::draw();
DrawCliffDecalPanel();
TuneMode::draw();
```

A new panel is one more call in that same spot. `GraphicsOptionsWindow.h` even documents the contract for you: `void draw(); // call from GuiRuntime::Render(), before ImGui::Render()`.

### Minimal panel skeleton

Following the exact pattern `GraphicsOptionsWindow.cpp` and `EditorInspector.cpp` both use — own hotkey via `ImGui::IsKeyChordPressed`, own open/closed static, own `Begin`/`End` pair:

```cpp
// GuiRuntime/MyModPanel.h  (documentation only -- not part of this tutorial's payload)
#pragma once
namespace MyModPanel {
    void draw();   // call from GuiRuntime::Render(), before ImGui::Render()
}
```

```cpp
// GuiRuntime/MyModPanel.cpp  (documentation only -- not part of this tutorial's payload)
#include "MyModPanel.h"
#include "imgui.h"
#include "Gates/gate.h"   // typed gate registry: gate::get<"MC2_X">()

namespace MyModPanel {

static bool isEnabled() {
    // Same convention as GuiRuntime.cpp: read through the typed gate table.
    // Give your panel its own gate so players can turn it off without touching
    // MC2_IMGUI_INSPECTOR/MC2_IMGUI. A name that is not a row in the table does
    // not compile: add a row for MC2_MYMOD_PANEL (Gates/gate_rows_*.inc, see
    // Gates/README.md) and run `py -3 tools/gate_gen.py --write`.
    static const bool cached = mc2::gate::get<"MC2_MYMOD_PANEL">();
    return cached;
}

static bool s_open = false;

void draw() {
    if (!isEnabled()) return;

    // Pick a chord nothing else in GuiRuntime.cpp/EditorInspector.cpp/
    // GraphicsOptionsWindow.cpp already uses -- Ctrl+Shift+G/I/F/P/T are taken.
    if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_M))
        s_open = !s_open;
    if (!s_open) return;

    ImGui::SetNextWindowSize(ImVec2(360, 240), ImGuiCond_FirstUseEver);
    if (!ImGui::Begin("My Mod Panel", &s_open)) { ImGui::End(); return; }

    ImGui::TextUnformatted("Hello from a custom panel.");
    // ... your controls here ...

    ImGui::End();
}

}  // namespace MyModPanel
```

Then, purely as documentation of what the wiring would look like (again: do not actually make these edits as part of this tutorial):

```cpp
// GuiRuntime/GuiRuntime.cpp -- inside GuiRuntime::Render(), alongside the
// existing calls:
#include "MyModPanel.h"
...
EditorInspector::drawImGui();
GraphicsOptionsWindow::draw();
MyModPanel::draw();             // <-- new
```

```cmake
# GuiRuntime/CMakeLists.txt -- add the new source file to the existing target:
add_library(gui_runtime STATIC
    GuiRuntime.cpp
    ...                         # the existing sources stay as they are
    TuneMode.cpp
    MyModPanel.cpp              # <-- new
)
```

A real change here would need a full rebuild and redeploy of `mc2.exe` — none of which this tutorial performs.

---

## Troubleshooting

| Symptom | Likely cause | Check |
|---|---|---|
| No panels open at all, any hotkey | Build has `MC2_IMGUI` compiled out (CMake option defaults OFF), or `MC2_IMGUI=0` is set | Confirm your build was configured `-DMC2_IMGUI=ON` and that `MC2_IMGUI` is not `0` in your shell |
| `Ctrl+Shift+G` works but `Ctrl+Shift+I` doesn't | `MC2_IMGUI_INSPECTOR=0` is set somewhere (env, or a wrapper script) | `echo $env:MC2_IMGUI_INSPECTOR` in the shell you're launching from; unset it or set it to `1` |
| Panels open in the wrong position / overlap the HUD oddly | `imgui.ini` has stale layout state from a previous session | Delete `imgui.ini` next to `mc2.exe` (if present) and relaunch |
| "Set as Mission Defaults" button is missing / shows "Write failed!" | No mission is loaded yet (the button only appears once a mission is active) or the target path isn't writable | Load a mission first; check Graphics Options → Visual Tuning Profile → **File:** path is where you expect, and that path isn't read-only |
| Your mod's `data/visual_tuning.json` doesn't seem to apply | Wrong relative path, the mod isn't the active one, a higher-priority mod or dependency ships the same path, or the file has a diagnostic (unknown key, invalid value, wrong `schemaVersion`) | `$env:MC2_LOG_FILE_RESOLVE = "1"`; relaunch; look for `[mod-hit]` lines naming `data/visual_tuning.json` to see which layer won, and read the `[MissionEnvironment]` line on stderr for the providers and key count |
| You added/removed files under `mods/<id>/data/tgl/<x>/textures/...` (3+ levels deep) and the game doesn't see the change | Stale mod index cache — see "The index cache" in `getting-started.md` | `$env:MC2_REBUILD_MOD_CACHE = "1"`; relaunch once, then unset |

---

## This folder's payload

```
mod/
  mod.json                    <- id "imgui-tuning-demo", type "campaign"
  launch-with-tuning.py       <- OPTIONAL: sets MC2_ACTIVE_MOD and MC2_VISUAL_TUNING_FILE, then runs mc2.exe
  data/
    visual_tuning.json        <- Tier-A example: 2 hand-picked keys under "missions"."mc2_01"
```

`launch-with-tuning.py` sits at the top of the mod folder (sibling to `mod.json`/`data/`), not inside `data/` — it's a convenience script, not moddable `data/` content, and `mc2mod.py pack` walks the whole mod directory (excluding only dot-prefixed files/dirs and `src/`/`out/`), so it packs and installs like any other file here. Activating the mod through the in-game picker is enough for the tuning file to be read; the script is only needed if you want the explicit session-file override.

Verified against the tooling in this repo:

```powershell
py -3 tools/mc2mod/mc2mod.py pack docs/modding/examples/imgui-editing/mod --out <scratch-dir>
# -> pack: <scratch-dir>\imgui-tuning-demo-0.0.0.mc2mod
#      id=imgui-tuning-demo  version=0.0.0  files=3  sha256=90b6a3bcb900a1b29cca3e4890362185e4f8dc831399cd182d231a3c0f948e6f

py -3 tools/mc2mod/mc2mod.py verify-lite <scratch-dir>\imgui-tuning-demo-0.0.0.mc2mod
# -> verify-lite PASS: id=imgui-tuning-demo  version=0.0.0  files=3  pkg_sha256=90b6a3bcb900a1b29cca3e4890362185e4f8dc831399cd182d231a3c0f948e6f
```

(`tools/mod_install/resolver.py` is a library consumed by other tooling, not a standalone CLI — there's no `--help` output and nothing to run it against for a single-mod, no-dependency case like this one; `verify-lite` above already proves the package's structural integrity.)

To actually install and try it: `py -3 tools/mc2mod/mc2mod.py install <scratch-dir>\imgui-tuning-demo-0.0.0.mc2mod --deploy <your-own-copy-of-the-game-folder>` (not one of the engine developers' own deploy folders — see `getting-started.md` §5). Then either pick **ImGui Tuning Demo (mc2_01)** under **New Campaign** in the game, or run the script the install just placed at `<your-deploy>\mods\imgui-tuning-demo\launch-with-tuning.py`.

#### Running the launch script (optional)

`launch-with-tuning.py` is a plain Python script: run it with `py -3 launch-with-tuning.py` from any folder (the Windows Python launcher also runs it on double-click). It sets `MC2_ACTIVE_MOD=imgui-tuning-demo` and `MC2_VISUAL_TUNING_FILE=<mod folder>\data\visual_tuning.json`, then starts `mc2.exe` two folders above the script (`<game folder>\mc2.exe`), passing through any extra arguments.

Either route works: picking the mod in the game mounts it and the mounted `data/visual_tuning.json` is read; the script additionally pins the same file as the session profile. Load `mc2_01` and compare exposure and shadow softness against the base game — it should read as slightly brighter and softer-shadowed. If you don't see a difference, check the `[MissionEnvironment]` line on stderr: it lists the providers it read and how many keys applied.
