// mission_facts_game.cpp -- the game's side of the one mission reader: the object types and the brain files come from the running
// game, the answer is the same mc2::facts::Facts the offline tool gets from the same files.
#include "mission_facts_game.h"
#include "mission_facts.h"
#include "objmgr.h"
#include "mc2fmt.h"
#include "../mclib/file.h"
#include "../GameOS/gameos/diagnostic_trace.h"

#include <cstdio>

namespace mc2::facts {

namespace {

TypeInfo typeOf(std::uint32_t objectNumber) {
	TypeInfo info;
	if (!ObjectManager) return info;
	const ObjectTypePtr type = ObjectManager->getObjectType(static_cast<ObjectTypeNumber>(objectNumber));
	if (!type) return info;
	switch (type->getObjectTypeClass()) {
		case BATTLEMECH_TYPE: info.moverClass = MoverClass::Mech; break;
		case VEHICLE_TYPE:
		case ELEMENTAL_TYPE: info.moverClass = MoverClass::Vehicle; break;
		default: info.moverClass = MoverClass::Other; break;
	}
	info.known = true;
	return info;
}

std::optional<std::string> readBrain(std::string_view name) {
	File file;
	const std::string path(name);
	if (file.open(path.c_str()) != NO_ERR) return std::nullopt;
	std::string text(static_cast<size_t>(file.getLength()), '\0');
	if (file.read(reinterpret_cast<MemoryPtr>(text.data()), static_cast<long>(text.size())) != static_cast<long>(text.size())) return std::nullopt;
	return text;
}

}   // namespace

void reportLoadedMission(std::string_view mission, const std::string& fitText) {
	if (!mc2_diag::tagRequested("MISSION_INIT") || fitText.empty()) return;
	Inputs inputs;
	inputs.type = [](std::uint32_t number, std::string_view) { return typeOf(number); };
	inputs.readFile = readBrain;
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
