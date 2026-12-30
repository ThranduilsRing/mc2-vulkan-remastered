//===========================================================================//
// Copyright (C) Microsoft Corporation. All rights reserved.                 //
//===========================================================================//

#include "mc2_czstring.h"

#include <cstring>
#include"prefs.h"
#include"gamesound.h"
#include"missiongui.h"
#include"gos_profiler.h"

#include"soundsys.h"
#include"../res/strings.res.h"
#include "mc2fmt.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "Gates/render_options_publish.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GuiRuntime/AutoQuality.h"
#include "Gates/preferences_cfg.h"
#include <algorithm>
#include "logisticsdata.h"
#include "autosave.h"
#include "Gates/gamepad_bindings.h"
#include "../GameOS/gameos/gos_joystick.h"

extern void gos_SetPostFxOptions(int casEnabled, float casSharpness, int tonemapMode);   // GameOS/gameos/gos_postprocess.cpp
extern void gosAudio_SetBackgroundMute(bool on);   // GameOS/gameos/gameos_sound.cpp
namespace mc2vk { void setFsrBelowNative(bool on); }   // GameOS/gameos/vk_upscalers.cpp

#include "Gates/preferences_legacy.h"
#include "../GameOS/gameos/fullscreen_transition.h"
#include "../GameOS/gameos/early_cfg.h"
extern long GameVisibleVertices;
#ifndef VIEWER
extern int savePreferenceHotKeys(std::string&);   // code/missiongui_debugkeys.cpp
extern unsigned long long preferenceHotKeysFingerprint();
#endif

namespace {
// FULLSCREEN-RES: the display refused a resolution (or the fullscreen entry): forget the unapplied size and keep the one really in effect.
void saveSizeInRenderer(unsigned w, unsigned h) { gos_SetSavedResolution(static_cast<DWORD>(w), static_cast<DWORD>(h)); }
void modeFailureHook(unsigned refusedW, unsigned refusedH, unsigned drawW, unsigned drawH) {
	prefs.onModeFailure(refusedW, refusedH, drawW, drawH, saveSizeInRenderer);
}
}

