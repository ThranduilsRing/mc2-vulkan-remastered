"""Box build semaphore (box_run BUILD_SEM), client tie and the box_health build-queue report. Fakes only; nothing touches the box."""
from pathlib import Path
import re
import shutil
import subprocess
import sys

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
sys.path.insert(0, str(ROOT / "tools" / "box"))
sys.path.insert(0, str(ROOT / "tools" / "box" / "filler"))
import types
try:
    import fcntl  # noqa: F401
except ImportError:
    sys.modules["fcntl"] = types.ModuleType("fcntl")   # run_job is a Linux script; a stub lets its pure helpers be tested
import box_run
import box_health
import box_health_remote as bhr
import box_supervisor as sup
sys.path.append(str(ROOT / "scripts"))
import console_child  # noqa: E402  (no console window for the bash children)

BASH = shutil.which("bash") or "bash"
needs_live_box = pytest.mark.skipif(box_run.box_retired(), reason="the box is retired (BOX retired=1): bash lock-library timing tests only cover the retired box and are load-sensitive on the PC")


def run_sem(tmp_path, body, cpus="8-35", extra_env=None, timeout=60):
    script = tmp_path / "t.sh"
    script.write_text("set -u\nBR=lane-a\n" + box_run.BUILD_SEM + body, newline="\n")
    env = {"MC2_BOX_BUILDQ": str(tmp_path / "q").replace("\\", "/"), "BUILD_CPUS": cpus, "MC2_BOX_BUILDQ_POLL": "0.2", "PATH": __import__("os").environ["PATH"]}
    env.update(extra_env or {})
    return subprocess.run([BASH, str(script)], capture_output=True, text=True, timeout=timeout, env=env,
                          **console_child.child_kwargs(redirected=True))


BOX_MAP = {"BUILD_JOBS": "16", "BUILDS": "2", "GPU_SLOTS": "2", "GPU0_CPUS": "0-1", "GPU1_CPUS": "2-3", "GPU2_CPUS": "4-5", "GPU3_CPUS": "6-7"}   # the live box map (tools/box/cores.env)


def test_j_is_the_box_wide_width_split_over_the_builds_never_the_thread_count(tmp_path):
    # R1: before, BUILD_CPUS=16-63 with quota 30 gave EVERY build -j30: two builds = 60 compiles on a 30.72 CPU quota
    r = run_sem(tmp_path, 'echo "J=$(bq_j "$BUILD_CPUS")"; echo "N=$(( $(bq_j) * BUILDS ))"', cpus="8-31,40-63",
                extra_env=dict(BOX_MAP, MC2_BOX_QUOTA_CPUS="30"))
    assert "J=8" in r.stdout and "N=16" in r.stdout, r.stdout + r.stderr          # BUILDS x j == BUILD_JOBS: never more than the budget


def test_builds_times_j_never_exceeds_build_jobs_nor_the_quota_budget(tmp_path):
    for quota, builds, jobs, want_j in (("30", "2", "16", 8), ("30", "1", "16", 16), ("40", "2", "16", 8), ("19", "2", "16", 3), ("9999", "2", "16", 8), ("12", "2", "16", 1)):
        env = dict(BOX_MAP, BUILDS=builds, BUILD_JOBS=jobs, MC2_BOX_QUOTA_CPUS=quota)
        r = run_sem(tmp_path, 'echo "J=$(bq_j)"', cpus="8-31,40-63", extra_env=env)
        j = int(r.stdout.split("J=")[1].split()[0])
        assert j == want_j, (quota, builds, jobs, r.stdout, r.stderr)
        assert int(builds) * j <= max(int(jobs), int(builds)), (quota, builds, jobs, j)     # the sum of -j is within BUILD_JOBS
        if int(quota) < 100:                                                                   # and within quota - games(10) - infra(3), floor 1 per build
            assert int(builds) * j <= max(int(quota) - 13, int(builds)), (quota, builds, jobs, j)
    # an old cores.env without BUILD_JOBS: the quota budget alone, still never the thread count (48)
    r = run_sem(tmp_path, 'echo "J=$(bq_j)"', cpus="16-63", extra_env={"MC2_BOX_QUOTA_CPUS": "30", "BUILDS": "2", "GPU_SLOTS": "2", "MC2_BOX_NGPU": "4"})
    assert int(r.stdout.split("J=")[1].split()[0]) <= 8, r.stdout + r.stderr


