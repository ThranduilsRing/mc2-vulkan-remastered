// ORDER 2147 (career story, drafts/career/story.md sections 2, 5, 6). Engine-free: a campaign file read as a chain of groups, and the small
// story file (data/career/story/<id>.fit) that says what the campaign file cannot. The place in the chain follows from the company's `completed`
// list under the keys storyKey(id, mission): nothing is added to the save. career_content.cpp reads the files (loadStory).
#pragma once
#include "career_state.h"

#include <expected>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace mc2::career {
struct StoryMission {
    std::string name, purchaseFile, videoOverride;
    bool mandatory = false, hidden = false;
    bool playLogistics = true, playSalvage = true, playPilotPromotion = true, playPurchasing = true, playSelection = false;   // a missing key is TRUE, as LogisticsMissionInfo reads it, except PlaySelection (FALSE there)
};
struct StoryGroup {
    long needed = 1, tune = 0;                          // NumberToComplete
    std::string operationFile, video, preVideo;
    std::vector<StoryMission> missions;
};
struct StoryChain {
    std::string finalVideo;
    std::vector<StoryGroup> groups;
};
struct StoryChapter { long firstGroup = 0, lastGroup = 0; std::string employer, against, title; };
// One row of the bar of the world: the shares (percent, together 100) once one of the named missions is won. truce: the Capellan and Lyran
// shares stand in a truce.
struct StorySide { std::vector<std::string> after; long capellans = 0, lyrans = 0, commonwealth = 0, bandits = 0, partisans = 0; bool truce = false; std::string news; };
struct Story {
    std::string id, campaign, world, from, until;
    bool lentLance = false;                             // Lance = "lent": every mission is flown with lent machines; else own, except lentMissions
    std::vector<std::string> lentMissions;
    std::vector<StoryChapter> chapters;
    std::vector<StorySide> sides;
    StoryChain chain;
};

namespace story_detail {
using Section = std::map<std::string, std::string>;     // lower-case key -> value
using Sections = std::map<std::string, Section>;        // lower-case section name
inline std::string lower(std::string s) {
    for (char& c : s) if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
    return s;
}
inline std::string_view trim(std::string_view s) {
    while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\r')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r' || s.back() == ';')) s.remove_suffix(1);
    return s;
}
// The FIT text grammar the base game reads: [Section], then `type key = value` lines (a string value in quotes), // comments.
inline Sections parseFit(std::string_view text) {
    Sections out;
    Section* current = nullptr;
    while (!text.empty()) {
        const auto end = text.find('\n');
        std::string_view line = trim(text.substr(0, end));
        text = end == std::string_view::npos ? std::string_view() : text.substr(end + 1);
        if (line.empty() || line.starts_with("//")) continue;
        if (line.front() == '[') {
            const auto close = line.find(']');
            current = close == std::string_view::npos ? nullptr : &out[lower(std::string(line.substr(1, close - 1)))];
            continue;
        }
        const auto eq = line.find('=');
        if (!current || eq == std::string_view::npos) continue;
        std::string_view key = trim(line.substr(0, eq)), value = trim(line.substr(eq + 1));
        if (const auto sp = key.find_last_of(" \t"); sp != std::string_view::npos) key = key.substr(sp + 1);   // drop the type word
        if (!value.empty() && value.front() == '"') {   // a quoted string ends at its closing quote: a comment after it is not part of it
            const auto close = value.find('"', 1);
            value = value.substr(1, close == std::string_view::npos ? std::string_view::npos : close - 1);
        } else if (const auto comment = value.find("//"); comment != std::string_view::npos) value = trim(value.substr(0, comment));
        (*current)[lower(std::string(key))] = std::string(value);
    }
    return out;
}
inline std::string text(const Section& s, const char* key) {
    const auto it = s.find(key);
    return it == s.end() ? std::string() : it->second;
}
inline bool number(const Section& s, const char* key, long& out) {   // false when present but not a whole number
    const auto it = s.find(key);
    if (it == s.end()) return true;
    const std::string& v = it->second;
    if (const auto hex = v.find("0x"); hex != std::string::npos) {   // as FitIniFile::textToLong: 32 bits, digits up to the first other character
        std::uint32_t bits = 0;
        for (std::size_t i = hex + 2; i < v.size(); ++i) {
            const char c = v[i];
            const int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) break;
            bits = (bits << 4) | static_cast<std::uint32_t>(d);
        }
        out = static_cast<std::int32_t>(bits);
        return true;
    }
    if (v.empty() || v.size() > 9 || !std::all_of(v.begin() + (v[0] == '-'), v.end(), [](char c) { return c >= '0' && c <= '9'; }) || v == "-") return false;
    out = std::stol(v);
    return true;
}
inline bool flag(const Section& s, const char* key, bool& out) {
    const auto it = s.find(key);
    if (it == s.end()) return true;
    const std::string v = lower(it->second);
    if (v == "true" || v == "1") out = true;
    else if (v == "false" || v == "0") out = false;
    else return false;
    return true;
}
inline const Section* find(const Sections& all, const std::string& name) {
    const auto it = all.find(lower(name));
    return it == all.end() ? nullptr : &it->second;
}
inline std::vector<std::string> list(std::string_view v) {   // "a, b" -> a, b
    std::vector<std::string> out;
    while (!v.empty()) {
        const auto comma = v.find(',');
        if (const auto item = trim(v.substr(0, comma)); !item.empty()) out.emplace_back(item);
        v = comma == std::string_view::npos ? std::string_view() : v.substr(comma + 1);
    }
    return out;
}
inline bool isDate(std::string_view d) {   // YYYY-MM-DD
    return d.size() == 10 && d[4] == '-' && d[7] == '-' && std::all_of(d.begin(), d.end(), [](char c) { return c == '-' || (c >= '0' && c <= '9'); });
}
}   // namespace story_detail

