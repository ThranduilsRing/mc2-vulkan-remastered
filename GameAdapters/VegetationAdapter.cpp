// GameAdapters/VegetationAdapter.cpp
//
// Vegetation card placement scan and per-frame flush.
// This is a GameAdapters bridge TU: it may reach both game-side headers
// (mclib/) and engine-side headers (GameOS/gameos/).

#include "Platform/DataPath.hpp"
#include "VegetationAdapter.h"
#include "GroundScatter.h" // module boundary (VEGETATION-06.2); GroundScatter.cpp forwards onto this adapter
#include "Platform/ContractProcess.hpp"
#include "vegetation_population_cache.h"
#include "../GameOS/gameos/airfield_wear_table.h"
#include "../GameOS/gameos/load_scope.h"
#include "vegetation_noise.h"
#include "vegetation_clumps.h"
#include "vegetation_preset.h"
#include "vegetation_hardsurface.h"
#include "plant_override.h"
#include "mc2_diag_verbose.h"
#include "Gates/gate.h"
#include "Gates/own/MC2_GRASS_CROWN_THIN.h"
#include "Gates/gate_cold.h"

// Engine side.
#include "gos_vegetation.h"
#include "build_identity.h"
#include "gos_render.h"
#include "../code/render_view.h"

// Game side -- terrain geometry + type queries.
#include "../mclib/terrain.h"
#include "../mclib/terrain_runtime.h"
#include "../mclib/file.h"
// Game side -- terrain type codes (TerrainType enum).
#include "../mclib/dmapdata.h"
// Game side -- MissionMap overlay / water queries.
#include "../mclib/move.h"

// Stuff::Matrix4D (entries[16], column-major) + Stuff::Vector3D.
// Full chain required (matrix.hpp alone creates circular include ordering).
#include "stuff/stuff.hpp"

#include "../../GameOS/gameos/diagnostic_trace.h"

#include <array>
#include <vector>
#include <chrono>
#include <algorithm> // std::max
#include <cstdlib>   // std::getenv, std::atoi
#include <cstdio>    // fprintf, snprintf
#include <cmath>     // sinf, fmodf, fabsf
#include <fstream>
#include "mc2fmt.h"
#include "../code/job_system.h"
#include "../mclib/terrtxm2.h"
#include "Gates/render_options.h"
#include <filesystem>

// ---------------------------------------------------------------------------
// Internal helpers
// ---------------------------------------------------------------------------

// VEG-CEMENT-1: sub-cell hard-surface coverage from the decal/overlay bake
// (GameOS/gameos/gos_terrain_indirect_mine_decal.cpp; C-linkage forwarders).
extern float gos_terrain_indirect_HardSurfaceCoverage(float wx, float wy);
extern std::array<uint8_t, 32> gos_terrain_indirect_HardSurfaceContentDigest();
extern float gos_terrain_indirect_HardSurfaceCoverageReadOnly(float wx, float wy);
extern void  gos_terrain_indirect_HardSurfaceStats(int* alpha, int* pure, int* noImage);
extern void  gos_terrain_indirect_PrepareHardField();

namespace {
using mc2::vegetation::hashf;
using mc2::vegetation::macroZone;

// World-unit spacing between sample points.
// ~5x area density vs 32: (32/14)^2 ≈ 5.2x more grid cells per area.
constexpr float kGridStep = 14.0f;
constexpr float kFieldSlopeFadeDeg = 28.0f, kFieldSlopeCutDeg = 46.0f;   // meadow density 1 -> 0 over this slope range (46 deg = the passability cliff angle)

// ---------------------------------------------------------------------------
// Placement accept/reject helpers
// ---------------------------------------------------------------------------

// Vegetation density tier from terrain material type (getTerrain codes).
// kHard   = absolute no-vegetation: water, cliff, none
// kNone   = hard exclude (kept for 15% fringe logic at borders)
// kSparse = transitional surfaces: dirt, ash, mountain, slimy
// kFull   = vegetated surfaces: grass, moss, forest floor, mud, tundra
enum class VegDensity : int { kHard = -1, kNone = 0, kSparse = 1, kFull = 2 };

// The meadow field is excluded outright only where there is no ground to grow on. A cliff TILE code covers a whole 128 WU
// square whatever the ground does inside it, so it is judged by the slope fade instead.
[[nodiscard]] bool fieldHardTile(int terrainCode) noexcept {
    return terrainCode == MC_BLUEWATER_TYPE || terrainCode == MC_GREEN_WATER_TYPE || terrainCode == MC_NONE_TYPE;
}

// Classify a terrain cell by its actual material type code from getTerrain().
// This is the authoritative classification — it uses what the engine actually
// assigned to each tile, not what color the colormap happens to render.
//
// Material groups are explicit below; numeric terrain IDs belong to dmapdata.h.
[[nodiscard]] VegDensity classifyTerrainType(int terrainCode) noexcept {
    switch (terrainCode) {
        // Water — handled by elevation gate too, belt-and-suspenders.
        case MC_BLUEWATER_TYPE:
        case MC_GREEN_WATER_TYPE:
        // Paved / engineered surfaces — absolutely no vegetation.
        case MC_CLIFF_TYPE:
        case MC_NONE_TYPE:
            return VegDensity::kHard;

        // VEG-CEMENT-1: cement is no longer a per-cell reject. Its visible edge is the
        // decal bake's alpha, so the sub-cell coverage field decides density (smooth
        // falloff + crack weeds). The cell itself is a sparse stand-in.
        case MC_CONCRETE_TYPE:
        case MC_CEMENT2_TYPE:
        case MC_CEMENT3_TYPE:
        case MC_CEMENT4_TYPE:
        case MC_CEMENT5_TYPE:
        case MC_CEMENT6_TYPE:
        case MC_CEMENT7_TYPE:
        case MC_CEMENT8_TYPE:
            return VegDensity::kSparse;

        // Transitional / sparse ground.
        case MC_DIRT_TYPE:
        case MC_ASH_TYPE:
        case MC_MOUNTAIN_TYPE:
        case MC_SLIMY_TYPE:
            return VegDensity::kSparse;

        // Vegetated surfaces.
        case MC_MUD_TYPE:
        case MC_MOSS_TYPE:
        case MC_TUNDRA_TYPE:
        case MC_FORESTFLOOR_TYPE:
        case MC_GRASS_TYPE:
            return VegDensity::kFull;
        default:
            return VegDensity::kSparse; // Unknown/mod materials stay conservative.
    }
}

} // anonymous namespace

// ---------------------------------------------------------------------------
// Adapter implementation
// ---------------------------------------------------------------------------

void GameAdapters::Vegetation::init()
{
    GosVegetation::init();
}

void GameAdapters::Vegetation::shutdown()
{
    GosVegetation::shutdown();
}

void GameAdapters::Vegetation::missionUnloaded()
{
    // Clear GPU instance list.
    GosVegetation::uploadInstances(nullptr, 0);
    if (!mc2::plants::heldByEditor()) mc2::plants::active().reset();
}

namespace {
const std::optional<mc2::vegetation::Digest>& vegetationBuildDigest() {
    static const auto digest = []() -> std::optional<mc2::vegetation::Digest> {
        if (!MC2_BUILD_GIT_SHA[0] || std::string_view(MC2_BUILD_GIT_SHA)=="unknown") return std::nullopt;
        // The deployed engine's compiled fingerprint includes commit and build time.
        if (!MC2_BUILD_GIT_DIRTY)
            return mc2::vegetation::buildIdentity(MC2_BUILD_FP_LITERAL, false);
        const auto path = mc2::platform::CurrentExecutable();
        if (path.empty()) return std::nullopt;
        std::error_code ec;
        const auto size=std::filesystem::file_size(path,ec); if(ec) return std::nullopt;
        const auto modified=std::filesystem::last_write_time(path,ec); if(ec) return std::nullopt;
        return mc2::vegetation::buildIdentity(MC2_BUILD_FP_LITERAL, true, size,
            static_cast<uint64_t>(modified.time_since_epoch().count()));
    }();
    return digest;
}
// data/missions/<stem>.plants through the game's file layers (loose, mod, pack). No file is the normal case: automatic plants.
// A broken, cut-off or newer file also gives automatic plants, with one line that says why; it never stops a load.
std::optional<mc2::plants::Override> readPlantsFile() {
    if (!Terrain::terrainName || !Terrain::terrainName[0]) return std::nullopt;
    const std::string path = "data/missions/" + std::string(Terrain::terrainName) + ".plants";
    if (!fileExists(path.c_str())) return std::nullopt;
    std::string text, reason;
    File file;
    if (file.open(path.c_str()) != NO_ERR) reason = "unreadable";
    else if (const auto length = static_cast<std::size_t>(file.getLength()); length > mc2::plants::kMaxFileBytes) reason = "too_large";
    else {
        text.resize(length);
        if (length && file.read(reinterpret_cast<MemoryPtr>(text.data()), static_cast<long>(length)) != static_cast<long>(length)) reason = "short_read";
    }
    std::optional<mc2::plants::Override> parsed;
    if (reason.empty()) parsed = mc2::plants::parse(text, reason);
    mc2::fmt::print_err("[PLANTS v1] file={} ok={} reason={}\n", path, parsed ? 1 : 0, parsed ? std::string("read") : reason);
    return parsed;
}
}

