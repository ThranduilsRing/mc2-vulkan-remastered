#ifndef AGENT_OBSERVATION_H
#define AGENT_OBSERVATION_H

#include "dcontact.h"
#include <string>
#include <vector>

// What one side may know of a battle, as plain data. Version 1 holds units and contacts only; objectives, weapons,
// heat and ammunition join as version 2, which is why the text starts with "v".
struct ObsUnit {
	int part = -1, team = -1, commander = -1, unitClass = -1;
	float x = 0, y = 0, z = 0, rotation = 0, strength = 0;
	bool lost = false;
	int order = 0;
};

// level 1 = sensed: place only (unitClass -1, team -1); level 2 = seen: class and team known.
struct ObsContact {
	int part = -1, team = -1, level = 0;
	float x = 0, y = 0;
	int unitClass = -1;
};

struct Observation {
	unsigned long long tick = 0;
	double time = 0;
	int team = -1, commander = -1;
	std::vector<ObsUnit> own;
	std::vector<ObsContact> contacts;
};

inline int contactLevel(int quality)
{
	if (quality == CONTACT_NONE) return 0;
	return quality == CONTACT_VISUAL ? 2 : 1;
}

// Fixed key order, two-decimal floats, lists ordered by part id.
std::string json(const Observation& o);

// One mover as the engine reports it, with the scanning team's contact quality (a CONTACT_* value) already read.
struct ObsMover {
	int part = -1, team = -1, commander = -1, unitClass = -1;
	float x = 0, y = 0, z = 0, rotation = 0, strength = 0;
	bool lost = false;
	int order = 0;
	int contactQuality = CONTACT_NONE;
};

// The rule itself, free of engine objects. `fair`: own units in full, others only as far as the team senses or sees them,
// and a sensed contact gives place and level only (no part id, team or class). Otherwise every other mover at level 2.
void build(Observation& out, const std::vector<ObsMover>& movers, int commander, bool fair);

// Reads the battle; changes nothing in it. Returns false for a commander slot that does not exist.
bool observe(long commanderId, bool fair, Observation& out);

#endif
