#ifndef CAREER_DIALOG_H
#define CAREER_DIALOG_H
// The Career (Preview) screen: an MC2 dialog on the defs-only page data/defs/ui/packages/default/game/mcl_career.fit, the same wrapper as
// the Game Rules dialog. What it shows and does lives in code/career_preview.h. Opened by the CAREER entry button under EXIT on the main menu.
#include <memory>
#include "logisticsdialog.h"

class CareerDialog : public LogisticsDialog
{
public:
	static CareerDialog* instance() { return s_instance.get(); }
	// False when the defs UI is off or the page is missing (the entry button then stays hidden).
	static bool init();
	void begin();
	bool launchRequested = false;   // LAUNCH succeeded: the main menu enters MissionBegin (the contract's mission is the campaign's current one)
	bool startRequested = false;    // START: the main menu mounts the layers of the new company, starts it and refreshes this window
	bool tripRequested = false;     // LAUNCH of a contract on a pack's map: the main menu mounts the pack (code/career_trip.h)
	void refresh();
	virtual void update();
	virtual void render();
	virtual int handleMessage( unsigned long, unsigned long );

	// The entry button, in the menu canvas below EXIT. drawEntry() every menu frame; entryClicked() = the pointer left-clicked it.
	static bool entryRect( LogisticsScreen& menu, float& x, float& y, float& w, float& h );
	static void drawEntry( LogisticsScreen& menu, HGOSFONT3D font, mc2::czstring text = "CAREER (PREVIEW)" );
	static bool entryClicked( LogisticsScreen& menu );

	CareerDialog();
	virtual ~CareerDialog();

private:
	bool confirmLeave = false;
	LogisticsScreen menuBackground;
	CareerDialog( const CareerDialog& ) = delete;
	CareerDialog& operator=( const CareerDialog& ) = delete;
	static std::unique_ptr<CareerDialog> s_instance;
};

#endif
