"""The mc2x-compat recipe carries the .tgl shapes of the stock building inis that stock tgl.fst ships without geometry.

Without them the Metropolitan mission (MC2_ACTIVE_MOD=cveg) logged 12 `[CONTENT] kind=shape ... required shape missing` errors.
"""
import json
from pathlib import Path

RECIPE = Path(__file__).resolve().parents[2] / "tools" / "mc2x_import" / "mc2x_recipe.json"
SHAPES = ("aircraftbay armcommcenter armoredcarpro1 armoredcarpro2 armoredcarpro3 armoredcarpro4 armoredcarpro5 "
          "com_tower componentwarehoush myststone ncoclub pambulance").split()


def test_recipe_ships_the_missing_building_shapes():
    entries = json.loads(RECIPE.read_text(encoding="utf-8"))["mods"]["mc2x-compat"]
    targets = {e["t"] for e in entries if e["fst"] == "tgl.fst"}
    missing = [n for n in SHAPES if f"data/tgl/{n}.tgl" not in targets]
    assert not missing, missing