void GameAdapters::Vegetation::missionLoaded(Terrain* terrain, MissionMap* gameMap)
{
    if (!terrain) return;
    // The hard-ground field is built from the terrain alone, so it does not wait for the plants to be switched on.
    gos_terrain_indirect_PrepareHardField();
    // Painted plant amounts (data/missions/<stem>.plants). The editor holds its unsaved copy; a game load reads the file each time.
    if (!mc2::plants::heldByEditor()) mc2::plants::active() = readPlantsFile();
    const mc2::plants::Override* const plants = mc2::plants::active() ? &*mc2::plants::active() : nullptr;
    if (!GosVegetation::isEnabled()) return;
    GosVegetation::init();  // no-op if already initialized

    const int density = mc2::gate::get<"MC2_VEGETATION_DENSITY">();
    const int maxInst = static_cast<int>(GosVegetation::populationCapacity(static_cast<uint32_t>(mc2::gate::get<"MC2_VEGETATION_MAX">()), Terrain::worldUnitsMapSide));
    if (maxInst == 0) return;

    // Terrain map is square.  mapTopLeft3d is the top-left (max-Y, min-X)
    // corner in world space.  worldUnitsMapSide is the total span.
    // X runs from mapTopLeft3d.x rightward; Y decreases downward (row).
    const float originX = Terrain::mapTopLeft3d.x;
    const float originY = Terrain::mapTopLeft3d.y;   // max world-Y
    const float mapSpan = Terrain::worldUnitsMapSide;
    // The clump grid keeps the 5M-era step: the raised cap is the meadow field's, not more shrubs.
    const float gridStep = mc2::vegetation::placementStep(mapSpan, kGridStep * 1.5f,
                                                        (std::max)(density,44), (std::min)(maxInst, 4750000));

    std::vector<GosVegetation::Instance> instances;


    // Classification uses getTerrain() tile type codes — no pre-built map needed.
    // This is always available as long as mapData is initialized (which it is at
    // missionLoaded time). No fallback required.

    // Placement counters — logged + emitted as VEG_HEALTH JSONL at end.
    int diagCellsTotal = 0;
    int diagOOB = 0, diagHard = 0, diagNotGreen = 0, diagOverlay = 0, diagWater = 0;
    int diagWeeds = 0, diagCoverKept = 0;
    const auto hsT0 = std::chrono::steady_clock::now();
    int hsAlpha = 0, hsPure = 0, hsNoImg = 0;
    gos_terrain_indirect_HardSurfaceStats(&hsAlpha, &hsPure, &hsNoImg);   // builds the field once
    const double hsBuildMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - hsT0).count();
    // Per-instance rejection counters (inside the clump loop).
    int instTriedTotal = 0, instRejWater = 0, instRejHard = 0, instRejNoneFringe = 0,
        instRejOverlay = 0, instRejSlope = 0;

    using namespace mc2::vegetation;
    const uint32_t seed = mapSeed(Terrain::terrainName ? std::string_view(Terrain::terrainName) : std::string_view());
    std::array<ClumpRecipe,4> recipes{{{9,0.30f,0,12},{8,0.25f,-0.15f,8},
                                      {7,0.10f,-0.3f,8},{11,0.4f,0.2f,14}}};
    constexpr std::array<const char*,4> paths{
        "data/vegetation/schemas/grasslands.json", "data/vegetation/schemas/snow.json",
        "data/vegetation/schemas/desert.json", "data/vegetation/schemas/swamp.json"};
    std::optional<FieldRecipe> fieldRecipe;
    // MC2_GROUND_COVER=<name>: a look preset (grass density/height/clumping/colour/wind, rock scatter). Unset = the shipped meadow.
    GroundCover cover;
    // The GroundGrass option's look lives here, not in a preset file: grass in clumps with calm shorter areas, the pebbles' rocks.
    constexpr const char* kGroundGrassCover = R"({"clumps":{"keep":0.0,"woody_keep":0.0},
        "field":{"spacing":5.2,"height":5.0,"gap_below":0.22,"gap_scale":34.0,"height_low":0.55,"height_high":1.3,"ramp_width":0.45,"flowers":0.0},
        "rocks":{"per100":16.0,"min":1.8,"max":4.6,"slope_boost":3.0,"cluster":0.85},"look":{"wind":0.8}})";
    if (const auto presetName = GosVegetation::groundCoverName(); presetName == "ground-grass") {
        cover = readGroundCover(nlohmann::json::parse(kGroundGrassCover));
    } else if (!presetName.empty() &&
        std::all_of(presetName.begin(), presetName.end(), [](char ch) { return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_' || ch == '-'; })) {
        std::ifstream in = mc2::platform::OpenDataStream("data/vegetation/presets/" + presetName + ".json");
        cover = readGroundCover(nlohmann::json::parse(in, nullptr, false));
        if (mc2_diag::tagRequested("GROUND_COVER")) mc2::fmt::print_err("[GROUND_COVER] preset={} loaded={}\n", presetName, cover.active ? 1 : 0);
    }
    GosVegetation::setLook(cover.active ? packLook(cover) : kNeutralLook);
    int woodyPlaced = 0, woodyGated = 0, clumpsGated = 0, woodyThinned = 0;   // shrub/sapling counts for the owner sheet
    for (size_t i = 0; i < paths.size(); ++i) {
        std::ifstream input = mc2::platform::OpenDataStream(paths[i]);
        if (input) {
            const auto doc = nlohmann::json::parse(input,nullptr,false);
            if (const auto recipe = readClumpRecipe(doc)) recipes[i] = *recipe;
            if (i == 0) fieldRecipe = readFieldRecipe(doc);   // only the temperate biome carpets its ground
        }
    }
    if (cover.active) {
        if (fieldRecipe && cover.fieldSpacing > 0.0f) fieldRecipe->spacing = std::clamp(cover.fieldSpacing, 3.0f, 32.0f);
        if (fieldRecipe && cover.fieldHeight > 0.0f) fieldRecipe->height = std::clamp(cover.fieldHeight, 1.0f, 12.0f);
    }
    // Ground grass keeps the player's pebbles: the grass preset carries their rock scatter, dropped when they are off.
    if (GosVegetation::groundGrassActive() && !mc2::options::current().groundPebbles) cover.rocksPer100 = 0.0f;
    GosVegetation::UploadInfo uploadInfo;
    uploadInfo.maxInst = static_cast<uint32_t>(maxInst);
    PopulationRecord record;
    int fieldBlades = 0, fieldSide = 0, fieldGaps = 0, fieldFlowers = 0, rocksPlaced = 0;
    std::array<int*,25> counters{&diagCellsTotal,&diagOOB,&diagHard,&diagNotGreen,&diagOverlay,&diagWater,
        &diagWeeds,&diagCoverKept,&instTriedTotal,&instRejWater,&instRejHard,&instRejNoneFringe,&instRejOverlay,&instRejSlope,
        &woodyPlaced,&woodyGated,&clumpsGated,&woodyThinned,&fieldBlades,&fieldSide,&fieldGaps,&fieldFlowers,&hsAlpha,&hsPure,&hsNoImg};
    const auto keyT0=std::chrono::steady_clock::now();
    Digest source{};
    // Legacy Phong/displacement can read normals/images: conservatively bypass even when their current amplitude is zero.
    const bool legacy=Terrain::terrainTextures2 && (!mc2::options::current().cpuPhongRetire ||
        (Terrain::terrainTextures2->cpuColorMap && Terrain::terrainTextures2->cpuDispAlpha));
    bool eligible=false;
    {
        MC2_LOAD_SCOPE("cook.veg.key");
        const auto& exe=vegetationBuildDigest();
        eligible=cacheAdmission(gameMap!=nullptr,legacy,exe.has_value()) && !cover.active && !plants;   // a preset or painted amounts change placement: such a population never enters the cache
        Digest hsDigest;
        { MC2_LOAD_SCOPE("cook.veg.key.hs"); hsDigest=gos_terrain_indirect_HardSurfaceContentDigest(); }
        uploadInfo.hsHash=fileKey(hsDigest);
        if(eligible) {
            std::vector<uint32_t> types; std::vector<float> elevations; std::vector<uint8_t> masks;
            const auto v=TerrainRuntime::groundHeightView();
            SourceInput in;
            { MC2_LOAD_SCOPE("cook.veg.key.map");
            in.mapName=Terrain::terrainName ? Terrain::terrainName : ""; in.seed=seed;
            in.frame={originX,originY,mapSpan,Terrain::worldUnitsPerVertex,Terrain::oneOverWorldUnitsPerVertex,
                Terrain::waterElevation,gridStep,Terrain::oneOverWorldUnitsMapSide,Terrain::oneOverWorldUnitsPerCell};
            in.grid={static_cast<uint64_t>(Terrain::realVerticesMapSide),static_cast<uint64_t>(Terrain::halfVerticesMapSide),static_cast<uint64_t>(Terrain::verticesBlockSide),
                static_cast<uint64_t>(Terrain::blocksMapSide),1,static_cast<uint64_t>(gameMap->getHeight()),static_cast<uint64_t>(gameMap->getWidth()),static_cast<uint64_t>(v.vertices),static_cast<uint64_t>(density)};
            }
            { MC2_LOAD_SCOPE("cook.veg.key.types");
            types.reserve(static_cast<size_t>(Terrain::realVerticesMapSide)*Terrain::realVerticesMapSide);
            for(long r=0;r<Terrain::realVerticesMapSide;++r) for(long c=0;c<Terrain::realVerticesMapSide;++c)
                types.push_back(static_cast<uint32_t>(terrain->getTerrain(r,c))); }
            { MC2_LOAD_SCOPE("cook.veg.key.heights");
            elevations.reserve(types.size());
            for(long r=0;r<Terrain::realVerticesMapSide;++r) for(long c=0;c<Terrain::realVerticesMapSide;++c)
                elevations.push_back(terrain->getTerrainElevation(r,c)); }
            { MC2_LOAD_SCOPE("cook.veg.key.masks");
            masks.reserve(static_cast<size_t>(gameMap->getHeight())*gameMap->getWidth());
            for(long r=0;r<gameMap->getHeight();++r) for(long c=0;c<gameMap->getWidth();++c) {
                auto& m=gameMap->cellAt(r,c);
                auto bit=[](bool v,int s){ return static_cast<int>(v)<<s; };
                masks.push_back(static_cast<uint8_t>(bit(m.getOffMap(),0) | bit(m.getPassable(),1) | bit(m.getForest(),2) | bit(m.getWall(),3) | bit(static_cast<bool>(m.getGate()),4) | bit(m.getRoad(),5)));
            } }
            // topLeftVertex parity cancels: ((meshOffset-topLeft)&1) XOR (topLeft&1) == meshOffset&1.
            in.types=types; in.elevations=elevations; in.masks=masks;
            in.visible=v.heights;
            in.recipes=recipes; in.field=fieldRecipe; in.hardSurface=hsDigest;
            const auto inputs=serializeSource(in, [](std::string_view name, auto work) {
                mc2::load::Scope scope(mc2::load::entry(name)); work();
            });
            { MC2_LOAD_SCOPE("cook.veg.key.digest"); source=sourceDigest(inputs,*exe); }
            uploadInfo.key=fileKey(source);
        }
    }
    uploadInfo.keyMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-keyT0).count();
    // 160 MiB instances + 2 MiB regions + 1 MiB header rounding; 16 entries <= 2.547 GiB. No aggregate byte budget in cook_cache.
    constexpr mc2cache::CacheKind cacheKind{"veg-",".vpb",16,163ull*1024*1024};
    bool hit=false;
    if(eligible) {
        const auto t=std::chrono::steady_clock::now();
        MC2_LOAD_SCOPE("io.veg.blobRead");
        if(auto bytes=mc2cache::readEntry("cache/veg-population",cacheKind,uploadInfo.key)) {
            if(auto decoded=decode(*bytes,source,maxInst); decoded && GosVegetation::populationStride(decoded->population)==1) {
                record=std::move(*decoded); hit=true;
                for(size_t i=0;i<counters.size();++i) *counters[i]=record.counters[i];
            }
        }
        uploadInfo.readMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count();
    }
    uploadInfo.cache=eligible ? (hit ? "hit" : "miss") : "bypass";
    uploadInfo.reason=eligible ? (hit ? "verified" : "absent_or_invalid") : (cover.active ? "ground_cover_preset" : plants ? "plants_file" : !gameMap ? "editor" : legacy ? "legacy_surface" : "exe_unknown");
    uint64_t clumpCount=0, candidateCells=0;
    double fieldMs=0;
    const auto placeT0=std::chrono::steady_clock::now();
    if(!hit) {
    MC2_LOAD_SCOPE("cook.veg.placement");
    instances.reserve(static_cast<size_t>(maxInst));
    const int side = static_cast<int>(mapSpan/gridStep);
    const long mapSide = static_cast<long>(Terrain::realVerticesMapSide);
    for (int row = 1; row < side-1; ++row) {
        graphics::pump_loading_events();
        for (int col = 1; col < side-1; ++col) {
            ++diagCellsTotal;
            const auto centre = clumpCandidate(col,row,seed);
            const float wx = originX+centre.x*gridStep;
            const float wy = originY-centre.y*gridStep;
            const bool isCentre = clumpCentreAccepted(col,row,seed);
            // Sparse grass singles occupy gaps between layered clumps.
            const bool single = !isCentre || clumpRoll(col,row,seed,110) < 0.12f;
            if (cover.clumpKeep < 1.0f && clumpRoll(col,row,seed,114) >= cover.clumpKeep) { ++diagNotGreen; continue; }
            if (single && clumpRoll(col,row,seed,111) > 0.10f) { ++diagNotGreen; continue; }
            const glm::vec3 pos(wx,wy,0);
            int tr=0,tc=0,sr=0,sc=0;
            terrain->worldToTileCell(pos,tr,tc,sr,sc);
            if (tr<0 || tc<0 || tr>=mapSide || tc>=mapSide) { ++diagOOB; continue; }
            const int code = terrain->getTerrain(tr,tc);
            const auto tier = classifyTerrainType(code);
            if (tier == VegDensity::kHard) { ++diagHard; continue; }
            Biome biome = Biome::Temperate;
            if (code == MC_TUNDRA_TYPE) biome = Biome::Snow;
            else if (code == MC_DIRT_TYPE || code == MC_ASH_TYPE || code == MC_MOUNTAIN_TYPE) biome = Biome::Desert;
            else if (code == MC_MUD_TYPE || code == MC_MOSS_TYPE || code == MC_SLIMY_TYPE) biome = Biome::Swamp;
            // A low-frequency field is a moisture proxy, not a simulation input.
            const float moisture = macroZone(wx+static_cast<float>(seed&4095u),wy,512);
            if (clumpRoll(col,row,seed,112) > (tier == VegDensity::kFull ? 0.9f : 0.4f)*(0.5f+moisture))
                { ++diagNotGreen; continue; }
            glm::vec3 normal;
            const auto clump = makeClump(col,row,seed,recipes[static_cast<size_t>(biome)],
                                          moisture,terrain->getTerrainAngle(pos,&normal),single);
            // Where the meadow field carpets the ground, shrubs and saplings gather under
            // and around the stock trees (owner 2026-11-10); open meadow keeps a rare one.
            // Every biome but snow: mc2_01's stock tile codes put most clumps in other biomes.
            int forestCells = 0;
            if (gameMap) {
                int cr=0,cc=0;
                terrain->worldToCell(pos,cr,cc);
                for (int dr=-3; dr<=3; ++dr) for (int dc=-3; dc<=3; ++dc)
                    if (gameMap->inBounds(cr+dr,cc+dc) && gameMap->cellAt(cr+dr,cc+dc).getForest()) ++forestCells;
            }
            if (fieldRecipe && biome != Biome::Snow && !single && gameMap) {
                if (clumpRoll(col,row,seed,113) > understoryChance(forestCells)) {
                    for (int i=0; i<clump.count; ++i) woodyGated += clump.members[static_cast<size_t>(i)].woody ? 1 : 0;
                    ++clumpsGated; continue;
                }
            }
            for (int i=0; i<clump.count; ++i) {
                if (static_cast<int>(instances.size()) >= maxInst) break;
                const auto& member = clump.members[static_cast<size_t>(i)];
                const float instWx = wx+member.x, instWy = wy+member.y;
                const glm::vec3 instPos(instWx,instWy,0);
                // Painted grass amount (1 = as automatic) acts on grass members only, at each member's own position.
                if (plants && !clumpMemberPainted(member, plants->factor(mc2::plants::Layer::grass, instWx-originX, originY-instWy),
                                                  clumpRoll(col,row,seed,static_cast<uint32_t>(3000+i)))) continue;
                ++instTriedTotal;
                int ir=0,ic=0,isr=0,isc=0;
                terrain->worldToTileCell(instPos,ir,ic,isr,isc);
                if (ir<0 || ic<0 || ir>=mapSide || ic>=mapSide) { ++instRejHard; continue; }
                if (classifyTerrainType(terrain->getTerrain(ir,ic)) == VegDensity::kHard)
                    { ++instRejHard; continue; }
                const float elevation = TerrainRuntime::sampleVisibleGroundHeight(instPos);
                if (!TerrainRuntime::visibleGroundSupports(instPos, member.scale)) { ++instRejSlope; continue; }
                bool occupied = false;
                if (gameMap) {
                    int cr=0,cc=0;
                    terrain->worldToCell(instPos,cr,cc);
                    // Read-only static masks: never alter movement, LOS or RNG.
                    occupied = !gameMap->inBounds(cr,cc) ||
                        clumpStaticOccupied(gameMap->cellAt(cr,cc), fieldRecipe.has_value() && biome != Biome::Snow);
                }
                const float coverage = gos_terrain_indirect_HardSurfaceCoverage(instWx,instWy);
                const float slope = terrain->getTerrainAngle(instPos,&normal);
                if (!clumpSurfaceAllowed(true,elevation<=Terrain::waterElevation,occupied,coverage,slope,member.woody)) {
                    if (elevation<=Terrain::waterElevation) ++instRejWater;
                    else if (occupied || coverage>=0.15f) ++instRejOverlay;
                    else ++instRejSlope;
                    continue;
                }
                const auto salt = static_cast<uint32_t>(150+i*3);
                // Clustered shrub thinning (owner: ~10x fewer); grass members are untouched.
                if (member.woody && biome != Biome::Snow) {
                    const float cluster = macroZone(instWx+371.0f+static_cast<float>(seed&511u), instWy-529.0f, 220.0f);
                    if (clumpRoll(col,row,seed,salt+1000) >= shrubKeepChance(forestCells,cluster,slope)*cover.woodyKeep) { ++woodyThinned; continue; }
                }
                GosVegetation::Instance inst;
                inst.x = instWx-originX-mapSpan*0.5f;
                inst.y = instWy-originY+mapSpan*0.5f;
                inst.z = elevation-0.5f;
                inst.yaw = clumpRoll(col,row,seed,salt)*6.2831853f;
                inst.scale = member.scale;
                unsigned frame = member.frame;
                // Keep two silhouettes per role; snow favours the conifer.
                if (frame>=6 && biome==Biome::Snow && clumpRoll(col,row,seed,salt+1)<0.8f) frame=7;
                const unsigned role = member.woody ? 0u : (clumpRoll(col,row,seed,salt+1)<0.25f ? 1u : 0u);
                inst.atlasFrame = frame | (role<<4u) | (biome==Biome::Snow ? 128u : 0u);
                inst.seed = clumpRoll(col,row,seed,salt+2);
                instances.push_back(inst);
                woodyPlaced += member.woody ? 1 : 0;
            }
        }
    }

    // Meadow field: a stratified carpet of blades over open temperate ground,
    // after the clumps so its budget is exactly the capacity they left.
    clumpCount=instances.size();
    const auto fieldT0 = std::chrono::steady_clock::now();
    if (fieldRecipe) {
        constexpr float kBeachMarginWU = 8.0f;   // keep the shoreline sand bare
        std::vector<std::pair<int,int>> fieldCells;
        std::vector<float> fieldSlopes(static_cast<size_t>(side)*side, 60.0f);
        for (int row = 1; row < side-1; ++row) {
            graphics::pump_loading_events();
            for (int col = 1; col < side-1; ++col) {
                const glm::vec3 pos(originX+(static_cast<float>(col)+0.5f)*gridStep,
                                    originY-(static_cast<float>(row)+0.5f)*gridStep, 0);
                int tr=0,tc=0,sr=0,sc=0;
                terrain->worldToTileCell(pos,tr,tc,sr,sc);
                if (tr<0 || tc<0 || tr>=mapSide || tc>=mapSide) continue;
                const int code = terrain->getTerrain(tr,tc);
                // Every cell gets a slope (also the excluded ones): blades interpolate it, so the steep-ground
                // fade does not follow cell or tile edges.
                {   // visible (smoothed) ground: the gameplay quad's face angle is constant over 128 WU and would end the meadow in quad-sized steps
                    const float h = gridStep*0.5f;
                    const float gx = TerrainRuntime::sampleVisibleGroundHeight(pos+glm::vec3(h,0,0)) - TerrainRuntime::sampleVisibleGroundHeight(pos-glm::vec3(h,0,0));
                    const float gy = TerrainRuntime::sampleVisibleGroundHeight(pos+glm::vec3(0,h,0)) - TerrainRuntime::sampleVisibleGroundHeight(pos-glm::vec3(0,h,0));
                    fieldSlopes[static_cast<size_t>(row)*side+col] = glm::degrees(std::atan(std::sqrt(gx*gx+gy*gy)/(2.0f*h)));
                }
                // Stock tile codes do not separate meadow from sand or rock (mc2_01 reads
                // "sparse" everywhere); the fragment stage drops blades whose root colour
                // is not vegetation. Snow keeps its clumps only.
                if (fieldHardTile(code) || code == MC_TUNDRA_TYPE) continue;
                if (TerrainRuntime::sampleVisibleGroundHeight(pos) <= Terrain::waterElevation+kBeachMarginWU) continue;
                fieldCells.emplace_back(col,row);
            }
        }
        candidateCells=fieldCells.size();
        const long budget = static_cast<long>(maxInst) - static_cast<long>(instances.size());
        // Rocks are placed after the blades: keep room for them in the budget.
        const long rockReserve = cover.rocksPer100 > 0.0f ? std::min(budget/4, static_cast<long>(cover.rocksPer100*(1.0f+cover.satellites)*1.6f*
            static_cast<float>(fieldCells.size())*gridStep*gridStep/10000.0f)) : 0;
        fieldSide = fieldBladeSide(gridStep, fieldRecipe->spacing, budget-rockReserve, static_cast<long>(fieldCells.size()));
        // Terrain-only MOVE rule (shader crBlockedTile): a 128 WU tile whose gameplay rise exceeds 45 degrees.
        const auto terrainBlocked = [&](int r, int c) {
            if (r<0 || c<0 || r+1>=mapSide || c+1>=mapSide) return false;
            const float a=terrain->getTerrainElevation(r,c), b=terrain->getTerrainElevation(r+1,c), cc=terrain->getTerrainElevation(r+1,c+1), d=terrain->getTerrainElevation(r,c+1);
            const float rise = ((r+c)&1)==0 ? std::max({std::abs(a-cc),std::abs(a-b),std::abs(a-d)})
                                            : std::max({std::abs(a-b),std::abs(a-d),std::abs(b-cc),std::abs(b-d)});
            return rise > 90.509668f;
        };
        // Static blockers (props, gates, roads, map edge) exclude the meadow; plain steep ground does not: it is
        // already thinned by the slope fade, and its impassable cells are quad-aligned squares.
        const auto fieldOccupied = [&](const glm::vec3& p) {
            int cr=0,cc=0; terrain->worldToCell(p,cr,cc);
            if (!gameMap->inBounds(cr,cc)) return true;
            auto m = gameMap->cellAt(cr,cc);
            if (m.getOffMap() || m.getWall() || m.getGate() || m.getRoad()) return true;
            if (m.getPassable()) return false;
            int tr=0,tc=0,sr=0,sc=0; terrain->worldToTileCell(p,tr,tc,sr,sc);
            return !terrainBlocked(tr,tc);
        };
        // Ground slope in degrees, bilinear between the cell-centre samples (x right, y down from the map corner).
        const auto slopeAt = [&](float x, float y) {
            const float gx=x/gridStep-0.5f, gy=y/gridStep-0.5f;
            const int c0=std::clamp(static_cast<int>(std::floor(gx)),0,side-2), r0=std::clamp(static_cast<int>(std::floor(gy)),0,side-2);
            const float u=std::clamp(gx-static_cast<float>(c0),0.0f,1.0f), v=std::clamp(gy-static_cast<float>(r0),0.0f,1.0f);
            const auto at=[&](int r,int c){ return fieldSlopes[static_cast<size_t>(r)*side+c]; };
            return (at(r0,c0)*(1-u)+at(r0,c0+1)*u)*(1-v)+(at(r0+1,c0)*(1-u)+at(r0+1,c0+1)*u)*v;
        };
        // Include the old whole-cell cut in the mask: its straight seams need
        // the same broken fringe as the road, shore and terrain-type cuts.
        const FieldEdge edge(mapSpan, [&](float x, float y) {
            const int col=static_cast<int>(x/gridStep), row=static_cast<int>(y/gridStep);
            if (col<0 || row<0 || col>=side || row>=side || slopeAt(x,y)>=kFieldSlopeCutDeg) return true;
            const glm::vec3 pos(originX+x,originY-y,0);
            int tr=0,tc=0,sr=0,sc=0;
            terrain->worldToTileCell(pos,tr,tc,sr,sc);
            if (tr<0 || tc<0 || tr>=mapSide || tc>=mapSide ||
                fieldHardTile(terrain->getTerrain(tr,tc))) return true;
            if (TerrainRuntime::sampleVisibleGroundHeight(pos)<=Terrain::waterElevation+kBeachMarginWU) return true;
            if (gameMap && fieldOccupied(pos)) return true;
            return gos_terrain_indirect_HardSurfaceCoverage(pos.x,pos.y)>=kHardFalloffLo;
        });
        // Finish lazy coverage updates before workers read terrain and static masks.
        (void)gos_terrain_indirect_HardSurfaceCoverage(originX, originY);
        // Closed tree crowns over the ground, 0 to 1: grass thins out there so that the litter shows. One tree alone counts little.
        constexpr float kCrownTexel = 8.0f;   // wu
        const int crownSide = GosVegetation::groundGrassActive() && mc2::gate::get<"MC2_GRASS_CROWN_THIN">() ? std::max(1, static_cast<int>(mapSpan / kCrownTexel)) : 0;
        std::vector<float> crownOpen(static_cast<size_t>(crownSide) * crownSide, 1.0f);
        if (const auto* store = gos_TerrainFieldStore(); store && crownSide > 0) {
            const auto& xy = store->treePositions();
            constexpr float kReach = 90.0f, kPeak = 0.5f;   // wu; the large oaks shade that far
            const int r = static_cast<int>(kReach / kCrownTexel) + 1;
            for (size_t t = 0; t + 1 < xy.size(); t += 2) {
                const float tx = (xy[t] - originX) / kCrownTexel, ty = (originY - xy[t + 1]) / kCrownTexel;
                for (int y = std::max(0, static_cast<int>(ty) - r); y <= std::min(crownSide - 1, static_cast<int>(ty) + r); ++y)
                    for (int x = std::max(0, static_cast<int>(tx) - r); x <= std::min(crownSide - 1, static_cast<int>(tx) + r); ++x) {
                        const float d = std::hypot(static_cast<float>(x) + 0.5f - tx, static_cast<float>(y) + 0.5f - ty) * kCrownTexel / kReach;
                        crownOpen[static_cast<size_t>(y) * crownSide + x] *= 1.0f - kPeak * smoothstep01(0.0f, 1.0f, 1.0f - d * d);
                    }
            }
            mc2::fmt::print_err("[VEGETATION] crowns: {} trees\n", mc2::fmt::as_u32(xy.size() / 2));
        }
        const auto crownAt = [&](float x, float y) {   // x right, y down from the map's corner
            const int cx = static_cast<int>(x / kCrownTexel), cy = static_cast<int>(y / kCrownTexel);
            return cx < 0 || cy < 0 || cx >= crownSide || cy >= crownSide ? 0.0f
                : smoothstep01(0.20f, 0.50f, 1.0f - crownOpen[static_cast<size_t>(cy) * crownSide + cx]);
        };
        struct FieldBatch {
            std::vector<GosVegetation::Instance> instances;
            int gaps = 0, flowers = 0;
        };
        // Fixed batches merge in cell order, preserving upload order and the clump budget.
        const auto field = mc2::jobs::parallel_reduce<FieldBatch>(mc2::jobs::Domain::Render,
            fieldSide ? static_cast<int>(fieldCells.size()) : 0, 64, 12000, {},
            [&](int begin, int end, FieldBatch& batch) {
        batch.instances.reserve(static_cast<size_t>(end-begin)*fieldSide*fieldSide);
        for (int cell = begin; cell < end; ++cell) {
            const auto [col,row] = fieldCells[static_cast<size_t>(cell)];
            for (int j = 0; j < fieldSide*fieldSide; ++j) {
                const auto blade = fieldBlade(col,row,seed,j,fieldSide,gridStep,*fieldRecipe);
                const float bx = originX+static_cast<float>(col)*gridStep+blade.x;
                const float by = originY-static_cast<float>(row)*gridStep+blade.y;
                const glm::vec3 bpos(bx,by,0);
                // Owner ref 3 (2026-11-10, gameplay camera) over ref 2: a fine, even, continuous
                // sward. The 14 WU tuft field keeps only small soft dirt gaps (close-up flavour)
                // and a gentle height swell instead of tall tufts.
                const float tuft = macroZone(bx+static_cast<float>(seed&1023u), by, cover.active ? cover.gapScale : 14.0f);
                float tuftHeight = cover.active ? groundTuftHeight(cover, tuft) : fieldTuftHeight(tuft);
                // Painted grass: below 1 a blade stays with that chance; above 1 the bare gaps close and the sward stands up to a
                // quarter higher. The blade count of a cell is fixed by the map's budget, so "double" cannot add blades.
                const float grassPaint = plants ? plants->factor(mc2::plants::Layer::grass, bx-originX, originY-by) : 1.0f;
                if (grassPaint < 1.0f && hashf(bx*0.59f+83.0f,by*1.43f-61.0f) >= grassPaint) continue;
                if (grassPaint > 1.0f) {
                    if (tuftHeight <= 0.0f && hashf(bx*0.77f-47.0f,by*0.53f+29.0f) < grassPaint-1.0f) tuftHeight = cover.active ? cover.heightLow : 0.85f;
                    tuftHeight *= 1.0f + 0.25f*(grassPaint-1.0f);
                }
                if (tuftHeight <= 0.0f) { ++batch.gaps; continue; }
                if (cover.fieldKeep < 1.0f && hashf(bx*0.73f+19.0f,by*1.11f-5.0f) >= cover.fieldKeep) continue;
                const bool flower = macroZone(bx+911.0f, by-377.0f+static_cast<float>(seed&2047u), 45.0f) > 0.74f &&
                                    blade.seed < 0.4f*cover.flowers;
                int ir=0,ic=0,isr=0,isc=0;
                terrain->worldToTileCell(bpos,ir,ic,isr,isc);
                if (ir<0 || ic<0 || ir>=mapSide || ic>=mapSide || fieldHardTile(terrain->getTerrain(ir,ic))) continue;
                // Density falls off with this blade's own slope and reaches zero where the impassable-cell cut starts, so the
                // cut (cell and tile aligned squares) lies in bare ground instead of ending the meadow in a hard step.
                const float slope = slopeAt(bx-originX, originY-by);
                if (hashf(bx*1.37f+53.0f,by*0.91f-17.0f) >= 1.0f - smoothstep01(kFieldSlopeFadeDeg,kFieldSlopeCutDeg,slope)) continue;
                const float elevation = TerrainRuntime::sampleVisibleGroundHeight(bpos);
                if (!TerrainRuntime::visibleGroundSupports(bpos, blade.scale*2.0f)) continue;
                const bool occupied = gameMap && fieldOccupied(bpos);
                const float coverage = gos_terrain_indirect_HardSurfaceCoverageReadOnly(bx,by);
                if (!clumpSurfaceAllowed(true,elevation<=Terrain::waterElevation+kBeachMarginWU,
                                         occupied,coverage,slope,false)) continue;
                const float edgeProbability = fieldEdgeProbability(edge.distance(bx-originX,originY-by),
                    macroZone(bx+173.0f,by-319.0f,12.0f));
                GosVegetation::Instance inst;
                inst.x = bx-originX-mapSpan*0.5f;
                inst.y = by-originY+mapSpan*0.5f;
                inst.z = elevation-0.5f;
                inst.yaw = blade.yaw;
                inst.scale = blade.scale * (flower ? 0.55f : tuftHeight);   // flowers sit on short stalks
                // role 0: the shader bends field blades downwind; bit 2 = white wildflower heads.
                inst.atlasFrame = blade.frame | (flower ? kFieldFlowerBit : 0u);
                if (GosVegetation::groundGrassActive() && gameMap) {   // no flowers in this mode: their bit marks tufts near trees
                    int cr=0,cc=0,trees=0; terrain->worldToCell(bpos,cr,cc);
                    for (int dr=-1; dr<=1; ++dr) for (int dc=-1; dc<=1; ++dc)
                        trees += gameMap->inBounds(cr+dr,cc+dc) && gameMap->cellAt(cr+dr,cc+dc).getForest() ? (dr==0 && dc==0 ? 3 : 1) : 0;
                    if (hashf(bx*0.61f+7.0f,by*0.83f+29.0f)*4.0f < static_cast<float>(trees)) inst.atlasFrame |= kFieldFlowerBit;
                    // Tufts have no card picture: their two frame bits carry the crown cover in thirds, rounded at random.
                    const float thirds = crownAt(bx-originX, originY-by)*3.0f + hashf(bx*0.47f-3.0f,by*0.67f+13.0f);
                    inst.atlasFrame = (inst.atlasFrame & ~3u) | static_cast<uint32_t>(std::clamp(static_cast<int>(thirds), 0, 3));
                }
                inst.atlasFrame |= fieldEdgeRole(edgeProbability,hashf(bx+71.0f,by-137.0f));
                batch.flowers += flower ? 1 : 0;
                inst.seed = blade.seed;
                batch.instances.push_back(inst);
            }
        }
            }, [&](FieldBatch& total, const FieldBatch& batch) {
                instances.insert(instances.end(), batch.instances.begin(), batch.instances.end());
                fieldBlades += static_cast<int>(batch.instances.size());
                total.gaps += batch.gaps;
                total.flowers += batch.flowers;
            });
        fieldGaps = field.gaps;
        fieldFlowers = field.flowers;
        if (GosVegetation::groundGrassActive() && mc2airfield::active() && gameMap && mc2::options::terrainLadder(8) && !mc2::options::current().stockOverlayConcrete) {   // the ground draws its cracks under the same switches
            using namespace mc2airfield;
            // Weeds of the abandoned airfield, only where the ground's own wear mask opens the paving. In a joint or crack: rows of
            // small tufts with gaps; larger ones only where the ground is open all around. Units: 5 = 1 m.
            constexpr float kStep = 1.6f, kAround = 2.6f;
            const mc2airfield::Table& table = mc2airfield::airfieldTable();
            const size_t before = instances.size();
            // The drawn joints and cracks, 512 x 512 at 1 wu, two bytes: straw lying in the gap, distance to its line (.5 + wu / 8).
            // Pad and asphalt have their own; the mapping is the ground shader's. Without the files the wear mask alone decides.
            constexpr int kEdge = 512;
            std::array<std::vector<char>, 2> gaps;
            for (size_t n = 0; n < 2; ++n) {
                gaps[n].resize(static_cast<size_t>(kEdge) * kEdge * 2);
                auto in = mc2::platform::OpenDataStream(n ? "data/terrain_layers/airfield_cracks_road.raw" : "data/terrain_layers/airfield_cracks_pad.raw", std::ios::binary);
                if (!in.read(gaps[n].data(), static_cast<std::streamsize>(gaps[n].size()))) gaps[n].clear();
            }
            const bool drawnGaps = !gaps[0].empty() && !gaps[1].empty();
            const auto gapGrass = [&](float x, float y) {
                // The ground shader's mapping (cdCracks in terrain/concrete_detail.slang): asphalt follows its run, a pad block of 256 is shifted by whole slabs.
                const bool rect = awRunway(x, y), run = rect ? awAsphalt(x, y) > 0.0f : awStrip(x, y);
                float u = x, v = y;
                if (run && awRunwayEast(x, y) && !awAlongNorth(x, y)) { u = y + 577.0f; v = x; }
                else if (run) u = awRunwayNorth(x, y) ? x - 3518.0f : x + 128.0f;
                else {
                    const int bx = static_cast<int>(std::floor(x / 256.0f)), by = static_cast<int>(std::floor(y / 256.0f));
                    u += std::floor(awHash(bx, by, 130) * 16.0f) * 32.0f; v += std::floor(awHash(bx, by, 131) * 16.0f) * 32.0f;
                }
                const size_t at = (static_cast<size_t>(static_cast<int>(std::floor(v)) & (kEdge - 1)) * kEdge + static_cast<size_t>(static_cast<int>(std::floor(u)) & (kEdge - 1))) * 2;
                const auto& texel = gaps[run ? 1 : 0];
                const float straw = static_cast<uint8_t>(texel[at]) / 255.0f, away = (static_cast<uint8_t>(texel[at + 1]) / 255.0f - 0.5f) * 8.0f;
                float open = smoothstep01(0.03f, 0.18f, straw) * (1.0f - smoothstep01(0.9f, 1.8f, away));
                if (!run) {   // no weeds where the ground no longer draws the slab joint (padJoint in concrete_detail.slang)
                    const float joint = std::min(std::abs(x - std::floor(x / 32.0f + 0.5f) * 32.0f), std::abs(y - std::floor(y / 32.0f + 0.5f) * 32.0f));
                    if (joint < 2.5f) open *= awMix(1.0f, awPadVis(x, y), awSat((2.5f - joint) / 0.8f));
                }
                return open;
            };
            // 1 beside trees, 0 from about 45 m on: the paving is mostly whole in the open and overgrown toward the woods.
            const auto nearTrees = [&](const glm::vec3& at) {
                constexpr int kReach = 5;
                int row = 0, col = 0, best = kReach * kReach + 1; terrain->worldToCell(at, row, col);
                for (int dr = -kReach; dr <= kReach; ++dr) for (int dc = -kReach; dc <= kReach; ++dc)
                    if (dr*dr + dc*dc < best && gameMap->inBounds(row + dr, col + dc) && gameMap->cellAt(row + dr, col + dc).getForest()) best = dr*dr + dc*dc;
                return 1.0f - smoothstep01(1.0f, static_cast<float>(kReach), std::sqrt(static_cast<float>(best)));
            };
            size_t inGaps = 0;
            const int cells = table.words.size() == static_cast<size_t>(AW_NX) * AW_NY ? AW_NX * AW_NY : 0;   // no table without the mission's paving
            for (int c = 0; c < cells; ++c) {
                if ((table.words[static_cast<size_t>(c)] & 0x0F0F0F0Fu) == 0) continue;   // no paving in this cell
                for (int k = 0; k < 25 && static_cast<int>(instances.size()) < maxInst; ++k) {
                    const float x = AW_X0 + (c % AW_NX) * AW_CELL + (k % 5) * kStep, y = AW_Y0 + (c / AW_NX) * AW_CELL + (k / 5) * kStep;
                    const float wx = x + kStep*hashf(x*0.71f+3.0f, y*0.57f-11.0f), wy = y + kStep*hashf(x*0.43f-29.0f, y*0.83f+5.0f);
                    // The weeds in the paving are grass too: painted out with it (no effect above "as automatic").
                    if (plants && hashf(wx*0.67f+19.0f, wy*1.09f-37.0f) >= plants->factor(mc2::plants::Layer::grass, wx-originX, originY-wy)) continue;
                    const AirfieldWear wear = mc2airfield::airfieldAt(wx, wy);
                    const float worn = drawnGaps ? wear.grass * wear.gone : wear.grass;   // whole slabs carry weeds only in their gaps
                    const float gap = drawnGaps ? gapGrass(wx, wy) : 0.0f;
                    if (std::max(worn, gap) < 0.35f || (!drawnGaps && awNoise(wx, wy, 11.0f, 313) < 0.42f)) continue;   // the gaps in a row
                    float open = 1.0f;
                    for (int n = 0; n < 4; ++n)
                        open = std::min(open, mc2airfield::airfieldAt(wx + (n == 0 ? kAround : n == 1 ? -kAround : 0.0f), wy + (n == 2 ? kAround : n == 3 ? -kAround : 0.0f)).grass);
                    open = smoothstep01(0.25f, 0.7f, open) * (drawnGaps ? wear.gone : 1.0f);
                    const float grass = drawnGaps ? std::max(gap, worn * open) : worn;   // where the ground draws its gaps, only they and broken ground carry weeds
                    if (grass < 0.35f) continue;
                    const float share = drawnGaps ? 0.45f + 0.85f * nearTrees(glm::vec3(wx, wy, 0)) : 0.75f;
                    if (hashf(wx*1.31f+41.0f, wy*0.97f-23.0f) >= grass * std::max(share - 0.55f*open, 0.2f)) continue;   // large tufts stand further apart
                    if (gos_terrain_indirect_HardSurfaceCoverageReadOnly(wx, wy) < kHardFalloffLo) continue;   // open ground has its own grass
                    const glm::vec3 pos(wx, wy, 0);
                    if (fieldOccupied(pos)) continue;
                    const float size = hashf(wx*0.19f+7.0f, wy*0.29f);
                    GosVegetation::Instance inst;
                    inst.x = wx-originX-mapSpan*0.5f;
                    inst.y = wy-originY+mapSpan*0.5f;
                    inst.z = TerrainRuntime::sampleVisibleGroundHeight(pos)-0.05f;
                    inst.yaw = hashf(wx*0.37f, wy*0.53f)*6.2831853f;
                    inst.scale = (drawnGaps ? 0.7f : 1.0f) + 2.0f*size*size*size + open*(0.8f + 3.2f*size*size);
                    inst.atlasFrame = 8u | kWeedFlagBit;
                    inst.seed = hashf(wx*0.91f-13.0f, wy*1.17f+31.0f);
                    instances.push_back(inst);
                    inGaps += gap > worn * open ? 1 : 0;
                }
            }
            mc2::fmt::print_err("[AIRFIELD] weeds placed: {} in drawn gaps: {} files={}\n", mc2::fmt::as_u32(instances.size()-before), mc2::fmt::as_u32(inGaps), drawnGaps ? 1 : 0);
        }
        if (cover.rocksPer100 > 0.0f) {
            // Rocks: expected count per placement cell from the preset density, clustered by a coarse noise field and boosted on slopes;
            // each rock passes the same water, road, building and cliff tests as a blade. Boulders may carry pebble satellites.
            const float cellArea = gridStep*gridStep/10000.0f;
            const auto tryRock = [&](int col, int row, float rx, float ry, float radius, unsigned type, float rseed) {
                if (static_cast<int>(instances.size()) >= maxInst) return;
                const glm::vec3 rpos(originX+static_cast<float>(col)*gridStep+rx, originY-static_cast<float>(row)*gridStep+ry, 0);
                int ir=0,ic=0,isr=0,isc=0;
                terrain->worldToTileCell(rpos,ir,ic,isr,isc);
                if (ir<0 || ic<0 || ir>=mapSide || ic>=mapSide || fieldHardTile(terrain->getTerrain(ir,ic))) return;
                const float elevation = TerrainRuntime::sampleVisibleGroundHeight(rpos);
                if (elevation <= Terrain::waterElevation+kBeachMarginWU*0.5f) return;
                if (gameMap && fieldOccupied(rpos)) return;
                if (gos_terrain_indirect_HardSurfaceCoverageReadOnly(rpos.x,rpos.y) >= kHardFalloffLo) return;
                if (slopeAt(rpos.x-originX, originY-rpos.y) > 58.0f) return;
                GosVegetation::Instance inst;
                inst.x = rpos.x-originX-mapSpan*0.5f;
                inst.y = rpos.y-originY+mapSpan*0.5f;
                inst.z = elevation;
                inst.yaw = hashf(rpos.x*0.37f,rpos.y*0.53f)*6.2831853f;
                inst.scale = radius;
                inst.atlasFrame = kRockFrame | type;
                inst.seed = rseed;
                instances.push_back(inst);
                ++rocksPlaced;
            };
            for (const auto& [col,row] : fieldCells) {
                const float cx = originX+(static_cast<float>(col)+0.5f)*gridStep, cy = originY-(static_cast<float>(row)+0.5f)*gridStep;
                const float patch = macroZone(cx+613.0f+static_cast<float>(seed&511u), cy-211.0f, 90.0f);
                const float c = cover.rockCluster;
                const float clustered = std::clamp((patch-0.50f)/0.25f, 0.0f, 1.0f);
                const float slopeFactor = 1.0f + cover.slopeBoost*smoothstep01(8.0f,30.0f,fieldSlopes[static_cast<size_t>(row)*side+col]);
                const float expected = cover.rocksPer100*cellArea*slopeFactor*((1.0f-c)+c*3.0f*clustered);
                int n = static_cast<int>(expected);
                if (clumpRoll(col,row,seed,400) < expected-static_cast<float>(n)) ++n;
                for (int k = 0; k < n; ++k) {
                    const auto salt = static_cast<uint32_t>(410+k*16);
                    const float rx = clumpRoll(col,row,seed,salt)*gridStep, ry = -clumpRoll(col,row,seed,salt+1)*gridStep;
                    const bool boulder = clumpRoll(col,row,seed,salt+2) < cover.boulderChance;
                    const float u = clumpRoll(col,row,seed,salt+3);
                    const float radius = boulder ? cover.boulderMin+(cover.boulderMax-cover.boulderMin)*u
                                                 : cover.rockMin+(cover.rockMax-cover.rockMin)*u*u;   // most rocks small
                    const unsigned type = static_cast<unsigned>(clumpRoll(col,row,seed,salt+4)*4.0f);
                    const float rseed = clumpRoll(col,row,seed,salt+5);
                    tryRock(col,row,rx,ry,radius,type,rseed);
                    if (!boulder) continue;
                    const int sats = static_cast<int>(cover.satellites*(0.5f+clumpRoll(col,row,seed,salt+6)));
                    for (int s = 0; s < sats; ++s) {
                        const auto ss = salt+7+static_cast<uint32_t>(s)*3;
                        const float ang = clumpRoll(col,row,seed,ss)*6.2831853f, dist = radius*(1.2f+1.6f*clumpRoll(col,row,seed,ss+1));
                        tryRock(col,row,rx+std::cos(ang)*dist,ry+std::sin(ang)*dist,
                                cover.rockMin+(cover.rockMax-cover.rockMin)*clumpRoll(col,row,seed,ss+2),
                                static_cast<unsigned>(clumpRoll(col,row,seed,ss+2)*4.0f), clumpRoll(col,row,seed,ss+2)*0.99f);
                    }
                }
            }
        }
    }
    fieldMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - fieldT0).count();
    uploadInfo.placeMs = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now()-placeT0).count();
    }
    if(!hit) {
        const auto t=std::chrono::steady_clock::now();
        { MC2_LOAD_SCOPE("cook.veg.build"); record.population=GosVegetation::buildResidentPopulation(instances); }
        uploadInfo.buildMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count();
        if(clumpCount>=static_cast<uint64_t>(maxInst) || record.population.stride!=1) { uploadInfo.cache="bypass"; uploadInfo.reason=record.population.stride!=1 ? "stride" : "clump_cap"; }
        for(size_t i=0;i<counters.size();++i) record.counters[i]=*counters[i];
    }
    GosVegetation::uploadPopulation(record.population,&uploadInfo,[&] {
        if(hit || !eligible || record.population.stride!=1) return;
        const uint32_t k0=fieldRecipe ? static_cast<uint32_t>(std::clamp(static_cast<int>(std::lround(gridStep/fieldRecipe->spacing)),0,8)) : 0;
        const auto interval=capacityInterval(clumpCount,candidateCells,fieldSide,k0,maxInst);
        if(!interval) return;
        record.interval=*interval;
        const auto t=std::chrono::steady_clock::now();
        { MC2_LOAD_SCOPE("io.veg.blobWrite"); mc2cache::writeEntry("cache/veg-population",cacheKind,uploadInfo.key,encode(record,source)); }
        uploadInfo.writeMs=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-t).count();
    });
    MC2_DIAGFE(stderr,
        "[VEG v3] field blades=%d side=%d gaps=%d flowers=%d ms=%.1f shrubs_placed=%d shrubs_moved_off_meadow=%d clumps_gated=%d shrubs_thinned=%d rocks=%d\n",
        fieldBlades, fieldSide, fieldGaps, fieldFlowers, fieldMs, woodyPlaced, woodyGated, clumpsGated, woodyThinned, rocksPlaced);

    const unsigned instCount = static_cast<unsigned>(hit ? record.population.instances.size() : instances.size());

    // Always log: needed to diagnose zero-instance cases without re-running.
    MC2_DIAGFE(stderr,
        "[VEG v3] placement_health cells_total=%d oob=%d terrain_type_reject=%d "
        "water=%d density=%d overlay=%d instances=%u max=%d mapSpan=%.0f waterElev=%.2f "
        "hs_reject=%d hs_weeds=%d hs_cover_kept=%d hs_tiles_alpha=%d hs_tiles_pure=%d hs_tiles_noimg=%d hs_build_ms=%.2f\n",
        diagCellsTotal, diagOOB, diagHard,
        diagWater, diagNotGreen, diagOverlay,
        instCount, maxInst, static_cast<double>(mapSpan),
        static_cast<double>(Terrain::waterElevation),
        instRejOverlay, diagWeeds, diagCoverKept, hsAlpha, hsPure, hsNoImg, hsBuildMs);
    fflush(stderr);

    // Structured VEG_HEALTH JSONL placement event (MCP-queryable).
    {
        char dataJson[512];
        mc2::fmt::to_buf(dataJson, "{{\"event\":\"placement_health\",\"cells_total\":{:d},\"reject_oob\":{:d},\"reject_terrain_type\":{:d},\"reject_water\":{:d},\"reject_density\":{:d},\"reject_overlay\":{:d},\"instances_generated\":{:d},\"max_instances\":{:d},\"classifier\":\"terrain_type\"}}", mc2::fmt::as_i32(diagCellsTotal), mc2::fmt::as_i32(diagOOB), mc2::fmt::as_i32(diagHard), mc2::fmt::as_i32(diagWater), mc2::fmt::as_i32(diagNotGreen), mc2::fmt::as_i32(diagOverlay), mc2::fmt::as_u32(instCount), mc2::fmt::as_i32(maxInst));
        mc2_diag::writeEvent("VEGETATION", 1, 0, dataJson);
    }

    // Sample elevation range to understand water/terrain relationship.
    float elevMin = 1e30f, elevMax = -1e30f;
    {
        const float stepX = mapSpan / 40.0f;
        const float stepY = mapSpan / 40.0f;
        for (int si = 0; si < 40; ++si) {
            for (int sj = 0; sj < 40; ++sj) {
                const float sx = originX + stepX * (si + 0.5f);
                const float sy = originY - stepY * (sj + 0.5f);
                const glm::vec3 sp(sx, sy, 0.0f);
                const float e = terrain->getTerrainElevation(sp);
                elevMin = std::min(elevMin, e);
                elevMax = std::max(elevMax, e);
            }
        }
    }

    // Also write to a file so we can read it without console access.
    if (FILE* diagF = fopen("veg_diag.txt", "w")) {
        mc2::fmt::print(diagF, "[VEG v3] placement_health cells_total={:d} oob={:d} terrain_type_reject={:d} water={:d} density={:d} overlay={:d} instances={:d} max={:d} mapSpan={:.0f} waterElev={:.2f} elevRange={:.2f}..{:.2f}\n", mc2::fmt::as_i32(diagCellsTotal), mc2::fmt::as_i32(diagOOB), mc2::fmt::as_i32(diagHard), mc2::fmt::as_i32(diagWater), mc2::fmt::as_i32(diagNotGreen), mc2::fmt::as_i32(diagOverlay), mc2::fmt::as_u32(instCount), mc2::fmt::as_i32(maxInst), static_cast<double>(mapSpan), static_cast<double>(Terrain::waterElevation), static_cast<double>(elevMin), static_cast<double>(elevMax));
        mc2::fmt::print(diagF, "[VEG v3] per_inst tried={:d} rej_water={:d} rej_hard={:d} rej_none_fringe={:d} rej_overlay={:d} rej_slope={:d} passed={:d} hs_weeds={:d} hs_cover_kept={:d} hs_tiles_alpha={:d} hs_tiles_pure={:d} hs_tiles_noimg={:d} hs_build_ms={:.2f}\n", mc2::fmt::as_i32(instTriedTotal), mc2::fmt::as_i32(instRejWater), mc2::fmt::as_i32(instRejHard), mc2::fmt::as_i32(instRejNoneFringe), mc2::fmt::as_i32(instRejOverlay), mc2::fmt::as_i32(instRejSlope), mc2::fmt::as_u32(instCount), mc2::fmt::as_i32(diagWeeds), mc2::fmt::as_i32(diagCoverKept), mc2::fmt::as_i32(hsAlpha), mc2::fmt::as_i32(hsPure), mc2::fmt::as_i32(hsNoImg), hsBuildMs);
        // 5x5 terrain-type classification grid (rows: N..S, cols: W..E).
        mc2::fmt::print(diagF, "[VEG v3] terrain_type_class_grid 5x5 (row=N..S col=W..E): F=full S=sparse H=hard\n");
        for (int gr = 0; gr < 5; ++gr) {
            const float gy = originY - mapSpan * ((gr + 0.5f) / 5.0f);
            for (int gc = 0; gc < 5; ++gc) {
                const float gx = originX + mapSpan * ((gc + 0.5f) / 5.0f);
                const float ge = terrain->getTerrainElevation(glm::vec3(gx, gy, 0.0f));
                int gTR = 0, gTC = 0, gSR = 0, gSC = 0;
                terrain->worldToTileCell(glm::vec3(gx, gy, 0.0f), gTR, gTC, gSR, gSC);
                const long gMapSide = static_cast<long>(Terrain::realVerticesMapSide);
                VegDensity gvd = VegDensity::kHard;
                if (gTR >= 0 && gTC >= 0 && gTR < gMapSide && gTC < gMapSide) {
                    gvd = classifyTerrainType(terrain->getTerrain(gTR, gTC));
                }
                const char cls = (gvd == VegDensity::kFull) ? 'F'
                               : (gvd == VegDensity::kSparse) ? 'S' : 'H';
                mc2::fmt::print(diagF, "  [{:d},{:d}] class={:c} elev={:.1f}\n", mc2::fmt::as_i32(gr), mc2::fmt::as_i32(gc), mc2::fmt::as_char(cls), static_cast<double>(ge));
            }
        }
        fclose(diagF);
    }
}

