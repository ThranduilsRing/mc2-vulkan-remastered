// Trigger: code/career_story.h (order 2147: a campaign file read as a story chain), code/career_state.h (story keys in the list of wins).
#include "doctest.h"
#include "career_archive.h"
#include "career_story.h"
#include "inifile.h"
#include <cstdio>
#include <fstream>
#include <iterator>
#include <random>

using namespace mc2::career;

namespace {
// A campaign file of the form of the stock one: {needed, missions, last one hidden and mandatory}.
struct G { int needed, count; bool hiddenLast; };
const std::vector<G> shape{{1,1,0},{1,1,0},{1,1,0},{1,1,0},{1,1,0},{2,4,1},{1,1,0},{2,3,1},{3,4,1},{1,1,0},{2,4,1},{1,1,0},{1,1,0}};
std::string campaignText(const std::vector<G>& groups) {
    std::string t = "FITini\n[Campaign]\nl GroupCount = " + std::to_string(groups.size()) + "\nst FinalVideo = \"end.bik\"\n";
    int n = 0;
    for (size_t g = 0; g < groups.size(); ++g) {
        t += "[Group" + std::to_string(g) + "]\nl NumberToComplete = " + std::to_string(groups[g].needed) + "\nl MissionCount = " + std::to_string(groups[g].count) + "\nl Tune = 22\n";
        for (int m = 0; m < groups[g].count; ++m) {
            const bool last = groups[g].hiddenLast && m == groups[g].count - 1;
            char name[16]; std::snprintf(name, sizeof name, "mc2_%02d", ++n);
            t += "[Group" + std::to_string(g) + "Mission" + std::to_string(m) + "]\nst FileName = \"" + name + "\"\nb Mandatory = " + (last || groups[g].count == 1 ? "TRUE" : "False") + "\n" + (last ? "b Hidden = TRUE\n" : "");
        }
    }
    return t;
}
std::string names(const std::vector<std::string>& v) { std::string s; for (const auto& x : v) s += x + " "; return s; }
StoryChain chainOf(const std::string& text) { auto c = readChain(text); REQUIRE(c.has_value()); return *c; }

// The rule of LogisticsMissionInfo::setMissionComplete, kept as it is there (flags on the infos, moved on a win), as the reference.
struct Reference {
    struct Info { std::string name; bool completed = false, hidden = false, mandatory = false; };
    struct Group { long needed; std::vector<Info> infos; };
    std::vector<Group> groups; long stage = 0;
    explicit Reference(const StoryChain& c) { for (auto& g : c.groups) { groups.push_back({g.needed, {}}); for (auto& m : g.missions) groups.back().infos.push_back({m.name, false, m.hidden, m.mandatory}); } }
    std::vector<std::string> open() const {
        std::vector<std::string> out;
        if (stage < std::ssize(groups)) for (auto& i : groups[stage].infos) if (!i.completed && !i.hidden) out.push_back(i.name);
        return out;
    }
    void win(const std::string& name) {
        auto& g = groups[stage]; long done = 0; bool allMandatory = true;
        for (auto& i : g.infos) { if (i.name == name) i.completed = true; if (i.completed) ++done; else if (i.mandatory) allMandatory = false; }
        if (done >= g.needed) { if (allMandatory) ++stage; else for (auto& i : g.infos) i.hidden = false; }
    }
};
}

TEST_CASE("Career story: the chain of a campaign file opens as LogisticsMissionInfo opens it, for every order of wins") {
    const StoryChain chain = chainOf(campaignText(shape));
    REQUIRE(chain.groups.size() == 13);
    CHECK(names(openMissions(chain, {})) == "mc2_01 ");
    CHECK(names(openMissions(chain, {"mc2_01", "mc2_02", "mc2_03", "mc2_04", "mc2_05"})) == "mc2_06 mc2_07 mc2_08 ");
    CHECK(names(openMissions(chain, {"mc2_01", "mc2_02", "mc2_03", "mc2_04", "mc2_05", "mc2_07", "mc2_08"})) == "mc2_06 mc2_09 ");   // two of three won: the hidden one shows
    std::mt19937 rng(7);
    for (int run = 0; run < 200; ++run) {
        Reference ref(chain); std::set<std::string> won;
        while (!ref.open().empty()) {
            CHECK(names(openMissions(chain, won)) == names(ref.open()));
            const auto open = ref.open();
            const auto pick = open[rng() % open.size()];
            ref.win(pick); won.insert(pick);
        }
        CHECK(openMissions(chain, won).empty());
        CHECK(won.size() >= 22);
    }
}

TEST_CASE("Career story: the stock campaign file, when the source data is there, is the chain the order names") {
    std::ifstream in("A:/Games/mc2-srcdata/campaign/campaign.fit", std::ios::binary);
    if (!in) return;   // the committed rows use the invented file above; this one is a local run against the real data
    const std::string text{std::istreambuf_iterator<char>(in), {}};
    const StoryChain chain = chainOf(text);
    REQUIRE(chain.groups.size() == 13);
    long total = 0;
    for (const auto& g : chain.groups) total += std::ssize(g.missions);
    CHECK(total == 24);
    std::mt19937 rng(11);
    Reference ref(chain); std::set<std::string> won;
    while (!ref.open().empty()) {
        CHECK(names(openMissions(chain, won)) == names(ref.open()));
        const auto open = ref.open(); const auto pick = open[rng() % open.size()];
        ref.win(pick); won.insert(pick);
    }
    CHECK(won.size() >= 22);
    CHECK(names(openMissions(chain, {"mc2_01", "mc2_02", "mc2_03", "mc2_04", "mc2_05", "mc2_06", "mc2_08"})) == "mc2_07 mc2_09 ");
}

