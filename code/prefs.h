//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#ifndef PREFS_H
#define PREFS_H

#ifndef MCLIB_H
#include"mclib.h"
#endif

#include "mc2_czstring.h"
#include "Gates/preferences_types.h"
#include "game_rules.h"
#include <expected>
#include "../GameOS/gameos/early_cfg.h"

// The @ toggles and add-ons the environment gates select (MC2_MOD_DEPS, the cheat and Faster Weapons gates). legacyCampaignMods() adds
// every add-on the builds before campaign add-on selection auto-mounted: what a save without a Mods key ran with.
namespace mc2::rules { std::string envModDefaults(); std::string legacyCampaignMods(); }


// A new member is not done until it is (1) written by save, (2) read by load, (3) cleared by resetCampaignRoster() or init() for a new
// campaign, and (4) in the field table test (tests/unit/test_career_scenarios.cpp). A member that is derived from others says so here and is in none of the four.
class CPrefs : public mc2::options::Preferences {
public:
	CPrefs() = default;
	int load( mc2::czstring pFileName = "options");
	std::expected<void, int> save();
	// Sets string keys in the [MechCommander2] block (st Key = "value"; "" is stored as "-") and writes options.cfg; the keys stay
	// in the text later saves rewrite.
	std::expected<void, int> saveStrings(const std::vector<std::pair<std::string, std::string>>& values);
	// Options screen CANCEL: these settings become `opened` again, and options.cfg its text, when anything saved since.
	std::expected<void, int> restore(const CPrefs& opened);
	int applyPrefs(bool bApplyResolution = 1);
	// FULLSCREEN-RES: the display refused the saved size (or the fullscreen entry): when the setting still holds the refused size, the size
	// really in effect replaces it and options.cfg is written. A window that is not fullscreen never replaces it. True when it changed.
	bool dropRefusedSize(unsigned refusedW, unsigned refusedH, unsigned drawW, unsigned drawH);
	// The mode-failure hook's body: dropRefusedSize, then the size the renderer keeps for its next fullscreen entry (w,h of 0 = desktop size).
	// Also when nothing changed: a script's set_option resolution never touched the preferences, and the renderer's copy goes back to them.
	// The size every fullscreen entry applies: the saved pick, else 0,0 (desktop size). One rule with the early reader (early_cfg.h).
	std::pair<unsigned, unsigned> savedFullscreenSize() const;
	using SavedSizeSink = void (*)(unsigned w, unsigned h);   // the renderer's gos_SetSavedResolution (the unit tests pass their own)
	void handSavedSize(SavedSizeSink sink) const { const auto pick = savedFullscreenSize(); sink(pick.first, pick.second); }
	// The mode-failure hook's body: dropRefusedSize, then the size the renderer keeps for its next fullscreen entry. Also when nothing changed:
	// a script's set_option resolution never touched the preferences, and the renderer's copy goes back to them.
	void onModeFailure(unsigned refusedW, unsigned refusedH, unsigned drawW, unsigned drawH, SavedSizeSink sink) {
		dropRefusedSize(refusedW, refusedH, drawW, drawH);
		handSavedSize(sink);
	}
	// Options ACCEPT for the resolution list: the size and the mark are written only for a deliberate selection (early_cfg.h selectedSize).
	mc2::earlycfg::SizeFields sizeFields() const { return {resolutionX, resolutionY, resolutionPicked}; }
	void selectResolution(int selected, int shown, long selectedW, long selectedH) {
		const auto size = mc2::earlycfg::selectedSize(sizeFields(), selected, shown, selectedW, selectedH);
		resolutionX = size.x; resolutionY = size.y; resolutionPicked = size.picked;
	}

	void setNewName( mc2::czstring pNewName );
	void setNewGameName( mc2::czstring pNewGameName );
	void setNewUnit( mc2::czstring pNewUnit );
	void setNewIP( mc2::czstring pNewIP );

	// Player render options (the options.cfg keys listed in Gates/render_options.h). load() validates them, applyPrefs() publishes them.
	mc2::options::RenderOptions render;

	// Rules for solo skirmishes and new campaigns: the last ones the player used (options.cfg "GameRules<Key>", code/game_rules.h).
	// Kept here, not in Preferences, so Gates/ and mclib never see game_rules.h.
	mc2::rules::GameRules gameRules;

	// The rules a direct --mission start plays under: stock defaults < mods' data/config/game_rules.cfg < the player's options.cfg GameRules keys.
	mc2::rules::GameRules directStartRules() const;

private:
    std::vector<mc2::options::PreferenceValue> snapshotValues() const;
    std::expected<void, int> writeText(std::string text);
    void autoPickGraphics();
    bool loadedDefault_ = false;
    bool readFailed_ = false;
    std::string sourceText_;
    std::vector<mc2::options::PreferenceValue> loadedValues_;
    unsigned long long loadedKeyboard_ = 0;
};

extern CPrefs prefs;
#endif /*PREFS_H*/
