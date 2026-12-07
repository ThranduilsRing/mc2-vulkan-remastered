#!/usr/bin/env python3
"""Print a Markdown download table from a release's zip parts."""
import argparse
from pathlib import Path

from test_release_zip_install import archive_order


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--zip-dir", type=Path, required=True)
    args = parser.parse_args()
    parts = archive_order(args.zip_dir)
    if not parts:
        parser.error(f"no release zip parts in {args.zip_dir}")
    print("| Download | Size | Install |")
    print("| --- | ---: | --- |")
    total = 0
    for name, required, _ in parts:
        size = (args.zip_dir / name).stat().st_size
        total += size
        print(f"| {name} | {size / 1_000_000:.1f} MB | {'Required' if required else 'Optional'} |")
    print(f"\n{len(parts)} zips, about {total / 1_000_000_000:.1f} GB")


if __name__ == "__main__":
    main()
