#!/usr/bin/env python3
"""console_child.child_kwargs(): an stdio-inheriting child keeps its output and
exit code when the PARENT is non-interactive.

The regression this pins: `creationflags=CREATE_NO_WINDOW` on a child that
inherits stdio gave it a fresh hidden console, so a pipe-attached parent saw no
output from it (tools/build_contract_harnesses.py --run printed nothing after
"running suite..."). The scenarios are run in a real throw-away parent process
because the behaviour depends on that process's console, not on pytest's.

Run:
  py -3 -m pytest scripts/tests/test_console_child.py -v
"""
from __future__ import annotations

import os
import subprocess
import sys
import textwrap
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))

import console_child  # noqa: E402

win32 = pytest.mark.skipif(sys.platform != "win32", reason="Win32 console semantics")

DETACHED_PROCESS = 0x00000008

# The spawned child: prints on both streams and exits non-zero.
CHILD = "import sys; print('CHILD-OUT'); sys.stdout.flush(); sys.stderr.write('CHILD-ERR\\n'); sys.exit(7)"

# The parent script. MODE=raw reproduces the burn-down pattern; MODE=helper uses
# console_child.child_kwargs(). It reports the child's rc on its own stdout.
PARENT = textwrap.dedent("""
    import subprocess, sys
    sys.path.insert(0, {scripts!r})
    import console_child
    mode = sys.argv[1]
    print('PARENT-START', flush=True)
    if mode == 'raw':
        kw = dict(creationflags=console_child.CREATE_NO_WINDOW)
    else:
        kw = console_child.child_kwargs()
    rc = subprocess.run([sys.executable, '-c', {child!r}], **kw).returncode
    print('PARENT-RC=%d' % rc, flush=True)
    print('HAS-CONSOLE=%s' % console_child.has_console(), flush=True)
""").format(scripts=str(ROOT / "scripts"), child=CHILD)


def _run_parent(mode: str, detached: bool) -> subprocess.CompletedProcess:
    """Run PARENT as a pipe-attached process, with or without a console."""
    flags = DETACHED_PROCESS if detached else 0
    # background-launch: allow test must spawn a consoled parent to reproduce the lost-output case
    return subprocess.run([sys.executable, "-c", PARENT, mode],
                          capture_output=True, text=True, creationflags=flags, timeout=60)


@win32
def test_consoleless_parent_helper_propagates_output_and_rc():
    # The hard case: parent with NO console (MCP server / hook / GUI-launched)
    # and a pipe for stdout. The flag is needed here, and must not eat output.
    r = _run_parent("helper", detached=True)
    assert "PARENT-START" in r.stdout, r.stderr
    assert "HAS-CONSOLE=True" in r.stdout, "detached parent adopted the shared hidden console"
    assert "PARENT-RC=7" in r.stdout
    assert "CHILD-OUT" in r.stdout
    assert "CHILD-ERR" in r.stderr
    # Ordering: parent text buffered before the spawn lands before the child's.
    assert r.stdout.index("PARENT-START") < r.stdout.index("CHILD-OUT")


@win32
def test_raw_flag_in_consoleless_parent_loses_output_control():
    # Documents the root cause. If Windows ever stops hiding the output this
    # becomes a skip, not a failure: the premise of the helper is gone.
    r = _run_parent("raw", detached=True)
    assert "PARENT-RC=7" in r.stdout, "exit code still propagates"
    if "CHILD-OUT" in r.stdout:
        pytest.skip("CREATE_NO_WINDOW no longer swallows inherited stdio on this Windows")
    assert "CHILD-OUT" not in r.stdout and "CHILD-ERR" not in r.stderr


@win32
def test_parent_with_console_behaves_like_before():
    # Pipe-attached parent that still has a console (agent shell, ConPTY, CI):
    # no flag is applied, the child shares the console and its output flows.
    r = _run_parent("helper", detached=False)
    assert "PARENT-RC=7" in r.stdout
    assert "CHILD-OUT" in r.stdout
    assert "CHILD-ERR" in r.stderr


def test_kwargs_passthrough_when_console_present(monkeypatch):
    monkeypatch.setattr(console_child, "has_console", lambda: True)
    assert console_child.child_kwargs(cwd="x", env={"a": "b"}) == dict(cwd="x", env={"a": "b"}, **({"creationflags": subprocess.BELOW_NORMAL_PRIORITY_CLASS} if sys.platform == "win32" else {}))


@win32
def test_kwargs_forward_std_handles_when_headless(monkeypatch):
    monkeypatch.setattr(console_child, "has_console", lambda: False)
    monkeypatch.setattr(console_child, "_adopt_shared_console", lambda: False)
    kw = console_child.child_kwargs(creationflags=0x200, stderr=subprocess.STDOUT)
    assert kw["creationflags"] == 0x200 | console_child.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS
    assert kw["stderr"] == subprocess.STDOUT, "caller's explicit stream wins"
    assert "stdout" in kw and "stdin" in kw


