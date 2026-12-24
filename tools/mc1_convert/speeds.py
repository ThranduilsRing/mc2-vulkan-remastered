"""MC1's running speed for the Commando and the Uller: 36 m/s (SPRITES.PAK packets 13 and 8, running gesture StartVelocity); MC2's
light 'Mechs run 27. The other 'Mechs of the campaign are within a tenth of MC1's speed and stay.

The speed is the "StartVel"/"EndVel" of the running gesture in data/tgl/<name>.ini, the legs are data/tgl/<name>run.agl. Both rise by
the same factor, so a foot covers as much ground per step as before: no new sliding, a quicker step.
"""

from __future__ import annotations

import re
import struct
from pathlib import Path

from .errors import ConvertError

RUN = {"commando": 36.0, "uller": 36.0}
RUN_VALUES = ((6, "EndVel"), (7, "StartVel"), (7, "EndVel"), (8, "StartVel"))   # walk to run, run, run to walk


def run_ini(text: str, speed: float) -> tuple[str, float]:
    """The ini with the running gesture at `speed`; the factor against its old speed."""
    old = set()
    for gesture, key in RUN_VALUES:
        m = re.search(rf"(?ms)^\[Gestures{gesture}\]((?:(?!^\[).)*?^f {key}\s*=\s*)([-\d.]+)", text)
        if not m:
            raise ConvertError(f"no [Gestures{gesture}] {key}")
        old.add(float(m[2]))
        text = text[:m.start(2)] + f"{speed:.6f}" + text[m.end(2):]
    if len(old) != 1 or min(old) <= 0:
        raise ConvertError(f"the running gesture has the speeds {sorted(old)}")
    return text, speed / old.pop()


def faster_agl(raw: bytes, factor: float) -> bytes:
    """The animation with every joint's frames per second times `factor` (joint: 49 bytes of header, then its two tracks)."""
    out, pos = bytearray(raw), 8
    for _ in range(struct.unpack_from("<I", raw, 4)[0]):
        rate, _ticks, rotations, places = struct.unpack_from("<ffII", raw, pos + 33)
        struct.pack_into("<f", out, pos + 33, rate * factor)
        pos += 49 + rotations + places
    if pos != len(raw):
        raise ConvertError("not a compiled animation")
    return bytes(out)


def write(data: Path, stock_root: Path) -> None:
    from tools.mc2x_import.fst import decompress_entry, fst_entries

    folder = Path(data) / "tgl"
    folder.mkdir(parents=True, exist_ok=True)
    packed = Path(stock_root) / "tgl.fst"   # an install of a release has none: its files are given as plain ones
    stock = {n.lower().replace("\\", "/"): (o, c, r, z, d) for o, c, r, n, z, d in fst_entries(packed)} if packed.is_file() else {}

    def source(name: str) -> bytes:
        loose = next((p for p in (folder / name, Path(stock_root) / "data/tgl" / name) if p.is_file()), None)
        return loose.read_bytes() if loose else decompress_entry(*stock[f"data/tgl/{name}"])

    for name, speed in RUN.items():
        text, factor = run_ini(source(f"{name}.ini").decode("latin-1"), speed)
        legs = faster_agl(source(f"{name}run.agl"), factor)
        (folder / f"{name}.ini").write_bytes(text.encode("latin-1"))
        (folder / f"{name}run.agl").write_bytes(legs)
