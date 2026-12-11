#!/usr/bin/env python3
"""Per-mech capture manifest, pixel check and contact sheet for MC2_CAPTURE_FOCUS=mech:home|enemy|all walks.

  gen      --mission M --count N --out bookmarks.json [--pos x,y --empty-ground]
           N walk bookmarks (bookmark k frames the kth live mech); poses are placeholders, the engine
           moves each onto its mech. --empty-ground appends one extra bookmark at a fixed bare spot.
  capture  --exe EXE [--mission mc2_01 --mech-index 0 --out-dir D --size 3840x2160 --zooms 200,500 --azimuths 45,135 --pitch 15 --no-kill]
           ONE mech from several poses in one invocation: one run_visual_capture sweep per zoom (the engine's focus zoom
           overrides bookmark altitude, so each zoom is its own sweep), bookmarks generated here. Every panel is validated
           (image, size, Vulkan sidecar, focus found on the asked mech, one build sha, deterministic clock, pose within
           tolerance, mech pixels at the centre), then one full-frame-aspect sheet + receipt (capture_receipt.json) are
           written. Exit 0 only when every panel passed; silhouette completeness stays an eyeball check.
  check    <capture_dir> [--empty-ref PNG] [--sheet OUT.png] [--out captures.json]
           reads every sidecar *.json with a focus_walk object plus its PNG, runs the pixel check,
           writes the manifest list consumed by campaign_roster.py --captures.

Pixel check: edge energy (mean absolute luma gradient) of the centre square of the frame, where the
focused mech sits. A mech is a dense, high-detail object; bare ground is smooth. passed = energy
>= MIN_ENERGY and, when an empty-ground reference at the same zoom is given, >= REF_RATIO x its energy.
Hidden-mech proof: the same check on the empty-ground capture must FAIL (nothing drawn there).
"""
import json
import subprocess
import sys
from pathlib import Path

HERE = Path(__file__).resolve().parent

# Calibrated on live mc2_01 captures at MC2_CAPTURE_FOCUS_ZOOM=500: player mechs 3.8-4.4, enemy Urbanmechs 2.7-2.9 (viewed), bare ground 1.1-2.1.
MIN_ENERGY = 2.5
REF_RATIO = 1.5
CENTER_FRAC = 0.3


def edge_energy(img):
    """Mean absolute horizontal+vertical luma gradient of the centre square. img: PIL image."""
    g = img.convert("L")
    w, h = g.size
    s = max(8, int(min(w, h) * CENTER_FRAC))
    x0, y0 = (w - s) // 2, (h - s) // 2
    px = g.crop((x0, y0, x0 + s, y0 + s)).load()
    tot = n = 0
    for y in range(s - 1):
        for x in range(s - 1):
            v = px[x, y]
            tot += abs(px[x + 1, y] - v) + abs(px[x, y + 1] - v)
            n += 2
    return tot / n if n else 0.0


def pixel_check(img, ref_img=None):
    e = edge_energy(img)
    ok = e >= MIN_ENERGY
    if ok and ref_img is not None:
        ok = e >= REF_RATIO * max(edge_energy(ref_img), 0.01)
    return {"energy": round(e, 3), "passed": bool(ok)}


def gen_bookmarks(mission, count, empty_ground=False, empty_pos=(0.0, 0.0)):
    bms = [{"name": f"walk_{k:02d}", "pos": [0.0, 0.0, 0.0], "rot": 0.0, "proj": 22.0, "alt": 1200.0,
            "covers": ["mech_walk"]} for k in range(count)]
    if empty_ground:
        bms.append({"name": "empty_ground", "pos": [empty_pos[0], empty_pos[1], 0.0], "rot": 0.0,
                    "proj": 22.0, "alt": 1200.0, "covers": ["mech_walk_ref"]})
    return {"schema_v": 1, "mission": mission, "bookmarks": bms}


