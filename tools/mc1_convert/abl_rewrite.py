"""MC1 -> MC2 ABL source rewrite (T18).

Rules: getTerrainObjectPartID(block, vertex) -> (cell row, cell col) through the anchor
manifest; isDeadOrFled/NumAlive/NumDead -> mc1* (module-local ports; ALLIED_FORCE sums the allied groups, since MC2 folds team 2 into 0);
setCaptureable -> setCapturable; setPotentialContact -> mc1SetPotentialContact (MC2 has no
such native, the helper is a no-op); setSalvage -> RP helper (MIS0101 polls its caches; 1000 RP per component); NumVehicleType -> mc1NumVehicleType (counts
the force's placed vehicles: stand-ins never carry the MC1 *_TYPE ids); #include_ names -> naming.include_name.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field

from . import abl_text, actor_ids
from .heights import LEVEL_WU
from .naming import include_name

# Ports of library isdeadorfled/NumAlive/NumDead (stock miscfunc.abx) that also count the allied groups; plus the no-op contact helper.
MC1_HELPERS = """\
function mc1NumAlive(integer Unit) : integer;

	var

		integer x;
		integer NAlive;
		integer First;
		integer Last;
		integer[9] tallyList;

	code

		// MC2 folds MC1 team 2 into team 0 (mission_init_parts.cpp), so the ALLIED_FORCE team is
		// empty; the allied units live in commander 2's groups ALLIED_LANCE0..+15. A mission with no
		// commander 2 has none (getGroup on the missing commander crashes), so it counts 0.
		First = Unit;
		Last = Unit;
		if (Unit == ALLIED_FORCE) then
			MC1_ALLIED_RANGE
		endif;

		NAlive = 0;
		for x = First to Last do
			tallyList[OBJECT_STATUS_NORMAL] = 0;
			tallyList[OBJECT_STATUS_STARTING_UP] = 0;
			tallyList[OBJECT_STATUS_SHUTTING_DOWN] = 0;
			tallyList[OBJECT_STATUS_SHUTDOWN] = 0;
			tallyList[OBJECT_STATUS_NONEXIST] = 0;
			tallyList[OBJECT_STATUS_INACTIVE] = 0;

			objectStatusCount(x, tallyList);
			NAlive = NAlive + tallyList[OBJECT_STATUS_NORMAL] + tallyList[OBJECT_STATUS_STARTING_UP] + tallyList[OBJECT_STATUS_SHUTTING_DOWN] + tallyList[OBJECT_STATUS_SHUTDOWN];
			NAlive = NAlive + tallyList[OBJECT_STATUS_NONEXIST] + tallyList[OBJECT_STATUS_INACTIVE];
		endfor;

		return(NAlive);

endfunction;

function mc1NumDead(integer Unit) : integer;

	var

		integer x;
		integer NDead;
		integer First;
		integer Last;
		integer[9] tallyList;

	code

		First = Unit;
		Last = Unit;
		if (Unit == ALLIED_FORCE) then
			MC1_ALLIED_RANGE
		endif;

		NDead = 0;
		for x = First to Last do
			tallyList[OBJECT_STATUS_DISABLED] = 0;
			tallyList[OBJECT_STATUS_DESTROYED] = 0;

			objectStatusCount(x, tallyList);
			NDead = NDead + tallyList[OBJECT_STATUS_DISABLED] + tallyList[OBJECT_STATUS_DESTROYED];
		endfor;
		// A salvaged mech (class 2) left its star for the player's team: it is out of the fight. A captured vehicle is not dead.
		if ((Unit > 164) AND (Unit < 181)) then
			for x = (704 + ((Unit - 165) * 12)) to (715 + ((Unit - 165) * 12)) do
				if ((objectClass(x) == 2) AND (objectSide(x) == PLAYER_FORCE)) then
					NDead = NDead + 1;
				endif;
			endfor;
		endif;

		return(NDead);

endfunction;

function mc1IsDeadOrFled(integer Unit) : boolean;

	code

		if (mc1NumAlive(Unit) > 0) then
			return(FALSE);
		else
			return(TRUE);
		endif;

endfunction;

