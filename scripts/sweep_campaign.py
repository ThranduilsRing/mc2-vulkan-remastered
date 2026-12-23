#!/usr/bin/env python3
"""SWEEP-RUNNER-1: resolver-driven cheat-mode campaign sweep with structured emit.

Usage: py -3 scripts/sweep_campaign.py <campaign_folder|stock> [secs=300] <deploy_dir> [--shots] [--salvage] [--liveness] [--out DIR] [--options-cfg FILE]
  stock    = the stock campaign (fit "campaign", no mod); the resolver is skipped.
  deploy_dir is REQUIRED; the owner v0.4 / owner-test installs are refused unless --allow-owner-install.
  --shots  = MC2_SHOT_RESULTS + MC2_DEV_SHELL: mission-start, salvage and pilot-promotion screenshots per mission, copied to --out.
  --salvage= MC2_SOAK_SALVAGE_TRADEMOVER (real mid-mission salvage-craft flow).
  --out    = copy stdout/stderr/screenshots and write sweep_summary.json (+ per-mission [SOAK] counts) there.

Resolves launch config via resolve_campaign_config.py (no folder-name guessing),
runs the cheat-mode soak with MC2_BRIDGE_MOVER_STATE=1, then emits:
  resolver_config {active_mod, deps, fit, expected_missions}
  result {missions_completed, status (crash|campaign_complete|timeout|exit), crash_site, hp_summary, exit_code, harness_stopped, log_crash}
  status: crash = the log announces one; timeout = this sweep stopped the game; exit = the game ended by itself, see exit_code.
and appends one line to <deploy>/crash_catalog.jsonl.
Kills ONLY the process it launched. Never touches a concurrent mc2.exe.
"""
import json, os, re, shutil, socket, subprocess, sys, time, glob
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
# MC2_SMOKE_MODE + MC2_NO_CURSOR_GRAB (set below) stop the game grabbing the pointer; nofocus.spawn refuses an exe too old to honour them.
from smoke_lib import crash_delta, host_lease, nofocus  # noqa: E402


class LeaseBeat:
    """GUARD lease-hog-heartbeat 12-21 (18:46: this sweep's one long engine run held the host game lease 182 s with heartbeat_age=unknown
    and the merge gate broke it as a hung hog): refresh our own lease record's heartbeat every HEARTBEAT_INTERVAL_S while the engine
    runs, the way a batch holder does, so a live sweep reads as alive. Never fatal: a failed beat only means the hog rule may apply."""

    def __init__(self, beat=None, clock=time.monotonic, interval=None):
        self.beat, self.clock = beat or host_lease.heartbeat, clock
        self.interval = host_lease.HEARTBEAT_INTERVAL_S if interval is None else interval
        self.last = None

    def __call__(self):
        now = self.clock()
        if self.last is None or now - self.last >= self.interval:
            self.last = now
            try:
                self.beat()
            except Exception as exc:   # noqa: BLE001 - never fail the sweep on the lease file
                print(f"[sweep] lease heartbeat failed: {exc}", file=sys.stderr)


def wait_beating(proc, secs, beat=None, clock=time.monotonic, poll=2.0):
    """proc.wait(timeout=secs), heartbeating the host lease meanwhile; raises subprocess.TimeoutExpired like proc.wait."""
    beat = beat or LeaseBeat(clock=clock)
    deadline = clock() + secs
    while True:
        beat()
        left = deadline - clock()
        if left <= 0:
            raise subprocess.TimeoutExpired(getattr(proc, "args", "mc2"), secs)
        try:
            return proc.wait(timeout=min(poll, left))
        except subprocess.TimeoutExpired:
            continue

def stop_game(proc) -> bool:
    """End a game past its time limit and wait for it. True only when this sweep ended it: a game that ended by itself, also in the
    moment between the poll and the stop, keeps its own exit code."""
    if proc.poll() is not None:
        return False
    proc.kill()   # nofocus's wrapper writes the harness-stop marker first
    stopped = proc.returncode is None   # Windows Popen.kill records the exit code of a game that was gone already, and only then
    proc.wait(timeout=60)
    return stopped and (os.name == "nt" or proc.returncode == -9)


