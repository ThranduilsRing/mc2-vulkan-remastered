#!/usr/bin/env python3
"""compare.py -- the equivalence table: per-toggle GPU-ms delta (toggle minus base) of the toy against the game, per pose.

    py -3 tools/toy_scene/compare.py game.json toy.json [--tol 15] [--optional VKIsl.Water]

Both inputs are measure.py JSON (toggle runs, or --ab output compared on its terrain delta). The delta is taken on two numbers: the pass that owns the toggle (terrain.patches, shadow, post, water, ...) and the
frame total (GPU span). A toggle MATCHES when the toy delta is within --tol percent of the game delta (or within 0.05 ms of it for tiny deltas).

STRICT (PERF-17.1): anything that cannot be compared FAILS (exit 1); nothing is skipped. A pose, toggle or scope present on one side only, or a scope
absent from either side, prints a MISSING row. --optional SCOPE lets a scope be absent from BOTH sides (a pose that draws none of it); absent from
only one side still fails. A run in which nothing was compared fails too.
"""
import argparse
import json
import sys

# The compared scopes: terrain, shadow resolve, post AA, the water pass and the frame total. VKIsl.Water is measure.py's HEADLINE water scope
# (GameOS/gameos/vulkan_water_island_run.cpp MC2_VK_GPU_SCOPE "VKIsl.Water"); PERF-17.1 needs it in the equivalence table.
SCOPES = ("VKIsl.Terrain.Patches", "VKIsl.Post.ShadowResolve", "VKIsl.AA.SMAA1x", "VKIsl.Water", "total")


def med(res, scope):
    if scope == "total":
        g = (res.get("groups") or {}).get("total")
        return g["median"] if g else None
    s = (res.get("scopes") or {}).get(scope)
    return s["median"] if s else None


def compare(g, t, tol=15.0, abs_tol=0.05, scopes=SCOPES, optional=()):
    """Compare two measure.py JSON documents. Returns (rows, bad): rows are printable dicts, bad counts failures."""
    rows, bad, compared = [], 0, 0
    for pose, gp in g["poses"].items():
        tp = t["poses"].get(pose)
        if not tp:
            rows.append(dict(pose=pose, toggle="-", scope="-", verdict="MISSING pose in toy"))
            bad += 1
            continue
        if "base" not in gp or "base" not in tp:
            rows.append(dict(pose=pose, toggle="base", scope="-", verdict="MISSING base run in " + ("game" if "base" not in gp else "toy")))
            bad += 1
            continue
        for tog in gp:
            if tog == "base":
                continue
            if tog not in tp:
                rows.append(dict(pose=pose, toggle=tog, scope="-", verdict="MISSING toggle in toy"))
                bad += 1
                continue
            for sc in scopes:
                vals = {"game base": med(gp["base"], sc), "game toggle": med(gp[tog], sc), "toy base": med(tp["base"], sc), "toy toggle": med(tp[tog], sc)}
                absent = [k for k, v in vals.items() if v is None]
                if absent:
                    if len(absent) == 4 and sc in optional:
                        continue
                    sides = sorted({k.split()[0] for k in absent})
                    rows.append(dict(pose=pose, toggle=tog, scope=sc, verdict="MISSING scope in " + "+".join(sides)))
                    bad += 1
                    continue
                gb, gt, tb, tt = vals["game base"], vals["game toggle"], vals["toy base"], vals["toy toggle"]
                gd, td = gt - gb, tt - tb
                compared += 1
                if abs(gd) < 0.02 and abs(td) < 0.02:
                    continue
                ratio = td / gd if abs(gd) > 1e-6 else float("nan")
                ok = abs(td - gd) <= max(abs(gd) * tol / 100.0, abs_tol)
                bad += not ok
                rows.append(dict(pose=pose, toggle=tog, scope=sc, gb=gb, gd=gd, tb=tb, td=td, ratio=ratio, verdict="match" if ok else "MISMATCH"))
    if not compared:
        rows.append(dict(pose="-", toggle="-", scope="-", verdict="NOTHING COMPARED (no pose/toggle/scope had all four values)"))
        bad += 1
    return rows, bad


