#include "render_snap.h"
#include "pilot_flight.h"
#include "sim_overlap.h"
#include "mech_texname_derive.h"
#include "terrain_runtime.h"
#include <algorithm>
#include <cmath>  // before any other include: which sqrt/pow overload a call binds must not depend on include order
#include <utility>
#include <atomic>
#include <cstring>
#include "../GameOS/gameos/hitch_stats.h"
#include <string>
#include "../3rdparty/glm/glm/gtc/matrix_transform.hpp"
#include "utils/mc2log.h"
// Mech3DAppearance: bounds recalculation, render and renderShadows, with the MLR draw / light-row / FX-count counters they feed.
// Declared in the class headers; shared names in mech3d_internal.h.
#include "mech3d_internal.h"
#include "lod_pop_census.h"
#include "../code/render_view.h"
#include "../RenderCore/axis_convert.h"
#include "mc2fmt.h"
#include "diagnostic_trace.h"
#include "../RenderCore/water_reactive.h"
#include "../GameOS/gameos/shadow_mover_fit.h"   // 649c: sweptShadowInView
#include "../GameOS/gameos/terrain_field_store.h"

// M2.5 (Q6 amendment 2): always-on MLR mech draw counter. Incremented
// at the legacy mechShape->Render(true) fallback site (~line 2623) so
// the M2.6 readiness decision rule has live data on Path-B incidence.
// NOT env-gated: M2.6 must consult this number regardless of
// MC2_OBJECT_ID_BUFFER state. Consumed per-mission by
// GpuMechBatcher::onMapUnload() via consumeAndResetMlrMechDraws().
static uint64_t s_mlrMechDrawsThisMission = 0;

// M2.5: getter for the per-mission MLR draw count, callable from
// GpuMechBatcher::onMapUnload() in a different TU. Declaration in
// gos_mech_batcher.cpp is at file scope per external-review C1.
extern "C" uint64_t consumeAndResetMlrMechDraws() {
    const uint64_t v = s_mlrMechDrawsThisMission;
    s_mlrMechDrawsThisMission = 0;
    return v;
}

// MC2_MECH_LOD_TRACE=1: per-actor LOD-swap boundary print.
static const bool s_mechLodTrace = false;

// MECH-LIGHTROW-FRESHNESS-1 counters. These are the UNCAPPED truth; the stderr
// lines below are capped/one-shot, so nobody should ever count log lines.
// s_mechStaleLightRowStale is the instrument that decides whether this gate
// is inert or load-bearing: zero in steady state means the mech submit path
// never actually holds a stale stamp, and the gate is inert rather than wrong.
// MECH-DECLINE-FIX-1: renamed from s_mechStaleLightRowDeclines. Nothing is
// declined any more (see the submit site) -- the counter records DETECTIONS.
static uint64_t s_mechStaleLightRowStale    = 0;
static uint64_t s_mechLightRowOutOfRange    = 0;

// MECH-DECLINE-FIX-1: per-mission consume accessor so the always-on
// [MECHBATCHER v1] onMapUnload summary can surface these totals. Mirrors the
// consumeAndResetMlrMechDraws() pattern directly above -- same TU-crossing
// shape, same per-mission reset semantics. Without this the counters were
// readable ONLY from their own once-per-mech-type stderr line, which means a
// count that starts or grows after that first line was unobservable, and the
// advice "check the counter on your first launch" was unexecutable.
extern "C" void consumeAndResetMechLightRowCounters(uint64_t* staleOut,
                                                    uint64_t* oobOut) {
    if (staleOut) *staleOut = s_mechStaleLightRowStale;
    if (oobOut)   *oobOut   = s_mechLightRowOutOfRange;
    s_mechStaleLightRowStale = 0;
    s_mechLightRowOutOfRange = 0;
}

// MC2_FX_COUNT_LOG=1: env-gated per-effect-site GOSFX draw counter for the
// Mech3DAppearance::render() effect sites. Default OFF, zero behavior change.
// Counts draw attempts (control reaching the site); emits a [FX_COUNT v1]
// summary line every 9000 ticks. Agent-checkable oracle for effect counts.
static const bool s_fxCountLog = false;
namespace {
	enum class FxSite {
		FX_RDUST=0, FX_LDUST, FX_JUMP, FX_LBOOM, FX_RBOOM,
		FX_CSMOKE, FX_SMOKE, FX_WAKE, FX_HELIDUST, FX_RARMSMOKE, FX_LARMSMOKE,
		FX_SITE_COUNT
	};
	using enum FxSite;
	static constexpr int FX_SITE_COUNT_I = std::to_underlying(FxSite::FX_SITE_COUNT);
	static unsigned long long s_fxDrawCounts[FX_SITE_COUNT_I] = {0};
	static unsigned long long s_fxTotalDraws = 0;
	static void fxCountTick(FxSite site) {
		++s_fxDrawCounts[std::to_underlying(site)];
		if ((++s_fxTotalDraws % 9000ULL) == 0ULL) {
			MC2_DIAGF(
				"[FX_COUNT v1] event=summary total=%llu rDust=%llu lDust=%llu jump=%llu "
				"lBoom=%llu rBoom=%llu critSmoke=%llu smoke=%llu wake=%llu heliDust=%llu "
				"rArmSmoke=%llu lArmSmoke=%llu\n",
				s_fxTotalDraws,
				s_fxDrawCounts[std::to_underlying(FX_RDUST)], s_fxDrawCounts[std::to_underlying(FX_LDUST)], s_fxDrawCounts[std::to_underlying(FX_JUMP)],
				s_fxDrawCounts[std::to_underlying(FX_LBOOM)], s_fxDrawCounts[std::to_underlying(FX_RBOOM)], s_fxDrawCounts[std::to_underlying(FX_CSMOKE)],
				s_fxDrawCounts[std::to_underlying(FX_SMOKE)], s_fxDrawCounts[std::to_underlying(FX_WAKE)], s_fxDrawCounts[std::to_underlying(FX_HELIDUST)],
				s_fxDrawCounts[std::to_underlying(FX_RARMSMOKE)], s_fxDrawCounts[std::to_underlying(FX_LARMSMOKE)]);
		}
	}
	// Shutdown emit via atexit() — mirrors the proven shutdownTexResolveTable
	// pattern (tex_resolve_table.cpp). A static with a CONSTRUCTOR side
	// effect runs reliably at dynamic-init; the registered handler fires at
	// clean process exit and always prints final per-site totals (even total=0
	// if a short/idle mission drew no effects — proves the chain end to end).
	static void fxCountEmit() {
		if (!s_fxCountLog) return;
		MC2_DIAGF(
			"[FX_COUNT v1] event=shutdown total=%llu rDust=%llu lDust=%llu jump=%llu "
			"lBoom=%llu rBoom=%llu critSmoke=%llu smoke=%llu wake=%llu heliDust=%llu "
			"rArmSmoke=%llu lArmSmoke=%llu\n",
			s_fxTotalDraws,
			s_fxDrawCounts[std::to_underlying(FX_RDUST)], s_fxDrawCounts[std::to_underlying(FX_LDUST)], s_fxDrawCounts[std::to_underlying(FX_JUMP)],
			s_fxDrawCounts[std::to_underlying(FX_LBOOM)], s_fxDrawCounts[std::to_underlying(FX_RBOOM)], s_fxDrawCounts[std::to_underlying(FX_CSMOKE)],
			s_fxDrawCounts[std::to_underlying(FX_SMOKE)], s_fxDrawCounts[std::to_underlying(FX_WAKE)], s_fxDrawCounts[std::to_underlying(FX_HELIDUST)],
			s_fxDrawCounts[std::to_underlying(FX_RARMSMOKE)], s_fxDrawCounts[std::to_underlying(FX_LARMSMOKE)]);
		std::fflush(stdout);
	}
	// atexit registration happens once from Mech3DAppearance::render() (a code
	// path guaranteed to run), not from a discardable anon-namespace static.
}

float g_pilotJumpFlameScale = 1.0f;   // jump-jet flame size: pilot mode sets it below 1 while a pilot view is active
bool g_pilotLiftJumpCull = false;   // set by pilot mode (code/pilot_drive.cpp) while a pilot view is active

// The lowest terrain height: the same reach the mover map uses for its swept test (vulkan_mover_shadow.cpp updateGround).
static float mc2MoverShadowGround()
{
	static std::atomic<uint64_t> version{~0ull};
	static std::atomic<float> ground{0.0f};
	if (const auto* store = gos_TerrainFieldStore(); store && store->heightVersion() != version.load(std::memory_order_relaxed)) {
		const auto& h = store->height();
		ground.store(h.empty() ? 0.0f : *std::min_element(h.begin(), h.end()), std::memory_order_relaxed);
		version.store(store->heightVersion(), std::memory_order_relaxed);
	}
	return ground.load(std::memory_order_relaxed);
}

bool mc2MoverShadowInView(const glm::vec3& center, float radius)
{
	if (!eye) return false;
	float sun[3] = {0.0f, 0.0f, 1.0f};
	gos_GetTerrainLightDir(&sun[0], &sun[1], &sun[2]);
	const glm::mat4 camera = eye->worldToClipGL();
	float rows[16];
	std::memcpy(rows, &camera, sizeof(rows));
	return mc2shadow::sweptShadowInView({{center.x, center.y, center.z}, radius}, {sun[0], sun[1], sun[2]}, mc2MoverShadowGround(), rows);
}

