// model_override_registry.cpp -- see the header.
// ONLY engine TU permitted to include nlohmann/json (scripts/check-json-isolation.sh).
#include "Platform/DataPath.hpp"
#include "../RenderCore/TreeCanopy.h"
#include "mc2_czstring.h"
#include "model_override_registry.h"
#include <nlohmann/json.hpp>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <utility>
#include "../RenderCore/SurfaceMaterial.h"
#include "Gates/gate.h"
#include "Gates/gate_cold.h"
#include "Gates/render_options.h"
#include "../code/purchase_catalog.h"
#include "mc2fmt.h"

using nlohmann::json;

static void logDrop(std::string_view why, std::string_view key) {
    mc2::fmt::print_err("[MODOVERRIDE] dropped '{}': {}\n", key.substr(0, key.find('\0')), why.substr(0, why.find('\0')));
    fflush(stderr);
}

static std::string normalizeKey(std::string_view s) {
    size_t b = 0, e = s.size();
    while (b < e && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
    std::string out(s.substr(b, e - b));
    for (char& c : out) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

static std::string missionStem(std::string_view mission) {
    std::string m = normalizeKey(mission);
    if (const size_t slash = m.find_last_of("/\\"); slash != std::string::npos) m.erase(0, slash + 1);
    if (const size_t dot = m.find_last_of('.'); dot != std::string::npos) m.erase(dot);
    return m;
}

static bool endsWith(std::string_view s, std::string_view suffix) {
    if (s.size() < suffix.size()) return false;
    for (size_t i = 0; i < suffix.size(); ++i)
        if (std::tolower(static_cast<unsigned char>(s[s.size() - suffix.size() + i])) != suffix[i]) return false;
    return true;
}

static bool isSafeSource(std::string_view s) {
    if (s.empty()) return false;
    if (s[0] == '/' || s[0] == '\\') return false;
    if (s.size() >= 2 && s[1] == ':') return false;
    // conservative: rejects any "..", including the rare literal "a..b.glb"; traversal safety > that edge case.
    if (s.find("..") != std::string::npos) return false;
    return endsWith(s, ".glb") || endsWith(s, ".gltf");
}

static std::string trimSource(std::string_view s) {
    size_t b = 0, en = s.size();
    while (b < en && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
    while (en > b && std::isspace(static_cast<unsigned char>(s[en - 1]))) --en;
    return std::string(s.substr(b, en - b));
}

const ModelOverrideCondition* ModelOverrideRecord::condition(std::string_view name) const {
    for (const auto& c : conditions)
        if (c.name == name) return &c;
    return nullptr;
}

// materials v1 (redux-pbr: normal or ORM TGA required) and v2 (content pipeline: .tga/.ktx2 maps,
// map-less class scalars, explicit alpha mode, the full SurfaceClass vocabulary). The class decides
// whether metal is allowed at all; scalars absent in v2 take the class defaults.
static void parseMaterials(const json& entry, ModelOverrideRecord& rec) {
    if (!entry.contains("materials")) return;
    try {
        const auto& package = entry.at("materials");
        if (!package.at("version").is_number_integer() || !package.at("slots").is_array())
            throw std::runtime_error("unsupported material package");
        const int64_t version = package.at("version").get<int64_t>();
        if (version != 1 && version != 2) throw std::runtime_error("unsupported material package");
        std::vector<ModelOverrideMaterial> parsed;
        auto ranged = [](const json& row, std::string_view key, float fallback, float hi) {
            if (row.contains(key) && !row.at(key).is_number())
                throw std::runtime_error("material scalar must be numeric");
            const float v = row.value(key, fallback);
            if (!std::isfinite(v) || v < 0.0f || v > hi)
                throw std::runtime_error("material scalar out of range");
            return v;
        };
        auto path = [version](const json& row, std::string_view key) {
            std::string s = row.value(key, std::string());
            if (s.empty()) return s;
            for (const unsigned char c : s)
                if (c < 32u) throw std::runtime_error("control character in material path");
            const std::filesystem::path candidate(s);
            const bool typeOk = endsWith(s, ".tga") || (version >= 2 && endsWith(s, ".ktx2"));
            if (candidate.has_root_name() || candidate.has_root_directory() ||
                candidate.generic_string() != s || s.find(':') != std::string::npos ||
                s.find("..") != std::string::npos || !typeOk)
                throw std::runtime_error("unsafe/unsupported material map path");
            return s;
        };
        for (const auto& row : package.at("slots")) {
            if (!row.at("reviewed").get<bool>()) throw std::runtime_error("unreviewed material");
            ModelOverrideMaterial m;
            if (!row.at("slot").is_number_integer()) throw std::runtime_error("material slot must be integer");
            const int64_t slot = row.at("slot").get<int64_t>();
            if (slot < 0 || slot > 255) throw std::runtime_error("invalid material slot");
            m.slot = static_cast<uint32_t>(slot);
            for (const auto& prior : parsed)
                if (prior.slot == m.slot) throw std::runtime_error("duplicate material slot");
            const auto cls = RenderCore::surfaceClassFromName(row.at("class").get<std::string>());
            if (!cls || (version == 1 && static_cast<uint32_t>(*cls) > 4u))
                throw std::runtime_error("unknown material class");
            m.materialClass = static_cast<uint32_t>(*cls);
            const auto defaults = RenderCore::kSurfaceClassDefaults[m.materialClass];
            m.normalPath = path(row, "normal");
            m.ormPath = path(row, "orm");
            m.albedoPath = path(row, "albedo");
            m.teamMaskPath = path(row, "teamMask");
            if (!m.teamMaskPath.empty() && !endsWith(m.teamMaskPath, ".ktx2")) throw std::runtime_error("teamMask must be ktx2");
            if (!m.albedoPath.empty() && !endsWith(m.albedoPath, ".ktx2")) throw std::runtime_error("albedo must be ktx2");
            if (version == 1 && m.normalPath.empty() && m.ormPath.empty()) throw std::runtime_error("empty material");
            const auto alpha = RenderCore::surfaceAlphaFromName(row.value("alphaMode", std::string("STOCK")));
            if (!alpha || *alpha == RenderCore::SurfaceAlpha::Blend) throw std::runtime_error("unsupported alpha mode");
            m.alphaMode = static_cast<uint32_t>(*alpha);
            m.doubleSided = row.value("doubleSided", false);
            m.alphaCutoff = ranged(row, "alphaCutoff", 0.5f, 1.0f);
            m.normalStrength = ranged(row, "normalStrength", 1.0f, 2.0f);
            m.aoStrength = ranged(row, "aoStrength", 1.0f, 1.0f);
            m.roughness = ranged(row, "roughness", version == 1 ? 1.0f : defaults.roughness, 1.0f);
            m.metallic = ranged(row, "metallic", version == 1 ? 0.0f : defaults.metallic, 1.0f);
            if (m.metallic != 0.0f && !RenderCore::surfaceClassMayBeMetallic(*cls))
                throw std::runtime_error("material class cannot be metallic");
            if (row.contains("uvScale")) {
                const auto& uv = row.at("uvScale");
                if (!uv.is_array() || uv.size() != 2) throw std::runtime_error("invalid UV scale");
                for (int i = 0; i < 2; ++i) {
                    if (!uv[i].is_number()) throw std::runtime_error("UV scale must be numeric");
                    m.uvScale[i] = uv[i].get<float>();
                    if (!std::isfinite(m.uvScale[i]) || m.uvScale[i] <= 0.0f || m.uvScale[i] > 64.0f)
                        throw std::runtime_error("invalid UV scale");
                }
            }
            parsed.push_back(std::move(m));
        }
        rec.materials = std::move(parsed);
    } catch (const std::exception& error) {
        // Reject the optional package atomically, preserving the model override.
        logDrop(error.what(), rec.overrideClass + ":" + rec.appearanceName + ":materials");
        rec.materials.clear();
    }
}

// LOD chain entries: each must be an object with integer `lod` >= 1 (strictly ascending; LOD0 is the
// chain's own source) and a safe source. A bad entry drops only itself (logged).
static std::vector<ModelOverrideLod> parseLods(const json& e, std::string_view key, const ModelOverrideRecord& owner) {
    std::vector<ModelOverrideLod> out;
    if (!e.contains("lods") || !e["lods"].is_array()) return out;
    int lastLod = 0;
    for (const auto& le : e["lods"]) {
        if (!le.is_object()) { logDrop("lods entry not an object", key); continue; }
        if (!le.contains("lod") || !le["lod"].is_number_integer()) { logDrop("lods entry missing integer 'lod'", key); continue; }
        const int lod = le["lod"].get<int>();
        if (lod <= lastLod) { logDrop("lods 'lod' not strictly ascending (LOD0=source)", key); continue; }
        std::string lsrc = trimSource(le.value("source", std::string()));
        if (!isSafeSource(lsrc)) { logDrop("lods entry unsafe/non-glTF source", key); continue; }
        ModelOverrideLod entry{lod, std::move(lsrc), le.value("distance", 0.0f), nullptr};
        if (le.contains("materials")) {
            auto own = std::make_shared<ModelOverrideRecord>();
            own->overrideClass = owner.overrideClass;
            own->appearanceName = owner.appearanceName + "_lod" + std::to_string(lod);
            own->manifestDir = owner.manifestDir;
            parseMaterials(le, *own);
            if (!own->materials.empty()) entry.material = std::move(own);
        }
        out.push_back(std::move(entry));
        lastLod = lod;
    }
    return out;
}

// An optional chain object {"source", "lods"}; an invalid one is dropped (logged), never the record.
static ModelOverrideChain parseChain(const json& e, std::string_view field, std::string_view key, const ModelOverrideRecord& owner) {
    ModelOverrideChain chain;
    if (!e.contains(field)) return chain;
    const auto& c = e.at(field);
    const std::string where = std::string(key) + ":" + std::string(field);
    if (!c.is_object()) { logDrop("chain is not an object", where); return chain; }
    std::string source = trimSource(c.value("source", std::string()));
    if (!isSafeSource(source)) { logDrop("unsafe/non-glTF chain source", where); return chain; }
    chain.sourceRelPath = std::move(source);
    chain.lods = parseLods(c, where, owner);
    return chain;
}

// Parse manifestPath and return all valid records stamped with dir.
// No duplicate-key check here -- callers apply their own policy.
static std::vector<ModelOverrideRecord> parseManifest(std::string_view manifestPath, std::string_view dir) {
    std::vector<ModelOverrideRecord> out;
    std::ifstream in = mc2::platform::OpenDataStream(manifestPath);
    if (!in.is_open()) return out;
    json root;
    try { in >> root; }
    catch (const std::exception& e) {
        mc2::fmt::print_err("[MODOVERRIDE] parse error in {}: {}\n", manifestPath, mc2::fmt::safe(e.what()));
        return out;
    }
    if (!root.is_object() || !root.contains("overrides") || !root["overrides"].is_array()) {
        mc2::fmt::print_err("[MODOVERRIDE] {}: missing 'overrides' array\n", manifestPath);
        return out;
    }
    for (const auto& e : root["overrides"]) {
        try {
            if (!e.is_object()) { logDrop("entry is not an object", "<non-object>"); continue; }
            std::string replaces = e.value("replaces", std::string());
            const std::string key = replaces.empty() ? "<no-replaces>" : replaces;
            if (e.value("type", std::string()) != "model") { logDrop("type!=model", key); continue; }
            if (!e.value("renderOnly", false))             { logDrop("renderOnly!=true", key); continue; }
            if (e.value("fallback", std::string()) != "stock") { logDrop("fallback!=stock", key); continue; }
            const float scale = e.value("scale", 1.0f);
            if (scale != 1.0f) { logDrop("scale!=1.0 (MVP requires 1.0)", key); continue; }
            // split on FIRST ':'; MC2 appearance names contain no ':'.
            size_t colon = replaces.find(':');
            if (colon == std::string::npos) { logDrop("replaces not '<class>:<name>'", key); continue; }
            std::string cls  = normalizeKey(replaces.substr(0, colon));
            std::string name = normalizeKey(replaces.substr(colon + 1));
            if (cls.empty() || name.empty()) { logDrop("empty class or name in replaces", key); continue; }
            if (cls != "staticprop" && cls != "tree" && cls != "vehicle" && cls != "snag") {
                logDrop("class not staticProp|tree|vehicle|snag", key);
                continue;
            }
            if (e.contains("class") && normalizeKey(e.value("class", std::string())) != cls) {
                logDrop("class field disagrees with replaces", key); continue;
            }
            std::string source = trimSource(e.value("source", std::string()));
            if (!isSafeSource(source)) { logDrop("unsafe/non-glTF source path", key); continue; }

            ModelOverrideRecord rec;
            rec.overrideClass  = cls;
            rec.appearanceName = name;
            rec.sourceRelPath  = source;
            rec.manifestDir    = dir;
            rec.scale          = scale;
            rec.canopyOnly = cls == "tree" && e.value("canopyOnly", false);
            rec.lateCoverageFringe = e.contains("lateCoverageFringe") &&
                e["lateCoverageFringe"].is_boolean() && e["lateCoverageFringe"].get<bool>();
            parseMaterials(e, rec);
            if (e.contains("upAxis")) {
                const std::string axis = e["upAxis"].is_string() ? normalizeKey(e["upAxis"].get<std::string>()) : std::string();
                if (axis == "y") rec.upAxisY = true;
                else logDrop("upAxis must be \"y\" (record kept, legacy axis)", key);
            }
            rec.lods = parseLods(e, key, rec);
            rec.destroyed = parseChain(e, "destroyed", key, rec);
            if (e.contains("conditions") && e["conditions"].is_object()) {
                for (const auto& [condName, c] : e["conditions"].items()) {
                    const std::string cn = normalizeKey(condName);
                    if (cn != "worn" && cn != "abandoned") { logDrop("unknown condition " + cn, key); continue; }
                    const json wrapped = {{"intact", c}};
                    ModelOverrideCondition cond{cn, parseChain(wrapped, "intact", key, rec),
                                                c.is_object() ? parseChain(c, "destroyed", key, rec) : ModelOverrideChain{}};
                    if (!cond.intact.present()) continue;   // parseChain logged why
                    rec.conditions.push_back(std::move(cond));
                }
            }
            out.push_back(std::move(rec));
        } catch (const std::exception& ex) {
            logDrop(ex.what(), "<entry>");
        }
    }
    return out;
}

int ModelOverrideRegistry::loadFromFile(std::string_view manifestPath, std::string_view manifestDir) {
    records_.clear();
    manifestDir_ = manifestDir;
    // Dup check: first entry wins within a single file.
    for (auto& rec : parseManifest(manifestPath, manifestDir)) {
        const bool dup = std::any_of(records_.begin(), records_.end(), [&](const auto& r) {
            return r.overrideClass == rec.overrideClass && r.appearanceName == rec.appearanceName; });
        if (dup) { logDrop("duplicate key (first entry wins)", rec.overrideClass + ":" + rec.appearanceName); continue; }
        records_.push_back(std::move(rec));
    }
    return static_cast<int>(records_.size());
}

int ModelOverrideRegistry::mergeFromFile(std::string_view manifestPath, std::string_view manifestDir) {
    int merged = 0;
    for (auto& rec : parseManifest(manifestPath, manifestDir)) {
        auto it = std::find_if(records_.begin(), records_.end(), [&](const auto& r) {
            return r.overrideClass == rec.overrideClass && r.appearanceName == rec.appearanceName; });
        if (it != records_.end()) {
            if (rec.fromTreePack()) underTreePack_.push_back(std::move(*it));   // drawn again while the new trees are off
            *it = std::move(rec);
        }
        else records_.push_back(std::move(rec));
        ++merged;
    }
    return merged;
}

int ModelOverrideRegistry::mergeConditionsFromFile(std::string_view pathView) {
    const std::string path(pathView);
    std::ifstream in(path.c_str());   // path-audit: loose-only (mod/model_overrides tree, beside models.json)
    if (!in.is_open()) return 0;
    int merged = 0;
    try {
        json root;
        in >> root;
        if (!root.is_object() || root.value("version", 0) != 1 || !root.contains("missions") || !root["missions"].is_object())
            throw std::runtime_error("needs version 1 and a missions object");
        for (const auto& [mission, picks] : root["missions"].items()) {
            if (!picks.is_object()) continue;
            for (const auto& [appearance, cond] : picks.items()) {
                const std::string c = cond.is_string() ? normalizeKey(cond.get<std::string>()) : std::string();
                if (c != "pristine" && c != "worn" && c != "abandoned") { logDrop("unknown condition", path + ":" + appearance); continue; }
                Selection s{normalizeKey(mission), normalizeKey(appearance), c == "pristine" ? std::string() : c};
                auto it = std::find_if(selections_.begin(), selections_.end(), [&](const Selection& x) {
                    return x.mission == s.mission && x.appearance == s.appearance; });
                if (it != selections_.end()) *it = std::move(s);
                else selections_.push_back(std::move(s));
                ++merged;
            }
        }
    } catch (const std::exception& e) {
        mc2::fmt::print_err("[MODOVERRIDE] {}: conditions ignored ({})\n", path.c_str(), mc2::fmt::safe(e.what()));
    }
    return merged;
}

std::string ModelOverrideRegistry::selectedCondition(std::string_view mission, std::string_view appearanceName) const {
    // Missions arrive as paths or stems; compare the lowercase stem.
    const std::string m = missionStem(mission);
    const std::string a = normalizeKey(appearanceName);
    const Selection* wildcard = nullptr;
    for (const auto& s : selections_) {
        if (s.mission != m) continue;
        if (s.appearance == a) return s.condition;
        if (s.appearance == "*") wildcard = &s;
    }
    return wildcard ? wildcard->condition : std::string();
}

const ModelOverrideRecord* ModelOverrideRegistry::resolve(mc2::czstring overrideClass, mc2::czstring appearanceName) const {
    if (!overrideClass || !appearanceName) return nullptr;
    const std::string cls  = normalizeKey(overrideClass);
    const std::string name = normalizeKey(appearanceName);
    for (const auto& r : records_)
        if (r.overrideClass == cls && r.appearanceName == name) {
            if (cls == "tree" && r.manifestDir == "data/model_overrides" && (!mc2::options::current().updatedTrees || !r.sourcePresent))
                break;
            return &r;
        }
    return nullptr;
}

bool ModelOverrideRegistry::keepStockTree(std::string_view name, std::string_view species) {
    // These are placed snags even before damage. Scaling a live Tree Maker
    // crown to their short trunks leaves dark bushes under the canopy.
    // Match the installed fallback pair so purpose-built dead models still win.
    if (species == "open_pine")
        return name == "pine1dead" || name == "pine2dead" || name == "pine3dead";
    if (species == "broadleaf")
        return name == "oak1dead" || name == "oak2dead" || name == "oak3dead" ||
               name == "maple1dead" || name == "maple2dead" || name == "maple3dead" ||
               name == "birch1dead" || name == "birch2dead" || name == "birch3dead" || name == "birchclump1dead";
    return false;
}

std::vector<ModelOverrideRegistry::TreeMakerVariant> ModelOverrideRegistry::resolveSnags(std::string_view shape) const {
    // Order is part of the XY roll. Keep the set intact even if a higher
    // layer supplies only one member: never mix providers within a family.
    static constexpr const char* pines[] = {"pine", "fir", "young_pine", "young_fir"};
    static constexpr const char* willows[] = {"leaning", "island", "jacaranda"};
    static constexpr const char* birches[] = {"poplar", "small", "poplar_b"};
    static constexpr const char* hardwoods[] = {"island", "jacaranda", "small"};
    static constexpr const char* palms[] = {"palm_a", "palm_b"};
    const auto name = normalizeKey(shape);
    std::span<const char* const> family;
    if (keepStockTree(name, "open_pine"))
        family = pines;
    else if (name == "willow1dead" || name == "willow2dead" || name == "willow3dead")
        family = willows;
    else if (name.starts_with("palm") || name.starts_with("alienpalm"))
        family = palms;
    else if (keepStockTree(name, "broadleaf"))
        family = name.starts_with("birch") ? std::span(birches) : std::span(hardwoods);
    else
        return {};
    if (resolve("tree", name.c_str())) return {};

    std::vector<TreeMakerVariant> variants;
    for (auto key : family) {
        const auto* record = resolve("snag", key);
        if (!record || !record->upAxisY || record->lods.size() != 3 || (family.data() != palms && record->materials.size() != 1) || record->materials.empty() ||
            (!variants.empty() && variants.front().levels[0]->manifestDir != record->manifestDir))
            return {};
        const auto& bark = record->materials.front();   // a palm adds its leaf slot behind the bark
        if (bark.slot || bark.materialClass != std::to_underlying(RenderCore::SurfaceClass::Wood) ||
            bark.alphaMode != std::to_underlying(RenderCore::SurfaceAlpha::Opaque)) return {};
        // All variants share the type's distance array and one bark slot.
        for (int i = 0; i < 3; ++i) {
            const auto& lod = record->lods[i];
            if (lod.lod != i+1 || lod.distance != 400.f*(i+1) || lod.material) return {};
        }
        TreeMakerVariant variant{{}, 1};
        variant.levels.fill(record);
        variants.push_back(variant);
    }
    return variants;
}

std::vector<ModelOverrideRegistry::TreeMakerVariant> ModelOverrideRegistry::resolveTreeMaker(
    mc2::czstring appearance, mc2::czstring shape, std::string_view mission, bool asIfRestoredLeavesOff) {
    if (!mc2::options::current().updatedTrees) return {};
    struct Pack {
        ModelOverrideRegistry models;
        std::map<std::string, std::string> mapping;
        Pack() {
            constexpr std::string_view root = "data/tree_maker";
            if (!models.loadFromFile("data/tree_maker/models.json", root)) return;
            auto file = mc2::platform::OpenDataStream("data/tree_maker/mapping.json");
            try {
                mapping = json::parse(file).get<decltype(mapping)>();
            } catch (const json::exception& error) {
                logDrop(error.what(), "tree maker mapping");
            }
        }
    };
    static const Pack pack;
    const std::string name = normalizeKey(appearance);
    const std::string mesh = normalizeKey(shape);
    auto it = pack.mapping.find(mesh);
    if (it == pack.mapping.end()) it = pack.mapping.find(name);
    if (it == pack.mapping.end()) return {};
    const auto& [stockName, mappedSpecies] = *it;
    if (mappedSpecies.empty() || keepsStockModel(stockName, mappedSpecies, !asIfRestoredLeavesOff && mc2::options::current().restoredLeaves)) return {};

    std::vector<TreeMakerVariant> variants;
    auto append = [&](std::string_view species, unsigned weight) {
        const std::string prefix = std::string(species) + "_";
        for (const auto& r : pack.models.records_) {
            std::string key = r.appearanceName;
            if (r.overrideClass != "tree" || !key.starts_with(prefix) || !key.ends_with("_l0"))
                continue;
            // A species match must end at the numeric seed.
            const auto seed = std::string_view(key).substr(prefix.size(), key.size() - prefix.size() - 3);
            if (seed.empty() || seed.find_first_not_of("0123456789") != std::string_view::npos)
                continue;
            TreeMakerVariant variant{{}, weight};
            for (size_t lod = 0; lod < variant.levels.size(); ++lod) {
                key.back() = static_cast<char>('0' + lod);
                variant.levels[lod] = pack.models.resolve("tree", key.c_str());
            }
            if (std::all_of(variant.levels.begin(), variant.levels.end(), [](auto* level) {
                    return level != nullptr;
                }))
                variants.push_back(variant);
        }
    };
    if (mappedSpecies == "conifer") {
        const std::string missionId = missionStem(mission);
        const bool firDominant = missionId == "mc2_06" || missionId == "mc2_16" || missionId == "mc2_m09";
        append("conifer", firDominant ? 19 : 72);
        append("fir", firDominant ? 72 : 19);
        append("open_pine", 9);
    } else {
        append(mappedSpecies, 1);
    }
    return variants;
}

const ModelOverrideRecord* ModelOverrideRegistry::withoutTreePack(const ModelOverrideRecord& record) const {
    const auto it = std::ranges::find_if(underTreePack_, [&](const auto& r) {
        return r.overrideClass == record.overrideClass && r.appearanceName == record.appearanceName; });
    if (it == underTreePack_.end() || (it->overrideClass == "tree" && (!mc2::options::current().updatedTrees || !it->sourcePresent))) return nullptr;   // as resolve()
    return &*it;
}

const ModelOverrideRecord* ModelOverrideRegistry::resolveBuilding(mc2::czstring shapeName) const {
    const ModelOverrideRecord* prop = resolve("staticProp", shapeName);
    if (prop) return prop;
    const auto* tree = resolve("tree", shapeName);
    if (tree && tree->fromTreePack()) tree = withoutTreePack(*tree);   // a tree placed as a building has no leaf pass
    // The compatibility building path doesn't select a mission canopy.
    return tree && !tree->canopyOnly ? tree : nullptr;
}

static std::vector<std::string> activeModJsonDeps(std::string_view activeMod);

std::vector<std::string> modelOverrideMountOrder(std::string_view activeMod, std::string_view envDeps,
                                                 const std::vector<std::string>& modJsonDeps) {
    // mclib/vfs.cpp InitModSearchPaths: deps = mod.json deps, then MC2_MOD_DEPS (comma/semicolon, highest-priority-first),
    // de-duplicated; priority active > deps[0] > ... > deps[N-1] > base.
    std::vector<std::string> deps = modJsonDeps;
    const std::string all(envDeps);
    for (size_t i = 0; i <= all.size();) {
        size_t j = all.find_first_of(",;", i);
        if (j == std::string::npos) j = all.size();
        std::string d = trimSource(std::string_view(all).substr(i, j - i));
        if (!d.empty() && d != mc2::mods::kChosenPacks && std::find(deps.begin(), deps.end(), d) == deps.end()) deps.push_back(d);
        i = j + 1;
    }
    mc2::mods::expandDependencies(deps, activeModJsonDeps);
    std::vector<std::string> out;
    for (auto it = deps.rbegin(); it != deps.rend(); ++it)
        if (*it != activeMod) out.push_back("mods/" + *it);
    if (!activeMod.empty()) out.push_back("mods/" + std::string(activeMod));
    return out;
}

std::vector<std::string> modelOverrideProviderDirs(const std::vector<std::string>& mountOrder) {
    std::vector<std::string> out;
    const auto providerDir = [](std::string_view root) {
        return (std::filesystem::path(root) / "data" / "model_overrides").generic_string();
    };
    out.push_back("data/model_overrides");
    // The new trees need no selection. They stand right above the install's own records, so every campaign's or mod's own tree wins.
    const std::string trees = providerDir("mods/" + std::string(mc2purchase::kRemasteredTreesPack));
    std::error_code ec;
    if (std::filesystem::exists(trees + "/models.json", ec)) out.push_back(trees);
    for (const auto& root : mountOrder) {
        const std::string dir = providerDir(root);
        if (std::find(out.begin(), out.end(), dir) == out.end()) out.push_back(dir);
    }
    return out;
}

bool glbIsTreeMakerOutput(std::string_view glbPath) {
    std::ifstream in(std::string(glbPath), std::ios::binary);   // path-audit: loose-only (Assimp opens the GLB directly)
    char head[20];
    if (!in.read(head, sizeof(head)) || std::string_view(head, 4) != "glTF") return false;
    uint32_t jsonBytes = 0;
    for (int i = 3; i >= 0; --i) jsonBytes = (jsonBytes << 8) | static_cast<unsigned char>(head[12 + i]);
    if (jsonBytes == 0 || jsonBytes > (8u << 20)) return false;
    std::string json(jsonBytes, '\0');
    if (!in.read(json.data(), static_cast<std::streamsize>(jsonBytes))) return false;
    return json.find("\"TreeMakerUnits\"") != std::string::npos;
}

bool modelOverrideReadsYUp(const ModelOverrideRecord& rec, std::string_view glbPath) {
    if (rec.upAxisY) return true;
    return rec.manifestDir.starts_with("mods/") && glbIsTreeMakerOutput(glbPath);
}

std::vector<std::string> modelOverrideTextureDirs(const ModelOverrideRecord& rec, std::string_view sourceRelPath) {
    std::vector<std::string> dirs;
    const std::filesystem::path base(rec.manifestDir);
    // Read exactly the directory whose bytes readCanopy validated, even
    // when the user's stock object texture size selects a different path.
    if (rec.canopyOnly) return {(base.parent_path() / "tgl" / "1024").generic_string()};
    const std::string own = (base / std::filesystem::path(sourceRelPath).parent_path()).generic_string();
    for (std::string d : {own, base.generic_string()}) {
        while (d.size() > 1 && d.back() == '/') d.pop_back();
        if (std::find(dirs.begin(), dirs.end(), d) == dirs.end()) dirs.push_back(std::move(d));
    }
    return dirs;
}

static std::vector<std::string> activeModJsonDeps(std::string_view activeMod) {
    std::vector<std::string> deps;
    if (activeMod.empty()) return deps;
    std::ifstream in(std::filesystem::path("mods") / activeMod / "mod.json");   // path-audit: loose-only (mod root metadata)
    if (!in.is_open()) return deps;
    try {
        json root;
        in >> root;
        if (root.is_object() && root.contains("dependencies") && root["dependencies"].is_array())
            for (const auto& d : root["dependencies"])
                if (d.is_string()) deps.push_back(d.get<std::string>());
    } catch (const std::exception&) {}
    return deps;
}

static std::unique_ptr<std::once_flag>& modelOverridesLoad() {
    static auto once = std::make_unique<std::once_flag>();
    return once;
}
void ModelOverrideRegistry::probeTreeModels(const std::filesystem::path& root) {
    treeModels_ = false;
    treePack_ = std::ranges::any_of(records_, [](const auto& r) { return r.fromTreePack(); });
    for (auto* list : {&records_, &underTreePack_}) for (auto& r : *list) {
        if (r.overrideClass != "tree" || r.manifestDir != "data/model_overrides") continue;
        std::error_code ec;
        const auto sourcePath = root / r.manifestDir / r.sourceRelPath;
        r.sourcePresent = !mc2::platform::LoosePathSureAbsent(sourcePath.string()) && std::filesystem::exists(sourcePath, ec);   // path-audit: loose-only (Assimp opens the GLB directly)
        treeModels_ = treeModels_ || r.sourcePresent;
    }
}

bool updatedTreesActive() {
    // A release ships no install models, only the new trees' pack: with those switched off its trees are the stock ones.
    const auto& options = mc2::options::current();
    return options.updatedTrees && ModelOverrideRegistry::instance().hasTreeModels(mc2::options::newTrees(options));
}
void ModelOverrideRegistry::reloadForModLayers() { modelOverridesLoad() = std::make_unique<std::once_flag>(); }

ModelOverrideRegistry& ModelOverrideRegistry::instance() {
    static ModelOverrideRegistry g;
    std::call_once(*modelOverridesLoad(), [] {
        g = ModelOverrideRegistry();
        // Every provider (kits, install, each mounted mod; content packs ride MC2_MOD_DEPS beside any
        // campaign mod) merges its own models.json in VFS priority order, so the highest-priority
        // provider wins a duplicate key and every other key survives. Source paths are relative to
        // that provider's model_overrides directory: Assimp opens files directly, so the per-record
        // manifestDir is what routes a GLB to its provider.
        const bool bundledArt = mc2::options::current().remasteredBuildings && !mc2::options::lowCost();
        std::string active = mc2::gate::str<"MC2_ACTIVE_MOD">();
        if (!bundledArt && (active == "mc2-industrial-kit" || active == "mc2-vehicle-kit")) active.clear();
        // MODDING-14: the switch also selects the Remastered Buildings add-on (mclib/vfs.cpp mounts it on the same predicate).
        const auto mounts = modelOverrideMountOrder(active, mc2purchase::selectedDepsWithOptions(mc2::gate::str<"MC2_MOD_DEPS">(), bundledArt),
                                                    activeModJsonDeps(active));
        for (const auto& dir : modelOverrideProviderDirs(mounts)) {
            const std::filesystem::path base(dir);
            const int n = g.mergeFromFile((base / "models.json").generic_string(), dir);
            const int c = g.mergeConditionsFromFile((base / "conditions.json").generic_string());
            if (n || c || dir == "data/model_overrides")
                mc2::fmt::print_err("[MODOVERRIDE] {}: {:d} override(s), {:d} condition pick(s) merged (total {:d})\n",
                                    dir.c_str(), mc2::fmt::as_i32(n), mc2::fmt::as_i32(c), mc2::fmt::as_i32(g.count()));
        }
        g.probeTreeModels(std::filesystem::path());
        std::string kept;
        for (const auto& dir : modelOverrideProviderDirs(mounts)) {
            int k = 0;
            for (const auto& r : g.records_) k += r.manifestDir == dir;
            if (k) kept += " " + dir + "=" + std::to_string(k);
        }
        mc2::fmt::print_err("[MODOVERRIDE] providers kept:{}\n", kept.c_str());
        fflush(stderr);
    });
    return g;
}

// An optional companion to the winning provider. Never mount a pack or
// search a lower layer after the user has selected a different model.
std::shared_ptr<const mc2::canopy::Chain> ModelOverrideRegistry::readCanopy(
        const ModelOverrideRecord& record, std::string_view mission) try {
    using namespace mc2::canopy;
    if (record.overrideClass != "tree" || record.lods.size() != 3) return {};
    const std::filesystem::path root(record.manifestDir);
    auto read = [](const std::filesystem::path& path, size_t limit) {
        auto file = mc2::platform::OpenDataStream(path, std::ios::binary | std::ios::ate);
        const std::streamoff size = file.tellg();
        if (size <= 0 || uint64_t(size) > limit) return std::vector<uint8_t>{};
        std::vector<uint8_t> data(static_cast<size_t>(size));
        if (!file.seekg(0).read(reinterpret_cast<char*>(data.data()), size)) data.clear();
        return data;
    };
    auto matches = [&](const auto& path, uint64_t hash) {
        auto data = read(path, 64u << 20);
        return !data.empty() && mc2::content::fastHash(data) == hash;
    };
    auto manifest = read(root/"canopy.json", 65536);
    if (manifest.empty()) return {};
    const auto doc = json::parse(manifest);
    const auto& version = doc.at("version");
    if (!version.is_number_unsigned() || (version != 1 && version != 2) || (doc.contains("missions") && !doc.at("missions").at(missionStem(mission)).get<bool>()) ||   // no list = every map
        !doc.at("models").is_number_unsigned() || !matches(root/"models.json", doc.at("models").get<uint64_t>())) return {};
    auto result = std::make_shared<Chain>();
    result->directory = record.manifestDir;
    while (result->kind < std::size(species) && species[result->kind].appearance != record.appearanceName)
        ++result->kind;
    if (result->kind == std::size(species)) return {};
    const auto& tree = species[result->kind];
    if (tree.solidBudget && (version != 2 || !record.canopyOnly)) return {};
    const auto& entry = doc.at("chains").at(record.appearanceName);
    if (version == 2) {
        if (!doc.at("pictures").is_number_unsigned() || !entry.at("fits").is_array() ||
            entry.at("fits").size() != 2) return {};
        result->pictures = doc.at("pictures").get<uint64_t>();
    }
    if (entry.at("family") != std::string(tree.family) || entry.at("textures").empty() ||
        !entry.at("textures").is_object() || !entry.at("sources").is_array() || entry.at("sources").size() != 4 ||
        !entry.at("packets").is_array() || entry.at("packets").size() != 2) return {};
    for (auto& [name, hash] : entry.at("textures").items()) {
        if (!hash.is_number_unsigned() || name.empty() || name.find_first_of(":/\\") != std::string::npos || name.find("..") != std::string::npos ||
            name.find('\0') != std::string::npos || !matches(root.parent_path()/"tgl"/"1024"/name, hash.get<uint64_t>())) return {};
    }
    for (unsigned i = 0; i < 4; ++i) {
        if (i && (record.lods[i-1].lod != int(i) || record.lods[i-1].distance != float(tree.distances[i-1]))) return {};
        auto& path = i ? record.lods[i-1].sourceRelPath : record.sourceRelPath;
        if (!entry.at("sources").at(i).is_number_unsigned() || !path.starts_with(std::string(tree.family)+"/") ||
            !matches(root/path, entry.at("sources").at(i).get<uint64_t>())) return {};
        if (i >= 2) continue;
        const auto& rows = entry.at("packets").at(i);
        // One crown and two wood draws. Never replace only part of a tree.
        if (!rows.is_array() || rows.size() != 3) return {};
        unsigned leaves = 0;
        for (const auto& row : rows) {
            for (const char* field : {"node", "material"})
                if (!row.at(field).is_number_unsigned() || row.at(field).get<uint64_t>() > UINT32_MAX) return {};
            if (!row.at("digest").is_number_unsigned()) return {};
            Packet p{row.at("node").get<uint32_t>(), row.at("material").get<uint32_t>(),
                     row.at("digest").get<uint64_t>(), row.at("leaves").get<bool>()};
            for (const auto& prev : result->packets[i]) if (prev.node == p.node) return {};
            leaves += p.leaves;
            result->packets[i].push_back(p);
        }
        auto data = read(root/(record.appearanceName+"."+std::to_string(i)+".leaves"), 4u << 20);
        auto& fit = result->fits[i];
        fit = tree.fits[i];
        if (version == 2) {
            const auto& f = entry.at("fits").at(i);
            if (!f.at("digest").is_number_unsigned() || !f.at("count").is_number_unsigned() ||
                f.at("count").get<uint64_t>() > UINT32_MAX || !f.at("length").is_number() ||
                !f.at("height").is_number()) return {};
            fit = {f.at("count").get<uint32_t>(), f.at("digest").get<uint64_t>(),
                   f.at("length").get<float>(), f.at("height").get<float>()};
        }
        if (leaves != 1 || !decodeFit(data, tree, fit, result->words[i])) return {};
    }
    // Every tree kind of a pack names the same 22 MB of leaf pictures: read and check them once per pack.
    static std::mutex checkedLock;
    static std::map<std::string, std::pair<uint64_t, std::filesystem::file_time_type>> checked;
    const std::lock_guard lock(checkedLock);
    std::error_code timeError;
    const std::pair seen{result->pictures, std::filesystem::last_write_time(root/"pictures.bin", timeError)};
    const auto known = checked.find(root.generic_string());
    if (timeError || known == checked.end() || known->second != seen) {
        const auto pictures = read(root/"pictures.bin", scanBytes);
        if (pictures.size() != scanBytes || mc2::content::fastHash(pictures) != result->pictures) return {};
        checked[root.generic_string()] = seen;
    }
    return result;
} catch (const std::exception&) {
    return {};
}

std::vector<std::string> ModelOverrideRegistry::readCanopyMix(const ModelOverrideRecord& record,
                                                              std::string_view mission) try {
    auto file = mc2::platform::OpenDataStream(std::filesystem::path(record.manifestDir)/"canopy.json",
                                              std::ios::binary | std::ios::ate);
    const std::streamoff size = file.tellg();
    if (size <= 0 || size > 65536) return {};
    std::string text(static_cast<size_t>(size), '\0');
    if (!file.seekg(0).read(text.data(), size)) return {};
    const auto doc = json::parse(text);
    std::vector<std::string> names;
    for (const auto& name : doc.at("mix").at(missionStem(mission)).at(record.appearanceName))
        names.push_back(name.get<std::string>());
    return names;
} catch (const std::exception&) {
    return {};
}
