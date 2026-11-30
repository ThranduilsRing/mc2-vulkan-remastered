#pragma once
// In-game tune mode (Ctrl+Shift+T): docked shader tunable panels, statistics strip, water/terrain shader hot reload.
namespace TuneMode {
void draw();   // called by GuiRuntime::Render() each frame; draws nothing while tune mode is off
}
