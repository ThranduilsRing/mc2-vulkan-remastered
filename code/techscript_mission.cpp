// TechScript mission runner; see techscript_mission.h.
#include "techscript_mission.h"

#include "brain_order_intent.h"
#include "brain_special_dispatch.h"
#include "mech_brain_runtime.h"
#include "mover.h"
#include "techscript_bridge.h"
#include "techscript_events.h"
#include "warrior.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace techscript {

bool g_unitEventsWanted = false;

namespace {

constexpr size_t kMaxPerOwner = 8;		// live event-started Specials of one owner
constexpr int kUnitBits = 8;

// One running Special: a MissionSpecial of the file, or the Special an event started.
struct Instance {
	std::string							key;
	std::unique_ptr<MechBrainRuntime>	flow;	// its wait latches, fired marks and variables
	int									owner = 0;			// warrior index, 0 for the mission
	int									trigger = -1;		// index into missionTriggers(), -1 for a MissionSpecial
	bool								unitStep = false;	// runs in its owner's brain step, else in the mission step
	bool								done = false;
};

// What a polled trigger saw last time.
struct Poll {
	bool		seen = false;	// a baseline read exists
	bool		prev = false;
	double		prevValue = 0.0;
	uint32_t	lastStartMs = 0;
	bool		everStarted = false;
	uint32_t	starts = 0;
};

struct Runner {
	std::vector<Instance>	instances;
	std::vector<Poll>		polls;			// one per trigger, file order
	// Trigger ids stored by the alarm hook: the smallest per (runtime, bit), so delivery does not depend on the order alarms arrived in.
	std::map<const MechBrainRuntime*, std::array<int32_t, kUnitBits>> stored;
	bool					started = false;	// OnMissionStart delivered
	bool					messaged = false;
};

std::unique_ptr<Runner> g_runner;
uint32_t g_created = 0;
ReadFn g_readHook = nullptr;

bool bridgeRead(const char* word, int arg, MechWarrior* unit, double& out) {
	const BridgeRow* row = bridgeFind(word);
	if (!row) return false;
	BridgeCall call;
	call.row = static_cast<uint16_t>(row - bridgeRows().data());
	call.value[0] = arg;
	const BridgeResult r = bridgeRun(call, unit);
	if (!r.type) return false;
	out = r.type == 'r' ? static_cast<double>(r.real) : static_cast<double>(r.integer);
	return true;
}

bool readValue(const char* word, int arg, MechWarrior* unit, double& out) {
	return g_readHook ? g_readHook(word, arg, unit, out) : bridgeRead(word, arg, unit, out);
}

MechWarrior* warriorAt(int index) {
	if (index <= 0 || index >= MAX_WARRIORS) return nullptr;
	return MechWarrior::warriorList[index];
}

size_t liveOf(const Runner& r, int owner) {
	return static_cast<size_t>(std::count_if(r.instances.begin(), r.instances.end(),
		[owner](const Instance& i) { return i.trigger >= 0 && !i.done && i.owner == owner; }));
}

bool cooledDown(const TriggerDecl& t, const Poll& p, uint32_t nowMs) {
	if (t.cooldown <= 0.0f || !p.everStarted) return true;
	return nowMs - p.lastStartMs >= static_cast<uint32_t>(t.cooldown * 1000.0f);
}

// Starts the Special of trigger `ti` for `owner`; the body runs at once, up to its first unsatisfied WAIT.
void startSpecial(Runner& r, size_t ti, int owner, int32_t target, bool unitStep, MechWarrior* warrior, int wid) {
	const TriggerDecl& t = missionTriggers()[ti];
	Poll& p = r.polls[ti];
	const uint32_t nowMs = getBrainTimeMs();
	if (!cooledDown(t, p, nowMs) || liveOf(r, owner) >= kMaxPerOwner) return;
	const SpecialIndexEntry* entry = specialIndexFind(missionSpecialIndex(), t.run);
	if (!entry || entry->refused) return;
	p.lastStartMs = nowMs;
	p.everStarted = true;
	++p.starts;
	const std::string_view name = kEventNames[static_cast<int>(t.event)];
	std::fprintf(stderr, "[TECHSCRIPT_EVENT] event=%.*s run=%s owner=%d target=%d\n", static_cast<int>(name.size()), name.data(), t.run.c_str(),
		owner, static_cast<int>(target));
	std::fflush(stderr);
	Instance inst;
	inst.key = entry->key;
	inst.flow = std::make_unique<MechBrainRuntime>();
	inst.owner = owner;
	inst.trigger = static_cast<int>(ti);
	inst.unitStep = unitStep;
	inst.flow->varStore.set("event.self", std::to_string(owner).c_str(), VarScope::Unit);
	inst.flow->varStore.set("event.target", std::to_string(target).c_str(), VarScope::Unit);
	bool finished = false;
	executeSpecialBody_Apply(entry->body, warrior, wid, &inst.flow->varStore, &missionSpecialIndex(), inst.key.c_str(),
		inst.flow.get(), &finished);
	inst.done = finished;
	if (!finished) r.instances.push_back(std::move(inst));
}

// Runs the live instances that belong to this step; `ownerFilter` < 0 is the mission step.
bool continueInstances(Runner& r, bool unitStep, int owner, MechWarrior* warrior, int wid, size_t upTo) {
	bool ran = false;
	for (size_t i = 0; i < upTo && i < r.instances.size(); ++i) {
		Instance& inst = r.instances[i];
		if (inst.done || inst.unitStep != unitStep) continue;
		if (unitStep && inst.owner != owner) continue;
		const SpecialIndexEntry* entry = specialIndexFind(missionSpecialIndex(), inst.key);
		if (!entry) { inst.done = true; continue; }
		MechWarrior* who = unitStep ? warrior : warriorAt(inst.owner);
		const int id = unitStep ? wid : 0;
		bool finished = false;
		executeSpecialBody_Apply(entry->body, who, id, &inst.flow->varStore, &missionSpecialIndex(), inst.key.c_str(),
			inst.flow.get(), &finished);
		inst.done = finished;
		ran = true;
	}
	return ran;
}

void dropFinished(Runner& r) {
	r.instances.erase(std::remove_if(r.instances.begin(), r.instances.end(), [](const Instance& i) { return i.done; }), r.instances.end());
}

// The truth a polled trigger watches, or false in `known` when the read failed.
bool pollTruth(const TriggerDecl& t, Poll& p, bool& known) {
	known = true;
	MechWarrior* unit = warriorAt(t.unit);
	double v = 0.0;
	switch (t.event) {
		case Event::OnAreaEntered:
			if (t.area < 0 || !readValue("istriggerareahit", t.area, nullptr, v)) break;
			return v != 0.0;
		case Event::OnTimerExpired: {
			if (t.timer < 0 || !readValue("checktimer", t.timer, nullptr, v)) break;
			// A timer not yet started also reads zero: it counts as expired only after it was seen running.
			const bool expired = p.seen && p.prevValue > 0.0 && v <= 0.0;
			p.prevValue = v;
			p.seen = true;
			return expired;
		}
		case Event::OnObjectiveChanged: {
			if (t.objective < 0 || !readValue("checkobjectivestatus", t.objective, nullptr, v)) break;
			const bool changed = p.seen && v != p.prevValue;
			p.prevValue = v;
			p.seen = true;
			return changed;
		}
		case Event::OnLowArmor: {
			MoverPtr mover = unit ? unit->getVehicle() : nullptr;
			if (!mover) break;
			const int id = static_cast<int>(mover->getWatchID());
			double cur = 0.0, max = 0.0;
			if (!readValue("getarmorpts", id, unit, cur) || !readValue("getmaxarmor", id, unit, max) || max <= 0.0) break;
			return cur / max < static_cast<double>(t.threshold);
		}
		case Event::OnNoWeapons:
			if (!unit || !unit->getVehicle() || !readValue("getweaponsready", -1, unit, v)) break;
			return v <= 0.0;
		default:
			break;
	}
	known = false;
	return false;
}

bool isPolled(Event e) {
	return e == Event::OnAreaEntered || e == Event::OnObjectiveChanged || e == Event::OnTimerExpired || e == Event::OnLowArmor ||
		e == Event::OnNoWeapons;
}

}  // namespace

