#pragma once
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace editor::launcher {
// Bytes of data/missions/<leaf> as the game resolves them (mod, loose or packed archive); nullopt when absent.
using MissionReader = std::function<std::optional<std::string>(const std::string& leaf)>;

// Campaign stems (mc2_NN) with both a .pak and a .fit among `files` (leaf names under data/missions/).
// Packed stock missions count: the list comes from the VFS, not the disk.
inline std::vector<std::string> campaignMissions(const std::vector<std::string>& files)
{
    std::vector<std::string> result;
    const auto has = [&files](const std::string& leaf) { return std::find(files.begin(), files.end(), leaf) != files.end(); };
    for (const auto& file : files) {
        const auto name = std::filesystem::path(file).stem().string();
        if (name.size() == 6 && name.starts_with("mc2_") && name[4] >= '0' && name[4] <= '9'
            && name[5] >= '0' && name[5] <= '9' && file == name + ".pak" && has(name + ".fit"))
            result.push_back(name);
    }
    std::sort(result.begin(), result.end());
    return result;
}

// Writes an editable copy under <install>/user-missions/<name>-N/; archives and loose stock files stay read-only.
inline std::filesystem::path copyCampaign(const std::filesystem::path& install, const std::string& name,
    const std::vector<std::string>& files, const MissionReader& read, std::error_code& error)
{
    const auto missions = campaignMissions(files);
    if (!std::binary_search(missions.begin(), missions.end(), name)) {
        error = std::make_error_code(std::errc::no_such_file_or_directory);
        return {};
    }
    const auto root = install / "user-missions";
    std::filesystem::create_directories(root, error);
    if (error) return {};
    std::filesystem::path destination;
    for (int copy = 1; !error; ++copy) {
        destination = root / (name + "-" + std::to_string(copy));
        if (std::filesystem::create_directory(destination, error)) break;
    }
    if (error) return {};
    for (const char* extension : {".pak", ".fit", ".abl"}) {
        const std::string leaf = name + extension;
        const auto bytes = read(leaf);
        if (!bytes && std::string(extension) == ".abl") continue;
        bool written = false;
        if (bytes) {
            std::ofstream out(destination / leaf, std::ios::binary);
            out.write(bytes->data(), static_cast<std::streamsize>(bytes->size()));
            written = out.good();
        }
        if (!written) {
            error = std::make_error_code(bytes ? std::errc::io_error : std::errc::no_such_file_or_directory);
            std::error_code cleanup;
            std::filesystem::remove_all(destination, cleanup);
            return {};
        }
    }
    return destination / (name + ".pak");
}
}
