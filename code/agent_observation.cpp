#include "agent_observation.h"
#include <algorithm>
#include <cmath>
#include <cstdio>

namespace {
void num(std::string& s, double v)
{
	char b[48];
	std::snprintf(b, sizeof b, "%.2f", v);
	// A value that rounds to zero must not carry a sign.
	if (std::string(b) == "-0.00") std::snprintf(b, sizeof b, "0.00");
	s += b;
}
void integer(std::string& s, long long v) { s += std::to_string(v); }
}

std::string json(const Observation& in)
{
	Observation o = in;
	std::stable_sort(o.own.begin(), o.own.end(), [](const ObsUnit& a, const ObsUnit& b) { return a.part < b.part; });
	std::stable_sort(o.contacts.begin(), o.contacts.end(), [](const ObsContact& a, const ObsContact& b) { return a.part < b.part; });
	std::string s = "{\"v\":1,\"tick\":";
	integer(s, static_cast<long long>(o.tick));
	s += ",\"time\":"; num(s, o.time);
	s += ",\"team\":"; integer(s, o.team);
	s += ",\"commander\":"; integer(s, o.commander);
	s += ",\"own\":[";
	for (size_t i = 0; i < o.own.size(); ++i) {
		const ObsUnit& u = o.own[i];
		if (i) s += ',';
		s += "{\"part\":"; integer(s, u.part);
		s += ",\"team\":"; integer(s, u.team);
		s += ",\"commander\":"; integer(s, u.commander);
		s += ",\"class\":"; integer(s, u.unitClass);
		s += ",\"x\":"; num(s, u.x);
		s += ",\"y\":"; num(s, u.y);
		s += ",\"z\":"; num(s, u.z);
		s += ",\"rot\":"; num(s, u.rotation);
		s += ",\"strength\":"; num(s, u.strength);
		s += ",\"lost\":"; s += u.lost ? "true" : "false";
		s += ",\"order\":"; integer(s, u.order);
		s += '}';
	}
	s += "],\"contacts\":[";
	for (size_t i = 0; i < o.contacts.size(); ++i) {
		const ObsContact& c = o.contacts[i];
		if (i) s += ',';
		s += "{\"part\":"; integer(s, c.part);
		s += ",\"team\":"; integer(s, c.team);
		s += ",\"level\":"; integer(s, c.level);
		s += ",\"x\":"; num(s, c.x);
		s += ",\"y\":"; num(s, c.y);
		s += ",\"class\":"; integer(s, c.unitClass);
		s += '}';
	}
	s += "]}";
	return s;
}

#ifndef MC2_AGENT_OBSERVATION_PURE
#include "mission_internal.h"

extern long turn;

bool observe(long commanderId, bool fair, Observation& out)
{
	out = Observation{};
	if (commanderId < 0 || commanderId >= MAX_COMMANDERS) return false;
	CommanderPtr cmdr = Commander::getCommander(commanderId);
	if (!cmdr || cmdr->getId() != commanderId || !cmdr->getTeam() || !ObjectManager) return false;
	const long team = cmdr->getTeam()->getId();
	if (team < 0 || team >= MAX_TEAMS) return false;

	out.tick = turn > 0 ? static_cast<unsigned long long>(turn - 1) : 0ull;
	out.time = scenarioTime;
	out.team = static_cast<int>(team);
	out.commander = static_cast<int>(commanderId);
	for (long i = 0; i < ObjectManager->getNumMovers(); ++i) {
		MoverPtr m = ObjectManager->getMover(i);
		if (!m) continue;
		const glm::vec3 p = m->getPosition();
		if (m->getCommanderId() == commanderId) {
			ObsUnit u;
			u.part = static_cast<int>(m->getPartId());
			u.team = static_cast<int>(m->getTeamId());
			u.commander = static_cast<int>(commanderId);
			u.unitClass = static_cast<int>(m->getObjectClass());
			u.x = p.x; u.y = p.y; u.z = p.z;
			u.rotation = m->getRotation();
			u.strength = m->getTotalEffectiveness();
			u.lost = m->isDestroyed() || m->isDisabled();
			MechWarriorPtr pilot = m->getPilot();
			TacticalOrderPtr order = pilot ? pilot->getCurTacOrder() : nullptr;
			u.order = order ? static_cast<int>(order->code) : 0;
			out.own.push_back(u);
			continue;
		}
		if (!m->getContactInfo()) continue;
		const int level = fair ? contactLevel(static_cast<int>(m->getContactStatus(team, true))) : 2;
		if (level == 0) continue;
		ObsContact c;
		c.part = static_cast<int>(m->getPartId());
		c.level = level;
		c.x = p.x; c.y = p.y;
		if (level == 2) {
			c.team = static_cast<int>(m->getTeamId());
			c.unitClass = static_cast<int>(m->getObjectClass());
		}
		out.contacts.push_back(c);
	}
	return true;
}
#endif
