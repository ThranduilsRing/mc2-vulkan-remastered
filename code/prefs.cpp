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
#include"../res/resource.h"
#include "mc2fmt.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "Gates/render_options_publish.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GuiRuntime/AutoQuality.h"
#include "logisticsdata.h"
#include "autosave.h"
#include "Gates/gamepad_bindings.h"

extern void gos_SetPostFxOptions(int casEnabled, float casSharpness, int tonemapMode);   // GameOS/gameos/gos_postprocess.cpp
extern void gosAudio_SetBackgroundMute(bool on);   // GameOS/gameos/gameos_sound.cpp
namespace mc2vk { void setFsrBelowNative(bool on); }   // GameOS/gameos/vk_upscalers.cpp

#include "Gates/preferences_legacy.h"
#include "../GameOS/gameos/fullscreen_transition.h"
#include "../GameOS/gameos/early_cfg.h"
extern long GameVisibleVertices;

namespace {
// FULLSCREEN-RES: the display refused a resolution (or the fullscreen entry): forget the unapplied size and keep the one really in effect.
void onModeFailure(unsigned refusedW, unsigned refusedH, unsigned drawW, unsigned drawH) {
	prefs.dropRefusedSize(refusedW, refusedH, drawW, drawH);
	// Also when nothing changed (a script's set_option resolution never touched prefs): the renderer's saved size goes back to the setting.
	const auto pick = mc2::earlycfg::savedPick(prefs.resolutionX, prefs.resolutionY, prefs.resolutionPicked);
	gos_SetSavedResolution(static_cast<DWORD>(pick.w), static_cast<DWORD>(pick.h));
}
}

int CPrefs::applyPrefs(bool applyRes) {
	ZoneScopedN("CPrefs::applyPrefs");
	gos_SetModeFailureHook(onModeFailure);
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
            // Ray tracing the card cannot do is forced off in what the game reads, never in the file: keep the saved choice for an RT card.
            if (!mc2::options::rtSupported()) { prefs.render.rtSunShadows = previous.rtSunShadows; prefs.render.rtTreeShadows = previous.rtTreeShadows; }
            // The first save from the options screen writes every graphics key, so an automatic choice becomes the player's saved choice.
            if (aq::g_chosen.active)
                std::erase_if(prefs.loadedValues_, [](const auto& v) { return mc2::options::find(v.key) != nullptr; });
            if (!prefs.save()) { prefs.render = previous; prefs.loadedValues_ = previousLoaded; return false; }
            aq::g_chosen = {};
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
	}

	int bitDepth = this->bitDepth;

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
		const auto pick = mc2::earlycfg::savedPick(this->resolutionX, this->resolutionY, this->resolutionPicked);
		gos_SetSavedResolution(static_cast<DWORD>(pick.w), static_cast<DWORD>(pick.h));
		bool localFullScreen = fullScreen;
		bool localWindow = !fullScreen;
		if (Environment.fullScreen && fullScreen)
			localFullScreen = false;

        {
            ZoneScopedN("CPrefs::applyPrefs gos_SetScreenMode");
            if (renderer == 3)
                gos_SetScreenMode(this->resolutionX, this->resolutionY, bitDepth,0,0,0,true,localFullScreen,0,localWindow,0,localRenderer);
            else
                gos_SetScreenMode(this->resolutionX, this->resolutionY, bitDepth,renderer,0,0,0,localFullScreen,0,localWindow,0,localRenderer);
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
void CPrefs::setNewUnit(mc2::czstring name) { remember(unitName, name); }
void CPrefs::setNewIP(mc2::czstring name) { remember(ipAddresses, name); }