function mc1NumVehicleType(integer VehicleType, integer Force, @integer Dead) : integer;

	var

		integer x;
		integer Start;
		integer Stop;
		integer NumType;

	code

		MC1_VEHICLE_TABLE
		return(NumType);

endfunction;

function mc1ObjectTypeID(integer Obj) : integer;

	code

		// A stand-in reports its MC2 type number; the scripts compare with the MC1 one.
		MC1_TYPE_TABLE
		return(objectTypeID(Obj));

endfunction;

function mc1SetPotentialContact(integer Obj, integer Value);

	var

		integer Unused;

	code

		Unused = Obj + Value;

endfunction;

function mc1SetSalvage(integer Obj, integer Component, integer Count);

	var

			integer Unused;

	code

		// MC1 pays at the capture, not at this call: the mission tick (_salvage_pay) pays once per object.
		Unused = Obj + Component + Count;

endfunction;

function mc1SetTrainSpeed(integer Obj, real Speed);

	var

		integer Unused;

	code

		Unused = Obj;

endfunction;

"""

# Port of the orders library Patrol, renamed: the stock corebrain library also defines "patrol"
# (case-insensitive) with another signature and shadows it, so MC1 Patrol calls fail to compile.
# Move(position) is replaced by MoveTo(x, y): miscfunc redefines "position", so a brain cannot build an
# argument of the library Move's type.
MC1_PATROL = """\
function mc1Patrol(path thisPath, integer Steps, integer PatrolType, integer Cycles) : integer;

	var

		integer	PathStep;
		integer	MoveResult;
		integer	CompleteCycles;
		integer Direction;

	code

		PathStep = getIntegerMemory(I_PATH_STEP);
		Direction = getIntegerMemory(I_DIRECTION);
		CompleteCycles = getIntegerMemory(I_PATH_CYCLES);

		if (getIntegerMemory(I_MOVE_AND_FIRE) == NO) then
			if (fight) then // patrol isn't complete until you stop fighting
				return(INCOMPLETE);
			endif;
		else
			FireAtWill;
		endif;

		MoveResult = MoveTo(thisPath[PathStep,0], thisPath[PathStep,1]);
		if (MoveResult == FAILED) then
			ResetPath;
			return(FAILED);
		else
			if (MoveResult == SUCCESS) then

				if (Direction == FORWARD) then
					if (PathStep < (Steps - 1)) then
						PathStep = PathStep + 1;
					else						
						CompleteCycles = CompleteCycles + 1;
						if (CompleteCycles >= Cycles) then
							ResetPath;
							return(SUCCESS);
						else
							switch (PatrolType)
								case PATROL_CIRCLE:
									PathStep = 0;
									endcase;
								case PATROL_BACK_AND_FORTH:
									PathStep = Steps - 2;
									Direction = REVERSE;
									endcase;
								case PATROL_AND_STOP:
									ResetPath;
									return(SUCCESS);
									endcase;
							endSwitch;
						endif;
					endif;						
				else // REVERSE
					if (PathStep > 0) then
						PathStep = PathStep - 1;
					else
						CompleteCycles = CompleteCycles + 1;
						if (CompleteCycles >= Cycles) then
							ResetPath;
							return(SUCCESS);
						else
							switch (PatrolType)
								case PATROL_CIRCLE:
									PathStep = Steps - 1;
									endcase;
								case PATROL_BACK_AND_FORTH:
									PathStep = 1;
									Direction = FORWARD;
									endcase;
								case PATROL_AND_STOP:
									ResetPath;
									return(SUCCESS);
									endcase;
							endSwitch;
						endif;
					endif;	
				endif;

				// Successful Move Result means New PathStep
				setIntegerMemory(I_PATH_STEP,PathStep);
				setIntegerMemory(I_DIRECTION,Direction);
				setIntegerMemory(I_PATH_CYCLES,CompleteCycles);
				MoveTo(thisPath[PathStep,0], thisPath[PathStep,1]); // Don't test this time, just get moving
				return(INCOMPLETE);

			endif;
		endif;
			
		return(INCOMPLETE); // cause I'm fighting
			
endfunction;