def collect(capture_dir, empty_ref=None):
    """Sidecars with focus_walk -> manifest rows (+ pixel check). Missing mech or PNG is 'failed'."""
    from PIL import Image
    d = Path(capture_dir)
    ref = Image.open(empty_ref) if empty_ref else None
    rows = []
    for js in sorted(d.rglob("*.json")):
        try:
            doc = json.loads(js.read_text(encoding="utf-8", errors="replace"))
        except ValueError:
            continue
        fw = doc.get("focus_walk") if isinstance(doc, dict) else None
        if not fw:
            continue
        png = js.with_suffix(".png")
        row = {"id": fw.get("id"), "name": fw.get("name"), "team": fw.get("team"),
               "index": fw.get("index"), "total": fw.get("total"), "png": str(png),
               "contact": fw.get("contact", "n/a")}
        if fw.get("id", -1) < 0 or not (doc.get("focus") or {}).get("found", True):
            continue   # surplus bookmark beyond the live mech count: not a mech, not a failure
        elif not png.exists():
            row.update(passed=False, energy=0.0, why="png missing")
        else:
            row.update(pixel_check(Image.open(png), ref), why="")
            if row["contact"] == "fogged":   # enemy hidden by the stock fog gate: the frame cannot show it
                row.update(passed=False, why="fogged")
        rows.append(row)
    return rows


