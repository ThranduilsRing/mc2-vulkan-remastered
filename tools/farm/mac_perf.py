#!/usr/bin/env python3
"""Mac perf-timing harness: runs on the PC, drives the Mac over ssh. Numbers are RELATIVE (trends, A/B), never XTX ms.

    mac_perf.py measure <sha|ref> [--passes 3] [--label adhoc]   build on the Mac, time every mission x pose, append state/mac-perf.csv
    mac_perf.py aa <sha|ref> [--passes 3]                        same sha twice: stores the per-scope noise band (state/mac-perf-noise.json)
    mac_perf.py ab <base-sha> <branch> [--passes 3]              interleaved base/branch runs, delta per scope vs the noise band
    mac_perf.py main [--passes 3] [--force]                      newest origin/main sha not yet in the csv: smoke + measure + regression flag

Poses (docs/tier1_env_vars.md MC2_CAMERA_PARK "x,y,rot,proj,alt@F"; proj = pitch deg): p12 and p25 on the owner positions
(box_gpu_passes.OWNER_POSES), plus "run30" = the unparked 30 s run. A sample is one [VK_GPU_PASSES v1] window mean after warm-up
(parked poses: after park frame + PARK_SETTLE). CSV row = one scope of one run:
date,sha,label,mission,pose,run,scope,windows,gpu_ms_median,gpu_ms_p90,spread_ms   (spread = max-min of the window means).
Mac state lives in ~/mc2-lanes/farm-feeder (the farm feeder's tree; state/farm-mac.reserved keeps the feeder off it).
"""
import argparse
import csv
import datetime
import json
import os
import re
import statistics
import subprocess
import sys
import tempfile
import time
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[1]
sys.path.insert(0, str(ROOT / "scripts"))
sys.path.insert(0, str(ROOT / "tools"))
import console_child  # noqa: E402
import box_gpu_passes  # noqa: E402  (parse_log: {scope: [window mean ms]})

OPS = Path(os.environ.get("MC2_OPS", "A:/Games/mc2-ops"))
CSV = OPS / "state" / "mac-perf.csv"
NOISE = OPS / "state" / "mac-perf-noise.json"
W135 = OPS / "W135-queue.txt"
HOST = os.environ.get("MC2_FARM_MAC", "")
def _key():
    cands = [os.environ.get("MC2_FARM_KEY"), *(str(Path(h) / ".ssh" / "mc2farm_ed25519") for h in (os.environ.get("HOME"), str(Path.home())) if h)]
    return next((c for c in cands if c and Path(c).is_file()), cands[1] if len(cands) > 1 else "mc2farm_ed25519")


KEY = _key()
KNOWN_HOSTS = "C:/ProgramData/claudewatch/known_hosts"  # drive-path: ok ssh host-key store beside the service key
MAC_W = "~/mc2-lanes/farm-feeder"
FIELDS = ["date", "sha", "label", "mission", "pose", "run", "scope", "windows", "gpu_ms_median", "gpu_ms_p90", "spread_ms"]

PARK_AT, PARK_SETTLE = 60, 200
SLOW_PARK_DUR = 420      # ~1 s/frame: park frame + settle (260) plus room for windows past it
POSES = {  # pose name -> (mission, park string or None, duration s)
    "mc2_01/run30": ("mc2_01", None, 60), "mc2_10/run30": ("mc2_10", None, 130),
    "mc2_01/p12": ("mc2_01", "3604.4360,648.5728,-174.5,12,1729.8385", 75),
    "mc2_01/p25": ("mc2_01", "3604.4360,648.5728,-174.5,25,1729.8385", 75),
    "mc2_10/p12": ("mc2_10", "-2880,2752,0,12,6000", SLOW_PARK_DUR),
    "mc2_10/p25": ("mc2_10", "-2880,2752,0,25,6000", SLOW_PARK_DUR),
}
MIN_WINDOWS = 3
SLOW = {"mc2_10": 1}   # ~1 s/frame on the Mac (night, 120-frame windows never fill): every window incl. the shutdown flush counts, 1 sample is enough
MIN_SCOPE_MS = 0.10      # scopes under this are never flagged
MIN_DELTA_MS = 0.05
REGRESS_FLOOR_PCT = 3.0


