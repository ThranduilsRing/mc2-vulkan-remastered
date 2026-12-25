#pragma once
// The mission screen of a campaign that brings its own (data/ui/hud/hud.fit of the campaign's mod; MechCommander 1's frame, strikes, map and squad bar).
// A module beside ControlGui: with no file, or the option on Standard, active() is false and nothing of ours changes.
// It has no game logic: each button calls what the stock one calls (updateVehicleTab / handleVehicleClick, MissionInterfaceManager scroll and zoom, ForceGroupBar).
class ControlGui;

class CampaignHud
{
public:
	static bool active();                     // this mission's display; fixed when ControlGui::swapResolutions runs (the next mission at the latest)
	static void load();                       // ControlGui::swapResolutions: reads the file, once for each mission and resolution
	static void place( ControlGui& gui );     // every frame before the update: panels at the corners, strike rects, map rect, squad cells
	static void update( ControlGui& gui );    // map pad: scroll and zoom buttons while held
	static void render( ControlGui& gui );
	static bool inRegion( int x, int y );     // raw screen pixel: over a panel (the mouse does not reach the terrain)
	static bool overMap( int x, int y );      // raw screen pixel
	static int groupOf( const class ForceGroupIcon* icon );   // F-key of the unit's group, -1 none
};
