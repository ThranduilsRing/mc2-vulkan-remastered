"""Offline walk audit for every imported mech (MW5 + BT2018 packs): clip presence, clip length, stride per cycle from the
foot bones against the engine's simulated speed, resulting playback cadence, loop continuity, and the render-only stride
gain the engine applies on top (mclib/mech_clip_state.h strideGain).

  py -3 tools/mech_import/walk_audit.py --mods <install>/mods [--out table.json] [--mech mw5_longbow] [--rank]

Read-only on the mods. The model mirrors mclib/mech_clip_state.h + assimp_importer.cpp: the sim moves a mech at the
gesture speed (ini EndVel * 5.01 world units/s), the clip phase follows measured foot travel (DistanceCurve), so the
cycle rate is  sim speed / stride-per-cycle.  A natural cadence for these giants is the stock Mad Cat's 1 cycle/s.
`*_cadence` is the stride-locked cycle rate before the gain, `*_cadence_gain` after it; `*_gain` is the stride gain
(1 = authored stride, capped by the legs' reach, estimated here from the bind-pose leg length).
"""
import argparse
import json
import math
import re
import statistics
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent.parent))
try:  # the modkit ships tools/mech_import but not tools/mw5_mechs; the audit itself needs the full repo
    from tools.mw5_mechs import parity  # noqa: E402
except ImportError:
    parity = None

WORLD_UNITS_PER_METER = 5.01          # mclib/terrain.cpp worldUnitsPerMeter (sim m/s -> world units/s)
WU_PER_METRE_SCALE = 4.20297144       # mclib/mech_import_scale.h
NEAREST_RATIO = 1.5                   # mc2clip::kNearestForwardRatio
TARGET_CADENCE_HZ = 1.4               # mc2clip::kTargetCadenceHz
MAX_GAIN = 2.5                        # mc2ground::kMaxStrideGain
REACH_FRACTION = 0.95                 # share of the leg's reach a stance foot may use with the gain applied
HOLD_LIMIT = 0.15                     # mc2clip::kHoldClipLimit
STOCK_CADENCE_HZ = 1.0                # stock Mad Cat walk: 30 frames at 30 fps
WALK, RUN, SPRINT = "atlas_moveCoreWalkFwd", "atlas_moveCoreRunFwd", "atlas_moveCoreSprintFwd"
TURN = ("atlas_moveCoreTurnLeftIdle", "atlas_moveCoreTurnRightIdle")


def heights(root):
    text = (root / "mclib" / "mech_import_scale.h").read_text()
    return {m.group(1): float(m.group(2)) for m in re.finditer(r'\{"(\w+)", ([\d.]+)f?, (?:true|false)', text)}


def gesture_speeds(ini):
    """{gesture index: EndVel} from a mech .ini."""
    out, cur = {}, None
    for line in ini.read_text(errors="replace").splitlines():
        m = re.match(r"\[Gestures(\d+)\]", line.strip())
        if m:
            cur = int(m.group(1))
        m = re.match(r"f?\s*EndVel\s*=\s*(-?[\d.]+)", line.strip())
        if m and cur is not None:
            out[cur] = float(m.group(1))
    return out


def strike(gain_speed, cycle_wu, max_gain, target=TARGET_CADENCE_HZ):
    """mc2clip::strideGain."""
    if not (gain_speed > 0 and cycle_wu > 0 and max_gain > 1.0 and target > 0):
        return 1.0
    return min(max(gain_speed / (target * cycle_wu), 1.0), max_gain)


