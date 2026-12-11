"""GAMEPLAY-04.2 trial driver (imported by pick_repro.py `trials`): 12 real-click trials, evidence per trial, verdict per trial."""
import json, re, time
from pathlib import Path
import pick_repro as pr

ENEMY = 706            # Urbanmech (BattleMech, team 1) from discover.json
OWN = (512, 513, 514)  # the player lance
VIEWS = [  # (label, rot, alt, pitch)
    ("near12_r0", 0, 500, 12), ("far25_r0", 0, 1400, 25),
    ("near12_r90", 90, 500, 12), ("far25_r90", 90, 1400, 25),
    ("near12_r180", 180, 500, 12), ("far25_r180", 180, 1400, 25),
    ("near12_r270", 270, 500, 12), ("far25_r270", 270, 1400, 25),
]


def latest_for(events, part, key):
    """last PICK event of a part id; candidates carry candidate=, rejects part_id="""
    last = None
    for e in events:
        d = e.get("data", {})
        if e.get("tag") != "PICK":
            continue
        if d.get(key) == part:
            last = d
    return last


ENEMIES = (709, 706, 713)   # the BattleMech enemies; the first one still alive and not disabled is used


def pick_enemy(g):
    global ENEMY
    for e in ENEMIES:
        b = g.cmd(f"unit {e}")[1]
        if b and "destroyed=0" in b[0] and "disabled=0" in b[0]:
            ENEMY = e
            return True
    return False


def stage(g, site, tag):
    x, y = site
    g.cmd("freeze_movers off")
    for i, pid in enumerate(OWN):
        g.cmd(f"teleport {pid} {x - 420 - 30 * i:.1f} {y + (i - 1) * 70:.1f}")
    g.cmd(f"teleport {ENEMY} {x:.1f} {y:.1f}")
    g.cmd("select lance")
    g.cmd("order hold_fire")   # the lance must not kill the target before the click (a downed mech is a different pick/order)
    g.wait_frames(15)
    g.cmd("freeze_movers on")   # hold every mover still while the camera settles (no fight, no drift)
    g.cmd(f"teleport {ENEMY} {x:.1f} {y:.1f}")   # re-seat the enemy under the occluder (it ran a few units in the 15 live frames)
    g.wait_frames(10)


def centre_on(g, site, rot, alt, pitch):
    """camera goal-seek is slow over long jumps: re-issue and wait until the enemy projects near screen centre and holds still"""
    ex, ey = site
    for _ in range(8):
        g.cmd(f"camera {ex:.1f} {ey:.1f} {rot} {alt} {pitch}")
        g.wait_frames(120)
        se = pr.settle_hover(g, ENEMY)
        if se and se[2] > 0 and abs(se[0] - 400) < 200 and 100 < se[1] < 450:
            return se
    return se


def one_trial(g, idx, kind, occluder, site, view, out):
    label, rot, alt, pitch = view
    rec = dict(idx=idx, kind=kind, view=label, occluder=occluder, site=site, verdict="INCONCLUSIVE", why="")
    if not pick_enemy(g):
        rec["why"] = "no live undisabled enemy mech left"
        return rec
    rec["enemy"] = ENEMY
    stage(g, site, label)
    se = centre_on(g, site, rot, alt, pitch)
    rec["enemy_screen"] = se
    if not se or se[2] <= 0 or not (0 < se[0] < 800 and 0 < se[1] < 520):
        rec["why"] = "enemy not on screen / projection unsettled"
        return rec
    pos = g.cmd(f"unit {ENEMY}")[1][0]
    m = re.search(r"pos=\(([-\d.]+),([-\d.]+)", pos)
    if not m or abs(float(m.group(1)) - site[0]) > 40 or abs(float(m.group(2)) - site[1]) > 40 or "disabled=0" not in pos:
        rec["why"] = "enemy not at the staged site or got disabled: " + pos.strip()
        return rec
    if occluder is not None:
        so = pr.settle_hover(g, occluder["id"])
        rec["occluder_screen"] = so
        if so:
            dpx = ((so[0] - se[0]) ** 2 + (so[1] - se[1]) ** 2) ** 0.5
            rec["overlap_px_800"] = round(dpx, 1)
        pr.settle_hover(g, ENEMY)   # leave the cursor at the enemy
    pre = g.cmd(f"unit {ENEMY}")[1]
    rec["enemy_pre"] = [l.strip() for l in pre][:2]
    # hover parks the cursor on the mech's ground point; click the middle of its pick rect (what a player does), found from the
    # enemy's own PICK reject events (rect_miss rows carry the rect)
    off0 = g.diag.stat().st_size
    g.wait_frames(6)
    ev0, _ = g.diag_events(off0)
    rect = None
    for e in ev0:
        d = e.get("data", {})
        if e.get("tag") == "PICK" and d.get("part_id") == ENEMY and "rect" in d:
            rect = d["rect"]
    cx, cy = (round((rect[0] + rect[2]) / 2), round((rect[1] + rect[3]) / 2)) if rect else (se[0], se[1] - 30)
    rec["rect"], rec["click"] = rect, [cx, cy]
    g.cmd(f"screenshot t{idx:02d}_{label}_{kind}")
    g.cmd("select lance")
    off = g.diag.stat().st_size
    g.cmd("freeze_movers off")
    g.script(f"click {cx} {cy}")
    g.wait_frames(45)
    g.cmd("mission_status")
    events, _ = g.diag_events(off)
    tgt = {}
    for pid in OWN:
        b = g.cmd(f"unit {pid}")[1]
        m = [re.search(r"target=(-?\d+) currentTarget=(-?\d+)", l) for l in b]
        m = [x for x in m if x]
        tgt[pid] = (int(m[0].group(1)), int(m[0].group(2))) if m else None
    rec["attack_targets"] = {str(k): v for k, v in tgt.items()}
    rec["post_enemy"] = [l.strip() for l in g.cmd(f"unit {ENEMY}")[1]][:1]
    wins = [e["data"] for e in events if e.get("tag") == "PICK" and "winner" in e.get("data", {})]
    cand = latest_for(events, ENEMY, "candidate")
    rej = latest_for(events, ENEMY, "part_id")
    rec["winner_events"] = wins[-3:]
    rec["enemy_candidate"] = cand
    rec["enemy_reject"] = rej
    rec["pick_events"] = len(events)
    hit = any(v and ENEMY in v for v in tgt.values())
    last_win = wins[-1] if wins else None
    if hit:
        rec["verdict"], rec["why"] = "PASS", "an own mech's attack target is the enemy after a real right-click"
    elif cand and not cand.get("blip"):
        rec["verdict"], rec["why"] = "REPRODUCED(H1)", "contactView.blip=0 -> gameplayPickEligible false (code/objmgr_pick.cpp:491-493)"
    elif rej and rej.get("reject") == "terrain_occluded":
        rec["verdict"], rec["why"] = "REPRODUCED(H2)", "terrain_occluded (pickMoverBeforeSurface, mclib/pick_occlusion.h:13)"
    elif last_win and last_win.get("winner") == ENEMY and last_win.get("eligible"):
        rec["verdict"], rec["why"] = "REPRODUCED(H3)", "pick won + eligible but no attack target (post-pick filters, missiongui_update.cpp:1203+)"
    elif last_win and last_win.get("winner") != ENEMY:
        rec["verdict"], rec["why"] = "REPRODUCED(other-winner)", f"winner={last_win.get('winner')} class={last_win.get('winner_class')} order={last_win.get('order')}"
    else:
        rec["why"] = "no click evidence for the enemy (rect_miss / no candidates): setup or click did not land"
    g.cmd("order stop")
    g.cmd("freeze_movers on")
    return rec


