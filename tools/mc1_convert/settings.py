"""Mission settings for a converted MC1 scenario (lane 163): name, drop limit, briefing and extra markers.

MC1 keeps them in mis<nnnn>.fit [Campaign] (MaxTonnage, BriefingFile) and the briefing text file; MC2 reads
[MissionSettings] (MissionName, Blurb2 = the briefing-screen description, DropWeightLimit, ResourcePoints).
mission_overrides.json wins where the owner's reference differs from the install (mis0101: 90 t).
"""

from __future__ import annotations

import re

from .briefing import briefing_lines

STRIKE_POINTS, PROBE_POINTS = 7000, 2000   # ControlGui::vehicleCosts: MC1's counted strikes as MC2's points
BLURB_MAX = 4095          # objective_text::readPlain(file, "Blurb2", 4095) in logisticsmissioninfo.cpp


def blurb(raw: bytes) -> str:
    """MC1 briefing markup -> one FIT string with its own line breaks: the FIT reader keeps them inside a quoted value that spans
    lines (mclib/inifile_read.cpp readIdString). FIT strings carry no escapes: double quotes become single quotes. A line may not
    start with '[' (it would read as a block head)."""
    lines = [" " + s if s.startswith("[") else s for s in (x.rstrip().replace('"', "'") for x in briefing_lines(raw))]
    return "\n".join(lines)[:BLURB_MAX].rstrip()


def headline(raw: bytes) -> str:
    """The briefing's ***MISSION TITLE*** in title case, "" when it has none. A title over two lines is joined; **** marks a second one.
    ****CLASSIFIED**** is the banner."""
    out = ""
    for line in briefing_lines(raw):
        m = re.fullmatch(r"(\*{2,4})\s*([^*]+?)\s*\*{2,4}", line.strip())
        if m and m[2].upper() not in ("CLASSIFIED",) and not m[2].upper().startswith("TACTICAL"):
            words = " ".join(w[:1] + w[1:].lower() for w in m[2].replace('"', "'").split())
            out += (", " if m[1] == "****" else " ") + words if out else words
        elif out:
            break
    return out


def summary(raw: bytes, room: int = 330) -> str:
    """The campaign screen's text (Blurb2): its box holds five short lines, so the first whole sentences of the briefing's story."""
    parts = re.split(r"(?m)^-{5,}\s*$", blurb(raw))   # banner, title with the tasks, story, warnings
    plain = [" ".join(re.split(r"\*{2,}|<{3,}", p)[0].split()) for p in parts[min(2, len(parts) - 1):]]
    story = next(filter(None, plain), "")   # a time limit may stand in a part of its own before the story
    out = ""
    for sentence in re.split(r"(?<=[.!?])\s+(?=[A-Z'`])", story):
        if out and len(out) + len(sentence) + 1 > room:
            break
        out = f"{out} {sentence}".strip()
    return out or headline(raw)


def settings_fields(mission, overrides: dict, stem: str, briefing: bytes | None) -> list[tuple[str, object]]:
    """(key, value) pairs for set_field on the template's [MissionSettings] block."""
    name = overrides.get("mission_name") or (headline(briefing) if briefing is not None else "") or stem
    tonnage = overrides.get("max_tonnage", mission.max_tonnage)
    out: list[tuple[str, object]] = [
        ("MissionName", f'"{name}"'), ("MissionNameUseResourceString", "FALSE"),
        ("BlurbUseResourceString", "FALSE"), ("Blurb2UseResourceString", "FALSE"),
    ]
    if briefing is not None:
        text = blurb(briefing)
        out += [("Blurb", f'"{text}"'), ("Blurb2", f'"{summary(briefing)}"')]
    if tonnage:
        out.append(("DropWeightLimit", f"{float(tonnage):.6f}"))
    counts = getattr(mission, "support", (0, 0, 0, 0))
    out += [(f"Strikes{kind}", n) for kind, n in zip(("Large", "Small", "Sensor", "Camera"), counts)]   # mc2::StrikeCounts
    strikes, probes = sum(counts[:2]), sum(counts[2:])   # an exe without StrikeCounts pays with points
    points = strikes * STRIKE_POINTS + probes * PROBE_POINTS
    out.append(("ResourcePoints", int(overrides.get("resource_points", points))))
    out += [(f"{k}EnabledDefault", "TRUE" if n else "FALSE") for k, n in (
        ("AirStrikes", strikes), ("SensorProbes", probes), ("MineLayers", 0), ("ScoutCopters", 0), ("RepairVehicle", 0),
        ("SalvageCraft", 0), ("ArtilleryPiece", 0))]
    return out
