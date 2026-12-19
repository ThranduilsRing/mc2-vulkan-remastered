#!/usr/bin/env python3
"""toy_cost.py -- the toy-cost report (PERF-17.1): toy vs game GPU ms per pass on the toy-cost bookmark set.

    py -3 tools/toy_scene/toy_cost.py game.json toy.json [--tol 15] [--abs 0.05] [--md report.md] [--json report.json]
    py -3 tools/toy_scene/toy_cost.py --commands [--install F:/mc2-installs/<lane>] [--gpu xtx]   # print the two measure.py runs

WHAT: reads two measure.py toggle documents (same poses, same toggles; one --target game, one toy) and writes one table per pass:
  * cost rows (GATED): the pass's cost is the GPU ms its own toggle removes (toggle minus base) in the pass group measure.py sums
    (groups "shadow", "post", "water", "terrain"); the toy's cost must be within --tol percent of the game's (or within --abs ms).
    shadows: shadows_off on the "shadow" group and the terrain pass; post: post_off on the "post" group; water: water_refl_off on "water".
  * base rows (INFO): the absolute per-pass medians of the base runs, side by side, with toy/game. The toy draws a bare patch, so the
    absolute ms are not expected to match (docs/toy-scene-perf.md "Calibration"); they are printed so a drift is visible.
WHY: compare.py answers "does this one toggle move the toy like the game"; the roadmap's done test (PERF-17.1) is per PASS:
"toy vs game GPU ms within 15% for shadows, post and water passes on the toy-cost bookmark set". This is that verdict in one table.
STRICT like compare.py: a pass whose toggle, pose or group is missing on either side is MISSING and fails (exit 1); a pass with no
signal on both sides (|cost| < 0.02 ms) is NO SIGNAL and fails too, because a pass that costs nothing cannot certify the toy.
--optional PASS lets a pass be absent from BOTH sides at a pose (a pose that draws no water); absent from one side still fails.
"""
from __future__ import annotations

import argparse
import json
import sys
from pathlib import Path

# The bookmark set: low oblique (12 deg), close (25 deg), mid (40 deg) inland, plus the shoreline low pose for water.
# NOT a top-down game: every pose is 12-40 deg. Names are measure.py POSES.
BOOKMARKS = ("inland_low", "close", "inland_mid", "shore_low")
# pass -> (toggle that removes it, the measure.py groups whose delta is that pass's cost)
PASSES = {
    "shadows": ("shadows_off", ("shadow", "terrain")),
    "post": ("post_off", ("post",)),
    "water": ("water_refl_off", ("water",)),
}
TOGGLES = tuple(sorted({t for t, _ in PASSES.values()}))
INFO_GROUPS = ("terrain", "shadow", "post", "water", "props", "mech", "total")
NO_SIGNAL_MS = 0.02


def group_ms(run: dict | None, group: str) -> float | None:
    g = ((run or {}).get("groups") or {}).get(group)
    return g["median"] if g else None


def input_problems(game: dict, toy: dict) -> list[str]:
    """Identity of the two documents: the first must be a game measurement, the second a toy one, on the same GPU at the same size.
    The same file passed twice, or a game run on a different card, would otherwise certify parity without a toy measurement."""
    out = []
    if game.get("target") != "game":
        out.append(f"first input must be a --target game measurement (target={game.get('target')!r})")
    if toy.get("target") != "toy":
        out.append(f"second input must be a --target toy measurement (target={toy.get('target')!r})")
    for key in ("gpu", "res"):
        g, t = game.get(key), toy.get(key)
        if g is None or t is None or g != t:
            out.append(f"{key} mismatch: game={g!r} toy={t!r}")
    return out


def coverage(game: dict, toy: dict, poses=None) -> tuple[list[str], list[str]]:
    """(poses compared, bookmark poses NOT covered). Default = every bookmark plus any extra pose either document has."""
    extra = sorted((set(game.get("poses", {})) | set(toy.get("poses", {}))) - set(BOOKMARKS))
    names = list(poses) if poses else list(BOOKMARKS) + extra
    return names, [b for b in BOOKMARKS if b not in names]