def resolve(deploy, name):
    if name == "stock":
        return {"active_mod": "", "mc2_mod_deps_string": "", "fit": "campaign", "expected_missions": None}
    out = subprocess.run([sys.executable, str(HERE / "resolve_campaign_config.py"), deploy, name],
                         capture_output=True, text=True,
                         **nofocus.hidden_kwargs())
    return json.loads(out.stdout)

def newest_crash(deploy):
    dirs = sorted(glob.glob(os.path.join(deploy, "crashes", "crash_*")), key=os.path.getmtime)
    return dirs[-1] if dirs else None


class PlaythroughReceipt:
    """A natural verdict is only a win receipt after logistics advances."""
    def __init__(self, campaign, out):
        self.campaign, self.out = campaign, Path(out)
        self.mission, self.pending, self.rows = None, None, []
        self.started = time.monotonic()
        self.primary = {}

    def record(self, state, cause):
        row = (self.campaign, self.mission or "before-launch", state,
               round((time.monotonic() - self.started) / 60, 2), cause)
        self.rows.append(row)
        with self.out.open("a", encoding="utf-8") as stream:
            stream.write("| " + " | ".join(map(str, row)) + " |\n")
        self.pending = None

    def feed(self, line):
        if "[SOAK] autowin" in line or "[SOAK] kill-enemy" in line:
            raise RuntimeError("forced-win evidence invalidates this run")
        initial = re.search(r"\[LOGISTICS_START v1\].* mission=(\S+)", line)
        if not self.mission and initial:
            self.mission = initial[1]
        launch = re.search(r"\[SOAK\] launch mission=(\S+)", line)
        if launch or "campaign-complete" in line:
            if self.pending:
                self.record("WON", "real player orders; primary objectives PASS; logistics advanced")
            if launch:
                self.mission = launch[1]
                self.started = time.monotonic()
                self.primary = {}
        if "[MISSION_OBJECTIVES v1]" in line:
            fields = dict(re.findall(r"(\w+)=(\S+)", line))
            if fields.get("primary") == "true" and fields.get("hidden") != "true":
                self.primary[fields["id"]] = fields["state"]
        if "[MISSION_VERDICT v1]" in line:
            if "verdict=PASS " in line and self.primary and all(s == "PASS" for s in self.primary.values()):
                self.pending = line.strip()
            else:
                self.record("BLOCKED", line.strip())
                return False
        return True


def playthrough_capture(mission, line, stages):
    """Wait for live simulation and a settled low camera, past loading frames."""
    if not mission or "[PLAYER_PILOT v1]" not in line:
        return ""
    fields = dict(re.findall(r"(\w+)=(\S+)", line))
    seconds = float(fields["time"])
    stage = stages.get(mission, 0)
    if stage == 0 and seconds >= 10:
        stages[mission] = 1
        return f"camera {fields['x']} {fields['y']} 0 900 20\n"
    if stage == 1 and seconds >= 20:
        stages[mission] = 2
        return f"screenshot play_{mission}\n"
    return ""


