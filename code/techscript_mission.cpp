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
#include <set>
#include <string>
#include <string_view>
#include <vector>

namespace techscript {

bool g_unitEventsWanted = false;

namespace {

constexpr size_t kMaxPerOwner = 8;		// live event-started Specials of one owner
constexpr int kUnitBits = 8;

// One running Special: a MissionSpecial of the file, or the Special an event started.
struct Instance {
	size_t								entry = 0;			// its place in missionSpecialIndex()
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
	uint32_t	areaGen = 0;		// the area handle's definition the history belongs to (not saved: a load adopts the live one)
	bool		areaGenKnown = false;
};

struct Runner {
	std::vector<Instance>	instances;
	std::vector<Poll>		polls;			// one per trigger, file order
	// Trigger ids stored by the alarm hook: the smallest per (runtime, bit), so delivery does not depend on the order alarms arrived in.
	std::map<const MechBrainRuntime*, std::array<int32_t, kUnitBits>> stored;
	std::map<const MechBrainRuntime*, std::array<int32_t, kUnitBits>> storedAlarm;	// the lowest alarm code that raised each bit, -1: no alarm
	std::map<int, int32_t>	killed;			// warrior index -> killer id, destroyed and not yet delivered
	std::set<int>			killedDone;		// delivered: a unit's death is delivered once
	bool					started = false;	// OnMissionStart delivered
	std::map<int, double>	areaSeen;		// this step's reading of each area: the read clears the latch, so every Trigger of one area must share it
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

bool readValueOnce(const char* word, int arg, MechWarrior* unit, double& out) {
	if (g_readHook) return g_readHook(word, arg, unit, out);
	// istriggerareahit is a latch that leaving never clears; entering again needs the area's current occupancy.
	if (std::string_view(word) == "areaoccupied") {
		if (!Mover::triggerAreaMgr) return false;
		out = Mover::triggerAreaMgr->takeOccupied(arg) ? 1.0 : 0.0;
		return true;
	}
	return bridgeRead(word, arg, unit, out);
}

bool readValue(const char* word, int arg, MechWarrior* unit, double& out) {
	if (!g_runner || std::string_view(word) != "areaoccupied") return readValueOnce(word, arg, unit, out);
	// The occupancy read clears its flag: read each area once a step, so every Trigger of one area sees the same value.
	auto& seen = g_runner->areaSeen;
	if (const auto it = seen.find(arg); it != seen.end()) { out = it->second; return true; }
	if (!readValueOnce(word, arg, unit, out)) return false;
	seen[arg] = out;
	return true;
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
	inst.entry = static_cast<size_t>(entry - missionSpecialIndex().data());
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

// Runs the live instances that belong to this step: the unit's own in its brain step, the mission's in the mission step.
bool continueInstances(Runner& r, bool unitStep, int owner, MechWarrior* warrior, int wid, size_t upTo) {
	bool ran = false;
	const SpecialIndex& index = missionSpecialIndex();
	for (size_t i = 0; i < upTo && i < r.instances.size(); ++i) {
		Instance& inst = r.instances[i];
		if (inst.done || inst.unitStep != unitStep) continue;
		if (unitStep && inst.owner != owner) continue;
		if (inst.entry >= index.size()) { inst.done = true; continue; }
		const SpecialIndexEntry& entry = index[inst.entry];
		MechWarrior* who = unitStep ? warrior : warriorAt(inst.owner);
		const int id = unitStep ? wid : 0;
		bool finished = false;
		executeSpecialBody_Apply(entry.body, who, id, &inst.flow->varStore, &index, inst.key.c_str(), inst.flow.get(), &finished);
		inst.done = finished;
		ran = true;
	}
	return ran;
}

void dropFinished(Runner& r) {
	r.instances.erase(std::remove_if(r.instances.begin(), r.instances.end(), [](const Instance& i) { return i.done; }), r.instances.end());
}

// What a polled trigger saw this step: `known` is false when the read failed, `fire` when the event happens now, `target` what it is about.
struct Sample {
	bool		known = false;
	bool		fire = false;
	int32_t		target = 0;
};

// A change (an objective moved, a timer ran out) fires every step it is seen; a level (armor low, no weapon ready, a unit in an area)
// fires on its false-to-true edge.
Sample sample(const TriggerDecl& t, Poll& p) {
	Sample s;
	MechWarrior* unit = warriorAt(t.unit);
	double v = 0.0;
	bool level = false;
	switch (t.event) {
		case Event::OnAreaEntered:
			if (t.area < 0) return s;
			if (Mover::triggerAreaMgr) {
				// The handle can be removed and given out again by the mission script: what was seen of the old area is not the new one's.
				const uint32_t gen = Mover::triggerAreaMgr->areaGeneration(t.area);
				if (p.areaGenKnown && gen != p.areaGen) p.prev = false;
				p.areaGen = gen;
				p.areaGenKnown = true;
			}
			if (!readValue("areaoccupied", t.area, nullptr, v)) return s;
			level = v != 0.0;
			s.target = t.area;
			break;
		case Event::OnTimerExpired:
			if (t.timer < 0 || !readValue("checktimer", t.timer, nullptr, v)) return s;
			// A timer not yet started also reads zero: it counts as expired only after it was seen running.
			s.fire = p.seen && p.prevValue > 0.0 && v <= 0.0;
			s.target = t.timer;
			p.prevValue = v;
			p.seen = true;
			s.known = true;
			return s;
		case Event::OnObjectiveChanged:
			if (t.objective < 0 || !readValue("checkobjectivestatus", t.objective, nullptr, v)) return s;
			s.fire = p.seen && v != p.prevValue;
			s.target = t.objective;
			p.prevValue = v;
			p.seen = true;
			s.known = true;
			return s;
		case Event::OnLowArmor: {
			if (!unit) return s;
			// -1 is the selected unit: the armor reads take a part id, which is not the watch id. A unit with no vehicle reads nothing.
			double cur = 0.0, max = 0.0;
			if (!readValue("getarmorpts", -1, unit, cur) || !readValue("getmaxarmor", -1, unit, max) || max <= 0.0) return s;
			level = cur / max < static_cast<double>(t.threshold);
			s.target = t.unit;
			break;
		}
		case Event::OnNoWeapons:
			if (!unit || !readValue("getweaponsready", -1, unit, v)) return s;
			level = v <= 0.0;
			s.target = t.unit;
			break;
		default:
			return s;
	}
	s.known = true;
	s.fire = level && !p.prev;
	p.prev = level;
	return s;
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
	for (size_t i = 0; i < idx.size(); ++i) {
		const SpecialIndexEntry& e = idx[i];
		if (e.type != "MissionSpecial" || e.refused) continue;
		Instance inst;
		inst.entry = i;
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

void unitEventNote(const MechBrainRuntime* rt, int bit, int32_t triggerId, int32_t alarmCode) {
	if (!g_runner || bit < 0 || bit >= kUnitBits) return;
	auto it = g_runner->stored.find(rt);
	if (it == g_runner->stored.end()) {
		it = g_runner->stored.emplace(rt, std::array<int32_t, kUnitBits>{}).first;
		std::fill(std::begin(it->second), std::end(it->second), INT32_MAX);
	}
	it->second[bit] = std::min(it->second[bit], triggerId);
	auto al = g_runner->storedAlarm.find(rt);
	if (al == g_runner->storedAlarm.end()) {
		al = g_runner->storedAlarm.emplace(rt, std::array<int32_t, kUnitBits>{}).first;
		std::fill(std::begin(al->second), std::end(al->second), -1);
	}
	// The event runs at the place of the lowest alarm that raised it: target of weapon fire before a new mover, whichever came first.
	if (alarmCode >= 0 && (al->second[bit] < 0 || alarmCode < al->second[bit])) al->second[bit] = alarmCode;
}

void unitKilledNote(int warriorIndex, int32_t killerId) {
	if (!g_runner || !g_unitEventsWanted) return;
	Runner& r = *g_runner;
	if (r.killedDone.count(warriorIndex)) return;
	r.killed.emplace(warriorIndex, killerId);	// the first record of a death stands
}

void missionRunnerStep() {
	if (!g_runner) return;
	Runner& r = *g_runner;
	r.areaSeen.clear();
	const auto& triggers = missionTriggers();
	const size_t existing = r.instances.size();
	continueInstances(r, false, 0, nullptr, 0, existing);

	for (size_t ti = 0; ti < triggers.size(); ++ti) {
		const TriggerDecl& t = triggers[ti];
		bool fire = false;
		int32_t target = 0;
		if (t.event == Event::OnMissionStart) {
			fire = !r.started;
		} else if (t.event == Event::OnTick) {
			fire = true;
		} else if (isPolled(t.event)) {
			const Sample s = sample(t, r.polls[ti]);
			fire = s.known && s.fire;
			target = s.target;
		}
		if (!fire) continue;
		startSpecial(r, ti, t.unit > 0 ? t.unit : 0, target, false, warriorAt(t.unit), 0);
	}
	r.started = true;

	// Destroyed units, in warrior order: the unit's own brain no longer runs, so its death is delivered here.
	std::map<int, int32_t> dead;
	dead.swap(r.killed);
	for (const auto& [owner, killer] : dead) {
		r.killedDone.insert(owner);
		for (size_t ti = 0; ti < triggers.size(); ++ti) {
			const TriggerDecl& t = triggers[ti];
			if (t.event != Event::OnUnitKilled || (t.unit > 0 && t.unit != owner)) continue;
			startSpecial(r, ti, owner, killer, false, warriorAt(owner), 0);
		}
	}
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
		std::array<int32_t, kUnitBits> alarms;
		std::fill(alarms.begin(), alarms.end(), -1);
		if (auto it = r.storedAlarm.find(rt); it != r.storedAlarm.end()) {
			alarms = it->second;
			r.storedAlarm.erase(it);
		}
		// The order of the alarms that raised them; an event that is no alarm runs after them, in the order of kUnitEventOrder.
		std::array<int, 8> order;
		std::copy(std::begin(kUnitEventOrder), std::end(kUnitEventOrder), order.begin());
		std::stable_sort(order.begin(), order.end(), [&alarms](int x, int y) {
			const int32_t ax = alarms[x] >= 0 ? alarms[x] : INT32_MAX, ay = alarms[y] >= 0 ? alarms[y] : INT32_MAX;
			return ax < ay;
		});
		const auto& triggers = missionTriggers();
		for (const int bit : order) {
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

bool missionRunnerExport(RunnerImage& img) {
	if (!g_runner) return false;
	const Runner& r = *g_runner;
	img = RunnerImage{};
	img.started = r.started;
	for (const Poll& p : r.polls)
		img.polls.push_back({p.seen, p.prev, p.prevValue, p.lastStartMs, p.everStarted, p.starts});
	for (const Instance& i : r.instances) {
		RunnerImage::InstanceImage v;
		v.entry = static_cast<uint32_t>(i.entry);
		v.owner = i.owner;
		v.trigger = i.trigger;
		v.unitStep = i.unitStep;
		v.flow = std::make_unique<MechBrainRuntime>(*i.flow);
		img.instances.push_back(std::move(v));
	}
	for (int id = 1; id < MAX_WARRIORS; ++id) {
		MechWarrior* w = MechWarrior::warriorList[id];
		if (!w || !w->getBrainRuntime()) continue;
		if (auto it = r.stored.find(w->getBrainRuntime()); it != r.stored.end()) {
			RunnerImage::StoredImage s;
			s.warrior = id;
			s.ids = it->second;
			s.alarms.fill(-1);
			if (auto al = r.storedAlarm.find(w->getBrainRuntime()); al != r.storedAlarm.end()) s.alarms = al->second;
			img.stored.push_back(s);
		}
	}
	for (const auto& [owner, killer] : r.killed) img.killed.push_back({owner, killer});
	img.killedDone.assign(r.killedDone.begin(), r.killedDone.end());
	return true;
}

bool missionRunnerAccepts(const RunnerImage& img) {
	if (!g_runner) return false;
	const SpecialIndex& idx = missionSpecialIndex();
	const auto& triggers = missionTriggers();
	if (img.polls.size() != triggers.size()) return false;
	for (const auto& i : img.instances) {
		if (i.entry >= idx.size() || !i.flow || i.owner < 0 || i.owner >= MAX_WARRIORS) return false;
		if (i.trigger >= static_cast<int>(triggers.size())) return false;
	}
	return true;
}

bool missionRunnerImport(RunnerImage&& img) {
	if (!missionRunnerAccepts(img)) return false;
	const SpecialIndex& idx = missionSpecialIndex();
	auto next = std::make_unique<Runner>();
	next->started = img.started;
	for (const auto& p : img.polls) {
		Poll q;
		q.seen = p.seen;
		q.prev = p.prev;
		q.prevValue = p.prevValue;
		q.lastStartMs = p.lastStartMs;
		q.everStarted = p.everStarted;
		q.starts = p.starts;
		next->polls.push_back(q);
	}
	for (auto& i : img.instances) {
		Instance v;
		v.entry = i.entry;
		v.key = idx[i.entry].key;
		v.flow = std::move(i.flow);
		v.owner = i.owner;
		v.trigger = i.trigger;
		v.unitStep = i.unitStep;
		next->instances.push_back(std::move(v));
	}
	for (const auto& s : img.stored) {
		MechWarrior* w = warriorAt(s.warrior);
		if (w && w->getBrainRuntime()) {
			next->stored[w->getBrainRuntime()] = s.ids;
			next->storedAlarm[w->getBrainRuntime()] = s.alarms;
		}
	}
	for (const auto& k : img.killed) next->killed[k.warrior] = k.killer;
	next->killedDone.insert(img.killedDone.begin(), img.killedDone.end());
	g_runner = std::move(next);
	return true;
}

}  // namespace techscript