# ------------------------------------------------------------------------------------------------ ssh
def run(argv, timeout, input=None):
    kw = dict(capture_output=True, timeout=timeout, input=input.encode() if input is not None else None)
    try:
        r = subprocess.run(argv, **kw, **console_child.child_kwargs(redirected=True))  # ssh/git tools only, never the game
    except subprocess.TimeoutExpired:
        return None, f"timed out after {timeout}s"
    return r.returncode, (r.stdout + r.stderr).decode("utf-8", "replace")


def ssh_argv():
    return ["ssh", "-i", KEY, "-o", "BatchMode=yes", "-o", "ConnectTimeout=15", "-o", "IdentitiesOnly=yes",
            "-o", "StrictHostKeyChecking=accept-new", "-o", f"UserKnownHostsFile={KNOWN_HOSTS}", HOST]


def mac(script, timeout=300):
    """Run a zsh script on the Mac (stdin). -> (rc, output)"""
    return run(ssh_argv() + ["zsh -s"], timeout, input="export PATH=/opt/homebrew/bin:$PATH\n" + script)


def scp_to(local, remote, timeout=1800):
    return run(["scp", "-i", KEY, "-o", "BatchMode=yes", "-o", "IdentitiesOnly=yes", "-o", "StrictHostKeyChecking=accept-new",
                "-o", f"UserKnownHostsFile={KNOWN_HOSTS}", str(local), f"{HOST}:{remote}"], timeout)


def caffeinate():
    mac("pgrep -q 'caffeinat[e]' || nohup caffeinate -dimsu </dev/null >/dev/null 2>&1 &\n", 30)


# ------------------------------------------------------------------------------------------------ git
def git(*a):
    rc, out = run(["git", "-C", str(ROOT), *a], 300)
    return rc, out.strip()


def resolve(ref):
    for cand in (ref, "origin/" + ref):
        rc, out = git("rev-parse", "--verify", cand + "^{commit}")
        if rc == 0:
            return out
    raise SystemExit(f"cannot resolve {ref!r} (git fetch first)")


# ------------------------------------------------------------------------------------------------ Mac build
BUILD_SH = r"""#!/bin/zsh
W=~/mc2-lanes/farm-feeder; SHA=$1; S=${SHA[1,8]}; P=$W/perf; mkdir -p $P
[ -f $W/RUNNING ] && kill -0 $(cut -d' ' -f1 $W/RUNNING) 2>/dev/null && { echo BUSY-farm-job; exit 3; }
SDK=~/mc2/sdk/macOS; G=~/Games/MC2-Remastered; SEED=~/mc2-lanes/mac-main-check-1/run
[ -d $W/src/.git ] || git init -q $W/src
cd $W/src || exit 1
git config filter.lfs.required false; git config filter.lfs.smudge cat; git config filter.lfs.process ""; git config filter.lfs.clean cat
{ git cat-file -e $SHA^{commit} 2>/dev/null || git fetch -q $P/in-$S.bundle "+refs/perf/${S}:refs/perf/${S}"; } && git checkout -q -f --detach $SHA || { echo FAIL-checkout; exit 1; }
CXXI="-isystem $(xcrun --show-sdk-path)/usr/include/c++/v1"
{
cmake --preset macos-arm64 -B ../build -DCMAKE_CXX_FLAGS="$CXXI" -DCMAKE_OBJCXX_FLAGS="$CXXI" -DMC2_BUILD_TESTS=OFF -DMC2_DXC=$SDK/bin/dxc -DMC2_GLSLANG_VALIDATOR=$SDK/bin/glslangValidator -DMC2_GLSLC=$SDK/bin/glslc -DMC2_SLANGC=$SDK/bin/slangc -DMC2_SPIRV_CROSS=$SDK/bin/spirv-cross -DMC2_SPIRV_OPT=$SDK/bin/spirv-opt -DVulkan_INCLUDE_DIR=$SDK/include -DVulkan_LIBRARY=$SDK/lib/libvulkan.dylib -DVulkan_GLSLC_EXECUTABLE=$SDK/bin/glslc -DVulkan_GLSLANG_VALIDATOR_EXECUTABLE=$SDK/bin/glslangValidator \
  && nice -n 10 cmake --build ../build --target mc2 -j6
} > $P/build-$S.log 2>&1 || { echo FAIL-build; tail -5 $P/build-$S.log; exit 1; }
B=$W/build; R=$P/run-$S; rm -rf $R; mkdir -p $R/shaders/vulkan
cp $B/mc2 $B/crashpad_handler $R/; cp $B/shaders/vulkan/*.spv $R/shaders/vulkan/
for d in assets data lib paks vulkan; do ln -s $G/$d $R/$d; done
PSRC=$SEED; [ -d "$SEED" ] || PSRC=$G
for f in hiprefs.cfg minprefs.cfg orgprefs.cfg prefs.cfg system.cfg; do cp "$PSRC/$f" $R/ 2>/dev/null; done
mkdir -p $R/mods
rm -f $P/in-$S.bundle
cd $P && ls -1dt run-* | tail -n +4 | while read d; do rm -rf "$P/$d"; done   # keep the 3 newest run dirs
echo BUILD-OK
"""