TEST_CASE("Career story: only the story's own key counts; the same map as an ordinary contract does not") {
    State s; REQUIRE(s.start("Co", 0));
    s.completed = {"mc2_01", "pack/mc2_02", storyKey("carver5", "mc2_01"), storyKey("other", "mc2_02")};
    CHECK(storyWins(s, "carver5") == std::set<std::string>{"mc2_01"});
    const StoryChain chain = chainOf(campaignText(shape));
    CHECK(names(openMissions(chain, storyWins(s, "carver5"))) == "mc2_02 ");
}

TEST_CASE("Career story: a full list of wins never drops a story key; the oldest other win goes") {
    State s; REQUIRE(s.start("Co", 0));
    for (long i = 0; i < maxCompleted; ++i) s.completed.push_back(i % 3 == 0 ? storyKey("carver5", "m" + std::to_string(i)) : "plain" + std::to_string(i));
    const auto stories = std::count_if(s.completed.begin(), s.completed.end(), isStoryKey);
    REQUIRE(valid(s));
    rememberWin(s.completed, storyKey("carver5", "mc2_24"));
    rememberWin(s.completed, "plainNew");
    CHECK(std::ssize(s.completed) == maxCompleted);
    CHECK(std::count_if(s.completed.begin(), s.completed.end(), isStoryKey) == stories + 1);
    CHECK(std::find(s.completed.begin(), s.completed.end(), "plain1") == s.completed.end());   // the oldest plain one
    CHECK(s.completed.front() == storyKey("carver5", "m0"));
    CHECK(valid(s));
}

TEST_CASE("Career story: the carver5 story file loads on a campaign of its shape; a broken one is refused, a campaign without one reads") {
    std::ifstream in(std::string(MC2_REPO_ROOT) + "/data/career/story/carver5.fit", std::ios::binary);
    REQUIRE(in);
    const std::string file{std::istreambuf_iterator<char>(in), {}};
    const StoryChain chain = chainOf(campaignText(shape));
    const auto story = readStory("carver5", file, chain);
    REQUIRE(story.has_value());
    CHECK(story->chapters.size() == 3);
    CHECK(story->sides.size() == 12);
    CHECK(chapterOf(*story, "mc2_10") == 1);
    CHECK(chapterOf(*story, "mc2_24") == 2);
    CHECK(lentFor(*story, "mc2_01"));
    CHECK_FALSE(lentFor(*story, "mc2_02"));
    CHECK(storyCampaign(file) == "campaign");
    auto broken = file;
    broken.replace(broken.find("LastGroup = 5"), 13, "LastGroup = 4");   // chapter two would not start where one ended
    CHECK_FALSE(readStory("carver5", broken, chain).has_value());
    broken = file;
    broken.replace(broken.find("Partisans = 9"), 13, "Partisans = 8");
    CHECK_FALSE(readStory("carver5", broken, chain).has_value());   // a row that does not add up to 100
    CHECK_FALSE(readStory("Bad Id", file, chain).has_value());
    CHECK_FALSE(readChain("FITini\n[Campaign]\nl GroupCount = 2\n").has_value());
    CHECK(readChain(campaignText({{1, 1, 0}})).has_value());   // the campaign file alone is a chain: no story file needed
}

TEST_CASE("Career story: Play flags keep the existing loader's values, and FIT comments and hex numbers read as FitIniFile reads them") {
    const StoryChain chain = chainOf(campaignText({{1, 1, 0}}));
    const auto& m = chain.groups[0].missions[0];
    CHECK((m.playLogistics && m.playSalvage && m.playPilotPromotion && m.playPurchasing));   // omitted: TRUE
    CHECK_FALSE(m.playSelection);                                                            // omitted: FALSE (LogisticsMissionInfo::init)
    const auto c = readChain("[Campaign]\nl GroupCount = 0x1 // one\n[Group0]\nl NumberToComplete = 1\nl MissionCount = 1\nl Tune = 0x16\n"
                             "[Group0Mission0]\nst FileName = \"MC2_01\" // the first\nb Mandatory = TRUE\nb PlaySelection = 1\nb PlaySalvage = 0\n");
    REQUIRE(c.has_value());
    CHECK(c->groups[0].tune == 22);
    CHECK(c->groups[0].missions[0].name == "mc2_01");
    CHECK(c->groups[0].missions[0].playSelection);
    CHECK_FALSE(c->groups[0].missions[0].playSalvage);
}

TEST_CASE("Career story: a saturated list of story wins survives a settlement and the archive round trip") {
    State s; REQUIRE(s.start("Co", 0));
    for (long i = 0; i < maxCompleted; ++i) s.completed.push_back(storyKey("carver5", "m" + std::to_string(i)));
    const auto before = s.completed;
    CHECK_FALSE(rememberWin(s.completed, "plainNew"));
    CHECK_FALSE(rememberWin(s.completed, storyKey("carver5", "extra")));
    CHECK(s.completed == before);
    CHECK(rememberWin(s.completed, before[5]));   // a duplicate is already kept
    MissionSource src{"", "mc2_05", "fp", "Employer", "Win", 0, true};
    REQUIRE(s.accept({1, src, 1}));
    REQUIRE(s.launch(src));
    REQUIRE(s.finish(1, {true, 0}));
    REQUIRE(s.settle(1, 0));
    CHECK(s.completed == before);
    const std::string path = "career_scratch_story_sat.fit";
    State back;
    {
        FitIniFile f; REQUIRE(f.create(path.c_str()) == NO_ERR);
        REQUIRE(save(f, s, "") == Save::wrote); f.close();
    }
    {
        FitIniFile f; REQUIRE(f.open(path.c_str()) == NO_ERR);
        REQUIRE(read(f, back) == Read::ok); f.close();
    }
    std::remove(path.c_str());
    CHECK(back.completed == before);
}
