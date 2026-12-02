#pragma once

namespace game_editor {
// menu: opened from the main menu, so Exit Editor returns there; otherwise Exit quits the game.
void enter(bool menu = false);
void tick();
void draw();
}
