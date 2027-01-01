#pragma once
#include <string_view>

namespace game_editor {
// menu: opened from the main menu, so Exit Editor returns there; otherwise Exit quits the game.
void enter(bool menu = false);
// Editor mode only: true = the last save of this map is not finished; the editor is switched off and the mission must not start.
bool startBlocked(const char* mission);
bool confirmWindowClose(std::string_view reason);
std::string_view takeConfirmedWindowClose();
void tick();
void draw();
}
