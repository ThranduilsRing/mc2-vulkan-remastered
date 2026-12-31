// Item 1060: reads the mission FITs for code/career_catalog.h: the base game's through the file index (files a mod serves are not the base game's
// and are skipped), the installed packs' straight from their folders, because a pack is mounted only while one of its maps is played.
#include "career_catalog.h"
#include "file.h"
#include "utilities.h"
#include "vfs.h"
#include "../GameOS/gameos/utils/mc2log.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GuiRuntime/PlayerSettings.h"

#include <chrono>
#include <exception>
#include <filesystem>
#include <fstream>
#include <functional>
#include <future>
#include <iterator>

namespace mc2::career {
namespace {
using Clock = std::chrono::steady_clock;
long long msSince(Clock::time_point began) { return std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - began).count(); }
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
    const auto began = Clock::now();
    BaseMaps maps;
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
            if (const auto [same, fresh] = maps.texts.emplace(std::hash<std::string>{}(text), mission); !fresh) why = "same map as " + same->second;
        if (!why.empty()) {
            ++maps.leftOut;
            MC2_LOG(Core, Info, "[CAREER v1] event=map_left_out mission={} reason=\"{}\"", mission, why);
            continue;
        }
        std::string title = facts.titleId ? cLoadString(static_cast<unsigned int>(facts.titleId)) : facts.title;
        if (title.empty() || !textOk(title)) title = mission;
        maps.listed.push_back({mission, std::move(title), facts.dropLimit, facts.objectivePay, {}});
    }
    MC2_LOG(Core, Info, "[CAREER v1] event=maps listed={} left_out={} ms={}", maps.listed.size(), maps.leftOut, msSince(began));
    return maps;
}

std::string packFile(std::string_view pack, std::string_view mission, std::string_view extension) {
    return PlayerFrontEnd::onDisk("mods/" + std::string(pack) + "/data/missions/" + std::string(mission) + std::string(extension)).generic_string();
}
// Runs on a thread of its own: plain file reads only, no log, no file index, no string catalogue.
std::vector<PackFile> readPackFiles(const std::vector<PlayerFrontEnd::CampaignMenuEntry>& rows) {
    std::vector<PackFile> files;
    std::map<std::string, std::string> needs;   // pack -> what it lacks, "" = complete
    try {
        for (const auto& row : rows) {
            PackFile f;
            if (!row.unavailable.empty() || !PlayerFrontEnd::splitPackMission(row.key, f.map.pack, f.map.mission)) continue;   // not installed
            if (!needs.contains(f.map.pack)) needs[f.map.pack] = PlayerFrontEnd::missingDeclaredPacks(std::filesystem::path("mods") / f.map.pack, "mods");
            std::ifstream in(packFile(f.map.pack, f.map.mission, ".fit"), std::ios::binary);   // path-audit: loose-only; a pack that is not mounted
            const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
            const auto facts = mapFacts(text);
            std::error_code ec;
            const bool pak = std::filesystem::is_regular_file(packFile(f.map.pack, f.map.mission, ".pak"), ec);   // path-audit: loose-only; a pack that is not mounted
            f.refusal = needs[f.map.pack].empty() ? mapRefusal(f.map.mission, facts, pak) : needs[f.map.pack];
            f.text = std::hash<std::string>{}(text);
            // A name given by a string number belongs to the pack's own string table, which is not mounted: the file name says it then.
            f.map.title = facts.titleId || facts.title.empty() || !textOk(facts.title) ? f.map.mission : facts.title;
            f.map.dropLimit = facts.dropLimit;
            f.map.objectivePay = facts.objectivePay;
            files.push_back(std::move(f));
        }
    } catch (const std::exception&) {
        return files;   // a folder that cannot be read ends the list; the maps found so far are offered
    }
    return files;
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

const PackMaps& packMaps(bool wait) {
    static PackMaps maps;
    static std::future<std::vector<PackFile>> reading;
    static Clock::time_point began;
    if (maps.ready) return maps;
    if (!reading.valid()) {
        began = Clock::now();
        reading = std::async(std::launch::async, [rows = PlayerFrontEnd::scanPackMissions()]() mutable { return readPackFiles(rows.get()); });
    }
    if (!wait && reading.wait_for(std::chrono::seconds(0)) != std::future_status::ready) return maps;
    const auto files = reading.get();
    maps = listPackMaps(files, baseMaps().texts, [](const CareerMap& map, const std::string& why) {
        MC2_LOG(Core, Info, "[CAREER v1] event=map_left_out mod={} mission={} reason=\"{}\"", map.pack, map.mission, why);
    });
    MC2_LOG(Core, Info, "[CAREER v1] event=pack_maps listed={} left_out={} ms={}", maps.listed.size(), maps.leftOut, msSince(began));
    return maps;
}

Qualified qualifyPackMap(std::string_view pack, std::string_view mission) {
    MissionFacts f;
    f.mission = std::string(mission);
    // The index does not know these paths, so the digest is made of the file itself: the same bytes, and the same digest, as once the pack is mounted.
    f.fitDigest = mc2::vfs::contentDigest(packFile(pack, mission, ".fit"));
    f.pakDigest = mc2::vfs::contentDigest(packFile(pack, mission, ".pak"));
    f.fitOwner = f.pakOwner = std::string(pack);
    return qualify(packGround(pack), pack, f, knownBadMissions);
}
}  // namespace mc2::career
