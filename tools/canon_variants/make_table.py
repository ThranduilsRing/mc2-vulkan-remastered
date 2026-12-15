"""Build the canon variant table (code/canon_variants.h format) from an owner-local JSON snapshot.

Input: a JSON list of {"stem": str, "label": str, "bv": int} given by path (never committed; the real
snapshot is owner-local). Output: the sorted table with computed counts, which code/canon_variants.cpp
reads strictly. Usage: py -3 tools/canon_variants/make_table.py SNAPSHOT.json OUT.txt
"""
from __future__ import annotations

import json
import re
import sys
from pathlib import Path

STEM_RE = re.compile(r"^[a-z0-9_]+$")


def normalize_key(label: str) -> str:
    """Same rule as mc2canon::normalizeVariantKey: lower-case, keep [a-z0-9]."""
    return re.sub(r"[^a-z0-9]", "", label.lower())


def build_table(rows) -> str:
    if not isinstance(rows, list):
        raise ValueError("input must be a JSON list")
    clean = []
    seen = set()
    for i, row in enumerate(rows):
        if not isinstance(row, dict) or set(row) != {"stem", "label", "bv"}:
            raise ValueError(f"row {i}: need exactly stem, label, bv")
        stem, label, bv = row["stem"], row["label"], row["bv"]
        if not isinstance(stem, str) or not STEM_RE.match(stem):
            raise ValueError(f"row {i}: bad stem {stem!r}")
        if not isinstance(label, str) or not label or label != label.strip():
            raise ValueError(f"row {i}: bad label {label!r}")
        if '"' in label or "|" in label or "\n" in label or "\r" in label:
            raise ValueError(f"row {i}: label has a quote, bar or newline: {label!r}")
        key = normalize_key(label)
        if not key:
            raise ValueError(f"row {i}: label {label!r} normalizes to nothing")
        if isinstance(bv, bool) or not isinstance(bv, int) or bv < -1:
            raise ValueError(f"row {i}: bv must be an integer >= -1, got {bv!r}")
        if (stem, key) in seen:
            raise ValueError(f"row {i}: duplicate (stem, normalized label) {(stem, key)!r}")
        seen.add((stem, key))
        clean.append((stem, key, label, bv))
    clean.sort(key=lambda r: (r[0], r[1]))
    lines = ["CanonVariants 1", f"Count {len(clean)}"]
    lines += [f"{stem}|{label}|{bv}" for stem, _key, label, bv in clean]
    return "\n".join(lines) + "\n"


def main(argv) -> int:
    if len(argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    try:
        text = build_table(json.loads(Path(argv[1]).read_text(encoding="utf-8")))
    except (OSError, ValueError) as exc:
        print(f"make_table: {exc}", file=sys.stderr)
        return 1
    Path(argv[2]).write_text(text, encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
