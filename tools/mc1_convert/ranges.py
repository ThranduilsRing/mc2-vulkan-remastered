"""MC1's weapon ranges for the campaign: the player's own gamesys.fit with MC1's bands in [WeaponRanges].

Both games count in the same meters (5.01 world units each, a tile is 25.6 m) and every converted weapon is in the same class in
both, but MC1 shoots farther (75/150/225 m against 60/120/180) and its Short/Medium/Long orders stand much farther out
(gamesys.fit [General] WeaponRange 60/140/200 against half the width of the band: 30/45/60). The file counts only while the
campaign is mounted; there it hides a gamesys.fit of a rule pack such as Magic Gamesys Tweaks.
"""

from __future__ import annotations

import csv
import io
import re
from collections import Counter
from pathlib import Path

from .errors import ConvertError
from .fst import Mc1Fst

NAME = "data/missions/gamesys.fit"
BANDS = ("Short", "Medium", "Long")
INSIDE = 10.0   # preferred distance: about one cell (8.5 m) inside the reach, or one step of the target ends the fire


def bands(compbas: str) -> list[tuple[float, float]]:
    """(minimum, reach) of MC1's three weapon classes, told apart by their minimum; the class's usual reach (machine guns: 48 m)."""
    reach: dict[float, Counter] = {}
    for row in csv.reader(io.StringIO(compbas)):
        if len(row) > 31 and row[0].isdigit() and row[3].endswith("Weapon"):
            reach.setdefault(float(row[28]), Counter())[float(row[31])] += 1
    out = [(lo, reach[lo].most_common(1)[0][0]) for lo in sorted(reach)]
    if len(out) != 3 or out[0][0] != 0:
        raise ConvertError(f"MC1 weapon table: expected three range classes, found {out}")
    return out


def order_distances(gamesys: str) -> list[float]:
    m = re.search(r"(?m)^f\[3\]\s*WeaponRange\s*=\s*([\d.]+)\s*,\s*([\d.]+)\s*,\s*([\d.]+)", gamesys)
    if not m:
        raise ConvertError("MC1 gamesys.fit: no WeaponRange")
    return [float(x) for x in m.groups()]


def gamesys_text(stock: str, spans: list[tuple[float, float]], orders: list[float]) -> str:
    """The stock file; only the values of [WeaponRanges] change, and OrderRanges is added (an exe that does not know it skips it)."""
    (_, short), (medium_min, medium), (_, long) = spans
    points = (medium_min, short - INSIDE, 100.0, medium - INSIDE, min(orders[2], long - INSIDE))
    lines = {f"f[2] {n}": f"{lo:.1f}, {hi:.1f}" for n, (lo, hi) in zip(BANDS, spans)}
    lines["f[5] OptimalRangePoints"] = ", ".join(f"{p:.1f}" for p in points)
    head, mark, rest = stock.partition("[WeaponRanges]")
    block, nxt, tail = rest.partition("\n[")
    for key, value in lines.items():
        block, n = re.subn(rf"(?m)^{re.escape(key)}\s*=[^\r\n]*", f"{key} = {value}", block)
        if n != 1:
            raise ConvertError(f"stock gamesys.fit [WeaponRanges]: {n} times {key}")
    eol = "\r\n" if "\r\n" in stock else "\n"
    extra = eol + "f[3] OrderRanges = " + ", ".join(f"{o:.1f}" for o in orders)
    block = re.sub(r"(?m)^(f\[5\] OptimalRangePoints[^\r\n]*)", lambda m: m[1] + extra, block)
    return head + mark + block + nxt + tail


def write(mc1_root: Path, data: Path, stock_root: Path) -> list[tuple[float, float]]:
    from tools.mc2x_import.fst import decompress_entry, fst_entries

    stock = next(decompress_entry(o, c, r, z, d) for o, c, r, n, z, d in fst_entries(Path(stock_root) / "mission.fst")
                 if n.lower().replace("\\", "/") == NAME)
    spans = bands(Mc1Fst.open(Path(mc1_root) / "MISC.FST").read("data/objects/compbas.csv").decode("latin-1"))
    orders = order_distances(Mc1Fst.open(Path(mc1_root) / "MISSION.FST").read(NAME).decode("latin-1"))
    path = Path(data) / "missions/gamesys.fit"
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(gamesys_text(stock.decode("latin-1"), spans, orders).encode("latin-1"))
    return spans
