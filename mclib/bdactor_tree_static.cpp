// BldgAppearance / TreeAppearance: TreeAppearance static registry: touch*, registerStatic, prewarm.
// Declared in the class headers; shared names in bdactor_internal.h.
#include <atomic>
#include "file.h"
#include <nlohmann/json.hpp>
#include <string>
extern uint32_t mc2LightSlotBakedHighWater();
#include "bdactor_internal.h"
#include "sim_overlap.h"
#include "tree_static_cache.h"
#include "../GameOS/gameos/load_scope.h"
#include "../RenderCore/axis_convert.h"
#include "../RenderCore/TreeVariation.h"
#include "../RenderCore/TreeCanopy.h"
#include "tree_undergrowth.h"
#include "../GameOS/gameos/terrain_field_store.h"
#include "../Gates/render_options.h"
#include "Gates/own/MC2_TREE_UNDERGROWTH.h"
#include "mc2fmt.h"
#include "../GameOS/gameos/static_caster_set.h"   // shadow-bake caster events

// Reuse the terrain overlay/cement and movement occupancy masks over the root
// footprint, including its neighbour cells, rather than only testing elevation.
static bool treeDecorationAllowed(const glm::vec3& p, float radius)
{
	if (!GameMap || !Terrain::mapData) return false;
	int r0,c0,r1,c1;
	land->worldToCell(p-glm::vec3(radius,radius,0),r0,c0);
	land->worldToCell(p+glm::vec3(radius,radius,0),r1,c1);
	for (int r=(std::min)(r0,r1)-1;r<=(std::max)(r0,r1)+1;++r)
		for (int c=(std::min)(c0,c1)-1;c<=(std::max)(c0,c1)+1;++c) {
			if (!GameMap->inBounds(r,c)) return false;
			auto& cell=GameMap->cellAt(r,c);
			if (!cell.getPassable() || cell.getRoad() || cell.getGate() || cell.getWall() || cell.getOffMap()) return false;
			glm::vec3 center; land->cellToWorld(r,c,center);
			int tr,tc; land->worldToTile(center,tr,tc);
			if (tr<0 || tc<0 || tr>=Terrain::realVerticesMapSide || tc>=Terrain::realVerticesMapSide) return false;
			Overlays overlay; DWORD offset; land->getOverlay(tr,tc,overlay,offset);
			if (overlay!=INVALID_OVERLAY) return false;
			const auto* face=Terrain::mapData->getTerrainFaceCacheEntry(tr,tc);
			if (!face || !face->isValid() || face->isCement()) return false;
		}
	return true;
}

void TreeAppearance::touch()
{
	// FRAME-JOBS-2F: if touchSerialCommit() already ran this frame (split path active),
	// skip redundant Path B work. See BldgAppearance::touch for full contract.
	if (mc2FrameJobsTouchDiagEnabled()) {
		touchEntryDiagRollFrame(g_mc2FrameCounter.load(std::memory_order_relaxed));
		if (touchSerialCommitFrame == g_mc2FrameCounter.load(std::memory_order_relaxed)) {
			++s_touchEntryDiag.legacy_skipped;
			return;
		}
		++s_touchEntryDiag.legacy_ran_nosplit;
	} else {
		if (touchSerialCommitFrame == g_mc2FrameCounter.load(std::memory_order_relaxed))
			return;
	}

	selectActiveLOD();  // re-evaluate LOD every frame on the skip path
	commitRtTreeRecipe();
	// Stage 3.C: called by the outer-skip gate instead of update() when this
	// tree is registered and stable. Re-submits the cached lightData_ (set
	// during the last update() call) to get a fresh UBO slot index for this
	// frame — no s_listOfLights dependency, no terrain lookup needed.
	// Touch() advances lastTurnTransformed so TG_Shape::Render()'s staleness
	// guard doesn't suppress the legacy fallback path.
	if (treeShape) {
		// STABLE-LIGHT-SKIP-BROADEN-1: broaden the LBSS resubmit-skip that
		// TreeAppearance::touchSerialCommit() takes (bdactor.cpp ~6709) to this
		// legacy touch() path (the live path in stock config — FRAME-JOBS touch
		// split default-OFF). Eligibility mirrors the serial-commit tree criteria
		// exactly: registered + valid recipeIndex + valid lightDataIndex +
		// !needsFullBakeNextFrame (trees don't track lastLightEnvGen — mission
		// lighting is effectively static for trees). When eligible the cached
		// lightDataIndex is still valid on the GPU (same baked-prefix persistence
		// invariant), so the resubmit below is redundant. Still call treeShape->
		// Touch() (advance lastTurnTransformed) — skip only the expensive resubmit.
		// Gate: mc2StableLightSkipTouchEnabled() (default ON => touch skip preserves registry liveness).
		{
			const bool treeRegistered = (staticReg[activeLOD].registered && staticReg[activeLOD].recipeIndex >= 0);
			const bool treeIdxValid   = (staticReg[activeLOD].lightDataIndex != 0xFFFFFFFFu) &&
				staticReg[activeLOD].lightDataIndex < mc2LightSlotBakedHighWater();  // dynamic slots die at the next resetLightData
			const bool treeEligible   = treeRegistered && treeIdxValid && !needsFullBakeNextFrame;
			if (mc2StableLightSkipTouchEnabled() && mc2LightbridgeStableSkipEnabled() && treeEligible) {
				lbssRecordTree(/*skipTaken=*/true, /*blk_idx=*/false);
				treeShape->Touch();
				treeShape->setCachedFrame(g_mc2FrameCounter.load(std::memory_order_relaxed));   // the flush drops ranges not stamped this frame
				return;
			}
		}
		// [LIGHTBRIDGE v1] C6 retirement: repoint to the primed 38d8720 slot
		// (zero FNV/memcmp; cachedFrame_ stamped). MISS keeps the legacy
		// resubmit (NOT CacheGpuLightData -- terrain-color-staleness,
		// msl.cpp). MC2_LIGHTBAKE=0 -> legacy path bit-for-bit.
		extern bool mc2LightBakeEnabled();
		extern bool mc2IsBakedStaticLightPresent(int32_t);
		// [LIGHTBRIDGE-BAKED-PROBE-1] probe only — EmitBakedGpuLightData discards baked
		if (mc2LightBakeEnabled()
		    && staticReg[activeLOD].registered && staticReg[activeLOD].recipeIndex >= 0
		    && mc2IsBakedStaticLightPresent(staticReg[activeLOD].recipeIndex)) {
			TG_HWLightsData baked{};
			treeShape->EmitBakedGpuLightData(staticReg[activeLOD].recipeIndex, baked);
		} else {
			treeShape->ResubmitCachedGpuLightData();
		}
		// 2026-05-11 per-instance capture: see BldgAppearance::touch.
		staticReg[activeLOD].lightDataIndex = treeShape->getCachedGpuLightIndex();
		treeShape->Touch();
	}
}