void missionRunnerStart() {
	missionRunnerStop();
	if (!missionSpecialsStrict()) return;
	const SpecialIndex& idx = missionSpecialIndex();
	const auto& triggers = missionTriggers();
	const bool any = std::any_of(idx.begin(), idx.end(), [](const SpecialIndexEntry& e) { return e.type == "MissionSpecial" && !e.refused; });
	if (!any && triggers.empty()) return;
	g_runner = std::make_unique<Runner>();
	++g_created;
	g_runner->polls.resize(triggers.size());
	for (const SpecialIndexEntry& e : idx) {
		if (e.type != "MissionSpecial" || e.refused) continue;
		Instance inst;
		inst.key = e.key;
		inst.flow = std::make_unique<MechBrainRuntime>();
		g_runner->instances.push_back(std::move(inst));
	}
	for (const TriggerDecl& t : triggers)
		if (isUnitEvent(t.event)) g_unitEventsWanted = true;
}

void missionRunnerStop() {
	g_runner.reset();
	g_unitEventsWanted = false;
}

bool missionRunnerActive() { return g_runner != nullptr; }
uint32_t missionRunnersCreated() { return g_created; }
void setReadHook(ReadFn hook) { g_readHook = hook; }

uint32_t triggerStarts(size_t index) {
	return g_runner && index < g_runner->polls.size() ? g_runner->polls[index].starts : 0;
}

