// BldgAppearance / TreeAppearance: BldgAppearanceType and TreeAppearanceType init/destroy.
// Declared in the class headers; shared names in bdactor_internal.h.
#include "mc2_czstring.h"
#include "bdactor_internal.h"
#include "tree_static_cache.h"
#include "content_error.h"
#include "texture_assets.h"
#include "texture_probe_memo.h"
#include "mc2fmt.h"
#include "gos_static_prop_batcher.h"
#include <string_view>
#include "stock_lamp_definition.h"
#include <bit>
#include "loose_asset_priority.h"
#include <zlib.h>
#include <unordered_map>
#include "gos_profiler.h"
#include "Gates/render_options.h"
#include "Gates/canopy_status.h"
#include "../RenderCore/PropLodState.h"
#include "../RenderCore/TreeCanopy.h"

// The model's name for the MC2_TREE_HIDE diagnostic: its appearance and source path (empty when the record is unknown).
static std::string lodModelName(const ModelOverrideRecord* rec)
{
	return rec ? rec->appearanceName + " " + rec->sourceRelPath : std::string{};
}

static bool userBuildingAsset(std::string_view name)
{
	const std::string storage(name);
	const auto* path = storage.c_str();
	const auto* owner = LookupModOwner(path);
	if (!owner || std::string_view(owner) == "mc2-industrial-kit") {
		if (const auto archiveName = LookupArchivePath(path); !archiveName.empty()) {
			static std::unordered_map<std::string, bool> userArchives;
			auto [it, inserted] = userArchives.try_emplace(archiveName, false);
			auto& [archiveKey, isUserArchive] = *it;
			if (inserted) isUserArchive = userPackedBuildingArchive(archiveName, [](const auto& file) {
				std::ifstream input(file, std::ios::binary); // path-audit: loose-only root FST container checksum
				uLong crc = crc32(0, nullptr, 0);
				char buffer[65536];
				while (input.read(buffer, sizeof(buffer)) || input.gcount())
					crc = crc32(crc, reinterpret_cast<const Bytef*>(buffer), static_cast<uInt>(input.gcount()));
				return input.eof() ? static_cast<uint32_t>(crc) : 0u;
			});
			if (isUserArchive) return true;
		}
	}
	return userLooseBuildingAsset(name, owner ? owner : "",
		[&] { return ReadArchiveBytes(path, 64u * 1024u * 1024u); });
}

static bool userBuildingShape(std::string_view name)
{
	const std::string storage(name);
	for (const char* ext : {".tgl", ".ase", ".glb", ".gltf", ".fbx", ".mcasset.json", ".package.json", ".tga", ".ktx2"})
	{
		FullPathFileName path;
		path.init(tglPath, storage.c_str(), ext);
		if (userBuildingAsset(static_cast<const char*>(path))) return true;
	}
	return false;
}

static bool userBuildingTextures(TG_TypeMultiShape* shape)
{
	if (!shape) return false;
	for (long i = 0; i < shape->GetNumTextures(); ++i)
	{
		char name[1024];
		shape->GetTextureName(i, name, sizeof(name));
		// Standalone KTX2s and edited source bitmaps can customize a stock material.
		for (int size : {32, 64, 128, 256, 512, 1024, static_cast<int>(ObjectTextureSize)})
		{
			const auto path = std::filesystem::path(tglPath) / std::to_string(size) / name;
			if (userBuildingAsset(path.string().c_str())) return true;
			auto sidecar = path;
			sidecar.replace_extension(".txm");
			if (userBuildingAsset(sidecar.string().c_str())) return true;
			sidecar.replace_extension(".ktx2");
			if (userBuildingAsset(sidecar.string().c_str())) return true;
		}
	}
	return false;
}

static void discardBldgRenderOverrides(BldgAppearanceType& type)
{
	type.bldgRenderShape.reset();
	for (auto& lod : type.bldgRenderLods) lod.reset();
	type.bldgDmgRenderShape.reset();
	type.propMaterialSource = nullptr;
	for (auto& m : type.lodMaterialSource) m = nullptr;
}

// The geometry import every override render shape starts with. The pack build (Bldg_PrecookModelOverrideShapes) calls the same
// function, so a precooked blob is keyed by the cook parameters the runtime will ask for.
constexpr long kImporterDisabled = 1;   // any non-zero result: the caller treats the import as failed
static long importOverrideGeometry(const ModelOverrideRecord& ov, std::string_view relPath, TG_TypeMultiShape* shape)
{
#ifdef ENABLE_ASSIMP_IMPORTER
	char overridePath[1024];
	mc2::fmt::to_buf(overridePath, "{}/{}", ov.manifestDir.c_str(), relPath);
	const bool treeMaker = std::string_view(ov.manifestDir) == "data/tree_maker";
	return ImportGeometryFromFile(overridePath, shape, /*autoGround=*/false, !ov.materials.empty(),
	                              /*bakeNodeTransforms=*/true, /*positiveYUp=*/treeMaker || modelOverrideReadsYUp(ov, overridePath));   // tree-maker output and "upAxis":"y" records are read as authored; the legacy x/y negation stays for the rest
#else
	(void)ov; (void)relPath; (void)shape;
	return kImporterDisabled;
#endif
}

long Bldg_PrecookModelOverrideShapes()
{
	long imported = 0;
	const auto importChain = [&](const ModelOverrideRecord& ov, std::string_view source, const std::vector<ModelOverrideLod>& lods) {
		const auto one = [&](std::string_view rel) {
			if (rel.empty()) return;
			try {
				TG_TypeMultiShape shape;
				if (importOverrideGeometry(ov, rel, &shape) == 0) ++imported;
			} catch (...) {}
		};
		one(source);
		for (const auto& lod : lods) one(lod.sourceRelPath);
	};
	for (const auto& ov : ModelOverrideRegistry::instance().records()) {
		importChain(ov, ov.sourceRelPath, ov.lods);
		importChain(ov, ov.destroyed.sourceRelPath, ov.destroyed.lods);
		for (const auto& condition : ov.conditions) {
			importChain(ov, condition.intact.sourceRelPath, condition.intact.lods);
			importChain(ov, condition.destroyed.sourceRelPath, condition.destroyed.lods);
		}
	}
	return imported;
}

// Imports one manifest-relative override GLB into shape and resolves its textures; false (logged)
// on any failure, and the caller frees the shape and keeps stock. Static-prop overrides carry
// their pivot already (no auto-ground) and have node transforms applied.
static bool importOverrideRenderShape(const ModelOverrideRecord& ov, std::string_view relPath,
                                      std::string_view baseName, std::string_view state, TG_TypeMultiShape* shape)
{
#ifdef ENABLE_ASSIMP_IMPORTER
	char overridePath[1024];
	mc2::fmt::to_buf(overridePath, "{}/{}", ov.manifestDir.c_str(), relPath);
	// Guard the importer: Assimp may throw (DeadlyImportError); collapse any throw to stock.
	try
	{
		const std::string_view root = ov.manifestDir;
		const bool treeMaker = root == "data/tree_maker";
		const long r = importOverrideGeometry(ov, relPath, shape);
		if (r == 0 && shape->GetNumShapes() > 0)
		{
			if (treeMaker)
				LoadOverrideRenderShapeTextures(shape, root);
			else if (ov.canopyOnly || ov.overrideClass == "snag" || root.starts_with("mods/"))
				LoadOverrideRenderShapeTexturesFrom(shape, modelOverrideTextureDirs(ov, relPath), overridePath);
			else   // the install's own records keep data/tgl/128 only
				LoadOverrideRenderShapeTextures(shape);
			return true;
		}
		mc2::fmt::print_err("[MODOVERRIDE] staticProp '{}' {}: import failed ({}), using stock render\n",
			baseName, state, mc2::fmt::safe(overridePath));
	}
	catch (...)
	{
		mc2::fmt::print_err("[MODOVERRIDE] staticProp '{}' {}: import threw ({}), using stock render\n",
			baseName, state, mc2::fmt::safe(overridePath));
	}
	mc2::content::error(mc2::content::Kind::Shape, overridePath, "declared override import failed; using stock render");
	fflush(stderr);
	return false;
#else
	mc2::content::error(mc2::content::Kind::Shape, relPath, "declared override importer disabled; using stock render");
	mc2::fmt::print_err("[MODOVERRIDE] staticProp '{}': override resolved but importer disabled, using stock render\n", baseName);
	return false;
#endif
}

