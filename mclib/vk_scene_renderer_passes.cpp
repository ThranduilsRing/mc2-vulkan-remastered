#include "vk_scene_renderer.h"
// mc2::VkSceneRenderer::renderLists phases 8-11 (dynamic shadow pass, solid terrain, GPU static props
// and mechs, terrain overlay / decal batches).

#include "vk_scene_renderer_internal.h"
#include <atomic>
#include "mc2fmt.h"
#include "../GameOS/gameos/static_caster_set.h"
#include "../GameOS/gameos/shadow_mover_feed.h"
#include "../GameOS/gameos/vk_rt_scene.h"
#include "../GameOS/gameos/vulkan_ground_last.h"
#include <cstring>
#include "../RenderCore/EngineView.h"
#include "../GameOS/gameos/hitch_stats.h"

extern bool     g_loadRaceTrace;
extern long     g_loadRaceTerrainFirstResidentFrame;
extern bool     g_loadRaceTerrainResidentNow;
extern std::atomic<uint32_t> g_mc2FrameCounter;
extern long     g_loadRaceAtlasFirstFrame;
extern long     g_loadRaceArmFirstFrame;
void mc2::VkSceneRenderer::renderListsDynamicShadowPass (RenderSubmissions& submissions)
{

		// Publish this frame's poses before fitting or drawing the mover map.
		// The colour island consumes this same snapshot after terrain.
		{ ZoneScopedN("DSP.MechBatcherFlush"); mc2_hitch2::Scope hs("dsp.mechFlush"); GpuMechBatcher::instance().flush(); }
		if (gos_IsModernShadowPathActive()) {
			{ mc2_hitch2::Scope hs("dsp.rtRecordFrame"); mc2vk::rt::scene::recordFrame(); }
			const glm::mat4 camera=eye->worldToClipGL();
			float rows[16];
			std::memcpy(rows,&camera,sizeof(rows)); // Camera::projectModernClipGL uses these four explicit rows
			float sun[3]; gos_GetTerrainLightDir(&sun[0],&sun[1],&sun[2]);
			static std::vector<GpuStaticPropInstance> movers;
			static std::vector<GpuStaticPropInstance> buildingLeaves;
			static std::vector<GpuStaticPropInstance> registryMovers;   // the registry prefix of movers: stable while registryStableKey holds
			static uint64_t registryStableKey=0;
			{ ZoneScopedN("DSP.RegistryPrepare"); mc2_hitch2::Scope hsReg("dsp.registryPrepare");
			static std::vector<GpuStaticPropInstance> coldCasters;
			static uint64_t registryGeneration=~0ull, casterVersion=~0ull, casterDelta=~0ull;
			static bool registryMaskReady=false;
			const auto& set=mc2shadow::staticCasterSet();
			const uint64_t generation=GpuStaticPropRegistry::getRegistryGeneration();
			const bool maskReady=mc2_vk_shadow_island_bake_ready()!=0;
			if (generation!=registryGeneration || set.version()!=casterVersion || set.deltaVersion()!=casterDelta || maskReady!=registryMaskReady) {
				GpuStaticPropRegistry::getDynamicPropShadowInstancesExcluding(registryMovers,set.recipeMask());
				// A cold bake takes hundreds of frames. Keep static casters in the
				// live map until its replacement mask is available to receivers.
				if (!maskReady) {
					set.resolve(coldCasters);
					registryMovers.insert(registryMovers.end(),coldCasters.begin(),coldCasters.end());
					buildingLeaves.clear();
				} else {
					// Static buildings self-shadow through the live map like animated ones; the baked mask alone does not reach them.
					buildingLeaves.clear();
					set.appendBuildingLeaves(buildingLeaves);
				}
				registryGeneration=generation; casterVersion=set.version(); casterDelta=set.deltaVersion();
				registryMaskReady=maskReady;
				registryStableKey=((generation*0x100000001b3ull^set.version())*0x100000001b3ull^set.deltaVersion())*0x100000001b3ull^(maskReady?2ull:1ull);
				if (!registryStableKey) registryStableKey=1;
			}
			{ ZoneScopedN("DSP.MoverFeed"); mc2_hitch2::Scope hsMf("dsp.moverFeed");
			movers=registryMovers;
			set.appendMoverLeaves(movers,g_mc2FrameCounter.load(std::memory_order_relaxed));
			mc2shadow::moverPropFeed().append(movers,g_mc2FrameCounter.load(std::memory_order_relaxed)); }
			}
			{ ZoneScopedN("DSP.RunMovers"); mc2_hitch2::Scope hsRm("dsp.runMovers"); mc2_vk_shadow_island_run_movers(rows,sun,movers.data(),static_cast<unsigned int>(movers.size()),buildingLeaves.data(),static_cast<unsigned int>(buildingLeaves.size()),registryStableKey,static_cast<unsigned int>(registryMovers.size())); }
		}
		{ ZoneScopedN("DSP.SubmitFrame"); mc2_hitch2::Scope hsSf("dsp.submitFrame"); mc2_vk_shadow_island_submit_frame(); }
		return;

}