void unitEventNote(const MechBrainRuntime* rt, int bit, int32_t triggerId) {
	if (!g_runner || bit < 0 || bit >= kUnitBits) return;
	auto it = g_runner->stored.find(rt);
	if (it == g_runner->stored.end()) {
		it = g_runner->stored.emplace(rt, std::array<int32_t, kUnitBits>{}).first;
		std::fill(std::begin(it->second), std::end(it->second), INT32_MAX);
	}
	it->second[bit] = std::min(it->second[bit], triggerId);
}

void missionRunnerStep() {
	if (!g_runner) return;
	Runner& r = *g_runner;
	const auto& triggers = missionTriggers();
	const size_t existing = r.instances.size();
	continueInstances(r, false, 0, nullptr, 0, existing);

	for (size_t ti = 0; ti < triggers.size(); ++ti) {
		const TriggerDecl& t = triggers[ti];
		Poll& p = r.polls[ti];
		bool fire = false;
		if (t.event == Event::OnMissionStart) {
			fire = !r.started;
		} else if (t.event == Event::OnTick) {
			fire = true;
		} else if (isPolled(t.event)) {
			bool known = false;
			const bool truth = pollTruth(t, p, known);
			if (known) {
				fire = truth && !p.prev;	// the false-to-true change only
				p.prev = truth;
			}
		}
		if (!fire) continue;
		MechWarrior* who = warriorAt(t.unit);
		startSpecial(r, ti, t.unit > 0 ? t.unit : 0, static_cast<int32_t>(ti), false, who, 0);
	}
	r.started = true;
	dropFinished(r);
}

bool deliverUnitEvents(MechWarrior* unit, MechBrainRuntime* rt, int wid) {
	if (!g_runner || !unit || !rt) return false;
	Runner& r = *g_runner;
	const int owner = static_cast<int>(unit->getIndex());
	const size_t existing = r.instances.size();
	bool ran = continueInstances(r, true, owner, unit, wid, existing);

	const uint8_t mask = rt->pendingEventMask;
	if (mask) {
		rt->pendingEventMask = 0;
		int32_t ids[kUnitBits];
		std::fill(std::begin(ids), std::end(ids), 0);
		if (auto it = r.stored.find(rt); it != r.stored.end()) {
			std::copy(std::begin(it->second), std::end(it->second), ids);
			r.stored.erase(it);
		}
		const auto& triggers = missionTriggers();
		for (int bit = 0; bit < kUnitBits; ++bit) {
			if (!(mask & (1u << bit))) continue;
			const Event ev = unitEventOfBit(bit);
			for (size_t ti = 0; ti < triggers.size(); ++ti) {
				const TriggerDecl& t = triggers[ti];
				if (t.event != ev || (t.unit > 0 && t.unit != owner)) continue;
				startSpecial(r, ti, owner, ids[bit], true, unit, wid);
				ran = true;
			}
		}
	}
	dropFinished(r);
	return ran;
}

}  // namespace techscript
