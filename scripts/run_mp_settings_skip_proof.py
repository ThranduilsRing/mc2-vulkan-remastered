#!/usr/bin/env python3
"""Two-player match proof: an intro skip and differing player settings must not end the match (lane 218).

Runs the headless mc2_01 pair of run_mp_loopback_proof.py (imported, not edited) in two cells:
  skip      peer 0 asks to skip the intro while it runs (the test-only `skip` orders.txt row calls the same
            net::requestMovieSkip() as the ESC key); both peers must see it on one agreed step.
  settings  the peers' own options.cfg hold other Difficulty / UnlimitedAmmo values; the host's values run the match.
Both cells must reach --ticks equal steps with 0 checksum differences, and every options.cfg (the install's and each
peer's) must be byte-identical before and after.
"""
from __future__ import annotations
import argparse
import hashlib
import json
import re
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import run_mp_loopback_proof as base  # noqa: E402

SKIP_TICK = 40
# (host, client) options.cfg values per cell; None keeps the install's file as it is.
CELLS = {
    "skip": ((None, None), (None, None)),
    "settings": ((2, False), (0, True)),
}


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def with_settings(text: str, difficulty: int, ammo: bool) -> str:
    text = re.sub(r"(?im)^(l\s+Difficulty\s*=\s*).*$", lambda m: f"{m.group(1)}{difficulty}", text)
    return re.sub(r"(?im)^(b\s+UnlimitedAmmo\s*=\s*).*$", lambda m: f"{m.group(1)}{'TRUE' if ammo else 'FALSE'}", text)


def run_cell(name: str, install: Path, out: Path, ticks: int, port: int, timeout: int, template: Path | None = None) -> dict:
    values = CELLS[name]
    template = template or install / "options.cfg"   # a fresh install has none: it is written at first start
    originals = {install / "options.cfg": sha(install / "options.cfg")} if (install / "options.cfg").exists() else {}
    written: dict[str, Path] = {}
    real_fixture, real_start = base.fixture_orders, base.peer_start

    def fixture(slot, *args, **kw):
        rows = real_fixture(slot, *args, **kw)
        if name == "skip" and slot == 0:
            # the rows must stay in tick order: the skip goes after every row at or before its tick
            at = next((i for i, row in enumerate(rows) if int(row.split()[0]) > SKIP_TICK and row.split()[2] != "delay"), len(rows))
            rows.insert(at, f"{SKIP_TICK} 0 skip")
        return rows

    def start(install_arg, directory, slot, *args, **kw):
        cfg = Path(directory) / "options.cfg"
        difficulty, ammo = values[slot]
        if difficulty is not None:
            cfg.write_text(with_settings(template.read_text(encoding="utf-8"), difficulty, ammo),
                           encoding="utf-8")
            written[str(slot)] = cfg
            originals[cfg] = sha(cfg)
        return real_start(install_arg, directory, slot, *args, **kw)

    base.fixture_orders, base.peer_start = fixture, start
    try:
        args = base.arguments(["--install", str(install), "--out", str(out), "--ticks", str(ticks),
                               "--port", str(port), "--timeout", str(timeout)])
        result = base.run_pair(args, out / name)
    finally:
        base.fixture_orders, base.peer_start = real_fixture, real_start
    after = {str(p): (sha(p) if p.exists() else None) for p in originals}
    result["options_cfg_unchanged"] = all(after[str(p)] == h for p, h in originals.items())
    traces = {peer: (out / name / peer / "session.trace").read_text(encoding="utf-8") for peer in ("host", "client")}
    result["settings_rows"] = {peer: [l for l in t.splitlines() if l.startswith("SETTINGS")] for peer, t in traces.items()}
    result["skip_rows"] = {peer: [l for l in t.splitlines() if l.startswith("SKIP")] for peer, t in traces.items()}
    if name == "skip":
        steps = {tuple(l for l in rows if l.startswith("SKIP ")) for rows in result["skip_rows"].values()}
        result["skip_agreed_same_step"] = (len(steps) == 1 and all(
            len([l for l in rows if l.startswith("SKIP ")]) == 1 for rows in result["skip_rows"].values()))
    if name == "settings":
        rows = list(result["settings_rows"].values())
        result["settings_are_hosts"] = rows[0] == rows[1] and "difficulty=2 unlimited_ammo=0" in (rows[0][0] if rows[0] else "")
    ok = result.get("result") == "PASS" and result["options_cfg_unchanged"]
    ok = ok and result.get("skip_agreed_same_step", True) and result.get("settings_are_hosts", True)
    result["result"] = "PASS" if ok else "FAIL"
    return result


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("--install", required=True, type=Path)
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--cell", choices=sorted(CELLS), action="append", help="default: every cell")
    ap.add_argument("--options-template", type=Path, help="options.cfg to copy the two settings into (default: the install's)")
    ap.add_argument("--ticks", type=int, default=9000)
    ap.add_argument("--port", type=int, default=23660)
    ap.add_argument("--timeout", type=int, default=1200)
    args = ap.parse_args()
    args.out.mkdir(parents=True, exist_ok=True)
    runs = {}
    for index, name in enumerate(args.cell or sorted(CELLS)):
        try:
            runs[name] = run_cell(name, args.install, args.out, args.ticks, args.port + 10 * index, args.timeout, args.options_template)
        except (ValueError, OSError) as error:
            runs[name] = {"result": "FAIL", "error": str(error)}
    result = {"result": "PASS" if all(r["result"] == "PASS" for r in runs.values()) else "FAIL", "runs": runs}
    (args.out / "result.json").write_text(json.dumps(result, indent=2), encoding="utf-8")
    print(json.dumps(result, indent=2))
    return 0 if result["result"] == "PASS" else 1


if __name__ == "__main__":
    raise SystemExit(main())