// FRAME-JOBS-2D: lock-free per-instance prep; runs on worker threads.
// selectActiveLOD() writes per-instance state only; touchSerialCommit() publishes its RT recipe switch.
// treeShape->Touch() is lock-free (verified: sets lastTurnTransformed only, tgl.cpp).
void TreeAppearance::touchWorkerPrepass()
{
	selectActiveLOD();
	if (treeShape)
		treeShape->Touch();
}

// FRAME-JOBS-2D: light-data resubmit; runs serially on main thread after worker join.
void TreeAppearance::touchSerialCommit()
{
	// FRAME-JOBS-2F: stamp this frame unconditionally so touch() (Path B, terrain object
	// loop) returns immediately. Set BEFORE any early returns including stable-skip.
	touchSerialCommitFrame = g_mc2FrameCounter.load(std::memory_order_relaxed);
	if (mc2FrameJobsTouchDiagEnabled()) {
		touchEntryDiagRollFrame(g_mc2FrameCounter.load(std::memory_order_relaxed));
		++s_touchEntryDiag.serial_commit_hits;
	}
	commitRtTreeRecipe();   // the LOD switch the worker prepass picked

	if (!treeShape) {
		return;
	}

	// FRAME-JOBS-2F Step 5: needsFullBakeNextFrame guard — mirrors BldgAppearance's
	// stableLightSkipEligible which includes !needsFullBakeNextFrame. In practice,
	// objects with needsFullBakeNextFrame=true do not reach touchSerialCommit via the
	// split path (IsStaticNow() returns false), but add explicit guard for safety.
	// When true, fall through to full commit (do not apply stable-skip).
	const bool forceFullCommit = needsFullBakeNextFrame;

	// [LIGHTBRIDGE-STABLE-SKIP-WIRE-1] Tree path: if MC2_LIGHTBRIDGE_STABLE_SKIP=1 and
	// the active LOD's baked light slot is valid, skip EmitBakedGpuLightData entirely.
	// INVARIANT: same as BldgAppearance — lightData_[recipeIndex] persists frame-to-frame;
	// staticReg[activeLOD].lightDataIndex == recipeIndex from prior frame's emit is valid.
	// Trees don't track lastLightEnvGen (mission lighting is effectively static for trees).
	if (mc2LightbridgeStableSkipEnabled() && !forceFullCommit) {
		const bool indexValid = (staticReg[activeLOD].lightDataIndex != 0xFFFFFFFFu);
		const bool registered = (staticReg[activeLOD].registered && staticReg[activeLOD].recipeIndex >= 0);
		const bool skipTaken  = (registered && indexValid);
		lbssRecordTree(skipTaken, registered && !indexValid);
		if (skipTaken) { treeShape->setCachedFrame(g_mc2FrameCounter.load(std::memory_order_relaxed)); return; }   // see the touch-skip above
	}

	extern bool mc2LightBakeEnabled();
	extern bool mc2IsBakedStaticLightPresent(int32_t);
	// [LIGHTBRIDGE-BAKED-PROBE-1] probe only — EmitBakedGpuLightData discards baked
	if (mc2LightBakeEnabled()
	    && staticReg[activeLOD].registered && staticReg[activeLOD].recipeIndex >= 0
	    && mc2IsBakedStaticLightPresent(staticReg[activeLOD].recipeIndex)) {
		TG_HWLightsData baked{};
		treeShape->EmitBakedGpuLightData(staticReg[activeLOD].recipeIndex, baked);
	} else {
		treeShape->ResubmitCachedGpuLightData();
	}
	staticReg[activeLOD].lightDataIndex = treeShape->getCachedGpuLightIndex();
	// NOTE: treeShape->Touch() is in touchWorkerPrepass() (verified lock-free)
}

void TreeAppearance::invalidateStaticRegistration()
{
	mc2::overlap::assertOwner(mc2::overlap::Owner::Main, "static-registry:TreeAppearance::invalidateStaticRegistration");
	markTerrainPresentationDirty();
	// TREE-OVERRIDE-LOD-MVP Task 2: tear down every registered LOD recipe.
	for (long lod = 0; lod < MAX_LODS; ++lod) {
		if (staticReg[lod].registered && staticReg[lod].recipeIndex >= 0) {
			if (lod == 0) mc2shadow::staticCasterSet().ownerInvalidated(static_cast<const Appearance*>(this), staticReg[0].recipeIndex);
			GameAdapters::StaticProp::destroyStaticPropByIndex(staticReg[lod].recipeIndex);
		}
		staticReg[lod] = StaticRegistration{};
	}
}

