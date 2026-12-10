#include "../GameOS/gameos/hitch_stats.h"
#include "../GameOS/gameos/mission_warmup.h"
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
#include "../mclib/sim_overlap.h"
#include "../GameOS/gameos/beam_lights.h"
#include "../mclib/gosfx/effect.hpp"
#include <tracy/Tracy.hpp>

#include <atomic>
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
	mc2::overlap::g_extractedTick.store(turn, std::memory_order_relaxed);
	clk.scenarioTime = scenarioTime;
	clk.dt = frameLength;
	clk.frame = g_mc2FrameCounter;
	mc2::overlap::flushDrawRecordCounts(clk.frame);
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
	// The warm-up (no tick has run, turn is still 0) extracts the real start view so its first draws, uploads and memory blocks are paid behind the loading screen;
	// the frames after it keep drawing it while turn is still below 2, so the reveal has no unrendered gap.
	if (eye && eye->active && (turn > 1 || mc2::warmup::drawsWorld())) {
		if (ObjectManager) { ZoneScopedN("ExtractRenderList.Objects"); MC2_HITCH_CAUSE("ExtractRenderList.Objects"); ObjectManager->extractRenderList(lists); }
		// The beam light pool and the impact queue keep their original turn gate: a warm frame (turn 0) neither fills nor drains them.
		if (turn > 1 && !mc2::warmup::warming()) {
			{ ZoneScopedN("ExtractRenderList.Lights"); mc2::beam_lights::appendFrameLights(); }
			{ ZoneScopedN("ExtractRenderList.Impacts"); impact_presentation::extract(); }
		}
	}
	{ ZoneScopedN("ExtractRenderList.Effects");
	// gosFX snapshot: the draw reads these copies, never the live particle state the tick keeps mutating.
	auto& clones = mc2::render_view::stagingEffectClones();
	clones.clear();
	std::vector<const gosFX::Effect*> roots;
	gosFX::Effect::CollectExecutedRoots(roots);
	clones.reserve(roots.size());
	for (const gosFX::Effect* e : roots) clones.emplace(e, std::shared_ptr<gosFX::Effect>(e->CloneForDraw().release()));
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
	if (appearance) appearance->commitSimDrawState();   // the tick's draw-only appearance parameters, now that it is quiescent
	if (appearance) appearance->captureDrawRecord();   // the draw reads this copy, not the members the tick writes; after the commit so it holds the published values
}

void GameObject::renderView(const mc2::render_view::RenderView&)
{
	render();
}
