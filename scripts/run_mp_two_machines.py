#!/usr/bin/env python3
"""Two-machine co-op proof: the laptop hosts through the farm runner, this PC joins; one log names the first failure.

  py -3 scripts/run_mp_two_machines.py --install <PC lane install> --exe build64-ninja/mc2.exe --out <proofs>/two-pc
      [--ticks 9000] [--wall-clock] [--runs 2] [--remove-firewall-rule]

Before the first run the join-checked model and clip set (code/net/session.cpp localSimAsset: data/tgl and
data/anim_overrides, the simDataRow extensions) is hashed on both machines; every file that differs or that only one
side has goes into the one data delta (mp-proof/sim-sync.json + sim-files/), and the laptop job applies it to a
hardlinked copy of its data/ tree (no extra disk) before the host starts.

The laptop hosts because a host needs an inbound firewall rule and this PC gets none. The rule on the laptop
(FIREWALL_RULE, UDP to the port from this PC only) is checked, never added here; --remove-firewall-rule deletes it
after the last run and the log shows that it is gone. Both games are headless and below normal priority.
"""
from __future__ import annotations

import argparse
import hashlib
import inspect
import json
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile
import time
from types import SimpleNamespace

SCRIPTS = Path(__file__).resolve().parent
REPO = SCRIPTS.parent
sys.path.insert(0, str(SCRIPTS))
sys.path.insert(0, str(REPO / "tools" / "farm"))
import console_child  # noqa: E402
from smoke_lib.paths import SCRATCH_ROOT  # noqa: E402

FARM = REPO / "tools" / "farm" / "host.py"
FARM_ROOT = "C:/mc2farm"  # drive-path: ok the laptop farm root (tools/farm/host.py ROOT), a path on the laptop
LAPTOP_PYTHON = "C:/Users/Kaitlyn/AppData/Local/Python/bin/python.exe"  # drive-path: ok the farm user's interpreter on the laptop (host.py remote_python)
FIREWALL_RULE = "mc2-mp-test-1222"
WHOSE_MC2 = Path(os.environ.get("MC2_OPS_DIR") or "A:/Games/mc2-ops") / "whose_mc2.py"  # drive-path: ok the ops checkout
OPTIONS = ("Difficulty", "UnlimitedAmmo")
# The proof driver and everything it may import (smoke_lib imports top-level helpers lazily, e.g. build_tokens);
# the laptop's own harness copy is older than this branch.
DELTA_GLOB = "*.py"
SYNC_FILE = "mp-proof/sim-sync.json"
SYNC_FILES = "mp-proof/sim-files"


def pak_parts(root):
    """The loose-rung packs in engine mount order (mclib/vfs_index.cpp mountParts): earlier parts win."""
    from pathlib import Path
    parts = []
    for stem in ("extras", "loose"):
        pak, part = Path(root) / "paks" / f"{stem}.mc2pak", 2
        while pak.is_file():
            parts.append(pak)
            pak, part = Path(root) / "paks" / f"{stem}-{part}.mc2pak", part + 1
    return parts


def sim_set(root):
    """{key: sha256} of the effective join-checked model/clip set of an install: loose disk files win over
    paks/extras*.mc2pak, which win over paks/loose*.mc2pak; within a stem the first-mounted part wins (mclib/vfs_index.cpp).
    Mods are not modelled: the MP proof mounts none (run_mp_loopback_proof.py peer_start). Stdlib only: it also runs on the laptop."""
    import hashlib
    import os
    import zipfile
    from pathlib import Path
    rows = {"data/tgl/": {"ini", "tgl", "agl", "ase", "glb", "fbx", "bin", "json"}, "data/anim_overrides/": {"json", "ase", "agl"}}

    def wanted(key):
        return "." in key and any(key.startswith(d) and key.rsplit(".", 1)[1] in e for d, e in rows.items())
    root, found = Path(root), {}
    for pak in pak_parts(root):
        with zipfile.ZipFile(pak) as archive:
            for info in archive.infolist():
                if wanted(info.filename.lower()) and info.filename.lower() not in found:
                    found[info.filename.lower()] = hashlib.sha256(archive.read(info)).hexdigest()
    for directory in rows:
        for folder, _, names in os.walk(root / directory):
            for name in names:
                path = Path(folder) / name
                key = path.relative_to(root).as_posix().lower()
                if wanted(key):
                    found[key] = hashlib.sha256(path.read_bytes()).hexdigest()
    return found


