// model_override_registry.h -- render-only model overrides from model_overrides/models.json.
// Engine-independent parse (no TG_*/GameOS deps). Records are keyed by "<class>:<appearanceName>";
// renderOnly must be true and fallback "stock". Invalid entries are logged and dropped, never fatal.
//
// A record carries what tools/content_pipeline/package.py cooks: the intact LOD chain, an optional
// destroyed chain (the engine renders it when the building is destroyed; collision and passability
// stay stock), condition variants (pristine is the record itself; worn/abandoned are opt-in per
// mission via conditions.json) and per-slot authored material inputs (materials v1/v2).
// Every mounted mod's models.json merges in VFS priority order (lowest first, later wins).
#pragma once

#include <array>
#include "mc2_czstring.h"
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// Authored material inputs for one slot. Base colour stays the GLB's texture (stock or authored).
struct ModelOverrideMaterial {
    uint32_t slot = 0;
    bool doubleSided = false;
    uint32_t materialClass = 0;   // RenderCore::SurfaceClass
    uint32_t alphaMode = 0;       // RenderCore::SurfaceAlpha (Stock keeps the stock coverage policy)
    float alphaCutoff = 0.5f;
    std::string normalPath;       // .tga or .ktx2 (BC5 / RGBA8), manifest-relative; empty = flat
    std::string ormPath;          // .tga or .ktx2 (BC7 / RGBA8); empty = class scalars, full coverage
    std::string teamMaskPath;     // .ktx2 (BC7 linear, R = base slot, G = highlight slot, B = secondary slot); empty = no team tint
    std::string albedoPath;       // .ktx2 only (BC7, own mip chain): per-object albedo that replaces the tiered tgl texture; empty = tiered
    float uvScale[2] = {1.0f, 1.0f};
    float normalStrength = 1.0f;
    float aoStrength = 1.0f;
    float roughness = 1.0f;
    float metallic = 0.0f;
};

namespace mc2::canopy { struct Chain; }
struct ModelOverrideRecord;

struct ModelOverrideLod {
    int         lod = 0;          // LOD index (>=1; LOD0 is the chain's own source)
    std::string sourceRelPath;    // .glb/.gltf relative to the manifest dir (validated safe)
    float       distance = 0.0f;  // activation distance; 0 = unset
    // Optional own "materials" (same schema as the record's). A far card or any LOD whose material slots differ
    // from LOD0's needs its own; absent = the record's materials apply (the stock behaviour).
    std::shared_ptr<const ModelOverrideRecord> material;
};

// One state's geometry: LOD0 source plus ascending lower LODs. Empty source = absent.
struct ModelOverrideChain {
    std::string sourceRelPath;
    std::vector<ModelOverrideLod> lods;
    bool present() const { return !sourceRelPath.empty(); }
};

struct ModelOverrideCondition {
    std::string name;             // "worn" | "abandoned"
    ModelOverrideChain intact;
    ModelOverrideChain destroyed; // absent = the record's (pristine) destroyed chain
};

struct ModelOverrideRecord {
    // Explicit opt-in for thin fence coverage composited after vegetation.
    bool lateCoverageFringe = false;
    std::vector<ModelOverrideMaterial> materials;
    std::string overrideClass;    // "staticprop" | "tree" | "vehicle" | "snag" -- normalized lowercase
    std::string appearanceName;   // from "replaces" after ':' -- NORMALIZED lowercase
    std::string sourceRelPath;    // pristine intact LOD0 (.glb/.gltf, manifest-relative)
    std::string manifestDir;      // directory from which this record's paths resolve
    float       scale = 1.0f;     // must be exactly 1.0
    // "upAxis":"y" -- the glTF is authored Y-up (Blender, tree maker) and is read as is. Absent = the engine's legacy
    // override convention (x and y negated). Tree-maker output is detected from the file and needs no field.
    bool        upAxisY = false;
    bool        sourcePresent = true;   // the install's own tree models: false when the GLB is not installed (the release ships none), so the stock tree draws
    bool        fromTreePack() const { return manifestDir == "mods/remastered-trees/data/model_overrides"; }
    bool        canopyOnly = false;     // needs a validated, mission-selected chain
    std::vector<ModelOverrideLod> lods;        // pristine intact LOD1.. (ascending)
    ModelOverrideChain destroyed;              // pristine destroyed chain (optional)
    std::vector<ModelOverrideCondition> conditions;

    // The condition variant by name; nullptr = pristine (the record's own chains).
    const ModelOverrideCondition* condition(std::string_view name) const;

    // Object-map bodies share a pre-finalize GPU recipe. Without an explicit
    // team mask the shader uses the stock dominant-channel palette classifier.
    bool usesShaderTeamPaint() const {
        for (const auto& m : materials)
            if (!m.albedoPath.empty() || !m.normalPath.empty() || !m.ormPath.empty() || !m.teamMaskPath.empty()) return true;
        return false;
    }
};

