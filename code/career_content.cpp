// GAMEPLAY-18.4 (career B1): engine glue for code/career_content.h. Reads the mounted campaign FIT for its mission order and
// asks the VFS which bytes (and which mod) serve each mission's FIT/PAK. Front end only: no sim state is read or written.
#include "career_content.h"
#include "career_story.h"
#include "cident.h"
#include "file.h"
#include "inifile.h"
#include "paths.h"
#include "vfs.h"
#include "../GuiRuntime/PlayerFrontEnd.h"
#include "../GameOS/gameos/utils/mc2log.h"

#include <chrono>
#include <format>

namespace mc2::career {
namespace {
constexpr long maxGroups = 256, maxMissionsPerGroup = 64;   // a campaign FIT past these is refused (the stock reader caps groups too)

std::string readFileName(FitIniFile& file) {
    char buffer[maxText]{};
    if (file.readIdString("FileName", buffer, sizeof(buffer) - 1) != NO_ERR) return {};
    return buffer;
}
std::string ownerOf(std::string_view path) {
    const char* owner = LookupModOwner(std::string(path).c_str());
    return owner ? std::string(owner) : std::string();
}
}

std::vector<CampaignMission> campaignMissionOrder(std::string_view campaign) {
    std::vector<CampaignMission> out;
    FullPathFileName path;
    path.init(campaignPath, std::string(campaign).c_str(), ".fit");
    FitIniFile file;
    if (file.open(path) != NO_ERR) return out;
    long groups = 0;
    if (file.seekBlock("Campaign") != NO_ERR || file.readIdLong("GroupCount", groups) != NO_ERR || groups < 1 || groups > maxGroups) {
        file.close();
        return out;
    }
    for (long g = 0; g < groups; ++g) {
        long missions = 0;
        if (file.seekBlock(std::format("Group{}", g).c_str()) != NO_ERR || file.readIdLong("MissionCount", missions) != NO_ERR) continue;
        for (long m = 0; m < std::min(missions, maxMissionsPerGroup); ++m) {
            if (file.seekBlock(std::format("Group{}Mission{}", g, m).c_str()) != NO_ERR) continue;
            std::string name = readFileName(file);
            if (name.empty() || std::any_of(out.begin(), out.end(), [&](const CampaignMission& c) { return c.mission == name; })) continue;
            bool playLogistics = true;   // as LogisticsMissionInfo::init reads it: a missing key is TRUE
            if (file.readIdBoolean("PlayLogistics", playLogistics) != NO_ERR) playLogistics = true;
            out.push_back({std::move(name), !playLogistics});
        }
    }
    file.close();
    return out;
}

namespace {
std::optional<std::string> readText(const char* path) {
    File file;
    if (file.open(path) != NO_ERR) return std::nullopt;
    std::string bytes(file.fileSize(), '\0');
    const long got = bytes.empty() ? 0 : file.read(reinterpret_cast<MemoryPtr>(bytes.data()), static_cast<long>(bytes.size()));
    file.close();
    if (got != static_cast<long>(bytes.size())) return std::nullopt;
    return bytes;
}
}

std::expected<Story, std::string> loadStory(std::string_view id) {
    const std::string storyFile = "data/career/story/" + std::string(id) + ".fit";
    const auto storyText = readText(storyFile.c_str());
    if (!storyText) return std::unexpected("the story file " + storyFile + " cannot be read");
    const std::string campaign = storyCampaign(*storyText);
    FullPathFileName path;
    path.init(campaignPath, campaign.c_str(), ".fit");
    const auto campaignText = readText(path);
    if (!campaignText) return std::unexpected("the campaign file " + campaign + ".fit cannot be read");
    auto chain = readChain(*campaignText);
    if (!chain) return std::unexpected(chain.error());
    return readStory(id, *storyText, *chain);
}

MissionFacts missionFacts(std::string_view mission) {
    MissionFacts f;
    f.mission = std::string(mission);
    const std::string fit = std::string(missionPath) + f.mission + ".fit", pak = std::string(missionPath) + f.mission + ".pak";
    f.fitDigest = mc2::vfs::contentDigest(fit);
    f.pakDigest = mc2::vfs::contentDigest(pak);
    f.fitOwner = ownerOf(fit);
    f.pakOwner = ownerOf(pak);
    return f;
}

namespace {
// An edit to a mission FIT or PAK that the VFS index did not see (no rebuild, so no generation bump) still changes the digests
// the launch recomputes. contentDigest is a stat-only memo hit, but the career window asks every frame: look at most once a second.
bool factsStale(const std::vector<MissionFacts>& cachedFacts) {
    static std::chrono::steady_clock::time_point lastLook;
    const auto now = std::chrono::steady_clock::now();
    if (lastLook != std::chrono::steady_clock::time_point{} && now - lastLook < std::chrono::seconds(1)) return false;
    lastLook = now;
    for (const MissionFacts& f : cachedFacts) {
        const MissionFacts fresh = missionFacts(f.mission);
        if (fresh.fitDigest != f.fitDigest || fresh.pakDigest != f.pakDigest) return true;
    }
    return false;
}
}

std::expected<Ground, std::string> mountedGround(Order order, std::string_view chosen) {
    const std::string active = PlayerFrontEnd::activeModId();
    std::vector<ModCampaign> campaigns;
    if (order != Order::allMaps && !active.empty())
        for (const auto& entry : mc2::vfs::enumerate("data/campaign/", ".fit"))
            if (entry.provider == mc2::vfs::Provider::Mod && entry.mountName == active) {
                const std::string campaign = campaignStem(entry.key);
                campaigns.push_back({campaign, campaignMissionOrder(campaign).size()});
            }
    return groundFor(order, active, campaigns, chosen);
}

std::vector<Qualified> qualifyMounted(const Ground& ground) {
    // The career window asks every frame: the verdicts are kept until the ground, the mounted mod or the VFS index changes (a mod switch or
    // a rebuild bumps the generation), so the FIT parse, the digests and the log lines run once per mount.
    static std::string cachedMod;
    static Ground cachedGround;
    static std::uint64_t cachedGeneration = 0;
    static std::vector<Qualified> cached;
    static std::vector<MissionFacts> cachedFacts;
    static bool haveCache = false;
    const std::string active = PlayerFrontEnd::activeModId();
    const std::uint64_t generation = mc2::vfs::generation();
    if (haveCache && cachedMod == active && cachedGround == ground && cachedGeneration == generation && !factsStale(cachedFacts)) return cached;
    std::vector<MissionFacts> facts;
    if (active == ground.mod)
        for (const auto& [mission, authoredUnits] : campaignMissionOrder(ground.campaign)) {
            facts.push_back(missionFacts(mission));
            facts.back().authoredUnits = authoredUnits;
        }
    auto verdicts = qualifyAll(ground, active, facts, knownBadMissions);
    for (const auto& q : verdicts)
        MC2_LOG(Core, Info, "[CAREER v1] event=qualify mod={} mission={} approved={} fingerprint={} reason=\"{}\"", q.source.mod.empty() ? "-" : q.source.mod,
            q.source.mission, q.source.approved ? 1 : 0, q.source.fingerprint.empty() ? "-" : q.source.fingerprint, q.reason);
    if (verdicts.empty())
        MC2_LOG(Core, Info, "[CAREER v1] event=qualify mod={} mission=- approved=0 fingerprint=- reason=\"campaign {} is not mounted\"",
            active.empty() ? "-" : active, ground.campaign.empty() ? "-" : ground.campaign);
    cachedMod = active; cachedGround = ground; cachedGeneration = mc2::vfs::generation(); cached = verdicts; cachedFacts = std::move(facts); haveCache = true;
    return verdicts;
}

Qualified qualifyMountedMission(const Ground& ground, std::string_view mission) {
    return qualify(ground, PlayerFrontEnd::activeModId(), missionFacts(mission), knownBadMissions);
}
}