QUEUE = r'''
mkdir -p "$BQ"
echo $$ > "$BQ/0100.running1.$$"                 # a build already running (class 0)
echo $$ > "$BQ/2101.lane-w1.$$"                  # two lane builds waiting
echo $$ > "$BQ/2102.lane-w2.$$"
'''


@needs_live_box
def test_a_merge_ticket_queued_after_two_lane_tickets_is_granted_first(tmp_path):
    # R10: before, the queue was plain FIFO: a merge build waited behind every lane build
    tail = 'bq_acquire; echo "TK=$(basename "$TK")"; ls "$BQ" | cut -d. -f2 | tr "\\n" " "'
    queue = QUEUE + '(sleep 3; rm "$BQ/0100.running1.$$") &\n'
    r = run_sem(tmp_path, queue + tail, extra_env=dict(BOX_MAP, MC2_BOX_GATE="1", MC2_BOX_QUOTA_CPUS="30"))
    assert "waiting: position 1, holder running1" in r.stdout, r.stdout + r.stderr
    assert "build slot granted (n=2) -j16" in r.stdout and "TK=0" in r.stdout, r.stdout + r.stderr
    (tmp_path / "x").mkdir()
    lane = 'echo $$ > "$BQ/2999.lane-new.$$"; bq_scan "2999.lane-new.$$"; echo "LANE-POS=$QPOS"'
    r = run_sem(tmp_path / "x", QUEUE + lane, extra_env={"MC2_BOX_BUILDS": "2"})
    assert "LANE-POS=4" in r.stdout, r.stdout + r.stderr   # the same queue seen by a lane row: behind the running build and both older lane tickets (4 > n=2: it waits)


def test_a_waiting_merge_ticket_never_jumps_a_running_build(tmp_path):
    merge = 'echo $$ > "$BQ/1200.merge.$$"; bq_scan "1200.merge.$$"; echo "MERGE-POS=$QPOS HOLDER=$QHOLD"'
    r = run_sem(tmp_path, QUEUE + merge, extra_env={"MC2_BOX_BUILDS": "1"})
    assert "MERGE-POS=2 HOLDER=0100.running1." in r.stdout, r.stdout + r.stderr   # behind the running build (class 0), ahead of the lane tickets


def _filler_yields(tmp_path, ticket):
    worker = (ROOT / "tools/box/filler/worker.sh").read_text()
    check = worker[worker.index("merge_pending()"):worker.index("one_job()")]
    body = check + 'Q="${BQ%/*}/build.queue"; mkdir -p "$Q"; echo $$ > "$Q/' + ticket + '"; merge_pending "${BQ%/*}"'
    return run_sem(tmp_path, body).returncode == 0


def test_filler_yields_to_a_merge_ticket(tmp_path):
    assert _filler_yields(tmp_path, "10000000000000000001.merge-x.$$.merge")        # class 1 + 19-digit ns


def test_filler_ignores_an_old_clients_classless_ticket(tmp_path):
    # old clients write <19-digit ns>.<lane>.<pid>: it starts with 1 but is a lane build, not a merge
    assert not _filler_yields(tmp_path, "1796935486701660887.box-lane-04.$$")


