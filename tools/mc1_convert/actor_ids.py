"""Runtime part ids of MC1 actors (lane 346).

The engine gives a mover its part id from its place in the commander's group list (code/objmgr_misc.cpp calcPartId,
code/unitdesg.h): 512 + commander * 16 groups * 12 slots + group * 12 + slot. Commander 0 is the player, 1 the clan,
2 the allies. The stock misconst.abi / miscfunc.abi disagree (32 groups, stride 4/5, CLAN_VEHICLE0_STAR0 = 896,
ALLIED_VEHICLE0_LANCE0 = 1280), so MC1 scripts that compute an id or query a force by area address empty ids.
This module owns the right arithmetic: the converter rewrites those calls to mc1VehicleID / mc1InHotSpot /
mc1IsWithinArea (abl_rewrite.py), which are generated from the plan built here.

MC1 missions may also define more groups than the engine's 16 per commander (MIS0505 has 22 CLAN groups); the
extra groups are folded into the nearest same-commander group that has room, and the plan records where each
MC1 (commander, group, member) ended up.
"""

from __future__ import annotations

import math
import re
from dataclasses import dataclass, field

from .errors import ConvertError
from .mission_src import Mc1Group, Mc1Mission

MIN_MOVER_PART_ID = 512
GROUP_SLOTS = 12          # MAX_MOVERGROUP_COUNT_START
MAX_GROUPS = 16           # MAX_MOVERGROUPS
COMMANDER_STRIDE = MAX_GROUPS * GROUP_SLOTS
FORCE_COMMANDER = {"PLAYER_FORCE": 0, "CLAN_FORCE": 1, "ALLIED_FORCE": 2}
_COMMANDER_PREFIX = {"PLAYER": 0, "CLAN": 1, "ALLIED": 2}
_VEHICLE_CONST = re.compile(r"^(PLAYER|CLAN|ALLIED)_VEHICLE(\d+)_(?:LANCE|STAR)(\d+)$", re.I)


def mover_id(commander: int, group: int, slot: int) -> int:
    return MIN_MOVER_PART_ID + commander * COMMANDER_STRIDE + group * GROUP_SLOTS + slot


@dataclass(frozen=True)
class Slots:
    """Where an MC1 group lives at runtime: runtime group, first slot, slot count."""
    group: int
    offset: int
    count: int


@dataclass
class IdPlan:
    groups: list[Mc1Group] = field(default_factory=list)                 # runtime groups (what the FIT gets)
    remap: dict[tuple[int, int], Slots] = field(default_factory=dict)    # only entries that differ from identity

    def slots(self, commander: int, group: int) -> Slots:
        return self.remap.get((commander, group), Slots(group, 0, GROUP_SLOTS))

    def part_id(self, commander: int, group: int, member: int) -> int:
        s = self.slots(commander, group)
        return mover_id(commander, s.group, s.offset + member)

    def folded(self) -> int:
        return sum(1 for (_, g) in self.remap if g >= MAX_GROUPS)

    def vehicle_const(self, name: str) -> int | None:
        """MC1 constant like ALLIED_VEHICLE0_LANCE0 -> runtime part id; None for any other name."""
        m = _VEHICLE_CONST.match(name)
        if not m:
            return None
        return self.part_id(_COMMANDER_PREFIX[m.group(1).upper()], int(m.group(3)), int(m.group(2)))


def _centroid(mission: Mc1Mission, mates) -> tuple[float, float]:
    by_index = {p.index: p for p in mission.parts}
    pts = [(by_index[m].x, by_index[m].y) for m in mates if m in by_index]
    if not pts:
        return (0.0, 0.0)
    return (sum(x for x, _ in pts) / len(pts), sum(y for _, y in pts) / len(pts))


def _used(mates) -> int:
    """Slots a group spans: MC1 group lists are padded with 0 (empty slot), and a member keeps its slot index."""
    n = 0
    for i, m in enumerate(mates):
        if m:
            n = i + 1
    return n


def _window(target: list[int], mates: list[int]) -> int | None:
    """Smallest slot offset at which the occupied slots of `mates` all land on empty slots of `target`."""
    span = _used(mates)
    for off in range(GROUP_SLOTS - span + 1):
        if all(not (mates[i] and (off + i >= len(target) or target[off + i])) for i in range(span)):
            return off
    return None


def build_plan(mission: Mc1Mission) -> IdPlan:
    """Groups past the engine's 16 take a free group number, else join the nearest group (by centroid) with room."""
    plan = IdPlan()
    by_cmdr: dict[int, dict[int, list[int]]] = {}
    for g in sorted(mission.groups, key=lambda g: (g.commander, g.group)):
        if len(g.mates) > GROUP_SLOTS:
            raise ConvertError(f"MC1 group {g.commander}/{g.group} has {len(g.mates)} slots (engine limit {GROUP_SLOTS})")
        by_cmdr.setdefault(g.commander, {})[g.group] = list(g.mates) + [0] * (GROUP_SLOTS - len(g.mates))
    for cmdr, groups in by_cmdr.items():
        original = {g: _used(m) for g, m in groups.items()}
        receivers: set[int] = set()
        for g in sorted(k for k in groups if k >= MAX_GROUPS):
            mates = groups.pop(g)
            free = [n for n in range(MAX_GROUPS) if n not in groups]
            if free:
                groups[free[0]] = mates
                plan.remap[(cmdr, g)] = Slots(free[0], 0, _used(mates))
                continue
            cx, cy = _centroid(mission, mates)
            fits = [(math.dist((cx, cy), _centroid(mission, tm)), t, _window(tm, mates))
                    for t, tm in groups.items() if t < MAX_GROUPS]
            fits = [f for f in fits if f[2] is not None]
            if not fits:
                raise ConvertError(f"MC1 group {cmdr}/{g}: no group of commander {cmdr} has room for its members")
            _, target, off = min(fits, key=lambda f: (f[0], f[1]))
            for i, m in enumerate(mates):
                if m:
                    groups[target][off + i] = m
            plan.remap[(cmdr, g)] = Slots(target, off, _used(mates))
            receivers.add(target)
        for t in sorted(receivers):
            # the receiving group's own MC1 id covers only its original slots
            plan.remap[(cmdr, t)] = Slots(t, 0, original[t])
        for g in sorted(groups):
            plan.groups.append(Mc1Group(cmdr, g, tuple(groups[g])))
    return plan