def reach_gain(feet, planted_frames, axis, hips, legs):
    """Largest gain (steps of .05, up to MAX_GAIN) keeping every stance foot inside REACH_FRACTION of its leg."""
    best, gain = 1.0, 1.0
    while gain <= MAX_GAIN + 1e-4:
        for foot, hip, leg, frames in zip(feet, hips, legs, planted_frames):
            reach = REACH_FRACTION * leg
            for f in frames:
                for p in (foot[f], foot[min(f + 1, len(foot) - 1)]):   # a planted frame is the segment f -> f+1: both ends are stance samples
                    off = [p[i] - hip[i] for i in range(3)]
                    off[axis] *= gain
                    if sum(c * c for c in off) > reach * reach:
                        return best
        best = gain
        gain += 0.05
    return best


def curve_for(asset, clip, hips, legs):
    """Clip metrics in source units: duration s, travel per cycle, mean planted speed, loop seam ratio, hold share,
    forward axis, and the reach-limited maximum stride gain."""
    feet, dur = parity.foot_tracks(asset, clip)
    axis = 2 if any(n.get("name") == "mw5_forward" for n in asset.doc["nodes"]) else max(
        (0, 2), key=lambda c: sum(max(p[c] for p in f) - min(p[c] for p in f) for f in feet))
    direction = 1 if clip.endswith("Bwd") else -1
    bounds = [(min(p[axis] for p in f), max(p[axis] for p in f)) for f in feet]
    total, steps = 0.0, []
    stance = [[], []]
    for f in range(len(feet[0]) - 1):
        travel, planted = [], []
        for k, (foot, (lo, hi)) in enumerate(zip(feet, bounds)):
            p, q = foot[f][axis], foot[f + 1][axis]
            d = (q - p) * direction
            travel.append(max(0.0, d))
            if d > 0 and lo + .25 * (hi - lo) < (p + q) / 2 < lo + .75 * (hi - lo):
                planted.append(d)
                stance[k].append(f)
        step = sum(planted) / len(planted) if planted else max(travel)
        steps.append(step)
        total += step
    # loop seam: how far each foot jumps from the last sample to the first, in units of its mean per-frame sweep
    seam = 0.0
    for foot in feet:
        sweep = sum(abs(foot[i + 1][axis] - foot[i][axis]) for i in range(len(foot) - 1)) / max(1, len(foot) - 1)
        gap = math.dist(foot[-1], foot[0])
        seam = max(seam, gap / sweep if sweep > 1e-9 else 0.0)
    mean = total / max(1, len(steps))
    hold = sum(1 for s in steps if s < 0.05 * mean) / max(1, len(steps))
    max_gain = reach_gain(feet, stance, axis, hips, legs) if hips else 1.0
    return dur, total, (total / dur if dur > 0 else 0.0), seam, hold, axis, max_gain   # a one-key clip has no duration


def choose(gesture_clip, declared, speeds, holds=None):
    """mc2clip::nearestForwardClip, then the engine's hold-heavy clip fallback when `holds` is given."""
    def off(c):
        s = speeds.get(c, 0.0)
        return abs(math.log(declared / s)) if s > 1e-3 and declared > 1e-3 else 1e30
    pick, best = gesture_clip, min(off(gesture_clip), math.log(NEAREST_RATIO))
    for c in (WALK, RUN, SPRINT):
        d = off(c)
        if d < best - 1e-3:
            best, pick = d, c
    if holds and holds.get(pick, 0.0) >= HOLD_LIMIT:
        moving = [c for c in (WALK, RUN, SPRINT) if c in speeds and holds.get(c, 0.0) < HOLD_LIMIT and off(c) < 1e29]
        if moving:
            pick = min(moving, key=off)
    return pick


def leg_geometry(asset):
    """Bind-pose hip positions and leg lengths (thigh->calf->foot) for [left, right], or (None, None)."""
    try:
        worlds = asset.worlds()
        hips, legs = [], []
        for side in "LR":
            pos = [[worlds[f"j_{side}{b}"][i][3] for i in range(3)] for b in ("Thigh", "Calf", "Foot")]
            hips.append(pos[0])
            legs.append(math.dist(pos[0], pos[1]) + math.dist(pos[1], pos[2]))
        return hips, legs
    except (KeyError, ValueError):
        return None, None