void mc2::VkSceneRenderer::renderListsTerrainSolid (RenderSubmissions& submissions)
{
	// No special depth state for DRAWSOLID terrain

	{
		ZoneScopedN("Render.TerrainSolid");

		// Chunk terrain residency comes from the cached atlas and GPU-arm latches.
		{






			if (g_loadRaceTrace)
			{
				const bool fully = (g_loadRaceAtlasFirstFrame >= 0) &&
					(g_loadRaceArmFirstFrame >= 0);
				g_loadRaceTerrainResidentNow = fully;
				if (fully && g_loadRaceTerrainFirstResidentFrame < 0)
				{
					g_loadRaceTerrainFirstResidentFrame = static_cast<long>(g_mc2FrameCounter.load(std::memory_order_relaxed));
					mc2::fmt::print_out("[LOADRACE] terrain first fully-resident frame={:d} (chunk path: atlas_frame={:d} arm_frame={:d})\n", mc2::fmt::as_i32(g_loadRaceTerrainFirstResidentFrame), mc2::fmt::as_i32(g_loadRaceAtlasFirstFrame), mc2::fmt::as_i32(g_loadRaceArmFirstFrame));
					std::fflush(stdout);
				}
			}
		}

		// Modern path. flush() returns true on success and false on overflow
		// / not-ready / not-killswitched. On false we fall through to the
		// legacy loop for the WHOLE FRAME — never partial-frame. The legacy
		// ring data has been kept in sync by addVertices
		// running unconditionally in quad.cpp.
		// Bucket-census instrumentation.
		// Count legacy-eligible nodes BEFORE flush() runs (both the legacy
		// draw branch at ~1369 and the alternate reset branch at ~1382
		// zero currentVertex per node, so end-of-zone undercounts). The
		// filter mirrors the legacy DRAWSOLID|ISTERRAIN draw-emission
		// predicate so it is apples-to-apples with PatchStream's modern
		// scope.
		bool modernHandled = false;

		if (gos_terrain_indirect::IsFrameSolidArmed()) {
			// Indirect SOLID owns this frame. The SOLID gate-off in setupTextures()
			// already fired, so TerrainPatchStream has no SOLID records — do NOT fall
			// back to flush() when DrawIndirect returns false (plan v2 advisor
			// stop-the-line #1). A false return is a hard failure: logged, arming
			// disabled process-wide; operator advice in event=hard_failure line.
			// Chunk terrain owns the armed SOLID draw.
			modernHandled = true;
		}

		// RENDER-FRAME-PLAN-SCAFFOLD-1: tattle WHICH terrain-solid branch drew this
		// frame. This is the rake-prevention trace — capture takes the legacy MLR
		// branch (modern bridge not armed), which bound TerrainSolid 0x and confused
		// the routing recon. Observe only; no behavior change.
		if (render_frame_plan::traceEnabled()) {
			using namespace render_frame_plan;
			const bool armed = gos_terrain_indirect::IsFrameSolidArmed();
			if (modernHandled && armed)
				trace(Phase::TerrainOpaque, "TerrainSolidLODChunk", PathKind::ApplyPipeline, -1, "TerrainSolid");  // LOD-chunk, routed (ROUTING-1)
			else if (modernHandled)
				trace(Phase::TerrainOpaque, "TerrainSolidThin", PathKind::RawGL, -1, "None");                 // un-armed patch-stream flush
			else
				trace(Phase::TerrainOpaque, "TerrainLegacyMLR", PathKind::MLR, -1, "None");                   // legacy master-node fall-through
		}


		bool bSkip_DRAWSOLID = false;
		for (long i=0;i<submissions.nextAvailableVertexNode && !bSkip_DRAWSOLID;i++)
		{
				if ((submissions.masterVertexNodes[i].flags & MC2_DRAWSOLID) &&
					(submissions.masterVertexNodes[i].vertices))
				{
					// LEGACY-MLR-DELETE-1: legacy masterVertexNode terrain draw retired. Terrain solid is
					// owned by LOD-chunk (gamecam.cpp) / indirect bridge / patch-stream. A terrain node
					// must NOT draw via this shared MC2_DRAWSOLID loop. Always skip terrain here. If a terrain
					// node arrives with modernHandled==false, no modern path drew terrain this frame — a real
					// regression (terrain would be invisible). Fire the LegacyMLR telemetry counter as a loud
					// tripwire so it surfaces in terrain_path.legacy_mlr instead of silently vanishing.
					if (submissions.masterVertexNodes[i].flags & MC2_ISTERRAIN) {
						if (!modernHandled)
							RenderCore::framegraph::noteTerrainPath(RenderCore::framegraph::TerrainPath::LegacyMLR);
						submissions.masterVertexNodes[i].currentVertex = submissions.masterVertexNodes[i].vertices;
						continue;
					}

					gos_SetRenderState( gos_State_TextureAddress, gos_TextureWrap );
					gos_SetRenderState( gos_State_Terrain, 0 );

                    vkLegacySubmitNode(submissions, i, MC2_LEGACY_PASS_SOLID, 0);
					submissions.masterVertexNodes[i].currentVertex = submissions.masterVertexNodes[i].vertices;
				}
			}
		vkLegacyRun(submissions);   // VK-PARITY-F1: queued legacy SOLID nodes -> shared GBuffer
		// Emit one [BUCKET_CENSUS v1] line per frame. Runs
		// after flush() has populated the modern-side stats and after
		// either branch has reset the legacy ring; legacy_eligible was
		// captured pre-flush above. emitCensus() is a no-op when the
		// env var is unset.

	}   // end Render.TerrainSolid zone
}