inline constexpr long maxStoryGroups = 256, maxStoryMissionsPerGroup = 64;   // as campaignMissionOrder

// The campaign file as a chain. The text says why not, for a file that cannot be one.
inline std::expected<StoryChain, std::string> readChain(std::string_view fitText) {
    using namespace story_detail;
    const Sections all = parseFit(fitText);
    const Section* head = find(all, "Campaign");
    long groups = 0;
    if (!head || !number(*head, "groupcount", groups) || groups < 1 || groups > maxStoryGroups) return std::unexpected("the campaign file has no usable [Campaign] GroupCount");
    StoryChain chain;
    chain.finalVideo = text(*head, "finalvideo");
    std::set<std::string> seen;
    for (long g = 0; g < groups; ++g) {
        const Section* gs = find(all, "Group" + std::to_string(g));
        long count = 0;
        StoryGroup group;
        if (!gs || !number(*gs, "missioncount", count) || !number(*gs, "numbertocomplete", group.needed) || !number(*gs, "tune", group.tune) || count < 1 || count > maxStoryMissionsPerGroup)
            return std::unexpected("group " + std::to_string(g) + " is missing or has no usable MissionCount, NumberToComplete or Tune");
        group.operationFile = text(*gs, "operationfile"); group.video = text(*gs, "video"); group.preVideo = text(*gs, "prevideo");
        for (long m = 0; m < count; ++m) {
            const std::string where = "group " + std::to_string(g) + " mission " + std::to_string(m);
            const Section* ms = find(all, "Group" + std::to_string(g) + "Mission" + std::to_string(m));
            StoryMission mission;
            if (!ms || text(*ms, "filename").empty() || !textOk(text(*ms, "filename"))) return std::unexpected(where + " has no usable FileName");
            mission.name = lower(text(*ms, "filename"));
            mission.purchaseFile = text(*ms, "purchasefile"); mission.videoOverride = text(*ms, "videooverride");
            if (!flag(*ms, "mandatory", mission.mandatory) || !flag(*ms, "hidden", mission.hidden) || !flag(*ms, "playlogistics", mission.playLogistics) ||
                !flag(*ms, "playsalvage", mission.playSalvage) || !flag(*ms, "playpilotpromotion", mission.playPilotPromotion) ||
                !flag(*ms, "playpurchasing", mission.playPurchasing) || !flag(*ms, "playselection", mission.playSelection))
                return std::unexpected(where + " has a flag that is not TRUE or FALSE");
            if (!seen.insert(mission.name).second) return std::unexpected(where + " names " + mission.name + " a second time");
            group.missions.push_back(std::move(mission));
        }
        if (group.needed < 1 || group.needed > count) return std::unexpected("group " + std::to_string(g) + " needs more missions than it has");
        chain.groups.push_back(std::move(group));
    }
    return chain;
}