@win32
def test_redirected_headless_adds_only_the_flag(monkeypatch):
    """A call that captures/redirects supplies its own std handles; forwarding ours
    would raise 'stdout and stderr arguments may not be used with capture_output'."""
    monkeypatch.setattr(console_child, "has_console", lambda: False)
    monkeypatch.setattr(console_child, "_adopt_shared_console", lambda: False)
    kw = console_child.child_kwargs(redirected=True)
    assert kw == {"creationflags": console_child.CREATE_NO_WINDOW | subprocess.BELOW_NORMAL_PRIORITY_CLASS}
    # background-launch: allow kw is console_child.child_kwargs(redirected=True) output under a patched has_console
    r = subprocess.run([sys.executable, "-c", "print('x')"], capture_output=True,
                       text=True, **kw)
    assert r.stdout.strip() == "x"


def test_redirected_with_console_adds_nothing(monkeypatch):
    """The conhost-per-child incident: a consoled parent must add no window flag."""
    monkeypatch.setattr(console_child, "has_console", lambda: True)
    assert console_child.child_kwargs(redirected=True) == ({"creationflags": subprocess.BELOW_NORMAL_PRIORITY_CLASS} if sys.platform == "win32" else {})


def test_run_console_marks_check_output_as_redirected(monkeypatch):
    def check_output(argv, **kwargs):
        return argv, kwargs

    def child_kwargs(*, redirected, **kwargs):
        assert redirected
        return kwargs

    monkeypatch.setattr(subprocess, "check_output", check_output)
    monkeypatch.setattr(console_child, "child_kwargs", child_kwargs)
    argv = ["git", "rev-parse", "HEAD"]
    assert console_child.run_console(subprocess.check_output, ["git", "rev-parse", "HEAD"], text=True) == (
        argv, {"text": True}
    )


def test_nofocus_hidden_kwargs_follows_the_console_rule(monkeypatch):
    """hidden_kwargs() (the smoke_lib form, ~50 callers) must not allocate a hidden
    console per child from a consoled parent -- same rule as child_kwargs()."""
    from smoke_lib import nofocus
    monkeypatch.setattr(nofocus, "has_console", lambda: True)
    assert "creationflags" not in nofocus.hidden_kwargs()
    if sys.platform == "win32":
        monkeypatch.setattr(nofocus, "has_console", lambda: False)
        monkeypatch.setattr(nofocus, "_adopt_shared_console", lambda: False)
        assert nofocus.hidden_kwargs()["creationflags"] & nofocus.CREATE_NO_WINDOW


SHARED = textwrap.dedent("""
    import subprocess, sys
    sys.path.insert(0, {scripts!r})
    import console_child
    print('BEFORE=%s' % console_child.has_console(), flush=True)
    kw1 = console_child.child_kwargs()
    kw2 = console_child.child_kwargs()
    print('AFTER=%s' % console_child.has_console(), flush=True)
    print('FLAG=%s' % bool((kw1.get('creationflags', 0) | kw2.get('creationflags', 0)) & console_child.CREATE_NO_WINDOW), flush=True)
    print('RC=%d' % subprocess.run([sys.executable, '-c', {child!r}], **kw2).returncode, flush=True)
    print('RED=%s' % sorted(console_child.child_kwargs(redirected=True)), flush=True)
""").format(scripts=str(ROOT / "scripts"), child=CHILD)


@win32
def test_consoleless_parent_adopts_one_shared_console_no_flag():
    r = subprocess.run([sys.executable, "-c", SHARED], capture_output=True, text=True,
                       creationflags=DETACHED_PROCESS, timeout=60)  # background-launch: allow detached no-console parent premise
    assert "BEFORE=False" in r.stdout, r.stderr
    assert "AFTER=True" in r.stdout
    assert "FLAG=False" in r.stdout, "no CREATE_NO_WINDOW once the console is shared"
    assert "RC=7" in r.stdout and "CHILD-OUT" in r.stdout and "CHILD-ERR" in r.stderr
    assert "RED=['creationflags']" in r.stdout


@win32
def test_adopt_failure_falls_back_to_flag(monkeypatch):
    monkeypatch.setattr(console_child, "has_console", lambda: False)
    monkeypatch.setattr(console_child, "_adopt_shared_console", lambda: False)
    assert console_child.child_kwargs(redirected=True)["creationflags"] & console_child.CREATE_NO_WINDOW


@win32
def test_scratch_env_redirects_c_drive_temp(tmp_path):
    env = {"TEMP": r"C:\Users\user\AppData\Local\Temp", "TMP": "c:/x", "TMPDIR": "G:/keep", "MC2_TMP": str(tmp_path / "scratch")}
    out = console_child.scratch_env(env)
    assert out["TEMP"] == out["TMP"] == str(tmp_path / "scratch")
    assert out["TMPDIR"] == "G:/keep"          # already off C: -> kept
    assert (tmp_path / "scratch").is_dir()
    assert env["TEMP"].startswith("C:")            # input not mutated