void mc2::VkSceneRenderer::renderListsGpuStaticProps (RenderSubmissions& submissions)
{
	// Task 10 flush() — moved here from after Render.3DObjects because
	// terrain renders AFTER 3D objects in this codebase; placing our
	// flush earlier meant terrain overwrote our pixels. Running after
	// terrain but before overlays gives buildings the right layering:
	// on top of terrain, below decals/roads.
	{
		ZoneScopedN("Render.GpuStaticProps");


		{
			// Native color/HZB read the prop feed, not the retired GL coalesce
			// base-instance table or its static cull prefix. Only actors with handles
			// need the lagged visibility dispatch below.
			if (gpu_cull::compute_isEnabled()) {
				ZoneScopedN("GpuSP.CullDispatch"); mc2_hitch2::Scope hsCd("gsp.cullDispatch");
				gpu_cull::compute_dispatch();
			}

		}

		// MEASURED-REORDER-SPMECH-1 (tier-C reorder EXPERIMENT, default-OFF):
		// The two opaque flush UNITS below — StaticProp BatcherFlush (+Pass_SpColor
		// timer) and the Mech block (+Pass_Mechs timer) — are the one legal adjacent
		// swap the legal-reorder oracle proved. StaticProp PREP + compute_dispatch
		// (above, inside Render.GpuStaticProps) must stay BEFORE both flushes.
		// Only the two flush units swap order.
		// Gate OFF -> today's order verbatim (byte-identical).
		// Gate ON -> mech flush, then static-prop flush.
		static const bool s_reorderSpMech = false;

		// Unit A: static-prop batcher flush, scoped by Pass_SpColor. Captured pre-
		// flush eligibility lives in the extern flags read in Render.GpuStaticProps;
		// re-read here (same flags) so the flush still respects the GPU-path gate.
		auto runSpFlushUnit = []() {


			{
				ZoneScopedN("GpuSP.BatcherFlush");
				{ mc2_hitch2::Scope hs("gsp.batcherFlush"); GpuStaticPropBatcher::instance().flush(getLastRenderSnapshot()); }
				mc2::ground_last::drain();   // MC2_GROUND_LAST: the prop island did not run; the mechs come next
				{ mc2_hitch2::Scope hs("gsp.rtRecordFrame"); mc2vk::rt::scene::recordFrame(); }
			}
		};

		// Unit B: GPU mech batcher Slice A flush — runs adjacent to the static-prop
		// flush, inside renderLists(submissions) so terrain has already been emitted by the
		// patch stream and the depth state is set up. Pass_Mechs is a disjoint GL_TIME_ELAPSED scope.
		auto runMechFlushUnit = []() {
			ZoneScopedN("Render.GpuMechs"); mc2_hitch2::Scope hsGm("gsp.mechs");
			// [RENDER_PASS v1] advisory telemetry (env-gated, rate-limited).
			// MECHOPAQUE-NOTE-RELOCATE-1: note fires at the real mech GPU draw
			// site (after shadow, after static-prop flush) — NOT at the preamble.
			// FBO/viewport facts here are draw-time (scene FBO + SceneGEqual depth
			// state established by terrain/static-prop passes above).
			render_contract::noteRenderPass(render_contract::PassIdentity::OpaqueObject,
			                               "GpuMechBatcher_flush(submit)");
			// VK-P14 MECH TIER-1: flush() BUILDS the instance/bone/run feeds (CPU only); the island
			// then co-writes the skinned mechs IN-PLACE into the shared GBuffer. Fail-soft (island 0)
			// = mechs dropped this frame, no corruption.

			if (mc2_vk_mech_island_enabled() && RenderCore::sceneCategoryVisible(RenderCore::kSceneMechs)) {
				ZoneScopedN("Render.GpuMechs.VkTier1");
				if (gosPostProcess* ppVkMech = getGosPostProcess()) {
					(void)mc2_vk_mech_island_run(ppVkMech->getWidth(), ppVkMech->getHeight());
				}
			}
		};

		if (s_reorderSpMech) {
			// EXPERIMENT (gate-ON): swap the two opaque flush units.
			runMechFlushUnit();
			runSpFlushUnit();
		} else {
			// Default path: today's order verbatim — static-prop flush, then mechs.
			runSpFlushUnit();
			runMechFlushUnit();
		}
	}
}

