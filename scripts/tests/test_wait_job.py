import os
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
import console_child  # noqa: E402
import wait_job  # noqa: E402


def run(*args):
    return wait_job.main(["--poll", "0.05", *args])


def test_done_and_failed_by_log(tmp_path, capsys):
    log = tmp_path / "b.log"
    log.write_text("compiling\n[12/12] link\nbuild rc=0\n")
    assert run("--log", str(log), "--done", r"rc=0", "--fail", "FAILED:", "--timeout", "1") == 0
    assert capsys.readouterr().out.startswith("DONE after")
    log.write_text("FAILED: foo.obj\n")
    assert run("--log", str(log), "--done", r"rc=0", "--fail", "FAILED:", "--timeout", "1") == 1
    assert capsys.readouterr().out.startswith("FAILED after")


def test_waiting_returns_exit_2_with_one_line(tmp_path, capsys):
    (tmp_path / "b.log").write_text("still going\n")
    assert run("--log", str(tmp_path / "b.log"), "--done", "rc=0", "--timeout", "0.2") == 2
    out = capsys.readouterr().out.strip().splitlines()
    assert len(out) == 1 and out[0].startswith("WAITING")


def test_missing_log_waits_instead_of_failing(tmp_path):
    assert run("--log", str(tmp_path / "later.log"), "--done", "x", "--timeout", "0.1") == 2


def test_warm_shorthand(tmp_path):
    (tmp_path / "warm.log").write_text("[warm] done rc=0 elapsed=3s\n")
    assert run("--warm", str(tmp_path), "--timeout", "1") == 0
    (tmp_path / "warm.log").write_text("[warm] done rc=2 elapsed=3s\n")
    assert run("--warm", str(tmp_path), "--timeout", "1") == 1
    (tmp_path / "warm.log").write_text("[warm] done rc=10 elapsed=1s\n")
    assert run("--warm", str(tmp_path), "--timeout", "1") == 1   # rc=10 is not rc=0


def test_pid_and_exists_conditions(tmp_path):
    child = subprocess.Popen([sys.executable, "-c", "import sys; sys.stdin.read()"], stdin=subprocess.PIPE,
                             **console_child.child_kwargs(redirected=True))
    try:
        assert wait_job.pid_alive(child.pid)
        assert run("--pid", str(child.pid), "--timeout", "0.2") == 2
    finally:
        child.kill()
        child.wait()
    assert not wait_job.pid_alive(child.pid)
    assert run("--pid", str(child.pid), "--timeout", "1") == 0
    marker = tmp_path / "m"
    assert run("--exists", str(marker), "--timeout", "0.1") == 2
    marker.write_text("x")
    assert run("--exists", str(marker), "--timeout", "1") == 0


def test_usage_error_and_timeout_cap():
    assert run() == 3
    assert wait_job.MAX_WAIT_S <= 540


def test_tokens_condition_uses_the_fake_pool(tmp_path, monkeypatch):
    monkeypatch.setenv("MC2_BUILD_TOKEN_DIR", str(tmp_path))
    monkeypatch.setenv("MC2_BUILD_POOL_FILE", str(tmp_path / "none"))
    assert run("--tokens", "--timeout", "1") == 0


def test_merge_gate_argparse_exit_is_failed(monkeypatch, capsys):
    for text in (
        "usage: merge_gate.py [-h]\n",
        "merge_gate.py: error: invalid comparison base origin/main\n",
        "[merge_gate] PASS wall=1.0s\nmerge_gate.py: error: invalid base\n",
    ):
        monkeypatch.setattr(wait_job, "read_tail", lambda path, text=text: text)
        assert run("--log", "gate-attempt.log", "--done", r"\[merge_gate\] PASS wall=", "--timeout", "0") == 1
        assert capsys.readouterr().out.startswith("FAILED after")


def test_other_program_usage_does_not_fail_waiter(monkeypatch):
    monkeypatch.setattr(wait_job, "read_tail", lambda path: "usage: other.py [-h]\nother.py: error: example\n")
    assert run("--log", "other.log", "--done", "finished", "--timeout", "0") == 2
