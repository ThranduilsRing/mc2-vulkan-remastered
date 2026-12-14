"""MC1 -> MC2 ABL source rewrite (T18).

Rules: getTerrainObjectPartID(block, vertex) -> (cell row, cell col) through the anchor
manifest; isDeadOrFled -> mc1IsDeadOrFled (module-local port of the stock library function);
setCaptureable -> setCapturable; setPotentialContact -> mc1SetPotentialContact (MC2 has no
such native, the helper is a no-op); setSalvage -> no-op helper (the native's stub unbalances the
ABL stack at runtime; salvage is out of v1 scope); #include_ names -> naming.include_name.
"""

from __future__ import annotations

import re
from dataclasses import dataclass, field

from . import abl_text
from .naming import include_name

# Verbatim port of library isdeadorfled (stock miscfunc.abx), renamed; plus the no-op contact helper.
MC1_HELPERS = """\
function mc1IsDeadOrFled(integer Unit) : boolean;

	var

		integer NAlive;
		integer[9] tallyList;

	code

		tallyList[OBJECT_STATUS_NORMAL] = 0;
		tallyList[OBJECT_STATUS_STARTING_UP] = 0;
		tallyList[OBJECT_STATUS_SHUTTING_DOWN] = 0;
		tallyList[OBJECT_STATUS_SHUTDOWN] = 0;
		tallyList[OBJECT_STATUS_NONEXIST] = 0;
		tallyList[OBJECT_STATUS_INACTIVE] = 0;

		objectStatusCount(Unit, tallyList);
		NAlive = tallyList[OBJECT_STATUS_NORMAL] + tallyList[OBJECT_STATUS_STARTING_UP] + tallyList[OBJECT_STATUS_SHUTTING_DOWN] + tallyList[OBJECT_STATUS_SHUTDOWN];
		NAlive = NAlive + tallyList[OBJECT_STATUS_NONEXIST] + tallyList[OBJECT_STATUS_INACTIVE];
		if (NAlive > 0) then
			return(FALSE);
		else
			return(TRUE);
		endif;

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

		Unused = Obj + Component + Count;

endfunction;

"""

_RENAMES = {"setcaptureable": "setCapturable", "isdeadorfled": "mc1IsDeadOrFled",
            "setpotentialcontact": "mc1SetPotentialContact", "setsalvage": "mc1SetSalvage"}
_INT = re.compile(r"^\s*(\d+)\s*$")


@dataclass
class RewriteReport:
    renamed_calls: dict[str, int] = field(default_factory=dict)
    anchors_rewritten: int = 0
    includes: dict[str, str] = field(default_factory=dict)
    unresolved: list[str] = field(default_factory=list)


def literal_anchor_refs(src: str) -> set[tuple[int, int]]:
    """(block, vertex) pairs of every integer-literal getTerrainObjectPartID call."""
    refs = set()
    for call in abl_text.find_calls(src, "getterrainobjectpartid"):
        if len(call.args) == 2:
            a, b = (_INT.match(x) for x in call.args)
            if a and b:
                refs.add((int(a.group(1)), int(b.group(1))))
    return refs


def _edits(src: str, anchors: dict, report: RewriteReport) -> list[tuple[int, int, str]]:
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
        elif low in _RENAMES:
            edits.append((call.name_start, call.name_start + len(call.name), _RENAMES[low]))
            report.renamed_calls[low] = report.renamed_calls.get(low, 0) + 1
    for tok in abl_text.tokenize(src):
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


def _inject_helpers(src: str) -> str:
    toks = [t for t in abl_text.tokenize(src) if t.kind == "ident"]
    for want in ("function", "code"):
        for t in toks:
            if t.text.lower() == want:
                line_start = src.rfind("\n", 0, t.start) + 1
                return src[:line_start] + MC1_HELPERS + src[line_start:]
    raise ValueError("no function or code section to inject helpers before")


def _rewrite(src: str, anchors: dict, inject: bool) -> tuple[str, RewriteReport]:
    report = RewriteReport()
    out = _apply(src, _edits(src, anchors, report))
    if inject:
        out = _inject_helpers(out)
    return out, report


def rewrite_mission(src: str, anchors: dict, includes: dict[str, str]) -> tuple[str, RewriteReport]:
    """The mission module always gets the helpers: its includes call them."""
    return _rewrite(src, anchors, True)


def rewrite_brain(src: str, includes: dict[str, str], anchors: dict | None = None) -> tuple[str, RewriteReport]:
    out, report = _rewrite(src, anchors or {}, False)
    if {"isdeadorfled", "setpotentialcontact", "setsalvage"} & set(report.renamed_calls):
        out = _inject_helpers(out)
    return out, report


def rewrite_include(src: str, anchors: dict, includes: dict[str, str]) -> tuple[str, RewriteReport]:
    return _rewrite(src, anchors, False)