def test_every_ninja_in_the_remote_half_runs_after_a_build_ticket():
    # R8: the PRE builds, scripted-moves and unit rows are ninja builds outside the queue unless they take a ticket
    rs = box_run.REMOTE
    for marker in ("PRE-BUILD FAILED",):
        assert marker in rs
    i = rs.index('if [ -n "$PRE" ]; then')
    assert "bq_acquire" in rs[i:i + 200] and "bq_release" in rs[i:i + 600]
    assert "unit|unit-san|scripted-moves) bq_acquire" in rs and "unit|unit-san|scripted-moves) bq_unguard; bq_release" in rs
    assert "lint|cpu:*|sh:*|determinism:*|saveload*) cr_acquire" in rs and "lint|cpu:*|sh:*|determinism:*|saveload*) cr_release" in rs
    # every row that runs ninja in its command is one of: build_install (ticket), PRE, unit, unit-san, scripted-moves
    import re
    for m in re.finditer(r"^\s+([a-z-]+(?:\|[a-z:*-]+)*)\)\s.*ninja -C", rs, re.M):
        assert m.group(1).split("|")[0] in ("unit", "unit-san", "scripted-moves", "toy:*", "scene:*", "toyfx:*", "syncval:canary"), m.group(0)[:80]


def test_fifo_queue_prints_position_and_holder_then_grants_when_the_holder_dies(tmp_path):
    body = r'''
mkdir -p "$BQ"
sleep 30 & H=$!
echo $H > "$BQ/0000000000000000001.holder.$H"
echo 999999 > "$BQ/0000000000000000000.deadlane.999999"     # dead pid: pruned, never counted
eval "$(declare -f bq_waiting_line | sed '1s/bq_waiting_line/bq_report_waiting/')"
bq_waiting_line() { bq_report_waiting "$@"; kill $H; wait $H 2>/dev/null || :; }
bq_acquire
echo "after-grant:$(ls "$BQ" | wc -l)"
bq_release
'''
    r = run_sem(tmp_path, body)
    assert "[box_run] waiting: position 1, holder holder since " in r.stdout, r.stdout + r.stderr
    assert "build slot granted" in r.stdout
    assert r.stdout.index("waiting") < r.stdout.index("granted")
    assert "reclaimed stale build ticket 0000000000000000000.deadlane.999999" in r.stdout   # the dead-pid ticket is reclaimed and announced
    assert "after-grant:1" in r.stdout          # only our own ticket remained (holder died, dead ticket pruned)


def test_second_waiter_stays_behind_the_first(tmp_path):
    body = r'''
mkdir -p "$BQ"
sleep 30 & H=$!; sleep 30 & W=$!
echo $H > "$BQ/0000000000000000001.holder.$H"
echo $W > "$BQ/0000000000000000002.earlier.$W"
eval "$(declare -f bq_waiting_line | sed '1s/bq_waiting_line/bq_report_waiting/')"
bq_waiting_line() { bq_report_waiting "$@"; kill $H $W; wait $H $W 2>/dev/null || :; }
bq_acquire
'''
    r = run_sem(tmp_path, body)
    assert "waiting: position 2, holder holder since " in r.stdout, r.stdout + r.stderr


def test_remote_script_uses_the_semaphore_and_client_tie():
    rs = box_run.REMOTE
    assert "#@@CLIENT_TIE@@" not in rs and "#@@BUILD_SEM_USE@@" not in rs and "#@@FRESH_FN@@" not in rs
    assert "bq_acquire" in rs and "bq_release" in rs and "-j$BUILD_J mc2" in rs and "-j16" not in rs and "-j$BUILD_J -k 0" in rs and "32-63" not in rs
    assert '[ -z "${BOX_JOB:-}" ]' in rs and 'kill -0 "$_pp"' in rs and "grep -q '^sshd'" in rs
    assert subprocess.run([BASH, "-n"], input=rs.encode(), capture_output=True, **console_child.child_kwargs(redirected=True)).returncode == 0
    # the lane trap releases a held ticket on any exit
    assert '[ -n "${TK:-}" ] && rm -f "$TK"' in rs


def fake_proc(root, pid, cmd, ppid):
    d = root / str(pid)
    d.mkdir(parents=True)
    (d / "cmdline").write_bytes(cmd.replace(" ", "\0").encode())
    (d / "stat").write_text(f"{pid} (bash) S {ppid} 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0 0\n")


