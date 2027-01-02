// The measured fight: two equal lances of computer units, one result line. Pure bookkeeping; the arena that feeds it is
// code/missiongui_uicmd_ai.cpp (verb `ai_fight`).
#pragma once
#include <cstdint>
#include <format>
#include <string>
#include <unordered_map>
#include <vector>

namespace mc2::unit_ai_fight {

struct Hit {
	int attackerSide, victimSide;   // 0 = A, 1 = B
	std::uint64_t attacker, victim;
	float damage, distance, at;
};

// The window inside which a second attacker on the same victim makes a hit a shared one.
constexpr float kFocusWindow = 5.0f;

struct Fight {
	std::vector<Hit> hits;
	float seconds = 0.0f, leftA = 0.0f, leftB = 0.0f;
	int aliveA = 0, aliveB = 0, n = 0;

	void add(const Hit& h) { hits.push_back(h); }
	void end(float now, float la, float lb, int ea, int eb, int count) { seconds = now; leftA = la; leftB = lb; aliveA = ea; aliveB = eb; n = count; }

	// Share of hits whose victim was hit by exactly one attacker inside the window, the hit itself included.
	float oneOnOne() const {
		if (hits.empty()) return 0.0f;
		int single = 0;
		for (const Hit& h : hits) {
			std::unordered_map<std::uint64_t, int> who;
			for (const Hit& o : hits)
				if (o.victim == h.victim && o.at <= h.at && o.at > h.at - kFocusWindow) who[o.attacker] = 1;
			single += who.size() == 1 ? 1 : 0;
		}
		return static_cast<float>(single) / static_cast<float>(hits.size());
	}
	float meanRange() const {
		if (hits.empty()) return 0.0f;
		double sum = 0.0;
		for (const Hit& h : hits) sum += h.distance;
		return static_cast<float>(sum / static_cast<double>(hits.size()));
	}
	// A side wins only by the other having nothing left; both alive at the limit, or both gone, is none.
	char winner() const { return aliveA > 0 && aliveB == 0 ? 'A' : aliveB > 0 && aliveA == 0 ? 'B' : 'N'; }

	std::string line(std::uint32_t seed) const {
		const char w = winner();
		return std::format("[UNIT_AI_FIGHT v1] seed={} winner={} seconds={:.1f} lostA={} lostB={} leftA={:.3f} leftB={:.3f} oneOnOne={:.3f} meanRange={:.1f} hits={}",
			seed, w == 'N' ? "none" : std::string(1, w), static_cast<double>(seconds), n - aliveA, n - aliveB, static_cast<double>(leftA),
			static_cast<double>(leftB), static_cast<double>(oneOnOne()), static_cast<double>(meanRange()), hits.size());
	}
};

// True between the verb's start and the result line; the hit hook and the step-end test cost one load while false.
inline bool armed = false;
void onHit(std::uint64_t attacker, std::uint64_t victim, float damage, long hitLocation);   // BattleMech::handleWeaponHit
void stepEnd();   // end of a simulation step (Mission::updatePass)

}
