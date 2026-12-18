"""py -3 -m tools.mc1_convert --mc1 A:/Games/MechCommander --scenario mis0101 --template <mc2 data root> --out <install>/data/missions"""

from __future__ import annotations

import argparse
import json
from pathlib import Path

from .campaign import campaign_stems
from .emit import convert_mission


def main() -> None:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--mc1", type=Path, required=True, help="MC1 install holding MISSION.FST and TERRAIN.FST")
    ap.add_argument("--scenario", help="e.g. mis0101")
    ap.add_argument("--campaign", choices=("dm",), help="convert a whole campaign: dm = Desperate Measures (xmechcmdr1.fit, stems mc1dm_<nn>)")
    ap.add_argument("--template", type=Path, default=Path("A:/Games/mc2-srcdata"),  # drive-path: ok operator CLI on the PC; --template overrides
                    help="stock MC2 data root with missions/mc2_01.pak (never v0.4)")
    ap.add_argument("--out", type=Path, required=True, help="the target install's data/missions")
    ap.add_argument("--install", type=Path, help="target MC2 install for the stand-in content gate (default: two levels above --out)")
    ap.add_argument("--no-content-check", action="store_true", help="skip the stand-in content gate (scratch output only)")
    ap.add_argument("--terrain-look", choices=("tinted", "plain", "template"), default="tinted",
                    help="tinted: Poly Haven colormap macro-tinted to the MC1 overview; plain: untinted; template: stock terrain")
    ap.add_argument("--control-map", action="store_true", help="also write <stem>.beauty/control_map.png (A/B, MC2_TERRAIN_CONTROLMAP)")
    args = ap.parse_args()
    look = {"terrain_look": args.terrain_look, "control_map": args.control_map}
    install = None if args.no_content_check else (args.install or args.out.resolve().parent.parent)
    if args.campaign:
        results = []
        for stem, scenario in campaign_stems(args.mc1, args.campaign):
            try:
                results.append(convert_mission(args.mc1, scenario, args.template, args.out, stem=stem, install_root=install, **look))
            except Exception as exc:   # one bad mission must not hide the others
                results.append({"stem": stem, "scenario": scenario, "error": f"{type(exc).__name__}: {exc}"})
        print(json.dumps(results, indent=1))
        return
    if not args.scenario:
        ap.error("--scenario or --campaign is required")
    print(json.dumps(convert_mission(args.mc1, args.scenario, args.template, args.out, install_root=install, **look), indent=1))


if __name__ == "__main__":
    main()