void mc2::VkSceneRenderer::renderListsOverlayBatches (RenderSubmissions& submissions)
{
	// DRAWSOLID done

	// ── New world-space overlay batches ──────────────────────────────────────
	// These draw calls flush batches accumulated during land->render() and
	// the ground-decal producers.  They set their own GL state and restore it.
	// Render order matches design: terrain → cement overlays → decals → (old overlays).
	{
		ZoneScopedN("Render.TerrainOverlays");
		gos_DrawTerrainOverlays();
	}
	// Slice A — cement-overlay static-bake draw. Mirrors the Render.Terrain
	// Mines hook below EXACTLY: gated on IsFrameOverlayArmed() (default OFF
	// unless MC2_TERRAIN_INDIRECT_OVERLAY=1). When armed, the per-quad M2d
	// gos_PushTerrainOverlay producer is skipped (quad.cpp gate-off) and
	// gos_DrawTerrainOverlays above flushes an empty batch (early-return);
	// DrawDecalStatic draws the persistent static bake instead. Placed right
	// after Render.TerrainOverlays so the static cement composites in the
	// same slot the per-frame batch used (before mines/decals/old overlays).
	{
		ZoneScopedN("Render.TerrainOverlaysStatic");
		if (gos_terrain_indirect::IsFrameOverlayArmed()) {
			gos_terrain_indirect::DrawDecalStatic();
		}
	}
	// PR2c Stage 2c — mine static-bake draw. Hooks between TerrainOverlays
	// and Decals so mines composite ABOVE cement/road overlays and BENEATH
	// the decal batch (state=2 blown-mine sprites coexist with its decals).
	// Default-off: IsFrameMineArmed() returns false unless
	// MC2_TERRAIN_INDIRECT_MINE=1 AND the texture-array has been built.
	{
		ZoneScopedN("Render.TerrainMines");
		if (gos_terrain_indirect::IsFrameMineArmed()) {
			gos_terrain_indirect::DrawMineStatic();
		}
	}
	{
		ZoneScopedN("Render.Decals");
		gos_DrawDecals();
	}
	// VK-PARITY-OVERLAY-1: the static cement/road overlay bake and the decal batch were queued
	// (not GL-drawn) when the terrain island is armed; draw them into the shared GBuffer now,
	// in the same slot (after terrain/objects, before the old overlays).
	if (mc2_vk_overlay_enabled())
	{
		if (gosPostProcess* ppVkOv = getGosPostProcess())
			(void)mc2_vk_overlay_run(ppVkOv->getWidth(), ppVkOv->getHeight());
	}
	// Weapon impact decals: after the opaque scene and its decal batch, before water and transparent effects.
	{
		ZoneScopedN("Render.ImpactDecals");
		if (gosPostProcess* ppImpact = getGosPostProcess())
			(void)mc2_vk_impact_decals_run(ppImpact->getWidth(), ppImpact->getHeight());
	}
	// ── End new world-space overlay batches ───────────────────────────────────
}
