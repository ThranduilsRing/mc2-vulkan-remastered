#ifndef GAMERULESDIALOG_H
#define GAMERULESDIALOG_H
// The Game Rules dialog: one row per entry of the mc2::rules::kRules descriptor table (code/game_rules.h), no per-rule code.
// Reached from New Campaign (picker -> rules -> startNewCampaign). Page: data/defs/ui/packages/default/game/mcl_gamerules.fit
// (a defs-only screen: it has no legacy FIT). An enum/bool row's value button cycles the rule (the AI rule is two rows: AI BEHAVIOUR, three
// boxes, and AI DIFFICULTY, a TechBrain level drop-down; PurchaseVehicles lives on the MODS panel; AMMUNITION edits the UnlimitedAmmo preference);
// a numeric row is a snapping slider (drag, click, left/right); LAUNCH / DEFAULTS / BATTLETECH PRESET / BACK.
// The ADVANCED panel has two pages: the percent knobs, and WEAPON RANGES (per weapon class Short / Medium / Long reach in meters, code/weapon_range_rules.h).
#include <memory>
#include <optional>
#include <string>
#include "logisticsdialog.h"
#include "game_rules.h"
#include "campaign_options.h"
#include "ascroll.h"

class GameRulesDialog : public LogisticsDialog
{
public:
	static GameRulesDialog* instance() { return s_instance.get(); }
	// Loads the defs page once. False when the defs UI is off or the page is missing (the caller then skips the dialog).
	static bool init();

	// Rows are filled from `start`; status is RUNNING until LAUNCH (YES) or BACK (NO).
	// campaignStart: the New Campaign dialog (LAUNCH). inCampaign: opened from a running campaign's bay (the mods apply to it on APPLY, parts that
	// no longer fit are removed). Neither: Solo Missions. Mod rows and the AI are editable in every mode (owner 12-11: no grey-outs).
	// stagedMod: a cross-mod campaign picked but not yet mounted (its base is shown instead of the mounted one; "" = stock).
	void begin( const mc2::rules::GameRules& start, bool campaignStart = false, bool inCampaign = false, const std::optional<std::string>& stagedMod = std::nullopt );
	virtual void update();
	virtual void render();
	virtual int handleMessage( unsigned long, unsigned long );

	const mc2::rules::GameRules& rules() const { return working; }
	// What the next new campaign and Solo Missions start from: the player's own choices, also when this campaign plays on VANILLA ONLY.
	const mc2::rules::GameRules& remembered() const { return fromOptions ? options.chosen() : working; }
	// Escape/BACK on the New Campaign options page steps back to the campaign choice (the picker).
	bool backToCampaignChoice() const { return backToChoice; }
	// The Advanced panel (range, damage, heat, Battle Value knobs; Save / Load ruleset). Opened by the ADVANCED button; callable for the screenshot harness.
	void openAdvanced() { optionsOpen = false; advancedOpen = true; advancedNotice.clear(); advancedTabWanted = 0; stockLoaded = false; }
	void openAdvancedSample();	// front-end screenshots: the Weapon ranges page with a few ranges and knobs away from stock
	bool advancedIsOpen() const { return advancedOpen; }

	GameRulesDialog();
	virtual ~GameRulesDialog();

	// Rows the page provides: one per entry of mc2::rules::kRuleOfRow (every descriptor-table rule has one; checked at init).
	static constexpr std::size_t kPageRows = mc2::rules::kRowCount;

private:
	LogisticsScreen menuBackground;
	GameRulesDialog( const GameRulesDialog& ) = delete;
	GameRulesDialog& operator=( const GameRulesDialog& ) = delete;

	struct ModsPanel : LogisticsScreen {
		GameRulesDialog* owner = nullptr;
		std::string help;
		int handleMessage(unsigned long, unsigned long who) override;
	} modsPanel;
	bool modsDrag = false;	// the mods scroll thumb is held
	bool modsTrack(float& x, float& y, float& w, float& h);
	bool modsLit = false;	// the pointer was last over a mods row: that column shows the page's one frame
	int modOffset = 0, highlightedMod = 0;
	std::string modNotice;	// confirm line after enabling compatibility models
	void refreshMods();
	void refreshRows();
	void refreshAi();
	std::string rowHelp() const;
	bool listRect(float& x, float& y, float& w, float& h);
	void cycleRow( std::size_t row );
	// The VANILLA ONLY bar over both columns of a campaign's full list (one state with the first page, CampaignOptions). barRect = its screen rect.
	int barShift() const;	// units every row moves down to make room for it (0 without the bar)
	bool barRect( float& x, float& y, float& w, float& h, float& unit );
	void flipVanilla();
	void pollSliders();
	void moveFocus( int dir );

	long lastSlider[kPageRows] = {};	// last slider position the dialog applied (the page slider is re-set to the snapped notch)
	int highlightedRow = 5;			// page row (slot) the pointer or the keyboard last touched: outlined, and described by the help line
	int hoverOption = -1;			// AI option under the pointer (0..2 a behaviour box, 9 the difficulty header, 10..13 an open list entry): the help line describes it
	int focusRow = -1;				// slider rule the left/right keys move
	long techLevel = 1;				// the TechBrain level the drop-down shows (kept while Original/Magic is picked); Veteran first
	int aiHold = 0;					// frames after an AI pick that the rows under the closed list stay hidden, so the same click cannot also hit them
	bool aiOpen = false;			// the TechBrain level list is dropped down
	bool ammoUnlimited = true;		// the AMMUNITION row: written to the UnlimitedAmmo preference when the dialog is accepted
	bool editMods = false;
	bool inCampaign = false;		// the dialog edits a running campaign: its mod rows warn that APPLY rebuilds the loadouts
	bool stockCampaign = true;		// the campaign edited is the stock one (a staged pick's mod, else the mounted one): DEFAULTS = vanilla, else the Magic AI
	bool barFocus = false;			// the keyboard is on the VANILLA ONLY bar (Space or Enter flips it)
	mc2::rules::GameRules barSeen;	// the rules as of the last look: a change on the list since then switches VANILLA ONLY off
	bool barLit = false;			// the pointer or the keyboard is on the bar: it is outlined and the help line explains it
	bool showFocus = false;			// the focus outline appears only after keyboard use
	bool advancedOpen = false;		// the modal Advanced panel is up: it takes all input, the page behind is drawn but idle
	std::string advancedNotice;		// result line of the last Save / Load ruleset
	char rulesetName[48] = "custom";	// file name (without folder or extension) Save ruleset writes
	int advancedTabWanted = -1;		// page to switch to on the next frame (0 = the percent knobs, 1 = the per-class weapon ranges); -1 = leave it
	bool stockLoaded = false;		// stockBands holds the gamesys.fit [WeaponRanges] read when the panel opened
	mc2::rules::StockBands stockBands;
	std::string stockSource = "MC2 Default";	// who set stockBands: "MC2 Default", or the selected mod whose gamesys.fit replaces it
	void drawAdvanced();
	void drawAdvancedBody( float s );
	void drawRanges( float em );

	mc2::rules::GameRules working;
	CampaignOptions options;		// the first page for a campaign; this page is then its ADVANCED list
	bool fromOptions = false;		// this dialog began on that page: BACK returns to it
	bool optionsOpen = false;		// that page is up
	bool choosingCampaign = false;	// started as New Campaign: Escape/BACK goes back to the campaign picker
	bool backToChoice = false;		// this dialog ended by stepping back to the campaign picker
	bool advancedEscapeField = false;	// the Escape press began in the Advanced ruleset name field: it ends that edit first
	static std::unique_ptr<GameRulesDialog> s_instance;
};

#endif