def audit(glb, ini, hmap):
    asset = parity.Asset(glb)
    pkg = json.loads(Path(glb).with_suffix(".package.json").read_text())
    clips = {a["name"]: a for a in asset.doc.get("animations", [])}
    chassis = pkg.get("chassisId", "")
    key = chassis.split(":")[-1]
    height_wu = hmap.get(key, 0.0) * WU_PER_METRE_SCALE
    true_h = float(pkg.get("trueHeightM") or 0.0)
    if not true_h:                         # BT2018 packs: the importer scales on the bind-pose Y extent of the mesh
        ys = [v[1] for v in asset.vertices()]
        true_h = max(ys) - min(ys)
    scale = height_wu / true_h if height_wu and true_h else 0.0
    row = {"mech": chassis or Path(glb).stem, "scale": scale, "height_wu": height_wu,
           "has_walk": WALK in clips, "has_run": RUN in clips, "has_sprint": SPRINT in clips,
           "has_turn": all(t in clips for t in TURN), "has_bwd": "atlas_moveCoreWalkBwd" in clips,
           "has_idle": "atlas_moveCoreIdle" in clips}
    gs = gesture_speeds(ini) if ini and ini.exists() else {}
    row["sim_walk_wu"] = gs.get(4, 0.0) * WORLD_UNITS_PER_METER
    row["sim_run_wu"] = gs.get(7, 0.0) * WORLD_UNITS_PER_METER
    hips, legs = leg_geometry(asset)
    cur = {c: curve_for(asset, c, hips, legs) for c in (WALK, RUN, SPRINT) if c in clips}
    speeds = {c: v[2] * scale for c, v in cur.items()}
    holds = {c: v[4] for c, v in cur.items()}
    for tag, gclip, sim in (("walk", WALK, row["sim_walk_wu"]), ("run", RUN, row["sim_run_wu"])):
        for suffix, hold_aware in (("", False), ("_after", True)):
            pick = choose(gclip, sim, speeds, holds if hold_aware else None) if cur else gclip
            c = cur.get(pick)
            t = tag + suffix
            row[t + "_clip"] = pick.replace("atlas_moveCore", "").replace("Fwd", "")
            if not c:
                for k in ("_T", "_stride_h", "_rate", "_cadence", "_seam", "_hold", "_gain", "_cadence_gain"):
                    row[t + k] = 0.0
                continue
            dur, travel, _mean_speed, seam, hold, _axis, max_gain = c
            row[t + "_T"], row[t + "_seam"], row[t + "_hold"] = dur, seam, hold   # clip-intrinsic: a mech with no .ini or scale still reports them
            cycle_wu = travel * scale
            if scale <= 0 or sim <= 0 or dur <= 0 or cycle_wu <= 0:
                for k in ("_stride_h", "_rate", "_cadence", "_gain", "_cadence_gain"):
                    row[t + k] = 0.0
                continue
            gain = strike(sim, cycle_wu, max_gain)
            row[t + "_stride_h"] = cycle_wu / height_wu           # travel per authored cycle, in mech heights
            row[t + "_rate"] = sim / (travel / dur * scale)       # clip playback rate to hold the planted feet
            row[t + "_cadence"] = sim / cycle_wu                  # cycles per second, stride-locked
            row[t + "_gain"] = gain
            row[t + "_cadence_gain"] = sim / (cycle_wu * gain)    # cycles per second with the stride gain
    return row