bool Mech3DAppearance::recalcBounds (void)
{
	// DEGRADE-DON'T-CRASH: no base shape (partial import) -> treat as not in
	// view; the mechShape->GetNodeNameId() / LOD-swap derefs below are unsafe.
	if (!mechShape)
	{
		setVisibilityGatesFromLegacy(false);
		return inView;
	}

	Stuff::Vector4D tempPos;
	bool wasInView = inView;
	// Pilot chase camera: a mech in a jump flies its arc in the animation root, far above its ground position, and the camera frames it there. The field-of-view
	// admission would test the ground point and cull the airborne mech from the frame, so while a pilot view is active the cull point rises with the arc.
	const auto* flight = mc2::pilot::flightFor(this);
	glm::vec3 cullPos = flight ? flight->centre : position;
	if (!flight && g_pilotLiftJumpCull && (isInJump() || isJumpAirborne())) {
		const glm::vec3 n = getNodeNamePosition("cockpit");
		if (std::isfinite(n.z) && n.z > cullPos.z) cullPos.z = n.z;
	}
	setVisibilityGatesFromLegacy(false);
	float eyeDistance = 0.0f;

	if (eye)
	{
		//ALWAYS need to do this or select is YAYA
		// [PROJECTZ:ScreenXYOracle id=mech3d_screen_pos]
		eye->projectForScreenXY(cullPos,screenPos);
		
		if (eye->usePerspective)
		{
			glm::vec3 Distance;
			glm::vec3 objPosition;
			glm::vec3 eyePosition(eye->getCameraOrigin());
			mc2ToRender(objPosition, cullPos);
	
			Distance = objPosition - eyePosition;
			eyeDistance = glm::length(Distance);
			if (eyeDistance > Camera::MaxClipDistance)
			{
				hazeFactor = 1.0f;
				setVisibilityGatesFromLegacy(false);
			}
			else if (eyeDistance > Camera::MinHazeDistance)
			{
				Camera::HazeFactor = Camera::fogHaze(eyeDistance);
				setVisibilityGatesFromLegacy(true);
			}
			else
			{
				Camera::HazeFactor = 0.0f;
				setVisibilityGatesFromLegacy(true);
			}
			
			if (inView)
			{
				glm::vec3 Distance;
				glm::vec3 objPosition;
				glm::vec3 eyePosition(eye->getCameraOrigin());
				mc2ToRender(objPosition, cullPos);
		
				Distance = objPosition - eyePosition;
				Distance = glm::normalize(Distance);
				
				float cosine = glm::dot(Distance, eye->getLookVector());
 				if (cosine > eye->cosHalfFOV)
					setVisibilityGatesFromLegacy(true);
				else
					setVisibilityGatesFromLegacy(false);
			}
		}
		else
		{
			Camera::HazeFactor = 0.0f;
			setVisibilityGatesFromLegacy(true);
		}
		
		if (inView)
		{
			if (reloadBounds)
				mechType->reinit();

			
			// do a rough check if on screen.  If no where near, do NOT do the below.
			// Mighty mighty slow!!!!
			// Use the original check done before all this 3D madness.  Dig out sourceSafe tomorrow!
			tempPos = screenPos;
			upperLeft.x = tempPos.x;
			upperLeft.y = tempPos.y;
			
			lowerRight.x = tempPos.x;
			lowerRight.y = tempPos.y;
			
			upperLeft.x += (mechType->boundsUpperLeftX * eye->getScaleFactor());
			upperLeft.y += (mechType->boundsUpperLeftY * eye->getScaleFactor());
	
			lowerRight.x += (mechType->boundsLowerRightX * eye->getScaleFactor());
			lowerRight.y += (mechType->boundsLowerRightY * eye->getScaleFactor());

			if ((lowerRight.x >= 0) && (lowerRight.y >= 0) &&
				(upperLeft.x <= eye->getScreenResX()) &&
				(upperLeft.y <= eye->getScreenResY()))
			{
				glm::vec3 boxCoords[8];
				Stuff::Vector4D bcsp[8];
	
				if (rootNodeIndex == -1)
					rootNodeIndex = mechShape->GetNodeNameId("joint_root");

				//Gotta let the NodeIdPosition know that its matrix is valid or invalid so this actually does clip mech to screen!!
				// Leave the old one in place until we are inView again!
				// Should fix flickering on screen edge?  It does.  Must let jump flicker or he never comes down.
				setVisibilityGatesFromLegacy(wasInView);
				if (inView || (unitAnim().currentGestureId == 20))
					baseRootNodeDifference = (getNodeIdPosition(rootNodeIndex).z - position.z) - baseRootNodeHeight;

				if (inView && isHelicopter)
					baseRootNodeDifference -= HELICOPTER_FACTOR;

				setVisibilityGatesFromLegacy(true);

				if (InEditor)
				{
					if (isHelicopter)
						baseRootNodeDifference = 0.0f - HELICOPTER_FACTOR;
					else
						baseRootNodeDifference = 0.0f;
				}

				boxCoords[0].x = position.x + mechType->typeUpperLeft.x;
				boxCoords[0].y = position.y + mechType->typeUpperLeft.y;
				boxCoords[0].z = position.z + mechType->typeUpperLeft.z + baseRootNodeDifference;
	
				boxCoords[1].x = position.x + mechType->typeUpperLeft.x;
				boxCoords[1].y = position.y + mechType->typeLowerRight.y;
				boxCoords[1].z = position.z + mechType->typeUpperLeft.z + baseRootNodeDifference;
	
				boxCoords[2].x = position.x + mechType->typeLowerRight.x;
				boxCoords[2].y = position.y + mechType->typeUpperLeft.y;
				boxCoords[2].z = position.z + mechType->typeUpperLeft.z + baseRootNodeDifference;
	
				boxCoords[3].x = position.x + mechType->typeLowerRight.x;
				boxCoords[3].y = position.y + mechType->typeLowerRight.y;
				boxCoords[3].z = position.z + mechType->typeUpperLeft.z + baseRootNodeDifference;
	
				boxCoords[4].x = position.x + mechType->typeLowerRight.x;
				boxCoords[4].y = position.y + mechType->typeLowerRight.y;
				boxCoords[4].z = position.z + mechType->typeLowerRight.z + baseRootNodeDifference;
	
				boxCoords[5].x = position.x + mechType->typeLowerRight.x;
				boxCoords[5].y = position.y + mechType->typeUpperLeft.y;
				boxCoords[5].z = position.z + mechType->typeLowerRight.z + baseRootNodeDifference;
	
				boxCoords[6].x = position.x + mechType->typeUpperLeft.x;
				boxCoords[6].y = position.y + mechType->typeLowerRight.y;
				boxCoords[6].z = position.z + mechType->typeLowerRight.z + baseRootNodeDifference;
	
				boxCoords[7].x = position.x + mechType->typeUpperLeft.x;
				boxCoords[7].y = position.y + mechType->typeUpperLeft.y;
				boxCoords[7].z = position.z + mechType->typeLowerRight.z + baseRootNodeDifference;
	
				if (flight) flight->centreBox(boxCoords);
				mc2snap::liftBoxZ(boxCoords, visualDelta_);   // UNIT-VISUAL-SNAP-2: selection box follows the drawn mesh

				float maxX = 0.0f, maxY = 0.0f;
				float minX = 0.0f, minY = 0.0f;

				for (long i=0;i<8;i++)
				{
					// [PROJECTZ:ScreenXYOracle id=mech3d_box_rect]
					eye->projectForScreenXY(boxCoords[i],bcsp[i]);
					if (!i)
					{
						maxX = minX = bcsp[i].x;
						maxY = minY = bcsp[i].y;
					}
					
					if (i)
					{
						maxX = std::max(maxX, bcsp[i].x);
						
						minX = std::min(minX, bcsp[i].x);
							
						maxY = std::max(maxY, bcsp[i].y);
						
						minY = std::min(minY, bcsp[i].y);
					}
				}
		
				upperLeft.x = minX;
				upperLeft.y = minY;
				lowerRight.x = maxX;
				lowerRight.y = maxY;
				
				// C3: when GPU cull is active, a GPU-visible actor must run LOD-swap
				// even if the CPU screen-rect test disagrees (N-1 lag can diverge).
				const bool cpuScreenRect = (lowerRight.x >= 0) && (lowerRight.y >= 0) &&
					(upperLeft.x <= eye->getScreenResX()) &&
					(upperLeft.y <= eye->getScreenResY());
				// Only consult GPU visibility when readback is actually enabled.
				// LIFECYCLE=1 without READBACK=1 makes readback_isActorVisibleLagged fail-open
				// (returns true for every actor), which would unconditionally widen the LOD-swap
				// block and cause a perf regression instead of a win.
				const bool rbVisible = (s_gpuCullLifecycle && gpu_cull::readback_isEnabled())
					? gpu_cull::readback_isActorVisibleLagged(static_cast<uint32_t>(actorHandle_))
					: false;
				if (cpuScreenRect || rbVisible)
				{
					setVisibilityGatesFromLegacy(cpuScreenRect || rbVisible);
					
					if (status != OBJECT_STATUS_DESTROYED)
					{
						bool baseLOD = true;
						DWORD selectLOD = 0;
						if (useHighObjectDetail)
						{
							//Set LOD of Model here because we have the distance and we KNOW we can see it!
							for (long i=1;i<MAX_LODS;i++)
							{
								if (mechType->mechShape[i] && mechType->mechShape[i]->GetNumShapes() && (eyeDistance > mechType->lodDistance[i]))
								{
									baseLOD = false;
									selectLOD = i;
								}
							}
						}
						else
						{
							if (mechType->mechShape[1] && mechType->mechShape[1]->GetNumShapes())
							{
								baseLOD = false;
								selectLOD = 1;
							}
						}

						if (selectLOD != currentLOD)
						{
							mc2::lodpop::census().note(mc2::lodpop::Kind::Mech, eye && eye->usePerspective ? eyeDistance / worldUnitsPerMeter : -1.0f);   // ENGINE-ARCH-02.5: log only
							if (s_mechLodTrace) {
								mc2::fmt::print_err("[MECHLOD v1] event=lod_swap actor={:016X} old_lod={:d} new_lod={:d}\n", mc2::fmt::as_ptr(static_cast<void*>(this)), mc2::fmt::as_u32(static_cast<unsigned long>(currentLOD)), mc2::fmt::as_u32(static_cast<unsigned long>(selectLOD)));
							}
							currentLOD = selectLOD;

							BYTE alphaValue = mechShape->GetAlphaValue();
							//mechShape->ClearAnimation();	//DO NOT do this with animating things!!
							mc2mechanim::UnregisterImportedActor(mechShape);	// IMPORTED-ACTOR-STABLE-KEY-1
							mechShapeOwner_.reset();
							mechShape = nullptr;

							mechShapeOwner_.reset(mechType->mechShape[currentLOD]->CreateFrom());
							mechShape = mechShapeOwner_.get();
							mechShape->SetAlphaValue(alphaValue);

							DWORD r, g, b;
							getPaintScheme(r, g, b);
							resetPaintScheme(r,g,b);

							if (unitAnim().rightArmOff)
								mechShape->StopUsing("joint_ruarm");

							if (unitAnim().leftArmOff)
								mechShape->StopUsing("joint_luarm");
						}

						if (currentLOD && baseLOD)
						{
							currentLOD = 0;

							BYTE alphaValue = mechShape->GetAlphaValue();
							mc2mechanim::UnregisterImportedActor(mechShape);	// IMPORTED-ACTOR-STABLE-KEY-1
							mechShapeOwner_.reset();
							mechShape = nullptr;

							mechShapeOwner_.reset(mechType->mechShape[currentLOD]->CreateFrom());
							mechShape = mechShapeOwner_.get();
							mechShape->SetAlphaValue(alphaValue);

							DWORD r, g, b;
							getPaintScheme(r, g, b);
							resetPaintScheme(r,g,b);

							if (unitAnim().rightArmOff)
								mechShape->StopUsing("joint_ruarm");

							if (unitAnim().leftArmOff)
								mechShape->StopUsing("joint_luarm");
						}

						mechType->setAnimation(mechShape,unitAnim().currentGestureId);
					}
				}
				else
				{
					setVisibilityGatesFromLegacy(false);		//Did alot of extra work checking this, but WHY draw and insult to injury?
				}
			}
			else
			{
				setVisibilityGatesFromLegacy(false);
			}
		}
	}

	// 649c: off the view, the body box swept along the sun may still put its shadow on screen (the type box, as the selection box).
	shadowInView = false;
	if (!inView && eye && mechType)
	{
		const glm::vec3 lo = mechType->typeUpperLeft, hi = mechType->typeLowerRight;
		const glm::vec3 center = position + (lo + hi) * 0.5f + glm::vec3(0.0f, 0.0f, baseRootNodeDifference + visualDelta_);
		shadowInView = mc2MoverShadowInView(center, glm::length(hi - lo) * 0.5f);
	}

	return(inView);
}