def contact_sheet(rows, out, cols=4, thumb=240):
    from PIL import Image, ImageDraw
    rows = [r for r in rows if Path(r["png"]).exists()]
    if not rows:
        return False
    nr = (len(rows) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * thumb, nr * (thumb + 16)), (20, 20, 20))
    dr = ImageDraw.Draw(sheet)
    for i, r in enumerate(rows):
        im = Image.open(r["png"]).convert("RGB")
        w, h = im.size
        s = int(min(w, h) * 0.5)
        im = im.crop(((w - s) // 2, (h - s) // 2, (w + s) // 2, (h + s) // 2)).resize((thumb, thumb))
        x, y = (i % cols) * thumb, (i // cols) * (thumb + 16)
        sheet.paste(im, (x, y + 16))
        dr.text((x + 2, y + 2), f"{'OK ' if r['passed'] else ('FOGGED ' if r.get('why') == 'fogged' else 'FAIL ')}{r['name']} t{r['team']}",
                fill=(0, 255, 0) if r["passed"] else (255, 60, 60))
    sheet.save(out)
    return True


POSE_TOL = {"pitch": 0.1, "azimuth": 0.1, "altitude": 1.0}
CHECK_WIDTH = 1920   # pixel_check runs on a frame scaled to this width, so its calibration (taken at 1080p) holds at 4K


def _angle_diff(a, b):
    return abs((a - b + 180.0) % 360.0 - 180.0)


def capture_bookmarks(mission, zoom, azimuths, pitch):
    """One bookmark file for one zoom sweep: >= 2 poses (a single pose may not fire the engine iterator); placeholder pos, the engine
    moves each onto the focused mech and overrides altitude with the focus zoom."""
    bms = [{"name": f"z{int(zoom)}_az{int(round(az))}", "pos": [0.0, 0.0, 0.0], "rot": float(az), "proj": float(pitch),
            "alt": float(zoom), "covers": ["mech_pose"]} for az in azimuths]
    return {"schema_v": 1, "mission": mission, "bookmarks": bms}


def validate_panel(png, side, want):
    """-> list of failure strings (empty = pass). side = parsed sidecar dict or None; want = dict(mission, index, size, pitch, azimuth, zoom)."""
    if not Path(png).exists():
        return ["png missing"]
    if not isinstance(side, dict):
        return ["sidecar missing or unreadable"]
    from PIL import Image
    try:
        im = Image.open(png)
        im.load()
    except Exception as e:  # noqa: BLE001 -- any decode error is a corrupt panel
        return [f"png corrupt ({e})"]
    why = []
    if im.size != tuple(want["size"]):
        why.append(f"size {im.size[0]}x{im.size[1]} != {want['size'][0]}x{want['size'][1]}")
    if side.get("backend") != "vulkan":
        why.append(f"backend {side.get('backend')!r} != 'vulkan'")
    if side.get("deterministic") is not True:
        why.append("deterministic clock not engaged")
    foc = side.get("focus") or {}
    if foc.get("target") != f"mech:{want['index']}":
        why.append(f"focus target {foc.get('target')!r} != 'mech:{want['index']}'")
    if foc.get("found") is not True:
        why.append("focus mech not found")
    if side.get("mission") != want["mission"]:
        why.append(f"mission {side.get('mission')!r} != {want['mission']!r}")
    if not (side.get("build") or {}).get("sha"):
        why.append("no build sha in sidecar")
    try:
        if abs(float(side["cap_proj"]) - want["pitch"]) > POSE_TOL["pitch"]:
            why.append(f"pitch {side['cap_proj']} != {want['pitch']}")
        if _angle_diff(float(side["cap_rot"]), want["azimuth"]) > POSE_TOL["azimuth"]:
            why.append(f"azimuth {side['cap_rot']} != {want['azimuth']}")
        if abs(float(side["cap_alt"]) - want["zoom"]) > POSE_TOL["altitude"]:
            why.append(f"altitude {side['cap_alt']} != {want['zoom']}")
    except (KeyError, TypeError, ValueError):
        why.append("sidecar lacks cap_proj/cap_rot/cap_alt")
    if not why:
        small = im.convert("RGB")
        if small.width > CHECK_WIDTH:
            small = small.resize((CHECK_WIDTH, max(1, round(small.height * CHECK_WIDTH / small.width))))
        pc = pixel_check(small)
        if not pc["passed"]:
            why.append(f"no mech pixels at the frame centre (edge energy {pc['energy']} < {MIN_ENERGY})")
    return why


def capture_sheet(panels, out, thumb_w=960):
    """2-column sheet of whole frames (aspect kept) with a two-line caption per panel. Returns True when written."""
    from PIL import Image, ImageDraw
    tiles = []
    for p in panels:
        try:
            im = Image.open(p["png"]).convert("RGB")
        except Exception:  # noqa: BLE001 -- missing or corrupt: no tile (the receipt carries the failure)
            continue
        tiles.append((p, im.resize((thumb_w, max(1, round(im.height * thumb_w / im.width))))))
    if not tiles:
        return False
    cap, cols = 34, 2
    th = max(t.height for _, t in tiles)
    nr = (len(tiles) + cols - 1) // cols
    sheet = Image.new("RGB", (cols * thumb_w, nr * (th + cap)), (20, 20, 20))
    dr = ImageDraw.Draw(sheet)
    for i, (p, t) in enumerate(tiles):
        x, y = (i % cols) * thumb_w, (i // cols) * (th + cap)
        sheet.paste(t, (x, y + cap))
        dr.text((x + 4, y + 3), f"{'OK' if p['passed'] else 'FAIL'}  mech:{p['mech_index']}  pitch {p['pitch']:g}  az {p['azimuth']:g}  zoom {p['zoom']:g}",
                fill=(0, 255, 0) if p["passed"] else (255, 60, 60))
        dr.text((x + 4, y + 18), f"{p['mission']}  build {(p.get('build_sha') or '?')[:9]}  " + ("; ".join(p["failures"]) if p["failures"] else p["name"]),
                fill=(220, 220, 220))
    sheet.save(out)
    return True


def run_sweep(exe, mission, bm_path, out_dir, index, zoom, size, no_kill, runner=None):
    cmd = [sys.executable, str(HERE / "run_visual_capture.py"), "--mission", mission, "--bookmarks", str(bm_path), "--exe", str(exe),
           "--out-dir", str(out_dir), "--focus", f"mech:{index}", "--focus-zoom", f"{zoom:g}",
           "--env-declare", f"MC2_WIDTH={size[0]}", "--env-declare", f"MC2_HEIGHT={size[1]}"]
    if no_kill:
        cmd.append("--no-kill")
    return (runner or subprocess.call)(cmd)


def capture(exe, mission, index, out_dir, size, zooms, azimuths, pitch, no_kill=False, runner=None):
    """Run the sweeps, validate every panel, write the sheet and receipt. -> (exit code, receipt dict)."""
    out = Path(out_dir)
    out.mkdir(parents=True, exist_ok=True)
    panels, sweeps = [], []
    for zoom in zooms:
        sd = out / f"sweep_z{int(zoom)}"
        sd.mkdir(parents=True, exist_ok=True)
        for stale in list(sd.glob("*.png")) + list(sd.glob("*.json")):
            stale.unlink()   # only fresh output may be graded
        bm = out / f"bookmarks_z{int(zoom)}.json"
        doc = capture_bookmarks(mission, zoom, azimuths, pitch)
        bm.write_text(json.dumps(doc, indent=2))
        rc = run_sweep(exe, mission, bm, sd, index, zoom, size, no_kill, runner)
        sweeps.append({"zoom": zoom, "rc": rc, "dir": str(sd)})
        for b, az in zip(doc["bookmarks"], azimuths):
            png = sd / f"{mission}_{b['name']}.png"
            side = None
            try:
                side = json.loads(png.with_suffix(".json").read_text(encoding="utf-8", errors="replace"))
            except (OSError, ValueError):
                pass
            want = {"mission": mission, "index": index, "size": size, "pitch": float(pitch), "azimuth": float(az), "zoom": float(zoom)}
            fails = validate_panel(png, side, want)
            panels.append({"name": b["name"], "png": str(png), "mission": mission, "mech_index": index, "pitch": float(pitch),
                           "azimuth": float(az), "zoom": float(zoom), "passed": not fails, "failures": fails,
                           "build_sha": ((side or {}).get("build") or {}).get("sha", ""),
                           "cap": {k: (side or {}).get(k) for k in ("cap_pos", "cap_proj", "cap_rot", "cap_alt")}})
    shas = {p["build_sha"] for p in panels if p["build_sha"]}
    run_fail = [f"sweep z{int(s['zoom'])} exited {s['rc']}" for s in sweeps if s["rc"] != 0]
    if len(shas) > 1:
        run_fail.append(f"mixed executable identities: {sorted(shas)}")
    sheet = out / f"{mission}_mech{index}_capture_sheet.png"
    wrote = capture_sheet(panels, sheet)
    if not wrote:
        run_fail.append("no panel image to compose a sheet")
    passed = sum(p["passed"] for p in panels)
    ok = bool(panels) and passed == len(panels) and not run_fail
    receipt = {"schema_v": 1, "tool": "mech_capture_check capture", "mission": mission, "mech_index": index, "exe": str(exe),
               "size": list(size), "pitch": float(pitch), "azimuths": list(azimuths), "zooms": list(zooms), "sweeps": sweeps,
               "panels": panels, "passed": passed, "total": len(panels), "run_failures": run_fail, "ok": ok,
               "sheet": str(sheet) if wrote else None,
               "manual_checks": ["selected mech visible and silhouette complete in the pulled-back panels (eyeball the sheet)"]}
    (out / "capture_receipt.json").write_text(json.dumps(receipt, indent=2))
    problems = run_fail + [p["name"] + ": " + ", ".join(p["failures"]) for p in panels if p["failures"]]
    print(f"[mech_capture] {passed}/{len(panels)} panels passed; sheet={receipt['sheet']}; " + ("OK" if ok else "FAIL: " + "; ".join(problems)))
    return (0 if ok else 1), receipt


def _floats(text):
    return [float(v) for v in text.split(",") if v.strip()]


def main(argv):
    if not argv or argv[0] not in ("gen", "check", "capture"):
        print(__doc__)
        return 2
    a = argv[1:]

    def opt(flag, default=None):
        if flag in a:
            i = a.index(flag)
            v = a[i + 1]
            del a[i:i + 2]
            return v
        return default

    if argv[0] == "capture":
        exe = opt("--exe")
        if not exe:
            print("capture: --exe is required")
            return 2
        try:
            w, _, h = opt("--size", "3840x2160").lower().partition("x")
            size = (int(w), int(h))
            zooms = _floats(opt("--zooms", "200,500"))
            azimuths = _floats(opt("--azimuths", "45,135"))
            mission = opt("--mission", "mc2_01")
            index = int(opt("--mech-index", "0"))
            pitch = float(opt("--pitch", "15"))
        except ValueError as e:
            print(f"capture: bad argument ({e})")
            return 2
        if len(azimuths) < 2 or not zooms:
            print("capture: need >= 2 azimuths (a single-pose bookmark may not fire) and >= 1 zoom")
            return 2
        rc, _ = capture(exe, mission, index, opt("--out-dir", f"tests/visual/captures/{mission}_mech"), size, zooms, azimuths, pitch, "--no-kill" in a)
        return rc
    if argv[0] == "gen":
        mission, count, out = opt("--mission"), int(opt("--count", "0")), opt("--out")
        pos = tuple(float(v) for v in opt("--pos", "0,0").split(","))
        eg = "--empty-ground" in a
        Path(out).write_text(json.dumps(gen_bookmarks(mission, count, eg, pos), indent=2))
        return 0
    ref, sheet, out = opt("--empty-ref"), opt("--sheet"), opt("--out")
    rows = collect(a[0], ref)
    if out:
        Path(out).write_text(json.dumps(rows, indent=2))
    if sheet:
        contact_sheet(rows, sheet)
    print(f"{sum(r['passed'] for r in rows)}/{len(rows)} passed")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