def table(mission: Mc1Mission, plan: IdPlan | None = None) -> dict[tuple[int, int, int], int]:
    """(commander, MC1 group, member) -> runtime part id, for every placed member."""
    plan = plan or build_plan(mission)
    return {(g.commander, g.group, i): plan.part_id(g.commander, g.group, i)
            for g in sorted(mission.groups, key=lambda g: (g.commander, g.group)) for i, m in enumerate(g.mates) if m}


def group_remap_lines(plan: IdPlan) -> list[str]:
    """ABL statements (tab-indented, 2 levels) that move First/Size for folded or shrunk groups; Cmdr and Group are set."""
    lines = []
    for (c, g), s in sorted(plan.remap.items()):
        lines += [f"\t\t\tif ((Cmdr == {c}) AND (Group == {g})) then",
                  f"\t\t\t\tFirst = {mover_id(c, s.group, s.offset)};",
                  f"\t\t\t\tSize = {s.count};",
                  "\t\t\tendif;"]
    return lines


def helpers(plan: IdPlan, with_area: bool) -> str:
    """ABL source of mc1VehicleID, mc1UnitRange, mc1InHotSpot (and mc1IsWithinArea when with_area; it needs the
    mission module's `position` type, which warrior brains do not have)."""
    remap = "\n".join(group_remap_lines(plan))
    out = f"""\
function mc1VehicleID(integer Force, integer Group, integer Member) : integer;

	var

		integer Cmdr;
		integer First;
		integer Size;

	code

		// Runtime part id (code/objmgr_misc.cpp calcPartId); the stock getVehicleID uses other strides.
		Cmdr = 0;
		if (Force == CLAN_FORCE) then
			Cmdr = 1;
		endif;
		if (Force == ALLIED_FORCE) then
			Cmdr = 2;
		endif;
		First = {MIN_MOVER_PART_ID} + (Cmdr * {COMMANDER_STRIDE}) + (Group * {GROUP_SLOTS});
		Size = {GROUP_SLOTS};
		if (Group > -1) then
{remap}
		endif;
		return(First + Member);

endfunction;

function mc1UnitRange(integer Unit, @integer First, @integer Size);

	var

		integer Cmdr;
		integer Group;

	code

		// Unit is a force (500-502), a group id (PLAYER_LANCE0 1, CLAN_STAR0 165, ALLIED_LANCE0 329) or one object id.
		Cmdr = -1;
		Group = 0;
		if ((Unit > 0) AND (Unit < 165)) then
			Cmdr = 0;
			Group = Unit - 1;
		endif;
		if ((Unit > 164) AND (Unit < 329)) then
			Cmdr = 1;
			Group = Unit - 165;
		endif;
		if ((Unit > 328) AND (Unit < 493)) then
			Cmdr = 2;
			Group = Unit - 329;
		endif;
		First = Unit;
		Size = 1;
		if (Cmdr > -1) then
			First = {MIN_MOVER_PART_ID} + (Cmdr * {COMMANDER_STRIDE}) + (Group * {GROUP_SLOTS});
			Size = {GROUP_SLOTS};
{remap}
		endif;
		if ((Unit > 499) AND (Unit < 503)) then
			First = {MIN_MOVER_PART_ID} + ((Unit - 500) * {COMMANDER_STRIDE});
			Size = {COMMANDER_STRIDE};
		endif;

endfunction;

function mc1InHotSpot(integer Unit, real X, real Y, real Radius) : boolean;

	var

		real[3] Spot;
		real Distance;
		integer i;
		integer First;
		integer Size;

	code

		// Stock inHotSpot scans ids the engine never assigns for the clan and allied forces.
		Spot[0] = X;
		Spot[1] = Y;
		Spot[2] = 0.0;
		mc1UnitRange(Unit, First, Size);
		for i = 0 to (Size - 1) do
			if (isAlive(First + i)) then
				Distance = distanceToPosition(First + i, Spot);
				if ((Distance <> -1) AND (Distance <= Radius)) then
					return(TRUE);
				endif;
			endif;
		endfor;
		return(FALSE);

endfunction;

"""
    if with_area:
        out += """\
function mc1IsWithinArea(integer Unit, position Point, real Radius) : boolean;

	var

		real Distance;
		integer i;
		integer First;
		integer Size;

	code

		mc1UnitRange(Unit, First, Size);
		for i = 0 to (Size - 1) do
			if (isAlive(First + i)) then
				Distance = distanceToPosition(First + i, Point);
				if ((Distance <> -1) AND (Distance > Radius)) then
					return(FALSE);
				endif;
			endif;
		endfor;
		return(TRUE);

endfunction;

"""
    return out
