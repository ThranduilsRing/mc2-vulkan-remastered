"""Box job submission and retrieval with SSH mocked."""
import base64
import io
import json
import os
from pathlib import Path
import subprocess
import sys
import tarfile
from types import SimpleNamespace

import pytest
from concurrent.futures import ThreadPoolExecutor
from threading import Event, Semaphore

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import box_run


@pytest.mark.parametrize("kwargs", [{"input": b"script"}, {"long_lived": True}])
def test_long_ssh_skips_token_pool(monkeypatch, kwargs):
    monkeypatch.setattr(box_run, "ssh_mux_supported", lambda: False)
    monkeypatch.setattr(box_run.build_tokens, "acquire", lambda **kw: pytest.fail("long SSH took a token"))
    monkeypatch.setattr(box_run.subprocess, "run", lambda cmd, **kw: subprocess.CompletedProcess(cmd, 0, stderr=b""))
    assert box_run.run(["ssh"], **kwargs).returncode == 0


def test_short_ssh_reports_pool_timeout(monkeypatch):
    monkeypatch.setattr(box_run, "ssh_mux_supported", lambda: False)

    def acquire(*args, timeout_s, **kwargs):
        assert timeout_s == 120
        return box_run.build_tokens.Tokens([], timeout_s, 4)

    monkeypatch.setattr(box_run.build_tokens, "acquire", acquire)
    monkeypatch.setattr(box_run.subprocess, "run", lambda *args, **kw: pytest.fail("SSH ran without a token"))
    with pytest.raises(TimeoutError, match="SSH token pool .* exhausted after 120 seconds"):
        box_run.run(["ssh"])


@pytest.fixture(autouse=True)
def box_transport(monkeypatch, tmp_path):
    monkeypatch.setattr(box_run, "SSH_POOL", tmp_path / "ssh")
    monkeypatch.setattr(box_run, "ssh_mux_supported", lambda: False)


def test_ssh_and_scp_share_four_session_slots(monkeypatch):
    entered, release = Semaphore(0), Event()

    def child(cmd, **kwargs):
        entered.release()
        assert release.wait(10)
        return SimpleNamespace(returncode=0, stderr=b"")

    monkeypatch.setattr(box_run.subprocess, "run", child)
    with ThreadPoolExecutor(max_workers=5) as workers:
        results = [workers.submit(box_run.run, [kind]) for kind in ("ssh", "scp", "ssh", "scp", "ssh")]
        try:
            assert all(entered.acquire(timeout=5) for _ in range(4))
            assert not entered.acquire(timeout=0.3)
        finally:
            release.set()
        assert all(result.result(timeout=5).returncode == 0 for result in results)


@pytest.mark.parametrize("last_error", [b"", b"Connection timed out during banner exchange"])
def test_banner_timeouts_retry_three_times_with_jitter(monkeypatch, last_error):
    timeout = b"Connection timed out during banner exchange"
    errors = iter((timeout, timeout, last_error))
    delays = []
    monkeypatch.setattr(box_run.time, "sleep", delays.append)
    monkeypatch.setattr(box_run.random, "uniform", lambda *_: 0.25)

    def child(cmd, **kwargs):
        error = next(errors)
        return SimpleNamespace(returncode=255 if error else 0, stderr=error)

    monkeypatch.setattr(box_run.subprocess, "run", child)
    if last_error:
        with pytest.raises(OSError, match="SSH banner timed out on all 3 attempts"):
            box_run.run(["ssh"])
    else:
        assert box_run.run(["ssh"]).returncode == 0
    assert delays == [1.25, 2.25]
import console_child  # noqa: E402  (box_run put scripts/ on sys.path)


def tasks(**by_id):
    return json.dumps({"tasks": by_id})


def test_rows_travel_as_one_base64_argument():
    assert base64.b64decode(box_run.rows_b64(["smoke-lite", "capture:mc2_01"])).decode() == "smoke-lite\ncapture:mc2_01"


def test_remote_script_truncates_the_append_only_tsvs_and_prints_lock_wait():
    assert 'rm -f "$OUT"/rows.tsv "$OUT"/fingerprints.tsv' in box_run.REMOTE
    assert "lock_wait" in box_run.REMOTE


