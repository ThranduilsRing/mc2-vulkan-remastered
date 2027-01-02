// Saves written by released builds still pass today's pre-teardown checks. The files live only in a local folder (MC2_SAVE_ARCHIVE):
// they hold game and import data and never go into git, a release or a page. git holds names, sizes and hashes.
//
// This is structural compatibility only. It does not prove mission identity, installed packs, object and warrior validity, variant
// availability, staging or a full load: the load of an old save after the teardown needs the game and its data, and stays the
// start of each release check.
//
// Failure messages name the manifest entry only: never a byte of a save and never a path of this machine.
#include "doctest.h"
#include "packet.h"
#include "inifile.h"
#include "logistics_save_version.h"
#include "save_archive.h"
#include "save_intermediate.h"
#include "save_stamp.h"

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <sstream>
#include <string>
#include <vector>

namespace {

namespace fs = std::filesystem;

struct Line {
    std::string release, name, kind;
    std::uintmax_t bytes = 0;
    std::string hash;
};

const char* envText(const char* key) {
    const char* v = std::getenv(key);
    return v && *v ? v : nullptr;
}

std::vector<Line> readManifest() {
    const char* override_ = envText("MC2_SAVE_ARCHIVE_MANIFEST");   // a temporary copy with a line removed, for the red run of the coverage case
    const fs::path path = override_ ? fs::path(override_) : fs::path(MC2_REPO_ROOT) / "tests/fixtures/saves/archive-manifest.txt";
    std::ifstream in(path);
    REQUIRE(in.good());
    std::vector<Line> lines;
    std::string text;
    while (std::getline(in, text)) {
        if (!text.empty() && text.back() == '\r') text.pop_back();
        if (text.empty() || text[0] == '#') continue;
        std::istringstream row(text);
        Line line;
        std::string extra;
        REQUIRE((row >> line.release >> line.name >> line.kind >> line.bytes >> line.hash));
        REQUIRE_FALSE((row >> extra));
        lines.push_back(std::move(line));
    }
    return lines;
}

std::uint64_t fnv1a64(const std::vector<std::uint8_t>& bytes) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (const auto b : bytes) h = (h ^ b) * 0x100000001b3ull;
    return h;
}

std::string hex64(std::uint64_t v) {
    char text[17];
    std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(v));
    return text;
}

bool readFile(const fs::path& path, std::vector<std::uint8_t>& bytes) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    bytes.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return true;
}

bool plainName(const std::string& name) {
    return !name.empty() && name.find_first_of("/\\:") == std::string::npos && name != "." && name != "..";
}

// Same reader and same questions as the loader's campaign probe (code/saveload.cpp savedCampaignLoads) up to the roster counts.
void checkCampaign(const std::vector<std::uint8_t>& bytes) {
    FitIniFile fit;
    REQUIRE(fit.open(reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size())) == NO_ERR);
    long version = 0;
    REQUIRE(fit.seekBlock("Version") == NO_ERR);
    REQUIRE(fit.readIdLong("VersionNumber", version) == NO_ERR);
    INFO("VersionNumber " << version);
    CHECK(mc2::logistics_save::saveVersionReadable(version));
    CHECK(mc2::logistics_save::completeSave(fit));
    CHECK(mc2::logistics_save::savedCountsValid(fit));
    fit.close();
}

void checkMission(const fs::path& path) {
    PacketFile file;
    REQUIRE(file.open(path.string().c_str(), READ, 50, true) == NO_ERR);
    REQUIRE(file.getNumPackets() > 0);
    const auto stamp = mc2::readWholePacket(file, 0, 1024);
    REQUIRE(stamp.has_value());
    const auto kind = mc2::save::classifySaveStamp(reinterpret_cast<const char*>(stamp->data()), stamp->size(), MC2_BUILD_SAVE_STAMP);
    REQUIRE(kind != mc2::save::StampKind::None);
    std::optional<long> logistics;
    if (kind == mc2::save::StampKind::V2) {
        const int last = mc2::save::lastSavedPacket(file);
        REQUIRE(mc2::save::v2TailLooksRight(file, last));
        const auto sections = mc2::readWholePacket(file, last, mc2::save::maxFileBytes);
        REQUIRE(sections.has_value());
        mc2::save::SectionContainer container;
        std::string why;
        CHECK(mc2::save::decodeSections(*sections, container, &why));
        INFO("section refusal: " << why);
        logistics = last - 3;
    } else {
        logistics = mc2::savedLogisticsPacket(file);
    }
    REQUIRE(logistics.has_value());
    const auto campaign = mc2::readWholePacket(file, *logistics, mc2::save::maxFileBytes);
    REQUIRE(campaign.has_value());
    checkCampaign(*campaign);
    file.close();
}

struct Release { int major, minor, patch; };

bool parseRelease(const std::string& text, Release& out) {
    return std::sscanf(text.c_str(), "%d.%d.%d", &out.major, &out.minor, &out.patch) == 3;
}