long Mech3DAppearance::render (long depthFixup)
{
	// The draw reads the presented pose (renderAnim_ and the presentation-pass members, settled at extract) and the
	// frame's gosFX clones. The tick writes only the sim* staging block (simPose*, pendingSim*, simPosition_ ...), which
	// this function never touches, so it may overlap the tick.
	if (!eye) return 0;
	// FX_COUNT one-time init: register the shutdown emit from a code path that
	// is guaranteed to run (a discardable anon-namespace static can be elided
	// by /OPT:REF). Unconditional init print proves render() runs + flag state.
	{
		static bool s_fxInitDone = false;
		if (!s_fxInitDone) {
			s_fxInitDone = true;
			MC2_DIAGF("[FX_COUNT v1] event=init flag=%d\n", s_fxCountLog ? 1 : 0);
			std::fflush(stdout);
			if (s_fxCountLog) std::atexit(&fxCountEmit);
		}
	}

	// DEGRADE-DON'T-CRASH: a partially-imported mech (no base shape) leaves
	// mechShape NULL (see init()). Render nothing rather than deref NULL.
	if (!mechShape)
	{
		// DIAG (GPU-MECH-EQUIV recon): capture the null-shape invisible cohort
		// (Cohort B — broken appearance type with mechShape==NULL early-outs here,
		// before both GPU submit and CPU fallback). Gated by MC2_MECH_RESTORE_TRACE.
		{
			static const bool s_mrtNull = false;
			static int s_nullEmits = 0;
			if (s_mrtNull && s_nullEmits < 20000) {
				++s_nullEmits;
				mc2::fmt::print_err("[MECHRESTORE v1] event=nullshape frame={:d} actor={:d} type={:016X} status={:d}\n", mc2::fmt::as_u32(static_cast<unsigned>(g_mc2FrameCounter.load(std::memory_order_relaxed))), mc2::fmt::as_u32(static_cast<unsigned long>(actorHandle_)), mc2::fmt::as_ptr(static_cast<void*>(mechType)), mc2::fmt::as_i32(static_cast<int>(status)));
			}
		}
		return NO_ERR;
	}

	// Force textures to reload due to unique instance.
	mechShape->SetTextureHandle(0,localTextureHandle);

	if (rightArm)
		rightArm->SetTextureHandle(0,localTextureHandle);

	if (leftArm)
		leftArm->SetTextureHandle(0,localTextureHandle);

	const bool mechShouldRender = s_gpuCullLifecycle
			? (gpu_cull::readback_isActorVisibleLagged(static_cast<uint32_t>(actorHandle_)))
			: inView;
	// The render gate (GPU-lagged when the cull lifecycle is on), not the CPU inView, says whether the body is drawn.
	mc2::waterreactive::buffer().submit(reinterpret_cast<uintptr_t>(this), mc2::render_view::clock().scenarioTime,
		position.x, position.y, getRadius() * 0.35f,
		presentedAnimation().wakeRequested && status == OBJECT_STATUS_NORMAL && !isHelicopter && presentedAnimation().currentGestureId != 20,
		visible && mechShouldRender && mc2_vis::meshDrawn(buildVisState()), true);
	// 649c: a body off the view whose swept shadow meets it, or hidden by the cockpit eye, is submitted shadow-only; the
	// cockpit eye keeps its effects. The lagged GPU cull skip below gates only a drawn body.
	const MechBodyDraw bodyDraw = mechBodyDraw(mechShouldRender, visible && contactView.model, false, cockpitHidden, shadowInView);
	if (mechShouldRender || bodyDraw.submit)
	{
		// The native batch has no per-instance fade alpha. Stock hides sensor
		// bodies via mesh alpha; do not submit a known blip as an opaque mech.
		if (bodyDraw.submit || bodyDraw.effects)
		{
			uint32_t color = SD_BLUE;
			uint32_t highLight = 0x007f7f7f;
			if ((teamId > -1) && (teamId < 8)) {
				static uint32_t highLightTable[3] = {0x00007f00, 0x0000007f, 0x007f0000};
				static uint32_t colorTable[3] = {SB_GREEN | 0xff000000, SB_BLUE | 0xff000000, SB_RED | 0xff000000};
				color = colorTable[homeTeamRelationship];
				highLight = highLightTable[homeTeamRelationship];
			}
			if (selected & DRAW_COLORED && duration <= 0 )
			{
				mechShape->SetARGBHighLight(highLight);
			}
			else
			{
				mechShape->SetARGBHighLight(highlightColor);
			}

			Camera::HazeFactor = hazeFactor;

			if (drawFlash)
			{
				mechShape->SetARGBHighLight(flashColor);
			}
			// Call Multi-shape render stuff here.
			// GPU mech batcher Slice A: try GPU submit first; fall back to CPU
			// path if registration / capacity / shader-init says so. Counter
			// recorded BEFORE registration check so eligible-actor totals are
			// accurate even when the actor opts out for unrelated reasons.
			if (!bodyDraw.shadowOnly)
				GpuMechBatcher::instance().recordEligibleActor();

			// Slice C1: render-only mech GPU cull. If
			// the GPU lagged-readback says this actor was invisible last
			// frame, skip the GPU mech submit. We DO NOT bypass mechShape->Render
			// (CPU fallback) because the actor still ran updateGeometry/AI/etc;
			// we just skip writing its geometry into the GPU mech bucket. update()
			// has already run by the time render() is called, so AI/lifecycle/
			// damage all proceed normally for offscreen actors. Independent of
			// MC2_GPU_CULL_LIFECYCLE which gates a separate concern.
			// Stale readback semantics: returns true (visible) for actors with
			// no readback record yet (newly spawned), so this is fail-open in
			// uncertainty. One frame of stale "invisible" → one frame of
			// missing render, recovered next frame at 60Hz.
			bool mechGpuCullSkip = false;
			{
				// CONSERVATIVE-OR (mirrors terrobj.cpp / static-prop fix):
				// the lagged GPU readback may CONFIRM invisibility but must
				// NOT DENY visibility. Only skip the GPU submit when BOTH the
				// lagged readback AND the CPU inView test agree the mech is
				// offscreen. The lagged readback is unstable frame-to-frame
				// (d65552ab made readback default-ON; slot rotation + camera
				// motion flip it even for a dead-center actor). When it flipped
				// to "invisible" we skipped the GPU submit and fell back to the
				// CPU mechShape->Render() path, which does not actually draw
				// while GPU mech batching owns rendering -> the mech vanished
				// for that frame -> center-screen flicker. Requiring CPU
				// inView agreement means an in-view mech is never skipped, so
				// it is always GPU-drawn; only genuinely-offscreen mechs (both
				// signals agree) still skip, preserving the cull perf win.
				const bool lagVis = gpu_cull::readback_isActorVisibleLagged(
				    static_cast<uint32_t>(actorHandle_));
				if (!lagVis && !inView && !bodyDraw.shadowOnly) {
					mechGpuCullSkip = true;
				}
			}

			bool gpuMechSubmitted = false;
			if (!mechGpuCullSkip && g_drawMechs) {
				// Replicate the highlight selection from the CPU SetARGBHighLight
				// branches above so the GPU path sees the same color choice.
				uint32_t gpuHighlightARGB = highLight;
				if (selected & DRAW_COLORED && duration <= 0)
					gpuHighlightARGB = highLight;
				else
					gpuHighlightARGB = static_cast<uint32_t>(highlightColor);
				if (drawFlash)
					gpuHighlightARGB = static_cast<uint32_t>(flashColor);

				const Mech3DAppearance& body = guest_ ? *guest_ : *this;   // 2289: the drawn body; state, flags and ids stay the host's
				GpuMechSubmitDesc desc{};
				desc.mechShape      = body.mechShape;
				desc.mechType       = body.mechType;
				// Damaged shapes have different vertices/node counts from the living
				// LOD. Submit their pre-registered shape record, as vehicles do.
				if (body.mechShape->GetMultiType() != body.mechType->mechShape[body.currentLOD].get())
					desc.mechType = nullptr;
				desc.currentLOD     = static_cast<int>(body.currentLOD);
				desc.slot0TexHandle = static_cast<uint32_t>(body.localTextureHandle);
				// AO-1: carry the AO slot (0 when no/failed AO). HAS_AO bit (4) added
				// below ONLY if aoValid, so the shader samples unit 6 iff a real AO loaded.
				desc.slot6TexHandle = body.stockPbr.orm ? body.stockPbr.orm.get() : (body.aoValid ? static_cast<uint32_t>(body.aoTextureHandle) : 0u);
				// NORMALS-1: carry the normal-map slot. HAS_NORMAL bit (5) added below ONLY
				// if normalValid, so the shader samples unit 7 iff a real normal map loaded.
				desc.slot7TexHandle = body.stockPbr.normal ? body.stockPbr.normal.get() : (body.normalValid ? static_cast<uint32_t>(body.normalTextureHandle) : 0u);
				// Slice B1: use the dedup-cache slot populated by
				// CacheGpuLightData() in update() (mech3d.cpp — the ONLY
				// writer that ever runs on a mech shape).
				// MECH-LIGHTROW-FRESHNESS-1 (default-ON; =0 reverts bit-for-bit)
				// THE DEFECT. cachedGpuLightIndex_ names a DYNAMIC light-table
				// slot, and dynamic slots are rebased EVERY FRAME:
				// legacy texture manager::resetLightData (mclib/txmmgr.cpp)
				// resets lightDataStructuresCount to the static high-water and
				// clears every dedup map, its own comment (txmmgr.cpp)
				// stating that prior-frame hash->slot entries "are invalid". An
				// index minted on frame N can therefore name a DIFFERENT actor's
				// row -- or no written row at all -- on frame N+1. cachedFrame_
				// is the companion stamp saying which frame it was minted on.
				// This site was the ONLY one of the four consumers of that field
				// that never read the stamp. The other three all do:
				//   msl.cpp          requires it, re-gathers
				//   gos_static_prop_registry.cpp  requires it, drops the draw
				//   gos_static_prop_batcher.cpp   requires it, re-gathers
				// shaders/mech.vert and index light[] with NO bounds
				// check, so a stale or never-written row shades the mech with
				// zeroes. The pre-slice fallback was `= 0` -- a REAL slot, not a
				// sentinel -- which is exactly what made the failure silent.
				// WHY THIS PATH NO LONGER DECLINES -- MECH-DECLINE-FIX-1.
				// db221dcc2 shipped a DECLINE here on the stated ground that
				// "declining leaves gpuMechSubmitted false and the CPU MLR path
				// draws the mech at mechShape->Render(true)". THAT IS FALSE IN
				// THE CONFIGURATION WHERE THE DECLINE CAN FIRE, and the proof is
				// the enclosing gate of this very block:
				//     if (!mechGpuCullSkip && g_drawMechs
				//         && !previewContext)                     <--
				// Both surviving terms are exactly the conditions under which
				// updateGeometry picks a FAST-TRANSFORM variant for mechShape
				//: previewContext forces the full TransformMultiShape,
				// So whenever we are inside this block, mechShape was transformed
				// by _HierarchyOnly (the default: MC2_GPU_MECHS is on and
				// the modern shadow path is active) or by _PositionsOnly.
				// _HierarchyOnly delegates to
				// TransformMultiShape_BuildRecipe (msl.cpp), which sets
				// s_buildRecipeOnly, and msl.cpp then does `continue` BEFORE
				// the per-leaf dispatch -- so TG_Shape::MultiTransformShape never
				// runs, `lastTurnTransformed` is never advanced (its only writers
				// are tgl.cpp, all inside the skipped per-leaf
				// dispatchers, plus Touch() which is called on building
				// and tree shapes only, never on mechShape), and TG_Shape::Render
				// returns at the staleness guard tgl.cpp without drawing.
				// The engine already documents this twice, in-tree:
				// "The GPU fast-transform variants (_PositionsOnly /
				//        _HierarchyOnly) leave listOfVertices stale, so
				//        TG_Shape::Render early-returns and the preview goes blank."
				// (MECH-CULL-CPU-FIX) "we skipped the GPU submit and
				//        fell back to the CPU mechShape->Render() path, WHICH DOES
				//        NOT ACTUALLY DRAW while GPU mech batching owns rendering
				//        -> the mech vanished for that frame -> center-screen
				//        flicker."
				// That second one is an OBSERVED runtime bug this file already
				// fixed once. Declining here reintroduced it.
				// AND THE DECLINE WAS WORST IN ITS OWN TARGET CASE. It cannot fire
				// in steady state: Mission::update() calls clearArrays() ->
				// resetLightData() (mission.cpp), then CacheGpuLightData()
				// stamps cachedFrame_ = g_mc2FrameCounter (ungated by cull),
				// then draw_screen() runs this check -- and g_mc2FrameCounter is
				// only incremented AFTER draw_screen (gameosmain.cpp). Reset,
				// stamp and check therefore all sit in one counter epoch and the
				// stamp always matches. The stamp can only go stale when
				// Mech3DAppearance::update() does not run at render cadence, i.e.
				// the Alt+D / Ctrl+R debug toggles the original rationale named --
				// but those skip Mission::update() itself, so resetLightData() does
				// not run either, the light table is NOT rebased, and the "stale"
				// index still names its own correct row. Pre-fix those frames
				// rendered CORRECTLY; post-fix they declined and the mech vanished.
				// SO: keep the detection, drop the diversion. The freshness verdict
				// is now RECORDED and reported (per-mission, always-on, via
				// consumeAndResetMechLightRowCounters) and the submit proceeds with
				// the same index the pre-slice read resolved. If the counter comes
				// back non-zero on a supervised run, the right repair is the one
				// the original slice itself named -- re-stamp the row at update()
				// time -- not a render-time decline onto a path that does not draw.
				// The range check SURVIVES, because mech.vert index light[]
				// with no bounds check and an out-of-range read is undefined. But it
				// now CLAMPS to slot 0 instead of declining: clamping is the
				// pre-slice substitute (a defined, in-range row -- the static/baked
				// prefix under LIGHTBAKE), and unlike declining it still draws. An
				// invisible mech is a worse outcome than a mistinted one for the
				// actors the player aims at and is shot by.
				const uint32_t cachedLI = body.mechShape->getCachedGpuLightIndex();
				{
					const uint32_t cachedFR = body.mechShape->getCachedFrame();
					const bool cacheSet   = (cachedLI != 0xFFFFFFFFu);
					const bool cacheFresh = (cachedFR == g_mc2FrameCounter.load(std::memory_order_relaxed));
					// Same index the pre-slice read resolved. The freshness
					// verdict below RECORDS; it never diverts the submit.
					uint32_t resolvedLI = cacheSet ? cachedLI : 0u;
					if (!cacheSet || !cacheFresh) {
						++s_mechStaleLightRowStale;
						// FAIL-LOUD: one line per distinct mech type, uncapped
						// counter inline. Silence is what let this ship.
						static std::set<const void*> s_loggedStaleMechTypes;
						const auto [loggedType, inserted] = s_loggedStaleMechTypes.insert(static_cast<const void*>(mechType));
						if (inserted) {
							mc2::fmt::print_err("[LIGHTROW_FRESHNESS v1] event=mech_stale_row_detected mechType={:016X} lod={:d} staleIndex={:d} cachedFrame={:d} currentFrame={:d} stale_so_far={:d} (prior-frame light slot; submit PROCEEDS with it -- declining would not draw, see MECH-DECLINE-FIX-1)\n", mc2::fmt::as_ptr(static_cast<void*>(mechType)), mc2::fmt::as_i32(static_cast<int>(currentLOD)), mc2::fmt::as_u32(cachedLI), mc2::fmt::as_u32(cachedFR), mc2::fmt::as_u32(static_cast<unsigned>(g_mc2FrameCounter.load(std::memory_order_relaxed))), mc2::fmt::as_u64(static_cast<unsigned long long>(s_mechStaleLightRowStale)));
							fflush(stderr);
						}
					}
					// RANGE CHECK, now applied to the resolved index on EVERY
					// path (stale included -- a stale index is exactly the one
					// most likely to be out of range after a rebase). Clamps
					// rather than declines; see the block comment above.
					if (mc2::textures::ready() &&
					    resolvedLI >= mc2::vkLights::getLightStructCount()) {
						++s_mechLightRowOutOfRange;
						static bool s_loggedMechOob = false;
						if (!s_loggedMechOob) {
							s_loggedMechOob = true;
							mc2::fmt::print_err("[LIGHTROW_FRESHNESS v1] event=mech_row_out_of_range mechType={:016X} index={:d} liveRowCount={:d} currentFrame={:d} (INVARIANT BREAK -- shader would read light[] out of bounds; CLAMPED to slot 0)\n", mc2::fmt::as_ptr(static_cast<void*>(mechType)), mc2::fmt::as_u32(resolvedLI), mc2::fmt::as_u32(mc2::vkLights::getLightStructCount()), mc2::fmt::as_u32(static_cast<unsigned>(g_mc2FrameCounter.load(std::memory_order_relaxed))));
							fflush(stderr);
						}
						resolvedLI = 0u;
					}
					desc.lightDataIndex = resolvedLI;
				}
				// Slice B+ (2026-05-09): per-actor lightsOut from object
				// status. CPU path at mech3d.cpp sets
				// mechShape->SetLightsOut(true) for these states; GPU path
				// reads bit 1 of inst.renderFlags in mech.vert and skips
				// per-light contributions, leaving only the ambient floor.
				// Owner 11-15: shut-down mechs stay lit.
				const bool lightsOut =
					(status == OBJECT_STATUS_DESTROYED) ||
					(status == OBJECT_STATUS_DISABLED);
				desc.renderFlags    = lightsOut ? 0x2u : 0x0u;  // bit 1
				if (mech_texname::useOrm(static_cast<bool>(body.stockPbr.orm), body.aoValid,
					mc2mechanim::ImportedMechOrmTexName(body.mechType ? body.mechType->mechShape[body.currentLOD].get() : nullptr) != nullptr)) desc.renderFlags |= kMechRenderFlagOrm | 0x10u;
				if (body.stockPbr.normal) desc.renderFlags |= 0x20u;
				if (body.aoValid) desc.renderFlags |= 0x10u;          // AO-1: bit 4 = HAS_AO (handle loaded)
				if (body.normalValid) desc.renderFlags |= 0x20u;      // NORMALS-1: bit 5 = HAS_NORMAL (handle loaded)
				desc.highlightARGB  = gpuHighlightARGB;
				// Slice B2: pack actor hazeFactor [0,1] into the alpha
				// byte of fogARGB. mech.vert combines it with
				// g_scene.fogColor.rgb to drive per-actor fog mix in
				// mech.frag. RGB of fogARGB is unused (the engine fog
				// color is global; per-actor color tinting deferred).
				const float hazeClamped = (hazeFactor < 0.0f) ? 0.0f : (hazeFactor > 1.0f ? 1.0f : hazeFactor);
				const uint8_t hazeByte  = static_cast<uint8_t>((hazeClamped * 255.0f + 0.5f));
				desc.fogARGB        = static_cast<uint32_t>(hazeByte) << 24;

				// M2.5 (Q3 unconditional): forward the M2-stored RenderWorld handle
				// to the GPU. M2 stored the handle on Mech3DAppearance::mechRenderHandle
				// via GameAdapters::Mech::registerMech. M2.5 emits the bits to
				// attachment-2 via mech.frag under MC2_OBJECT_ID_BUFFER.
				// CPU fill is UNCONDITIONAL per spec Q3: env-OFF still pays the
				// load+store (< 10 ns per instance) so instance data shape stays
				// stable; the env gate lives at the GLSL macro level. Realistic
				// cost at mc2_24 (46 mechs): < 1 us per frame.
				// Handle::invalid().raw() == 0 by definition, so any pre-register
				// frame or actor that missed registration writes 0 -- correctly
				// classified as "background" by RenderWorld::lookupAtPixel.
				desc.objectIdRaw    = getRenderWorldHandle().raw();

				// GAMEADAPTERS-VISUAL-STATE-BRIDGE-1: forward the sanitized
				// per-mech visual state pushed by BattleMech::render(). Slice 1
				// only carries it to the SSBO/debug dump; no shader consumes it
				// yet (byte-identical). damage01/flags land in GpuMechInstance;
				// heat01 rides along for the debug dump (always 0, USEHEAT off).
				{
					const RenderCore::MechVisualState& vs = getVisualState();
					desc.heat01      = vs.heat01;
					desc.damage01    = vs.damage01;
					desc.visualFlags = vs.flags;
				}

				// MECH-DECLINE-FIX-1: the light-row freshness verdict no longer
				// gates this submit. db221dcc2 skipped it on a stale row and
				// recorded GpuMechFallbackReason::StaleLightRow, on the false
				// premise that the CPU MLR draw below would pick the mech up;
				// inside this block that draw provably does not draw (see the
				// block comment at the lightDataIndex resolve above). The
				// StaleLightRow reason is therefore no longer recorded -- it can
				// never be a *fallback*, because nothing falls back. The enum
				// member is retained so the reason numbering, kFallbackNames and
				// the kGpuMechFallbackReasonCount static_assert stay stable; the
				// stale-row signal now rides the always-on per-mission
				// [MECHBATCHER v1] event=stale_light_row_summary line instead.
				{
					if (bodyDraw.shadowOnly) desc.renderFlags |= kMechRenderFlagShadowOnly;   // skin, shadows, RT; no depth/colour draw
					gpuMechSubmitted = GpuMechBatcher::instance().submitActor(desc);
					if (gpuMechSubmitted) bodySubmitted_.store(true, std::memory_order_release);
					// Only count as a fallback if the GPU path was nominally
					// enabled at this point. submitActor returns false on
					// (killswitch off || !finalized || shader fail || late
					// registration). Killswitch-off and not-yet-finalized are
					// not "fallbacks" — they're "GPU path not active." Without
					// this gate, every actor in MC2_GPU_MECHS=0 mode is logged
					// as ShaderInitFailure, making the [MECHBATCHER v1]
					// event=summary fallback counters useless.
					if (!gpuMechSubmitted) {
						GpuMechBatcher::instance().recordCpuFallback(
							GpuMechBatcher::instance().wasLastFailureLateRegistration()
								? GpuMechFallbackReason::UnregisteredType
								: GpuMechFallbackReason::ShaderInitFailure);
					}
				}
			}

			// MECH-CULL-CPU-FIX: mechGpuCullSkip gates GPU submit (correct), but must
			// NOT gate the CPU fallback. readback_isActorVisibleLagged() uses lagged
			// GPU cull results; on camera-move frames the lagged readback shows some
			// center-screen mechs as invisible (frustum shifted between readback frame
			// and now), causing them to skip BOTH GPU and CPU render → visual pop.
			// CPU fallback is always safe — it renders via the established CPU path and
			// the mech is properly depth-tested / frustum-clipped by the rasterizer.
			// The GPU cull DOES still gate GpuMechBatcher submission (line above) so
			// off-screen mechs are still excluded from the GPU batcher workload.
			if (!gpuMechSubmitted && g_drawMechs) {
				// M2.5 (Q6 amendment 2): count MLR/CPU-fallback draws so
				// the always-on per-mission mlr_mech_summary line reflects
				// Path-B incidence. M2.6 readiness decision consults this
				// value (spec §12 Q6 amendment 3).
				++s_mlrMechDrawsThisMission;  // the GPU batcher is the only mech draw path; this counts submit failures
			}

			// [MECHRESTORE v1] per-actor submit discriminator. Gated +
			// globally throttled (one load needs only the first frames;
			// per-actor-per-frame in this hot path would flood). The
			// invisible-from-savegame signature is gpuMechSubmitted=0
			// cullSkip=0 finalized=0 for every actor of one type.
			{
				static const bool s_mechRestoreTrace = false;
				static int s_mechRestoreEmits = 0;
				// DIAG (GPU-MECH-EQUIV recon): emit EVERY submitted=0 actor on a
				// separate generous cap (the mech-bay preview consumes the 2000
				// success cap before the mission roster renders). frame + inView
				// let us tell persistent invisibility (same actor failing across
				// many frames, in-view) from a 1-frame spawn transient, and
				// cullSkip vs lateReg tells offscreen-cull from registration-fail.
				static int s_mechRestoreFailEmits = 0;
				const bool emitFail = (!gpuMechSubmitted && s_mechRestoreFailEmits < 20000);
				if (s_mechRestoreTrace && (emitFail || s_mechRestoreEmits < 2000)) {
					if (emitFail) ++s_mechRestoreFailEmits; else ++s_mechRestoreEmits;
					mc2::fmt::print_err("[MECHRESTORE v1] event=submit frame={:d} actor={:d} type={:016X} lod={:d} submitted={:d} cullSkip={:d} lateReg={:d} finalized={:d} status={:d} inView={:d}\n", mc2::fmt::as_u32(static_cast<unsigned>(g_mc2FrameCounter.load(std::memory_order_relaxed))), mc2::fmt::as_u32(static_cast<unsigned long>(actorHandle_)), mc2::fmt::as_ptr(static_cast<void*>(mechType)), mc2::fmt::as_i32(static_cast<int>(currentLOD)), mc2::fmt::as_i32(gpuMechSubmitted ? 1 : 0), mc2::fmt::as_i32(mechGpuCullSkip ? 1 : 0), mc2::fmt::as_i32(GpuMechBatcher::instance().wasLastFailureLateRegistration() ? 1 : 0), mc2::fmt::as_i32(GpuMechBatcher::instance().isFinalized() ? 1 : 0), mc2::fmt::as_i32(static_cast<int>(status)), mc2::fmt::as_i32(static_cast<int>(inView)));
				}
			}

			if (bodyDraw.overlays && contactView.bar && (selected & DRAW_BARS))
			{
				drawBars();
			}
			if (bodyDraw.overlays && contactView.model && (selected & DRAW_BRACKETS))
			{
				drawSelectBrackets(color);
			}
			if (bodyDraw.overlays && contactView.tag && (objectNameId != -1) && (selected & DRAW_TEXT))
			{
				drawBars();

				if ( strlen( mechName ) )
				{
					drawTextHelp( mechName, color );
				}
				else
				{
					char tmpString[255];
					cLoadString(objectNameId, tmpString, 254);
					drawTextHelp(tmpString, color);
				}
				if ( strlen( pilotName ) )
				{
					drawPilotName( pilotName, color );
				}
				else if ( pilotNameID != -1 ) // only draw your own
				{
					char tmpPilotName[255];
					cLoadString( pilotNameID, tmpPilotName, 254 );
					drawPilotName( tmpPilotName, color );

				}

			}

			if (!InEditor && bodyDraw.effects)
			{
				gosFX::Effect::DrawInfo drawInfo;
				drawInfo.m_clipper = theClipper;
				
				MidLevelRenderer::MLRState mlrState;
				mlrState.SetDitherOn();
				mlrState.SetTextureCorrectionOn();
				mlrState.SetZBufferCompareOn();
				mlrState.SetZBufferWriteOn();
		
				drawInfo.m_state = mlrState;
				drawInfo.m_clippingFlags = 0x0;
				
				// MECHS-FX-04.4 S3 (MC2_DIAG_TAGS=DUST_POOF): does a live poof reach its Draw, and which gate stops it. First 6000 rows.
				static const bool dustTrace = mc2_diag::tagRequested("DUST_POOF");
				static int dustDrawRows = 0;
				if (dustTrace && dustDrawRows < 6000)
					for (long i=0;i<MAX_DUST_POOFS;i++)
						for (int foot = 0; foot < 2; ++foot)
						{
							const bool live = foot ? leftFootPoofDraw[i] : rightFootPoofDraw[i];
							const gosFX::EffectPtr& fx = foot ? leftDustPoofEffect[i] : rightDustPoofEffect[i];
							if (!live || !fx)
								continue;
							++dustDrawRows;
							if (mc2_diag::tagRequested("DUST_POOF"))
								mc2::fmt::print_err("[DUST_POOF v1] event=draw id={:x} t={:.2f} foot={} slot={:d} waking={:d} effects={:d} executed={:d} vertexLimit={:d}\n",
									reinterpret_cast<uintptr_t>(this), mc2::render_view::clock().scenarioTime, foot ? "L" : "R", mc2::fmt::as_i32(i), isWaking ? 1 : 0,
									useNonWeaponEffects ? 1 : 0, fx->IsExecuted() ? 1 : 0, MLRVertexLimitReached ? 1 : 0);
							}
				if (!isWaking && useNonWeaponEffects)
				{
					for (long i=0;i<MAX_DUST_POOFS;i++)
					{
						if (rightFootPoofDraw[i] && rightDustPoofEffect[i] && rightDustPoofEffect[i]->IsExecuted())
						{
							glm::mat4 	shapeOrigin;
							glm::mat4	localToWorld;
							
							mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
							mc2::math::buildTranslation(shapeOrigin, rFootPosition[i]);
							
							drawInfo.m_parentToWorld = &shapeOrigin;
					 
							if (!MLRVertexLimitReached)
								rightDustPoofEffect[i]->Draw(&drawInfo); if (s_fxCountLog) fxCountTick(FX_RDUST);
						}
						
						if (leftFootPoofDraw[i] && leftDustPoofEffect[i] && leftDustPoofEffect[i]->IsExecuted())
						{
							glm::mat4 	shapeOrigin;
							glm::mat4	localToWorld;
							
							mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
							mc2::math::buildTranslation(shapeOrigin, lFootPosition[i]);
							
							drawInfo.m_parentToWorld = &shapeOrigin;
					 
							if (!MLRVertexLimitReached)
								leftDustPoofEffect[i]->Draw(&drawInfo); if (s_fxCountLog) fxCountTick(FX_LDUST);
						}
					}
				}
				
				if ((presentedAnimation().currentGestureId == GestureJump) && presentedAnimation().inJump && jumpJetEffect && jumpJetEffect->IsExecuted())
				{
					long jumpNodeId = mechType->numSmokeNodes + mechType->numWeaponNodes;
					glm::vec3 jumpNodePos = getNodePosition(jumpNodeId);
					
					glm::vec3			actualPosition;
					glm::mat4 	shapeOrigin;
					glm::mat4	localToWorld;
					glm::mat4	localResult;
					
					mc2ToRender(actualPosition, snapAnchor(jumpNodePos));
					
 					mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
					mc2::math::buildTranslation(shapeOrigin, actualPosition);
					
					glm::quat effectRot;
					effectRot = mc2::math::quatFromEuler(mc2::math::Euler(JUMP_PITCH * DEGREES_TO_RADS,rotation * DEGREES_TO_RADS,0.0f));
					localToWorld = mc2::math::multiply(gosFX::Effect_Against_Motion, effectRot);
					// Scale the flame before attaching it to the node so its world position is preserved.
					localToWorld = mc2::math::scaleColumns(localToWorld, glm::vec3(g_pilotJumpFlameScale));
					localResult = localToWorld * shapeOrigin;
					static bool s_jetLogged = false;   // one line per run: which gosFX classes the jet flame is made of
					if (!s_jetLogged && g_pilotJumpFlameScale != 1.0f) {
						s_jetLogged = true;
						std::string chain;
						for (auto* c = jumpJetEffect->GetClassData(); c && chain.size() < 200; c = c->GetParentClass()) {
							if (!chain.empty()) chain += "<-";
							chain += c->GetClassName();
						}
						mc2::fmt::print_out("[PILOT v1] jetfx scale={} class={}\n", static_cast<double>(g_pilotJumpFlameScale), chain);
					}
					drawInfo.m_parentToWorld = &localResult;
					if (!MLRVertexLimitReached)
						jumpJetEffect->Draw(&drawInfo); if (s_fxCountLog) fxCountTick(FX_JUMP);
				}
						
				if (leftShoulderBoom)
				{
					glm::mat4 	shapeOrigin;
					glm::mat4	localToWorld;
					glm::mat4	localResult;
							
					if (leftArmNodeIndex == -1)
						leftArmNodeIndex = mechShape->GetNodeNameId("joint_luarm");

					glm::vec3 leftNodePos = getNodeIdPosition(leftArmNodeIndex);
					mc2ToRender(leftShoulderPos, snapAnchor(leftNodePos));
		
 					mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
					mc2::math::buildTranslation(shapeOrigin, leftShoulderPos);
							
					glm::quat effectRot;
					effectRot = mc2::math::quatFromEuler(mc2::math::Euler(0.0f,rotation * DEGREES_TO_RADS,0.0f));
					localToWorld = mc2::math::multiply(gosFX::Effect_Against_Motion, effectRot);
					localResult = localToWorld * shapeOrigin;
					
 					drawInfo.m_parentToWorld = &localResult;
					if (!MLRVertexLimitReached)
						leftShoulderBoom->Draw(&drawInfo); if (s_fxCountLog) fxCountTick(FX_LBOOM);
				}
				
				if (rightShoulderBoom)
				{
					glm::mat4 	shapeOrigin;
					glm::mat4	localToWorld;
					glm::mat4	localResult;
							
					if (rightArmNodeIndex == -1)
						rightArmNodeIndex = mechShape->GetNodeNameId("joint_ruarm");

					glm::vec3 rightNodePos = getNodeIdPosition(rightArmNodeIndex);
					mc2ToRender(rightShoulderPos, snapAnchor(rightNodePos));
					
 					mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
					mc2::math::buildTranslation(shapeOrigin, rightShoulderPos);
							
					glm::quat effectRot;
					effectRot = mc2::math::quatFromEuler(mc2::math::Euler(0.0f,rotation * DEGREES_TO_RADS,0.0f));
					localToWorld = mc2::math::multiply(gosFX::Effect_Against_Motion, effectRot);
					localResult = localToWorld * shapeOrigin;
					
 					drawInfo.m_parentToWorld = &localResult;
					if (!MLRVertexLimitReached)
						rightShoulderBoom->Draw(&drawInfo); if (s_fxCountLog) fxCountTick(FX_RBOOM);
				}
				
				if (isSmoking != -1)
				{
					namespace rv = mc2::render_view;
					rv::FxPacket smoke;
					smoke.kind = rv::FxPacket::Kind::MechSmoke;
					smoke.position = snapAnchor(getNodePosition(0));
					smoke.flags = rv::Visible | rv::EffectLive0;
					const auto& effect = isSmoking > 0 ? criticalSmoke : smokeEffect;
					rv::drawGosEffect(smoke, effect.get());
					if (s_fxCountLog) fxCountTick(isSmoking > 0 ? FX_CSMOKE : FX_SMOKE);
				}
				
				// Water wakes now shade the material from the completed presentation pose.
				
				if (isDusting && helicopterDustCloud)
				{
					glm::mat4 	shapeOrigin;
					glm::mat4	localToWorld;
					glm::mat4	localResult;
							
					glm::vec3 wakePos;
					mc2ToRender(wakePos, position);
					
					mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
					mc2::math::buildTranslation(shapeOrigin, wakePos);
							
		
 					drawInfo.m_parentToWorld = &shapeOrigin;
					if (!MLRVertexLimitReached)
						helicopterDustCloud->Draw(&drawInfo); if (s_fxCountLog) fxCountTick(FX_HELIDUST);
				}
			}
				   
		}
		
		if (contactView.blip && !contactView.model)
		{
			MC2_LEGACY_SITE("mech_sensor_blip");
			if (sensorLevel > 1)
			{
				sensorSquareShape->Render(eye->getViewUniforms());
			}
			else
			{
				sensorTriangleShape->Render(eye->getViewUniforms());
			}
		}
	}

	if (contactView.model && presentedAnimation().rightArmOff && rightArm && rightArmInView)
	{
		Camera::HazeFactor = rightArmHazeFactor;

		if (!submitArmGpu(rightArm, rightArmHazeFactor))
		{
			MC2_LEGACY_SITE("mech_blown_arm_right");
			rightArm->Render(eye->getViewUniforms(),true);
		}

		if (rightArmSmoke)
		{
			gosFX::Effect::DrawInfo drawInfo;
			drawInfo.m_clipper = theClipper;
			
			MidLevelRenderer::MLRState mlrState;
			mlrState.SetDitherOn();
			mlrState.SetTextureCorrectionOn();
			mlrState.SetZBufferCompareOn();
			mlrState.SetZBufferWriteOn();
	
			drawInfo.m_state = mlrState;
			drawInfo.m_clippingFlags = 0x0;
 		
			glm::mat4 	shapeOrigin;
			glm::mat4	localToWorld;
			glm::mat4	localResult;
					
			mc2ToRender(rightShoulderPos, rightArmPos);
			
			mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
			mc2::math::buildTranslation(shapeOrigin, rightShoulderPos);
					
			glm::quat effectRot;
			effectRot = mc2::math::quatFromEuler(mc2::math::Euler(0.0f,rotation * DEGREES_TO_RADS,0.0f));
			localToWorld = mc2::math::multiply(gosFX::Effect_Against_Motion, effectRot);
			localResult = localToWorld * shapeOrigin;
			
			drawInfo.m_parentToWorld = &localResult;
			if (!MLRVertexLimitReached)
				rightArmSmoke->Draw(&drawInfo); if (s_fxCountLog) fxCountTick(FX_RARMSMOKE);
		}
	}
 	
	if (contactView.model && presentedAnimation().leftArmOff && leftArm && leftArmInView)
	{
		Camera::HazeFactor = leftArmHazeFactor;

		if (!submitArmGpu(leftArm, leftArmHazeFactor))
		{
			MC2_LEGACY_SITE("mech_blown_arm_left");
			leftArm->Render(eye->getViewUniforms(),true);
		}
		
		if (leftArmSmoke)
		{
			gosFX::Effect::DrawInfo drawInfo;
			drawInfo.m_clipper = theClipper;
			
			MidLevelRenderer::MLRState mlrState;
			mlrState.SetDitherOn();
			mlrState.SetTextureCorrectionOn();
			mlrState.SetZBufferCompareOn();
			mlrState.SetZBufferWriteOn();
	
			drawInfo.m_state = mlrState;
			drawInfo.m_clippingFlags = 0x0;
				
 			glm::mat4 	shapeOrigin;
			glm::mat4	localToWorld;
			glm::mat4	localResult;
					
			mc2ToRender(leftShoulderPos, leftArmPos);
			
			mc2::math::buildRotation(shapeOrigin, mc2::math::Euler(0.0f,0.0f,0.0f));
			mc2::math::buildTranslation(shapeOrigin, leftShoulderPos);
					
			glm::quat effectRot;
			effectRot = mc2::math::quatFromEuler(mc2::math::Euler(0.0f,rotation * DEGREES_TO_RADS,0.0f));
			localToWorld = mc2::math::multiply(gosFX::Effect_Against_Motion, effectRot);
			localResult = localToWorld * shapeOrigin;
			
			drawInfo.m_parentToWorld = &localResult;
			if (!MLRVertexLimitReached)
				leftArmSmoke->Draw(&drawInfo); if (s_fxCountLog) fxCountTick(FX_LARMSMOKE);
		}
	}
	
 	return NO_ERR;
}