def rank(rows, key="run_cadence", out=print):
    ok = [r for r in rows if "error" not in r]
    out("errors: %s" % [(r["mech"], r["error"]) for r in rows if "error" in r])
    out("missing walk/run/turn: %s" % [r["mech"] for r in ok if not (r["has_walk"] and r["has_run"] and r["has_turn"])])
    incomplete = [r for r in ok if r["walk_cadence"] <= 0 or r["run_cadence"] <= 0]   # no scale/.ini/clip: zero-filled, would drag every median down
    out("incomplete (excluded from the stats): %s" % [r["mech"] for r in incomplete])
    ok = [r for r in ok if r not in incomplete]
    out("high seam (>1 frame step): %s" % [(r["mech"], round(max(r["walk_seam"], r["run_seam"]), 2)) for r in ok
                                          if max(r["walk_seam"], r["run_seam"]) > 1.0])
    out("hold (no-travel steps): %s" % [(r["mech"], round(max(r["walk_hold"], r["run_hold"]), 2)) for r in ok
                                       if max(r["walk_hold"], r["run_hold"]) > 0.1])
    ok.sort(key=lambda r: -max(r["walk_" + key[4:]], r[key]))
    out("%-22s %-6s | %-6s %6s %6s %6s | %-6s %6s %6s %6s %6s" % (
        "mech", "pack", "wclip", "w_Hz", "w_gain", "w_Hz*", "rclip", "r_Hz", "r_gain", "r_Hz*", "r_strH"))
    for r in ok[:30]:
        out("%-22s %-6s | %-6s %6.2f %6.2f %6.2f | %-6s %6.2f %6.2f %6.2f %6.2f" % (
            r["mech"], r["pack"], r["walk_clip"], r["walk_cadence"], r["walk_gain"], r["walk_cadence_gain"],
            r["run_clip"], r["run_cadence"], r["run_gain"], r["run_cadence_gain"], r["run_stride_h"]))
    for pk in ("mw5", "bt2018"):
        s = [r for r in ok if r["pack"] == pk]
        if not s:
            continue
        out("%s %d median run Hz %.2f -> %.2f, max %.2f -> %.2f, run Hz>2: %d -> %d, median walk Hz %.2f -> %.2f" % (
            pk, len(s), statistics.median(r["run_cadence"] for r in s), statistics.median(r["run_cadence_gain"] for r in s),
            max(r["run_cadence"] for r in s), max(r["run_cadence_gain"] for r in s),
            sum(r["run_cadence"] > 2 for r in s), sum(r["run_cadence_gain"] > 2 for r in s),
            statistics.median(r["walk_cadence"] for r in s), statistics.median(r["walk_cadence_gain"] for r in s)))


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--mods", help="install mods dir holding mw5_mechs and bt2018_mechs")
    ap.add_argument("--out", help="write the table as JSON")
    ap.add_argument("--rank", action="store_true", help="print the ranked summary")
    ap.add_argument("--from-json", help="rank a table written earlier instead of auditing")
    ap.add_argument("--mech")
    ap.add_argument("--root", default=str(HERE.parent.parent))
    a = ap.parse_args()
    if a.from_json:
        rank(json.loads(Path(a.from_json).read_text()))
        return 0
    if not a.mods:
        ap.error("--mods is required")
    hmap = heights(Path(a.root))
    mods = Path(a.mods)
    rows = []
    for glb in sorted(mods.glob("mw5_mechs/data/tgl/*.glb")) + sorted(mods.glob("bt2018_mechs/data/tgl/bt2018/*.glb")):
        stem = glb.stem
        if a.mech and a.mech not in (stem, "mw5_" + stem, "bt2018_" + stem):
            continue
        ini = glb.parent / (stem + ".ini") if glb.parent.name == "tgl" else glb.parent.parent / ("bt2018_" + stem + ".ini")
        pack = "mw5" if "mw5_mechs" in str(glb) else "bt2018"
        try:
            r = audit(glb, ini, hmap)
            r["pack"] = pack
        except Exception as e:  # report, keep going
            r = {"mech": stem, "pack": pack, "error": repr(e)}
        rows.append(r)
    if a.out:
        Path(a.out).write_text(json.dumps(rows, indent=1))
    if a.rank or not a.out:
        rank(rows)
    return 0


if __name__ == "__main__":
    sys.exit(main())
