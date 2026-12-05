#pragma once
#include <string_view>

namespace game_editor {
// menu: opened from the main menu, so Exit Editor returns there; otherwise Exit quits the game.
void enter(bool menu = false);
bool confirmWindowClose(std::string_view reason);
std::string_view takeConfirmedWindowClose();
void tick();
void draw();
}
