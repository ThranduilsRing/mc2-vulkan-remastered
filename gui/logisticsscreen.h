#ifndef LOGISTICSSCREEN_H
#define LOGISTICSSCREEN_H
/*************************************************************************************************\
LogisticsScreen.h			: Interface for the LogisticsScreen component.
//---------------------------------------------------------------------------//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//
\*************************************************************************************************/

#include"asystem.h"
#include <array>
#include <string>
#include <vector>
#include "ui_map_line.h"
#include <vector>
//*************************************************************************************************
class FitIniFile;
class aObject;
class aRect;
class aText;
class aAnimButton;
class aButton;
class aEdit;
class aAnimObject;
namespace UiDefs { class GameOSPage; }

// optional help-text resolver hook. The gui layer
// cannot link the game-side equipment engine (EditRel links gui without code/),
// so the game installs equipmentAddUiTextForStringId here at the S2 ADD-fill
// seam. Null (default, and always in EditRel/tools) or a null return -> the
// stock cLoadString(helpTextID) path runs unchanged (byte-identical).
extern const char* (*gEquipmentUiTextHook)(long stringId);
extern std::string helpTextReason;
constexpr long kHelpReasonOnly = 0x7ffffff0;	// a button without a help string whose only help is its reason (helpTextReason)
/**************************************************************************************************
CLASS DESCRIPTION
LogisticsScreen:
**************************************************************************************************/
class LogisticsScreen : public aObject
{
	public:

	enum Status
	{
		RUNNING = 0,
		NEXT = 1,
		PREVIOUS = 2,
		DONE = 3,
		PAUSED = 4,
		UP,
		DOWN,
		YES,
		NO,
		MAINMENU,
		RESTART,
		MULTIPLAYERRESTART,
		SKIPONENEXT,
		SKIPONEPREVIOUS,
		FADEDOWN,
		FADEUP,
		READYTOLOAD,
		GOTOSPLASH,
		JUMP	// a campaign's own screen names the next grid cell (mc2::shell::takeJump)
	};

	LogisticsScreen();
	virtual ~LogisticsScreen();
	LogisticsScreen( const LogisticsScreen& src );
	LogisticsScreen& operator=( const LogisticsScreen& src );

	void init(FitIniFile& file, const char* staticName, const char* textName, const char* rectName,
					  const char* buttonName, const char* editName = "Edit",
					  const char* animObjectName = "AnimObject", DWORD neverFlush = 0x2 );

	// Load only the v2 FIT for the given legacy FIT path (resolves the replacement
	// via UiDefs::replacementPathForLegacyFit).  Returns true if a replacement was
	// found and loaded.  No legacy arrays (statics/rects/buttons/textObjects) are
	// allocated.  Use instead of init() when ImGui is the sole UI layer.
	bool tryInitDefsOnly(const char* legacyFitPath);
	bool useSoloMissionFrame(int mountX, int mountY, bool modsPanel);
	int layoutFocus = -1;   // EXPERIMENTAL / CLASSIC switch: keyboard focus half (0, 1), -1 none
	int layoutKeyActivation( bool allowed );

	// Replace this screen's v2 page by a sibling file of the stock replacement (<stem><variant>.fit, e.g.
	// mcl_mb_layout_classic.fit); the page key inside the file is unchanged, so every defs key keeps working.
	bool loadDefsPageVariant(const char* legacyFitPath, const char* variant);

	virtual void update();
	virtual void render();

	virtual void begin();
	virtual void end(){}

	virtual void render( int xOffset, int yOffset );

	// Renders the full legacy element set (statics, rects, buttons, texts)
	// without checking for a data/defs v2 page.  Used by MainMenu to render
	// the planet background statics from mcl_sp.fit when the solo-mission
	// v2 FIT has also been loaded into this screen's defsUiPage.
	void renderLegacy();

	// True when this screen renders through a data/defs UI Editor FIT page
	// (the ImGui HUD path) instead of the legacy GameOS widget set.  Callers
	// use this to suppress legacy GameOS draws that would otherwise be
	// composited UNDER the ImGui layer and double-drawn.
	bool hasDefsUiPage() const;
	void resetDefsKeyboardFocus();

	// loaded AND actually producing draw output
	// (or legacy-passthrough). False => render/update use the legacy path
	// (fail-soft: degraded but visible, never a black quad over nothing).
	bool defsUiPageUsable() const;