def test_fetch_back_extracts_what_the_box_tarred(monkeypatch, tmp_path):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w") as tf:
        data = b"smoke-lite\t0\n"
        ti = tarfile.TarInfo("./rows.tsv")
        ti.size = len(data)
        tf.addfile(ti, io.BytesIO(data))
    monkeypatch.setattr(box_run.subprocess, "run", lambda cmd, **kw: SimpleNamespace(stdout=buf.getvalue(), returncode=0, stderr=b""))
    box_run.fetch_back("/workspace/x", tmp_path)
    assert (tmp_path / "rows.tsv").read_text() == "smoke-lite\t0\n"
    assert "*.tsv" in box_run.BACK and "*.json" in box_run.BACK and "tail -n 200" in box_run.BACK


def queued_main(monkeypatch, tmp_path, argv, stdout="12\n", picked="2"):
    sent = []

    def fake_run(cmd, **kw):
        sent.append((cmd[-1], kw.get("input")))
        if "for-each-ref" in cmd[-1]:
            return SimpleNamespace(returncode=0, stdout=f"@@T 0 0\n{SHA}\n", stderr="")
        reply = stdout if "pueue add" in cmd[-1] else "present\n" if "cat-file -e" in cmd[-1] else ""
        return SimpleNamespace(returncode=0, stdout=reply, stderr="")
    monkeypatch.setattr(box_run, "run", fake_run)
    monkeypatch.setattr(box_run, "git", lambda *a, repo=None: ("br" if "--abbrev-ref" in a else "deadbeef" * 5) if a[0] == "rev-parse" else "")
    if picked is not None:
        monkeypatch.setattr(box_run, "gpu_ids", lambda: ["0", "1", "2"])
    monkeypatch.setattr(box_run.subprocess, "run", lambda cmd, **kw: SimpleNamespace(stdout=f"{SHA} commit 123\n", returncode=0))
    monkeypatch.setattr(box_run, "attach_job", lambda *a: 0)
    monkeypatch.setattr(sys, "argv", ["box_run.py", "--repo", str(tmp_path), *argv])
    return box_run.main(), sent


def test_blocking_mode_launches_one_detached_job(monkeypatch, tmp_path):
    monkeypatch.setattr(box_run, "attach_job", lambda *a: 0)
    rc, sent = queued_main(monkeypatch, tmp_path, ["--gpu", "0", "determinism"])
    assert not any("pueue" in s[0] for s in sent)
    assert sum(("job_command" in s[0] and " box-job " in s[0]) for s in sent) == 1


def test_resume_skips_copied_rows_and_retries_from_partial_byte_offset(monkeypatch, tmp_path):
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w") as archive:
        rows = b"first\t0\nsecond\t0\n"
        item = tarfile.TarInfo("rows.tsv")
        item.size = len(rows)
        archive.addfile(item, io.BytesIO(rows))
    data = buf.getvalue()
    (tmp_path / ".1.copied").touch()
    polls = iter([(255, ""), (0, f"1.tar {len(data)}\n2.tar {len(data)}\n"),
                  (0, f"rc 0\n1.tar {len(data)}\n2.tar {len(data)}\nfinal.tar {len(data)}\n"),
                  (0, f"rc 0\n1.tar {len(data)}\n2.tar {len(data)}\nfinal.tar {len(data)}\n")])
    transferred = []
    sleeps = []

    def ssh(cmd, **kwargs):
        if cmd[-1].startswith("rm -f "):   # poll_job drops the box tar copies after the final checkpoint
            return SimpleNamespace(returncode=0, stdout="", stderr="")
        if "lane.json" in cmd[-1]:   # lease renew
            return SimpleNamespace(returncode=0, stdout="", stderr="")
        if "stat -c" in cmd[-1]:
            rc, stdout = next(polls)
            return SimpleNamespace(returncode=rc, stdout=stdout, stderr="")
        _, offset, filename = cmd[-1].rsplit(" ", 2)
        transferred.append((offset, filename))
        if len(transferred) == 1:
            kwargs["stdout"].write(data[:400])
            return SimpleNamespace(returncode=255)
        kwargs["stdout"].write(data[int(offset) - 1:])
        return SimpleNamespace(returncode=0)

    monkeypatch.setattr(box_run, "run", ssh)
    monkeypatch.setattr(box_run.time, "sleep", sleeps.append)
    assert box_run.attach_job("/job", tmp_path) == 0
    assert box_run.attach_job("/job", tmp_path) == 0
    assert transferred == [("+1", "/job/2.tar"), ("+401", "/job/2.tar"), ("+1", "/job/final.tar")]
    assert sleeps == [1, 1]
    assert (tmp_path / "rows.tsv").read_bytes() == rows