def sim_set_code(root: str) -> str:
    """Self-contained Python that prints sim_set(root) as JSON on the laptop (host.py remote_python)."""
    return "\n".join(["import json", inspect.getsource(pak_parts), inspect.getsource(sim_set),
                      f"print(json.dumps(sim_set({root!r})))"])


def sync_plan(pc: dict, laptop: dict) -> dict:
    """What the laptop's copy needs to equal this PC's set: PC bytes for every differing or missing key, removal of the rest.
    `expected` is the PC set: the job checks its copy against it before the host starts."""
    return dict(replace=sorted(key for key, digest in pc.items() if laptop.get(key) != digest),
                remove=sorted(set(laptop) - set(pc)), expected=dict(sorted(pc.items())))


def read_member(install: Path, key: str) -> bytes:
    """The effective bytes of `key` (same precedence as sim_set)."""
    if (install / key).is_file():
        return (install / key).read_bytes()
    import zipfile
    for pak in pak_parts(install):
        with zipfile.ZipFile(pak) as archive:
            for info in archive.infolist():
                if info.filename.lower() == key:
                    return archive.read(info)
    raise FileNotFoundError(key)


def safe_sync_key(key: str) -> bool:
    parts = key.split("/")
    return (key.startswith(("data/tgl/", "data/anim_overrides/")) and "" not in parts and not {".", ".."} & set(parts)
            and ":" not in key and "\\" not in key)


def apply_sim_sync(root: Path, farm_work: Path = Path(FARM_ROOT) / "work") -> list[str]:
    """Laptop job side: rebuild {root}/data as hardlinks of the seeded tree minus the planned keys, then add the sent files.
    Hardlinks cost no disk (a copy of data/ is 10.8 GB) and the farm's cleanup deletes them without touching the seed."""
    plan_path = root / SYNC_FILE
    if not plan_path.is_file():
        return ["sim sync: no plan"]
    plan = json.loads(plan_path.read_text(encoding="utf-8"))
    remove, replace = set(plan["remove"]), set(plan["replace"])
    if not remove and not replace:
        return ["sim sync: both sets equal, nothing to change"]
    if root.resolve().parent != farm_work.resolve():
        raise SystemExit(f"sim sync: refusing to edit {root}: not a farm job tree")
    bad = sorted(key for key in remove | replace if not safe_sync_key(key))
    if bad:
        raise SystemExit(f"sim sync: unsafe key {bad[0]}")
    data = root / "data"
    if data.is_junction():
        source = Path(os.readlink(data))
        os.rmdir(data)  # removes the junction only
        for folder, _, names in os.walk(source):
            target = data / Path(folder).relative_to(source)
            target.mkdir(parents=True, exist_ok=True)
            for name in names:
                if (target / name).relative_to(root).as_posix().lower() not in remove | replace:
                    os.link(Path(folder) / name, target / name)
    else:
        for key in remove | replace:
            (root / key).unlink(missing_ok=True)  # unlinking a hardlink never changes the seeded copy
    for key in sorted(replace):
        (root / key).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(root / SYNC_FILES / key, root / key)
    # A key held in a pak cannot be removed or shadowed from data/ (the pak is the seed's): check what the engine will see.
    if "expected" in plan:
        now = sim_set(root)
        wrong = sorted(key for key in set(now) | set(plan["expected"]) if now.get(key) != plan["expected"].get(key))
        if wrong:
            raise SystemExit(f"sim sync: {len(wrong)} join-checked files still differ from the joining PC (held in a pak; "
                             f"needs host.py reseed): {', '.join(wrong[:10])}")
    return [f"sim sync: removed {key}" for key in sorted(remove)] + [f"sim sync: replaced {key}" for key in sorted(replace)]


def laptop_host(argv: list[str]) -> int:
    """Farm job entry: --laptop-host ROOT -- <run_mp_loopback_proof.py arguments>."""
    root, rest = Path(argv[0]), argv[argv.index("--") + 1:]
    for line in apply_sim_sync(root):
        print(line, flush=True)
    # background-launch: allow run_mp_loopback_proof.py is the harness; it launches the game headless through nofocus.spawn
    return subprocess.run([sys.executable, str(SCRIPTS / "run_mp_loopback_proof.py"), *rest],
                          **console_child.child_kwargs()).returncode