	// true only when this screen's visible
	// content is drawn in the ImGui layer (usable defs page, NOT legacy
	// passthrough). Callers that submit ImGui-layer backdrops/dims beneath
	// This screen's page (MissionBegin) must gate on
	// this: when false the screen renders through the legacy GameOS HUD
	// layer, which composites UNDER ImGui, so an ImGui-layer backdrop
	// would black out the whole screen.
	bool rendersDefsPageOverlay() const;

	// True when every legacy animObject's animation has finished (or the
	// screen has none).  Sequenced intros gate on this rather than
	// animObjects[0] alone, so closing fades that outlast the first
	// animation still play to completion.
	bool allAnimObjectsDone() const;

	// Forward list data into the defsUiPage for screens that embed a GuiList
	// inside their main FIT.  No-ops when hasDefsUiPage() is false.
	bool setDefsListItems(const std::string& key, const std::vector<std::string>& items);
	bool setDefsListKeyboard(const std::string& key, bool arrowKeys, bool keepScroll);
	bool setDefsListSkippedRows(const std::string& key, const std::vector<unsigned char>& skipped);
	// wrap text exactly as one row of the defs GuiList would at
	// the current display scale (see UiDefs::GameOSPage::wrapListItemText).
	bool wrapDefsListText(const std::string& key, const std::string& text,
		std::vector<std::string>& outLines);
	// Optional per-item text colors (ARGB), parallel to the items pushed above.
	bool setDefsListItemColors(const std::string& key, const std::vector<unsigned int>& colors);
	// Screen-rect of a defs element + an ImGui-layer rect draw, for overlaying dynamic
	// content (mission-briefing objective markers) on top of a defs image, aligned to it.
	// bridge-render legacy widgets the defs page does not mirror.
	void renderUncoveredLegacyWidgets( int xOffset, int yOffset );
	bool getDefsElementScreenRect(const std::string& key, float& x, float& y, float& w, float& h);
	// The buttons the pointer can reach now, as fractions (0..1) of the authored canvas: the defs page when it draws
	// the screen, else the legacy buttons. Rows of list boxes are not collected.
	void collectUiMap(std::vector<mc2::uimap::Item>& out) const;
	void collectUiMapItems(std::vector<mc2::uimap::Item>& out) const;
	// Derived screens return before LogisticsScreen::update() while a dialog or panel holds the pointer; then the
	// screen's own buttons are not hit-tested and must not be listed.
	void uiMapFrameBegin() { updateRanThisFrame = false; }
	bool uiMapUpdateRan() const { return updateRanThisFrame; }
	// A point of the 800x600 canvas where an open panel takes the click from the buttons below it.
	virtual bool uiMapPointTaken(float, float) const { return false; }
	bool drawDefsButtonArt(const std::string& key, float x, float y, float w, float h,
		const char* label = nullptr, int fontSize = 0, bool pressed = false);
	// The page's twelve deployment slots (<pageKey>.image.dep_team_combo_item_1..12), page-local x,y,w,h.
	bool getDefsDeploymentSlots(const char* pageKey, std::array<std::array<long,4>,12>& slots);
	// Page-local rect of element `key`; placeOnDefsElement moves a legacy widget onto it, so a re-laid-out page carries it along.
	bool getDefsElementPageRect(const std::string& key, long& x, long& y, long& w, long& h);
	bool placeOnDefsElement(aObject& widget, const std::string& key);
	void drawDefsRect(float x, float y, float w, float h, unsigned int color, bool filled);

	// GuiSlider value (0..maxValue) — seed from prefs, read back the user's drag.
	bool setDefsSliderValue(const std::string& key, int value);
	int  getDefsSliderValue(const std::string& key) const;
	int  getDefsListItemCount(const std::string& key) const;
	int  getDefsListSelection(const std::string& key) const;
	void setDefsListSelection(const std::string& key, int index);

	// True when defsUiPage has at least one visible GuiEditBox; callers use
	// this to suppress legacy aEdit renders that would otherwise double-draw.
	bool hasDefsEditBox() const;

