// mission_facts_game.cpp -- the game's side of the one mission reader: the object types and the brain files come from the running
// game, the answer is the same mc2::facts::Facts the offline tool gets from the same files.
#include "mission_facts_game.h"
#include "mission_facts.h"
#include "objmgr.h"
#include "mission.h"
#include "package_chassis.h"
#include "net/runtime.h"
#include "../mclib/paths.h"
#include "mc2fmt.h"
#include "../mclib/file.h"
#include "../GameOS/gameos/diagnostic_trace.h"

#include <cmath>
#include <cstdio>

namespace mc2::facts {

namespace {

// The object number the loader really gives a part: a package chassis is found by the name in the file (single player only).
unsigned long resolvedNumber(unsigned long number, std::string_view csvFile) {
	if (MPlayer || mc2::net::active() || !ObjectTypeManager::objectFile) return number;
	return static_cast<unsigned long>(mc2pkg::partObjNumber(packageChassisAll(), csvFile, static_cast<long>(number)));
}

TypeInfo typeOf(Mission& mission, std::uint32_t objectNumber, std::string_view csvFile) {
	TypeInfo info;
	if (!ObjectManager) return info;
	const unsigned long number = resolvedNumber(objectNumber, csvFile);
	const ObjectTypePtr type = ObjectManager->getObjectType(static_cast<ObjectTypeNumber>(number));
	if (!type) return info;
	switch (type->getObjectTypeClass()) {
		case BATTLEMECH_TYPE: info.moverClass = MoverClass::Mech; break;
		case VEHICLE_TYPE:
		case ELEMENTAL_TYPE: info.moverClass = MoverClass::Vehicle; break;
		default: info.moverClass = MoverClass::Other; break;
	}
	// The weight is the loaded unit's own: a part of this number stands in the mission.
	for (long i = 1; i <= mission.getNumParts(); i++) {
		const GameObjectPtr object = mission.getPartObject(i);
		if (object && mission.getPart(i)->objNumber == number) {
			info.tons = static_cast<std::uint32_t>(std::lround(object->getTonnage()));
			info.known = true;
			break;
		}
	}
	return info;
}

// The loader looks for a brain in the warriors folder and for the mission's own script in the missions folder.
std::optional<std::string> readScript(std::string_view name) {
	constexpr std::string_view brains = "warriors/";
	const bool brain = name.starts_with(brains);
	const std::string file(brain ? name.substr(brains.size()) : name);
	for (const char* folder : {brain ? warriorPath : missionPath}) {
		File opened;
		FullPathFileName path;
		path.init(folder, file.c_str(), "");
		if (opened.open(path) != NO_ERR) continue;
		std::string text(static_cast<size_t>(opened.getLength()), '\0');
		if (opened.read(reinterpret_cast<MemoryPtr>(text.data()), static_cast<long>(text.size())) == static_cast<long>(text.size())) return text;
	}
	return std::nullopt;
}

}   // namespace

void reportLoadedMission(Mission& loaded, const std::string& fitText) {
	const std::string_view mission = loaded.getMissionFileName();
	if (!mc2_diag::tagRequested("MISSION_INIT") || fitText.empty()) return;
	Inputs inputs;
	inputs.type = [&loaded](std::uint32_t number, std::string_view csv) { return typeOf(loaded, number, csv); };
	inputs.readFile = readScript;
	const Facts facts = read(mission, fitText, inputs);

	std::uint32_t free = 0, fixed = 0, unknown = 0, enemyFree = 0, enemies = 0;
	for (const auto& unit : facts.units) {
		(unit.verdict == Verdict::Free ? free : unit.verdict == Verdict::Fixed ? fixed : unknown)++;
		if (unit.team != 0) { enemies++; if (unit.verdict == Verdict::Free) enemyFree++; }
	}
	char hex[65];
	for (size_t i = 0; i < facts.digest.size(); i++) std::snprintf(hex + i * 2, 3, "%02x", facts.digest[i]);
	mc2::fmt::print_err("[MISSION_INIT] facts: {} units={} free={} fixed={} unknown={} otherTeam={} otherTeamFree={} goals={} starters-weight={} digest={}\n",
		mission, facts.units.size(), free, fixed, unknown, enemies, enemyFree, facts.goals.size(), facts.dropWeight, hex);
}

}   // namespace mc2::facts
