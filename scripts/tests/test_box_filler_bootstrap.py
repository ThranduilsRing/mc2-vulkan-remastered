"""Box filler must self-heal after its install/src/gamerun are wiped (12-10 outage), and must track main, not nifty."""
import shutil
import importlib
import re
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
BOX = ROOT / "tools" / "box"
sys.path[:0] = [str(BOX), str(ROOT / "scripts")]

SYNC = (BOX / "filler" / "sync.sh").read_text(encoding="utf-8")
RUNJOB = (BOX / "filler" / "run_job.py").read_text(encoding="utf-8")
CLEAN = (BOX / "lane_cleanup.sh").read_text(encoding="utf-8")


def test_sync_has_no_hard_gamerun_dependency():
    # src clone: mirror first, gamerun/src only as a fallback
    assert re.search(r'git clone -q "\$MIRROR" \$F/src.*\|\| git clone -q /workspace/gamerun/src', SYNC)
    # install seed: a chain that ends in golden-install / seed-install, never gamerun/install alone
    assert "/workspace/golden-install" in SYNC and "/workspace/seed-install" in SYNC
    assert "cp -al /workspace/gamerun/install" not in SYNC


def test_sync_mirror_tracks_main_not_nifty():
    assert "+refs/heads/main:refs/filler/nifty" in SYNC
    assert "refs/heads/claude/nifty-mendeleev" not in SYNC.split("elif")[0]


def test_run_job_runs_without_src_checkout():
    # console_child.py ships beside filler/ in a deployed release; the path list must include it
    assert "parents[1]" in RUNJOB.split("import console_child")[0]


def test_run_job_sets_mc2_dev():
    # the engine ignores MC2_* test hooks (ENV_POLICY) unless MC2_DEV=1; the filler's --mission run died argv_error without it
    assert 'MC2_DEV="1"' in RUNJOB


def test_lane_cleanup_merged_into_main():
    assert "refs/heads/main" in CLEAN and "NIFTY_KEY=${NIFTY_KEY:-claude_main}" in CLEAN
    assert "claude_nifty-mendeleev" not in CLEAN


def test_syntax_of_shell_scripts():
    for f in (BOX / "filler" / "sync.sh", BOX / "lane_cleanup.sh"):
        assert subprocess.run([shutil.which("bash") or "bash", "-n"], input=f.read_bytes().replace(b"\r\n", b"\n")).returncode == 0  # background-launch: allow bash -n syntax check of a repo script; test only, never the game


def test_autosync_bootstraps_without_current_sha(tmp_path, monkeypatch):
    import box_supervisor as sup
    importlib.reload(sup)
    filler = tmp_path / "filler"
    filler.mkdir()                                  # no current_sha: the install was wiped
    monkeypatch.setattr(sup, "FILLER", str(filler))
    monkeypatch.setattr(sup, "git_mirror", lambda *a: (0, "a" * 40) if a[0] == "rev-parse" else (0, ""))
    monkeypatch.setattr(sup, "PUEUE", "echo")
    seen = []
    monkeypatch.setattr(sup.subprocess, "run", lambda cmd, **k: seen.append(cmd) or subprocess.CompletedProcess(cmd, 0, "queued", ""))
    monkeypatch.setattr(sup, "log", lambda *a, **k: None)
    state = {"synced_tried": []}
    assert sup.autosync(state, 10_000_000, holders=set()) == "queued"
    assert any("sync.sh" in " ".join(c) for c in seen)
    assert sup.NIFTY == "refs/heads/main"


def test_autosync_up_to_date_when_sha_matches(tmp_path, monkeypatch):
    import box_supervisor as sup
    filler = tmp_path / "filler"
    filler.mkdir()
    (filler / "current_sha").write_text("b" * 40)
    monkeypatch.setattr(sup, "FILLER", str(filler))
    monkeypatch.setattr(sup, "git_mirror", lambda *a: (0, "b" * 40))
    assert sup.autosync({"synced_tried": []}, 1, holders=set()) == "up to date"


def test_sync_configures_imgui_on_and_reconfigures_a_tree_without_it():
    # 12-10 main red: a filler tree configured without MC2_IMGUI=ON (option default OFF) compiled ImGui out; the first HUD frame SIGSEGV'd (GImGui null)
    cfg = SYNC[SYNC.index("cmake -S ."):SYNC.index("configure.log")]
    assert "-DMC2_IMGUI=ON" in cfg
    assert 'grep -q "^MC2_IMGUI:BOOL=ON" build64-ninja/CMakeCache.txt' in SYNC and "rm -f build64-ninja/build.ninja" in SYNC


def test_run_job_env_not_swallowed_by_comment():
    # a '#' comment inside the env=dict(...) line once swallowed MC2_UI_COMMAND_FILE: no bench rows, every pose FAILed with cpu_rows=0
    import ast
    tree = ast.parse(RUNJOB)
    kws = {k.arg for n in ast.walk(tree) if isinstance(n, ast.Call) and getattr(n.func, "id", "") == "dict" for k in n.keywords}
    assert {"MC2_DEV", "MC2_UI_COMMAND_FILE", "MC2_DETERMINISTIC_RNG", "FILLER_GPU"} <= kws