@win32
def test_scratch_env_sets_missing_and_opt_out(tmp_path):
    out = console_child.scratch_env({"MC2_TMP": str(tmp_path)})
    assert out["TEMP"] == out["TMP"] == out["TMPDIR"] == str(tmp_path)
    keep = {"TEMP": "C:/t", "MC2_KEEP_TEMP": "1"}
    assert console_child.scratch_env(keep)["TEMP"] == "C:/t"




def test_shared_console_helper_is_never_pythonw(monkeypatch):
    """12-18 21:26 (owner: "python flashes ... take the keyboard/mouse focus"): under pythonw the helper was pythonw (no console), so the
    shared console never formed and every child of the scheduled dispatch made its own console. The helper is the console python.exe."""
    monkeypatch.setattr(console_child, "_PY_EXE", [r"C:\Py\python.exe"])
    argv = console_child.helper_argv()
    assert argv[0].lower().endswith("python.exe") and "-c" in argv


@win32
def test_pythonw_parent_adopts_one_shared_console_and_children_get_no_window_flag(tmp_path):
    """A console-less pythonw parent (the mc2-dispatch task shape) attaches ONE hidden console; child_kwargs then adds no CREATE_NO_WINDOW,
    so its git/python children share that console and none of them creates (or focuses) a console window of its own."""
    pyw = Path(sys.executable).with_name("pythonw.exe")
    if not pyw.is_file():
        pytest.skip("no pythonw.exe next to this python")
    out = tmp_path / "out.txt"
    script = tmp_path / "parent.py"
    script.write_text(textwrap.dedent(f"""
        import subprocess, sys
        sys.path.insert(0, {str(ROOT / "scripts")!r})
        import console_child
        before = console_child.has_console()
        kw = console_child.child_kwargs(redirected=True)
        r = subprocess.run([sys.executable.replace("pythonw.exe", "python.exe"), "-c",  # background-launch: allow test child python, never the game
                            "import ctypes; b=(ctypes.c_uint*8)(); print(ctypes.windll.kernel32.GetConsoleProcessList(b, 8))"],
                           capture_output=True, text=True, **kw)
        open({str(out)!r}, "w").write(f"{{before}} {{console_child._SHARED_CONSOLE}} {{kw['creationflags'] & 0x08000000}} {{r.stdout.strip()}}")
    """), encoding="utf-8")
    subprocess.run([str(pyw), str(script)], timeout=60, creationflags=0x08000000)   # background-launch: allow test parent, pythonw has no console
    before, shared, nowin, nproc = out.read_text().split()
    assert before == "False" and shared == "True" and nowin == "0"
    assert int(nproc) >= 3   # helper + parent + child share the one console


def test_test_runner_children_are_never_pythonw(monkeypatch):
    """12-19 01:30 main bc4181935 RED: the mc2-main-verify task runs pyw -> pythonw, run_tools_tests spawned pytest with sys.executable
    (pythonw), and every test spawning sys.executable lost its child's stdout and exit code. Test children run under python_exe()."""
    import run_tools_tests as rtt
    assert rtt.PYTEST[0] == rtt.PY == console_child.python_exe()[0]
    assert not os.path.basename(rtt.PY).lower().startswith("pythonw")


@win32
def test_scratch_env_replaces_windows_temp_fallback_and_missing(tmp_path):
    for env in ({"TEMP": r"C:\WINDOWS\TEMP", "TMP": r"C:\WINDOWS\TEMP"}, {}):
        out = console_child.scratch_env({**env, "MC2_TMP": str(tmp_path)})
        assert out["TEMP"] == out["TMP"] == str(tmp_path)


@win32
def test_scratch_env_leaves_temp_alone_when_the_module_was_copied_without_smoke_lib(tmp_path):
    """laptop_gate copies console_child.py alone to the laptop: there is no paths.py beside it and the PC's scratch root means nothing there."""
    import importlib.util
    import shutil
    alone = tmp_path / "console_child.py"
    shutil.copy2(console_child.__file__, alone)
    spec = importlib.util.spec_from_file_location("console_child_alone", alone)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    saved = sys.modules.pop("smoke_lib.paths", None)
    try:
        assert mod.scratch_env({"TEMP": "C:/mc2gate/tmp"}) == {"TEMP": "C:/mc2gate/tmp"}
    finally:
        if saved is not None:
            sys.modules["smoke_lib.paths"] = saved


def test_ninja_build_main_forces_scratch_env_first():
    src = (Path(__file__).resolve().parents[1] / "ninja_build.py").read_text(encoding="utf-8")
    body = src.split("def main():", 1)[1]
    assert body.index("os.environ.update(console_child.scratch_env())") < body.index("provision()")
