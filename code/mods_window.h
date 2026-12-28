#pragma once

namespace mc2::modsmenu {
// A MODS button on the main menu opens a window listing the installed packs with their status, the texture pack pick, the add-on
// default and an Open mods folder button. Choices go to options.cfg and apply at the next start. Same shape as the career preview.
bool suppressMenuUpdate();   // top of MainMenu::update(): true = skip, the window owns this frame
bool isOpen();               // read only: the window is up (the update box stays away)
void closeWindow();
void drawWindow();
}