Release buildRelease() {
    std::ifstream in(fs::path(MC2_REPO_ROOT) / "CMakeLists.txt");
    REQUIRE(in.good());
    std::string text;
    while (std::getline(in, text)) {
        const auto at = text.find("project(mc2 VERSION ");
        Release r{};
        if (at != std::string::npos && parseRelease(text.substr(at + 19), r)) return r;
    }
    FAIL("no project version in the root CMakeLists.txt");
    return {};
}

// Releases whose saves step 1 could not find. Each entry is removed when its file lands in the archive and the manifest.
struct Missing { const char* release; const char* kind; };
const Missing kMissing[] = {
    {"0.2.3", "campaign"}, {"0.2.3", "mission"}, {"0.2.4", "campaign"}, {"0.2.4", "mission"}, {"0.2.5", "campaign"}, {"0.2.5", "mission"},
};

bool isMissing(const std::string& release, const std::string& kind) {
    for (const auto& m : kMissing)
        if (release == m.release && kind == m.kind) return true;
    return false;
}

// Record mode: the manifest line of every archive file that has none. Never written anywhere: the output is pasted by hand.
void printUnrecorded(const fs::path& archive, const std::vector<Line>& lines) {
    std::set<std::pair<std::string, std::string>> known;
    for (const auto& l : lines) known.insert({l.release, l.name});
    std::error_code ec;
    std::vector<std::string> out;
    for (const auto& releaseDir : fs::directory_iterator(archive, ec)) {
        if (!releaseDir.is_directory()) continue;
        const std::string release = releaseDir.path().filename().string();
        for (const auto& entry : fs::directory_iterator(releaseDir.path(), ec)) {
            const std::string name = entry.path().filename().string();
            const std::string ext = entry.path().extension().string();
            if (!entry.is_regular_file() || (ext != ".fit" && ext != ".ims") || known.count({release, name})) continue;
            std::vector<std::uint8_t> bytes;
            if (!readFile(entry.path(), bytes)) continue;
            out.push_back(release + " " + name + (ext == ".fit" ? " campaign " : " mission ") + std::to_string(bytes.size()) + " " + hex64(fnv1a64(bytes)));
        }
    }
    for (const auto& l : out) std::printf("old saves record: %s\n", l.c_str());
    if (out.empty()) std::printf("old saves record: every archive file has a manifest line\n");
}

}  // namespace

TEST_CASE("old saves: no archive on this machine, the manifest lines are not checked") {
    if (envText("MC2_SAVE_ARCHIVE")) return;
    const auto lines = readManifest();
    std::printf("old saves: no archive on this machine, %zu manifest lines not checked\n", lines.size());
    CHECK_FALSE(lines.empty());
}

TEST_CASE("old saves: every manifest file matches its recorded bytes and passes today's pre-teardown checks") {
    const char* root = envText("MC2_SAVE_ARCHIVE");
    if (!root) return;
    const fs::path archive(root);
    const auto lines = readManifest();
    if (envText("MC2_SAVE_ARCHIVE_RECORD") && !envText("MC2_SAVE_ARCHIVE_MANIFEST")) printUnrecorded(archive, lines);
    for (const auto& line : lines) {
        INFO(line.release << " " << line.name << " " << line.kind);
        REQUIRE(plainName(line.name));
        REQUIRE(plainName(line.release));
        REQUIRE((line.kind == "campaign" || line.kind == "mission"));
        std::vector<std::uint8_t> bytes;
        const fs::path path = archive / line.release / line.name;
        const bool present = readFile(path, bytes);
        CHECK(present);   // a missing file is a failure
        if (!present) continue;
        // a changed archive file is a finding, not a repin
        CHECK(bytes.size() == line.bytes);
        CHECK(hex64(fnv1a64(bytes)) == line.hash);
        if (line.kind == "campaign") checkCampaign(bytes);
        else checkMission(path);
    }
}

TEST_CASE("old saves: every release up to this build has a campaign and a mission save, except the listed gaps") {
    if (!envText("MC2_SAVE_ARCHIVE")) return;
    const auto lines = readManifest();
    std::set<std::pair<std::string, std::string>> have;
    for (const auto& l : lines) have.insert({l.release, l.kind});
    const Release now = buildRelease();
    REQUIRE(now.major == 0);
    REQUIRE_MESSAGE(now.minor == 2, "release range: this build is no longer 0.2.x, say how 0.2.* and later are counted");
    for (int patch = 0; patch <= now.patch; ++patch) {
        const std::string release = "0.2." + std::to_string(patch);
        for (const std::string kind : {"campaign", "mission"}) {
            INFO(release << " " << kind);
            const bool has = have.count({release, kind}) != 0;
            const bool gap = isMissing(release, kind);
            CHECK_MESSAGE(has != gap, (gap ? "listed as missing but the manifest has it: remove it from the list" : "no save in the manifest and not listed as missing"));
        }
    }
}