// The missions a company may fly now, given the ones it has won (bare mission names): the rule of LogisticsMissionInfo::setMissionComplete.
// A group ends when enough of its missions are won and none that is mandatory is left; a hidden mission appears once enough are won; the
// chain is over when no group is left (empty).
inline std::vector<std::string> openMissions(const StoryChain& chain, const std::set<std::string>& won) {
    for (const auto& group : chain.groups) {
        long done = 0;
        bool mandatoryLeft = false;
        for (const auto& m : group.missions) {
            if (won.contains(m.name)) ++done;
            else if (m.mandatory) mandatoryLeft = true;
        }
        if (done >= group.needed && !mandatoryLeft) continue;
        std::vector<std::string> open;
        for (const auto& m : group.missions)
            if (!won.contains(m.name) && (!m.hidden || done >= group.needed)) open.push_back(m.name);
        return open;
    }
    return {};
}
// The missions of this story a company has won: only its own keys count, so a win of the same map as an ordinary contract does not.
inline std::set<std::string> storyWins(const State& state, std::string_view id) {
    std::set<std::string> won;
    const std::string prefix = std::string(storyKeyPrefix) + std::string(id) + "/";
    for (const auto& key : state.completed)
        if (key.starts_with(prefix)) won.insert(key.substr(prefix.size()));
    return won;
}
inline std::vector<std::string> openMissions(const Story& story, const State& state) { return openMissions(story.chain, storyWins(state, story.id)); }
// The chapter a mission is flown in (index into story.chapters), -1 = not in the chain.
inline long chapterOf(const Story& story, std::string_view mission) {
    for (long g = 0; g < std::ssize(story.chain.groups); ++g)
        for (const auto& m : story.chain.groups[g].missions)
            if (m.name == mission)
                for (long c = 0; c < std::ssize(story.chapters); ++c)
                    if (g >= story.chapters[c].firstGroup && g <= story.chapters[c].lastGroup) return c;
    return -1;
}
inline bool lentFor(const Story& story, std::string_view mission) {
    return story.lentLance || std::find(story.lentMissions.begin(), story.lentMissions.end(), mission) != story.lentMissions.end();
}

