#include "../GameOS/gameos/hitch_stats.h"
// G7b K3: the render extract hook and the GameObject defaults (storage: render_view_store.cpp).
#include "render_view.h"
#include "gameobj.h"
#include "objmgr.h"
#include "missiongui.h"
#include "mission.h"
#include "impact_presentation.h"
#include "weather.h"
#include "footprints.h"
#include "../GameOS/gameos/gos_terrain_indirect.h"
#include "Gates/gate.h"
#include "../mclib/camera.h"
#include "../mclib/timing.h"
#include "../GameOS/gameos/beam_lights.h"
#include "../mclib/gosfx/effect.hpp"
#include <tracy/Tracy.hpp>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
extern std::atomic<uint32_t> g_mc2FrameCounter;
extern unsigned long scenarioResult;

// The overlap extract hook (installed by code/mission_update.cpp), main thread at ExtractRenderSnapshot with the sim
// quiescent: stamp the clock, then capture everything the object draws and the impact decals read from the sim.
void extractRenderFrame(float tickAlpha)
{
	ZoneScopedN("ExtractRenderList");
	{ ZoneScopedN("ExtractRenderList.Clock");
	auto& clk = mc2::render_view::stagingClock();
	clk.turn = static_cast<int32_t>(turn);
	clk.scenarioTime = scenarioTime;
	clk.dt = frameLength;
	clk.frame = g_mc2FrameCounter;
	clk.missionResult = static_cast<uint32_t>(scenarioResult);
	clk.missionActive = mission && mission->isActive();
	clk.alpha = tickAlpha;
	}
	{ ZoneScopedN("ExtractRenderList.Weather"); if (weather) weather->extractRenderDraw(mc2::render_view::stagingWeather()); else mc2::render_view::stagingWeather().clear(); }
	{
		// The scene draw reads the footprint ring (grown by the mech update) and, with the overlay on, the selected movers.
		ZoneScopedN("ExtractRenderList.Scene");
		auto& scene = mc2::render_view::stagingScene();
		scene.clear();
		Footprints::extractRenderDraw(scene);
		if (gos_terrain_indirect::IsFrameMineArmed()) gos_terrain_indirect::ExtractMines();
		static const bool s_tacArcOverlay = mc2::gate::get<"MC2_TACTICAL_ARC_OVERLAY">();
		if (s_tacArcOverlay && ObjectManager) {
			const long nMovers = ObjectManager->getNumMovers();
			for (long mi = 0; mi < nMovers; ++mi) {
				MoverPtr mover = ObjectManager->getMover(mi);
				if (!mover || !mover->getSelected()) continue;
				scene.arcs.push_back({mover->getPosition(), mover->getMaxFireRange(), mover->getOptimalFireRange(),
					mover->getMinFireRange(), mover->getRotation(), mover->getFireArc()});
			}
		}
	}
	auto& lists = mc2::render_view::stagingList();
	lists.clear();
	if (eye && eye->active && turn > 1) {
		if (ObjectManager) { ZoneScopedN("ExtractRenderList.Objects"); MC2_HITCH_CAUSE("ExtractRenderList.Objects"); ObjectManager->extractRenderList(lists); }
		{ ZoneScopedN("ExtractRenderList.Lights"); mc2::beam_lights::appendFrameLights(); }
		{ ZoneScopedN("ExtractRenderList.Impacts"); impact_presentation::extract(); }
	}
	{ ZoneScopedN("ExtractRenderList.Effects");
	// gosFX snapshot: the draw reads these copies, never the live particle state the tick keeps mutating.
	auto& clones = mc2::render_view::stagingEffectClones();
	clones.clear();
	std::vector<const gosFX::Effect*> roots;
	gosFX::Effect::CollectExecutedRoots(roots);
	clones.reserve(roots.size());
	const auto cloneT0 = std::chrono::steady_clock::now();   // DIAG (sep-fx)
	for (const gosFX::Effect* e : roots) clones.emplace(e, std::shared_ptr<gosFX::Effect>(e->CloneForDraw().release()));
	{
		static const bool diag = std::getenv("SEP_FX_DIAG") != nullptr;
		static double sumMs = 0, maxMs = 0; static long frames = 0, rootsSum = 0;
		if (diag) {
			const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - cloneT0).count();
			sumMs += ms; maxMs = std::max(maxMs, ms); rootsSum += static_cast<long>(roots.size());
			if (++frames % 240 == 0) {
				std::fprintf(stderr, "[SEP_FX_DIAG] clone_cost frames=%ld avg_ms=%.4f max_ms=%.4f avg_roots=%.1f\n", frames, sumMs / frames, maxMs, static_cast<double>(rootsSum) / frames);
			}
		}
	}
	}
	if (auto* ui = MissionInterfaceManager::instance()) { ZoneScopedN("ExtractRenderList.Hud"); MC2_HITCH_CAUSE("ExtractRenderList.Hud"); ui->extractHudSnapshot(); }
	TracyPlot("RenderList.terrain", static_cast<int64_t>(lists.terrain.size()));
	TracyPlot("RenderList.movers", static_cast<int64_t>(lists.movers.size()));
	TracyPlot("RenderList.other", static_cast<int64_t>(lists.other.size()));
	const auto& hud = mc2::render_view::hud();
	TracyPlot("HudSnapshot.movers", static_cast<int64_t>(hud.movers.size()));
	TracyPlot("HudSnapshot.roster", static_cast<int64_t>(hud.roster.size()));
	TracyPlot("HudSnapshot.sensors", static_cast<int64_t>(hud.sensors.size()));
	TracyPlot("HudSnapshot.coverage", static_cast<int64_t>(hud.coverage.size()));
	TracyPlot("HudSnapshot.objectives", static_cast<int64_t>(hud.objectives.size()));
	TracyPlot("HudSnapshot.blips", static_cast<int64_t>(hud.blips.size()));
	TracyPlot("HudSnapshot.vtols", static_cast<int64_t>(hud.vtols.size()));
}

void GameObject::extractRenderView(mc2::render_view::RenderView& view)
{
	view.position = position;
	view.watchId = getWatchID(false);
	view.objClass = static_cast<uint8_t>(getObjectClass());
	if (appearance) appearance->captureDrawRecord();   // the draw reads this copy, not the members the tick writes
}

void GameObject::renderView(const mc2::render_view::RenderView&)
{
	render();
}