// Root footprint radius of a tree model: horizontal reach (about the pivot) of the vertices in the lowest 4% of its height.
// The pivot sits at the trunk base, so on a slope the downhill root flare floats unless the tree sinks to the lowest ground under it.
TreeStaticCaches& treeStaticCaches() { static TreeStaticCaches caches; return caches; }

static float treeRootRadius(TG_TypeMultiShape* ms)
{
	if (!ms) return 0.0f;
	return treeStaticCaches().rootRadius(ms, [ms] {
	float lo = 1e30f, hi = -1e30f, r = 0.0f;
	const long n = ms->GetNumShapes();
	for (int pass = 0; pass < 2; ++pass)
		for (long i = 0; i < n; ++i)
		{
			TG_TypeNodePtr node = ms->GetTypeNode(i);
			if (!node || node->GetNodeType() != SHAPE_NODE) continue;
			auto* shape = static_cast<TG_TypeShape*>(node);
			const glm::vec3 c = node->GetNodeCenter();
			const TG_TypeVertex* verts = shape->GetTypeVertices();
			for (int v = 0; verts && v < shape->GetNumTypeVertices(); ++v)
			{
				const glm::vec3 p = verts[v].position + c;
				if (pass == 0) { lo = std::min(lo, p.y); hi = std::max(hi, p.y); }
				else if (p.y - lo <= (hi - lo) * 0.04f) r = std::max(r, std::hypot(p.x, p.z));
			}
		}
	return r;
	});
}