def test_health_reports_holders_waiters_and_orphans(tmp_path, monkeypatch):
    proc, q, cg = tmp_path / "proc", tmp_path / "q", tmp_path / "cg"
    for d in (proc, q, cg):
        d.mkdir()
    (cg / "cpu.max").write_text("1730000 100000\n")
    fake_proc(proc, 10, "bash /workspace/lanes/.box_lane_holder.sh 0 holder", 500)
    fake_proc(proc, 11, "bash /workspace/lanes/.box_lane_waiter.sh 0 waiter", 500)
    fake_proc(proc, 12, "bash /workspace/lanes/.box_lane_lost.sh 0 lost", 1)         # reparented to init: client gone
    fake_proc(proc, 13, "sh -c cat > /workspace/lanes/.box_lane_lost.sh", 1)         # the wrapper shell is not counted
    for name, pid in (("0001.holder.10", 10), ("0002.waiter.11", 11), ("0000.dead.99", 99)):
        (q / name).write_text(str(pid))
    monkeypatch.setattr(sup, "PROC", str(proc))
    monkeypatch.setattr(bhr, "CGROUP", str(cg))
    monkeypatch.setenv("MC2_BOX_BUILDQ", str(q))
    monkeypatch.delenv("MC2_BOX_BUILDS", raising=False)
    monkeypatch.setattr(sup, "LOCKS", str(tmp_path / "locks"))   # no cores.env here: the live box's BUILDS=2 must not leak in
    warns = []
    bq = bhr.build_queue(__import__("time").time(), warns)
    assert bq["slots"] == 1
    assert [t["lane"] for t in bq["holders"]] == ["holder"] and [t["lane"] for t in bq["waiters"]] == ["waiter"]
    assert bq["orphans"] == [{"lane": "lost", "pid": 12}]
    assert any("orphan lane builds" in w and "lost" in w for w in warns)
    text = box_health.summary({"ok": True, "time": "t", "build_queue": bq})
    assert "builds  slots=1 holders=[holder 0m] waiting=1[waiter 0m] orphans=1" in text


def test_cores_env_must_match_the_hardware(tmp_path, monkeypatch):
    monkeypatch.setattr(bhr, "SYSFS", str(tmp_path / "no-sysfs"))   # the host running the test is not the box
    env = tmp_path / "cores.env"
    env.write_text("BUILD_CPUS=32-63\nGPU0_CPUS=0-7\nGPU3_CPUS=24-31\nGATE_GPU=3\n# GPU9_CPUS=1-2\n")
    probs = []
    bhr.cores_check(probs, [0], nproc=36, path=str(env))
    assert any("BUILD_CPUS=32-63" in p and "core 63" in p for p in probs)
    assert any("GPU 3" in p for p in probs) and any("GATE_GPU=3" in p for p in probs)
    assert not any("GPU 9" in p for p in probs)          # a comment is not config
    probs = []
    bhr.cores_check(probs, [0, 1, 2, 3], nproc=64, path=str(ROOT / "tools/box/cores.env"))
    assert probs == []                                    # the tracked map fits this box (64 threads)


def test_filler_gpus_and_device_name_come_from_cores_env(tmp_path, monkeypatch):
    monkeypatch.setattr(sup, "LOCKS", str(tmp_path))
    (tmp_path / "cores.env").write_text('GPU0_CPUS=0-7\nGPU_NAME="RTX 4060"\n')
    assert sup.filler_gpus() == (0,)
    import run_job
    assert run_job.gpu_name(str(tmp_path / "cores.env")) == "RTX 4060"
    assert run_job.device_verdict('device_name="NVIDIA GeForce RTX 3060" api=1', want="RTX 4060")[1]


def test_an_unprovisioned_lane_source_is_box_infra_not_a_silent_exit():
    rs = box_run.REMOTE
    i = rs.index("worktree prune")
    assert "exit 77" in rs[i:i + 700] and rs.index("tick source") > i


def run_check(tmp_path, cmd, rc, logtext):
    out = tmp_path / "out"
    out.mkdir(exist_ok=True)
    mark = out / ".rowmark"
    mark.write_text("")
    import os
    os.utime(mark, (1000, 1000))
    if logtext is not None:
        (out / "diag.log").write_text(logtext)
    script = tmp_path / "g.sh"
    script.write_text(box_run.GAME_CHECK + 'game_not_run "$1" "$2" "$3" "$4" && echo NOT_RUN || echo OK\n', newline="\n")
    r = subprocess.run([BASH, str(script), cmd, str(rc), str(out).replace("\\", "/"), str(mark).replace("\\", "/")], capture_output=True, text=True,
                       **console_child.child_kwargs(redirected=True))
    return r.stdout.strip()