def read_hashes(path: Path) -> dict[int, tuple[str, ...]]:
    rows = {}
    if path.exists():
        for line in path.read_text(encoding="utf-8", errors="replace").splitlines():
            fields = line.split()
            if fields[:1] == ["H"] and len(fields) == 7:
                rows[int(fields[1])] = tuple(fields[2:])
    return rows


def last_line(path: Path, needle=lambda line: True) -> str:
    if not path.exists():
        return "(no file)"
    lines = [line.strip() for line in path.read_text(encoding="utf-8", errors="replace").splitlines() if line.strip() and needle(line)]
    return lines[-1] if lines else "(empty)"


GRACEFUL_END = ("STOP MP peer disconnected", "STOP MP peer stalled")


def first_failure(host: Path, client: Path, ticks: int, rcs: dict, wall_clock: bool = False) -> str | None:
    """The first thing that went wrong across both peers, as 'step, side, exact line'; None for `ticks` equal steps.
    At the normal clock both games run for a duration, so the peer that ends second stops with GRACEFUL_END and rc 3
    after `ticks` steps; as in run_mp_loopback_proof.py run_pair that is the end of the match, not a failure."""
    sides = {"host": host, "client": client}
    for side, peer in sides.items():
        if not (peer / "session.trace").exists():
            return f"start, {side}, no session.trace; last stderr line: {last_line(peer / 'stderr.log')}"
    traces = {side: (peer / "session.trace").read_text(encoding="utf-8", errors="replace").splitlines() for side, peer in sides.items()}
    if "LISTENING" not in traces["host"]:
        return f"listen, host, never LISTENING; last trace line: {last_line(host / 'session.trace')}"
    hashes = {side: read_hashes(peer / "session.trace") for side, peer in sides.items()}
    stops, ended = [], set()
    for side, lines in traces.items():
        step = 0
        for line in lines:
            if line.startswith("H "):
                step = int(line.split()[1])
            elif line.startswith(("STOP ", "[MP_DESYNC]")):
                if wall_clock and step >= ticks and line.strip() in GRACEFUL_END:
                    ended.add(side)
                else:
                    stops.append((step + 1, side, line.strip()))
                break
    common = min(len(hashes["host"]), len(hashes["client"]))
    for step in range(1, common + 1):
        if hashes["host"].get(step) != hashes["client"].get(step):
            if stops and stops[0][0] <= step:
                break
            return (f"step {step}, both, checksums differ: host={' '.join(hashes['host'].get(step, ('missing',)))} "
                    f"client={' '.join(hashes['client'].get(step, ('missing',)))}")
    if stops:
        step, side, line = min(stops)
        return f"step {step}, {side}, {line}"
    for side in sides:
        if len(hashes[side]) < ticks:
            step = len(hashes[side]) + 1
            return f"step {step}, {side}, trace ends at step {step - 1}; last stderr line: {last_line(sides[side] / 'stderr.log')}"
    for side, rc in rcs.items():
        if rc != 0 and not (rc == 3 and side in ended):
            return f"exit, {side}, rc={rc}; last stderr line: {last_line(sides[side] / 'stderr.log')}"
    return None


def role_failure(rc_launcher, rc_job, pc_result: Path, laptop_result: Path) -> str | None:
    """Matching traces are not enough: each machine's role harness must also say PASS (12-22 tip review: a role that
    failed its own checks, e.g. 'engine shutdown incomplete', exited 1 and the run still read PASS)."""
    for side, rc, what in (("client", rc_launcher, "PC launcher"), ("host", rc_job, "farm job")):
        if rc != 0:
            return f"role, {side}, {what} rc={rc}"
    for side, path in (("client", pc_result), ("host", laptop_result)):
        try:
            verdict = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            return f"role, {side}, no role verdict ({path} missing or unreadable)"
        if verdict.get("result") != "PASS":
            return f"role, {side}, {'; '.join(run.get('error', '?') for run in verdict.get('runs', [])) or verdict.get('result')}"
    return None


