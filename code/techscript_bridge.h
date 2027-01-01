// TechScript bridge: every old script command callable from a Special by one checked table (order 1986).
// `DO <Domain>.<Name> args` and `DO <name> args`: the domain is dropped, the case folded, the rest is an old command.
// LEAF header (std only): the brain dispatch harness includes it.
#ifndef CODE_TECHSCRIPT_BRIDGE_H
#define CODE_TECHSCRIPT_BRIDGE_H

#include <cstdint>
#include <span>
#include <string>

class MechWarrior;
struct VarStore;

namespace techscript {

// Who may call a command.
enum class BridgeClass : uint8_t {
	Read,		// any Special, runs at once
	ReadSelf,	// a unit Special (reads the unit's own selection), runs at once
	Self,		// a unit Special, queued, made in commit order
	World,		// the mission runner only
	Campaign,	// the mission runner only
	Show,		// any Special, runs at once (pictures, sound, camera)
	Debug,		// any Special
	Local,		// any Special, but differs per player: TS09 refuses it as a condition in a match
	Vm			// belongs to the old script interpreter: never
};

inline constexpr uint8_t kStops = 1;	// the body stops the game on a bad value (Fatal/Assert): refused

struct BridgeRow {
	const char*	name;		// lower case script name
	const char*	params;		// the registry's parameter letters
	char		returns;	// 'i' 'r' 'b' or 0
	BridgeClass	cls;
	uint8_t		flags;
	uint8_t		outMask;	// bit n: parameter n is a buffer the bridge owns (takes no argument from the line)
	uint16_t	len[3];		// length of the 1st, 2nd, 3rd array parameter (R, I, v: elements; C: bytes)
};

// One prepared call: the row and the values of the line. Plain data, so a queued call sits in a unit's intent list.
struct BridgeCall {
	static constexpr int kValues = 12;
	static constexpr int kText = 64;
	uint16_t	row = 0;
	bool		local = false;	// the row is class Local
	int32_t		value[kValues] = {};	// whole numbers and booleans as they are, reals as bits, R as three reals
	uint8_t		kind[kValues] = {};	// what each slot holds: 0 whole number, 1 real, 2 boolean, 3 the quoted text (slot unused)
	char		text[kText] = {};
};

struct BridgeResult {
	char	type = 0;	// 'i' 'r' 'b' or 0
	int32_t	integer = 0;
	float	real = 0.0f;
};

struct BridgeCaller {
	MechWarrior*	unit = nullptr;			// the unit whose Special this is; null in a mission Special
	bool			missionRunner = false;	// TS06: a mission Special
	const VarStore*	vars = nullptr;			// unit variables: an R argument may be a var that holds "x y z"
	bool			afterQueued = false;	// an earlier call of this unit is waiting in its queue: a unit read queues too, to keep the line order
};

enum class Outcome : uint8_t { Refused, RunNow, Queue };

std::span<const BridgeRow> bridgeRows();
// The row of `word` ("Camera.SetCameraposition", "setcameraposition"): domain dropped, case folded, registry key; null if none.
const BridgeRow* bridgeFind(const char* word);
// The bridge name or engine word nearest to `word`, for the unknown-word message.
std::string bridgeNearest(const char* word);
// Empty when the table equals the registry (all names, parameter letters, returns); else one line per difference.
std::string bridgeSelfCheck();
std::string bridgeSelfCheck(std::span<const BridgeRow> rows);	// the same check on another table (the test removes a row)
// Counts every entry of bridgePrepare: a stock mission never enters the bridge.
uint32_t bridgeEntries();

// Checks who may call and the arguments of `line` ("Unit.OrderMoveTo 2112 1002 0 TRUE"). On Refused `why` says what is wrong.
Outcome bridgePrepare(const char* line, const BridgeCaller& who, BridgeCall& call, std::string& why);
// Makes the call. The unit's selection globals (CurWarrior, CurObject, CurGroup, CurContact) are those of `unit` for the
// call and restored after; a queued batch uses one BridgeUnitScope so a selection carries to the next call.
BridgeResult bridgeRun(const BridgeCall& call, MechWarrior* unit);

class BridgeUnitScope {
public:
	explicit BridgeUnitScope(MechWarrior* unit);
	~BridgeUnitScope();
	BridgeUnitScope(const BridgeUnitScope&) = delete;
	BridgeUnitScope& operator=(const BridgeUnitScope&) = delete;
private:
	void*	saved_[5];
	long	savedClass_;
	bool	passive_ = false;	// a BridgeBatch of this unit is open: it owns the selection and the restore
};

// Holds one selection for a unit's whole run of queued calls, so selectcontact, selectobject and the like reach the
// calls after them. One batch per unit per commit; the next unit starts with its own selection.
class BridgeBatch {
public:
	explicit BridgeBatch(MechWarrior* unit);
	~BridgeBatch();
	BridgeBatch(const BridgeBatch&) = delete;
	BridgeBatch& operator=(const BridgeBatch&) = delete;
private:
	BridgeUnitScope	scope_;
	MechWarrior*	prev_;
	bool			prevOpen_;
};

// One line on stderr: "[TECHSCRIPT_BRIDGE] <where>: <reason>".
void bridgeReport(const char* where, const char* reason);

}  // namespace techscript

#endif  // CODE_TECHSCRIPT_BRIDGE_H