// The slots submit() hands the batcher (paint, AO/ORM, normal), realized now so the first flush finds them uploaded.
void Mech3DAppearance::prewarmGpuTextures (void)
{
	gpuMechPrewarmTextureSlot(static_cast<uint32_t>(localTextureHandle));
	gpuMechPrewarmTextureSlot(stockPbr.orm ? stockPbr.orm.get() : (aoValid ? static_cast<uint32_t>(aoTextureHandle) : 0u));
	gpuMechPrewarmTextureSlot(stockPbr.normal ? stockPbr.normal.get() : (normalValid ? static_cast<uint32_t>(normalTextureHandle) : 0u));
}

TG_MultiShape* Mech3DAppearance::previewShape (void)
{
	if (!mechShape)
		return nullptr;
	mechShape->SetTextureHandle(0,localTextureHandle);
	mechShape->SetARGBHighLight(highlightColor);
	return mechShape;
}

bool Mech3DAppearance::submitPreviewGpu (bool freshSession)
{
	if (!mechShape || !mechType)
		return false;
	auto& batcher = GpuMechBatcher::instance();
	// The lab has no map load. A new lab session drops the type records left by the last mission (onMapUnload keeps
	// them, and their types are freed with the mission) exactly as the next mission's onMapLoad would; then register
	// this type (idempotent) and build or extend the shared geometry.
	{
		ZoneNamedN(previewRegistration, "Preview.RegisterFinalize", freshSession);
		if (freshSession)
			batcher.onMapLoad();
		batcher.registerTypeLod(mechType, static_cast<int>(currentLOD));
		if (!batcher.isFinalized())
			batcher.finalizeGeometry();
		else
			batcher.finalizePending();
	}
	if (!batcher.isFinalized())
		return false;
	mechShape->SetTextureHandle(0, localTextureHandle);
	GpuMechSubmitDesc desc{};
	desc.mechShape      = mechShape;
	desc.mechType       = mechType;
	desc.currentLOD     = static_cast<int>(currentLOD);
	desc.slot0TexHandle = static_cast<uint32_t>(localTextureHandle);
	desc.slot6TexHandle = stockPbr.orm ? stockPbr.orm.get() : (aoValid ? static_cast<uint32_t>(aoTextureHandle) : 0u);
	desc.slot7TexHandle = stockPbr.normal ? stockPbr.normal.get() : (normalValid ? static_cast<uint32_t>(normalTextureHandle) : 0u);
	desc.lightDataIndex = 0u;	// the lab posts its own single light row
	desc.renderFlags    = 0u;
	if (mech_texname::useOrm(static_cast<bool>(stockPbr.orm), aoValid,
		mc2mechanim::ImportedMechOrmTexName(mechType ? mechType->mechShape[currentLOD].get() : nullptr) != nullptr)) desc.renderFlags |= kMechRenderFlagOrm | 0x10u;
	if (stockPbr.normal) desc.renderFlags |= 0x20u;
	if (aoValid) desc.renderFlags |= 0x10u;
	if (normalValid) desc.renderFlags |= 0x20u;
	desc.highlightARGB  = static_cast<uint32_t>(highlightColor);
	desc.fogARGB        = 0u;
	desc.objectIdRaw    = 0u;
	return batcher.submitActor(desc);
}

