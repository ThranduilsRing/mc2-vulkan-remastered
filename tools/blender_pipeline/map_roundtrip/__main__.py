"""Headless map authoring: python -m tools.blender_pipeline.map_roundtrip."""

import argparse
from pathlib import Path

from .contract import export_from_mc2, import_to_mc2


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    export = commands.add_parser("export", help="export an editable mission scene")
    export.add_argument("install", type=Path)
    export.add_argument("mission")
    export.add_argument("blend", type=Path)
    ingest = commands.add_parser("import", help="build a mod package from a saved scene")
    ingest.add_argument("install", type=Path)
    ingest.add_argument("blend", type=Path)
    ingest.add_argument("package", type=Path)
    args = parser.parse_args(argv)
    try:
        if args.command == "export":
            export_from_mc2(args.install, args.mission, args.blend)
        else:
            import_to_mc2(args.install, args.blend, args.package)
    except (ValueError, NotImplementedError) as exc:
        parser.exit(1, f"{exc}\n")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