int CPrefs::applyPrefs(bool applyRes) {
	ZoneScopedN("CPrefs::applyPrefs");
	gos_SetModeFailureHook(modeFailureHook);
	if (soundSystem) {
		ZoneScopedN("CPrefs::applyPrefs soundSystem");

		soundSystem->setDigitalMasterVolume(this->DigitalMasterVolume);
		soundSystem->setSFXVolume(this->sfxVolume);
		soundSystem->setRadioVolume(this->RadioVolume);
		soundSystem->setMusicVolume(this->MusicVolume);
		soundSystem->setBettyVolume(this->BettyVolume);
	}

	mc2::options::runtimePreferences() = static_cast<const mc2::options::Preferences&>(*this);
	mc2UseAsyncMouse = asyncMouse;

	// The effective options: the file's values, then the MC2_OPTIONS_OVERRIDE test channel on top (never written back by save()).
	{
		mc2::options::RenderOptions effective = this->render;
		// The log lines print once per process: applyPrefs() runs again when the player changes a setting.
		static bool s_logged = false;
		const bool report = !s_logged;
		s_logged = true;
		const std::string overrideSpec = mc2::gate::str<"MC2_OPTIONS_OVERRIDE">();
		mc2::options::g_activeOverrides = overrideSpec;
		mc2::options::g_quickstartAI = gameRules.ai;
		if (!overrideSpec.empty()) {
			std::vector<mc2::options::Reject> rejects;
			const int accepted = mc2::options::applyOverrides(effective, overrideSpec, rejects, &mc2::options::g_quickstartAI);
			if (report) {
				mc2::fmt::print_err("[OPTIONS v1] event=override accepted={} rejected={} spec={}\n", accepted, rejects.size(), mc2::fmt::safe(overrideSpec.c_str()));
				for (const auto& r : rejects)
					mc2::options::logRejectedOption(r.key, r.text, r.why, mc2::options::find(r.key));
			}
		}
		mc2::options::publish(effective);
        PlayerFrontEnd::saveRenderOptions = [](const mc2::options::RenderOptions& options) {
            namespace aq = mc2::options::autoquality;
            const auto previous = prefs.render;
            const auto previousLoaded = prefs.loadedValues_;
            prefs.render = options;
            // A --classic-assets / --remastered-assets launch shows its value in the screen: unless the player changed that row, an unrelated save keeps the stored choice.
            if (mc2::options::g_buildingArtCommandLine >= 0 && options.remasteredBuildings == (mc2::options::g_buildingArtCommandLine != 0))
                prefs.render.remasteredBuildings = previous.remasteredBuildings;
            // Ray tracing the card cannot do is forced off in what the game reads, never in the file: keep the saved choice for an RT card.
            if (!mc2::options::rtSupported()) { prefs.render.rtSunShadows = previous.rtSunShadows; prefs.render.rtTreeShadows = previous.rtTreeShadows; }
            // The first save from the options screen writes every graphics key, so an automatic choice becomes the player's saved choice.
            // The object toggles live in Preferences, not RenderOptions: an automatic choice owns them with the render keys.
            const auto graphicsKey = [](const auto& v) {
                return mc2::options::find(v.key) != nullptr || v.key == "HighObjectDetail" || v.key == "UseNonWeaponEffects" || v.key == "Shadows"; };
            // A save that leaves every render value as it was (the Video card pick) keeps the automatic choice live: it is not the player's graphics choice yet.
            const bool firstExplicit = aq::g_chosen.active && !(prefs.render == previous);
            if (aq::g_chosen.active && !firstExplicit && prefs.sourceText_.empty()) {
                // No options.cfg yet: save() would create it with every key. Create it with the other preferences only, so the next launch still picks by card.
                auto values = prefs.snapshotValues();
                std::erase_if(values, graphicsKey);
                std::string text = mc2::options::rewritePreferences(prefs.sourceText_, {}, values);
#ifndef VIEWER
                savePreferenceHotKeys(text);
#endif
                if (!prefs.writeText(std::move(text))) { prefs.render = previous; return false; }
                for (const auto& v : values) {
                    const auto at = std::find_if(prefs.loadedValues_.begin(), prefs.loadedValues_.end(), [&](const auto& old) { return old.key == v.key; });
                    if (at != prefs.loadedValues_.end()) *at = v; else prefs.loadedValues_.push_back(v);
                }
#ifndef VIEWER
                prefs.loadedKeyboard_ = preferenceHotKeysFingerprint();
#endif
                return true;
            }
            if (firstExplicit)
                std::erase_if(prefs.loadedValues_, graphicsKey);
            if (!prefs.save()) { prefs.render = previous; prefs.loadedValues_ = previousLoaded; return false; }
            if (firstExplicit) aq::g_chosen = {};
            return true;
        };
        PlayerFrontEnd::saveContentSettings = [](const std::vector<std::pair<std::string, std::string>>& values) {
            return prefs.saveStrings(values).has_value();
        };
		mc2::options::saveSpatialAA = [](int mode) {
			const int previous = prefs.render.spatialAA;
			prefs.render.spatialAA = mode;
			if (!prefs.save()) { prefs.render.spatialAA = previous; return false; }
			auto options = mc2::options::current();
			options.spatialAA = mode;
			mc2::options::publish(options);
			return true;
		};
		// Quiet when every reader saw the published values; a reader that cached its value before the publish names itself.
		if (report && (mc2::options::earlyReads() > 0 || mc2::options::publishChangedValues()))
			mc2::fmt::print_err("[OPTIONS v1] event=stale_reader early_reads={} first={}:{} changed_since_start={}\n", mc2::options::earlyReads(), mc2::fmt::safe(mc2::options::firstEarlyFile()), mc2::options::firstEarlyLine(), mc2::options::publishChangedValues() ? 1 : 0);
		gos_SetPostFxOptions(effective.postCas ? 1 : 0, effective.postCasSharpness, effective.tonemapMode);
		// Settings the engine holds outside RenderOptions: window-focus mute, FSR below native, the autosave trigger, the pad bindings.
		gosAudio_SetBackgroundMute(audioInBackground == 1);
		mc2vk::setFsrBelowNative(effective.upscaler != 0);
		autosave::applyOption(effective.autosave);
		gos::gamepad::g_bindings = gos::gamepad::parseBindings(gamepadBindings);
		gos::joystick::g_bindings = gos::joystick::parseBindings(joystickBindings);
		gos::joystick::setEnabled(joystickOn == 1);
	}



	// Override: full visibility, no distance culling
	Camera::MaxClipDistance = 50000.0f;
	Camera::MinHazeDistance = 50000.0f;

	::GameVisibleVertices = 500;

	// Options OK/Cancel calls this mid-mission. The size is fixed at 500 and Terrain::init already allocated it, so the old
	// unconditional free + malloc + memset of both lists and the extra land->update() redid the same thing on every close.
	// Rebuild only when the size changes; the lists are rebuilt every frame by the normal update anyway.
	if (land && !land->visibleListsSized(::GameVisibleVertices))
	{
		ZoneScopedN("CPrefs::applyPrefs terrainVisibility");
		land->resetVisibleVertices(::GameVisibleVertices);
		land->update();
	}

	if ( applyRes )
	{
		ZoneScopedN("CPrefs::applyPrefs resolution");
		long localRenderer = renderer;
		if ((renderer != 0) && (renderer != 3))
			localRenderer = 0;

		// The size every fullscreen entry applies, boot included: the player's pick, else 0,0 (desktop size); the rule of the early reader.
		handSavedSize(saveSizeInRenderer);
		bool localFullScreen = fullScreen;
		bool localWindow = !fullScreen;
		if (Environment.fullScreen && fullScreen)
			localFullScreen = false;

        {
            ZoneScopedN("CPrefs::applyPrefs gos_SetScreenMode");
            if (renderer == 3)
                gos_SetScreenMode(resolutionX, resolutionY, bitDepth, 0, 0, 0, true, localFullScreen, 0, localWindow, 0, localRenderer);
            else
                gos_SetScreenMode(resolutionX, resolutionY, bitDepth, renderer, 0, 0, 0, localFullScreen, 0, localWindow, 0, localRenderer);
        }
	}

	return 0;
}

namespace {
template<std::size_t N> void remember(char (&entries)[10][N], mc2::czstring name) {
    if (!name) return;
    char saved[N]{};
    std::strncpy(saved, name, N - 1);
    int index = 0;
    while (index < 9 && entries[index][0] && S_stricmp(saved, entries[index]) != 0) ++index;
    std::memmove(entries[1], entries[0], static_cast<std::size_t>(index) * N);
    std::memcpy(entries[0], saved, N);
}
}
void CPrefs::setNewName(mc2::czstring name) { remember(playerName, name); }
void CPrefs::setNewGameName(mc2::czstring name) {
    if (!name) { gameTitle[0] = 0; return; }
    std::strncpy(gameTitle, name, sizeof(gameTitle) - 1);
    gameTitle[sizeof(gameTitle) - 1] = 0;
}
void CPrefs::setNewUnit(mc2::czstring name) { remember(unitName, name); }
void CPrefs::setNewIP(mc2::czstring name) { remember(ipAddresses, name); }
