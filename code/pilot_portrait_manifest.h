#pragma once
// Pilot -> portrait manifest. Written offline (tools/pilot_portrait_manifest.py): every pilot profile (file stem) names its portrait
// image explicitly, so the runtime never derives a portrait from PictureIndex arithmetic or a sheet's cell grid.
// Format: {"version":1,"default":"data/art/pilots/26.png","pilots":{"pmwflash":"data/art/pilots/06.png", ...}}
#include "../3rdparty/include/nlohmann/json.hpp"
#include <algorithm>
#include <cctype>
#include <filesystem>
#include <string>
#include <string_view>
#include <unordered_map>

namespace unit_icons {

struct PortraitManifest {
    std::string defaultFile;                                // portrait for a pilot no manifest names
    std::unordered_map<std::string, std::string> files;     // lower-case pilot stem -> image path (data/art/pilots/...)

    static std::string lower(std::string_view text) {
        std::string out(text);
        std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return out;
    }
    // Later merges override earlier ones: apply stock first, then dependencies, then the active mod. False on malformed text.
    bool merge(std::string_view text) {
        const auto doc = nlohmann::json::parse(text.begin(), text.end(), nullptr, false);
        if (!doc.is_object() || !doc.contains("pilots") || !doc["pilots"].is_object()) return false;
        if (doc.contains("default") && doc["default"].is_string()) defaultFile = doc["default"].get<std::string>();
        for (const auto& [stem, file] : doc["pilots"].items())
            if (file.is_string()) files[lower(stem)] = file.get<std::string>();
        return true;
    }
    // The manifest's image path for a pilot; empty when unmapped.
    std::string_view find(std::string_view stem) const {
        const auto it = files.find(lower(stem));
        return it == files.end() ? std::string_view{} : std::string_view(it->second);
    }
    // Registry key of a manifest image path: "data/art/pilots/06.png" -> "pilot/06".
    static std::string iconKey(std::string_view file) {
        constexpr std::string_view root = "data/art/pilots/";
        std::string path = lower(std::filesystem::path(std::string(file)).generic_string());
        if (path.starts_with(root)) path.erase(0, root.size());
        if (const auto dot = path.find_last_of('.'); dot != std::string::npos) path.erase(dot);
        return "pilot/" + path;
    }
};

}  // namespace unit_icons