def cost_rows(game: dict, toy: dict, tol: float = 15.0, abs_tol: float = 0.05, optional: tuple = (), poses=None):
    """Per pose x pass x group: game cost, toy cost, ratio, verdict. Returns (rows, bad).
    Default (no explicit poses) = the whole BOOKMARKS set: a bookmark absent from either document fails every pass at that pose."""
    rows, bad = [], 0
    for pose in coverage(game, toy, poses)[0]:
        gp, tp = game.get("poses", {}).get(pose), toy.get("poses", {}).get(pose)
        if gp is None or tp is None:
            sides = "+".join(n for n, v in (("game", gp), ("toy", tp)) if v is None)
            for pname in PASSES:
                rows.append(dict(pose=pose, pass_=pname, group="-", verdict=f"MISSING pose in {sides}"))
                bad += 1
            continue
        for pname, (toggle, groups) in PASSES.items():
            for grp in groups:
                vals = {"gb": group_ms(gp.get("base"), grp), "gt": group_ms(gp.get(toggle), grp),
                        "tb": group_ms(tp.get("base"), grp), "tt": group_ms(tp.get(toggle), grp)}
                absent = [k for k, v in vals.items() if v is None]
                if absent:
                    if len(absent) == 4 and pname in optional:
                        continue
                    sides = sorted({"game" if k[0] == "g" else "toy" for k in absent})
                    rows.append(dict(pose=pose, pass_=pname, group=grp, verdict=f"MISSING {toggle}/{grp} in " + "+".join(sides)))
                    bad += 1
                    continue
                gd, td = vals["gt"] - vals["gb"], vals["tt"] - vals["tb"]
                if abs(gd) < NO_SIGNAL_MS and abs(td) < NO_SIGNAL_MS:
                    rows.append(dict(pose=pose, pass_=pname, group=grp, gb=vals["gb"], gd=gd, tb=vals["tb"], td=td,
                                     ratio=float("nan"), verdict="NO SIGNAL"))
                    bad += 1
                    continue
                ok = abs(td - gd) <= max(abs(gd) * tol / 100.0, abs_tol)
                bad += not ok
                rows.append(dict(pose=pose, pass_=pname, group=grp, gb=vals["gb"], gd=gd, tb=vals["tb"], td=td,
                                 ratio=td / gd if abs(gd) > 1e-6 else float("nan"), verdict="match" if ok else "MISMATCH"))
    if not rows:
        rows.append(dict(pose="-", pass_="-", group="-", verdict="NOTHING COMPARED"))
        bad += 1
    return rows, bad


def base_rows(game: dict, toy: dict, poses=None):
    """INFO only: absolute base-run medians per group, per pose."""
    out = []
    for pose in poses or list(game.get("poses", {})):
        gb = (game.get("poses", {}).get(pose) or {}).get("base")
        tb = (toy.get("poses", {}).get(pose) or {}).get("base")
        for grp in INFO_GROUPS:
            g, t = group_ms(gb, grp), group_ms(tb, grp)
            if g is None and t is None:
                continue
            out.append(dict(pose=pose, group=grp, game=g, toy=t, ratio=(t / g) if (g and t is not None) else None))
    return out


def per_pass_verdict(rows) -> dict:
    """pass -> PASS/FAIL over every pose and group (any non-match row fails the pass)."""
    out = {}
    for r in rows:
        p = r["pass_"]
        if p == "-":
            continue
        out[p] = out.get(p, True) and r["verdict"] == "match"
    # a pass skipped at every pose (--optional everywhere) was never compared: it cannot pass the done test
    return {p: ("PASS" if out[p] else "FAIL") if p in out else "NOT COMPARED" for p in PASSES}


def fmt(v, spec):
    return "-" if v is None or v != v else format(v, spec)


