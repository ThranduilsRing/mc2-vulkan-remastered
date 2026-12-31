#ifndef CAMPAIGN_OPTIONS_H
#define CAMPAIGN_OPTIONS_H
// The campaign options screen: VANILLA ONLY, one box per kind of unit pack, a few gameplay choices, and BACK / ADVANCED / START. It is the first
// page of the Game Rules dialog for a campaign (new or running) and edits that dialog's rules; ADVANCED opens the full list. The choice logic is
// code/campaign_choices.h, the frame data/defs/ui/packages/default/game/mcl_campaign_options.fit.
#include <string>
#include <vector>
#include "logisticsscreen.h"
#include "campaign_choices.h"

class CampaignOptions : public LogisticsScreen
{
public:
	enum class Pressed { None, Start, Advanced, Back };
	bool init();
	// `rules` stays the dialog's; `opened` = a new campaign (always starts on VANILLA ONLY, `rules` are what OFF brings back).
	void open( mc2::rules::GameRules& rules, mc2::choices::Campaign campaign, bool newCampaign, bool stock );
	void returned();	// back from the full list
	void reset();		// the full list's RESET ALL on a running campaign: as shipped, keeping what it cannot give back
	// The VANILLA ONLY bar of the full list behind ADVANCED: the same state and look as the first page's, a lower bar.
	void drawVanilla( float x, float y, float w, float h, float unit, bool lit, bool focused );
	void toggleVanilla();
	void followRules();	// a row of the full list changed: VANILLA ONLY follows the rules (any change switches it off)
	bool vanillaEnabled() const;	// false: a running campaign keeps extra 'Mechs
	std::string vanillaHelp() const;
	Pressed step();
	void draw();
	bool vanilla() const { return vanillaOn; }
	const mc2::rules::GameRules& chosen() const { return vanillaOn ? custom : *rules; }	// what the next new campaign's OFF brings back
	long difficulty() const { return level; }
	virtual int handleMessage( unsigned long, unsigned long who );

private:
	enum class Kind { Vanilla, Units, Difficulty, Ai, Weapons, Vehicles, Pilot };
	struct Row
	{
		Kind kind;
		std::size_t box = 0;	// Units: index into boxes
		int column = 0, line = 0;
		std::string label, note, help;
		mc2::choices::Tick tick = mc2::choices::Tick::Off;
		bool enabled = true;
	};
	struct Place { float x, y, w, h; };
	void refresh();
	void drawBar( const Row& row, const Place& at, float s, bool focused, bool low );
	void drawBox( float x, float y, float size, mc2::choices::Tick tick, unsigned int color );
	void press( std::size_t row, int step = 1 );
	void moveFocus( int key );
	bool place( const Row& row, Place& at );
	bool footer( std::size_t index, Place& at );
	mc2::rules::GameRules* rules = nullptr;
	mc2::rules::GameRules custom;
	mc2::choices::Campaign campaign;
	std::vector<mc2::choices::UnitBox> boxes;
	std::vector<Row> rows;
	std::string notice, quiet;
	std::size_t focus = 0;	// a row, or rows.size() + 0..2 for BACK, ADVANCED, START
	long level = 1;
	int hold = 0;	// frames after opening in which a click still belongs to the page before
	float scale = 1.0f, pointerX = 0.0f, pointerY = 0.0f;
	bool vanillaOn = true, stockCampaign = true, showFocus = false, arrived = false;
	Pressed pressed = Pressed::None;
};
#endif