def play_campaign(exe, campaign, out_root):
    """Called only by run_smoke: reuse the player brain, never force objectives."""
    test_host = os.environ.get("MC2_CAMPAIGN_TEST_HOST", "DESKTOP-Q11RABS")
    if socket.gethostname().casefold() != test_host.casefold():
        raise RuntimeError(f"--play-campaign is restricted to the configured test host {test_host}")
    deploy = exe.resolve().parent
    cfg = resolve(str(deploy), campaign)
    out = Path(out_root) / campaign
    out.mkdir(parents=True, exist_ok=True)
    status = Path(out_root) / "status.md"
    if not status.exists():
        status.write_text("| Campaign | Mission | Result | Minutes | Method / cause |\n|---|---|---|---:|---|\n", encoding="utf-8")
    receipt = PlaythroughReceipt(campaign, status)
    commands = out / "commands.txt"
    commands.write_text("")
    saves = out / "savegame"
    saves.mkdir(exist_ok=True)
    env = {k: v for k, v in os.environ.items() if not k.startswith("MC2_SOAK_")}
    env.update(MC2_ACTIVE_MOD=cfg["active_mod"], MC2_MOD_DEPS=cfg["mc2_mod_deps_string"],
               MC2_BOOT_TO_BAY=cfg["fit"], MC2_MENU_CANARY_SKIP_INTRO="1", MC2_LOG="1",
               MC2_PLAY_MISSION="1", MC2_PLAY_MISSION_INVULNERABLE="1",
               MC2_PLAY_MISSION_SKIP_CINEMATICS="1", MC2_PLAY_MISSION_SECONDS=env.get("MC2_PLAY_MISSION_SECONDS", "1800"),
               MC2_SOAK_AUTOWIN="1", MC2_SOAK_WIN_AFTER_SEC="1000000000",
               MC2_SOAK_AUTO_PURCHASE="1", MC2_BRIDGE_MOVER_STATE="1",
               MC2_DEBUG_STATE_DUMP="1", MC2_DEV_SHELL="1", MC2_UI_COMMAND_FILE=str(commands),
               MC2_SAVE_DIR=str(saves), MC2_SMOKE_FIXED_TIMESTEP="1", MC2_SIM_SPEED="4",
               MC2_DIAG_TAGS="SOAK,LOGISTICS,MISSION_OBJECTIVES,MISSION_VERDICT,BUILD,DEVICE,"
                   + env.get("MC2_DIAG_TAGS", ""))
    if env.get("MC2_BOOT_TO_SCREEN") == "loadgame":
        env.pop("MC2_BOOT_TO_BAY", None)
    log = out / "playthrough.log"
    with log.open("w", encoding="utf-8") as stream:
        proc = nofocus.spawn([str(exe)], cwd=str(deploy), env=env, stdout=stream,
                             stderr=stream, show_window=True, small_window=False)
        try:
            with log.open(encoding="utf-8", errors="replace") as reader:
                deadline = time.monotonic() + 7000
                capture_stages = {}
                beat = LeaseBeat()
                while proc.poll() is None and time.monotonic() < deadline:
                    beat()
                    line = reader.readline()
                    if not line:
                        time.sleep(0.2)
                        continue
                    if not receipt.feed(line):
                        break
                    command = playthrough_capture(receipt.mission, line, capture_stages)
                    if command:
                        commands.write_text(command)
                for line in reader:
                    receipt.feed(line)
            if receipt.pending:
                receipt.record("BLOCKED", "natural win observed; logistics advance not observed")
            elif not receipt.rows or receipt.rows[-1][1] != receipt.mission:
                receipt.record("CRASH" if proc.poll() not in (None, 0) else "BLOCKED",
                               f"process exit code={proc.poll()}; process exited or campaign watchdog expired; "
                               "see playthrough.log and install crashes/")
        finally:
            if proc.poll() is None:
                proc.kill()
            proc.wait()
    shots = deploy / "dev_shell_out"
    for row in receipt.rows:
        source = shots / ("play_" + row[1] + ".tga")
        if row[2] == "WON" and source.exists():
            shutil.copy2(source, out / source.name)
    return 0 if receipt.rows and all(row[2] == "WON" for row in receipt.rows) else 1