void BldgAppearanceType::init (mc2::czstring fileName)
{
    ZoneScopedN("terrainObjects.buildingType");
	AppearanceType::init(fileName);

	FullPathFileName iniName;
	iniName.init(tglPath,fileName,".ini");

	FitIniFile iniFile;
	long result = iniFile.open(iniName);
	if (result != NO_ERR)
	{
		bldgShape[0] = std::make_unique<TG_TypeMultiShape>();
		tglVerifyShapeLoaded(bldgShape[0].get(), -1, "appearance definition", iniName, &baseShapeLoadFailed);
		return;
	}
	bool userArt = userBuildingAsset(static_cast<const char*>(iniName));
	std::string lampDefinition(iniFile.fileSize(), '\0');
	iniFile.read(0, reinterpret_cast<MemoryPtr>(lampDefinition.data()), static_cast<long>(lampDefinition.size()));
	const bool modOwnedDefinition = LookupModOwner(iniName) != nullptr;
	stockTerrainLamp = mc2_stock_lamp::definition(fileName, lampDefinition,
		LookupModOwner(iniName) != nullptr);

	// ASSIMP-BLDG-IMPORT-1 — optional GLB probe for buildings/trees. Mirror of
	// mech3d.cpp [Import] pattern. An optional [Import] section with Source=
	// opts this asset into LoadFromFile (glb/fbx probe) for LOD0. Stock assets
	// with no [Import] block take the unchanged LoadTGMultiShapeFromASE path.
	char importSourceBase[256] = "";
	tglReadImportSource(iniFile, importSourceBase);

	result = iniFile.seekBlock("TGLData");
	if (result != NO_ERR)
	{
		bldgShape[0] = std::make_unique<TG_TypeMultiShape>();
		tglVerifyShapeLoaded(bldgShape[0].get(), -1, "appearance definition", iniName, &baseShapeLoadFailed);
		return;
	}

	result = iniFile.readIdBoolean("SpinMe",spinMe);
	if (result != NO_ERR)
		spinMe = S_stricmp(fileName, "WalkWayPoint") == 0 ||
			S_stricmp(fileName, "RunWayPoint") == 0 ||
			S_stricmp(fileName, "JumpWayPoint") == 0;
		
	float nFrameRate = 0.0f;
	result = iniFile.readIdFloat("FrameRate",nFrameRate);
	if (result != NO_ERR)
		nFrameRate = 0.0f;

	result = iniFile.readIdBoolean("ForestClump",isForestClump);
	if (result != NO_ERR)
		isForestClump = false;
	   
	DWORD hotPinkRGB, hotGreenRGB, hotYellowRGB;
	result = iniFile.readIdULong("HotPinkRGB",hotPinkRGB);
	if (result != NO_ERR)
		hotPinkRGB = 0xffff00ff;
		
	result = iniFile.readIdULong("HotGreenRGB",hotGreenRGB);
	if (result != NO_ERR)
		hotGreenRGB = 0xff00ff00;
		
	result = iniFile.readIdULong("HotYellowRGB",hotYellowRGB);
	if (result != NO_ERR)
		hotYellowRGB = 0xffffff00;

	result = iniFile.readIdULong("TerrainLightRGB",terrainLightRGB);
	if (result != NO_ERR)
	{
		terrainLightRGB = 0xffffffff;
	}
	else
	{
		result = iniFile.readIdFloat("TerrainLightIntensity",terrainLightIntensity);
		if (result != NO_ERR)
			terrainLightIntensity = 0.5f;
			
		result = iniFile.readIdFloat("TerrainLightInnerRadius",terrainLightInnerRadius);
		if (result != NO_ERR)
			terrainLightInnerRadius = 100.0f;
			
		result = iniFile.readIdFloat("TerrainLightOuterRadius",terrainLightOuterRadius);
		if (result != NO_ERR)
			terrainLightOuterRadius = 250.0f;
	}
	
	char aseFileName[512];
	// MODEL-OVERRIDE dual-shape: capture the BASE (LOD0) asset name before the
	// damage block below reuses aseFileName, so the override resolve keys off
	// the base shape, not the damage shape.
	char bldgBaseName[512];
	bldgBaseName[0] = 0;
	result = iniFile.readIdString("FileName",aseFileName,511);
	if (result != NO_ERR)
	{
		for (int i=0;i<MAX_LODS;i++)
		{
			char baseName[256];
			char baseLODDist[256];
			mc2::fmt::to_buf(baseName, "FileName{:d}", mc2::fmt::as_i32(i));
			mc2::fmt::to_buf(baseLODDist, "Distance{:d}", mc2::fmt::as_i32(i));

			result = iniFile.readIdString(baseName,aseFileName,511);
			if (result == NO_ERR)
			{
				userArt |= userBuildingShape(aseFileName);
				result = iniFile.readIdFloat(baseLODDist,lodDistance[i]);
				if (result != NO_ERR)
					mc2::content::error(mc2::content::Kind::Shape, static_cast<const char*>(iniName), "LOD missing distance; using default");
				// Push out LOD-swap thresholds so high-detail meshes stay visible
				// at greater zoom-out. See visual_preference_knobs.md.
				lodDistance[i] *= 5.0f;

				bldgShape[i] = std::make_unique<TG_TypeMultiShape>();
				gosASSERT(bldgShape[i] != nullptr);

				if (i == 0 && importSourceBase[0]) {
					loadBuildingImportSourceWithSidecarAxis(bldgShape[i].get(), importSourceBase, &baseShapeLoadFailed); // ASSIMP-BLDG-IMPORT-1: opt-in GLB probe
				} else if (i == 0) {
					FullPathFileName bldgName;
					bldgName.init(tglPath,aseFileName,".ase");
					// META-FIX design B PART 1: REQUIRED slot (LOD0) — checked load.
					tglLoadShapeChecked(bldgShape[i].get(), bldgName,
						"bdactor.bldg_base", &baseShapeLoadFailed);
				} else {
					FullPathFileName bldgName;
					bldgName.init(tglPath,aseFileName,".ase");
					// Declared-but-absent higher LODs are NORMAL stock-data
					// degradation (live tier1 evidence: 2storycivlivingl2.tgl
					// absent while the ini declares FileName2 — 4/5 tier1
					// missions ship this) — only LOD0 is the required slot.
					bldgShape[i]->LoadTGMultiShapeFromASE(bldgName); // TGL-LOAD-EXEMPT(declared LOD>0 absent = stock degradation; LOD0 is required)
				}

				if (!i)
					strncpy(bldgBaseName, aseFileName, sizeof(bldgBaseName) - 1);
			}
			else if (!i)
			{
				bldgShape[0] = std::make_unique<TG_TypeMultiShape>();
				tglVerifyShapeLoaded(bldgShape[0].get(), -1, "appearance definition", iniName, &baseShapeLoadFailed);
			}
		}
	}
	else
	{
		userArt |= userBuildingShape(aseFileName);
		bldgShape[0] = std::make_unique<TG_TypeMultiShape>();
		gosASSERT(bldgShape[0] != nullptr);

		if (importSourceBase[0]) {
			loadBuildingImportSourceWithSidecarAxis(bldgShape[0].get(), importSourceBase, &baseShapeLoadFailed); // ASSIMP-BLDG-IMPORT-1: opt-in GLB probe
		} else {
			FullPathFileName bldgName;
			bldgName.init(tglPath,aseFileName,".ase");
			// META-FIX design B PART 1: REQUIRED slot — checked load.
			tglLoadShapeChecked(bldgShape[0].get(), bldgName,
				"bdactor.bldg_base", &baseShapeLoadFailed);
		}

		strncpy(bldgBaseName, aseFileName, sizeof(bldgBaseName) - 1);
	}


	result = iniFile.seekBlock("TGLDamage");
	if (result == NO_ERR)
	{
		result = iniFile.readIdString("FileName",aseFileName,511);
		if (result != NO_ERR)
		{
			mc2::content::error(mc2::content::Kind::Shape, static_cast<const char*>(iniName), "missing damage FileName");
			aseFileName[0] = '\0';
		}
	
		userArt |= userBuildingShape(aseFileName);
		FullPathFileName dmgName;
		dmgName.init(tglPath,aseFileName,".ase");
	
		bldgDmgShape = std::make_unique<TG_TypeMultiShape>();
		gosASSERT(bldgDmgShape != nullptr);
		bldgDmgShape->LoadTGMultiShapeFromASE(dmgName); // TGL-LOAD-EXEMPT(optional damage shape; GetNumShapes-checked delete-on-fail)

		if (!bldgDmgShape->GetNumShapes())
		{
			bldgDmgShape.reset();
		}
		else
		{
			// 2026-05-11 force-load damage-shape textures at appearType init.
			// LoadTGMultiShapeFromASE only sets texture NAMES, not handles —
			// the per-instance texture-load loop in setObjStatus only fires
			// when destruction happens at runtime. That's too late for
			// GpuStaticPropBatcher::finalizeGeometry, which builds its
			// per-packet texture array at mission-load. Without this loop,
			// damage-shape packets get layerForPacket=-1 and either render
			// with the wrong texture (orange-rectangle ghost) or get culled
			// from the multidraw, leaving destroyed buildings invisible.
			// Mirror the per-instance loop (bdactor.cpp) at the
			// type-level: load textures into mc2::textures::ready(), set the
			// handles + alpha bits on the shared TG_TypeMultiShape so
			// every per-instance clone via CreateFrom inherits them.
			for (long i = 0; i < bldgDmgShape->GetNumTextures(); i++)
			{
				char txmName[1024];
				bldgDmgShape->GetTextureName(i, txmName, 256);
				char texturePath[1024];
				mc2::fmt::to_buf(texturePath, "{}{:d}" PATH_SEPARATOR "", mc2::fmt::safe(tglPath), mc2::fmt::as_i32(ObjectTextureSize));
				FullPathFileName textureName;
				textureName.init(texturePath, txmName, "");
				if (textureOrKtxSidecarExists(textureName))
				{
					if (!S_strnicmp(txmName, "a_", 2))
					{
						DWORD gosHandle = mc2::textures::load(
							textureName, gos_Texture_Alpha,
							gosHint_DisableMipmap | gosHint_DontShrink);
						gosASSERT(gosHandle != 0xffffffff);
						bldgDmgShape->SetTextureHandle(i, gosHandle);
						bldgDmgShape->SetTextureAlpha(i, true);
					}
					else
					{
						DWORD gosHandle = mc2::textures::load(
							textureName, gos_Texture_Solid,
							gosHint_DisableMipmap | gosHint_DontShrink);
						gosASSERT(gosHandle != 0xffffffff);
						bldgDmgShape->SetTextureHandle(i, gosHandle);
						bldgDmgShape->SetTextureAlpha(i, false);
					}
				}
				else
				{
					bldgDmgShape->SetTextureHandle(i, 0xffffffff);
				}
			}
		}
		
	}
	else
	{
		bldgDmgShape = nullptr;
	}

	result = iniFile.seekBlock("TGLDestructEffect");
	if (result == NO_ERR)
	{
		result = iniFile.readIdString("FileName",destructEffect,59);
		if (result != NO_ERR)
			mc2::content::error(mc2::content::Kind::Shape, static_cast<const char*>(iniName), "missing DestructEffectName");
	
	}
	else
	{
		destructEffect[0] = 0;
	}

	for (int i=0;i<MAX_BD_ANIMATIONS;i++)
	{
		char blockId[512];
		mc2::fmt::to_buf(blockId, "Animation:{:d}", mc2::fmt::as_i32(i));
		
		result = iniFile.seekBlock(blockId);
		if (result == NO_ERR)
		{
			char animName[512];
			result = iniFile.readIdString("AnimationName",animName,511);
			gosASSERT(result == NO_ERR);
			
			result = iniFile.readIdBoolean("LoopAnimation",bdAnimLoop[i]);
			gosASSERT(result == NO_ERR);
			
			result = iniFile.readIdBoolean("Reverse",bdReverse[i]);
			gosASSERT(result == NO_ERR);
			
			result = iniFile.readIdBoolean("Random",bdRandom[i]);
			gosASSERT(result == NO_ERR);
			
			result = iniFile.readIdLong("StartFrame",bdStartF[i]);
			if (result != NO_ERR)
				bdStartF[i] = 0;
				
			for (const char* ext : {".ase", ".agl"}) {
				FullPathFileName path;
				path.init(tglPath, animName, ext);
				userArt |= userBuildingAsset(static_cast<const char*>(path));
			}
			FullPathFileName animPath;
			animPath.init(tglPath,animName,".ase");

			FullPathFileName otherPath;
			otherPath.init(tglPath,animName,".agl");

			if (fileExists(animPath) || fileExists(otherPath))
			{
				bdAnimData[i] = std::make_unique<TG_AnimateShape>();
				gosASSERT(bdAnimData[i] != nullptr);
	
				// If this animation does not exist, it is not a problem!
				// Building will simply freeze until animation is "over"
				bdAnimData[i]->LoadTGMultiShapeAnimationFromASE(animPath,bldgShape[0].get());
			}
			else
				bdAnimData[i] = nullptr;
		}
		else
		{
			bdAnimData[i] = nullptr;
		}
	}
	
	if (importSourceBase[0]) userArt |= userBuildingShape(importSourceBase);
	for (const auto& shape : bldgShape) userArt |= userBuildingTextures(shape.get());
	userArt |= userBuildingTextures(bldgDmgShape.get());

	// MODEL-OVERRIDE dual-shape: render-only overrides for static props. The stock
	// bldgShape[] / bldgDmgShape loads stay UNCHANGED (collision, passability and LOS
	// authority). A registry record supplies the intact render shape and, when it was
	// cooked with one, the destroyed render shape; the mission's conditions.json may pick
	// a worn/abandoned variant (default pristine). Any failure falls back to stock.
	bldgBaseName[sizeof(bldgBaseName) - 1] = 0;
	if (mc2::gate::get<"MC2_DEBUG_STATE_DUMP">())
		mc2::fmt::print_err("[BLDG_IDENTITY] {}|key={}\n", fileName, bldgBaseName);
	if (bldgBaseName[0])
	{
		if (mc2::gate::get<"MC2_MODOVERRIDE_TRACE">())
			mc2::fmt::print_err("[MODOVERRIDE_TRACE] staticProp '{}'\n", mc2::fmt::safe(bldgBaseName));
		// Buildings that are really trees (mc2x-compat Pine1/2/3, tc1_*: ObjectTypeNum 1) share the tree shape
		// names, so a tree record covers them and a mission's pines match the stock missions.
		const ModelOverrideRecord* ov = ModelOverrideRegistry::instance().resolveBuilding(bldgBaseName);
		const bool treeRecord = ov && ov->overrideClass == "tree";
		const bool userOverridesKit = ov && userArt && ov->manifestDir == "mods/mc2-industrial-kit/data/model_overrides";
		if (userOverridesKit)
			mc2::fmt::print_err("[MODOVERRIDE] building '{}': user assets take priority over bundled kit\n", fileName);
		if (ov && !userOverridesKit)
		{
			const std::string condName = ModelOverrideRegistry::instance().selectedCondition(mc2::canopy::currentMission, bldgBaseName);
			const ModelOverrideCondition* cond = ov->condition(condName);
			const std::string& intactSrc = cond ? cond->intact.sourceRelPath : ov->sourceRelPath;
			const ModelOverrideChain& destroyed = (cond && cond->destroyed.present()) ? cond->destroyed : ov->destroyed;
			bldgRenderShape = std::make_unique<TG_TypeMultiShape>();
			if (!importOverrideRenderShape(*ov, intactSrc, bldgBaseName, "intact", bldgRenderShape.get()))
			{
				bldgRenderShape.reset();   // stock fallback
			}
			if (bldgRenderShape)
			{
				propMaterialSource = ov;
				const auto& lods = cond ? cond->intact.lods : ov->lods;
				for (const auto& lod : lods)
				{
					if (lod.lod <= 0 || lod.lod >= (treeRecord ? MAX_TREE_RENDER_LODS : MAX_LODS) || bldgRenderLods[lod.lod]) continue;
					auto shape = std::make_unique<TG_TypeMultiShape>();
					if (importOverrideRenderShape(*ov, lod.sourceRelPath, bldgBaseName, "LOD", shape.get()))
					{
						bldgRenderLods[lod.lod] = std::move(shape);
						lodMaterialSource[lod.lod] = lod.material.get();
						// A tree chain is switched by the batcher alone: a per-actor swap at the stock distance would re-register every tree.
						if (treeRecord && lod.lod < MAX_LODS) lodDistance[lod.lod] = 0.0f;
						else if (lod.lod < MAX_LODS && lodDistance[lod.lod] <= 0) lodDistance[lod.lod] = lod.distance;
					}
				}
				if (destroyed.present())
				{
					bldgDmgRenderShape = std::make_unique<TG_TypeMultiShape>();
					if (!importOverrideRenderShape(*ov, destroyed.sourceRelPath, bldgBaseName, "destroyed", bldgDmgRenderShape.get()))
					{
						bldgDmgRenderShape.reset();   // stock damage fallback
					}
				}
				mc2::fmt::print_err("[MODOVERRIDE] staticProp '{}': render override applied (condition={} destroyed={})\n",
					mc2::fmt::safe(bldgBaseName), mc2::fmt::safe(cond ? condName.c_str() : "pristine"),
					mc2::fmt::safe(bldgDmgRenderShape ? "override" : "stock"));
				fflush(stderr);
			}
		}
	}

	// A flattened bake must never freeze a stock moving part. Keep the stock
	// render chain until every cooked LOD retains the animation's nodes.
	if (bldgRenderShape)
	{
		const char* missing = nullptr;
		for (const auto& animation : bdAnimData)
		{
			if (!animation) continue;
			for (long lod = 0; lod < MAX_LODS && !missing; ++lod)
				missing = animation->MissingAnimationNode(getBldgRenderShape(lod));
			if (missing) break;
		}
		if (missing)
		{
			mc2::fmt::print_err("[MODOVERRIDE] staticProp '{}': missing animation node '{}'; keeping stock moving parts\n",
				mc2::fmt::safe(bldgBaseName), mc2::fmt::safe(missing));
			discardBldgRenderOverrides(*this);
		}
	}
	result = iniFile.seekBlock("AnimationNode");
	if (result == NO_ERR)
	{
		result = iniFile.readIdString("AnimationNodeId",rotationalNodeId,24);
		gosASSERT(result == NO_ERR);
	}
	else
	{
		strcpy(rotationalNodeId,"NONE");
	}
	strcpy(elevationNodeId, "NONE");
	if (iniFile.seekBlock("AnimationNode") == NO_ERR)
		iniFile.readIdString("ElevationNodeId", elevationNodeId, TG_NODE_ID);
	if (bldgRenderShape && S_stricmp(elevationNodeId, "NONE") != 0) {
		bool complete = true;
		for (long lod = 0; lod < MAX_LODS && complete; ++lod) {
			auto* shape = getBldgRenderShape(lod);
			for (const char* joint : {rotationalNodeId, elevationNodeId}) {
				bool found = false;
				for (long node = 0; node < shape->GetNumShapes(); ++node)
					found |= S_stricmp(shape->GetNodeId(node), joint) == 0;
				complete &= found;
			}
		}
		if (!complete) {
			mc2::fmt::print_err("[MODOVERRIDE] staticProp '{}': missing searchlight joint; keeping stock moving parts\n",
				mc2::fmt::safe(bldgBaseName));
			discardBldgRenderOverrides(*this);
		}
	}
	
	if (nFrameRate != 0.0f)
	{
		for (long i=0;i<MAX_BD_ANIMATIONS;i++)
			setFrameRate(i,nFrameRate);
	}

	numWeaponNodes = 0;
	nodeData = nullptr;
	result = iniFile.seekBlock("WeaponNode");
	if (result == NO_ERR)
	{
		nodeDataStore = std::make_unique<NodeData[]>(MAX_WEAPON_NODES);
		nodeData = nodeDataStore.get();
		
		for (int i=0;i<MAX_WEAPON_NODES;i++)
		{
			char blockId[512];
			mc2::fmt::to_buf(blockId, "WeaponNodeId{:d}", mc2::fmt::as_i32(i));
			
			char weaponName[512];
			result = iniFile.readIdString(blockId,weaponName,511);
			if (result != NO_ERR)
			{
				strcpy(weaponName,"NONE");
			}
			
			nodeData[i].setNodeId(weaponName);
			nodeData[i].weaponType = 0;
			numWeaponNodes++;
 		}
	}

	for (auto & bldgShapeElem : bldgShape)
	{
		if (bldgShapeElem)
			bldgShapeElem->SetLightRGBs(hotPinkRGB, hotGreenRGB, hotYellowRGB);
	}

	// An authored window color is the legacy signal for an occupied building.
	// Give it restrained warm foundation spill when no terrain lamp was authored.
	if (terrainLightRGB == 0xffffffff && hotPinkRGB != 0xffff00ff
		&& (hotPinkRGB & 0x00ffffff) != 0 && !isForestClump)
	{
		terrainLightRGB = 0xffe8c870;
		terrainLightIntensity = 0.12f;
		terrainLightInnerRadius = 0.0f;
		terrainLightOuterRadius = 96.0f;
	}

	// OWNERFB-24: stock street lamps get a real lamp light even when the definition authors none (streetlight3).
	// Mod-owned definitions keep their authored light (colour, radius, intensity, or none).
	streetLamp = mc2_stock_lamp::street_lamp_override(fileName, modOwnedDefinition, stockTerrainLamp) && !isForestClump;
	if (streetLamp && terrainLightRGB == 0xffffffff)
	{
		terrainLightRGB = 0xffffe0a8;
		terrainLightIntensity = 0.5f;
		terrainLightInnerRadius = 0.0f;
		terrainLightOuterRadius = 120.0f;
	}

	// Stock-derived override GLBs carry the stock lighting tags (COLOR_0), so the
	// hot colours apply to them exactly as to the stock shapes.
	for (TG_TypeMultiShape* rs : {bldgRenderShape.get(), bldgDmgRenderShape.get()})
		if (rs && propMaterialSource && !propMaterialSource->materials.empty())
			rs->SetLightRGBs(hotPinkRGB, hotGreenRGB, hotYellowRGB);

	drawnBox = {};
	worldMarker = mc2WorldMarkerAppearance(name);
	cliffWall = S_stricmp(name, "MarbleCliff") == 0;
	const auto draws = [&](const TG_TypeMultiShape* shape, long jointIndex = -1) {
		if (!shape) return;
		if (cliffWall) shape->growDrawnBox(drawnBox, nullptr, nullptr, nullptr, -1, true);   // registerStatic draws every leaf on the foot
		shape->growDrawnBox(drawnBox, nullptr, rotationalNodeId, elevationNodeId, jointIndex);
		for (const auto& animation : bdAnimData)
			if (animation) shape->growDrawnBox(drawnBox, animation.get(), rotationalNodeId, elevationNodeId, jointIndex);
	};
	for (const auto& shape : bldgShape) draws(shape.get());
	draws(bldgRenderShape.get());
	for (const auto& shape : bldgRenderLods) draws(shape.get());
	// The damage shape keeps playing the gesture, and the turret turn goes to the node index found in the intact shape of the LOD shown.
	for (long lod = 0; lod < MAX_LODS; ++lod) {
		long intactJoint = -1;
		if (TG_TypeMultiShape* intact = getBldgRenderShape(lod); intact && S_stricmp(rotationalNodeId, "NONE") != 0)
			for (long n = 0; n < intact->GetNumShapes() && intactJoint < 0; ++n)
				if (S_stricmp(intact->GetNodeId(n), rotationalNodeId) == 0) intactJoint = n;
		if (lod > 0 && intactJoint < 0) continue;
		draws(bldgDmgShape.get(), intactJoint);
		draws(bldgDmgRenderShape.get(), intactJoint);
	}
}

