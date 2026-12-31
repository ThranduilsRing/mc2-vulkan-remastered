#pragma once
// Where the Game List finds the first-mission preview of a campaign that lives in a mod folder (mods/<mod>, then its dependencies).
#include <filesystem>
#include <fstream>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>
#include "../3rdparty/include/nlohmann/json.hpp"

namespace mc2::campaign_preview {
namespace fs = std::filesystem;

// The value of `<type> <key> = "value"` inside [block] of FIT text; empty when absent.
inline std::string fitValue(std::string_view text, std::string_view block, std::string_view key) {
    std::istringstream in{std::string(text)};
    bool inBlock = false;
    for (std::string line; std::getline(in, line);) {
        if (const auto c = line.find("//"); c != std::string::npos) line.erase(c);
        const auto first = line.find_first_not_of(" \t\r");
        if (first == std::string::npos) continue;
        if (line[first] == '[') { inBlock = line.compare(first + 1, block.size() + 1, std::string(block) + "]") == 0; continue; }
        const auto eq = line.find('=');
        if (!inBlock || eq == std::string::npos) continue;
        std::istringstream head(line.substr(0, eq));
        std::string type, name;
        head >> type >> name;
        if (name != key) continue;
        auto value = line.substr(eq + 1);
        const auto a = value.find_first_not_of(" \t\"");
        const auto b = value.find_last_not_of(" \t\r\";");
        return a == std::string::npos ? std::string() : value.substr(a, b - a + 1);
    }
    return {};
}

inline std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);   // path-audit: loose-only; a campaign preview inside a mod folder is never packed.
    return std::string(std::istreambuf_iterator<char>(f), {});
}

// The mod's own folder first, then each dependency listed in its mod.json.
inline std::vector<fs::path> modRoots(const fs::path& modsRoot, std::string_view mod) {
    std::vector<fs::path> roots{modsRoot / std::string(mod)};
    auto json = nlohmann::json::parse(slurp(roots.front() / "mod.json"), nullptr, false);
    if (json.is_object() && json.contains("dependencies") && json["dependencies"].is_array())
        for (const auto& dep : json["dependencies"])
            if (dep.is_string()) {
                std::istringstream ids(dep.get<std::string>());
                for (std::string id; std::getline(ids, id, ',');) {
                    id.erase(0, id.find_first_not_of(' ')); id.erase(id.find_last_not_of(' ') + 1);
                    if (!id.empty()) roots.push_back(modsRoot / id);
                }
            }
    return roots;
}

// Preview sources for a campaign's first mission, best first; an empty path is a source that does not exist.
struct Plan {
    std::string mission;      // Group0Mission0 FileName
    fs::path missionFit;      // data/missions/<mission>.fit (description)
    fs::path png;             // data/art/missionmaps/<stem>.png
    fs::path pak;             // data/missions/<mission>.pak (packet 3 is a TGA thumbnail when authored)
    fs::path colormap;        // the terrain colour map the mission names, used to generate a preview
    bool hasSource() const { return !png.empty() || !pak.empty() || !colormap.empty(); }
};

// `key` is a Game List row's hidden text, "<mod>::<fit>" for a campaign that lives in a mod folder (PlayerFrontEnd::splitCampaignKey).
inline Plan missionPlan(const fs::path& modsRoot, std::string_view mod, std::string_view mission) {
    const auto roots = modRoots(modsRoot, mod);
    Plan p;
    p.mission = mission;
    const auto stem = fs::path(p.mission).stem().string();
    auto find = [&](const fs::path& rel) { for (const auto& r : roots) if (fs::exists(r / rel)) return r / rel; return fs::path(); };
    for (const auto& root : roots) {
        auto fit = root / "data/missions" / (stem + ".fit");
        auto pak = root / "data/missions" / (stem + ".pak");
        auto png = root / "data/art/missionmaps" / (stem + ".png");
        if (fs::exists(fit)) p.missionFit = std::move(fit);
        if (fs::exists(pak)) p.pak = std::move(pak);
        if (fs::exists(png)) p.png = std::move(png);
        if (!p.missionFit.empty() || !p.pak.empty() || !p.png.empty()) break;
    }
    if (p.missionFit.empty()) p.missionFit = find(fs::path("data/missions") / (stem + ".fit"));
    std::string color = p.missionFit.empty() ? std::string() : fitValue(slurp(p.missionFit), "ColorMap", "ColorMapName");
    if (color.empty()) color = p.mission;
    for (const char* suffix : {".burnin.jpg", ".burnin.tga", ".tga", ".jpg", ".png"})
        if (p.colormap.empty()) p.colormap = find(fs::path("data/textures") / (color + suffix));
    return p;
}

inline std::optional<Plan> plan(const fs::path& modsRoot, std::string_view key) {
    const auto at = key.find("::");
    if (at == std::string_view::npos || at == 0 || at + 2 >= key.size()) return std::nullopt;
    const auto mod = key.substr(0, at), fit = key.substr(at + 2);
    const auto roots = modRoots(modsRoot, mod);
    const auto mission = fitValue(slurp(roots.front() / "data" / "campaign" / (std::string(fit) + ".fit")), "Group0Mission0", "FileName");
    if (mission.empty()) return std::nullopt;
    return missionPlan(modsRoot, mod, mission);
}
}  // namespace mc2::campaign_preview