def test_mirror_presence_retries_a_disconnect(monkeypatch):
    replies = iter([SimpleNamespace(returncode=255, stderr="disconnect"),
                    SimpleNamespace(returncode=0, stdout="present\n")])
    monkeypatch.setattr(box_run, "run", lambda *a, **kw: next(replies))
    monkeypatch.setattr(box_run.time, "sleep", lambda _: None)
    assert box_run.box_has("a" * 40)


# ---- box-run-fixes lane: defects 1-9 -------------------------------------------------------------------------------------------

SHA = "deadbeef" * 5


def test_lane_key_obeys_pool_count(tmp_path):
    import configure_ninja
    last = configure_ninja.SLOT_COUNT
    assert box_run.lane_key("lane", SHA, tmp_path / f"mc2-slot{last:02d}") == f"box-lane-{last:02d}"
    with pytest.raises(SystemExit, match="retiring"):
        box_run.lane_key("lane", SHA, tmp_path / f"mc2-slot{last + 1:02d}")


def harness(monkeypatch, tmp_path, argv, have="", box_has_rc=0, bundle_rc=0, abbrev="br"):
    """Mocked ssh/git/scp: returns (rc, calls) where calls = [(argv, stdin)] for every box_run.run and subprocess.run."""
    calls = []
    monkeypatch.setattr(box_run.tempfile, "gettempdir", lambda: str(tmp_path))
    bundle = b"incremental bundle"

    def fake_run(cmd, **kw):
        calls.append((cmd, kw["stdin"].read() if "stdin" in kw else kw.get("input")))
        last = cmd[-1]
        if "for-each-ref" in last:
            return SimpleNamespace(returncode=0, stdout=f"@@T 0 0\n{have}\n")
        if cmd[0] == "git" and "bundle" in cmd:
            if not bundle_rc:
                Path(cmd[cmd.index("-q") + 1]).write_bytes(bundle)
            return SimpleNamespace(returncode=bundle_rc, stdout="", stderr="fatal: Refusing to create empty bundle.")
        stdout = ""
        if "cat-file -e" in last and box_has_rc == 0:
            stdout = "present\n"
        return SimpleNamespace(returncode=0, stdout=stdout, stderr="")

    def fake_subprocess(cmd, **kw):
        calls.append((cmd, None))
        return SimpleNamespace(stdout=f"{have} commit 123\n", returncode=0)
    monkeypatch.setattr(box_run, "run", fake_run)
    monkeypatch.setattr(box_run.subprocess, "run", fake_subprocess)
    monkeypatch.setattr(box_run, "git", lambda *a, repo=None: (abbrev if "--abbrev-ref" in a else SHA) if a[0] == "rev-parse" else "")
    monkeypatch.setattr(box_run, "attach_job", lambda *a: 0)
    monkeypatch.setattr(sys, "argv", ["box_run.py", "--repo", str(tmp_path), *argv])
    return box_run.main(), calls


def remote_cmds(calls):
    return [c[0][-1] for c in calls if c[0][0] == "ssh"]


def test_sha_already_on_the_box_sends_no_bundle(monkeypatch, tmp_path):
    rc, calls = harness(monkeypatch, tmp_path, ["--gpu", "0", "sh:true"], have=SHA)
    assert not any("bundle" in c[0] for c in calls if c[0][0] == "git")
    assert any(f"update-ref refs/lanes/br {SHA}" in c for c in remote_cmds(calls))


def test_failed_bundle_prints_stderr_and_stops_when_the_box_lacks_the_sha(monkeypatch, tmp_path, capsys):
    rc, calls = harness(monkeypatch, tmp_path, ["--gpu", "0", "sh:true"], have="a" * 40, box_has_rc=1, bundle_rc=128)
    assert rc == 1
    assert "Refusing to create empty bundle" in capsys.readouterr().err


def test_fetch_streams_only_missing_commits_and_force_updates_the_lane_ref(monkeypatch, tmp_path):
    _, calls = harness(monkeypatch, tmp_path, ["--gpu", "0", "sh:true"], have="a" * 40, box_has_rc=1, bundle_rc=0)
    assert any("bundle" in cmd and ("^" + "a" * 40) in cmd for cmd, _ in calls)
    fetch, = [(cmd[-1], stdin) for cmd, stdin in calls if " fetch " in cmd[-1] and "refs/lanes/br" in cmd[-1]]
    assert "fetch -q -f" in fetch[0] and "+refs/box-run/br:refs/lanes/br" in fetch[0]
    assert fetch[1] == b"incremental bundle"
    assert not any(cmd[0] == "scp" and "lanes_br.bundle" in cmd[-1] for cmd, _ in calls)