# per-run: args run-dir mission duration pose('-' = none) ; prints only the timestamp lines
RUN_SH = r"""
R=$1; M=$2; D=$3; POSE=$4; L=$R/run.log
export DYLD_LIBRARY_PATH=$R/lib VK_DRIVER_FILES=$R/vulkan/icd.d/libkosmickrisp_icd.json SDL_VULKAN_LIBRARY=$R/lib/libvulkan.1.dylib SDL_MAC_BACKGROUND_APP=1
cd $R
if [ "$POSE" = "-" ]; then env MC2_DEV=1 MC2_LOG=1 MC2_SMOKE_MODE=1 MC2_VK_GPU_TIMESTAMPS=1 ./mc2 --mission $M --duration $D > $L 2>&1
else env MC2_DEV=1 MC2_LOG=1 MC2_SMOKE_MODE=1 MC2_VK_GPU_TIMESTAMPS=1 MC2_CAMERA_PARK="$POSE" ./mc2 --mission $M --duration $D > $L 2>&1; fi
echo "RC=$?"
grep -a 'VK_GPU_PASSES v1\] frame=' $L
rm -f $L; rm -rf ~/.local/share/mechcommander2/cache ~/.cache/mechcommander2
"""

SMOKE_SH = r"""
W=~/mc2-lanes/farm-feeder; R=$1; S=$2
export DYLD_LIBRARY_PATH=$R/lib VK_DRIVER_FILES=$R/vulkan/icd.d/libkosmickrisp_icd.json SDL_VULKAN_LIBRARY=$R/lib/libvulkan.1.dylib SDL_MAC_BACKGROUND_APP=1
cd $R; env MC2_DEV=1 MC2_LOG=1 MC2_SMOKE_MODE=1 MC2_HEARTBEAT=1 ./mc2 --mission mc2_01 --duration 30 > $W/perf/direct.log 2>&1; DRC=$?
cd $W/src
MC2_SMOKE_ARTIFACT_ROOT=$W/perf/smoke-$S PYTHONPATH=~/mc2/python python3.13 scripts/run_smoke.py --via-menu --skip-intro --keep-logs --duration 30 --exe $R/mc2 > $W/perf/menu.log 2>&1; MRC=$?
echo "SMOKE direct=$DRC menu=$MRC"
rm -rf $W/perf/direct.log $W/perf/menu.log $W/perf/smoke-$S ~/.local/share/mechcommander2/cache ~/.cache/mechcommander2
"""


