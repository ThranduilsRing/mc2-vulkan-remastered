#ifndef OPTIONSAREA_H
#define OPTIONSAREA_H
/*************************************************************************************************\
OptionsArea.h			: Interface for the OptionsArea component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

//*************************************************************************************************
#ifndef LOGISTICSSCREEN_H
#include"logisticsscreen.h"
#endif

#ifndef SIMPLECAMERA_H
#include"simplecamera.h"
#endif

#include "mc2_czstring.h"
#include "../GuiRuntime/GraphicsPanelModel.h"
#include <memory>
#include "wasd_layout.h"
#include"alistbox.h"
#include"attributemeter.h"

struct ImVec2;

// The options pages' MC2-style widgets (steel button, game slider), shared with the Advanced rules window.
namespace mcui
{
bool button(const char* label, ImVec2 size, bool selected = false, bool whiteWhenSelected = false);
bool slider(const char* id, float* v, float lo, float hi, const char* fmt = nullptr);
bool number(const char* id, float* v, float lo, float hi, const char* shown, float w, bool autoLow = false, const char* most = nullptr);   // the value beside a slider: click it and type
bool typing();   // a number is being typed: Escape and Enter belong to it
bool keyboardOn(const char* id);   // the keyboard or gamepad stands on this item
}

class aButton;

class CPrefs;


class OptionsXScreen : public LogisticsScreen
{
public:
	
	OptionsXScreen();
	~OptionsXScreen() override;
	
	bool init(FitIniFile* file);
	bool isDone();
	void render() override;
	void update() override;
	int			handleMessage( unsigned long, unsigned long ) override;

	void updateOptions(); // put into inventory
	void closeForQuestion();	// done at once, as CANCEL: a window close wants to ask over the result pages

	bool				bDone;


private:

	int indexOfButtonWithID(int id);

	std::unique_ptr<LogisticsScreen>		tabAreas[4];
	std::unique_ptr<CPrefs>	openedPrefs;	// the settings when the screen opened: CANCEL puts them back
	int						curTab;
	bool			bShowWarning;
	bool			bSaveError = false;	// ACCEPT could not write options.cfg: the message is up and the page stays open
	bool			escapeInTab = false;	// the last Escape press belonged to a control on the current tab


};

class ScrollX : public aObject
{
public:

	ScrollX();
	long	init(aButton* pLeft, aButton* pRight, aButton* pTab );
	void	update() override;

	int		handleMessage( unsigned long message, unsigned long fromWho ) override;

	void			SetScrollMax(float newMax);
	void			SetScrollPos(float newPos);
	float			GetScrollMax(void){return scrollMax;};
	float			GetScrollPos(void){return scrollPos;};
	void			ScrollUp(void);
	void			ScrollPageUp(void);
	void			ScrollDown(void);
	void			ScrollPageDown(void);
	void			SetScroll( long newScrollPos );	
	void			Enable( bool enable );

private:

	void ResizeAreas();

	 
	aButton*		buttons[3];
	float			scrollMax;
	float			scrollPos;
	float			scrollInc;
	float			pageInc;

	long			lastX;

};

class OptionsGraphics : public LogisticsScreen
{

public:
    struct ResModes {
        int xRes, yRes, bitDepth;
    };

    int shownIndex = -1;  // the list entry that is the size in effect (-1: none): a selection that stays on it is not a pick
    int desktopW = 0, desktopH = 0;   // desktop size of the window's display when the list was built (0 = unknown)

	void init(long xOffset, long yOffset);
	void render() override;
	void update() override;
	void begin() override;
	void end() override;
	void cancel();
	void cancelCapture();
	void reset( const CPrefs& newPrefs);
	const char* helpText() const { return hoveredHelp ? hoveredHelp : "ACCEPT keeps your changes. CANCEL restores the previous settings."; }
	bool isShowingDialog() const { return resetPrompt; }
	bool ownsEscape() { return resetPrompt || listOpen || resolutionList.IsExpanded(); }   // Escape closes the DEFAULT question or the open list
	bool sizePicked = false;   // end(): the player picked a list size; ACCEPT applies it even when it is the saved one (a window resized by hand)

	int		handleMessage( unsigned long message, unsigned long fromWho ) override;

private:
	void drawPanel();
	void hideLegacyElements();
	void resetGraphics();
	bool resetPrompt = false;
	mc2::options::gfxpanel::Toggles toggles;	// stock toggles, written to prefs on ACCEPT
	mc2::options::gfxpanel::Toggles openToggles;	// toggles and options at screen open: apply tags compare to them, CANCEL restores them
	mc2::options::RenderOptions openOpts;
	bool fullScreenSel = false;
	bool legacyHidden = false;
	const char* hoveredHelp = nullptr;
	bool listOpen = false;   // drawPanel: a list popup was open at the end of the last frame
	bool controlsPage = false;   // CONTROLS graphics page (camera, pilot, game rows)
	std::string openGpuUuid, openMonitor;   // Video card and Monitor at screen open: the Restart tags compare to them
	bool padWaitReleased = false;   // every pad button was up since the rebind click
	std::string padRejectNote;
	int padRebind = -1;   // the gamepad action waiting for a button (gos::gamepad::Action), or -1
	int joyRebind = -1;   // the joystick row waiting for an axis or button: an Axis, or kAxisCount + a Button, or -1
	int graphicsTab = 0;         // GRAPHICS main page: the active tab (not saved)
	uint32_t padTabButtons = 0;  // pad buttons held last frame (LB / RB edge for the tab change)
	bool advancedPage = false;   // ADVANCED graphics page (per-class texture filtering, shading) instead of the main rows
	bool accessPage = false;     // ACCESSIBILITY page (ACCESS-07..11 rows, gfxpanel Section::AccessVisual / AccessControls); never both pages
	aDropList		resolutionList;
	aDropList		cardList;
	bool			bExpanded = false;

    std::unique_ptr<ResModes[]> resolutionModes;
    std::unique_ptr<std::unique_ptr<char[]>[]> resolutionModesStr;
    int numResolutionModes = 0;
};

class OptionsAudio : public LogisticsScreen
{
	public:
		bool ownsEscape() const { return listOpen; }
		void init(long xOffset, long yOffset);
		void render() override;
		void update() override;
		void begin() override;
		void end() override;
		void reset(const CPrefs& newPrefs);

		int		handleMessage( unsigned long message, unsigned long fromWho ) override;

	private:
		bool listOpen = false;
		void drawExtraRows();   // In background + Output device (ImGui, right of the sliders)

		ScrollX		scrollBars[5];
		std::vector<std::string> deviceNames;   // playback devices at screen open
		std::string openDevice;                 // AudioDevice at screen open: the restart tag compares to it

};

class OptionsHotKeys : public LogisticsScreen
{

public:
		void init(long xOffset, long yOffset);
		void render() override;
		void update() override;
		void begin() override;
		void end() override;
		void reset(bool bUseOld);
		bool isShowingDialog() const { return bShowDlg; }
		mc2::wasdkeys::KeyTable draftKeys() const { return draft; }   // the whole table as edited
		void restoreDraftKeys( const mc2::wasdkeys::KeyTable& edited );   // a failed ACCEPT: put the edited draft back on the rebuilt list

		int		handleMessage( unsigned long message, unsigned long fromWho ) override;

private:

	static void makeKeyString( long hotKey, char* buffer );
	static int makeInputKeyString( long& hotKey, char* buffer );

	void refreshHotKeyList();
	void followWasdLayout();	// the rows follow a WASD layout change made since the list was built, keeping the keys the player set
	void rebindRow( long index, long key );	// the player's choice for a row, a swap included
	mc2::wasdkeys::KeyTable draft;	// the whole table being edited; ACCEPT makes it the mission's table, the rows only show it
	void showDraft();

	aListBox		hotKeyList;
	bool			bShowDlg;
	long			curHotKey;
};

class OptionsGamePlay : public LogisticsScreen
{
public:
	void init(long xOffset, long yOffset);
	void render() override;
	void update() override;
	void begin() override;
	void end() override;
	void reset(const CPrefs& newPrefs);

	int		handleMessage( unsigned long message, unsigned long fromWho ) override;

	void resetCamera();
	void restorePreview();	// a failed ACCEPT: end() cleared the mech preview, the page stays open
	bool ownsEscape() const { return colorPanelOpen; }   // Escape closes the CUSTOM COLOR panel, not Options behind it

	private:
	void layoutSmallPage();   // small screens: readable rows and click areas (1567)
	void drawUnitColors();    // 1578: palette, base/stripe fields and the CUSTOM COLOR panel (ImGui)
	void hideColorLegacy();
	void applyColorPreview();
	void openColorPanel();
	void cancelColorPanel();

	SimpleCamera	camera;
	long aiChoice = 0;
	long aiShownAtBegin = 0;	// what begin() showed: ACCEPT writes the remembered AI only when it was changed
	bool colorPanelOpen = false;
	bool colorLegacyHidden = false;
	bool colorHexEditing = false;
	int colorTab = 0;              // 0 base, 1 stripe
	long colorOpenColor[2] = {};   // colours before the panel: CANCEL/Escape restore them
	float colorHsv[2][3] = {};     // kept while the panel is open, so hue survives S or V reaching zero
	char colorHex[16] = {};
};

class HotKeyListItem : public aListItem
{
public:

	static void init();
	void render() override;
	void update() override;
	
	void setDescription( mc2::czstring pText );
	void setKey( mc2::czstring pText );

	HotKeyListItem( );
	~HotKeyListItem() override;

	void	setHotKey( long lNew ){ hotKey = lNew; }
	void	setCommand( long lCommand ) { command = lCommand; }

	long	getCommand() const { return command; }
	long	getHotKey() const { return hotKey; }

private:

	aText		description;
	aText		text;
	aAnimGroup	animations[3];
	aRect		rects[2];
	long		hotKey;
	long		command;

	static		HotKeyListItem* s_item;
	
};





//*************************************************************************************************
#endif  // end of file ( OptionsArea.h )