void BldgAppearanceType::registerRenderShapes (void)
{
	const bool isOverride = (bldgRenderShape != nullptr);
	bool stockAlphaLighting = false;
	if (isOverride && bldgShape[0])
		for (long t = 0; t < bldgShape[0]->GetNumTextures(); ++t) {
			char name[256]{};
			bldgShape[0]->GetTextureName(t, name, sizeof(name));
			stockAlphaLighting |= S_strnicmp(name, "a_", 2) == 0;
		}
	const bool treeRecord = isOverride && propMaterialSource && propMaterialSource->overrideClass == "tree";
	const int lodSlots = treeRecord ? MAX_TREE_RENDER_LODS : MAX_LODS;
	for (int i = 0; i < lodSlots; ++i)
		GpuStaticPropBatcher::instance().registerMultiShape(getBldgRenderShape(i), isOverride,
			isOverride ? lodMaterial(i) : nullptr, treeRecord, stockAlphaLighting && !treeRecord);
	if (isOverride) {
		// Authored LODs: the batcher picks one per instance per frame by camera distance (stock shapes have none).
		TG_TypeMultiShape* lodShapes[MAX_TREE_RENDER_LODS]{};
		float lodDists[MAX_TREE_RENDER_LODS]{};
		for (int i = 0; i < lodSlots; ++i) {
			lodShapes[i] = (i == 0 || bldgRenderLods[i]) ? getBldgRenderShape(i) : nullptr;
			lodDists[i] = i < MAX_LODS ? lodDistance[i] : 0.0f;
		}
		// The stock .fit LOD distances (x5) already fill lodDistance[]; the authored distances win here.
		if (propMaterialSource)
			for (const auto& lod : propMaterialSource->lods)
				if (lod.lod > 0 && lod.lod < lodSlots && lod.distance > 0.0f) lodDists[lod.lod] = lod.distance;
		GpuStaticPropBatcher::instance().registerLodGroup(std::span<TG_TypeMultiShape* const>(lodShapes, lodSlots), std::span<const float>(lodDists, lodSlots), treeRecord, treeRecord ? lodModelName(propMaterialSource) : std::string{});
	}
	GpuStaticPropBatcher::instance().registerMultiShape(getBldgDmgRenderShape(), bldgDmgRenderShape != nullptr,
		bldgDmgRenderShape ? propMaterialSource : nullptr);
}

