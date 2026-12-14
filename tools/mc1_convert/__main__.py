"""py -3 -m tools.mc1_convert --mc1 A:/Games/MechCommander --scenario mis0101 --template <mc2 data root> --out <install>/data/missions"""

from __future__ import annotations

import argparse
import json
from pathlib import Path

from .emit import convert_mission


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--mc1", type=Path, required=True, help="MC1 install holding MISSION.FST and TERRAIN.FST")
    ap.add_argument("--scenario", required=True, help="e.g. mis0101")
    ap.add_argument("--template", type=Path, default=Path("A:/Games/mc2-srcdata"),
                    help="stock MC2 data root with missions/mc2_01.pak (never v0.4)")
    ap.add_argument("--out", type=Path, required=True, help="the target install's data/missions")
    args = ap.parse_args()
    print(json.dumps(convert_mission(args.mc1, args.scenario, args.template, args.out), indent=1))


if __name__ == "__main__":
    main()