// Blown arm on the GPU mech batcher (a vehicle-style record keyed by the arm's type shape). Eligible when the arm type is
// registered, the shape is opaque, the paint texture is loaded and the mech's own light row (an arm lies within a few
// metres of it, and a row of its own per arm would fill the light table in a mass kill) is in range. Update and render both
// use this predicate, so a reserved CPU draw and a batcher submit never disagree.
static bool armGpuEligible (TG_MultiShape* arm, TG_MultiShape* mech, uint32_t paintHandle, uint32_t* lightRow)
{
	if (g_mechPreviewRenderDepth != 0 || paintHandle == 0xffffffffu || arm->GetAlphaValue() != 0xff)
		return false;
	if (!GpuMechBatcher::instance().isVehicleTypeRegistered(arm->GetMultiType()))
		return false;
	const uint32_t row = mech->getCachedGpuLightIndex();
	if (row == 0xFFFFFFFFu || (mc2::textures::ready() && row >= mc2::vkLights::getLightStructCount()))
		return false;
	if (lightRow) *lightRow = row;
	return true;
}

void Mech3DAppearance::poseArmForDraw (TG_MultiShape* arm)
{
	if (!armGpuEligible(arm, mechShape, static_cast<uint32_t>(localTextureHandle), nullptr))
		arm->ReserveCpuDraw();	// fading/unregistered/no paint/no light row: the CPU fallback draws it
}

