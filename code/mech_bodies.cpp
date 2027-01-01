// Reads the table of installed bodies: the package chassis of mods with the package_chassis
// capability (each chassisdef.fit by itself, so the registry filled elsewhere is not needed), the
// stock mechs and the compat-core mechs. Vehicles are not bodies.

#include "mech_bodies.h"
#include "mission_internal.h"
#include "Gates/own/MC2_BODY_SWAP.h"
#include "../mclib/mech3d.h"
#include "../mclib/mech_guest.h"
#include "campaign_mods.h"
#include "file.h"
#include "inifile.h"
#include "mc2fmt.h"
#include "pak_zip.h"
#include "qualified_id.h"
#include "vfs.h"

#include <algorithm>
#include <chrono>
#include <string_view>
#include <cstdlib>
#include <fstream>
#include <iterator>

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

std::string readCandidate(const mc2::vfs::Entry& c, const std::string& key) {
    if (c.pak) {
        if (const auto* member = c.pak->find(c.member()))
            if (auto bytes = c.pak->read(*member)) return std::string(bytes->begin(), bytes->end());
        return {};
    }
    if (!c.physicalPath.empty()) {
        std::ifstream in(c.physicalPath, std::ios::binary);
        return std::string(std::istreambuf_iterator<char>(in), {});
    }
    if (c.provider == mc2::vfs::Provider::Fst) {
        // a copy under an overlay is read from its archive, not through the winner
        const auto bytes = ReadArchiveBytes(key.c_str(), 1u << 20);
        return std::string(bytes.begin(), bytes.end());
    }
    return c.source.authorityRank == 0 ? readText(key) : std::string();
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
        long objectType = 0;
        const bool block = f.seekBlock("ObjectClass") == NO_ERR;
        const bool read = block && f.readIdLong("ObjectTypeNum", objectType) == NO_ERR;
        objectType = packageObjectType(block, read, objectType);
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
        std::optional<Source> source;
        float tons = 0;
        // Only a stock or compat copy that carries a chassis header says what the mech is: a mod's copy on top (a variant
        // overlay, or its own chassis of the same name) never hides the stock mech under it, and a stock table that is no
        // chassis is no body.
        std::vector<CsvCopy> copies;
        for (const auto& c : mc2::vfs::candidates(entry.key)) {
            const bool compat = mc2::mods::stockCompatModels(true, c.mountName);
            if (c.provider == mc2::vfs::Provider::Mod && !compat) continue;   // never read a copy that cannot count
            copies.push_back({c.provider != mc2::vfs::Provider::Mod, compat, readCandidate(c, entry.key)});
        }
        source = csvBodySource(copies, tons);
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

void dressAll()
{
	const auto swaps = mc2::guest::parseSwap(std::string_view(gate::str<"MC2_BODY_SWAP">()));
	if (swaps.empty())
		return;
	for (long i = 1; i <= ObjectManager->getMaxObjects(); ++i)
	{
		auto* object = ObjectManager->get(i);
		if (!object || !object->getExists())
			continue;
		auto* host = dynamic_cast<Mech3DAppearance*>(object->getAppearance());
		if (object->getPartId() >= 1 && object->getPartId() <= 3)
			mc2::fmt::print_out("[BODIES] object part={} has Mech3DAppearance={}\n", static_cast<int>(object->getPartId()), host != nullptr);
		if (!host || host->hasGuest())
			continue;
		const int part = static_cast<int>(object->getPartId());
		if (object->getTeamId() == 0)
			mc2::fmt::print_out("[BODIES] sees mech part={} type={}\n", part, host->getAppearanceType() && host->getAppearanceType()->name ? host->getAppearanceType()->name : "?");
		for (const auto& [swapPart, body] : swaps)
		{
			if (swapPart != part)
				continue;
			const auto begin = std::chrono::steady_clock::now();
			AppearanceTypePtr type = appearanceTypeList->getAppearance(MECH_TYPE << 24, body.c_str());
			bool attached = false;
			if (type)
			{
				auto* mechType = static_cast<Mech3DAppearanceType*>(type);
				attached = !mechType->baseShapeLoadFailed && mechType->mechShape[0] && host->attachGuest(type);
				if (!attached)
					appearanceTypeList->removeAppearance(type);   // every rejected type reference goes back
			}
			const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - begin).count();
			if (attached)
				mc2::fmt::print_out("[BODIES] part={} body={} load_ms={:.1f}\n", part, body, ms);
			else
				mc2::fmt::print_out("[BODIES] part={} body={} load_ms={:.1f} REJECTED (no guest)\n", part, body, ms);
			break;
		}
	}
}

} // namespace mc2::bodies