// Task 5 (Track B): mission-load bulk static-prop registration (mirror of
// BldgAppearance::registerStatic). HC-1: writes directly to typed staticReg.
void TreeAppearance::registerStatic() {
    MC2_LOAD_SCOPE("cook.tree.register");
	if (shadowIsMoving()) return;
	const bool seamProbe = (mc2::gate::get<"MC2_MODOVERRIDE_TRACE">())
		&& appearType && (treeMakerChain || appearType->treeRenderShape[0]);
	if (seamProbe)
		mc2::fmt::print_err("[SEAMPROBE] tree registerStatic ENTER name={} registered={:d} hasShape={:d} renderShape={:016X}\n",
			mc2::fmt::safe(appearType->name), mc2::fmt::as_i32(static_cast<int>(staticReg[0].registered)), mc2::fmt::as_i32(static_cast<int>((treeShape!=nullptr))),
			mc2::fmt::as_ptr(static_cast<void*>(appearType->treeRenderShape[0].get()))), fflush(stderr);
	// TREE-OVERRIDE-LOD-MVP Task 2: registered-state is now per-LOD. LOD0 is
	// the canonical "already done" gate (it always exists — override or stock).
	if (staticReg[0].registered) return;
	if (!treeShape)              return;

	// MODEL-OVERRIDE: register render-shape geometry before finalizeGeometry
	// (see BldgAppearance::registerStatic for full rationale — late init() reg
	// otherwise drops ~1k override trees to the CPU first-render path).
	// TREE-OVERRIDE-LOD-MVP M-C: for override types iterate ONLY populated LODs
	// (each distinct override LOD shape uploaded once); stock types keep the
	// full MAX_LODS loop (distinct stock treeShape[i] per LOD).
	{ MC2_LOAD_SCOPE("cook.tree.geometry"); appearType->registerRenderShapes(); }

	if (mc2::gate::get<"MC2_MODOVERRIDE_TRACE">() && appearType->treeRenderShape[0]) {
		TG_TypeMultiShape* rs = appearType->treeRenderShape[0].get();
		mc2::fmt::print_err("[MODOVERRIDE_TRACE] tree registerStatic name={} renderShape={:016X} numShapes={:d} leaf0={:016X} leaf1={:016X} lodCount={:d}\n", mc2::fmt::safe(appearType->name), mc2::fmt::as_ptr(static_cast<void*>(rs)), mc2::fmt::as_i32(rs->GetNumShapes()), mc2::fmt::as_ptr(rs->GetNumShapes() > 0 ? static_cast<void*>(rs->GetTypeNode(0)) : nullptr), mc2::fmt::as_ptr(rs->GetNumShapes() > 1 ? static_cast<void*>(rs->GetTypeNode(1)) : nullptr), mc2::fmt::as_i32(appearType->treeRenderShapeLodCount));
		fflush(stderr);
	}

	// Compute transform — same coordinate convention as TreeAppearance::update().
	// yaw includes the per-instance yaw offset (matches first-render path exactly).
	float yawAngle = (rotation * DEGREES_TO_RADS) + (yaw * DEGREES_TO_RADS);
	float pitchAngle = (pitch * DEGREES_TO_RADS);
	glm::quat rot;
	rot = mc2::math::quatFromEuler(mc2::math::Euler(pitchAngle, yawAngle, 0.0f));
	glm::vec3 xlatPosition;
	xlatPosition.x = -position.x;
	xlatPosition.y = TerrainRuntime::sampleVisibleGroundHeight(position);
	const bool vary = treeMakerChain && treeMakerChain->varied() &&
		treeShape->GetMultiType() == getTreeRenderShape(0) &&
		status != OBJECT_STATUS_DESTROYED && status != OBJECT_STATUS_DISABLED;
	const float standInScale = vary ? getTreeRenderShape(0)->treeScale : 1.f;
	if (appearType && (treeMakerChain || appearType->treeRenderShape[0]))
		if (const float r = treeRootRadius(getTreeRenderShape(0)) * (vary ? 1.1f * standInScale : 1.f); r > 0.0f)
			for (const glm::vec3 d : {glm::vec3(r, 0, 0), glm::vec3(-r, 0, 0), glm::vec3(0, r, 0), glm::vec3(0, -r, 0)})
				xlatPosition.y = std::min(xlatPosition.y, TerrainRuntime::sampleVisibleGroundHeight(position + d));
	xlatPosition.z = position.y;
	const auto variation = vary ? mc2::treeVariation(xlatPosition, standInScale) : mc2::TreeVariation{};
	// The view cull works from the foot: the drop on a slope counts, and so does the second copy placed below.
	const float groundDrop = TerrainRuntime::sampleVisibleGroundHeight(position) - xlatPosition.y;
	drawnReach_ = groundDrop;

	// TREE-OVERRIDE-LOD-MVP M-A (load-bearing): build the recipe AND capture the
	// light slot per LOD FROM getTreeRenderShape(lod)'s OWN geometry. If we only
	// swapped recipeIndex while the recipe geometry stayed LOD0, per-LOD
	// selection (Task 5) would draw the SAME mesh → no perf win, and the
	// IsStaticNow shape-key would break. So each populated LOD gets its own
	// transformed render-instance, its own buildRecipeFromShape pass, its own
	// syncStaticProp recipe index, and (via the post-register bake re-arm) its
	// own permanent baked light slot.
	// LOD0 reuses the existing per-instance `treeShape` (which is
	// CreateFrom(getTreeRenderShape(0))) so the LOD0 recipe + the IsStaticNow
	// `staticReg[0].shape == treeShape` key are byte-identical to pre-LOD
	// behavior. Higher LODs build from a throwaway CreateFrom(getTreeRenderShape
	// (lod)) instance that is freed before return — its geometry already lives in
	// the immutable per-type VBO (registered above), and only its recipe/light
	// slot are persisted in staticReg[lod]. treeShape stays collision/bounds +
	// LOD0 render; collision reads stock treeShape[] (untouched).
	// M4: a buildRecipe MISS for a given LOD marks ONLY that LOD unavailable and
	// CONTINUES — never aborts the whole instance or half-populates. LOD0 MISS
	// still leaves staticReg[0].registered=false (first-render fallback covers
	// it, exactly as the single-LOD abort did before).
	bool anyRegistered = false;
	const bool damaged = status == OBJECT_STATUS_DESTROYED || status == OBJECT_STATUS_DISABLED;
	// Override LOD chains are drawn by the batcher (registerLodGroup re-types instances by camera distance); an instance registers LOD0 only.
	const int lodCount = 1;
	for (int lod = 0; lod < lodCount && lod < MAX_LODS; ++lod) {
		// Render-instance for THIS LOD: reuse treeShape for LOD0; temp for >0.
		std::unique_ptr<TG_MultiShape> temporaryLod;
		if (lod != 0) temporaryLod.reset(getTreeRenderShape(lod)->CreateFrom());
		TG_MultiShape* lodShape = lod == 0 ? treeShape : temporaryLod.get();
		if (!lodShape) { staticReg[lod].registered = false; continue; }

		{ MC2_LOAD_SCOPE("cook.tree.transform"); lodShape->TransformMultiShape_BuildRecipe(&xlatPosition, &rot); }

		std::vector<GpuStaticPropInstance> batch;
		// Vulkan trees receive directional sun even though the legacy CPU bake omits it.
		const uint32_t tintByte = mc2::prop_light::packWord(land && eye ? land->getTerrainLight(position) : 1.0f, 0);
		const int numShapes = static_cast<int>(lodShape->GetNumShapes());
		batch.reserve(numShapes);
		int t_diag_total=0,t_diag_skip_pm=0,t_diag_skip_h=0,t_diag_skip_unreg=0,t_diag_added=0;
		bool lodMiss = false;
		for (int i = 0; i < numShapes; ++i) {
			++t_diag_total;
			const TG_ShapeRec* rec = lodShape->GetShapeRec(i);
			if (!rec || !rec->processMe || !rec->node) { ++t_diag_skip_pm; continue; }
			TG_Shape* child = rec->node.get();
			// 2026-05-10 fix: skip non-SHAPE_NODE helpers (mirror of submitMultiShape's
			// filter) — see BldgAppearance::registerStatic for full rationale.
			if (!child->IsShapeNode()) { ++t_diag_skip_h; continue; }
			// GHOST-CONE-RECIPE-SKIP-1: see BldgAppearance::registerStatic —
			// same skip for the tree/LOD recipe loop (lockstep).
			{
				static const bool s_recipeSpotSkip2 = mc2::gate::get<"MC2_STATICPROP_RECIPE_SPOTLIGHT_SKIP">();
				if (s_recipeSpotSkip2 && child->GetIsSpotlight()) { ++t_diag_skip_h; continue; }
			}
			uint32_t flags = 0;
			if (child->GetLightsOut())   flags |= (1u << 0);
			if (child->GetIsWindow())    flags |= (1u << 1);
			// Bare wood is opaque: the crown flag would also drop its forest-light floor and bend its normals toward a crown centre.
			if (child->GetIsAlphaTest() && !(treeMakerChain && treeMakerChain->snag))   flags |= (1u << 2);   // FOLIAGE-ALPHAFLAG-1: kFlagIsAlphaTest, as submitMultiShape sets it
			if (treeMakerChain && treeMakerChain->snag) flags |= (1u << 3);   // bare wood: sky light path in color_prop_tier1.frag; bit 3 is shared with kFlagDecalFill, read only inside treeMaterial
			glm::mat4 xform = glm::mat4(rec->shapeToWorld);
			// All three cooked nodes share a flat origin. Apply the same
			// local turn and scale before the world translation on each one.
			if (vary) xform = variation.local * xform;
			GpuStaticPropInstance inst;
			if (!GpuStaticPropBatcher::instance().buildRecipeFromShape(
					child, xform,
					static_cast<uint32_t>(child->GetARGBHighlight()),
					static_cast<uint32_t>(child->GetFogRGB()),
					flags, &inst)) {
				++t_diag_skip_unreg;
				if (seamProbe)
					mc2::fmt::print_err("[SEAMPROBE] tree buildRecipe MISS name={} lod={:d} leaf={:d} child={:016X} node={} -> LOD unavailable\n",
						mc2::fmt::safe(appearType->name), mc2::fmt::as_i32(lod), mc2::fmt::as_i32(i), mc2::fmt::as_ptr(static_cast<void*>(child)), mc2::fmt::safe(child->getNodeName())), fflush(stderr);
				// M4: mark THIS LOD unavailable and stop building it; do NOT
				// abort the whole instance — other LODs still register.
				lodMiss = true;
				break;
			}
			inst.actorTint = tintByte;
			if (vary) {
				inst.flags |= 128u;
				std::copy(variation.tint.begin(), variation.tint.end(), inst.fogRGB);
			}
			if (seamProbe)
				mc2::fmt::print_err("[SEAMPROBE] tree buildRecipe HIT name={} lod={:d} leaf={:d} child={:016X} node={} typeID={:d}\n",
					mc2::fmt::safe(appearType->name), mc2::fmt::as_i32(lod), mc2::fmt::as_i32(i), mc2::fmt::as_ptr(static_cast<void*>(child)), mc2::fmt::safe(child->getNodeName()), mc2::fmt::as_u32(inst.typeID)), fflush(stderr);
			// EDITOR-STATIC-RECIPE-FROM-TYPE-1 (mirror of BldgAppearance::registerStatic):
			// re-point the recipe at the canonical primed TYPE leaf
			// (getTreeRenderShape(lod), which carries finalized VBO geometry) instead of
			// the CreateFrom instance copy's leaf, which late-registers after the editor
			// finalize latch -> typeID with no geometry -> invisible. Editor-only no-op
			// in-game. See the building site for full rationale.
			{
				extern bool InEditor;   // mech3d.cpp
				if (InEditor && appearType) {
					TG_TypeMultiShape* typeRS = damaged ? appearType->getTreeDamageRenderShape() : getTreeRenderShape(lod);
					if (typeRS && i < typeRS->GetNumShapes()) {
						TG_TypeNodePtr typeLeaf = typeRS->GetTypeNode(i);
						uint32_t canonId = 0, idxc = 0, fi = 0, ic = 0; int32_t bv = 0;
						if (typeLeaf
						    && batcher_typeIdForTypeShape(static_cast<const void*>(typeLeaf), &canonId)
						    && batcher_getTypeDrawInfo(canonId, &idxc, &fi, &bv, &ic)
						    && idxc > 0) {
							inst.typeID = canonId;
						}
					}
				}
			}
			batch.push_back(inst);
			++t_diag_added;
		}
		{
			static const bool s_trace = false;
			static int s_treeRegLogged = 0;
			if (s_trace && s_treeRegLogged < 80) {
				++s_treeRegLogged;
				mc2::fmt::print_err("[TREE_REG_DIAG v1] sample=first80 appearType={} lod={:d} numShapes={:d} total={:d} pm_skip={:d} h_skip={:d} unreg_skip={:d} added={:d}\n", mc2::fmt::safe((appearType ? appearType->name : "<null>")), mc2::fmt::as_i32(lod), mc2::fmt::as_i32(numShapes), mc2::fmt::as_i32(t_diag_total), mc2::fmt::as_i32(t_diag_skip_pm), mc2::fmt::as_i32(t_diag_skip_h), mc2::fmt::as_i32(t_diag_skip_unreg), mc2::fmt::as_i32(t_diag_added));
				fflush(stderr);
			}
			(void)t_diag_total; (void)t_diag_skip_pm; (void)t_diag_skip_h;
			(void)t_diag_skip_unreg; (void)t_diag_added;
		}

		int32_t regIdx = -1;
		if (!lodMiss && !batch.empty()) {
			// Mission overlay: extra render instances beside stock trees, never GameObjects or LOS/pathing cells.
			const size_t parentRows = batch.size();   // this tree alone, before the overlay adds its second copy
			const std::string missionName = Terrain::terrainName ? Terrain::terrainName : "";
			const float decorationOffset = treeStaticCaches().decorationOffset(missionName, [&missionName] {
				float offset = 0.0f;
				File input;
				const std::string path="data/missions/" + missionName + ".beauty/tree_decorations.json";
				if (input.open(path.c_str())==NO_ERR) {
					std::vector<uint8_t> bytes(input.getLength());
					if (input.read(bytes.data(),static_cast<long>(bytes.size()))!=static_cast<long>(bytes.size())) bytes.clear();
					const auto doc = nlohmann::json::parse(bytes.begin(),bytes.end(),nullptr,false);
					if (doc.is_object() && doc.contains("offsetWu") && doc["offsetWu"].is_number())
						offset = std::clamp(doc["offsetWu"].get<float>(), 0.0f, 128.0f);
				}
				return offset;
			});
			if (appearType->updatedTrees && decorationOffset > 0.0f && land && !damaged) {
				const glm::vec3 extra = position + glm::vec3(decorationOffset, decorationOffset * 0.67f, 0.0f);
				const float z = TerrainRuntime::sampleVisibleGroundHeight(extra);
				if (z > Terrain::waterElevation && std::abs(z - xlatPosition.y) < 64.0f &&
				    treeDecorationAllowed(extra,treeRootRadius(getTreeRenderShape(0)))) {
					const size_t stockCount = batch.size();
					batch.reserve(stockCount * 2);
					drawnReach_ = std::max(groundDrop, glm::length(glm::vec3(extra.x - position.x, extra.y - position.y, z - xlatPosition.y - groundDrop)));
					markTerrainPresentationDirty();   // a view test made with the smaller bound is stale
					for (size_t i = 0; i < stockCount; ++i) {
						auto copy = batch[i];
						copy.modelMatrix[3] -= decorationOffset;
						copy.modelMatrix[7] += z - xlatPosition.y;
						copy.modelMatrix[11] += decorationOffset * 0.67f;
						batch.push_back(copy);
					}
				}
			}
			if (!undergrowthPlaced_ && !damaged && treeMakerChain && treeMakerChain->canopy && land && mc2::options::current().groundGrass &&
			    mc2::gate::get<"MC2_TREE_UNDERGROWTH">()) {
				undergrowthPlaced_ = true;
				undergrowth_ = std::make_shared<std::vector<GpuStaticPropInstance>>();
				auto& placed = treeStaticCaches().undergrowth;
				const auto* store = gos_TerrainFieldStore();
				const size_t trees = store ? store->treePositions().size() / 2 : 0;
				const float share = std::min(1.0f, 0.40f * static_cast<float>(mc2::undergrowth::kBudget) / static_cast<float>(std::max<size_t>(trees, 1)));
				const auto* type = getTreeRenderShape(0);
				const float tall = type->maxBox.y * std::abs(batch[0].modelMatrix[5]);
				const bool conifer = mc2::canopy::species[treeMakerChain->canopy->kind].solidBudget != 0;
				auto& sources = treeStaticCaches().plantSources;
				if (std::none_of(sources.begin(), sources.end(), [&](const auto& s) { return s.type == type; }))
					sources.push_back({type, conifer, position.x, position.y, xlatPosition.y, tall, {batch.begin(), batch.begin() + static_cast<std::ptrdiff_t>(parentRows)}});
				std::vector<size_t> alike;
				for (size_t i = 0; i < sources.size(); ++i) if (sources[i].conifer == conifer) alike.push_back(i);
				mc2::undergrowth::Plant plants[mc2::undergrowth::kMost];
				const int n = mc2::undergrowth::plantsOf({position.x, position.y}, conifer, share, plants);
				for (int k = 0; k < n && placed < mc2::undergrowth::kBudget; ++k) {
					const auto& p = plants[k];
					const glm::vec3 at = position + glm::vec3(p.offset, 0.0f);
					const auto& source = sources[alike[std::min(static_cast<size_t>(p.source * static_cast<float>(alike.size())), alike.size() - 1)]];
					if (!treeDecorationAllowed(at, 4.0f)) continue;
					const float ground = TerrainRuntime::sampleVisibleGroundHeight(at);
					float low = ground, high = ground;
					for (const glm::vec3 d : {glm::vec3(6, 0, 0), glm::vec3(-6, 0, 0), glm::vec3(0, 6, 0), glm::vec3(0, -6, 0)}) {
						const float z = TerrainRuntime::sampleVisibleGroundHeight(at + d);
						low = std::min(low, z); high = std::max(high, z);
					}
					if (low < Terrain::waterElevation + 12.0f || high - low > 8.0f) continue;   // not on the beach, not on a cliff
					const float root = low + (ground - low) * 0.5f - p.sink * p.scale * p.high * source.tall;
					const float c = std::cos(p.yaw) * p.scale, s = std::sin(p.yaw) * p.scale;
					for (auto copy : source.rows) {
						float* m = copy.modelMatrix;   // three rows by four, and the last row
						for (int r = 0; r < 3; ++r) {
							const float x = m[4*r], y = m[4*r+1], z = m[4*r+2];
							const float across = x * c - z * s, along = x * s + z * c;
							m[4*r] = across * p.wide[0]; m[4*r+2] = along * p.wide[1];
							m[4*r+1] = y * p.scale * p.high + across * p.lean[0] + along * p.lean[1];
						}
						m[3] -= at.x - source.x; m[7] += root - source.foot; m[11] += at.y - source.y;
						for (int ch = 0; ch < 3; ++ch) copy.fogRGB[ch] *= p.tint[ch];
						undergrowth_->push_back(copy);
					}
					undergrowthReach_ = std::max(undergrowthReach_, glm::length(glm::vec3(p.offset, root - xlatPosition.y)) + 45.0f);
					if (++placed == 1) mc2::fmt::print_err("[TREE_UNDERGROWTH v1] first plant, trees={} share={}\n", mc2::fmt::as_size(trees), share);
					if (placed % 500 == 0) mc2::fmt::print_err("[TREE_UNDERGROWTH v1] plants={}\n", mc2::fmt::as_u32(placed));
				}
			}
			if (undergrowth_ && !undergrowth_->empty()) {
				batch.insert(batch.end(), undergrowth_->begin(), undergrowth_->end());
				drawnReach_ = std::max(drawnReach_, undergrowthReach_);
				markTerrainPresentationDirty();   // a view test made with the smaller bound is stale
			}
			// TREE-OVERRIDE-LOD-MVP forced-LOD FIX (2026-06-03): pass treeShape
			// (the ALWAYS-LIVE LOD0 per-instance shape) as the recipe `multi`, NOT
			// the throwaway lodShape — lodShape is deleted before the next frame, so
			// rng.multi would dangle and flush()'s stale-frame gate
			// (rng.multi->getCachedFrame() != currentFrame) would fire every frame →
			// recipe skipped → LOD1 instances drawn=0 → trees invisible. The DRAWN
			// geometry stays LOD1: it is carried by the batch entries' typeIDs (built
			// from lodShape's leaves via buildRecipeFromShape above, pointing at LOD1's
			// VBO region), not by `multi`. `multi` is used only for the frame-stamp
			// gate, the per-frame lightDataIndex fallback (shared LOD0 slot — correct),
			// and texture pins (LOD1 shares LOD0's texture set). treeShape's frame
			// stamp is refreshed every frame by touch()/update(), keeping the LOD1
			// recipe live exactly like LOD0.
			(void)GameAdapters::StaticProp::syncStaticProp(
				treeShape, batch.data(), batch.size(), &regIdx);
			if (seamProbe)
				mc2::fmt::print_err("[SEAMPROBE] tree syncStaticProp name={} lod={:d} batchSize={:d} regIdx={:d} firstTypeID={:d}\n",
					mc2::fmt::safe(appearType->name), mc2::fmt::as_i32(lod), mc2::fmt::as_size(batch.size()), mc2::fmt::as_i32(static_cast<int>(regIdx)),
					mc2::fmt::as_u32(batch.empty()?0xFFFFFFFFu:batch[0].typeID)), fflush(stderr);
		}
		if (regIdx >= 0) {
			staticReg[lod].registered  = true;
			// shape key: LOD0 keys on treeShape (the live render-instance);
			// the IsStaticNow check is LOD0-only (see IsStaticNow). Higher LODs
			// have no live per-instance shape, so we record the type's render
			// shape for diagnostics only — never compared at draw time.
			// TREE-OVERRIDE-LOD-MVP K×M/forced-LOD FIX (2026-06-03): store nullptr for
			// lod>=1, NOT the throwaway lodShape (freed below). A dangling .shape made
			// IsStaticNow()'s shape-key fail for activeLOD>=1 → recovery path re-registered
			// treeShape (LOD0) into staticReg[lod] → forced LOD drew LOD0 geometry (STOP).
			// Higher-LOD .shape is never compared at draw time (IsStaticNow bypasses the
			// key when activeLOD!=0; recovery check is activeLOD==0-only).
			staticReg[lod].shape       = (lod == 0) ? treeShape : nullptr;
			staticReg[lod].recipeIndex = regIdx;
			if (lod == 0) mc2shadow::staticCasterSet().ownerRegistered(static_cast<const Appearance*>(this), regIdx);
			anyRegistered = true;

			// COUNTER-HONESTY-1: tag the recipe Tree. Until this lane, ONLY the
			// two BldgAppearance sites called setRecipePopulation(), so every tree
			// recipe kept the 0xFF "unset" default and the registry's population
			// breakdown was structurally building-only — an instrument that could
			// only ever report the one value it was wired for.
			// Behaviour-neutral for both existing consumers: getBuildingShadowInstances
			// keeps `population != Building` (Tree and unset are both excluded), and
			// getDynamicPropShadowInstances keeps `population == Building` (Tree and
			// unset are both admitted). The tag makes the census honest; it does not
			// move a single shadow caster.
			GpuStaticPropRegistry::setRecipePopulation(
				regIdx, GpuStaticPropPopulation::Tree);

			// TREE-OVERRIDE-LOD-MVP Task 3 (K×M GATE): bake the higher-LOD light
			// slot HERE, at registration, from this LOD's OWN transformed render-
			// instance. LOD0's light is baked by the next update() (activeLOD=0,
			// byte-identical to pre-LOD), but a higher LOD never becomes active
			// while activeLOD is pinned 0 (Task 5 adds distance selection), so its
			// light would otherwise never gather — and the K×M gate could not see
			// whether LOD1's per-instance bake creates a SECOND lightData_ slot or
			// dedups to LOD0's. mc2CacheOrBakeStaticGpuLight walks the hierarchy +
			// GatherGpuObjectLightDataOnly (position-keyed) and routes the content
			// through addLightDataStructure's FNV+memcmp dedup. Same world position
			// as LOD0 ⇒ byte-identical TG_HWLightsData ⇒ dedup HIT ⇒ shares LOD0's
			// lightData_ slot (the architectural PASS basis). It DOES consume a
			// distinct recipe-keyed baked slot (B grows with recipes, bounded by
			// types×LODs — expected, not instance growth). LOD0 skipped here to
			// keep the LOD0-only baseline bit-identical.
			// TREE-OVERRIDE-LOD-MVP K×M FIX (2026-06-03): do NOT bake/gather a separate
			// light slot per LOD. Higher LODs SHARE the LOD0 actor light slot -- same
			// world position => identical terrain lighting, and the gather is position-
			// keyed not geometry-keyed, so a per-LOD bake here only risked a fresh
			// per-instance slot (the K×M STOP) for zero lighting gain. update() resolves
			// staticReg[0].lightDataIndex each frame and shares it to the active LOD;
			// seed the share here so a higher LOD that becomes active before the next
			// update() still points at LOD0's slot.
			if (lod != 0) {
				staticReg[lod].lightDataIndex = staticReg[0].lightDataIndex;
				// K×M GATE (now PASS by construction): record the SHARED LOD0 slot, not a
				// per-LOD bake. The real proof is recordInstance()'s U counter staying flat
				// across LOD count.
				mc2_lightslot_trace::recordLodBakeSlot(staticReg[0].lightDataIndex);
				// Far/impostor LODs are excluded from the dynamic-prop shadow replay. The original
				// rationale (the shadow pass has no alpha discard) no longer holds, but whether
				// letting them cast is worth the larger caster set is undemonstrated; see
				// .claude/SHADOW-DECISIONS-1-STATUS.md.
				GpuStaticPropRegistry::setRecipeNoShadow(regIdx, true);
			}
		} else {
			staticReg[lod].registered  = false;
		}

		// Free the throwaway higher-LOD render-instance (LOD0 == treeShape, kept).
		if (lod != 0 && lodShape) {
			lodShape->ClearAnimation();
		}
	}

	if (anyRegistered) {
		// H4 fix (2026-05-06): see BldgAppearance::registerStatic for full
		// rationale. registerStatic only ran TransformMultiShape_BuildRecipe
		// (positions only); leaf TG_Shape::lightData_ is still default/zero.
		// needsFullBakeNextFrame = true forces the first post-registration
		// frame through full update() (populating lightData_) so every
		// registered LOD recipe gets its permanent baked light slot before the
		// first static replay; subsequent frames proceed via UPDATE_SKIP /
		// static-replay with valid cached data.
		// Spec: docs/superpowers/specs/2026-05-06-update-skip-touch-residual-debug-strategy.md
		needsFullBakeNextFrame = true;
		// [G1-STATIC-EAGER-LIGHT v1] Eager fallback: mirror of BldgAppearance::registerStatic.
		// See that site for full rationale. Gate default-OFF; unset = byte-identical.
		{
			extern void mc2SetBakedStaticLight(int32_t, const TG_HWLightsData&);
			extern void mc2WriteStaticLightSlot(int32_t, const TG_HWLightsData&);
			static const bool s_eagerLightBake = mc2::gate::get<"MC2_GPU_CULL_STATIC_EAGER_LIGHT_BAKE">();
			if (s_eagerLightBake) {
				TG_HWLightsData fallback;
				fallback.numLights_ = 1;
				fallback.lightColor[0][0] = 0.3f;
				fallback.lightColor[0][1] = 0.3f;
				fallback.lightColor[0][2] = 0.3f;
				fallback.lightColor[0][3] = 1.0f;
				// MERGE FIX (cook tree-LOD x gpucull G1): gpucull used a single regIdx; the cook
				// branch rewrote this fn for per-LOD recipes (staticReg[lod]). Eager-bake all.
				for (auto & staticRegElem : staticReg) {
					if (staticRegElem.registered && staticRegElem.recipeIndex >= 0) {
						mc2SetBakedStaticLight(staticRegElem.recipeIndex, fallback);
						mc2WriteStaticLightSlot(staticRegElem.recipeIndex, fallback);
					}
				}
			}
		}
	}
}

