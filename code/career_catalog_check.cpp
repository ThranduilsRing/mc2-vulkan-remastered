// mc2_career_check: reads an install's missions without starting the game and prints, for each, the free, fixed and unknown units and
// the reachable strength (code/career_catalog_check.h). Read-only on the install; the two result files go to the folder it is given.
//   mc2_career_check --install <game folder> --out <folder> [--lightest-owned-tons <tons>]
#include "career_catalog_check.h"
#include "career_content.h"
#include "../mclib/cident.h"
#include "../mclib/fastfile.h"
#include "../mclib/file.h"
#include "../mclib/inifile.h"
#include "../mclib/packet.h"
#include "../mclib/paths.h"
#include "../mclib/vfs.h"
#include "dobjtype.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <set>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace mc2::career;
using namespace mc2::career::check;

namespace {

std::optional<std::string> readGame(const char* path) {
    File file;
    if (file.open(path) != NO_ERR) return std::nullopt;
    std::string text(static_cast<std::size_t>(file.fileSize()), '\0');
    const long got = text.empty() ? 0 : file.read(reinterpret_cast<MemoryPtr>(text.data()), static_cast<long>(text.size()));
    if (got < 0) return std::nullopt;
    text.resize(std::min(static_cast<std::size_t>(got), text.size()));
    return text;
}

// The same lookup as the game's loader: a brain in the warriors folder, the mission's own script in the missions folder.
std::optional<std::string> readScript(std::string_view name) {
    constexpr std::string_view brains = "warriors/";
    const bool brain = name.starts_with(brains);
    const std::string file(brain ? name.substr(brains.size()) : name);
    FullPathFileName path;
    path.init(brain ? warriorPath : missionPath, file.c_str(), "");
    return readGame(static_cast<const char*>(path));
}

// The object packets of the base game: the class and the tonnage of a part's object number. A number past the packets is a chassis the
// game takes from a csv: it is not known here.
struct Objects {
    PacketFile pak;
    bool open = false;
    Objects() { open = pak.open("data/objects/object2.pak") == NO_ERR; }
    mc2::facts::TypeInfo type(std::uint32_t number) {
        mc2::facts::TypeInfo info;
        if (!open || number >= static_cast<std::uint32_t>(pak.getNumPackets()) || pak.seekPacket(static_cast<int>(number)) != NO_ERR) return info;
        FitIniFile fit;
        if (fit.open(&pak, pak.getPacketSize()) != NO_ERR) return info;
        long cls = -1;
        if (fit.seekBlock("ObjectClass") != NO_ERR || fit.readIdLong("ObjectTypeNum", cls) != NO_ERR) return info;
        info.moverClass = cls == BATTLEMECH_TYPE ? mc2::facts::MoverClass::Mech
                        : cls == VEHICLE_TYPE || cls == ELEMENTAL_TYPE ? mc2::facts::MoverClass::Vehicle : mc2::facts::MoverClass::Other;
        float tons = 0;
        if (fit.seekBlock("General") == NO_ERR && fit.readIdFloat("CurTonnage", tons) == NO_ERR) info.tons = static_cast<std::uint32_t>(tons + 0.5f);
        info.known = true;
        return info;
    }
};

bool startFastFiles(const fs::path& install) {
    maxFastFiles = 64;
    numFastFiles = 0;
    fastFiles = static_cast<FastFile**>(std::calloc(static_cast<std::size_t>(maxFastFiles), sizeof(FastFile*)));
    std::vector<std::string> names;
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(install, ec))
        if (e.is_regular_file() && e.path().extension() == ".fst") names.push_back(e.path().filename().string());
    std::sort(names.begin(), names.end());
    for (const auto& n : names) FastFileInit(n.c_str());
    return !names.empty();
}

std::string argument(int argc, char** argv, std::string_view name) {
    for (int i = 1; i + 1 < argc; ++i) if (name == argv[i]) return argv[i + 1];
    return {};
}

}   // namespace