bool Mech3DAppearance::submitArmGpu (TG_MultiShape* arm, float haze)
{
	uint32_t row = 0;
	if (!armGpuEligible(arm, mechShape, static_cast<uint32_t>(localTextureHandle), &row))
		return false;
	GpuMechSubmitDesc desc{};
	desc.mechShape      = arm;
	desc.mechType       = nullptr;
	desc.slot0TexHandle = static_cast<uint32_t>(localTextureHandle);
	desc.slot6TexHandle = stockPbr.orm ? stockPbr.orm.get() : (aoValid ? static_cast<uint32_t>(aoTextureHandle) : 0u);
	desc.slot7TexHandle = stockPbr.normal ? stockPbr.normal.get() : (normalValid ? static_cast<uint32_t>(normalTextureHandle) : 0u);
	if (mech_texname::useOrm(static_cast<bool>(stockPbr.orm), aoValid,
		mc2mechanim::ImportedMechOrmTexName(mechType ? mechType->mechShape[currentLOD].get() : nullptr) != nullptr)) desc.renderFlags |= kMechRenderFlagOrm | 0x10u;
	if (stockPbr.normal) desc.renderFlags |= 0x20u;
	if (aoValid) desc.renderFlags |= 0x10u;
	if (normalValid) desc.renderFlags |= 0x20u;
	if (status == OBJECT_STATUS_DESTROYED || status == OBJECT_STATUS_DISABLED)
		desc.renderFlags |= 0x2u;	// lights out, as the body
	desc.lightDataIndex = row;
	desc.highlightARGB  = static_cast<uint32_t>(highlightColor);
	const float h = std::clamp(haze, 0.0f, 1.0f);
	desc.fogARGB        = static_cast<uint32_t>(h * 255.0f + 0.5f) << 24;
	desc.objectIdRaw    = getRenderWorldHandle().raw();
	return GpuMechBatcher::instance().submitActor(desc);
}

