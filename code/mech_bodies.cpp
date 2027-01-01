// Reads the table of installed bodies: the package chassis of mods with the package_chassis
// capability (each chassisdef.fit by itself, so the registry filled elsewhere is not needed), the
// stock mechs and the compat-core mechs. Vehicles are not bodies.

#include "mech_bodies.h"
#include "campaign_mods.h"
#include "file.h"
#include "inifile.h"
#include "mc2fmt.h"
#include "qualified_id.h"
#include "vfs.h"

#include <algorithm>
#include <cstdlib>

namespace mc2::bodies {
namespace {

std::vector<Body> g_table;
uint64_t g_generation = 0;
bool g_built = false;

std::string readText(const std::string& path) {
    File f;
    if (f.open(path.c_str()) != NO_ERR) return {};
    std::string text(f.fileSize(), '\0');
    if (!text.empty()) f.read(reinterpret_cast<MemoryPtr>(text.data()), static_cast<long>(text.size()));
    f.close();
    return text;
}

std::string readStr(FitIniFile& f, std::string_view key) {
    char buf[256] = {0};
    return f.readIdString(key, buf, sizeof(buf) - 1) == NO_ERR ? std::string(buf) : std::string();
}

// Clans mechs are told apart by their qualified id: they live in the mw5 namespace beside the
// Inner Sphere ones.
Source sourceOf(std::string_view chassisId) {
    if (sameText(chassisId, "mw5:timberwolf")) return Source::Clans;
    const std::string ns = lower(chassisId.substr(0, chassisId.find(':')));
    if (ns == "mw5") return Source::MW5;
    if (ns == "bt2018") return Source::BT2018;
    if (ns == "aa_mw4") return Source::MW4;
    if (ns == "ab_mw3") return Source::MW3;
    if (ns == "mw2") return Source::MW2;
    if (ns == "aa_mw1") return Source::MW1;
    return Source::Other;
}

// "HouseID,<id>" (vehicles carry -1) and "MechName,<name>,,Tonnage,<n>" of a chassis csv; houseSeen is false for a csv that only overlays variants.
bool chassisCsv(const std::string& text, int& house, float& tons) {
    bool houseSeen = false;
    house = -1;
    tons = 0;
    size_t pos = 0;
    while (pos < text.size()) {
        size_t end = text.find(char(10), pos);
        if (end == std::string::npos) end = text.size();
        const std::string line = text.substr(pos, end - pos);
        pos = end + 1;
        if (line.starts_with("HouseID,")) { house = std::atoi(line.c_str() + 8); houseSeen = true; }
        if (line.starts_with("MechName,")) {
            const size_t t = line.find("Tonnage,");
            if (t != std::string::npos) tons = static_cast<float>(std::atof(line.c_str() + t + 8));
        }
        if (line.starts_with("DescIndex")) break;
    }
    return houseSeen;
}

void build() {
    g_generation = mc2::vfs::generation();
    g_built = true;
    g_table.clear();
    const auto names = parseNames(readText("data/defs/bodies/names.fit"));
    const auto have = [](const std::vector<Body>& v, const std::string& stem) {
        return std::any_of(v.begin(), v.end(), [&](const Body& b) { return sameText(b.stem, stem); });
    };

    auto entries = mc2::vfs::enumerate("data/defs/chassis/", ".fit", true);
    std::sort(entries.begin(), entries.end(), [](const auto& a, const auto& b) { return a.key < b.key; });
    for (const auto& entry : entries) {
        if (!entry.key.ends_with("/chassisdef.fit")) continue;
        if (entry.mountName != "match-cache" && !ModOwnerHasCapability(entry.key.c_str(), "package_chassis")) continue;
        FitIniFile f;
        if (f.open(entry.key.c_str()) != NO_ERR || f.seekBlock("Chassis") != NO_ERR) continue;
        const std::string id = mc2id::canonicalizeQualifiedId(readStr(f, "ChassisId"));
        const std::string stem = readStr(f, "Stem");
        if (id.empty() || stem.empty()) continue;
        long objectType = 2;
        if (f.seekBlock("ObjectClass") == NO_ERR) f.readIdLong("ObjectTypeNum", objectType);
        f.seekBlock("Chassis");
        bool flag = false;
        const auto vehicle = packageVehicle(objectType, f.readIdBoolean("Vehicle", flag) == NO_ERR ? std::optional<bool>(flag) : std::nullopt);
        float tons = 0;
        f.readIdFloat("Tonnage", tons);
        if (!vehicle || *vehicle || have(g_table, stem)) continue;
        g_table.push_back({sourceOf(id), stem, canonOf(names, id), tons});
    }

    for (const auto& entry : mc2::vfs::enumerate("data/objects/", ".csv")) {
        std::string stem = entry.key.substr(entry.key.find_last_of('/') + 1);
        stem.resize(stem.size() - 4);
        bool stockUnder = false;
        for (const auto& c : mc2::vfs::candidates(entry.key))
            stockUnder = stockUnder || c.mountName.starts_with("fst:") || c.mountName == "loose";
        int house = -1;
        float tons = 0;
        const bool houseSeen = chassisCsv(readText(entry.key), house, tons);
        const auto source = csvSource(houseSeen, house, stockUnder, mc2::mods::stockCompatModels(true, entry.mountName));
        if (!source || have(g_table, stem)) continue;
        g_table.push_back({*source, stem, canonOf(names, stem), tons});
    }

    const auto count = [](Source s) { return mc2::fmt::as_i32(static_cast<int>(std::count_if(g_table.begin(), g_table.end(), [&](const Body& b) { return b.source == s; }))); };
    mc2::fmt::print_out("[BODIES] catalogue original={} community={} mw5={}\n", count(Source::Original), count(Source::Community),
                        mc2::fmt::as_i32(static_cast<int>(std::count_if(g_table.begin(), g_table.end(), [](const Body& b) { return b.source == Source::MW5 || b.source == Source::Clans; }))));
}

} // namespace

const std::vector<Body>& catalogue() {
    if (!g_built || g_generation != mc2::vfs::generation()) build();
    return g_table;
}

} // namespace mc2::bodies