void BldgAppearanceType::destroy (void)
{
	AppearanceType::destroy();

	nodeDataStore.reset();
	nodeData = nullptr;

	for (auto & bldgShapeElem : bldgShape)
	{
		bldgShapeElem.reset();
	}

	// MODEL-OVERRIDE dual-shape: free the render override shape if loaded.
	discardBldgRenderOverrides(*this);

	bldgDmgShape.reset();
	
 	for (auto & bdAnimDataElem : bdAnimData)
	{
		bdAnimDataElem.reset();
	}
}

void BldgAppearanceType::setAnimation (TG_MultiShapePtr shape, DWORD animationNum)
{
	gosASSERT(shape != nullptr);
	gosASSERT(animationNum != 0xffffffff);
	gosASSERT(animationNum < MAX_BD_ANIMATIONS);

	if (bdAnimData[animationNum])
		bdAnimData[animationNum]->SetAnimationState(shape);
	else
		shape->ClearAnimation();
}

void TreeAppearanceType::init (mc2::czstring fileName)
{
    ZoneScopedN("terrainObjects.treeType");
	updatedTrees = updatedTreesActive();
	loadInstanceObserved = false;
	textureBindings.clear();
	AppearanceType::init(fileName);

	FullPathFileName iniName;
	iniName.init(tglPath,fileName,".ini");

	FitIniFile iniFile;
	
	long result = iniFile.open(iniName);
	if (result != NO_ERR)
	{
		treeShape[0] = std::make_unique<TG_TypeMultiShape>();
		tglVerifyShapeLoaded(treeShape[0].get(), -1, "appearance definition", iniName, &baseShapeLoadFailed);
		return;
	}

	// ASSIMP-TREE-IMPORT-1 — optional GLB probe for trees. Mirror of
	// mech3d.cpp [Import] pattern. LOD0 only; LOD1+ and damage stay ASE.
	char importSourceBase[256] = "";
	tglReadImportSource(iniFile, importSourceBase);

	result = iniFile.seekBlock("TGLData");
	if (result != NO_ERR)
	{
		treeShape[0] = std::make_unique<TG_TypeMultiShape>();
		tglVerifyShapeLoaded(treeShape[0].get(), -1, "appearance definition", iniName, &baseShapeLoadFailed);
		return;
	}

	result = iniFile.readIdBoolean("ForestClump",isForestClump);
	if (result != NO_ERR)
		isForestClump = false;

 	char aseFileName[512];
	// MODEL-OVERRIDE dual-shape: capture the BASE (LOD0) asset name before the
	// damage block below reuses aseFileName.
	char treeBaseName[512];
	treeBaseName[0] = 0;
	result = iniFile.readIdString("FileName",aseFileName,511);
	if (result != NO_ERR)
	{
		for (long i=0;i<MAX_LODS;i++)
		{
			char baseName[256];
			char baseLODDist[256];
			mc2::fmt::to_buf(baseName, "FileName{:d}", mc2::fmt::as_i32(i));
			mc2::fmt::to_buf(baseLODDist, "Distance{:d}", mc2::fmt::as_i32(i));

			result = iniFile.readIdString(baseName,aseFileName,511);
			if (result == NO_ERR)
			{
				result = iniFile.readIdFloat(baseLODDist,lodDistance[i]);
				if (result != NO_ERR)
					mc2::content::error(mc2::content::Kind::Shape, static_cast<const char*>(iniName), "LOD missing distance; using default");
				// Push out LOD-swap thresholds so high-detail meshes stay visible
				// at greater zoom-out. See visual_preference_knobs.md.
				if (updatedTrees)
					lodDistance[i] *= 5.0f;

				treeShape[i] = std::make_unique<TG_TypeMultiShape>();
				gosASSERT(treeShape[i] != nullptr);

				if (i == 0 && importSourceBase[0]) {
					// META-FIX design B PART 1: REQUIRED slot — checked import.
					long rc = treeShape[i]->LoadFromFile(importSourceBase); // ASSIMP-TREE-IMPORT-1: opt-in GLB probe
					tglVerifyShapeLoaded(treeShape[i].get(), rc, "bdactor.tree_import",
						importSourceBase, &baseShapeLoadFailed);
				} else if (i == 0) {
					FullPathFileName treeName;
					treeName.init(tglPath,aseFileName,".ase");
					// META-FIX design B PART 1: REQUIRED slot (LOD0) — checked load.
					tglLoadShapeChecked(treeShape[i].get(), treeName,
						"bdactor.tree_base", &baseShapeLoadFailed);
				} else {
					FullPathFileName treeName;
					treeName.init(tglPath,aseFileName,".ase");
					// Declared-but-absent higher LODs = stock degradation.
					treeShape[i]->LoadTGMultiShapeFromASE(treeName); // TGL-LOAD-EXEMPT(declared LOD>0 absent = stock degradation; LOD0 is required)
				}

				// Should only be necessary for trees.  Easy to data drive
				treeShape[i]->SetAlphaTest(true);
				treeShape[i]->SetFilter(true);

				if (!i)
					strncpy(treeBaseName, aseFileName, sizeof(treeBaseName) - 1);
			}
			else if (!i)
			{
				treeShape[0] = std::make_unique<TG_TypeMultiShape>();
				tglVerifyShapeLoaded(treeShape[0].get(), -1, "appearance definition", iniName, &baseShapeLoadFailed);
			}
		}
	}
	else
	{
		treeShape[0] = std::make_unique<TG_TypeMultiShape>();
		gosASSERT(treeShape[0] != nullptr);

		if (importSourceBase[0]) {
			// META-FIX design B PART 1: REQUIRED slot — checked import.
			long rc = treeShape[0]->LoadFromFile(importSourceBase); // ASSIMP-TREE-IMPORT-1: opt-in GLB probe
			tglVerifyShapeLoaded(treeShape[0].get(), rc, "bdactor.tree_import",
				importSourceBase, &baseShapeLoadFailed);
		} else {
			FullPathFileName treeName;
			treeName.init(tglPath,aseFileName,".ase");
			// META-FIX design B PART 1: REQUIRED slot — checked load.
			tglLoadShapeChecked(treeShape[0].get(), treeName,
				"bdactor.tree_base", &baseShapeLoadFailed);
		}

		// Should only be necessary for trees.  Easy to data drive
		treeShape[0]->SetAlphaTest(true);
		treeShape[0]->SetFilter(true);

		strncpy(treeBaseName, aseFileName, sizeof(treeBaseName) - 1);
	}

	// MODEL-OVERRIDE dual-shape: render-only override for trees. The stock
	// treeShape[] load above is UNCHANGED (collision authority). On registry
	// hit, load replacement geometry into the separate render shape only.
	treeBaseName[sizeof(treeBaseName) - 1] = 0;
	if (treeBaseName[0])
	{
		// Env-gated discovery trace (see staticProp site). MODEL-OVERRIDE Slice 3.
		if (mc2::gate::get<"MC2_MODOVERRIDE_TRACE">())
			mc2::fmt::print_err("[MODOVERRIDE_TRACE] tree '{}'\n", mc2::fmt::safe(treeBaseName));
		const ModelOverrideRecord* ov =
			ModelOverrideRegistry::instance().resolve("tree", treeBaseName);
        extern bool InEditor;
        const auto& options = mc2::options::current();
        // A pack that lies in mods/ but is not mounted has no textures: its trees must never draw then.
        // Other providers bring their own textures and answer for themselves.
        const bool leavesOn = mc2::options::newTrees(options), packMounted = LookupModOwner("data/tgl/1024/a_canopy_tc1_1.tga") != nullptr;
        const bool newTrees = leavesOn && packMounted;
        if (leavesOn && mc2::canopy::available && !InEditor && ov && (packMounted || !ov->fromTreePack()) &&
            ModelOverrideRegistry::instance().selectedCondition(mc2::canopy::currentMission, treeBaseName).empty())
            canopy = ModelOverrideRegistry::readCanopy(*ov, mc2::canopy::currentMission);
        // The pack holds the kinds that can be drawn from a few shared twigs: five conifers, one broadleaf tree and one oak. They stand in for every other
        // living broadleaf tree at that tree's height. Drawing only: the stock shape keeps its place in the simulation.
        bool standsIn = false;
        if ((!ov || ov->manifestDir == "data/model_overrides") && newTrees && mc2::canopy::available && !InEditor)
            if (const char* standIn = mc2::canopy::standIn(treeBaseName, mc2::canopy::currentMission))
                if (const auto* other = ModelOverrideRegistry::instance().resolve("tree", standIn); other && other->fromTreePack()) {
                    canopy = ModelOverrideRegistry::readCanopy(*other, mc2::canopy::currentMission);
                    if (canopy) { ov = other; standsIn = true; }
                    else mc2::fmt::print_err("[CANOPY_PASS v1] pack tree {} refused, {} keeps its old model\n", standIn, mc2::fmt::safe(treeBaseName));
                }
        // The pack's trees draw only through the leaf pass. Without it the tree falls back to the model the game had before the pack.
        const bool fromTreePack = ov && ov->fromTreePack();
        if (fromTreePack && !canopy && newTrees) mc2::fmt::print_err("[CANOPY_PASS v1] pack tree {} refused, the old model stays\n", mc2::fmt::safe(treeBaseName));
        if (fromTreePack && !canopy) ov = ModelOverrideRegistry::instance().withoutTreePack(*ov);
        const bool treeMakerEligible = !ov || ov->canopyOnly || fromTreePack || ov->manifestDir == "data/model_overrides";
        if (ov && (ov->canopyOnly || (fromTreePack && canopy))) {
            // Reuse the position-based variant choice. Unlike tree maker,
            // the cooked geometry must keep its exact packet coordinates.
            auto add = [&](const ModelOverrideRecord& record,
                           std::shared_ptr<const mc2::canopy::Chain> chain, unsigned weight) {
                if (!chain) return;
                TreeMakerChain variant{};
                variant.weight = weight;
                variant.canopy = std::move(chain);
                for (size_t i = 0; i < variant.shapes.size(); ++i) {
                    const auto& path = i ? record.lods[i-1].sourceRelPath : record.sourceRelPath;
                    auto& shape = variant.shapes[i];
                    shape = std::make_unique<TG_TypeMultiShape>();
                    if (!importOverrideRenderShape(record, path, treeBaseName, "canopy", shape.get())) return;
                    shape->SetAlphaTest(true);
                    shape->SetFilter(true);
                    variant.materials[i] = &record;
                }
                const float stock = treeShape[0]->maxBox.y - treeShape[0]->minBox.y, cooked = variant.shapes[0]->maxBox.y - variant.shapes[0]->minBox.y;
                if (standsIn && stock > 0.f && cooked > 0.f)
                    for (auto& shape : variant.shapes) shape->treeScale = stock / cooked;
                treeMakerChains.push_back(std::move(variant));
            };
            // Weight 16 to 1 per listed poplar: 4 of 20 placements, picked by the same position hash.
            const auto mix = ModelOverrideRegistry::readCanopyMix(*ov, mc2::canopy::currentMission);
            add(*ov, canopy, mix.empty() ? 2 : 16);
            if (!treeMakerChains.empty()) {
                for (const auto& name : mix) {
                    const auto& registry = ModelOverrideRegistry::instance();
                    const auto* other = registry.resolve("tree", name.c_str());
                    if (other && other->manifestDir == ov->manifestDir && other->canopyOnly &&
                        registry.selectedCondition(mc2::canopy::currentMission, other->appearanceName).empty())
                        add(*other, registry.readCanopy(*other, mc2::canopy::currentMission), 1);
                }
                const auto& profile = mc2::canopy::species[canopy->kind];
                for (size_t i = 1; i < 4; ++i) renderLodDistance[i] = float(profile.distances[i-1]);
                if (!profile.alternate.empty()) {
                    const auto& registry = ModelOverrideRegistry::instance();
                    const auto* other = registry.resolve("tree", profile.alternate.data());
                    if (other && other->manifestDir == ov->manifestDir && other->canopyOnly &&
                        registry.selectedCondition(mc2::canopy::currentMission, other->appearanceName).empty())
                        add(*other, registry.readCanopy(*other, mc2::canopy::currentMission), 1);
                }
            } else {
                // An unselected mission must not re-import these as ordinary
                // global overrides when the companion or either switch is off.
                canopy.reset();
                ov = nullptr;
            }
        }
        // Bare wood uses ordinary opaque meshes and needs no leaf pass.
        // As with Tree Maker, the stock shape remains the simulation authority.
        std::vector<ModelOverrideRegistry::TreeMakerVariant> variants;
        if (!ov && leavesOn && !InEditor && !baseShapeLoadFailed)
            variants = ModelOverrideRegistry::instance().resolveSnags(treeBaseName);
        if (!packMounted && !variants.empty() && variants.front().levels[0]->fromTreePack()) variants.clear();
        if (variants.empty() && (!ov || (!canopy && ov->manifestDir == "data/model_overrides")))
            variants = ModelOverrideRegistry::resolveTreeMaker(fileName, treeBaseName, mc2::canopy::currentMission);
        // Tree Maker's broadleaf trees (oversized dark leaves) are never drawn. They still answer the radius question below, so the simulation is unchanged.
        const bool withheld = !variants.empty() && std::string_view(variants.front().levels[0]->appearanceName).starts_with("broadleaf_");
        if (withheld) variants.clear();
        for (const auto& variant : variants) {
            const auto& maker = variant.levels;
            const bool packed = maker[0]->overrideClass == "snag";   // one record holds all four levels
            const bool snag = packed && !maker[0]->appearanceName.starts_with("palm");   // bare wood; the pack's palms keep the crown flags
			std::array<std::unique_ptr<TG_TypeMultiShape>, 4> shapes;
			for (size_t lod = 0; lod < shapes.size(); ++lod) {
				shapes[lod] = std::make_unique<TG_TypeMultiShape>();
				const auto& source = packed && lod ? maker[0]->lods[lod-1].sourceRelPath : maker[lod]->sourceRelPath;
				if (!importOverrideRenderShape(*maker[lod], source, treeBaseName, packed ? "snag" : "tree maker", shapes[lod].get())) {
					shapes[lod].reset();
					break;
				}
				shapes[lod]->SetAlphaTest(!snag);   // bare wood is opaque: with the crown flag a falling dead tree would sway and shade like leaves
				shapes[lod]->SetFilter(true);
			}
			// A missing file must not reroll the surviving variants.
			if (packed && !shapes.back()) {
				treeMakerChains.clear();
				break;
			}
			if (shapes.back()) {
				const float stockHeight = treeShape[0]->maxBox.y - treeShape[0]->minBox.y;
				const float cookedHeight = shapes[0]->maxBox.y - shapes[0]->minBox.y;
				const float scale = stockHeight > 0.0f && cookedHeight > 0.0f ? stockHeight / cookedHeight : 1.0f;
				for (size_t lod = 0; lod < shapes.size(); ++lod) {
					// Scale the complete LOD chain about the placement pivot.
					auto& shape = *shapes[lod];
					for (long i = 0; i < shape.GetNumShapes(); ++i) {
						auto* node = shape.GetTypeNode(i);
						const std::string name = node->getNodeId(), parent = node->getParentId();
						node->InitContentNode(name, parent, node->GetNodeCenter() * scale,
						                      node->GetRelativeNodeCenter() * scale);
						if (node->GetNodeType() == SHAPE_NODE) {
							auto* mesh = static_cast<TG_TypeShape*>(node);
							auto* vertices = mesh->GetTypeVerticesMutable();
							for (int vertex = 0; vertex < mesh->GetNumTypeVertices(); ++vertex)
								vertices[vertex].position *= scale;
						}
					}
					shape.minBox *= scale;
					shape.maxBox *= scale;
					shape.extentRadius *= scale;
					renderLodDistance[lod] = 400.0f * static_cast<float>(lod);
				}
				if (mc2_diag::tagRequested("TREE_MAKER"))
					mc2::fmt::print_err("[TREE_MAKER] {} -> {} stock_height={} remastered_height={} remastered_base={}\n",
						treeBaseName, maker[0]->appearanceName, stockHeight,
						shapes[0]->maxBox.y - shapes[0]->minBox.y, shapes[0]->minBox.y);
                treeMakerChains.push_back({std::move(shapes), maker, variant.weight, {}, snag});
			}
		}
        // The simulation radius pins the stock extent iff the RestoredLeaves-off path would install a Tree Maker chain: never the snag or canopy chain, never the switch.
        {
            bool probeImports = false;
            const bool probe = options.restoredLeaves || withheld;
            if (treeMakerEligible && probe)
                for (const auto& variant : ModelOverrideRegistry::resolveTreeMaker(fileName, treeBaseName, mc2::canopy::currentMission, true)) {
                    bool all = true;
                    for (size_t lod = 0; lod < 4 && all; ++lod) {
                        TG_TypeMultiShape probe;
                        try { all = importOverrideGeometry(*variant.levels[lod], variant.levels[lod]->sourceRelPath, &probe) == 0 && probe.GetNumShapes() > 0; }
                        catch (...) { all = false; }
                    }
                    if (all) { probeImports = true; break; }
                }
            stockPinsRadius = mc2::treebounds::stockPinDecision(probe, treeMakerEligible, !treeMakerChains.empty(), probeImports);
        }
        treeMakerMeshHash = 2166136261u;
        for (unsigned char c : std::string_view(treeBaseName))
            treeMakerMeshHash = (treeMakerMeshHash ^ c) * 16777619u;
		if (treeMakerChains.empty() && ov)
		{
            const std::string conditionName = ModelOverrideRegistry::instance().selectedCondition(mc2::canopy::currentMission, treeBaseName);
            const auto* condition = ov->condition(conditionName);
            const auto& source = condition ? condition->intact.sourceRelPath : ov->sourceRelPath;
            const auto& lods = condition ? condition->intact.lods : ov->lods;
            const auto& damage = condition && condition->destroyed.present() ? condition->destroyed : ov->destroyed;
            auto import = [&](std::string_view path, std::string_view state) {
                auto shape = std::make_unique<TG_TypeMultiShape>();
                if (!importOverrideRenderShape(*ov, path, treeBaseName, state, shape.get())) return std::unique_ptr<TG_TypeMultiShape>{};
                shape->SetAlphaTest(true);
                shape->SetFilter(true);
                return shape;
            };
            auto intact = import(source, "intact");
            if (intact) {
                treeRenderShape[0] = std::move(intact);
                treeRenderShapeLodCount = 1;
                propMaterialSource = ov;
                for (const auto& lod : lods) {
                    if (lod.lod <= 0 || lod.lod >= MAX_TREE_RENDER_LODS || treeRenderShape[lod.lod]) continue;
                    auto shape = import(lod.sourceRelPath, "lod");
                    if (shape) {
                        treeRenderShape[lod.lod] = std::move(shape);
                        lodMaterialSource[lod.lod] = lod.material.get();
                        renderLodDistance[lod.lod] = lod.distance;
                        treeRenderShapeLodCount = std::max(treeRenderShapeLodCount, static_cast<long>(lod.lod + 1));
                    }
                }
                if (damage.present()) treeDmgRenderShape = import(damage.sourceRelPath, "destroyed");
                mc2::fmt::print_err("[MODOVERRIDE] tree '{}': render override applied (condition={} destroyed={})\n",
                    treeBaseName, conditionName.empty() ? "pristine" : conditionName.c_str(), treeDmgRenderShape ? "override" : "stock");
            }

		}
	}

	result = iniFile.seekBlock("TGLDamage");
	if (result == NO_ERR)
	{
		result = iniFile.readIdString("FileName",aseFileName,511);
		if (result != NO_ERR)
		{
			mc2::content::error(mc2::content::Kind::Shape, static_cast<const char*>(iniName), "missing damage FileName");
			aseFileName[0] = '\0';
		}
	
		FullPathFileName dmgName;
		dmgName.init(tglPath,aseFileName,".ase");
	
		treeDmgShape = std::make_unique<TG_TypeMultiShape>();
		gosASSERT(treeDmgShape != nullptr);
		treeDmgShape->LoadTGMultiShapeFromASE(dmgName); // TGL-LOAD-EXEMPT(optional damage shape; GetNumShapes-checked delete-on-fail)

		if (!treeDmgShape->GetNumShapes())
		{
			treeDmgShape.reset();
		}
		else
		{
			// TreeAppearance::setObjStatus probes and loads every damage-shape texture on the destroy frame (cold: 181-626 ms).
			// Probe (memo) and load them here, behind the loading screen, so the destroy swap finds them resident.
			preloadDamageShapeTextures(treeDmgShape.get(), true);
		}
		
	}
	else
	{
		treeDmgShape = nullptr;
	}

	drawnBox = {};
	const auto draws = [&](const std::unique_ptr<TG_TypeMultiShape>& shape) {
		if (!shape) return;
		mc2::DrawnBox box;
		shape->growDrawnBox(box);
		if (box.mn.x > box.mx.x) return;
		const float scale = shape->treeScale;
		drawnBox.mn = glm::min(drawnBox.mn, box.mn * scale);
		drawnBox.mx = glm::max(drawnBox.mx, box.mx * scale);
		drawnBox.part = std::max(drawnBox.part, box.part * scale);
	};
	for (const auto& shape : treeShape) draws(shape);
	for (const auto& shape : treeRenderShape) draws(shape);
	for (const auto& chain : treeMakerChains) for (const auto& shape : chain.shapes) draws(shape);
	draws(treeDmgShape);
	draws(treeDmgRenderShape);
    if (!treeMakerChains.empty() && treeMakerChains.front().varied()) {
        // The any-turn cull already encloses yaw. Include the largest
        // visual stretch without touching the stock collision box.
        drawnBox.mn *= 1.1f;
        drawnBox.mx *= 1.1f;
        drawnBox.part *= 1.1f;
    }
}

