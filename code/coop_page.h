#pragma once
// The Multiplayer page of the main menu (internet and home network) in the look of the game's own pages: amber on black, frame, menu font,
// its button sounds. It moved out of mainmenu.cpp; mainmenu.cpp only opens it (mc2::net::lobbyVisible()) and calls draw().
namespace mc2::coop_page {
// Draws the page while the lobby is open, closes what it started when it is not. Called every frame the main menu is drawn.
void draw();
void shutdown();
// The page's look for the windows that sit with it (the Mods window): the colours and sizes, the frame, a menu button of the page's height.
void pushPageStyle(float s);
void popPageStyle();
void drawPageFrame(float s);
bool pageButton(const char* label, float width, float s);
// The heading of the page while a home-network lobby opens: FIND GAME while searching, else HOSTING/JOINING.
inline const char* waitingHeading(bool hosting, bool search) { return hosting ? "HOSTING" : search ? "FIND GAME" : "JOINING"; }
// Tabs sit on the page whenever the lobby is not busy and no waiting room replaces the tabs.
inline bool pageTabsShown(bool hasService, bool internetRunning, bool offered) { return hasService && !internetRunning && !offered; }
}
