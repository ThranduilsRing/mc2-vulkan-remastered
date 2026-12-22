"""MC1 pilot profiles -> MC2 warrior FITs (lane 166).

MC1 keeps one data/missions/warriors/pmw000NN.fit per MechWarrior (name, callsign, rank, four skills,
personality). The converter used the stock pmwregular for everyone. Here each warrior whose MC1 profile
exists becomes warriors/mc1_pmw000NN.fit: the stock pmwregular template (so every key MC2 reads stays:
PictureIndex, SpecialtySkills, Awards) with the MC1 Name, Callsign, Rank, PersonalityTraits and Skills.
MC1 and MC2 skills share the 0-100 scale; values are copied [ESTIMATE: no tuning pass yet].
"""

from __future__ import annotations

import re

PREFIX = "mc1_"
COPIED = {"General": ("Name", "Callsign", "Rank"),
          "PersonalityTraits": ("Professionalism", "Decorum", "Aggressiveness", "Courage"),
          "Skills": ("Piloting", "Jumping", "Sensors", "Gunnery")}
_LINE = re.compile(r"^(\s*\w+(?:\[\d+\])?\s+)(\w+)(\s*=\s*)(.*?)\s*$")


def profile_name(mc1_profile: str) -> str:
    return PREFIX + mc1_profile.lower()


def _values(text: str) -> dict[tuple[str, str], str]:
    out, block = {}, None
    for line in text.splitlines():
        s = line.strip()
        if s.startswith("[") and s.endswith("]"):
            block = s[1:-1]
        elif block in COPIED and (m := _LINE.match(line)) and m.group(2) in COPIED[block]:
            out[(block, m.group(2))] = m.group(4)
    return out


def convert(mc1_text: str, template_text: str, mc1_profile: str) -> str:
    """The template FIT with the MC1 pilot's copied values; keys missing in MC1 keep the template value."""
    src = _values(mc1_text)
    lines, block = [], None
    for line in template_text.splitlines():
        s = line.strip()
        if s.startswith("[") and s.endswith("]"):
            block = s[1:-1]
        m = _LINE.match(line)
        if m and block == "General" and m.group(2) == "DescIndex":
            # the template's string id 42032 is "REGULAR" and wins over the Name (warrior.cpp reads it first)
            line = f"{m.group(1)}{m.group(2)}{m.group(3)}-1"
        elif m and (block, m.group(2)) in src:
            line = f"{m.group(1)}{m.group(2)}{m.group(3)}{src[(block, m.group(2))]}"
        lines.append(line)
    head = f"// converted from MC1 data/missions/warriors/{mc1_profile.lower()}.fit (tools/mc1_convert/pilots.py)"
    body = "\r\n".join(lines)
    return body.replace("FITini", "FITini\r\n" + head, 1) + "\r\n"
