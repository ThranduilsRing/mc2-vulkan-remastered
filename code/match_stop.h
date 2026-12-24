// The way back to the main menu after a two-player match stopped (code/mechcmd2_frame.cpp) and the sentence shown there (code/mainmenu.cpp).
#pragma once
#include "net/runtime.h"
#include <string_view>

struct CampaignUnits { int inventory = 0, forceGroup = 0; };
CampaignUnits campaignUnits();   // of the loaded campaign: a stopped match changes neither number
void showMatchStopped(mc2::net::StopNotice notice, CampaignUnits before);
// Prints the hit region of the last ImGui item for the scripted player (MC2_INPUT_SCRIPT only).
void coopProofItem(std::string_view name);
// The hit region of a control that is not an ImGui item (a mission dialog), in screen pixels of a width x height display.
void coopProofRegion(std::string_view name, float x, float y, float w, float h, float width, float height);