"""

# Verified against stock MC2 missions/misconst.abi. MC1 symbolic meanings,
# not the numeric values from MC1 archives, select the destination sounds.
MC1_AUDIO_IDS = {
    "BETTY_CANNOT_COMP_OBJ": 3,
    "BETTY_OBJECTIVE_COMPLETE": 4,
    "OBJECTIVE_SUCCESS_MUSIC": 10,
    "VICTORY_MUSIC": 8,
    "DEFEAT_MUSIC": 9,
}


def _mis0101_extras(src: str) -> str:
    header = abl_text.module_header(src)
    if header is None or header[1].lower() != "missionbrain_1_1":
        return src
    edits = []
    tokens = abl_text.tokenize(src)
    for t in tokens:
        if t.kind == "ident" and t.text.upper() in MC1_AUDIO_IDS:
            edits.append((t.start, t.end, "MC1_" + t.text.upper()))
    const = next(t for t in tokens if t.kind == "ident" and t.text.lower() == "const")
    edits.append((const.end, const.end, "\n" + "\n".join(
        f"    MC1_{name} = {value};" for name, value in MC1_AUDIO_IDS.items()) + "\n"))
    return _apply(src, edits)


_SALVAGE_CALL = "setsalvage"
_PART_FALLBACK = 1000   # a component MC1's price list does not have


@dataclass
class SalvageReport:
    rows: list[tuple[str, int, int]] = field(default_factory=list)   # object expression, money, parts
    unpriced: list[str] = field(default_factory=list)
    missing: list[str] = field(default_factory=list)


def salvage_calls(srcs: list[str]) -> dict[str, list[tuple[int, int]]]:
    """The scripts' setSalvage(object, component, count) calls, per object expression, in script order: two for one object stay two."""
    out: dict[str, list[tuple[int, int]]] = {}
    for src in srcs:
        for call in abl_text.find_calls(src, _SALVAGE_CALL):
            if len(call.args) == 3 and _INT.match(call.args[1]) and _INT.match(call.args[2]):
                out.setdefault(call.args[0].strip(), []).append((int(call.args[1]), int(call.args[2])))
    return out


def _salvage_pay(src: str, calls: dict[str, list[tuple[int, int]]], srcs: list[str], anchors: dict,
                 prices: dict[int, int] | None) -> tuple[str, SalvageReport]:
    """MC1's engine pays when the container is captured, the script only names what it holds: the module tick checks each named object
    and calls addmoney once (a static flag per object, cleared in init). A destroyed container pays nothing (MC1's data has no rule for it)."""
    report = SalvageReport()
    codes = [t for t in abl_text.tokenize(src) if t.kind == "ident" and t.text.lower() == "code"]
    var = next((t for t in abl_text.tokenize(src) if t.kind == "ident" and t.text.lower() == "var"), None)
    if not calls or not codes or var is None:
        return src, report
    decls, inits, polls = "", "", ""
    for expr, parts in calls.items():
        ident = re.fullmatch(r"\w+", expr)
        if ident:
            declared = any(re.search(rf"\b{expr}\s*=[^=]", s, re.I) for s in srcs)   # an init names it: its var include declares it
            refs = [(int(m[1]), int(m[2])) for s in srcs for m in re.finditer(
                rf"{expr}\s*=\s*getterrainobjectpartid\s*\(\s*(\d+)\s*,\s*(\d+)\s*\)", s, re.I)]
            if not declared or (refs and not any(r in anchors for r in refs)):
                report.missing.append(f"{expr}: the map has no such object ({'; '.join(f'{c} x{n}' for c, n in parts)})")
                continue
        money = 0
        for comp, count in parts:
            price = (prices or {}).get(comp)
            if price is None:
                report.unpriced.append(f"{expr}: component {comp} has no MC1 price, {_PART_FALLBACK} used")
                price = _PART_FALLBACK
            money += price * count
        flag = f"mc1SalvPaid{len(report.rows)}"
        report.rows.append((expr, money, sum(n for _c, n in parts)))
        taken = f"(mc1CapturedOne({expr}) > 0)" if not ident else f"(objectSide({expr}) == PLAYER_FORCE)"
        decls += f"    static boolean {flag};\n"
        inits += f"    {flag} = FALSE;\n"
        polls += (f"    if ((NOT {flag}) AND ({expr} > 0)) then\n        if {taken} then\n"
                  f"            addmoney({money});\n            {flag} = TRUE;\n        endif;\n    endif;\n")
    edits = [(var.end, var.end, "\n" + decls), (codes[-1].end, codes[-1].end, "\n" + polls)]
    if len(codes) > 1:
        edits.append((codes[0].end, codes[0].end, "\n" + inits))
    return _apply(src, edits), report