def test_a_row_that_never_launched_mc2_is_not_a_pass(tmp_path):
    cmd = 'cd $I && for m in mc2_10; do ./mc2 --mission $m > $OUT/diag_$m.log 2>&1; done'
    assert run_check(tmp_path, cmd, 0, None) == "NOT_RUN"                         # the perf-next case: rc 0, no game log
    assert run_check(tmp_path, cmd, 0, "[VK_ENGINE_CONTEXT] device_name=x\n") == "OK"   # the engine logged: it ran
    assert run_check(tmp_path, cmd, 3, None) == "OK"                              # a nonzero rc is already a FAIL
    assert run_check(tmp_path, "echo hi", 0, None) == "OK"                        # rows that do not name mc2 are untouched


@pytest.mark.parametrize("cmd, expected", [
    ('cd build64-tests && ./mc2_tests --test-case=installed-primes', "OK"),
    ('"${I}/mc2_tests" --no-breaks', "OK"),
    ('echo "$I/mc2"', "OK"),
    ('cd "$I" && "./mc2" --mission mc2_01', "NOT_RUN"),
    ('python3 scripts/run_smoke.py --exe "$I/mc2"', "NOT_RUN"),
])
def test_game_check_requires_a_game_invocation(tmp_path, cmd, expected):
    assert run_check(tmp_path, cmd, 0, None) == expected


def test_remote_exports_install_and_out_and_wires_the_game_check():
    rs = box_run.REMOTE
    assert "export I OUT S" in rs and rs.index("export I OUT S") < rs.index("game_not_run \"$cmd\"")
    assert "GAME_NOT_RUN" in rs and "rc=81" in rs and subprocess.run([BASH, "-n"], input=rs.encode(), capture_output=True,
                                                                     **console_child.child_kwargs(redirected=True)).returncode == 0


def test_waiting_line_parse_names_position_holder_and_progress_age(tmp_path):
    """The waiting line is the one signal a lane uses to tell queued from hung: position, holder lane, time since its last progress."""
    body = r"""
mkdir -p "$BQ"
sleep 30 & H=$!; sleep 30 & W=$!
echo $H > "$BQ/1700000000000000000.holder.$H"; touch -d @1700000100 "$BQ/1700000000000000000.holder.$H"
echo $W > "$BQ/1700000000000000001.me.$W"
bq_scan 1700000000000000001.me.$W
echo "POS=$QPOS M=$QM HOLD=$QHOLD"
bq_waiting_line "$((QPOS - 1))" "$QHOLD" 1700000130
kill $H $W
"""
    r = run_sem(tmp_path, body)
    assert "POS=2 M=2 HOLD=1700000000000000000.holder." in r.stdout, r.stdout + r.stderr
    line = next(ln for ln in r.stdout.splitlines() if ln.startswith("[box_run] waiting:"))
    assert re.fullmatch(r"\[box_run\] waiting: position 1, holder holder since \S+, last progress 30s ago", line), line   # 130 - 100


def test_stale_holder_is_flagged_but_not_killed_from_the_waiter(tmp_path):
    body = r"""
mkdir -p "$BQ"
sleep 30 & H=$!
echo $H > "$BQ/1700000000000000000.holder.$H"; touch -d @1700000000 "$BQ/1700000000000000000.holder.$H"
bq_waiting_line 1 1700000000000000000.holder.$H 1700000700
kill -0 $H && echo "holder-still-alive"
kill $H
"""
    r = run_sem(tmp_path, body)
    assert "last progress 700s ago (HOLDER STALE" in r.stdout and "holder-still-alive" in r.stdout, r.stdout + r.stderr


