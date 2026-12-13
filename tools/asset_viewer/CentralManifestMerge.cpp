// tools/asset_viewer/CentralManifestMerge.cpp
#include "CentralManifestMerge.h"
#include <nlohmann/json.hpp>
#include <filesystem>
#include <fstream>
#include <cctype>
#include "model_override_registry.h"   // mclib on include path

using nlohmann::json;
namespace fs = std::filesystem;

static std::string lower(std::string s){ for(char&c:s) c=(char)std::tolower((unsigned char)c); return s; }

MergeResult MergeIntoCentralManifest(const std::string& manifestPath,
                                     const WorkbenchOverride& rec) {
    MergeResult out;
    // 1. BLOCK pre-check (same authority as exportBundle).
    for (const auto& w : ValidateRecordRules(rec)) {
        if (w.severity == WarnSeverity::Block) {
            out.message = std::string("fix BLOCK before merge: ") + w.message;
            return out;   // original file untouched
        }
    }
    const std::string key = lower(rec.overrideClass) + ":" + lower(rec.appearanceName);

    // 2. Parse existing overrides array (preserve unknown fields verbatim).
    json root;
    if (fs::exists(manifestPath)) {
        std::ifstream f(manifestPath);
        try { f >> root; }
        catch (...) { out.message = "central models.json is not valid JSON — refusing to overwrite"; return out; }
    }
    // hunt 095-02: an existing manifest whose shape we do not understand is never replaced by an empty one.
    const bool preExistedEarly = fs::exists(manifestPath);
    if (!root.is_object() || !root.contains("overrides") || !root["overrides"].is_array()) {
        if (preExistedEarly) { out.message = "central models.json has no 'overrides' array - refusing to overwrite"; return out; }
        root = json{{"overrides", json::array()}};
    }
    const size_t countBefore = root["overrides"].size();

    // 3. Serialize this record via the existing serializer, take its single object.
    json oneRoot;
    try { oneRoot = json::parse(ToModelsJson(std::vector<WorkbenchOverride>{rec})); }
    catch (...) { out.message = "internal: failed to serialize record"; return out; }
    if (!oneRoot.contains("overrides") || !oneRoot["overrides"].is_array() || oneRoot["overrides"].empty()) {
        out.message = "internal: serializer produced no record"; return out;
    }
    json newObj = oneRoot["overrides"][0];

    // 4. Splice by key: replace same "replaces", else append.
    bool replaced = false;
    for (auto& e : root["overrides"]) {
        // Skip malformed entries defensively (replaces missing or non-string) — never throw.
        if (e.is_object() && e.contains("replaces") && e["replaces"].is_string()
            && lower(e["replaces"].get<std::string>()) == key) {
            e = newObj; replaced = true; break;   // NOTE: replaced entry is rewritten from the
                                                  // workbench record; any non-MVP JSON fields on it
                                                  // are intentionally dropped (workbench-origin record).
        }
    }
    if (!replaced) root["overrides"].push_back(newObj);

    // hunt 095-02: refuse an empty or shrunk result (a merge only replaces or appends).
    if (root["overrides"].empty() || root["overrides"].size() < countBefore) {
        out.message = "merge would empty or shrink the central manifest - refusing"; return out;
    }

    // 5. .bak (if a file exists; a failed backup aborts), then atomic temp -> rename.
    std::error_code ec;
    const bool preExisted = fs::exists(manifestPath);
    if (preExisted) {
        fs::copy_file(manifestPath, manifestPath + ".bak", fs::copy_options::overwrite_existing, ec);
        if (ec) { out.message = "cannot write .bak backup - refusing to overwrite"; return out; }
    }
    std::string tmp = manifestPath + ".tmp";
    { std::ofstream o(tmp, std::ios::binary);
      if (!o) { out.message = "cannot open temp for write"; return out; }
      o << root.dump(2) << "\n";
      if (!o.good()) { o.close(); fs::remove(tmp, ec); out.message="write failed"; return out; } }
    fs::rename(tmp, manifestPath, ec);
    if (ec) { fs::remove(tmp, ec); out.message="atomic rename failed"; return out; }

    // 6. Round-trip verify via the engine-faithful registry.
    ModelOverrideRegistry g;
    g.loadFromFile(manifestPath, fs::path(manifestPath).parent_path().string());
    if (g.resolve(rec.overrideClass.c_str(), rec.appearanceName.c_str()) == nullptr) {
        if (preExisted && fs::exists(manifestPath + ".bak")) {
            fs::copy_file(manifestPath + ".bak", manifestPath,
                          fs::copy_options::overwrite_existing, ec);
            out.message = "round-trip verify failed — rolled back to .bak";
        } else {
            // No prior file existed; remove the freshly-written broken manifest.
            fs::remove(manifestPath, ec);
            out.message = "round-trip verify failed — removed new (no prior file to restore)";
        }
        return out;
    }

    out.ok = true;
    out.replacedExisting = replaced;
    out.recordCount = g.count();
    out.message = replaced ? "replaced existing record" : "appended new record";
    return out;
}