def test_detached_head_gets_its_own_lane_dir():
    assert box_run.lane_key("HEAD", SHA) == "detached-deadbeef"
    assert box_run.lane_key("", SHA) == "detached-deadbeef"
    assert box_run.lane_key("claude/x", SHA) == "claude_x"


def test_slot_dry_run_reuses_path_across_branches(monkeypatch, tmp_path, capsys):
    repo = tmp_path / "mc2-slot02"
    repo.mkdir()
    for branch, sha in (("claude/first", "a" * 40), ("claude/second", "b" * 40)):
        monkeypatch.setattr(box_run, "git", lambda *a, repo=None: (branch if "--abbrev-ref" in a else sha) if a[0] == "rev-parse" else "")
        monkeypatch.setattr(box_run, "run", lambda *a, **kw: pytest.fail("dry-run contacted the box"))
        monkeypatch.setattr(sys, "argv", ["box_run.py", "--repo", str(repo), "--dry-run", "--gpu", "0", "build"])
        assert box_run.main() == 0
        out = capsys.readouterr().out
        assert "lane=/workspace/lanes/box-lane-02 " in out
        assert f"branch={branch} sha={sha}" in out
        assert str(box_run.local_reports(repo, sha[:8])) in out


def test_slot_submission_reuses_checkout_build_and_install(monkeypatch, tmp_path):
    repo = tmp_path / "mc2-slot02"
    repo.mkdir()
    for branch in ("claude/first", "claude/second"):
        rc, calls = harness(monkeypatch, repo, ["--gpu", "0", "build"], have=SHA, abbrev=branch)
        cmd = next(c for c in remote_cmds(calls) if ("job_command" in c and " box-job " in c))
        assert ".box_lane_box-lane-02.sh" in cmd
        assert "/workspace/lanes/box-lane-02/out/deadbeef" in cmd
        assert f" {branch.replace('/', '_')} </dev/null" in cmd
    assert "L=/workspace/lanes/$BR; S=$L/src; I=$L/install" in box_run.REMOTE


def test_detached_run_uses_the_detached_lane_in_every_path(monkeypatch, tmp_path):
    rc, calls = harness(monkeypatch, tmp_path, ["--gpu", "0", "sh:true"], have=SHA, abbrev="HEAD")
    run_cmd = next(c for c in remote_cmds(calls) if ("job_command" in c and " box-job " in c))
    assert ".box_lane_detached-deadbeef.sh" in run_cmd and "/workspace/lanes/detached-deadbeef/out/deadbeef" in run_cmd


def test_only_the_script_piping_calls_may_keep_stdin_open(monkeypatch, tmp_path):
    assert "-n" in box_run.SSH and "-n" not in box_run.SSH_STDIN
    rc, calls = harness(monkeypatch, tmp_path, ["--gpu", "0", "sh:true"], have=SHA)
    for cmd, stdin in calls:
        if cmd[0] == "ssh":
            assert (stdin is not None) == ("-n" not in cmd), cmd[-1]


def test_every_attempt_gets_a_fresh_determinism_out_dir(tmp_path):
    # defect 5 (correctness): sim_determinism refuses an existing --out, so a retried row was VOID.
    # The function text is checked, not executed (no bash spawn): it probes <dir>.a0, .a1, ... and prints the first free name.
    assert 'while [ -e "$d.a$n" ]; do n=$((n+1)); done' in box_run.FRESH_FN and 'printf %s "$d.a$n"' in box_run.FRESH_FN
    assert box_run.REMOTE.count("$(fresh $OUT/$name)") >= 2 and "--out $OUT/$name" not in box_run.REMOTE
    assert "#@@FRESH_FN@@" not in box_run.REMOTE and box_run.FRESH_FN in box_run.REMOTE


def test_no_baseline_is_its_own_verdict_and_never_green():
    assert "rc=78" in box_run.REMOTE and "baseline FAIL no baseline at" in box_run.REMOTE
    assert box_run.verdict(1, ["0", "78"]) == ("NO_BASELINE", 4)
    assert box_run.verdict(0, ["0", "78"]) == ("NO_BASELINE", 4)     # script rc is never the only witness
    assert box_run.verdict(1, ["78", "1"]) == ("FAIL", 1)            # a real failure beside it wins
    assert box_run.verdict(0, ["0"]) == ("PASS", 0)
    for rc, codes in ((1, ["78"]), (0, ["78"]), (76, [])):
        assert box_run.verdict(rc, codes)[1] != 0