int main(int argc, char** argv) {
    const auto began = std::chrono::steady_clock::now();
    const fs::path install = argument(argc, argv, "--install"), out = argument(argc, argv, "--out");
    const std::string tons = argument(argc, argv, "--lightest-owned-tons");
    if (install.empty() || out.empty()) { std::fputs("usage: mc2_career_check --install <game folder> --out <folder> [--lightest-owned-tons <tons>]\n", stderr); return 2; }
    std::error_code ec;
    const fs::path outDir = fs::absolute(out, ec), installDir = fs::absolute(install, ec);
    fs::current_path(installDir, ec);
    if (ec) { std::fprintf(stderr, "cannot enter %s\n", installDir.string().c_str()); return 2; }
    const bool archives = startFastFiles(".");
    // The game's own folders for missions and brains come from system.cfg, not from the built-in defaults.
    FitIniFile system;
    const bool systemRead = system.open("system.cfg") == NO_ERR && system.seekBlock("systemPaths") == NO_ERR;
    if (systemRead) {
        system.readIdString("missionPath", missionPath, 79);
        system.readIdString("warriorPath", warriorPath, 79);
    }
    Objects objects;

    Ask base;
    if (!tons.empty()) base.lightestOwned = std::atof(tons.c_str());
    base.inputs.type = [&objects](std::uint32_t n, std::string_view) { return objects.type(n); };
    base.inputs.readFile = readScript;
    // The calculator's inputs (loadout, variant) are the game's; offline no battle value is known, so every enemy part is reported unknown.
    Ask pack = base;
    pack.inputs.type = {};   // a pack is not mounted: its object types cannot be resolved

    std::set<std::string> paks;
    for (const auto& e : mc2::vfs::enumerate("data/missions/", ".pak")) paks.insert(campaignStem(e.key));
    std::vector<Source> sources;
    std::vector<std::string> paths;
    for (const auto& e : mc2::vfs::enumerate("data/missions/", ".fit"))
        if (e.provider != mc2::vfs::Provider::Mod) paths.push_back(e.key);
    std::sort(paths.begin(), paths.end());
    for (const auto& path : paths) {
        Source s;
        s.mission = campaignStem(path);
        s.hasPak = paks.contains(s.mission);
        s.text = readGame(path.c_str());
        if (!s.text) s.readError = "cannot be opened";
        sources.push_back(std::move(s));
    }
    const std::size_t baseCount = sources.size();

    // Packs: read-only, straight from the folder.
    std::vector<std::string> packNames;
    for (const auto& dir : fs::directory_iterator("mods", ec)) {
        const fs::path missions = dir.path() / "data" / "missions";
        if (!dir.is_directory(ec) || !fs::is_directory(missions, ec)) continue;
        std::vector<fs::path> fits;
        for (const auto& f : fs::directory_iterator(missions, ec)) if (f.path().extension() == ".fit") fits.push_back(f.path());
        std::sort(fits.begin(), fits.end());
        if (!fits.empty()) packNames.push_back(dir.path().filename().string());
        for (const auto& f : fits) {
            Source s;
            s.pack = dir.path().filename().string();
            s.mission = f.stem().string();
            fs::path pak = f;
            s.hasPak = fs::is_regular_file(pak.replace_extension(".pak"), ec);
            std::ifstream in(f, std::ios::binary);   // path-audit: loose-only; a pack that is not mounted
            if (in) s.text = std::string{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
            else s.readError = "cannot be opened";
            sources.push_back(std::move(s));
        }
    }

    std::vector<Line> lines;
    for (std::size_t i = 0; i < sources.size(); ++i) lines.push_back(checkOne(sources[i], i < baseCount ? base : pack));

    std::string report = "install " + installDir.generic_string() + "; archives " + (archives ? "read" : "none found") + "; system.cfg paths " + (systemRead ? "read" : "NOT read, defaults") + "; object packets " +
                         (objects.open ? "read" : "NOT read") + "; packs with missions:";
    for (const auto& n : packNames) report += " " + n;
    if (packNames.empty()) report += " none";
    report += "\nbattle values: not known offline, every enemy part is unknown and in no sum; percent ranges stay empty\n";
    std::string tsv = "pack\tmission\tbv\tlowest\thighest\n";
    std::size_t packUnknown = 0;
    for (std::size_t i = 0; i < lines.size(); ++i) {
        report += reportLine(lines[i]);
        if (i >= baseCount) {
            report += "; pack not mounted: its object types are not resolved";
            if (lines[i].read && lines[i].unknown > 0) ++packUnknown;
        }
        report += "\n";
        tsv += tsvRow(lines[i]);
    }
    report += "pack missions with units left unknown because no pack is mounted: " + std::to_string(packUnknown) + " of " + std::to_string(lines.size() - baseCount) + "\n";
    report += "base missions looked at: " + std::to_string(baseCount) + "\n";
    report += summaryLine(lines) + "\n";

    fs::create_directories(outDir, ec);
    std::ofstream(outDir / "career-check.txt", std::ios::binary) << report;   // path-audit: loose-only; the tool's own report
    std::ofstream(outDir / "career-check.tsv", std::ios::binary) << tsv;      // path-audit: loose-only; the tool's own rows
    std::fputs(report.c_str(), stdout);
    std::fprintf(stdout, "seconds %lld\n", static_cast<long long>(std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - began).count()));
    FastFileFini();
    return 0;
}