def run(g, a, out):
    pr.boot(g)
    g.cmd("skip_intro")
    g.wait_frames(60)
    _, b = g.cmd("list player"); pl = pr.parse_units(b)
    cx = sum(u["x"] for u in pl) / len(pl); cy = sum(u["y"] for u in pl) / len(pl)
    _, b = g.cmd(f"trees_near {cx:.1f} {cy:.1f} 1500"); trees = pr.parse_trees(b)
    _, b = g.cmd("list buildings")
    props = []
    for l in b:
        m = re.search(r"id=(\d+) type=(\S+) class=Building pos=\(([-\d.]+),([-\d.]+),", l)
        if m:
            x, y = float(m.group(3)), float(m.group(4))
            if ((x - cx) ** 2 + (y - cy) ** 2) ** 0.5 < 1500:
                props.append(dict(id=int(m.group(1)), type=m.group(2), x=x, y=y))
    props.sort(key=lambda p: (p["x"] - cx) ** 2 + (p["y"] - cy) ** 2)
    (out / "plan_inputs.json").write_text(json.dumps(dict(lance=(cx, cy), trees=trees[:20], props=props[:20]), indent=1))
    if not trees or len(props) < 1:
        print("no trees/props near the lance; INCONCLUSIVE")
        return 2
    recs = []
    i = 0
    for k, v in enumerate(VIEWS):   # 8 tree trials, cycling the available trees
        t = trees[k % min(len(trees), 2)]
        recs.append(retrying(g, i, "tree", t, (t["x"] + 6, t["y"] + 6), v, out)); i += 1
    for k in range(2):              # 2 prop trials
        p = props[k % len(props)]
        recs.append(retrying(g, i, "prop", p, (p["x"] + 10, p["y"] + 10), VIEWS[2 * k], out)); i += 1
    for k in range(2):              # 2 empty-ground controls: lance-centre offset away from any tree/prop
        spot = (cx + 150, cy + 150 + 120 * k)
        recs.append(retrying(g, i, "control", None, spot, VIEWS[2 * k], out)); i += 1
    acked = sum(1 for r in recs if r["verdict"] != "INCONCLUSIVE")
    (out / "trials.json").write_text(json.dumps(recs, indent=1))
    lines = [f"{r['idx']:02d} {r['kind']:7s} {r['view']:12s} {r['verdict']:24s} {r['why']}" for r in recs]
    lines.append(f"attributable trials: {acked}/{len(recs)}")
    (out / "summary.txt").write_text("\n".join(lines) + "\n")
    print("\n".join(lines))
    return 0


def retrying(g, idx, kind, occluder, site, view, out, attempts=3):
    """re-stage an INCONCLUSIVE trial (setup drift) up to `attempts` times; every attempt's why is kept in the record"""
    whys = []
    for n in range(attempts):
        rec = one_trial(g, idx, kind, occluder, site, view, out)
        rec["attempt"] = n + 1
        if rec["verdict"] != "INCONCLUSIVE":
            rec["earlier_inconclusive"] = whys
            return rec
        whys.append(rec["why"])
    rec["earlier_inconclusive"] = whys[:-1]
    return rec
