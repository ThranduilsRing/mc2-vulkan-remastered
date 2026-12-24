<!-- doc-status: current | reviewed:2026-12-08 -->
# Tune a mission's look with the in-game panels

The game has in-game tool panels: Graphics Options, Tune Mode, an object inspector and more. This example uses them to tune the exposure and shadow softness of mission `mc2_01` live, then saves the result as a `data/visual_tuning.json` that a mod ships. The mod in this folder holds that file. The page ends with what it takes to add a panel of your own, which is a C++ change.

TODO(screenshot): mc2_01 from a low camera angle with Graphics Options open on the Post-Process section and the Exposure slider visible.

## Requirements

| What | Version or place |
|---|---|
| The game | MechCommander 2: Vulkan Remaster 0.1.3 or later, installed. `<game>` below is its folder. Released builds include the panels |
| A source checkout | This repository. The example folders under `docs/modding/examples/` are not in the modkit |
| Python | 3.14 or newer (`py -3 --version`) |
| Where to run | Repository commands: a Command Prompt at the repository root. Game commands: a Command Prompt in `<game>` |

## Concepts

- **Panels and hotkeys.** In the game, `Ctrl+Shift+G` opens Graphics Options (16 collapsible sections), `Ctrl+Shift+T` Tune Mode, `Ctrl+Shift+I` the Object Inspector, `Ctrl+Shift+F` Renderer Features and `Ctrl+Shift+P` the Frame Inspector.
- **Three kinds of setting.** Keys of the visual tuning profile are saved to `visual_tuning.json`. A few settings are saved to `options.cfg`. Everything else lasts only until the game closes.
- **Visual tuning profile.** `data/visual_tuning.json` has `defaults` for every mission and a `missions` table by mission name. The game reads it through the mod layer, so a mod can ship one. Key list: [visual-tuning-profiles.md](../../../visual-tuning-profiles.md).

## Walkthrough

### 1. Open the panels in a mission

Start `mc2_01` and press `Ctrl+Shift+G`.

### 2. Tune live

In Graphics Options, open **Post-Process** and drag **Exposure**. For shadow softness and the other grade controls, press `Ctrl+Shift+T` for Tune Mode; `Escape` leaves it. The scene changes as you drag, with no restart.

### 3. Save the values

In the **Visual Tuning Profile** section at the bottom of Graphics Options, press **Set as Mission Defaults**, or **Save** in Tune Mode. The game writes the tuned keys for the current mission. If the write fails the button shows `Write failed!`. **Reset to Profile** goes back to the saved values.

### 4. Put the file in a mod

This folder's `mod/data/visual_tuning.json`:

```json
{
  "defaults": {
  },
  "missions": {
    "mc2_01": {
      "exposure": 1.15,
      "shadowSoftness": 1.2
    }
  }
}
```

The stock values are `exposure` 1 and `shadowSoftness` 2.5. `mod/mod.json` sets `"id": "imgui-tuning-demo"` and `"type": "campaign"`.

### 5. Install it and start the mission

```
xcopy /e /i /y docs\modding\examples\imgui-editing\mod <game>\mods\imgui-tuning-demo
```

Then, in a Command Prompt in `<game>`:

```
set MC2_ACTIVE_MOD=imgui-tuning-demo
mc2.exe -mission mc2_01
```

`mod/launch-with-tuning.py` is optional. Copied into the mod folder, it sets `MC2_ACTIVE_MOD` and `MC2_VISUAL_TUNING_FILE` and starts the `mc2.exe` two folders up. The game reads `MC2_VISUAL_TUNING_FILE` only with `MC2_DEV=1`, so run `set MC2_DEV=1` in the same window first.

## How it works

- `GuiRuntime::Render()` (`GuiRuntime/GuiRuntime.cpp`) draws the panels from a fixed list. There is no data-driven panel registry:

  ```cpp
  EditorInspector::drawImGui();
  GraphicsOptionsWindow::draw();
  DrawCliffDecalPanel();
  TuneMode::draw();
  ```

- `GameOS/gameos/visual_tuning_profile.cpp` reads `data/visual_tuning.json` through the mod layer at mission load, then the file named by `MC2_VISUAL_TUNING_FILE`, which wins. A live slider wins over both. A missing `schemaVersion` is accepted.
- A new panel is one more call in that list, plus a new source file in `GuiRuntime/CMakeLists.txt` and a rebuild. The core of one, in the pattern `GraphicsOptionsWindow.cpp` uses:

  ```cpp
  static bool s_open = false;

  void draw() {
      // Ctrl+Shift+G/I/F/P/T are taken.
      if (ImGui::IsKeyChordPressed(ImGuiMod_Ctrl | ImGuiMod_Shift | ImGuiKey_M))
          s_open = !s_open;
      if (!s_open) return;
      ImGui::SetNextWindowSize(ImVec2(360, 240), ImGuiCond_FirstUseEver);
      if (!ImGui::Begin("My Mod Panel", &s_open)) { ImGui::End(); return; }
      ImGui::TextUnformatted("Hello from a custom panel.");
      ImGui::End();
  }
  ```

  A panel that players can switch off needs its own gate row (see `Gates/README.md`, then `py -3 tools/gate_gen.py --write`).

## Check it worked

```
set MC2_ACTIVE_MOD=imgui-tuning-demo
set MC2_LOG=1
set MC2_DEV=1
set MC2_LOG_FILE_RESOLVE=1
mc2.exe -mission mc2_01 >stderr.log 2>&1
```

Without `MC2_LOG` the game discards its log output. After the mission loads, `stderr.log` has a `[mod-hit] [imgui-tuning-demo] data/visual_tuning.json` line and a `[MissionEnvironment] ...` line whose `providers=` names the mod. In Graphics Options, **Exposure** reads 1.15.

## Best practices

**Do**
- Save with the panel's buttons instead of writing the file by hand, so key names and ranges are right.
- Ship only the missions you tuned; other missions keep the stock look.

**Don't**
- Don't expect settings outside the tuning profile to persist; they are gone when the game closes.

**Debugging**
- No panel opens: `MC2_IMGUI` or `MC2_IMGUI_INSPECTOR` is set to `0` in the window you started from. Run `set MC2_IMGUI` to see.
- The tuning does not apply: check the `[mod-hit]` line and the `providers=` part of the `[MissionEnvironment]` line. Another mod or `MC2_VISUAL_TUNING_FILE` may win.

## Limits

- Panels and the profile change looks only, never gameplay.
- A custom panel cannot come from a mod; it needs a rebuilt `mc2.exe`.
- `mod.json` says `"type": "campaign"` but the mod has no campaign file, so the game's menus do not list it. Start it with `MC2_ACTIVE_MOD`.

## Verification

- `pack` and `verify-lite` were run on this folder on 2026-12-08: `id=imgui-tuning-demo  version=0.0.0  files=3  sha256=90b6a3bc...`.
- The hotkeys, the 16 sections, the button labels, the panel list and the profile read order were checked in `GuiRuntime/` and `GameOS/gameos/visual_tuning_profile.cpp`.
- Not run: the game. The panels, the saved file and the tuned look were not seen.

## Related

- First time? Read [visual-tuning-profiles.md](../../../visual-tuning-profiles.md) for the full key list and precedence; this page is the hands-on version.
- [getting-started.md](../getting-started.md): mod folders and the log lines.
- [mechanism-map.md](../mechanism-map.md#in-game-debug-ui-not-a-data-mod-but-relevant-while-iterating): the panel gates.