// The story file on top of its campaign's chain. An error text = the story is not offered.
inline std::expected<Story, std::string> readStory(std::string_view id, std::string_view storyText, const StoryChain& chain) {
    using namespace story_detail;
    const Sections all = parseFit(storyText);
    const Section* head = find(all, "Story");
    if (id.empty() || !std::all_of(id.begin(), id.end(), [](char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; })) return std::unexpected("the story id is not lower-case letters, digits and _");
    if (!head) return std::unexpected("the story file has no [Story] block");
    Story story;
    story.id = std::string(id); story.chain = chain;
    story.campaign = text(*head, "campaign"); story.world = text(*head, "world"); story.from = text(*head, "from"); story.until = text(*head, "until");
    if (story.campaign.empty() || story.world.empty() || !textOk(story.campaign) || !textOk(story.world)) return std::unexpected("Campaign or World is empty or unusable");
    if (!isDate(story.from) || !isDate(story.until) || story.from >= story.until) return std::unexpected("From and Until must be dates YYYY-MM-DD, From before Until");
    const std::string lance = lower(text(*head, "lance").empty() ? "own" : text(*head, "lance"));
    if (lance != "own" && lance != "lent") return std::unexpected("Lance must be own or lent");
    story.lentLance = lance == "lent";
    story.lentMissions = list(text(*head, "lentlance"));
    std::set<std::string> names;
    for (const auto& g : chain.groups) for (const auto& m : g.missions) names.insert(m.name);
    for (auto& m : story.lentMissions) {
        m = lower(m);
        if (!names.contains(m)) return std::unexpected("LentLance names " + m + ", which the campaign does not have");
    }
    long chapters = 0, sides = 0;
    if (!number(*head, "chaptercount", chapters) || !number(*head, "sidecount", sides) || chapters < 1 || chapters > 16 || sides < 0 || sides > 64) return std::unexpected("ChapterCount or SideCount is missing or out of range");
    long next = 0;
    for (long c = 0; c < chapters; ++c) {
        const Section* cs = find(all, "Chapter" + std::to_string(c));
        StoryChapter chapter;
        if (!cs || !number(*cs, "firstgroup", chapter.firstGroup) || !number(*cs, "lastgroup", chapter.lastGroup)) return std::unexpected("chapter " + std::to_string(c) + " is missing or has no usable FirstGroup, LastGroup");
        chapter.employer = text(*cs, "employer"); chapter.against = text(*cs, "against"); chapter.title = text(*cs, "title");
        if (chapter.employer.empty() || chapter.against.empty() || chapter.title.empty() || !textOk(chapter.employer) || !textOk(chapter.against) || !textOk(chapter.title))
            return std::unexpected("chapter " + std::to_string(c) + " needs Employer, Against and Title");
        if (chapter.firstGroup != next || chapter.lastGroup < chapter.firstGroup) return std::unexpected("chapter " + std::to_string(c) + " does not start where the one before ended");
        next = chapter.lastGroup + 1;
        story.chapters.push_back(std::move(chapter));
    }
    if (next != std::ssize(chain.groups)) return std::unexpected("the chapters do not cover every group of the campaign");
    for (long s = 0; s < sides; ++s) {
        const Section* ss = find(all, "Side" + std::to_string(s));
        StorySide side;
        if (!ss) return std::unexpected("side row " + std::to_string(s) + " is missing");
        side.after = list(lower(text(*ss, "after")));
        side.news = text(*ss, "news");
        if (side.after.empty() || !textOk(side.news) || !number(*ss, "capellans", side.capellans) || !number(*ss, "lyrans", side.lyrans) || !number(*ss, "commonwealth", side.commonwealth) ||
            !number(*ss, "bandits", side.bandits) || !number(*ss, "partisans", side.partisans) || !flag(*ss, "truce", side.truce))
            return std::unexpected("side row " + std::to_string(s) + " has no After, or a value that is not usable");
        for (const auto& a : side.after)
            if (a != "start" && !names.contains(a)) return std::unexpected("side row " + std::to_string(s) + " follows " + a + ", which the campaign does not have");
        if (side.capellans < 0 || side.lyrans < 0 || side.commonwealth < 0 || side.bandits < 0 || side.partisans < 0 ||
            side.capellans + side.lyrans + side.commonwealth + side.bandits + side.partisans != 100)
            return std::unexpected("side row " + std::to_string(s) + " does not add up to 100");
        story.sides.push_back(std::move(side));
    }
    return story;
}

// The campaign a story file names ("" = none), so the caller knows which campaign file to read for readStory.
inline std::string storyCampaign(std::string_view storyText) {
    const auto all = story_detail::parseFit(storyText);
    const auto* head = story_detail::find(all, "Story");
    return head ? story_detail::text(*head, "campaign") : std::string();
}

// Engine glue (career_content.cpp): data/career/story/<id>.fit and the campaign file it names. An error = not offered, the text goes to the log.
std::expected<Story, std::string> loadStory(std::string_view id);
}   // namespace mc2::career
