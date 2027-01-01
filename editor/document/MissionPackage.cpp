#include "MissionPackage.h"
#include "../../code/save_archive.h"
#include <cctype>
#include <fstream>
#include <map>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <nlohmann/json.hpp>

namespace mc2::editor_package {
namespace {
std::string lower(std::string text)
{
    for (auto& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}
std::string trimmed(const std::string& text)
{
    const auto first = text.find_first_not_of(" \t\r\n");
    return first == std::string::npos ? std::string{} : text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}
// The script the game runs for a mission FIT, read as mission init reads it: section [Script], the key without regard to case,
// ScenarioScript and, when that is empty, LegacyScenarioScript. The name is used whole (the game appends ".abl" to it).
std::string scenarioScript(const std::string& fit)
{
    std::string primary, legacy, section;
    std::istringstream lines(fit);
    for (std::string raw; std::getline(lines, raw);) {
        const auto line = trimmed(raw);
        if (line.empty() || line[0] == ';' || line.starts_with("//")) continue;
        if (line[0] == '[') { section = lower(trimmed(line.substr(1, line.find(']') - 1))); continue; }
        const auto equals = line.find('=');
        if (section != "script" || equals == std::string::npos) continue;
        const auto left = trimmed(line.substr(0, equals));
        const auto key = lower(left.substr(left.find_last_of(" \t") == std::string::npos ? 0 : left.find_last_of(" \t") + 1));
        auto value = trimmed(line.substr(equals + 1));
        if (value.size() >= 2 && value.front() == '"') value = value.substr(1, value.find('"', 1) - 1);
        if (key == "scenarioscript") primary = value;
        else if (key == "legacyscenarioscript") legacy = value;
    }
    return primary.empty() ? legacy : primary;
}
}

bool exportMissionPackage(const std::filesystem::path& mission,
    const std::filesystem::path& modsRoot, const std::string& id,
    const std::vector<std::string>& dependencies, std::string& status)
{
    return exportMissionPackage(mission, modsRoot, PackageInfo{id, {}, {}, {}, dependencies}, status);
}

bool exportMissionPackage(const std::filesystem::path& mission,
    const std::filesystem::path& modsRoot, const PackageInfo& info, std::string& status)
{
    const auto& id = info.id;
    const auto& dependencies = info.dependencies;
    namespace fs = std::filesystem;
    using nlohmann::json;
    try {
        const std::regex token("[a-z0-9][a-z0-9._-]*");
        if (!std::regex_match(id, token) || id.back() == '.')
            throw std::runtime_error("Use a lowercase mod id (letters, digits, dot, dash, underscore).");
        for (const auto& dependency : dependencies)
            if (!std::regex_match(dependency, token) || dependency == id)
                throw std::runtime_error("Invalid or self-referencing mod dependency.");
        const auto root = fs::absolute(modsRoot / id).lexically_normal();
        if (fs::exists(root)) throw std::runtime_error("Package folder already exists; choose a new mod id.");
        auto source = mission;
        source.replace_extension();
        const auto stem = source.filename().string();
        if (!std::regex_match(stem, std::regex("[A-Za-z0-9][A-Za-z0-9._-]*")) || stem.back() == '.')
            throw std::runtime_error("Invalid mission filename.");
        std::map<std::string, std::string> payload;
        for (const auto* suffix : {".pak", ".fit", "_purchase.fit", ".burnin.jpg", ".foliage.json", ".weather.json", ".biome.fit", ".plants", "_ai.fit", "_specials.fit"}) {
            const auto path = fs::path(source.string() + suffix);
            if (!fs::exists(path) && std::string_view(suffix) != ".pak" && std::string_view(suffix) != ".fit") continue;
            std::ifstream input(path, std::ios::binary);
            if (!input) throw std::runtime_error("Cannot read mission file: " + path.string());
            std::string bytes(std::istreambuf_iterator<char>{input}, {});
            if (input.bad()) throw std::runtime_error("Mission read failed: " + path.string());
            payload["data/missions/" + stem + suffix] = std::move(bytes);
        }
        // A script of the mission's own stem travels with it; another stem is a stock or other mission's, which the players need.
        std::string note;
        const auto script = scenarioScript(payload["data/missions/" + stem + ".fit"]);
        if (lower(script) == lower(stem)) {
            for (const auto* suffix : {".abl", ".abi", ".abx"}) {
                if (std::string_view(suffix) != ".abl" && !payload.contains("data/missions/" + stem + ".abl")) break;
                const auto path = fs::path(source.string() + suffix);
                if (!fs::exists(path)) continue;
                std::ifstream input(path, std::ios::binary);
                if (!input) throw std::runtime_error("Cannot read mission file: " + path.string());
                payload["data/missions/" + stem + suffix] = std::string(std::istreambuf_iterator<char>{input}, {});
            }
        } else if (!script.empty()) {
            note = " Uses the script of " + script + ": players need that mission too.";
        }
        json modInfo{{"id", id}, {"name", info.name.empty() ? id : info.name}, {"version", "1.0.0"},
            {"type", "campaign"}, {"dependencies", dependencies}};
        if (!info.author.empty()) modInfo["author"] = info.author;
        if (!info.description.empty()) modInfo["description"] = info.description;
        payload["mod.json"] = modInfo.dump(2) + '\n';
        payload["data/campaign/" + id + ".fit"] =
            "FITini\n[Campaign]\nst CampaignName = \"" + id + "\"\nl GroupCount = 1\nl CBills = 1000000\n"
            "[Group0]\nl NumberToComplete = 1\nl Tune = 0\nst Video = \"\"\nl MissionCount = 1\n"
            "[Group0Mission0]\nst FileName = \"" + stem + "\"\nb Mandatory = TRUE\nb CompletePrevious = FALSE\n"
            "b Hidden = FALSE\nb PlayLogistics = FALSE\nb PlaySalvage = FALSE\nb PlayPilotPromotion = FALSE\n"
            "b PlayPurchasing = FALSE\nb PlaySelection = FALSE\nst PurchaseFile = \"" +
            (payload.contains("data/missions/" + stem + "_purchase.fit") ? stem + "_purchase" : "purchase_All") + "\"\nFITend\n";
        json manifest{{"schema", "mc2-package/1"}, {"id", id}, {"name", id}, {"version", "1.0.0"},
            {"dependencies", json::array()}, {"files", json::array()}};
        for (const auto& dependency : dependencies)
            manifest["dependencies"].push_back({{"id", dependency}, {"version", "*"}});
        for (const auto& [path, bytes] : payload) {
            std::string hash;
            for (const auto byte : mc2::save::sha256({reinterpret_cast<const std::uint8_t*>(bytes.data()), bytes.size()})) {
                hash += "0123456789abcdef"[byte >> 4];
                hash += "0123456789abcdef"[byte & 15];
            }
            manifest["files"].push_back({{"path", path}, {"size", bytes.size()}, {"sha256", hash}});
        }
        payload["package.json"] = manifest.dump(2) + '\n';
        fs::create_directories(root.parent_path());
        if (!fs::create_directory(root)) throw std::runtime_error("Package folder already exists.");
        for (const auto& [path, bytes] : payload) {
            fs::create_directories((root / path).parent_path());
            std::ofstream output(root / path, std::ios::binary);
            output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
            output.close();
            if (!output) throw std::runtime_error("Package write failed; incomplete folder: " + root.string());
        }
        status = "Package ready: " + root.string() + " (Campaigns & mods)." + note;
        return true;
    } catch (const std::exception& error) {
        status = error.what();
        return false;
    }
}
}