const TreeAppearanceType::TreeMakerChain* TreeAppearanceType::chooseTreeMaker(const glm::vec3& position) const
{
    if (treeMakerChains.empty()) return nullptr;
    uint32_t hash = treeMakerMeshHash;
    for (float coordinate : {position.x, position.y})
        hash = (hash ^ std::bit_cast<uint32_t>(coordinate)) * 16777619u;
    hash ^= hash >> 16;
    hash *= 0x7feb352du;
    hash ^= hash >> 15;
    unsigned total = 0;
    for (const auto& chain : treeMakerChains) total += chain.weight;
    unsigned roll = hash % total;
    for (const auto& chain : treeMakerChains) {
        if (roll < chain.weight) return &chain;
        roll -= chain.weight;
    }
    return &treeMakerChains.back();
}

void TreeAppearanceType::registerRenderShapes()
{
    if (!treeMakerChains.empty()) {
        for (const auto& chain : treeMakerChains) {
            std::array<TG_TypeMultiShape*, 4> shapes{};
            std::array<uint64_t, 4> tris{};
            for (size_t lod = 0; lod < shapes.size(); ++lod) {
                shapes[lod] = chain.shapes[lod].get();
                for (long i = 0; i < shapes[lod]->GetNumShapes(); ++i)
                    if (auto* node = shapes[lod]->GetTypeNode(i); node && node->GetNodeType() == SHAPE_NODE)
                        tris[lod] += static_cast<TG_TypeShape*>(node)->GetNumTypeTriangles();
            }
            const size_t levels = chain.canopy ? shapes.size() : propLodCountWithoutBareCross(tris);
            for (size_t lod = 0; lod < levels; ++lod)
                GpuStaticPropBatcher::instance().registerMultiShape(shapes[lod], true, chain.materials[lod], true);
            GpuStaticPropBatcher::instance().registerLodGroup(std::span(shapes).first(levels), renderLodDistance,
                true, lodModelName(chain.materials[0]), chain.canopy);
        }
        GpuStaticPropBatcher::instance().registerMultiShape(treeDmgShape.get(), false, nullptr, true);
        return;
    }
    const bool overridden = treeRenderShapeLodCount > 0;
    const long count = overridden ? treeRenderShapeLodCount : MAX_LODS;
    for (long lod = 0; lod < count; ++lod) {
        GpuStaticPropBatcher::instance().registerMultiShape(getTreeRenderShape(lod), overridden, overridden ? lodMaterial(lod) : nullptr, true);
    }
    if (overridden && treeRenderShapeLodCount > 1) {
        // The batcher re-types each instance to the LOD its main-camera distance selects; instances stay registered as LOD0.
        TG_TypeMultiShape* shapes[MAX_TREE_RENDER_LODS]{};
        float dists[MAX_TREE_RENDER_LODS]{};
        for (long lod = 0; lod < MAX_TREE_RENDER_LODS; ++lod) {
            shapes[lod] = (lod == 0 || treeRenderShape[lod]) ? getTreeRenderShape(lod) : nullptr;
            dists[lod] = renderLodDistance[lod];
        }
        GpuStaticPropBatcher::instance().registerLodGroup(std::span<TG_TypeMultiShape* const>(shapes, MAX_TREE_RENDER_LODS),
            std::span<const float>(dists, MAX_TREE_RENDER_LODS), true, lodModelName(propMaterialSource), canopy);
    }
    GpuStaticPropBatcher::instance().registerMultiShape(getTreeDamageRenderShape(), treeDmgRenderShape != nullptr,
        treeDmgRenderShape ? propMaterialSource : nullptr, true);
}

void TreeAppearanceType::destroy (void)
{
    treeStaticCaches().endMission();
    textureBindings.clear();
    treeDmgRenderShape.reset();
    propMaterialSource = nullptr;
	AppearanceType::destroy();

	for (auto & treeShapeElem : treeShape)
	{
		treeShapeElem.reset();
	}

	for (auto & treeRenderShapeElem : treeRenderShape)
	{
		treeRenderShapeElem.reset();
	}
	treeRenderShapeLodCount = 0;
    treeMakerChains.clear();
    canopy.reset();

	treeDmgShape.reset();
	
}