long Mech3DAppearance::renderShadows (void)
{
	// The CPU blob shadows are gone: shadows come from the modern shadow path.
	return NO_ERR;
}

void mc2::render_view::logFxPacket(const FxPacket& p)
{
	static const bool enabled = mc2_diag::tagRequested("FX_PACKET");
	if (!enabled || !p.has(Visible) || !eye)
		return;

	const unsigned frame = clock().frame;
	const auto& b = p.bolt;
	constexpr std::string_view tag = "[FX_PACKET]";
	const bool primaryEffect = p.effects[0] != 0 || (p.kind == FxPacket::Kind::MechSmoke && p.has(EffectLive0));
	mc2::fmt::print_err("{} frame={} time={:.9g} kind={} id={} flags={:#x} effects={},{},{},{},{} heading={:.9g} yaw={:.9g}\n",
		tag, frame, clock().scenarioTime, static_cast<unsigned>(p.kind), p.watchId, p.flags, primaryEffect, p.effects[1] != 0,
		p.effects[2] != 0, p.effects[3] != 0, p.effects[4] != 0, p.value[0], p.value[1]);
	const auto vec = [&](std::string_view field, unsigned index, const glm::vec3& v) {
		mc2::fmt::print_err("{} frame={} id={} {}[{}]={:.9g},{:.9g},{:.9g}\n",
			tag, frame, p.watchId, field, index, v.x, v.y, v.z);
	};
	vec("position", 0, p.position);
	if (p.kind == FxPacket::Kind::Bolt) {
		for (unsigned i = 0; i < 3; ++i)
			vec("aux", i, p.aux[i]);
		for (unsigned i = 0; i < 4; ++i) {
			vec("edge", i, b.laserVertices[i]);
			vec("side", i, b.laserSide[i]);
		}
		vec("launch", 0, p.missileLaunch);
		mc2::fmt::print_err("{} frame={} id={} uv={:.9g},{:.9g},{:.9g} payload={:#x} rgb={:x},{:x},{:x},{:x} alpha={},{} beam={} energy={} ppc={} light={:.9g},{:.9g} texture={},{} missile={},{},{:.9g},{:.9g}\n",
			tag, frame, p.watchId, b.startUV, b.uvRepeat, b.unitLength, b.beamPayload, b.frontRGB, b.middleRGB, b.backRGB,
			b.midEdgeRGB, mc2::fmt::as_u32(b.boltAlpha), mc2::fmt::as_u32(b.edgeAlpha), b.isBeam, b.energyLight,
			b.ppcArcs, b.lightRemaining, b.impactLightRemaining, b.gosTextureHandle, b.mcTextureHandle,
			static_cast<int>(p.missileKind), mc2::fmt::as_u32(p.missileCount), p.missileFlight, p.missileLanded);
	}
	const auto& camera = eye->getWorldToClip();
	for (unsigned i = 0; i < 4; ++i)
		mc2::fmt::print_err("{} frame={} id={} camera[{}]={:.9g},{:.9g},{:.9g},{:.9g}\n",
			tag, frame, p.watchId, i, camera[i][0], camera[i][1], camera[i][2], camera[i][3]);
	if (const float* native = gos_GetTerrainMVPMat4()) {
		for (unsigned i = 0; i < 4; ++i) {
			const float* row = native + 4 * i;
			mc2::fmt::print_err("{} frame={} id={} native[{}]={:.9g},{:.9g},{:.9g},{:.9g}\n",
				tag, frame, p.watchId, i, row[0], row[1], row[2], row[3]);
		}
	}
	mc2::fmt::print_err("{} frame={} id={} viewport={:.9g},{:.9g},{:.9g},{:.9g} perspective={}\n",
		tag, frame, p.watchId, eye->viewMulX, eye->viewMulY, eye->viewAddX, eye->viewAddY, eye->getUsePerspective());
}

void mc2::render_view::drawGosEffect(const mc2::render_view::FxPacket& view, const gosFX::Effect* effect)
{
	mc2::render_view::logFxPacket(view);
	if (!view.has(mc2::render_view::Visible) || !effect || !view.has(mc2::render_view::EffectLive0) || MLRVertexLimitReached)
		return;

	gosFX::Effect::DrawInfo drawInfo;
	drawInfo.m_clipper = theClipper;
	drawInfo.m_state.SetDitherOn();
	drawInfo.m_state.SetTextureCorrectionOn();
	drawInfo.m_state.SetZBufferCompareOn();
	drawInfo.m_state.SetZBufferWriteOn();
	drawInfo.m_clippingFlags = 0;

	glm::vec3 renderPosition;
	mc2ToRender(renderPosition, view.position);
	glm::mat4 origin;
	mc2::math::buildRotation(origin, mc2::math::Euler(0.0f, 0.0f, 0.0f));
	mc2::math::buildTranslation(origin, renderPosition);
	drawInfo.m_parentToWorld = &origin;
	{ mc2_hitch2::Scope zFx("fx.gosfx"); effect->Draw(&drawInfo); }
}