def main():
    args = sys.argv[1:]
    flags = {a for a in args if a in ("--shots", "--salvage", "--liveness", "--allow-owner-install")}
    out_dir = None
    sim_speed = 1   # headless already runs uncapped; sim-speed only helps windowed runs
    if "--sim-speed" in args:
        i = args.index("--sim-speed")
        sim_speed = int(args[i + 1])
        if not 1 <= sim_speed <= 4:
            sys.exit('sweep_campaign: --sim-speed must be 1-4 (got %d)' % sim_speed)
        del args[i:i + 2]
    if "--out" in args:
        i = args.index("--out")
        out_dir = args[i + 1]
        del args[i:i + 2]
    options_cfg = None
    if "--options-cfg" in args:   # seed the private save dir's options.cfg (the engine reads it there), e.g. the owner's MODS selection
        i = args.index("--options-cfg")
        options_cfg = args[i + 1]
        del args[i:i + 2]
    args = [a for a in args if a not in flags]
    name = args[0]
    secs = int(args[1]) if len(args) > 1 else 300
    if len(args) < 3:
        sys.exit("sweep_campaign: deploy_dir is required (use your own D:/mc2-installs/<lane>); there is no default install")  # drive-path: ok PC path in user-facing help
    deploy = args[2]
    if re.search(r"mc2-win64-v0\.4|owner-test", deploy.replace("\\", "/")) and "--allow-owner-install" not in flags:
        sys.exit("sweep_campaign: refusing the owner install %s (pass --allow-owner-install to override)" % deploy)
    cfg = resolve(deploy, name)
    exe = os.path.join(deploy, "mc2.exe")
    tag = re.sub(r"[^A-Za-z0-9]", "_", name)[:20]
    outp = os.path.join(deploy, f"sweep_{tag}_out.txt")
    errp = os.path.join(deploy, f"sweep_{tag}_err.txt")

    env = os.environ.copy()
    for k in ("MC2_ACTIVE_MOD", "MC2_MOD_DEPS", "MC2_BOOT_TO_BAY"):
        env.pop(k, None)
    if sim_speed > 1:   # N fixed 1/30 s steps per drawn frame (needs the fixed-step clock)
        env["MC2_SMOKE_FIXED_TIMESTEP"] = "1"
        env["MC2_SIM_SPEED"] = str(sim_speed)
    if cfg["active_mod"]:
        env["MC2_ACTIVE_MOD"] = cfg["active_mod"]
        env["MC2_MOD_DEPS"]   = cfg["mc2_mod_deps_string"]
    env["MC2_BOOT_TO_BAY"] = cfg["fit"]
    env.update({
        "MC2_SOAK_AUTOWIN": "1", "MC2_SOAK_WIN_AFTER_SEC": "3",
        "MC2_MENU_CANARY_SKIP_INTRO": "1", "MC2_LOG": "1",
        "MC2_SOAK_AUTO_PURCHASE": "1", "MC2_SOAK_KILL_ENEMY": "1",
        "MC2_SOAK_PILOT_PROMOTE": "1", "MC2_SOAK_CHECK_SCREENS": "1",
        "MC2_SOAK_LANCE_RANDOM": "1", "MC2_BRIDGE_MOVER_STATE": "1",
        "MC2_DEBUG_STATE_DUMP": "1", "MC2_DIAG_TAGS": os.environ.get("MC2_DIAG_TAGS", "LOGISTICS"),
        # VERIFY-INTEGRITY-3: engine-side cursor release (commit f0c07b87).
        # NOT MC2_SMOKE_MODE -- that changes game behaviour (skips movies,
        # pins the RNG seed) and would alter what this soak actually exercises.
        "MC2_NO_CURSOR_GRAB": "1",
    })
    if "--liveness" in flags:   # AI/movement sample: enemies alive, 40 s before auto-win (default walk kills them at 3 s)
        env["MC2_SOAK_WIN_AFTER_SEC"] = "40"
        env.pop("MC2_SOAK_KILL_ENEMY", None)
        env["MC2_FIXTURE_ORDER_LIVENESS"] = "1"   # player advance: attack order at 0.2, move at 0.5 of the window, so idle enemies get provoked
    if "--salvage" in flags:
        env["MC2_SOAK_SALVAGE_TRADEMOVER"] = "1"
    if "--shots" in flags:
        env.update({"MC2_SHOT_RESULTS": "1", "MC2_DEV_SHELL": "1", "MC2_NO_LAUNCHER": "1"})
    # Private save dir (engine MC2_SAVE_DIR): the walk completes missions and writes after_mission_*.fit; it must never touch the player's
    # savegame folder, which concurrent gate rows (player-path) watch.
    save_dir = os.path.join(deploy, f"sweep_{tag}_savegame")
    shutil.rmtree(save_dir, ignore_errors=True)
    os.makedirs(save_dir, exist_ok=True)
    if options_cfg:
        shutil.copyfile(options_cfg, os.path.join(save_dir, "options.cfg"))
    env["MC2_SAVE_DIR"] = save_dir
    crash_before = newest_crash(deploy)
    shot_dir = os.path.join(deploy, "dev_shell_out")
    t0 = time.time()
    with open(outp, "w") as fo, open(errp, "w") as fe:
        p = nofocus.spawn([exe], cwd=deploy, stdout=fo, stderr=fe, env=env)
        try:
            wait_beating(p, secs)
            stopped = False
        except subprocess.TimeoutExpired:
            stopped = stop_game(p)       # False: the game ended by itself at the last moment, its exit code counts

    wall = time.time() - t0
    out = Path(outp).read_text(errors="replace")
    err = Path(errp).read_text(errors="replace")
    missions = len(re.findall(r"\[SOAK\] autowin mission=", out))
    complete = "campaign-complete" in out
    # A lost graphics device prints no FAST-EXIT line: ask the detector that every harness shares.
    log_crash = crash_delta.log_crash(err + "\n" + out)
    bundle = newest_crash(deploy)   # a game stopped inside its crash handler leaves a real bundle but no crash text in its log
    if not log_crash and bundle and bundle != crash_before and crash_delta.real(Path(bundle)):
        log_crash = (crash_delta.real(Path(bundle)), bundle)
    status = "crash" if log_crash else "campaign_complete" if complete else "timeout" if stopped else "exit"
    crash_site = None
    if log_crash:
        cd = newest_crash(deploy)
        crash_txt = Path(cd, "crash.txt") if cd and cd != crash_before else None
        if crash_txt and crash_txt.is_file():
            ct = crash_txt.read_text(errors="replace")
            m = re.search(r"#00 .*?(\w+::\w+|\w+)\s+\(([^)]+)\)", ct)
            fault = re.search(r"(READ|WRITE|EXEC) violation at (0x[0-9A-Fa-f]+)", ct)
            crash_site = {"frame00": m.group(0).strip() if m else "?",
                          "fault": fault.group(0) if fault else "?",
                          "bundle": os.path.basename(cd)}
    hps = re.findall(r"\bhp=([0-9.]+)", out)
    low = sum(1 for h in hps if float(h) < 0.5)
    hp_summary = {"mover_samples": len(hps), "low_hp_lt0.5": low,
                  "min_hp": min((float(h) for h in hps), default=None)}

    summary = {
        "campaign": name,
        "resolver_config": {"active_mod": cfg["active_mod"], "deps": cfg["mc2_mod_deps_string"],
                            "fit": cfg["fit"], "expected_missions": cfg.get("expected_missions")},
        "result": {"missions_completed": missions, "status": status,
                   "crash_site": crash_site, "hp_summary": hp_summary},
    }
    summary["result"]["wall_seconds"] = round(wall, 1)
    summary["result"]["exit_code"] = p.returncode
    summary["result"]["harness_stopped"] = stopped   # True: this sweep ended the game at its time limit, exit_code says nothing
    summary["result"]["log_crash"] = log_crash       # [reason, bundle dir] that the game's log announces, or null
    summary["result"]["missing_tga"] = len(re.findall(r"missing (?:terrain|mask|overlay) tga", err))
    summary["result"]["soak_counts"] = {k: len(re.findall(r"\[SOAK\] " + k, out)) for k in
        ("autowin mission=", "results dismiss screen=salvage", "results dismiss screen=pilot", "salvage-check",
         "salvage-in-loadbay", "salvage-trademover", "pilot-promote", "kill-enemy")}
    summary["result"]["promotions_ok"] = len(re.findall(r"\[SOAK\] pilot-promote .*ok=1", out))
    summary["result"]["autowin_missions"] = re.findall(r"\[SOAK\] autowin mission=(\S+)", out)
    if "--liveness" in flags:
        import campaign_liveness
        summary["result"]["liveness"] = [r["summary"] for r in campaign_liveness.analyse(out)]
    if out_dir:
        os.makedirs(out_dir, exist_ok=True)
        copied = []
        for s_ in glob.glob(os.path.join(shot_dir, "*.tga")):
            if os.path.getmtime(s_) >= t0:
                shutil.copy2(s_, out_dir)
                copied.append(os.path.join(out_dir, os.path.basename(s_)))
        summary["result"]["screenshots"] = sorted(copied)
        for f in (outp, errp):
            shutil.copy2(f, out_dir)
        Path(out_dir, "sweep_summary.json").write_text(json.dumps(summary, indent=2))
    print(json.dumps(summary, indent=2))
    with open(os.path.join(deploy, "crash_catalog.jsonl"), "a") as cat:
        cat.write(json.dumps(summary) + "\n")

if __name__ == "__main__":
    main()