def mac_build(sha):
    s8 = sha[:8]
    rc, out = mac("ls ~/mc2-lanes/farm-feeder/perf/run-%s/mc2 >/dev/null 2>&1 && echo HAVE\n" % s8, 30)
    if "HAVE" in (out or ""):
        return True, "cached"
    ref = f"refs/perf/{s8}"
    git("update-ref", ref, sha)
    rc, known = mac("cd %s/src 2>/dev/null && (git rev-parse -q --verify refs/perf/last || git rev-parse -q --verify refs/farm/main)\n" % MAC_W, 30)
    known = (known or "").strip().splitlines()[-1] if (known or "").strip() else ""
    tmp = Path(tempfile.gettempdir()) / f"mac-perf-{s8}.bundle"
    cmd = ["bundle", "create", str(tmp), ref]
    if re.fullmatch(r"[0-9a-f]{40}", known) and git("cat-file", "-e", known + "^{commit}")[0] == 0:
        cmd.append("^" + known)
    rc, out = git(*cmd)
    have = rc != 0 and "empty bundle" in out   # the Mac already holds this commit
    if rc != 0 and not have:
        return False, "bundle: " + out[-200:]
    try:
        mac("mkdir -p %s/perf\n" % MAC_W, 30)
        rc, out = (0, "") if have else scp_to(tmp, f"mc2-lanes/farm-feeder/perf/in-{s8}.bundle")
        if rc != 0:
            return False, "scp: " + out[-200:]
    finally:
        tmp.unlink(missing_ok=True)
        git("update-ref", "-d", ref)
    caffeinate()
    # detached build + poll, so an ssh drop cannot kill a long incremental build
    def start():
        script = ("cat > {w}/perf/build.sh <<'EOF_B'\n{b}EOF_B\nchmod +x {w}/perf/build.sh\n"
                  "cd {w}/perf && nohup ./build.sh {sha} </dev/null >build-{s8}.out 2>&1 &\nsleep 1; echo STARTED\n")
        mac(script.format(w=MAC_W, b=BUILD_SH, sha=sha, s8=s8), 60)

    start()
    t0 = time.time()
    while time.time() - t0 < 7200:
        time.sleep(30)
        rc, out = mac("cat %s/perf/build-%s.out 2>/dev/null; pgrep -f '[b]uild.sh %s' >/dev/null && echo STILL; true\n" % (MAC_W, s8, sha), 60)
        out = out or ""
        if "STILL" not in out and rc == 0 and "BUSY-farm-job" in out:
            time.sleep(60)  # the farm feeder's own job holds the Mac; retry
            start()
            continue
        if "STILL" not in out and rc == 0:
            ok = "BUILD-OK" in out
            if ok:
                mac("cd %s/src && git update-ref refs/perf/last %s\n" % (MAC_W, sha), 30)
            return ok, out.strip()[-300:]
    return False, "build timeout"