def compare_ab(g, t, tol=15.0, abs_tol=0.05):
    """Compare two measure.py --ab documents (per pose: A, B, delta_ms, significant, terrain_A_ms). Fails closed: a pose, a pair name or a
    delta missing on either side, or a pair that differs between the sides, is a MISSING/MISMATCH row; a game delta inside its own noise cannot certify."""
    rows, bad = [], 0
    for pose, gp in g["poses"].items():
        tp = t["poses"].get(pose)
        if not tp:
            rows.append(dict(pose=pose, toggle="-", scope="-", verdict="MISSING pose in toy"))
            bad += 1
            continue
        absent = [side for side, p in (("game", gp), ("toy", tp)) if not isinstance(p.get("delta_ms"), (int, float))]
        if absent:
            rows.append(dict(pose=pose, toggle="-", scope="-", verdict="MISSING delta_ms in " + "+".join(absent)))
            bad += 1
            continue
        if (gp.get("A"), gp.get("B")) != (tp.get("A"), tp.get("B")):
            rows.append(dict(pose=pose, toggle="-", scope="-", verdict=f"MISMATCH pair game={gp.get('A')}/{gp.get('B')} toy={tp.get('A')}/{tp.get('B')}"))
            bad += 1
            continue
        if not gp.get("significant"):
            rows.append(dict(pose=pose, toggle=str(gp["B"]), scope="terrain", verdict="NO GAME SIGNAL (game delta within its noise)"))
            bad += 1
            continue
        gd, td = gp["delta_ms"], tp["delta_ms"]
        ok = abs(td - gd) <= max(abs(gd) * tol / 100.0, abs_tol)
        bad += not ok
        rows.append(dict(pose=pose, toggle=str(gp["B"]), scope="terrain", gb=gp["terrain_A_ms"], gd=gd, tb=tp["terrain_A_ms"], td=td,
                         ratio=td / gd if abs(gd) > 1e-6 else float("nan"), verdict="match" if ok else "MISMATCH"))
    if not rows:
        rows.append(dict(pose="-", toggle="-", scope="-", verdict="NOTHING COMPARED"))
        bad += 1
    return rows, bad


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("game")
    ap.add_argument("toy")
    ap.add_argument("--tol", type=float, default=15.0)
    ap.add_argument("--abs", type=float, default=0.05, help="ms: deltas this close count as a match whatever the percentage")
    ap.add_argument("--optional", action="append", default=[], metavar="SCOPE",
                    help="a scope that may be absent from BOTH sides (the pose draws none of it); absent from one side still fails")
    a = ap.parse_args()
    with open(a.game) as f:
        g = json.load(f)
    with open(a.toy) as f:
        t = json.load(f)
    ab = any("delta_ms" in p for p in list(g["poses"].values()) + list(t["poses"].values()))   # measure.py --ab output
    rows, bad = compare_ab(g, t, a.tol, a.abs) if ab else compare(g, t, a.tol, a.abs, optional=a.optional)
    print(f"{'pose':<11}{'toggle':<14}{'scope':<26}{'game base':>10}{'game d':>9}{'toy base':>10}{'toy d':>9}{'toy/game':>9}  verdict")
    for r in rows:
        if "gb" in r:
            print(f"{r['pose']:<11}{r['toggle']:<14}{r['scope']:<26}{r['gb']:>10.3f}{r['gd']:>+9.3f}{r['tb']:>10.3f}{r['td']:>+9.3f}{r['ratio']:>9.2f}  {r['verdict']}")
        else:
            print(f"{r['pose']:<11}{r['toggle']:<14}{r['scope']:<26}{'':>47}  {r['verdict']}")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
