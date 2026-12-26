#pragma once
// The Multiplayer page of the main menu (internet and home network) in the look of the game's own pages: amber on black, frame, menu font,
// its button sounds. It moved out of mainmenu.cpp; mainmenu.cpp only opens it (mc2::net::lobbyVisible()) and calls draw().
namespace mc2::coop_page {
// Draws the page while the lobby is open, closes what it started when it is not. Called every frame the main menu is drawn.
void draw();
void shutdown();
}