_ALL_VEHICLES = (
    '\t\t// Stand-in vehicles carry MC2 type ids, never the MC1 *_TYPE constant, so VehicleType is\n'
    "\t\t// unused: every placed unit in the force's vehicle slots counts.\n"
    '\t\t// Runtime ids: commander * 16 groups * 12 slots from 512 (the stock *_VEHICLE0_* constants differ).\n'
    '\t\tStart = 512;\n'
    '\t\tif (Force == CLAN_FORCE) then\n'
    '\t\t\tStart = 704;\n'
    '\t\tendif;\n'
    '\t\tif (Force == ALLIED_FORCE) then\n'
    '\t\t\tStart = 896;\n'
    '\t\tendif;\n'
    '\t\tStop = Start + 191;\n'
    '\n'
    '\t\tNumType = 0;\n'
    '\t\tDead = 0;\n'
    '\n'
    '\t\tfor x = Start to Stop do\n'
    '\t\t\tif (objectTypeId(x) > 0) then\n'
    '\t\t\t\tNumType = NumType + 1;\n'
    '\t\t\t\tif (isdead(x)) then\n'
    '\t\t\t\t\tDead = Dead + 1;\n'
    '\t\t\t\tendif;\n'
    '\t\t\tendif;\n'
    '\t\tendfor;\n'
    '\n'
)
_ALLIED_RANGE = "\t\t\tFirst = ALLIED_LANCE0;\n\t\t\tLast = ALLIED_LANCE0 + 15;\n"
_NO_ALLIES = "\t\t\treturn(0);\n"
_RENAMES = {"patrol": "mc1Patrol", "setcaptureable": "setCapturable", "isdeadorfled": "mc1IsDeadOrFled",
            "setpotentialcontact": "mc1SetPotentialContact", "setsalvage": "mc1SetSalvage",
            "settrainspeed": "mc1SetTrainSpeed", "numvehicletype": "mc1NumVehicleType",
            "objecttypeid": "mc1ObjectTypeID", "numalive": "mc1NumAlive", "numdead": "mc1NumDead",
            "isdead": "mc1IsDead", "getvehicleid": "mc1VehicleID", "inhotspot": "mc1InHotSpot", "iswithinarea": "mc1IsWithinArea",
            "iscaptured": "mc1IsCaptured", "numcapturedeadorfled": "mc1NumCapturedDeadOrFled", "vehicleid": "mc1UnitVehicleID"}
_MISSION_ONLY = frozenset({"isdead", "numalive", "numdead", "numvehicletype", "objecttypeid", "iswithinarea"})
_ID_CALLS = frozenset({"getvehicleid", "inhotspot", "iscaptured", "numcapturedeadorfled", "vehicleid"})
_PLAN_CALLS = frozenset({"iscaptured", "numcapturedeadorfled", "vehicleid"})   # their helpers come from the plan: no plan, no rename
_INT = re.compile(r"^\s*(\d+)\s*$")


@dataclass
class RewriteReport:
    renamed_calls: dict[str, int] = field(default_factory=dict)
    anchors_rewritten: int = 0
    includes: dict[str, str] = field(default_factory=dict)
    unresolved: list[str] = field(default_factory=list)
    vehicle_consts: int = 0
    loose_ids: int = 0
    salvage: SalvageReport = field(default_factory=SalvageReport)


def literal_anchor_refs(src: str) -> set[tuple[int, int]]:
    """(block, vertex) pairs of every integer-literal getTerrainObjectPartID call."""
    refs = set()
    for call in abl_text.find_calls(src, "getterrainobjectpartid"):
        if len(call.args) == 2:
            a, b = (_INT.match(x) for x in call.args)
            if a and b:
                refs.add((int(a.group(1)), int(b.group(1))))
    return refs