	// Forward edit-box data into the defsUiPage for screens that embed a
	// GuiEditBox inside their main FIT.  No-ops when hasDefsUiPage() is false.
	bool getDefsEditText(const std::string& key, std::string& text) const;
	bool setDefsEditText(const std::string& key, const std::string& text);
	bool isAnyDefsEditBoxFocused() const;
	void requestDefsEditFocus(const std::string& key);

	// Override the display text of any GuiText or GuiButton element at runtime.
	// Used to switch Save/Load dialog title and button label dynamically.
	bool setDefsElementText(const std::string& key, const std::string& text);
	bool setDefsElementTextColor(const std::string& key, unsigned int argb);
	bool setDefsElementDisabled(const std::string& key, bool disabled);
	bool setDefsElementLookDisabled(const std::string& key, bool lookDisabled);
	bool setDefsElementHelpReason(const std::string& key, const std::string& reason);

	// Runtime show/hide of a defs element by key (mirrors legacy statics[].
	// showGUIWindow onto the equivalent defs element).
	bool setDefsElementVisible(const std::string& key, bool visible);
	bool setDefsElementShiftY(const std::string& key, int shiftY);
	// Small-screen relayout of a defs element (page units), from its authored rect; restore puts all moved elements back.
	bool setDefsElementRect(const std::string& key, long x, long y, long w, long h, bool textRect = false);
	bool getDefsElementBaseRect(const std::string& key, long& x, long& y, long& w, long& h, bool textRect = false);
	void restoreDefsElementRects();

	// Sets the texture path on a GuiImage element at runtime.
	bool setDefsElementTexture(const std::string& key, const std::string& texturePath);

	// Inject a runtime texture node (mission tac-map) into an image element.
	bool setDefsElementTextureNode(const std::string& key, long textureNode);
	bool setDefsElementGosTexture(const std::string& key, unsigned int gosHandle);

	// File-backed image with explicit texel sub-rect + destination rect (weapon icon).
	bool setDefsElementImageRegion(const std::string& key, const std::string& texturePath,
		int uvX, int uvY, int uvW, int uvH, int dstX, int dstY, int dstW, int dstH,
		bool legacyUvSpace = false, int uvSheet = 0);

	long getStatus();

	aButton* getButton( long who );
	aButton* getButtonByIndex( long index );
	aRect* getRect( long who );

	virtual void  moveTo( long xPos, long yPos );
	virtual void  move( long xPos, long yPos );


	bool	inside( long x, long y);

	void	beginFadeIn( float fNewTime ){ fadeInTime = fNewTime; fadeOutTime = fadeTime = 0.f; }
	void	beginFadeOut( float fNewTime ) { fadeInTime = 0.f; fadeOutTime = fNewTime; fadeTime = 0.f; }


	void	clear(); // remove everything


	
	// Stock element counts a screen's code indexes into. A mod FIT with fewer
	// elements (MCO ships legacy layouts) is padded with inert objects up to
	// these sizes so hard-coded indices stay in range. Set before init().
	struct LayoutNeeds
	{
		const char*	screen = nullptr;	// for the [CONTENT] kind=layout line
		long statics = 0, rects = 0, buttons = 0, edits = 0, texts = 0;
		// true: the mod's statics are the TAIL of the stock set (static N -> stock
		// need-have+N); false: they keep their indices, padding goes at the end.
		bool staticsAtTail = false;
	};
	void setLayoutNeeds( const LayoutNeeds& n ) { layoutNeeds = n; }
	LayoutNeeds			layoutNeeds;

	aObject*			statics;
	aRect*				rects;
	long				rectCount;
	long				staticCount;

	aText*				textObjects;
	long				textCount;

	aAnimButton*			buttons;
	long				buttonCount;

	aEdit*				edits;
	long				editCount;

	aAnimObject*		animObjects;
	long				animObjectsCount;

	bool				updateRanThisFrame = false;

	float				fadeInTime;
	float				fadeOutTime;
	float				fadeTime;


	protected:

	long				status;
	long				fadeOutMaxColor;

	long				helpTextArrayID;
	// A bound defs element owns the help text when present.
	std::string			defsHelpTextKey;
	bool defsHelpHovered = false;
	private:

	void copyData( const LogisticsScreen& );
	void destroy();

	UiDefs::GameOSPage* defsUiPage;




};


//*************************************************************************************************
#endif  // end of file ( LogisticsScreen.h )