# ------------------------------------------------------------------------------------------------ measurement
def pctl(vals, q):
    s = sorted(vals)
    return s[max(0, -(-q * len(s) // 100) - 1)]


def one_run(sha, key):
    mission, park, dur = POSES[key]
    pose = f"{park}@{PARK_AT}" if park else "-"
    t0 = time.time()
    script = f"set -- {MAC_W}/perf/run-{sha[:8]} {mission} {dur} '{pose}'\n" + RUN_SH
    rc, out = mac(script, dur + 240)
    if rc is None or "RC=" not in (out or ""):
        return None, f"run failed: {(out or '')[-160:]}", time.time() - t0
    gm = re.search(r"RC=(\d+)", out)
    if int(gm.group(1)) != 0:
        return None, f"run failed: rc={gm.group(1)}", time.time() - t0
    text = "\n".join(l for l in out.splitlines() if "VK_GPU_PASSES v1] frame=" in l)
    slow = mission in SLOW
    min_frame = (PARK_AT + PARK_SETTLE) if park else 0   # slow missions keep the settle too: pre-park frames are not the pose
    scopes = box_gpu_passes.parse_log(text, skip_windows=2 if not (park or slow) else 0, min_frame=min_frame)
    return {"rc": int(gm.group(1)), "scopes": scopes}, "", time.time() - t0


def rows_for(sha, label, key, run_i, res, date):
    mission, _, _ = POSES[key]
    pose = key.split("/")[1]
    out = []
    for scope, vals in sorted(res["scopes"].items()):
        if len(vals) < SLOW.get(mission, MIN_WINDOWS):
            continue
        out.append({"date": date, "sha": sha[:10], "label": label, "mission": mission, "pose": pose, "run": run_i, "scope": scope,
                    "windows": len(vals), "gpu_ms_median": f"{statistics.median(vals):.4f}", "gpu_ms_p90": f"{pctl(vals, 90):.4f}",
                    "spread_ms": f"{max(vals) - min(vals):.4f}"})
    return out


def append_csv(rows):
    CSV.parent.mkdir(parents=True, exist_ok=True)
    new = not CSV.exists()
    with CSV.open("a", newline="", encoding="utf-8") as f:
        w = csv.DictWriter(f, FIELDS)
        if new:
            w.writeheader()
        w.writerows(rows)


def read_csv():
    if not CSV.exists():
        return []
    with CSV.open(newline="", encoding="utf-8") as f:
        return list(csv.DictReader(f))


def measure_set(plan, passes, label, poses=None, warmup=True):
    """plan = [(sha, label)] ; runs interleaved per pass, per pose. -> (rows, failed run names). Rows are written only when every run is complete."""
    date = datetime.datetime.now().strftime("%Y-%m-%d %H:%M")
    rows, failed = [], []
    for sha, _ in (plan if warmup else []):   # untimed warm-up: fills the shader/pipeline caches, kept across the timed runs and dropped at the end
        one_run(sha, "mc2_01/run30")
        print(f"[mac_perf] {sha[:8]} warm-up done", flush=True)
    for p in range(1, passes + 1):
        for key in (poses or POSES):
            for sha, lab in plan:
                res, err, dt = one_run(sha, key)
                r = rows_for(sha, lab, key, p, res, date) if res and res["scopes"] else []
                if not r:
                    print(f"[mac_perf] {sha[:8]} {key} pass{p}: NO DATA {err or 'insufficient valid windows'}")
                    failed.append(f"{sha[:8]}/{key}/pass{p}")
                    continue
                rows += r
                span = res["scopes"].get("Frame.span") or [0]
                print(f"[mac_perf] {sha[:8]} {lab} {key} pass{p}: rc={res['rc']} windows={len(span)} span_med={statistics.median(span):.3f} ms ({dt:.0f}s)", flush=True)
    if failed:
        print(f"[mac_perf] INCOMPLETE, nothing recorded: {', '.join(failed)}")
    else:
        append_csv(rows)
    mac("rm -rf ~/.local/share/mechcommander2/cache ~/.cache/mechcommander2\n", 60)   # farm junk filled the Mac once
    return rows, failed


def medians(rows, sha=None, label=None):
    """{(mission,pose,scope): [per-run median]}"""
    d = {}
    for r in rows:
        if (sha and not r["sha"].startswith(sha[:10])) or (label and r["label"] != label):
            continue
        d.setdefault((r["mission"], r["pose"], r["scope"]), []).append(float(r["gpu_ms_median"]))
    return d


def noise_band():
    try:
        return json.loads(NOISE.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def band(nb, k, within=0.0):
    return max(nb.get("|".join(k), 0.0), within, MIN_DELTA_MS)


def cmd_aa(a):
    sha = resolve(a.sha)
    ok, why = mac_build(sha)
    if not ok:
        raise SystemExit("build failed: " + why)
    rows, failed = measure_set([(sha, "AA1"), (sha, "AA2")], a.passes, "AA")
    if failed:
        return 1
    m1, m2 = medians(rows, label="AA1"), medians(rows, label="AA2")
    nb = {}
    for k in m1:
        if k in m2:
            within = max(max(m1[k]) - min(m1[k]), max(m2[k]) - min(m2[k]))
            nb["|".join(k)] = round(max(abs(statistics.median(m1[k]) - statistics.median(m2[k])), within), 4)
    NOISE.write_text(json.dumps(nb, indent=1, sort_keys=True), encoding="utf-8")
    print("A/A noise band (ms, max(|medA1-medA2|, within-set spread)), Frame.span:")
    for k, v in sorted(nb.items()):
        if k.endswith("|Frame.span"):
            print(f"  {k}: {v}")
    return 0


def cmd_measure(a):
    sha = resolve(a.sha)
    ok, why = mac_build(sha)
    if not ok:
        raise SystemExit("build failed: " + why)
    _, failed = measure_set([(sha, a.label)], a.passes, a.label)
    return 1 if failed else 0


def cmd_ab(a):
    base, br = resolve(a.base), resolve(a.branch)
    for s in (base, br):
        ok, why = mac_build(s)
        if not ok:
            raise SystemExit(f"build failed {s[:8]}: {why}")
    rows, failed = measure_set([(base, "ab-base"), (br, "ab-" + a.branch.split("/")[-1])], a.passes, "ab",
                       poses=["mc2_01/run30", "mc2_01/p12", "mc2_01/p25", "mc2_10/p25"])
    if failed:
        return 1
    mb, mt = medians(rows, sha=base), medians(rows, sha=br)
    nb = noise_band()
    print(f"A/B {base[:8]} -> {br[:8]} ({a.branch}); delta = branch - base, median of {a.passes} passes; band = max(A/A noise, {MIN_DELTA_MS} ms)")
    for k in sorted(mb):
        if k not in mt or k[2] != "Frame.span" and max(mb[k]) < MIN_SCOPE_MS:
            continue
        d = statistics.median(mt[k]) - statistics.median(mb[k])
        bd = band(nb, k, max(max(mb[k]) - min(mb[k]), max(mt[k]) - min(mt[k])))
        verdict = "SLOWER" if d > bd else "FASTER" if d < -bd else "within noise"
        if k[2] == "Frame.span" or verdict != "within noise":
            print(f"  {k[0]}/{k[1]} {k[2]}: {statistics.median(mb[k]):.3f} -> {statistics.median(mt[k]):.3f}  d={d:+.3f} ms band={bd:.3f}  {verdict}")
    return 0


def check_regression(sha, rows_all, flag=True):
    """sha vs the previous 3 main shas (per (mission,pose,scope) median-of-runs). -> list of lines"""
    main = [r for r in rows_all if r["label"] == "main"]
    order = []
    for r in main:
        if r["sha"] not in order:
            order.append(r["sha"])
    s10 = sha[:10]
    if s10 not in order:
        return []
    prev = order[:order.index(s10)][-3:]
    if len(prev) < 1:
        return []
    cur = medians(main, sha=s10)
    nb = noise_band()
    out = []
    for k, vals in sorted(cur.items()):
        base = [statistics.median(v[k]) for p in prev if (v := medians(main, sha=p)) and k in v]
        if not base:
            continue
        b = statistics.mean(base)
        d = statistics.median(vals) - b
        if statistics.median(vals) >= MIN_SCOPE_MS and d > band(nb, k) and d / max(b, 1e-6) * 100 > REGRESS_FLOOR_PCT:
            out.append(f"PERF-REGRESSION {datetime.datetime.now():%m-%d %H:%M} mac sha={s10} {k[0]}/{k[1]} pass={k[2]} delta=+{d:.3f}ms ({b:.3f}->{statistics.median(vals):.3f}, prev3={','.join(prev)}, noise band {band(nb, k):.3f}) [MEASURED, mac relative]")
    if flag and out:
        with W135.open("a", encoding="utf-8") as f:
            f.write("\n".join(out) + "\n")
    return out


def cmd_main(a):
    git("fetch", "-q", "origin", "main")
    sha = resolve("origin/main")
    rows = read_csv()
    if not a.force and any(r["sha"] == sha[:10] and r["label"] == "main" for r in rows):
        print(f"[mac_perf] {sha[:10]} already measured")
        return 0
    ok, why = mac_build(sha)
    if not ok:
        line = f"MAC-PERF {sha[:10]} FAIL build: {why[-120:]}"
        print(line)
        return 1
    rc, out = mac(f"set -- {MAC_W}/perf/run-{sha[:8]} {sha[:8]}\n" + SMOKE_SH, 900)
    smoke = (re.search(r"SMOKE direct=(\d+) menu=(\d+)", out or "") or [None])[0] or "SMOKE no-result"
    print("[mac_perf]", sha[:10], smoke)
    _, failed = measure_set([(sha, "main")], a.passes, "main")
    if failed:
        print(f"MAC-PERF {sha[:10]} FAIL incomplete measurement")
        return 1
    flags = check_regression(sha, read_csv())
    print("\n".join(flags) or "no regression flag")
    verdict = "PASS" if smoke == "SMOKE direct=0 menu=0" else "FAIL"
    with (OPS / "state" / "mac-perf-smoke.txt").open("a", encoding="utf-8") as f:
        f.write(f"{datetime.datetime.now():%m-%d %H:%M} {sha[:10]} {verdict} {smoke}\n")
    return 0


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    for name, fn in (("measure", cmd_measure), ("aa", cmd_aa), ("ab", cmd_ab), ("main", cmd_main)):
        p = sub.add_parser(name)
        p.set_defaults(fn=fn)
        p.add_argument("--passes", type=int, default=3)
        if name in ("measure", "aa"):
            p.add_argument("sha")
        if name == "measure":
            p.add_argument("--label", default="adhoc")
        if name == "ab":
            p.add_argument("base")
            p.add_argument("branch")
        if name == "main":
            p.add_argument("--force", action="store_true")
    a = ap.parse_args(argv)
    if not HOST:
        ap.error("Set MC2_FARM_MAC to the SSH user@host for the Mac")
    return a.fn(a)


if __name__ == "__main__":
    sys.exit(main())