def test_no_baseline_row_in_a_gate_receipt_is_not_pass(tmp_path):
    (tmp_path / "rows.tsv").write_text("determinism:mc2_01\t78\nsaveload\t0\n")
    rec = box_run.write_receipt(tmp_path, SHA, "br", ["determinism:mc2_01", "saveload"], 1)
    assert [r["verdict"] for r in rec["rows"]] == ["NO_BASELINE", "PASS"]
    assert box_run.gate_verdict(rec) == 1


def test_lock_timeout_is_a_distinct_rc_and_verdict(tmp_path, capsys):
    assert box_run.RC_LOCK_TIMEOUT == 76 and "exit 76" in box_run.REMOTE and "exit 75" not in box_run.REMOTE
    assert box_run.verdict(76, []) == ("LOCK_TIMEOUT", 76)
    rec = box_run.write_receipt(tmp_path, SHA, "br", ["determinism:mc2_01"], 76)
    assert rec["rows"][0]["verdict"] == "LOCK_TIMEOUT"
    assert box_run.gate_verdict(rec) == 3   # not green; no product verdict, the gate falls back to the Windows rows


def test_sh_rows_with_spaces_and_slashes_are_passed_as_argv_not_spliced(tmp_path):
    # The generated script text is checked, not executed (no bash spawn).
    assert """bash -c 'cd "$1" && eval "$2"' _ "$S" "$cmd" """.strip() in box_run.REMOTE   # the row travels as argv, never spliced into the command line
    assert "tr -c 'A-Za-z0-9._-' _" in box_run.REMOTE                                      # the log name is sanitised (spaces, quotes, slashes)
    assert 'sh:*)        cmd="trap bq_release EXIT; ${row#*:}"' in box_run.REMOTE
    assert 'cpu:*)       cmd="${row#*:}"' in box_run.REMOTE


def test_presubmit_warns_when_the_tip_lacks_the_box_clang_fix(monkeypatch, capsys):
    monkeypatch.setattr(box_run.subprocess, "run", lambda cmd, **kw: SimpleNamespace(returncode=1, stderr=b""))
    assert box_run.check_behind_box_fix(".") == 1
    assert "WARNING" in capsys.readouterr().err
    monkeypatch.setattr(box_run.subprocess, "run", lambda cmd, **kw: SimpleNamespace(returncode=0, stderr=b""))
    assert box_run.check_behind_box_fix(".") == 0 and capsys.readouterr().err == ""


def test_copy_back_never_tars_the_home_dir_when_the_out_dir_is_missing():
    assert box_run.BACK.startswith("set -euo pipefail; cd {out};")


def test_deploy_never_requires_files_the_lane_tree_did_not_build():
    # a lane without crashpad (e.g. shadow-redirty) has no build64-ninja/crashpad_handler: deploy copies it only when present
    assert "[ -f build64-ninja/$opt ] &&" in box_run.REMOTE
    assert "DEPLOY FAILED: crashpad_handler" not in box_run.REMOTE


def test_unit_row_configures_the_doctest_tier_with_the_box_clang_toolchain():
    # defect: a bare `cmake -S tests/unit` on the box found no compiler ("CMAKE_CXX_COMPILER not set")
    i = box_run.REMOTE.index("    unit)")
    row = box_run.REMOTE[i:box_run.REMOTE.index("    build)", i)]
    assert "-S \\$PWD/tests/unit" in row and "box_exclude.txt" in row and "-DCMAKE_CXX_COMPILER=clang++-20" in row and "-DCMAKE_C_COMPILER=clang-20" in row and "mc2_tests" in row and "-stdlib=libc++" in row


def test_build_runs_before_the_gpu_lock_and_on_the_build_cores():
    r = box_run.REMOTE
    assert r.index("ninja -C build64-ninja") < r.index("{ GL_LABEL=$row; take_lock; }") < r.index("$RUN env")
    # box-queue-stall/box-health-fix: BUILD_CPUS comes from cores.env, -j from the build semaphore (bq_j), not a fixed 32-63 / -j16
    assert "BCPUS=${BUILD_CPUS:-" in r and 'BUILD_J=$(bq_j "$PURPOSE")' in r and "-j$BUILD_J mc2" in r
    assert "    build)" in r


