#pragma once
// In-game tune mode (Ctrl+Shift+T): docked shader tunable panels, statistics strip, water/terrain shader hot reload.
#include <string>
#include <string_view>
namespace TuneMode {
void setSourceDir(std::string_view dir);   // where the Tune panel and requestReload read the GLSL from (default shaders/vulkan)
bool requestReload(std::string_view group);   // starts "Terrain" or "Water" recompile + module swap; false when busy or unknown
std::string reloadStatus();              // that group's last compile status
void draw();   // called by GuiRuntime::Render() each frame; draws nothing while tune mode is off
}