def note_progress(progress: list, step: int, now: float) -> None:
    """Sample the client's pace only when its step advances: the teardown after the last step is not simulation time."""
    if step and (not progress or step > progress[-1][0]):
        progress.append((step, now))


def pace(progress: list) -> dict:
    if len(progress) > 1 and progress[-1][1] > progress[0][1]:
        (s0, t0), (s1, t1) = progress[0], progress[-1]
        return dict(rate=round((s1 - s0) / (t1 - t0), 2), trace_seconds=round(t1 - t0, 1))
    return {}


def options_values(text: str) -> dict:
    found = dict.fromkeys(OPTIONS, "missing")
    for line in text.splitlines():
        match = re.match(r"\s*\w+\s+(\w+)\s*=\s*(\S+)", line)
        if match and match.group(1) in found:
            found[match.group(1)] = match.group(2)
    return found


def render_log(facts: dict, failure: str | None, ticks: int) -> str:
    """The one-page log of one run."""
    lines = [f"MC2 two-machine co-op proof, run {facts.get('run', 1)} ({facts.get('clock', 'fixed step')}), {facts.get('started', '')}",
             f"endpoint {facts.get('endpoint')} host=laptop job {facts.get('job_id')}, client=PC",
             f"exe SHA PC     {facts.get('exe_pc')}", f"exe SHA laptop {facts.get('exe_laptop')}",
             f"CPU PC     {facts.get('cpu_pc')}", f"CPU laptop {facts.get('cpu_laptop')}"]
    for side in ("pc", "laptop"):
        values = facts.get(f"options_{side}") or {}
        lines.append(f"options.cfg {side:<6} " + " ".join(f"{key}={values.get(key, 'unread')}" for key in OPTIONS))
    lines += [f"firewall rule {FIREWALL_RULE}: {facts.get('firewall', 'unchecked')}; laptop network {facts.get('network', 'unchecked')}",
              f"exit codes host={facts.get('rc_host')} client={facts.get('rc_client')}; farm job rc={facts.get('rc_job')}",
              f"steps host={facts.get('steps_host')} client={facts.get('steps_client')}; client {facts.get('rate', 'n/a')} steps/s over "
              f"{facts.get('trace_seconds', 'n/a')} s; run wall {facts.get('wall_seconds')} s",
              f"compare-only: {facts.get('compare', 'NOT RUN')}"]
    lines.append(f"FIRST FAILURE: {failure}" if failure else f"{ticks} equal steps")
    lines += [f"note: {note}" for note in facts.get("notes", [])]
    return "\n".join(lines) + "\n"