def test_filler_push_is_noop_at_the_current_sha_and_otherwise_bundles_and_syncs(monkeypatch, tmp_path):
    import box_filler_push
    sent = []
    monkeypatch.setattr(box_run, "git", lambda *a, repo=None: SHA)
    def fake_run(cmd, **kw):
        sent.append((cmd[-1], kw.get("input")))
        out = SHA if "current_sha" in cmd[-1] and "cat >" not in cmd[-1] else ""
        return SimpleNamespace(returncode=0, stdout=out, stderr="")
    monkeypatch.setattr(box_filler_push, "run", fake_run)
    assert box_filler_push.main(["--repo", str(tmp_path)]) == 0 and len(sent) == 1   # already current: nothing uploaded, no sync


def _filler_push_env(monkeypatch, polls, fetch_rc=0):
    """polls: successive stdout/returncode answers of the box status poll ('current_sha ::rc:: log')."""
    import box_filler_push
    sent, polls = [], list(polls)
    monkeypatch.setattr(box_run, "git", lambda *a, repo=None: SHA)
    monkeypatch.setattr(box_filler_push, "_pause", lambda s: None)
    def fake_run(cmd, **kw):
        c = cmd[-1]
        sent.append((c, kw.get("input")))
        if "::" in c:
            o, rc = polls.pop(0) if len(polls) > 1 else polls[0]
            return SimpleNamespace(returncode=rc, stdout=o, stderr="")
        if "fetch -q" in c:
            return SimpleNamespace(returncode=fetch_rc, stdout="", stderr="fetch broke" if fetch_rc else "")
        return SimpleNamespace(returncode=0, stdout="", stderr="")   # current_sha / for-each-ref / upload: box is behind, mirror empty
    monkeypatch.setattr(box_filler_push, "run", fake_run)
    monkeypatch.setattr(box_filler_push.subprocess, "run", lambda cmd, **kw: (Path(cmd[6]).write_bytes(b"B") if "bundle" in cmd else None, SimpleNamespace(returncode=0, stdout="", stderr=""))[1])
    return box_filler_push, sent


def test_filler_push_bundles_main_fetches_into_mirror_and_runs_sync_detached(monkeypatch, tmp_path, capsys):
    # first poll: the ssh link dropped (ignored); second: still building; third: current_sha moved
    push, sent = _filler_push_env(monkeypatch, [("", 255), ("old\n::\n\n::\nbuilding", 0), (SHA + "\n::\n0\n::\ndone", 0)])
    assert push.main(["--repo", str(tmp_path)]) == 0 and "rc=0" in capsys.readouterr().out
    cmds = [c for c, _ in sent]
    assert any("incoming/main.bundle" in c and "cat >" in c for c in cmds)
    joined = "\n".join(cmds)
    assert "pueue" not in joined and "nifty" not in joined
    launch = next(c for c in cmds if "fetch -q" in c)
    assert "set -eo pipefail" in launch and ":refs/heads/main" in launch
    assert "setsid nohup" in launch and "sync.sh --mirror" in launch and launch.index("fetch -q") < launch.index("sync.sh --mirror")


def test_filler_push_fails_loudly_on_fetch_failure_sync_failure_or_wrong_sha(monkeypatch, tmp_path, capsys):
    push, _ = _filler_push_env(monkeypatch, [("", 0)], fetch_rc=1)
    assert push.main(["--repo", str(tmp_path)]) == 1 and "FAILED" in capsys.readouterr().out
    push, _ = _filler_push_env(monkeypatch, [("old\n::\n1\n::\nRED: does not build", 0)])
    assert push.main(["--repo", str(tmp_path)]) == 1 and "FAILED" in capsys.readouterr().out
    push, _ = _filler_push_env(monkeypatch, [("old\n::\n3\n::\nsync already running", 0)])   # rc 3 = lock held by another sync: wait, then time out
    assert push.main(["--repo", str(tmp_path), "--timeout", "0"]) == 1 and "timed out" in capsys.readouterr().out