// TREE-OVERRIDE-LOD-MVP Task 2: report the active LOD's registration (pinned 0).
bool TreeAppearance::isStaticRegistered() const { return staticReg[activeLOD].registered; }

int32_t TreeAppearance::getStaticRecipeIndex() const {
    return staticReg[activeLOD].registered ? staticReg[activeLOD].recipeIndex : -1;
}

// The shadow LOD is LOD0 whatever LOD is drawn: the far LODs are registered no-shadow.
int32_t TreeAppearance::getShadowCasterRecipeIndex() const {
    return staticReg[0].registered ? staticReg[0].recipeIndex : -1;
}

// STATIC-REG-PREWARM-QUEUE-1: mission-load off-screen light bake for trees.
// Mirrors BldgAppearance::prewarmStaticLightBake — see that function for rationale.
// Trees bake LOD0 only (activeLOD is pinned 0 at mission load; Task 5 adds distance
// selection later). LOD0 is the canonical light key; other LODs share the slot.
bool TreeAppearance::prewarmStaticLightBake(Camera* cam)
{
	const int lod = 0;  // activeLOD is always 0 at mission-load prewarm time
	if (!staticReg[lod].registered || staticReg[lod].recipeIndex < 0)
		return false;
	if (!needsFullBakeNextFrame)
		return false;
	if (!treeShape)
		return false;
	if (!cam || cam->getNumLights() == 0)
		return false;


	// xlatPosition/rot: same transform as TreeAppearance::update (line ~6129-6132).
	// Trees use pitch + yaw combined; position.y is world-Y but terrain height
	// is overridden in touchSerialCommit (registerStatic path uses position directly).
	glm::vec3 xlatPosition;
	mc2ToRender(xlatPosition, position);
	xlatPosition.y += TerrainRuntime::sampleVisibleGroundHeight(position) - TerrainRuntime::sampleGameplayHeight(position);

	float yawAngle   = (rotation * DEGREES_TO_RADS) + (yaw * DEGREES_TO_RADS);
	float pitchAngle = (pitch    * DEGREES_TO_RADS);
	glm::quat rot;
	rot = mc2::math::quatFromEuler(mc2::math::Euler(pitchAngle, yawAngle, 0.0f));

	treeShape->TransformMultiShape_HierarchyOnly(&xlatPosition, &rot);

	mc2CacheOrBakeStaticGpuLight(treeShape, staticReg[lod].registered, staticReg[lod].recipeIndex, cam->lightContext());
	const uint32_t lightIdx = treeShape->getCachedGpuLightIndex();
	// Share light slot across all LODs (matches update() K×M fix).
	for (auto & staticRegElem : staticReg)
		staticRegElem.lightDataIndex = lightIdx;

	if (lightIdx != 0xFFFFFFFFu) {
		needsFullBakeNextFrame = false;
		return true;
	}
	return false;
}
