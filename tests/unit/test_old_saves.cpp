// Saves written by released builds still pass today's pre-teardown checks. The files live only in a local folder (MC2_SAVE_ARCHIVE): they
// hold game and import data and never go into git, a release or a page; git holds names, sizes and hashes. Structural compatibility only,
// no full load (needs the game and its data; stays the start of each release check). Failures name the manifest entry, never a save byte or path.
#include "doctest.h"
#include "packet.h"
#include "inifile.h"
#include "logistics_save_version.h"
#include "save_archive.h"
#include "save_intermediate.h"
#include "save_stamp.h"
#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
namespace {
namespace fs = std::filesystem;
using Bytes = std::vector<std::uint8_t>;
using Key = std::pair<std::string, std::string>;
struct Line { std::string release, name, kind; std::uintmax_t bytes = 0; std::string hash; };
const char* env(const char* key) { const char* v = std::getenv(key); return v && *v ? v : nullptr; }
// A row that does not parse whole, or an empty manifest, is no manifest: the check must not silently drop the files it owes.
std::optional<std::vector<Line>> parseManifest(std::istream& in) {
    std::vector<Line> lines;   Line l;   std::string text, extra;
    while (std::getline(in, text)) {
        if (text.empty()) continue;
        std::istringstream row(text);
        if (!(row >> l.release >> l.name >> l.kind >> l.bytes >> l.hash) || (row >> extra) || (l.kind != "campaign" && l.kind != "mission") || l.hash.size() != 16 ||
            l.hash.find_first_not_of("0123456789abcdef") != std::string::npos || l.name.find_first_of("/\\:") != std::string::npos) return std::nullopt;
        lines.push_back(l);
    }
    return lines.empty() ? std::nullopt : std::optional(lines);
}
std::vector<Line> readManifest() {
    const char* alt = env("MC2_SAVE_ARCHIVE_MANIFEST");   // a temporary copy with a line removed, for the red run of the coverage case
    std::ifstream in(alt ? fs::path(alt) : fs::path(MC2_REPO_ROOT) / "tests/fixtures/saves/archive-manifest.txt");
    auto lines = parseManifest(in);
    REQUIRE(lines.has_value());
    return *lines;
}
std::string fnv1a64(const Bytes& bytes) {
    std::uint64_t h = 0xcbf29ce484222325ull;
    for (const auto b : bytes) h = (h ^ b) * 0x100000001b3ull;
    char text[17];
    return std::snprintf(text, sizeof(text), "%016llx", static_cast<unsigned long long>(h)) > 0 ? text : "";
}
bool readFile(const fs::path& path, Bytes& bytes) {
    std::ifstream in(path, std::ios::binary);
    bytes.assign(fs::exists(path) ? fs::file_size(path) : 0, 0);
    return in.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(bytes.size())).good() && !bytes.empty();
}
void checkCampaign(const Bytes& bytes) {   // the loader's campaign probe (saveload.cpp savedCampaignLoads) up to the roster counts
    FitIniFile fit;   long version = 0;
    REQUIRE((fit.open(reinterpret_cast<const char*>(bytes.data()), static_cast<int>(bytes.size())) == NO_ERR && fit.seekBlock("Version") == NO_ERR && fit.readIdLong("VersionNumber", version) == NO_ERR));
    CHECK(mc2::logistics_save::saveVersionReadable(version));
    CHECK((mc2::logistics_save::completeSave(fit) && mc2::logistics_save::savedCountsValid(fit)));
}
void checkMission(const fs::path& path) {
    PacketFile file;   REQUIRE(file.open(path.string().c_str(), READ, 50, true) == NO_ERR);
    const auto stamp = mc2::readWholePacket(file, 0, 1024);
    const auto kind = stamp ? mc2::save::classifySaveStamp(reinterpret_cast<const char*>(stamp->data()), stamp->size(), MC2_BUILD_SAVE_STAMP) : mc2::save::StampKind::None;
    REQUIRE(kind != mc2::save::StampKind::None);
    std::optional<long> logistics;   if (kind == mc2::save::StampKind::V2) {
        const int last = mc2::save::lastSavedPacket(file);
        REQUIRE(mc2::save::v2TailLooksRight(file, last));
        const auto sections = mc2::readWholePacket(file, last, mc2::save::maxFileBytes);   mc2::save::SectionContainer container;
        REQUIRE((sections.has_value() && mc2::save::decodeSections(*sections, container)));
        logistics = last - 3;
    } else logistics = mc2::savedLogisticsPacket(file);
    const auto campaign = logistics ? mc2::readWholePacket(file, *logistics, mc2::save::maxFileBytes) : std::nullopt;
    REQUIRE(campaign.has_value());
    checkCampaign(*campaign);
}
const std::set<Key> kMissing = {{"0.2.3", "campaign"}, {"0.2.3", "mission"}, {"0.2.4", "campaign"}, {"0.2.4", "mission"}, {"0.2.5", "campaign"}, {"0.2.5", "mission"}};   // each goes when its file lands
}  // namespace
TEST_CASE("old saves: no archive on this machine, the manifest lines are not checked") { if (!env("MC2_SAVE_ARCHIVE")) std::printf("old saves: no archive on this machine, %zu manifest lines not checked\n", readManifest().size()); }
TEST_CASE("old saves: every manifest file matches its recorded bytes and passes today's pre-teardown checks" * doctest::skip(!env("MC2_SAVE_ARCHIVE"))) {
    const char* root = env("MC2_SAVE_ARCHIVE");
    if (!root) return;
    const auto lines = readManifest();
    if (env("MC2_SAVE_ARCHIVE_RECORD") && !env("MC2_SAVE_ARCHIVE_MANIFEST"))   // record mode: print the lines of unlisted files, never write
        for (const auto& f : fs::recursive_directory_iterator(root)) {
            const std::string ext = f.path().extension().string(), name = f.path().filename().string(), release = f.path().parent_path().filename().string();
            Bytes bytes;
            if ((ext == ".fit" || ext == ".ims") && std::none_of(lines.begin(), lines.end(), [&](const Line& l) { return l.release == release && l.name == name; }) && readFile(f.path(), bytes))
                std::printf("old saves record: %s %s %s %zu %s\n", release.c_str(), name.c_str(), ext == ".fit" ? "campaign" : "mission", bytes.size(), fnv1a64(bytes).c_str());
        }
    for (const auto& l : lines) {
        INFO(l.release << " " << l.name << " " << l.kind);
        Bytes bytes;   const fs::path path = fs::path(root) / l.release / l.name;
        REQUIRE(readFile(path, bytes));   // a missing file fails; a changed one is a finding, not a repin
        CHECK((bytes.size() == l.bytes && fnv1a64(bytes) == l.hash));
        if (l.kind == "campaign") checkCampaign(bytes); else checkMission(path);
    }
}
TEST_CASE("old saves: every release up to this build has a campaign and a mission save, except the listed gaps" * doctest::skip(!env("MC2_SAVE_ARCHIVE"))) {
    if (!env("MC2_SAVE_ARCHIVE")) return;
    std::set<Key> have;   for (const auto& l : readManifest()) have.insert({l.release, l.kind});
    std::ifstream in(fs::path(MC2_REPO_ROOT) / "CMakeLists.txt");
    int major = -1, minor = -1, patch = -1;   for (std::string text; std::getline(in, text) && major < 0;)
        if (const auto at = text.find("project(mc2 VERSION "); at != std::string::npos) std::sscanf(text.c_str() + at + 19, "%d.%d.%d", &major, &minor, &patch);
    REQUIRE_MESSAGE((major == 0 && minor == 2), "release range: this build is no longer 0.2.x, say how later releases are counted");
    for (int p = 0; p <= patch; ++p)
        for (const char* kind : {"campaign", "mission"}) {
            const Key key{"0.2." + std::to_string(p), kind};
            CHECK_MESSAGE(have.count(key) != kMissing.count(key), key.first << " " << key.second << ": no save in the manifest and not listed as missing, or listed and present");
        }
}
TEST_CASE("old saves: malformed manifest rows fail closed") {
    const std::string good = "0.2.0 a.fit campaign 5 0123456789abcdef";
    for (const std::string bad : {" ", "0.2.0 a.fit campaign 5", "0.2.0 a.fit campaign x 0123456789abcdef", "0.2.0 a.fit other 5 0123456789abcdef", "0.2.0 a.fit campaign 5 0123456789abcdeg",
                                  "0.2.0 a/b.fit campaign 5 0123456789abcdef", "0.2.0 a.fit campaign 5 0123456789abcdef extra"})
        for (const std::string& text : {bad, good + "\n" + bad}) { std::istringstream in(text); CHECK_FALSE(parseManifest(in).has_value()); }
    std::istringstream in(good), none("");
    CHECK((parseManifest(in).has_value() && !parseManifest(none).has_value()));
}