def sha256(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


class Laptop:
    def __init__(self, host: str | None):
        import host as farm  # tools/farm/host.py: the one SSH wrapper
        self.farm = farm
        self.args = SimpleNamespace(host=host or os.environ.get("MC2_LAPTOP_HOST") or "Kaitlyn@192.168.68.81",
                                    key=Path(os.environ.get("HOME", str(Path.home()))) / ".ssh/mc2farm_ed25519")

    def ps(self, script: str) -> str:
        return self.farm.remote(self.args, script).strip()

    def cli(self, *argv, timeout=None) -> subprocess.CompletedProcess:
        # background-launch: allow tools/farm/host.py (ssh/scp to the laptop farm); never the game
        return subprocess.run([sys.executable, str(FARM), "--host", self.args.host, *map(str, argv)], text=True,
                              capture_output=True, timeout=timeout, **console_child.child_kwargs(redirected=True))


def firewall_state(laptop: Laptop, address: str) -> tuple[str, str]:
    # netsh exits 1 when no rule matches; that is the answer "absent", not a remote failure.
    rule = laptop.ps(f"netsh advfirewall firewall show rule name={FIREWALL_RULE} verbose | Out-String; exit 0")
    # Only the interface that owns the endpoint address counts: another adapter being Public says nothing about the Wi-Fi.
    network = laptop.ps(f"$i = (Get-NetIPAddress -IPAddress {address} -ErrorAction SilentlyContinue).InterfaceIndex; "
                        "if ($i) { (Get-NetConnectionProfile -InterfaceIndex $i | ForEach-Object { \"$($_.InterfaceAlias)=$($_.NetworkCategory)\" }) -join ',' } "
                        "else { 'no interface owns the endpoint address' }")
    if "No rules match" in rule or FIREWALL_RULE not in rule:
        return "absent", network
    fields = dict(re.findall(r"^(Enabled|Direction|Profiles|RemoteIP|Protocol|LocalPort|Action):\s*(\S+)", rule, re.M))
    return " ".join(f"{key}={value}" for key, value in fields.items()), network


def network_is_public(network: str) -> bool:
    """`network` is "<alias>=<category>" of the endpoint's interface; the approved rule covers the Public profile only."""
    items = network.split(",") if "=" in network else []
    return bool(items) and all(item.rsplit("=", 1)[-1] == "Public" for item in items)


def build_delta(scratch: Path, install: Path, plan: dict) -> Path:
    delta = scratch / "delta"
    target = delta / "mp-proof" / "scripts"
    target.mkdir(parents=True)
    for source in SCRIPTS.glob(DELTA_GLOB):
        shutil.copy2(source, target / source.name)
    shutil.copytree(SCRIPTS / "smoke_lib", target / "smoke_lib", ignore=shutil.ignore_patterns("__pycache__", "tests"))
    model = delta / "mp-proof" / "tools" / "repo_intel"
    model.mkdir(parents=True)
    shutil.copy2(REPO / "tools" / "repo_intel" / "lane_model.py", model / "lane_model.py")
    # Without the gate table the env scrub keeps the farm's own MC2_* names and the strict engine exits 78.
    (delta / "mp-proof" / "Gates").mkdir()
    shutil.copy2(REPO / "Gates" / "gate_table.json", delta / "mp-proof" / "Gates" / "gate_table.json")
    # Never a top-level data/ in the delta: the farm would then copy the laptop's whole data tree per job.
    (delta / SYNC_FILE).write_text(json.dumps(plan, indent=1), encoding="utf-8")
    for key in plan["replace"]:
        (delta / SYNC_FILES / key).parent.mkdir(parents=True, exist_ok=True)
        (delta / SYNC_FILES / key).write_bytes(read_member(install, key))
    return delta


def job_spec(endpoint: str, ticks: int, timeout: int, wall_clock: bool) -> dict:
    env = json.loads((REPO / "tools" / "farm" / "mod-smoke.json").read_text(encoding="utf-8"))["env"]  # private lease paths
    argv = [LAPTOP_PYTHON, "{ROOT}/mp-proof/scripts/run_mp_two_machines.py", "--laptop-host", "{ROOT}", "--",
            "--install", "{ROOT}", "--role", "host",
            "--endpoint", endpoint, "--ticks", str(ticks), "--timeout", str(timeout), "--out", "{RESULT}/mp"]
    return dict(argv=argv + (["--wall-clock"] if wall_clock else []), cwd="{ROOT}", timeout=min(7200, timeout + 600), env=env)


def wait_listening(laptop: Laptop, job_id: str, queue_s: float, listen_s: float) -> str:
    """LISTENING, DONE (the job ended first), QUEUE_TIMEOUT (cancelled unclaimed) or LISTEN_TIMEOUT."""
    trace = f"{FARM_ROOT}/results/{job_id}/mp/session/host/session.trace"
    probe = (f"if (Test-Path {FARM_ROOT}/results/{job_id}/result.json) {{ 'DONE' }} "
             f"elseif ((Test-Path {trace}) -and (Select-String -Quiet -SimpleMatch -Pattern LISTENING -LiteralPath {trace})) {{ 'LISTENING' }} "
             f"elseif (Test-Path {FARM_ROOT}/jobs/{job_id}.running) {{ 'RUNNING' }} else {{ 'QUEUED' }}")
    started, claimed = time.monotonic(), None
    while True:
        state = laptop.ps(probe).splitlines()[-1]
        now = time.monotonic()
        if state in ("LISTENING", "DONE"):
            return state
        if state == "RUNNING" and claimed is None:
            claimed = now
        if claimed is None and now - started > queue_s:
            # host.py wait cancels only a still-unclaimed job.
            if "queue_timeout" in laptop.cli("wait", job_id, "--timeout", "5", "--queue-timeout", "0").stdout:
                return "QUEUE_TIMEOUT"
            claimed = now
        if claimed is not None and now - claimed > listen_s:
            return "LISTEN_TIMEOUT"
        time.sleep(3)


def wait_done(laptop: Laptop, job_id: str, seconds: float) -> bool:
    deadline = time.monotonic() + seconds
    while True:
        if laptop.ps(f"Test-Path {FARM_ROOT}/results/{job_id}/result.json").endswith("True"):
            return True
        if time.monotonic() >= deadline:
            return False
        time.sleep(5)


def stop_job_game(laptop: Laptop, job_id: str) -> str:
    """Stops only the mc2.exe that runs from this job's own work tree on the laptop."""
    return laptop.ps(f"$exe = [IO.Path]::GetFullPath('{FARM_ROOT}/work/{job_id}/mc2.exe'); "
                     "$p = @(Get-Process mc2 -ErrorAction SilentlyContinue | Where-Object { $_.Path -eq $exe }); "
                     "$p | Stop-Process -Force; 'pids=' + (($p | ForEach-Object Id) -join ',')")


def laptop_facts(laptop: Laptop, job_id: str) -> dict:
    work = f"{FARM_ROOT}/work/{job_id}"
    text = laptop.ps(f"(Get-FileHash -Algorithm SHA256 {work}/mc2.exe).Hash; '---'; "
                     f"(Get-CimInstance Win32_Processor | Select-Object -First 1 -ExpandProperty Name); '---'; "
                     f"Get-Content -Raw {work}/options.cfg")
    sha, cpu, options = (text.split("---", 2) + ["", ""])[:3]
    return dict(exe_laptop=sha.strip().lower(), cpu_laptop=cpu.strip(), options_laptop=options_values(options))


def pc_cpu() -> str:
    out = subprocess.run(["powershell", "-NoProfile", "-Command", "(Get-CimInstance Win32_Processor | Select-Object -First 1).Name"],
                         text=True, capture_output=True, **console_child.child_kwargs(redirected=True)).stdout
    return out.strip() or "unknown"


def exit_rc(peer: Path):
    try:
        return json.loads((peer / "exit.json").read_text(encoding="utf-8"))["rc"]
    except (OSError, ValueError, KeyError):
        return None


def one_run(args, laptop: Laptop, delta: Path, job_file: Path, run: int, run_dir: Path) -> tuple[str | None, dict]:
    facts = dict(run=run, clock="normal clock" if args.wall_clock else "fixed step", endpoint=args.endpoint,
                 started=time.strftime("%Y-%m-%d %H:%M:%S"), exe_pc=sha256(args.install / "mc2.exe"), cpu_pc=pc_cpu(),
                 options_pc=options_values((args.install / "options.cfg").read_text(encoding="utf-8", errors="replace")), notes=[])
    facts["firewall"], facts["network"] = firewall_state(laptop, args.endpoint.rsplit(":", 1)[0])
    if facts["firewall"] == "absent" or not network_is_public(facts["network"]):
        return "preflight, host, firewall rule absent or laptop network not Public", facts
    # background-launch: allow the ops whose_mc2.py check; never the game
    whose = subprocess.run([sys.executable, str(WHOSE_MC2)], text=True, capture_output=True, **console_child.child_kwargs(redirected=True))
    if whose.returncode == 3:
        return "preflight, client, owner game running on this PC (whose_mc2 exit 3)", facts
    started = time.monotonic()
    submitted = laptop.cli("submit", "--exe", args.exe, "--data-delta", delta, job_file)
    if submitted.returncode:
        return f"submit, host, {(submitted.stderr.strip().splitlines() or ['no output'])[-1]}", facts
    job_id = facts["job_id"] = submitted.stdout.strip().splitlines()[-1]
    state = wait_listening(laptop, job_id, args.queue_wait, args.listen_wait)
    failure = None
    client = run_dir / "pc" / "session" / "client"
    if state == "LISTENING":
        facts.update(laptop_facts(laptop, job_id))
        log = (run_dir / "pc-launcher.log").open("w", encoding="utf-8")
        # background-launch: allow run_mp_loopback_proof.py is the harness; it launches the game headless through nofocus.spawn
        proc = subprocess.Popen([sys.executable, str(SCRIPTS / "run_mp_loopback_proof.py"), "--install", str(args.install), "--role", "join",
                                 "--endpoint", args.endpoint, "--ticks", str(args.ticks), "--timeout", str(args.timeout),
                                 "--out", str(run_dir / "pc")] + (["--wall-clock"] if args.wall_clock else []),
                                stdout=log, stderr=subprocess.STDOUT, **console_child.child_kwargs(redirected=True))
        progress = []
        while proc.poll() is None:
            note_progress(progress, max(read_hashes(client / "session.trace"), default=0), time.monotonic())
            time.sleep(1)
        log.close()
        # The host has stayed up after its peer left (STOP MP peer disconnected, 12-22): after a grace period stop the
        # one mc2.exe this job started, so the farm turn ends instead of running out its timeout.
        if not wait_done(laptop, job_id, args.host_grace):
            stopped = stop_job_game(laptop, job_id)
            facts["notes"].append(f"host still running {args.host_grace:.0f} s after the client ended; stopped the job's mc2.exe ({stopped})")
        facts.update(pace(progress), rc_launcher=proc.returncode)
    else:
        failure = {"DONE": "listen, host, the farm job ended before LISTENING",
                   "QUEUE_TIMEOUT": f"queue, host, no farm turn within {args.queue_wait:.0f} s (job cancelled)",
                   "LISTEN_TIMEOUT": f"listen, host, no LISTENING within {args.listen_wait:.0f} s of the job start"}[state]
    if state == "QUEUE_TIMEOUT":
        return failure, facts
    waited = laptop.cli("wait", job_id, "--timeout", str(args.timeout + 900))
    try:
        facts["rc_job"] = json.loads(waited.stdout[waited.stdout.index("{"):]).get("returncode")
    except ValueError:
        facts["rc_job"] = None
        facts["notes"].append("farm wait: " + ((waited.stdout + waited.stderr).strip().splitlines() or ["no output"])[-1])
    fetched = laptop.cli("fetch", job_id, run_dir / "laptop")
    if fetched.returncode:
        facts["notes"].append("farm fetch failed: " + fetched.stderr.strip()[-300:])
    facts["wall_seconds"] = round(time.monotonic() - started, 1)
    host = run_dir / "laptop" / job_id / "mp" / "session" / "host"
    for side, source in (("host", host), ("client", client)):
        if source.exists():
            shutil.copytree(source, run_dir / "session" / side, dirs_exist_ok=True)
    facts.update(rc_host=exit_rc(host), rc_client=exit_rc(client), steps_host=len(read_hashes(host / "session.trace")),
                 steps_client=len(read_hashes(client / "session.trace")))
    if state != "LISTENING":
        failure += "; laptop job.log: " + last_line(run_dir / "laptop" / job_id / "job.log")
    if failure is None:
        failure = first_failure(run_dir / "session" / "host", run_dir / "session" / "client", args.ticks,
                                {"host": facts["rc_host"], "client": facts["rc_client"]}, args.wall_clock)
    if failure is None and args.wall_clock and not 28.5 <= facts.get("rate", 0) <= 31.5:
        failure = f"pace, client, {facts.get('rate', 'no')} steps/s at the normal clock (30 Hz +/-5% required)"
    if (run_dir / "session" / "host").exists() and (run_dir / "session" / "client").exists():
        # background-launch: allow run_mp_loopback_proof.py --compare-only reads traces; it launches nothing
        compared = subprocess.run([sys.executable, str(SCRIPTS / "run_mp_loopback_proof.py"), "--install", str(args.install), "--compare-only",
                                   "--ticks", str(args.ticks), "--out", str(run_dir)] + (["--wall-clock"] if args.wall_clock else []),
                                  text=True, capture_output=True, **console_child.child_kwargs(redirected=True))
        try:
            verdict = json.loads(compared.stdout.strip().splitlines()[-1])
            facts["compare"] = verdict["result"] + ("" if verdict["result"] == "PASS" else ": " + verdict["runs"][0].get("error", ""))
        except (ValueError, IndexError, KeyError):
            facts["compare"] = f"rc={compared.returncode} {compared.stderr.strip()[-300:]}"
        if failure is None and not facts["compare"].startswith("PASS"):
            failure = f"compare, both, {facts['compare']}"
    if failure is None:
        failure = role_failure(facts.get("rc_launcher"), facts.get("rc_job"), run_dir / "pc" / "result.json",
                               run_dir / "laptop" / job_id / "mp" / "result.json")
    if failure is None and facts["exe_pc"] != facts.get("exe_laptop"):
        failure = "preflight, both, the exe SHA differs between the machines"
    return failure, facts


def parser():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--install", required=True, type=Path, help="this PC's lane install (the joining peer)")
    ap.add_argument("--exe", required=True, type=Path, help="build-tree mc2.exe the farm sends; must equal the install's exe")
    ap.add_argument("--out", required=True, type=Path)
    ap.add_argument("--endpoint", default="192.168.68.81:23460", help="the laptop's numeric IPv4:port")
    ap.add_argument("--laptop", help="ssh user@host (default MC2_LAPTOP_HOST)")
    ap.add_argument("--ticks", type=int, default=9000)
    ap.add_argument("--timeout", type=int, default=2400, help="wall seconds per peer")
    ap.add_argument("--wall-clock", action="store_true", help="normal clock: --ticks / 30 real seconds")
    ap.add_argument("--runs", type=int, default=1)
    ap.add_argument("--queue-wait", type=float, default=1200, help="seconds to wait for a farm turn")
    ap.add_argument("--listen-wait", type=float, default=600, help="seconds from the job start to LISTENING")
    ap.add_argument("--host-grace", type=float, default=180, help="seconds the host may run on after the client ended")
    ap.add_argument("--remove-firewall-rule", action="store_true", help=f"delete {FIREWALL_RULE} on the laptop after the last run")
    return ap


def main(argv=None) -> int:
    argv = sys.argv[1:] if argv is None else argv
    if argv[:1] == ["--laptop-host"]:
        return laptop_host(argv[1:])
    args = parser().parse_args(argv)
    args.install, args.out, args.exe = args.install.resolve(), args.out.resolve(), args.exe.resolve()
    if sha256(args.exe) != sha256(args.install / "mc2.exe"):
        print("run_mp_two_machines: --exe differs from the install's mc2.exe; deploy first", file=sys.stderr)
        return 2
    args.out.mkdir(parents=True, exist_ok=False)
    laptop = Laptop(args.laptop)
    scratch = Path(tempfile.mkdtemp(prefix="mp-two-machines-", dir=SCRATCH_ROOT))
    report, failures = [], []
    try:
        pc_set = sim_set(args.install)
        laptop_set = json.loads(laptop.farm.remote_python(laptop.args, sim_set_code(FARM_ROOT + "/install")).splitlines()[-1])
        plan = sync_plan(pc_set, laptop_set)
        report.append(f"join-checked set: PC {len(pc_set)} files, laptop {len(laptop_set)}; plan: send {len(plan['replace'])} "
                      f"({', '.join(plan['replace']) or 'none'}), remove from the laptop job copy {len(plan['remove'])} "
                      f"({', '.join(plan['remove']) or 'none'}); the job checks its copy equals the PC set before the host starts\n")
        delta = build_delta(scratch, args.install, plan)
        job_file = scratch / "job.json"
        job_file.write_text(json.dumps(job_spec(args.endpoint, args.ticks, args.timeout, args.wall_clock), indent=2), encoding="utf-8")
        for run in range(1, args.runs + 1):
            run_dir = args.out / f"run{run}"
            run_dir.mkdir()
            failure, facts = one_run(args, laptop, delta, job_file, run, run_dir)
            (run_dir / "facts.json").write_text(json.dumps(facts, indent=2), encoding="utf-8")
            report.append(render_log(facts, failure, args.ticks))
            failures.append(failure)
            (args.out / "LOG.txt").write_text("\n".join(report), encoding="utf-8")
            if failure:
                break
    finally:
        if args.remove_firewall_rule:
            deleted = laptop.ps(f"netsh advfirewall firewall delete rule name={FIREWALL_RULE} | Out-String; exit 0")
            state, _ = firewall_state(laptop, args.endpoint.rsplit(":", 1)[0])
            report.append(f"firewall rule {FIREWALL_RULE} delete: {' '.join(deleted.split())}; now: {state}\n")
            (args.out / "LOG.txt").write_text("\n".join(report), encoding="utf-8")
        shutil.rmtree(scratch, ignore_errors=True)
    print("".join(report))
    return 0 if failures and not any(failures) else 1


if __name__ == "__main__":
    raise SystemExit(main())
