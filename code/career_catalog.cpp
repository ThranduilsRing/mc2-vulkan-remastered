// Item 1060: reads the base game's mission FITs for code/career_catalog.h. Files a mod serves are not the base game's: they are skipped.
#include "career_catalog.h"
#include "file.h"
#include "utilities.h"
#include "vfs.h"
#include "../GameOS/gameos/utils/mc2log.h"

#include <chrono>
#include <functional>

namespace mc2::career {
namespace {
std::string readText(const std::string& path) {
    File file;
    if (file.open(path.c_str()) != NO_ERR) return {};
    std::string text(file.fileSize(), '\0');
    const long got = text.empty() ? 0 : file.read(reinterpret_cast<MemoryPtr>(text.data()), static_cast<long>(text.size()));
    file.close();
    text.resize(got > 0 ? std::min(static_cast<std::size_t>(got), text.size()) : 0);
    return text;
}
BaseMaps scanBaseMaps() {
    const auto began = std::chrono::steady_clock::now();
    BaseMaps maps;
    std::map<std::size_t, std::string> seen;   // FIT text hash -> the map listed with it
    std::vector<std::string> paths;
    for (const auto& entry : mc2::vfs::enumerate("data/missions/", ".fit"))
        if (entry.provider != mc2::vfs::Provider::Mod) paths.push_back(entry.key);
    std::sort(paths.begin(), paths.end());
    for (const auto& path : paths) {
        const std::string mission = campaignStem(path), text = readText(path);
        const auto facts = mapFacts(text);
        if (!facts.settings) continue;   // a map's side file (biome, lights), not a mission
        std::string why = mapRefusal(mission, facts, mc2::vfs::lookup("data/missions/" + mission + ".pak").has_value());
        if (why.empty())
            if (const auto [same, fresh] = seen.emplace(std::hash<std::string>{}(text), mission); !fresh) why = "same map as " + same->second;
        if (!why.empty()) {
            ++maps.leftOut;
            MC2_LOG(Core, Info, "[CAREER v1] event=map_left_out mission={} reason=\"{}\"", mission, why);
            continue;
        }
        std::string title = facts.titleId ? cLoadString(static_cast<unsigned int>(facts.titleId)) : facts.title;
        if (title.empty() || !textOk(title)) title = mission;
        maps.listed.push_back({mission, std::move(title), facts.dropLimit, facts.objectivePay});
    }
    MC2_LOG(Core, Info, "[CAREER v1] event=maps listed={} left_out={} ms={}", maps.listed.size(), maps.leftOut,
        std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - began).count());
    return maps;
}
}  // namespace

const BaseMaps& baseMaps() {
    static BaseMaps maps;
    static std::uint64_t scanned = 0;
    static bool have = false;
    if (!have || scanned != mc2::vfs::generation()) {   // a mod switch or a rebuild of the file index may change what the base game serves
        maps = scanBaseMaps();
        scanned = mc2::vfs::generation();
        have = true;
    }
    return maps;
}
}  // namespace mc2::career