def _edits(src: str, anchors: dict, report: RewriteReport, skip: frozenset = frozenset(),
           plan: actor_ids.IdPlan | None = None) -> list[tuple[int, int, str]]:
    edits: list[tuple[int, int, str]] = []
    for call in abl_text.find_calls(src):
        low = call.name.lower()
        if low == "getterrainobjectpartid":
            m = [_INT.match(x) for x in call.args] if len(call.args) == 2 else []
            if len(m) != 2 or not all(m):
                report.unresolved.append(f"getTerrainObjectPartID non-literal args: {call.args!r}")
                continue
            key = (int(m[0].group(1)), int(m[1].group(1)))
            anchor = anchors.get(key)
            if anchor is None:
                report.unresolved.append(f"getTerrainObjectPartID{key} has no anchor")
                continue
            edits.append((call.open_paren + 1, call.close_paren, f"{anchor.cell[0]},{anchor.cell[1]}"))
            report.anchors_rewritten += 1
        elif (low in _RENAMES and low not in skip and (low != "isdead" or (plan is not None and plan.deferred))
              and (low not in _PLAN_CALLS or plan is not None)):
            edits.append((call.name_start, call.name_start + len(call.name), _RENAMES[low]))
            report.renamed_calls[low] = report.renamed_calls.get(low, 0) + 1
    for tok in abl_text.tokenize(src):
        if tok.kind == "number" and plan is not None and plan.loose and tok.text.isdigit():
            pid = plan.loose_id(int(tok.text))
            if pid is not None:
                edits.append((tok.start, tok.end, str(pid)))
                report.loose_ids += 1
            continue
        if tok.kind == "ident" and plan is not None:
            pid = plan.vehicle_const(tok.text)
            if pid is not None:
                edits.append((tok.start, tok.end, str(pid)))
                report.vehicle_consts += 1
            continue
        if tok.kind != "directive":
            continue
        m = re.search(r'"([^"]+)"', tok.text)
        if not m:
            continue
        new = include_name(m.group(1))
        report.includes[m.group(1)] = new
        edits.append((tok.start + m.start(1), tok.start + m.end(1), new))
    return edits


def _apply(src: str, edits: list[tuple[int, int, str]]) -> str:
    for start, end, text in sorted(edits, reverse=True):
        src = src[:start] + text + src[end:]
    return src


def _inject_helpers(src: str, helpers: str = MC1_HELPERS, allied: bool = False, vehicle_body: str | None = None,
                    extra: str = "", type_body: str = "") -> str:
    helpers = helpers.replace("\t\t\tMC1_ALLIED_RANGE\n", _ALLIED_RANGE if allied else _NO_ALLIES)
    helpers = helpers.replace("\t\tMC1_TYPE_TABLE\n", type_body)
    helpers = helpers.replace("\t\tMC1_VEHICLE_TABLE\n", vehicle_body or _ALL_VEHICLES) + extra
    toks = [t for t in abl_text.tokenize(src) if t.kind == "ident"]
    for want in ("function", "code"):
        for t in toks:
            if t.text.lower() == want:
                line_start = src.rfind("\n", 0, t.start) + 1
                return src[:line_start] + helpers + src[line_start:]
    raise ValueError("no function or code section to inject helpers before")


# A scripted air strike names MC1's object type. Ours are 0 small, 1 large, 2 sensor. MC1's large air strike (507) hits 4 times 5,
# our small one 3 times 8 and our large one 3 times 20: so it becomes a small one.
_STRIKES = {"507": "0", "508": "0", "509": "2"}
_STRIKE = re.compile(r"\b(callstrike(?:ex)?\s*\(\s*)(50[789])\b", re.I)


def _rewrite(src: str, anchors: dict, inject: bool, skip: frozenset = frozenset(), allied: bool = False,
             vehicle_body: str | None = None, plan: actor_ids.IdPlan | None = None, type_body: str = "") -> tuple[str, RewriteReport]:
    report = RewriteReport()
    out = _STRIKE.sub(lambda m: m[1] + _STRIKES[m[2]], _apply(src, _edits(src, anchors, report, skip, plan)))
    if inject:
        out = _inject_helpers(out, allied=allied, vehicle_body=vehicle_body, type_body=type_body,
                              extra=actor_ids.helpers(plan, True) if plan is not None else "")
    return out, report


