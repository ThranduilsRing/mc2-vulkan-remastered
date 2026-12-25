"""MC1 pilot profiles -> MC2 warrior FITs (lane 166).

MC1 keeps one data/missions/warriors/pmw000NN.fit per MechWarrior (name, callsign, rank, four skills,
personality). The converter used the stock pmwregular for everyone. Here each warrior whose MC1 profile
exists becomes warriors/mc1_pmw000NN.fit: the stock pmwregular template (so every key MC2 reads stays:
PictureIndex, SpecialtySkills, Awards) with the MC1 Name, Callsign, Rank, PersonalityTraits and Skills.
MC1 and MC2 skills share the 0-100 scale; values are copied [ESTIMATE: no tuning pass yet].
"""

from __future__ import annotations

import re
from pathlib import Path

PREFIX = "mc1_"
COPIED = {"General": ("Name", "Callsign", "Rank"),
          "PersonalityTraits": ("Professionalism", "Decorum", "Aggressiveness", "Courage"),
          "Skills": ("Piloting", "Jumping", "Sensors", "Gunnery")}
# Which of MC1's 43 radio lines is played at each of MC2's 42 places (data/sound/radio.csv of both games). MC1 has no line for a called shot,
# a refit left unfinished, a salvaged 'Mech or guard duty: those take "acknowledged", "cannot do that", "captured" and "acknowledged".
RADIO = (0, 1, 2, 0, 11, 12, 18, 30, 26, 26, 39, 40, 21, 22, 13, 13, 31, 32, 17, 37, 38, 3, 25, 18, 16, 14, 20, 27, 41, 42, 4, 34, 35, 36, 0, 1, 2, 9, 10, 13, 5, 6)
_LINE = re.compile(r"^(\s*\w+(?:\[\d+\])?\s+)(\w+)(\s*=\s*)(.*?)\s*$")


def profile_name(mc1_profile: str) -> str:
    return PREFIX + mc1_profile.lower()


def _short(value: str) -> str:
    """The bar's name field holds about ten letters: MC1's "Player Vehicle Crew A" becomes "Crew A"."""
    return re.sub(r'(?i)"player vehicle (crew \w)"', lambda m: '"' + m.group(1).title().replace("Crew ", "Crew ") + '"', value)


def _values(text: str) -> dict[tuple[str, str], str]:
    out, block = {}, None
    for line in text.splitlines():
        s = line.strip()
        if s.startswith("[") and s.endswith("]"):
            block = s[1:-1]
        elif block in COPIED and (m := _LINE.match(line)) and m.group(2) in COPIED[block]:
            out[(block, m.group(2))] = _short(m.group(4)) if m.group(2) == "Name" else m.group(4)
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


def voices(data: Path, mc1_root: Path, mfst) -> dict[str, int]:
    """Every converted pilot speaks with its MC1 voice: data/sound/mc1_<voice>.pak in MC2's order. -> voice: number of pilots."""
    from tools.pak_append import PacketRecord, read_packets, write_pak
    have = {p.stem.lower(): p for p in (mc1_root / "DATA/SOUND").glob("*.[Pp][Aa][Kk]")}
    count: dict[str, int] = {}
    for fit in sorted((data / "missions" / "warriors").glob(PREFIX + "pmw*.fit")):
        key = f"data/missions/warriors/{fit.stem.removeprefix(PREFIX)}.fit"
        named = re.search(r'(?i)pilotAudio\s*=\s*"([^"]*)"', mfst.read(key).decode("latin-1")) if mfst.has(key) else None
        voice = named[1].lower() if named else ""
        if voice not in have:
            continue
        text = fit.read_bytes().decode("latin-1")
        fit.unlink()
        fit.write_bytes(re.sub(r'(?i)(pilotAudio\s*=\s*)"[^"]*"', rf'\g<1>"{PREFIX}{voice}"', text).encode("latin-1"))
        count[voice] = count.get(voice, 0) + 1
    (data / "sound").mkdir(exist_ok=True)
    for voice in count:
        lines = read_packets(have[voice])
        if len(lines) > max(RADIO):
            write_pak([PacketRecord(i, lines[k].storage_type, lines[k].payload) for i, k in enumerate(RADIO)], data / "sound" / f"{PREFIX}{voice}.pak")
    return count
