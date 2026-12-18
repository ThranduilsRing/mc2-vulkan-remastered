"""py -3 -m tools.mc1_convert --mc1 A:/Games/MechCommander --scenario mis0101 --template <mc2 data root> --out <install>/data/missions"""

from __future__ import annotations

import argparse
import json
from pathlib import Path

from .emit import convert_mission


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--mc1", type=Path, required=True, help="MC1 install holding MISSION.FST and TERRAIN.FST")
    ap.add_argument("--scenario", help="e.g. mis0101")
    ap.add_argument("--campaign", choices=("base", "dm", "all"), help="convert a whole campaign and write its MC2 campaign file: base = MC1 (mc1_<nnnn> + extra mis0506), dm = Desperate Measures (stems mc1dm_<nn>), all = both")
    ap.add_argument("--template", type=Path, default=Path("A:/Games/mc2-srcdata"),  # drive-path: ok operator CLI on the PC; --template overrides
                    help="stock MC2 data root with missions/mc2_01.pak (never v0.4)")
    ap.add_argument("--out", type=Path, required=True, help="the target install's data/missions")
    ap.add_argument("--install", type=Path, help="target MC2 install for the stand-in content gate (default: two levels above --out)")
    ap.add_argument("--no-content-check", action="store_true", help="skip the stand-in content gate (scratch output only)")
    args = ap.parse_args()
    install = None if args.no_content_check else (args.install or args.out.resolve().parent.parent)
    if args.campaign:
        from .campaign_emit import convert_campaign
        keys = ["base", "dm"] if args.campaign == "all" else [args.campaign]
        print(json.dumps(convert_campaign(args.mc1, keys, args.template, args.out, install), indent=1))
        return
    if not args.scenario:
        ap.error("--scenario or --campaign is required")
    print(json.dumps(convert_mission(args.mc1, args.scenario, args.template, args.out, install_root=install), indent=1))


if __name__ == "__main__":
    main()