def markdown(game: dict, toy: dict, rows, info, verdicts, tol: float, notes=()) -> str:
    head = (f"# Toy cost report (PERF-17.1)\n\ngame: target={game.get('target')} gpu={game.get('gpu')} res={game.get('res')}; "
            f"toy: target={toy.get('target')} gpu={toy.get('gpu')} res={toy.get('res')}; tolerance {tol:g}%\n\n")
    head += "".join(f"**{n}**\n\n" for n in notes)
    lines = [head, "## Pass cost (GATED: toggle minus base, ms)\n", "| pose | pass | group | game base | game cost | toy base | toy cost | toy/game | verdict |",
             "| --- | --- | --- | --- | --- | --- | --- | --- | --- |"]
    for r in rows:
        lines.append(f"| {r['pose']} | {r['pass_']} | {r['group']} | {fmt(r.get('gb'), '.3f')} | {fmt(r.get('gd'), '+.3f')} | "
                     f"{fmt(r.get('tb'), '.3f')} | {fmt(r.get('td'), '+.3f')} | {fmt(r.get('ratio'), '.2f')} | {r['verdict']} |")
    lines += ["", "## Verdict per pass", ""] + [f"- {p}: {v}" for p, v in sorted(verdicts.items())]
    lines += ["", "## Base runs (INFO: absolute ms, not gated)\n", "| pose | group | game | toy | toy/game |", "| --- | --- | --- | --- | --- |"]
    for r in info:
        lines.append(f"| {r['pose']} | {r['group']} | {fmt(r['game'], '.3f')} | {fmt(r['toy'], '.3f')} | {fmt(r['ratio'], '.2f')} |")
    return "\n".join(lines) + "\n"


def commands(install: str, gpu: str) -> list[str]:
    poses = ",".join(BOOKMARKS)
    toggles = " ".join(f"--toggle {t}" for t in TOGGLES)
    # A 65-vertex patch around the coast extends beyond the stock mission grid.
    return [f'py -3 tools/toy_scene/measure.py --cwd "{install}" --gpu {gpu} --patch-side 49 --toy-pixel-scale 1.6 --poses {poses} {toggles} --out toy.json',
            f'py -3 tools/toy_scene/measure.py --target game --install "{install}" --gpu {gpu} --poses {poses} {toggles} --out game.json',
            "py -3 tools/toy_scene/toy_cost.py game.json toy.json --optional water --md toy_cost.md --json toy_cost.json"]


def main(argv=None) -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("game", nargs="?")
    ap.add_argument("toy", nargs="?")
    ap.add_argument("--tol", type=float, default=15.0)
    ap.add_argument("--abs", type=float, default=0.05, help="ms: costs this close match whatever the percentage")
    ap.add_argument("--optional", action="append", default=[], choices=sorted(PASSES), help="a pass that may be absent from BOTH sides")
    ap.add_argument("--poses", default="", help="comma list; default = every pose in the game document")
    ap.add_argument("--md", type=Path)
    ap.add_argument("--json", type=Path)
    ap.add_argument("--commands", action="store_true", help="print the measure.py runs for the bookmark set and exit")
    ap.add_argument("--install", default="<install-dir>", help="install root the printed measure.py commands use")
    ap.add_argument("--gpu", default="xtx")
    a = ap.parse_args(argv)
    if a.commands:
        print("\n".join(commands(a.install, a.gpu)))
        return 0
    if not a.game or not a.toy:
        ap.error("game.json and toy.json are required (or --commands)")
    game, toy = (json.loads(Path(p).read_text()) for p in (a.game, a.toy))
    poses = [p for p in a.poses.split(",") if p] or None
    rows, bad = cost_rows(game, toy, a.tol, a.abs, tuple(a.optional), poses)
    info = base_rows(game, toy, poses)
    verdicts = per_pass_verdict(rows)
    bad += sum(v == "NOT COMPARED" for v in verdicts.values())
    notes = [f"INPUT INVALID: {p}" for p in input_problems(game, toy)]
    bad += len(notes)
    uncovered = coverage(game, toy, poses)[1]
    if uncovered:
        notes.append("LIMITED COVERAGE: bookmark poses not compared: " + ", ".join(uncovered) + " (the PERF-17.1 done test needs the full set)")
    md = markdown(game, toy, rows, info, verdicts, a.tol, notes)
    print(md)
    if a.md:
        a.md.write_text(md)
    if a.json:
        a.json.write_text(json.dumps({"rows": rows, "base": info, "verdict": verdicts, "bad": bad, "notes": notes, "uncovered": uncovered}, indent=1, default=str))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