# MC1's trunc() accepted the integer random() result; MC2's takes a real (mx0102: TimeDead = trunc(random(35))).
_TRUNC_RANDOM = re.compile(r"\btrunc\s*\(\s*(random\s*\([^()]*\))\s*\)", re.I)


_VEHICLE_ID = re.compile(r"^getvehicleid\s*\(\s*(\w+)\s*,\s*(\d+)\s*,\s*(\d+)\s*\)$", re.I)


def capture_ids(srcs: list[str], plan: actor_ids.IdPlan) -> tuple[int, ...]:
    """Runtime ids of the vehicles the original scripts make capturable (setCaptureable(getVehicleID(force, group, member), TRUE))."""
    ids = set()
    for src in srcs:
        for call in abl_text.find_calls(src):
            m = _VEHICLE_ID.match(call.args[0].strip()) if call.name.lower() == "setcaptureable" and call.args else None
            if m and call.args[1].strip().lower() == "true":
                ids.add(plan.part_id(actor_ids.FORCE_COMMANDER[m.group(1).upper()], int(m.group(2)), int(m.group(3))))
    return tuple(sorted(ids))


def _flag_capturable(src: str, ids: tuple[int, ...]) -> str:
    """The module tick repeats the script's own capture calls for vehicles (capture_ids): init runs them once, and the engine's
    setCapturable finds no unit that is placed with Exists = 0 (the trucks of 0303 and dm_06 come with objectCreate later)."""
    codes = [t for t in abl_text.tokenize(src) if t.kind == "ident" and t.text.lower() == "code"]
    if not ids or not codes:
        return src
    return _apply(src, [(codes[-1].end, codes[-1].end, "\n" + "".join(f"    setCapturable({i}, TRUE);\n" for i in ids))])


def rewrite_mission(src: str, anchors: dict, includes: dict[str, str], allied: bool = False,
                    vehicle_body: str | None = None, plan: actor_ids.IdPlan | None = None, type_body: str = "",
                    capture_ids: tuple[int, ...] = (), srcs: list[str] | None = None,
                    prices: dict[int, int] | None = None) -> tuple[str, RewriteReport]:
    """The mission module always gets the helpers: its includes call them. srcs: the module and its includes, for the setSalvage calls."""
    src = _flag_capturable(_mis0101_extras(src), capture_ids)
    src, salvage = _salvage_pay(src, salvage_calls(srcs if srcs is not None else [src]), srcs if srcs is not None else [src], anchors, prices)
    out, report = _rewrite(src, anchors, True, allied=allied, vehicle_body=vehicle_body, plan=plan, type_body=type_body)
    report.salvage = salvage
    return _TRUNC_RANDOM.sub(r"\1", out), report


def rewrite_brain(src: str, includes: dict[str, str], anchors: dict | None = None,
                  plan: actor_ids.IdPlan | None = None) -> tuple[str, RewriteReport]:
    # brains keep the library NumAlive/NumDead/NumVehicleType (no helper injection for them)
    out, report = _rewrite(src, anchors or {}, False, _MISSION_ONLY, plan=plan)
    if plan is not None and (_ID_CALLS & set(report.renamed_calls) or report.vehicle_consts):
        out = _inject_helpers(out, "", extra=actor_ids.helpers(plan, False))
    if {"isdeadorfled", "setpotentialcontact", "setsalvage", "settrainspeed"} & set(report.renamed_calls):
        out = _inject_helpers(out)
    if "patrol" in report.renamed_calls:
        out = _inject_helpers(out, MC1_PATROL)
    return out, report


