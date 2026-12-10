"""Magic Ballistic's compbas must define the ammo row every Swarm LRM5 loadout names (MC2X mechs say 195, Magic's own rack says 231)."""
import csv
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def test_swarm_lrm5_ammo_resolves_under_either_id():
    rows = {r[0]: r for r in csv.reader(open(ROOT / "mods/magic-ballistic-weapons/data/objects/compbas.csv", encoding="latin1")) if r and r[0].isdigit()}
    for ident in ("195", "231"):
        assert rows[ident][1] == "Ammo" and rows[ident][2] == "Swarm LRM5 Rack Ammo", ident
    assert rows["123"][2] == "Swarm LRM5 Rack"