def test_stall_timer_with_a_fake_clock(tmp_path):
    body = r"""
bq_stalled 1700000599 1700000000 && echo "599:stalled" || echo "599:ok"
bq_stalled 1700000600 1700000000 && echo "600:stalled" || echo "600:ok"
MC2_BOX_STALL_SECS=30 bq_stalled 1700000029 1700000000 && echo "30s-at-29:stalled" || echo "30s-at-29:ok"
MC2_BOX_NOW=1700000123 bq_now
"""
    r = run_sem(tmp_path, body)
    out = r.stdout.split()
    assert out[:4] == ["599:ok", "600:stalled", "30s-at-29:ok", "1700000123"], r.stdout + r.stderr


@needs_live_box
def test_guard_reports_stalled_with_last_log_line_and_ends_only_its_own_child(tmp_path):
    body = r"""
LOG="$BQ.log"; MARK="$BQ.mark"; mkdir -p "$BQ"; echo "compiling a.o" > "$LOG"
sleep 60 & OTHER=$!        # another lane's process: must survive
bq_acquire
export MC2_BOX_STALL_SECS=2
bq_guard "$LOG" "$MARK" &
GP=$!
wait $GP 2>/dev/null
kill -0 $OTHER 2>/dev/null && echo "other-alive"; kill $OTHER 2>/dev/null
echo "mark:$(cat "$MARK")"
"""
    r = run_sem(tmp_path, body, timeout=40)
    assert "[box_run] STALLED: no log progress for" in r.stdout and "last line: compiling a.o" in r.stdout, r.stdout + r.stderr
    assert "mark:[box_run] STALLED" in r.stdout


def test_stalled_has_its_own_verdict_and_exit_code():
    assert box_run.RC_STALLED == 79
    assert box_run.verdict(79, []) == ("STALLED", 79)
    assert box_run.verdict(1, ["0", "79"]) == ("STALLED", 79)
    assert "bq_guard" in box_run.REMOTE and "exit 79" in box_run.REMOTE


# --- filler cap (box-fill-2): every GPU without a lane game fills; the cap is only an env override ---------------------------

def _filler_cap_blocks(tmp_path, others, maxf_env):
    """run worker.sh's cap block (the `n>=MAXF && lane_seen fresh` test) with `others` other active.* files and a fresh lane_seen"""
    worker = (ROOT / "tools/box/filler/worker.sh").read_text()
    maxf = worker[worker.index("MAXF="):worker.index("\n", worker.index("MAXF="))]
    blk = worker[worker.index("    n=$(ls $F/active.*"):worker.index("    : > $F/active.$G")]
    f = tmp_path / "filler"
    f.mkdir()
    (f / "lane_seen").write_text("")
    for g in range(others):
        (f / f"active.{g + 1}").write_text("")
    body = f'F={str(f).replace(chr(92), "/")}\nG=0\n{maxf}\n( \n{blk}\nexit 0 )\n'
    env = {"PATH": __import__("os").environ["PATH"], **({"FILLER_MAX_ACTIVE": maxf_env} if maxf_env is not None else {})}
    script = tmp_path / "cap.sh"
    script.write_text("set -u\n" + body, newline="\n")
    return subprocess.run([BASH, str(script)], capture_output=True, text=True, timeout=30, env=env, **console_child.child_kwargs(redirected=True)).returncode == 1


def test_filler_cap_default_lets_every_gpu_0_2_fill_while_lanes_run(tmp_path):
    assert not _filler_cap_blocks(tmp_path, 2, None)      # GPUs 1 and 2 already filling: GPU 0 still starts (the old cap of 2 refused it)


def test_filler_cap_env_override_still_caps(tmp_path):
    assert _filler_cap_blocks(tmp_path, 2, "2")
    (tmp_path / "x").mkdir()
    assert not _filler_cap_blocks(tmp_path / "x", 1, "2")


def test_filler_cap_bad_env_falls_back_to_default(tmp_path):
    assert not _filler_cap_blocks(tmp_path, 2, "abc")


def test_run_job_no_longer_refuses_gpu_0():
    assert "if gpu == 0" not in (ROOT / "tools/box/filler/run_job.py").read_text()