def test_only_game_rows_take_the_lock_cpu_rows_run_first_under_timeout():
    r = box_run.REMOTE
    assert "case $r in build|unit|unit-san|lint|cpu:*|sh:*|bm:*|determinism:*|saveload*|scripted-moves) CR+=" in r and 'ROWS=("${CR[@]}" "${GR[@]}")' in r   # cpu rows first
    assert "unit-san)" in r and "build64-tests-san" in r and "-fsanitize=address,undefined" in r   # sanitizer row: own tree
    assert "build|unit|unit-san|lint|cpu:*|sh:*|bm:*) RUN=grc;; determinism:*|saveload*|scripted-moves) RUN=grh;; *) RUN=gr;; esac" in r and '[ "$RUN" = gr ] && [ "$row" != valsum ] && { GL_LABEL=$row; take_lock; }' in r      # lock per launch, game rows only
    # r7 finding 3: the headless determinism/saveload rows (no window, no device) run on the build cores and never take the GPU lock
    assert 'grh() { nice -n 19 taskset -c "$BCPUS" xvfb-run' in r
    assert "$RUN env" in r and "timeout -k 30 $TMO bash -c" in r and "unit) TMO=1200" in r and "smoke*|screen:*) TMO=600;; capture:*) TMO=1500" in r and "*) TMO=1800" in r
    assert r.count("gr timeout -k 30 1500 python3 tools/visual_verify/capture.py") == 2   # the ab capture arms outlast a 600 s lease wait + 1080p load at ~9 fps
    assert "sh:*)" in r and "cpu:*)" in r and "gpu:*)" in r
    assert "(SECONDS - LW0)" in r   # the 30 min lock wait is not eaten by the build


def test_exit_trap_clears_the_owner_file_and_lane_lock_serialises_runs():
    r = box_run.REMOTE
    assert "rm -f /workspace/locks/$SB.owner" in r and r.index("trap '") < r.index("take_lock()")
    assert "exec 8>$L/.lane.lock; flock 8" in r and "8>&-" in r
    assert "CCACHE_BASEDIR=/workspace CCACHE_NOHASHDIR=1" in r


def test_ssh_options_fail_fast_and_script_is_uploaded_under_a_temp_name(monkeypatch, tmp_path):
    o = " ".join(box_run.SSH)
    assert "BatchMode=yes" in o and "ConnectTimeout=15" in o and "StrictHostKeyChecking=accept-new" in o
    rc, sent = queued_main(monkeypatch, tmp_path, ["--gpu", "1", "determinism"])
    launches = [c for c, _ in sent if ("job_command" in c and " box-job " in c)]
    assert launches and all(".new.$$" in c and "mv " in c for c in launches)


def test_cap0_is_dropped_once_head_contains_the_headless_present_fix(monkeypatch, tmp_path):
    monkeypatch.setattr(box_run, "has_vk_headless", lambda repo: True)
    rc, sent = queued_main(monkeypatch, tmp_path, ["--gpu", "1", "smoke-lite"])
    cmd = [c for c, _ in sent if ("job_command" in c and " box-job " in c)][-1]
    assert " 1 " + base64.b64encode(b"smoke-lite").decode() not in cmd and " 0 " + base64.b64encode(b"smoke-lite").decode() in cmd


def test_lint_row_is_cpu_only_and_skips_the_build():
    assert "lint" in box_run.NO_GPU_ROWS
    assert "python3 tools/lane_merge.py --lint HEAD --base claude/nifty-mendeleev" in box_run.REMOTE
    assert 'case $row in build|unit|unit-san|lint|cpu:*|sh:*|bm:*) RUN=grc' in box_run.REMOTE   # taskset 32-63, never the GPU lock
    assert 'lint|cpu:*)' in box_run.REMOTE and 'if [ -z "$SOURCE_ONLY" ]; then' in box_run.REMOTE
    assert 'grep -a "LINT FAIL"' in box_run.REMOTE


def test_gpu_lock_is_a_counting_semaphore_of_slot_files():
    r = box_run.REMOTE
    assert "KS=${MC2_BOX_GPU_SLOTS:-${GPU_SLOTS:-3}}" in r                       # default 3, cores.env GPU_SLOTS, env override
    assert 'lk_try 9 "$GL_LOCKS/gpu$c.s$k"' in r and "SB=gpu$c.s$k" in r
    assert 'echo "$$ $BR $SHA $(date -Is)" > "$GL_LOCKS/$SB.owner"' in r    # owner/row files are per slot
    assert 'echo "${GL_LABEL:-launch}" > "$GL_LOCKS/$SB.row"' in r
    assert "gpu=$GPU slot=$SLOT locked lock_wait_secs=" in r                    # the old grep key survives
    assert "GL_POLL=${MC2_BOX_LOCK_POLL:-1}" in r and "timeout \"$GL_POLL\" tail -f /dev/null" in r and "timeout 3 tail" not in r      # 1 s poll
    assert "GATE_GPU" not in r[r.index("try_slot() {"):r.index("release_slots()")]  # the gate GPU takes slots like any GPU (it was one exclusive legacy lock: k=1, rc 76 timeouts)
    assert "EXCL=${MC2_BOX_GATE:+1}" in r and "ab:*|gpu-passes|nvprof:*) EXCL=1" in r
    assert "SB=gpu$c; return 0" in r and "SLOT=all" in r                          # exclusive: the legacy gpu<c> file (the supervisor's gate guard) plus every slot
    assert r'printf "gpu-lock\t76\n" >> "$OUT/rows.tsv"; exit 76' in r            # a lock timeout is a rows.tsv row
    ce = (Path(box_run.__file__).parent / "box" / "cores.env").read_text()
    assert "GPU_SLOTS=2" in ce and "GATE_GPU=0" in ce                             # the one-GPU box's gate GPU is its only GPU