class ModelOverrideRegistry {
public:
    // Clears registry then loads from manifestPath. Returns count.
    int loadFromFile(std::string_view manifestPath, std::string_view manifestDir);
    // Additive: loads manifestPath without clearing. Later files WIN on dup key.
    // Returns count of entries merged in (not total).
    int mergeFromFile(std::string_view manifestPath, std::string_view manifestDir);
    // conditions.json: {"version":1,"missions":{"<mission>":{"*":"worn","<appearance>":"abandoned"}}}.
    // Later files win per (mission, appearance). Returns selections merged.
    int mergeConditionsFromFile(std::string_view path);
    // The condition chosen for an appearance in a mission ("" = pristine, the default).
    std::string selectedCondition(std::string_view mission, std::string_view appearanceName) const;
    const ModelOverrideRecord* resolve(mc2::czstring overrideClass, mc2::czstring appearanceName) const;
    struct TreeMakerVariant {
        std::array<const ModelOverrideRecord*, 4> levels{};
        unsigned weight;
    };
    static bool keepStockTree(std::string_view name, std::string_view species);
    // A placed snag keeps its stock model only while restored leaves are on; with the switch off the Tree Maker crown stays as before.
    static bool keepsStockModel(std::string_view name, std::string_view species, bool restoredLeaves) { return restoredLeaves && keepStockTree(name, species); }
    // Separate keys let a provider share wood across sizes without
    // displacing any explicit tree or building replacement.
    std::vector<TreeMakerVariant> resolveSnags(std::string_view shape) const;
    static std::vector<TreeMakerVariant> resolveTreeMaker(mc2::czstring appearance, mc2::czstring shape,
                                                         std::string_view mission, bool asIfRestoredLeavesOff = false);
    // A building object's record: its staticProp record, else the tree record of the same shape name (mod pines and
    // broadleafs are buildings that reuse the stock tree shapes).
    const ModelOverrideRecord* resolveBuilding(mc2::czstring shapeName) const;
    // The install record that a record of the new trees' pack covers, or null.
    const ModelOverrideRecord* withoutTreePack(const ModelOverrideRecord& record) const;
    static std::shared_ptr<const mc2::canopy::Chain> readCanopy(const ModelOverrideRecord& record,
                                                                 std::string_view mission);
    // Appearance names the provider's canopy.json draws in place of part of this tree on this mission (drawing only).
    static std::vector<std::string> readCanopyMix(const ModelOverrideRecord& record, std::string_view mission);
    int count() const { return static_cast<int>(records_.size()); }
    const std::vector<ModelOverrideRecord>& records() const { return records_; }   // pack build: every declared model
    // True when at least one install tree model is on disk. False in a release install: Updated Trees then has nothing to switch to.
    bool hasTreeModels(bool countTreePack = true) const { return treeModels_ || (countTreePack && treePack_); }
    // Marks each install tree record by whether its GLB exists under `root`/<manifestDir>.
    void probeTreeModels(const std::filesystem::path& root);
    const std::string& manifestDir() const { return manifestDir_; }
    static ModelOverrideRegistry& instance();
    static void reloadForModLayers();   // in-session mod-layer switch: the next instance() merges the newly mounted providers
private:
    struct Selection { std::string mission, appearance, condition; };
    std::vector<ModelOverrideRecord> records_, underTreePack_;
    std::vector<Selection> selections_;
    std::string manifestDir_;
    bool treeModels_ = false, treePack_ = false;
};

// The Updated Trees option, honoured only when tree models are installed (otherwise stock trees, no cook, no load errors).
bool updatedTreesActive();

// Mounted mod roots ("mods/<id>"), lowest priority first, in the order the file VFS mounts
// them (mclib/vfs.cpp InitModSearchPaths): MC2_MOD_DEPS and the active mod.json's
// dependencies below the active mod. modJsonDeps is the active mod's declared dependency list.
std::vector<std::string> modelOverrideMountOrder(std::string_view activeMod, std::string_view envDeps,
                                                 const std::vector<std::string>& modJsonDeps);

// Every model_overrides directory whose models.json merges, lowest priority first: the bundled
// kits (only when bundled art is on), the install's data/model_overrides, then each mounted mod in
// mount order. Each provider is read from its own directory, never through the VFS-resolved
// data/model_overrides/models.json (one winner would shadow the others). A kit mounted as an
// explicit dependency still merges when bundled art is off.
std::vector<std::string> modelOverrideProviderDirs(const std::vector<std::string>& mountOrder);

// True when the .glb was written by the tree maker (its root node is "TreeMakerUnits"). Reads only the JSON chunk.
bool glbIsTreeMakerOutput(std::string_view glbPath);

// Whether a record's model is read as authored Y-up: the record says "upAxis":"y", or a mod ships tree-maker
// output (found from the file, so the modder patches nothing). Stock records (not under mods/) keep the legacy
// convention byte for byte.
bool modelOverrideReadsYUp(const ModelOverrideRecord& rec, std::string_view glbPath);

// Where a mod model's textures are looked for before the legacy data/tgl/128: the model's own folder, then the
// record's model_overrides folder. Each is a VFS-style path; the caller probes <dir>/<name>.
std::vector<std::string> modelOverrideTextureDirs(const ModelOverrideRecord& rec, std::string_view sourceRelPath);