void GameAdapters::Vegetation::flush(const float* terrainLightDir_4f, float time,
                                     float camChunkX, float camChunkY, float camChunkZ)
{
    if (!GosVegetation::isEnabled()) return;

    // Build per-block LOD visibility from terrain chunk metadata and upload to SSBO.
    // The SSBO tells the vertex shader which blocks to cull (0) or draw at LOD1 (1) or LOD0 (2).
    const int chunkSide  = Terrain::s_terrainChunkSide;
    const int blockCount = chunkSide * chunkSide;
    int diagLod0 = 0, diagLod1 = 0, diagCulled = 0;
    if (blockCount > 0 && Terrain::s_blockMeta) {
        static thread_local std::vector<uint32_t> s_visBuffer;
        s_visBuffer.resize(static_cast<size_t>(blockCount));
        for (int i = 0; i < blockCount; ++i) {
            // Never cull to 0u — inFrustum toggles on edge blocks each frame causing
            // single-frame flashes.  GPU clips off-screen verts automatically.
            const int lod = static_cast<int>(Terrain::s_blockMeta[i].lodLevel);
            s_visBuffer[i] = (lod <= 1) ? 2u : 1u;
            if (s_visBuffer[i] == 2u) ++diagLod0;
            else if (s_visBuffer[i] == 1u) ++diagLod1;
            else ++diagCulled;
        }
        GosVegetation::setBlockVisibility(s_visBuffer.data(),
                                          static_cast<uint32_t>(blockCount));
    }

    // Snapshot values: no live sim reads while the next tick is in flight.
    static thread_local std::vector<GosVegetation::Footprint> footprints;
    footprints.clear();
    const float halfMap = Terrain::worldUnitsMapSide * 0.5f;
    for (const auto& unit : mc2::render_view::list().movers) {
        using mc2::render_view::Mode;
        if (unit.value[0] <= 0.0f || (unit.mode != Mode::Full && unit.mode != Mode::Own && unit.mode != Mode::Fade)) continue;
        const auto addFoot = [&](const glm::vec3& foot) {
            footprints.push_back({foot.x - Terrain::mapTopLeft3d.x - halfMap,
                                  foot.y - Terrain::mapTopLeft3d.y + halfMap, unit.value[0], 0.0f});
        };
        if (unit.groundFeet.empty()) addFoot(unit.position); // ground vehicles
        else for (const auto& foot : unit.groundFeet) addFoot(foot);
    }
    GosVegetation::setUnitFootprints(footprints);

    // Emit first-frame draw_health event (MCP-queryable).
    static int s_flushCallCount = 0;
    if (++s_flushCallCount == 1 && mc2_diag::tagEnabled("VEGETATION")) {
        char dataJson[512];
        mc2::fmt::to_buf(dataJson, "{{\"event\":\"draw_health\",\"flush_called\":true,\"instances\":{:d},\"terrain_blocks\":{:d},\"lod0_blocks\":{:d},\"lod1_blocks\":{:d},\"culled_blocks\":{:d}}}", mc2::fmt::as_u32(GosVegetation::instanceCount()), mc2::fmt::as_i32(blockCount), mc2::fmt::as_i32(diagLod0), mc2::fmt::as_i32(diagLod1), mc2::fmt::as_i32(diagCulled));
        mc2_diag::writeEvent("VEGETATION", 1, 0, dataJson);
    }

    GosVegetation::flush(
        terrainLightDir_4f[0], terrainLightDir_4f[1],
        terrainLightDir_4f[2], terrainLightDir_4f[3],
        time,
        camChunkX, camChunkY, camChunkZ,
        Terrain::worldUnitsMapSide * 0.5f,
        Terrain::worldUnitsBlockSide,
        chunkSide);
}