SPOTTER, SPOTTER_TYPE = "PV21600", 524   # MC1's AeroSpace Spotter (its type 420) and MC2's AeroSpotter
_SPOT = """\
function mc1SpotterCalls : boolean;

	var
		integer[64]	seen;
		integer	count;
		real	range;
		real	angle;
		real	sight;
		real[3]	here;
		real[3]	there;
		static real[3]	away;
		static integer[19]	params;

	code
		if ((objectTypeId(CUR_OBJECT_ID) <> %d) OR (getIntegerMemory(I_PERMIT_FIGHTING) <> YES) OR
			(getIntegerMemory(I_TACTIC) <> TACTIC_CALL_STRIKE)) then
			return(FALSE);
		endif;
		if (getIntegerMemory(I_INTEGER_A) == 2) then
			if ((getTacOrder(-1, range, params) == 2) AND (distanceToPosition(CUR_OBJECT_ID, away) > 15.0)) then
				return(TRUE);
			endif;
			setIntegerMemory(I_INTEGER_A, 0);
		endif;
		count = getContacts(seen, CT_ENEMY + CT_LOS, CS_DISTANCE);
		if (count <= 0) then
			return(FALSE);
		endif;
		selectContact(1, seen[0]);
		getContactRelativePosition(range, angle);
		getObjectPosition(CUR_OBJECT_ID, here);
%s		if ((range < 0.0) OR (range > sight) OR (range > getRealMemory(R_ENGAGE_RADIUS))) then
			return(FALSE);
		endif;
		getObjectPosition(seen[0], there);
		orderWait(0.0, FALSE);
		setTarget(CUR_OBJECT_ID, seen[0]);
		callStrikeEx(0, seen[0], there[0], there[1], -1.0, TRUE, 6.0);
		if (range < 1.0) then
			range = 1.0;
		endif;
		range = 100.0 / range;
		away[0] = here[0] + (here[0] - there[0]) * range;
		away[1] = here[1] + (here[1] - there[1]) * range;
		away[2] = here[2];
		orderMoveTo(away, RUN);
		setIntegerMemory(I_INTEGER_A, 2);
		return(TRUE);

endfunction;

"""


def spotter(brain: str, sight_tiles: list[int]) -> str:
    """MC1's default for a spotter (orders.abx, by the type number, which is another one here): run up, call one small strike, run away.
    MC1 goes up to 75 m; here it calls from as far as it sees (owner 12-24). sight_tiles: MC1's sight by ground level.
    Before the brain's own settings; other units with the same brain are left alone."""
    sight, last = "", None
    for level, tiles in enumerate(sight_tiles[:33]):
        if tiles != last:
            value = f"sight = {tiles * 25}.0;"
            sight += f"\t\tif (here[2] > {(level - 1) * LEVEL_WU + 0.5}) then\n\t\t\t{value}\n\t\tendif;\n" if last else f"\t\t{value}\n"
            last = tiles
    lines = ("if (objectTypeId(CUR_OBJECT_ID) == %d) then" % SPOTTER_TYPE, "    setIntegerMemory(I_TACTIC,TACTIC_CALL_STRIKE);",
             "    setIntegerMemory(I_IDENTIFY_CONTACTS,YES);", "    setIntegerMemory(I_MOVE_TO_ENGAGE,YES);",
             "    setRealMemory(R_ENGAGE_RADIUS,700.0);", "    setRealMemory(R_DISENGAGE_RADIUS,700.0);",
             "    setRealMemory(R_ATTACK_RANGE,150.0);", "endif;")
    out, n = re.subn(r'(?im)^([ \t]*)#include_\s*"ubinit\.abi"[ \t]*$', lambda m: "\n".join([m[0], *(m[1] + x for x in lines)]), brain.replace("\r\n", "\n"))
    out, calls = re.subn(r"(?im)^([ \t]*)initOrders\s*;", r"\g<0>\n\1if (mc1SpotterCalls) then\n\1    return(1);\n\1endif;", out)
    if (n, calls) != (1, 1):
        raise ValueError(f"spotter brain: {n} times ubinit.abi, {calls} times initOrders")
    return _inject_helpers(out, _SPOT % (SPOTTER_TYPE, sight))


def rewrite_include(src: str, anchors: dict, includes: dict[str, str],
                    plan: actor_ids.IdPlan | None = None) -> tuple[str, RewriteReport]:
    return _rewrite(src, anchors, False, plan=plan)