def _slot_harness(tmp_path, k, name, excl=""):
    """the real try_slot() from REMOTE against a temp lock dir (one GPU, which is also the gate GPU): prints 'gpu slot' of the slot it got, or 'none'"""
    r = box_run.REMOTE
    fn = r[r.index("lk_try() {"):r.index("take_lock() {")]   # lk_try .. try_slot; GL_LOCKS is pinned to the temp dir, never the live /workspace/locks
    script = (f'GL_LOCKS={tmp_path.as_posix()}; GL_BLK=" "; cand=0; KS={k}; GOT=""; EXCL={excl}; GATE_GPU=0; {fn}\n'
              + 'if try_slot; then echo "$GOT $SLOT"; else echo none; fi; [ -n "$HOLD" ] && read -t 5 _x <&0\n')
    return script


def test_try_slot_hands_out_k_slots_then_refuses(tmp_path):
    import shutil
    bash = shutil.which("bash")
    if not bash or not shutil.which("flock"):
        pytest.skip("bash/flock not available (the live box run covers this)")
    script = tmp_path / "t.sh"
    script.write_text(_slot_harness(tmp_path, 2, "x"))
    procs = []
    try:
        got = []
        for _ in range(3):
            p = subprocess.Popen([bash, str(script)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env={**os.environ, "HOLD": "1"},
                                 **console_child.child_kwargs(redirected=True))
            got.append(p.stdout.readline().strip()); procs.append(p)   # each holder keeps its flock until stdin closes
        assert got[:2] == ["0 0", "0 1"] and got[2] == "none"
    finally:
        for p in procs:
            p.stdin.close(); p.wait(timeout=10)


def _hold(bash, script):
    p = subprocess.Popen([bash, str(script)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True, env={**os.environ, "HOLD": "1"},
                         **console_child.child_kwargs(redirected=True))
    return p, p.stdout.readline().strip()


def test_gate_gpu_gives_three_game_slots_and_exclusive_rows_take_all(tmp_path):
    """single-GPU box (GPU 0 is also GATE_GPU): 3 normal rows lock, the 4th waits; an exclusive (gate/perf) row needs every slot and shuts the others out"""
    import shutil
    bash = shutil.which("bash")
    if not bash or not shutil.which("flock"):
        pytest.skip("bash/flock not available (the live box run covers this)")
    normal, excl = tmp_path / "n.sh", tmp_path / "x.sh"
    normal.write_text(_slot_harness(tmp_path, 3, "n"))
    excl.write_text(_slot_harness(tmp_path, 3, "x", excl="1"))
    procs = []
    try:
        got = []
        for _ in range(4):
            p, line = _hold(bash, normal); procs.append(p); got.append(line)
        assert got == ["0 0", "0 1", "0 2", "none"]
        p, line = _hold(bash, excl); procs.append(p)
        assert line == "none"                                     # a perf row cannot start while game rows hold slots
        procs[2].stdin.close(); procs[2].wait(timeout=10); procs.pop(2)
        p, line = _hold(bash, excl); procs.append(p)
        assert line == "none"                                     # two slots still held
        for q in procs[:2]:
            q.stdin.close(); q.wait(timeout=10)
        procs = procs[2:]
        p, line = _hold(bash, excl); procs.append(p)
        assert line == "0 all"                                    # all free: the exclusive row takes every slot
        p, line = _hold(bash, normal); procs.append(p)
        assert line == "none"                                     # and a normal row now waits
        p, line = _hold(bash, excl); procs.append(p)
        assert line == "none"                                     # a second exclusive row too
    finally:
        for p in procs:
            if p.poll() is None:
                p.stdin.close(); p.wait(timeout=10)
