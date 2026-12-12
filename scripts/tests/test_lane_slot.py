"""lane_slot slot selection / release and the fixed sccache base-dir list."""
import os
import sys
from pathlib import Path

import pytest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
sys.path.insert(0, os.path.join(ROOT, "tools"))
sys.path.insert(0, os.path.join(ROOT, "scripts"))
import configure_ninja  # noqa: E402
import lane_slot  # noqa: E402


def info(n, exists=True, clean=True, claimed=False, merged=True, branch=None):
    return {"path": lane_slot.SLOT_PATHS[n - 1], "exists": exists, "clean": clean, "claimed": claimed, "merged": merged, "branch": branch}


@pytest.mark.parametrize("damaged", ["HEAD", "refs/heads/broken"])
def test_status_and_doctor_report_corrupt_linked_worktree(tmp_path, monkeypatch, capsys, damaged):
    repo, broken = tmp_path / "repo", tmp_path / "broken"
    repo.mkdir()

    def git(root, *args):
        rc, out, err = lane_slot.git(str(root), *args)
        assert rc == 0, err
        return out

    git(repo, "init", "-b", "healthy")
    git(repo, "-c", "user.name=Test", "-c", "user.email=test@example.invalid",
        "commit", "--allow-empty", "-m", "initial")
    git(repo, "worktree", "add", "-b", "broken", str(broken))
    broken_meta = Path(git(broken, "rev-parse", "--absolute-git-dir"))
    last = (broken_meta / "logs/HEAD").read_text().splitlines()[-1]
    corrupt = broken_meta / damaged if damaged == "HEAD" else repo / ".git" / damaged
    corrupt.write_bytes(bytes(41))
    monkeypatch.setattr(lane_slot, "MAIN_ROOT", str(repo))
    monkeypatch.setattr(lane_slot, "known_slots", lambda: [str(broken), str(repo)])
    monkeypatch.setattr(lane_slot, "claims", dict)
    monkeypatch.setattr(lane_slot, "strip_stale_excludes", lambda: None)

    if damaged == "HEAD":
        assert lane_slot.main(["status"]) == 0
        status = capsys.readouterr().out
        assert f"BROKEN  {broken}" in status and "healthy" in status
    assert lane_slot.main(["doctor"]) == 0
    report = capsys.readouterr().out
    assert f"BROKEN  {broken.as_posix()}" in report and last in report
    assert f"BROKEN  {repo.as_posix()}" not in report and corrupt.read_bytes() == bytes(41)


def test_warm_selection_uses_linked_revision_and_cache(tmp_path, monkeypatch):
    import make_wt
    tip = "a" * 40
    def slot(n, sha, dirty=0, current=True):
        root = tmp_path / str(n)
        build = root / configure_ninja.DEFAULT_TREE
        build.mkdir(parents=True)
        for name in ("build.ninja", ".ninja_log", ".ninja_deps"):
            (build / name).write_bytes(b"data")
        rev = configure_ninja.launcher_rev() if current else "obsolete"
        (build / "CMakeCache.txt").write_text(f"MC2_COMPILE_CACHE:BOOL=ON\nMC2_CC_LAUNCHER_REV:STRING={rev}\n")
        (build / "mc2.exe").write_bytes(f"MC2FP1|{sha}|{dirty}|lane|unknown|src|FP1END".encode())
        return dict(info(n), path=str(root))

    def git(root, cmd, *args):
        if cmd == "rev-parse":
            assert args[-1] == "topic^{commit}"
            return 0, tip, ""
        assert cmd == "diff" and args[-2] == tip
        return 0, {"b" * 40: "common.h", "c" * 40: "one.cpp"}[args[-3]], ""

    monkeypatch.setattr(lane_slot, "git", git)
    stale, dirty = slot(1, tip, current=False), slot(2, tip, dirty=1)
    header, source, exact = slot(3, "b" * 40), slot(4, "c" * 40), slot(5, tip[:12])
    cold = dict(info(6), path=str(tmp_path))
    slots = [cold, stale, dirty, header, source, exact]
    assert lane_slot.pick_slot(slots, "topic") == (exact["path"], False)
    assert make_wt._pick(slots, {}, "lane", None, "topic") == (exact["path"], False)
    header["branch"] = "topic"
    assert make_wt._pick(slots, {}, "lane", "topic", "topic") == (header["path"], False)
    exact["claimed"] = True
    assert lane_slot.pick_slot(slots, "topic") == (source["path"], False)
    source["clean"] = False
    assert lane_slot.pick_slot(slots, "topic") == (header["path"], False)
    assert lane_slot.pick_slot([cold, stale], "topic") == (stale["path"], False)


def test_picks_first_free_skipping_dirty_claimed_unmerged():
    infos = [info(1, clean=False), info(2, claimed=True), info(3, merged=False, branch="x"), info(4)] + [info(n, exists=False) for n in range(5, lane_slot.MAX_SLOTS + 1)]
    assert lane_slot.pick_slot(infos) == (lane_slot.SLOT_PATHS[3], False)


def test_creates_next_slot_when_none_free():
    infos = [info(1, clean=False)] + [info(n, exists=False) for n in range(2, lane_slot.MAX_SLOTS + 1)]
    assert lane_slot.pick_slot(infos) == (lane_slot.SLOT_PATHS[1], True)


def test_count_source_of_truth():
    import scratch_reap
    assert configure_ninja.SLOT_COUNT == lane_slot.MAX_SLOTS == scratch_reap.SLOT_COUNT == 7
    assert lane_slot.pick_slot([info(n, claimed=True) for n in range(1, lane_slot.MAX_SLOTS + 1)]) is None


def test_acquire_never_inspects_or_recreates_retiring_slots(monkeypatch):
    seen = []
    monkeypatch.setattr(lane_slot, "strip_stale_excludes", lambda: None)
    monkeypatch.setattr(lane_slot, "claimed_worktrees", lambda: set())
    def inspect(path, claimed):
        seen.append(path)
        return dict(path=path, exists=True, clean=True, claimed=True, merged=True)
    monkeypatch.setattr(lane_slot, "slot_info", inspect)
    monkeypatch.setattr(lane_slot, "git", lambda *a: pytest.fail("must not create a worktree"))
    with pytest.raises(SystemExit, match="all 7 slots are busy"):
        lane_slot._claim_slot("claude/test", None, False)
    assert seen == [f"A:/Games/mc2-slot{n:02d}" for n in range(1, 8)]


def test_status_discovers_retiring_worktrees(monkeypatch, capsys):
    monkeypatch.setattr(lane_slot, "strip_stale_excludes", lambda: None)
    monkeypatch.setattr(lane_slot, "claims", lambda: {})
    monkeypatch.setattr(lane_slot.glob, "glob", lambda p: ["A:/Games/mc2-slot08"])
    monkeypatch.setattr(lane_slot, "git", lambda *a: (0, "worktree A:/Games/mc2-slot09", ""))
    monkeypatch.setattr(lane_slot, "slot_info", lambda p, c: dict(
        path=p, exists=p.endswith("08"), clean=True, claimed=False, merged=True, branch=None))
    lane_slot.status()
    lines = capsys.readouterr().out.splitlines()
    assert any("slot08" in line and "RETIRING" in line for line in lines)
    assert any("slot09" in line and "gone" in line for line in lines)


def test_release_refuses_dirty_and_non_slot(monkeypatch):
    monkeypatch.setattr(lane_slot, "known_slots", lambda: lane_slot.SLOT_PATHS)
    monkeypatch.setattr(lane_slot, "slot_info", lambda p, c: info(1, clean=False, branch="b"))
    monkeypatch.setattr(lane_slot.os.path, "isdir", lambda p: True)
    with pytest.raises(SystemExit, match="uncommitted"):
        lane_slot.release(lane_slot.SLOT_PATHS[0])
    with pytest.raises(SystemExit, match="not a slot"):
        lane_slot.release("A:/Games/mc2-main")


def test_install_dirs_never_protected():
    assert lane_slot.install_dirs("claude/foo") == ["G:/mc2-installs/claude/foo", "G:/mc2-installs/foo"]
    assert lane_slot.install_dirs("owner-test-1") == []


def test_install_is_keyed_by_slot_number():
    assert lane_slot.slot_install("A:/Games/mc2-slot02") == "G:/mc2-installs/pc-lane-02"
    assert lane_slot.slot_install("A:\\Games\\mc2-slot12") == "G:/mc2-installs/pc-lane-12"


def test_slot_info_merge_rules(monkeypatch, tmp_path):
    calls = {"merge-base": 1, "rev-parse": 1}
    fake = {"status": (0, "", ""), "symbolic-ref": (0, "claude/x", "")}
    monkeypatch.setattr(lane_slot, "git", lambda root, *a: fake.get(a[0]) or (calls[a[0]], "", ""))
    i = lane_slot.slot_info(str(tmp_path), set())
    assert i["clean"] and not i["merged"] and not lane_slot.is_free(i)
    calls["merge-base"] = 0
    assert lane_slot.is_free(lane_slot.slot_info(str(tmp_path), set()))
    assert not lane_slot.is_free(lane_slot.slot_info(str(tmp_path), {lane_slot.norm(str(tmp_path))}))


def test_fixed_root_list():
    r = configure_ninja.SCCACHE_FIXED_ROOTS
    assert "A:/Games/mc2-main" in r and "G:/mc2-installs/_precheck/tree" in r
    assert [p for p in r if "/mc2-slot" in p] == lane_slot.SLOT_PATHS
    env = configure_ninja.compile_cache_env("A:/Games/mc2-whatever")
    assert env["SCCACHE_BASEDIRS"].split(";") == r  # constant, independent of the root


def test_registered_worktrees_never_change_the_cache_roots(monkeypatch, tmp_path):
    """The list is constant: an ad-hoc worktree under G:/mc2-tmp/wt-* used to be appended (39 roots wanted, 37 on the server) and
    could never be applied on a busy host; now only the fixed pool shares the cache."""
    calls = []
    monkeypatch.setattr(configure_ninja.subprocess, "run", lambda *a, **k: calls.append(a))
    env = configure_ninja.compile_cache_env(str(tmp_path))
    assert env["SCCACHE_BASEDIRS"].split(";") == configure_ninja.SCCACHE_FIXED_ROOTS and not calls


def test_pool_roots_are_fixed_and_cache_covered():
    pool = configure_ninja.WT_POOL_ROOTS
    assert pool == [f"G:/mc2-tmp/wt-pool-{n:02d}" for n in range(1, 9)]
    assert all(configure_ninja.root_in_fixed_list(p) for p in pool)
    assert not configure_ninja.root_in_fixed_list("G:/mc2-tmp/wt-some-lane")


def test_slot_list_and_retiring_slots_agree():
    """SLOT_COUNT drives the fixed roots, the slot paths and the scratch pool; slot11 is retiring, never pooled, never a cache root."""
    assert len(lane_slot.SLOT_PATHS) == configure_ninja.SLOT_COUNT
    assert lane_slot.RETIRING_SLOTS == ["A:/Games/mc2-slot11"]
    assert not set(lane_slot.RETIRING_SLOTS) & set(lane_slot.SLOT_PATHS)
    assert not any("slot11" in r for r in configure_ninja.SCCACHE_FIXED_ROOTS)
    assert set(lane_slot.RETIRING_SLOTS) <= set(lane_slot.known_slots())


def test_foreign_root_is_refused_unless_cold_allowed(monkeypatch, capsys):
    class R:
        stdout = ""
        returncode = 0
    monkeypatch.setattr(configure_ninja.subprocess, "run", lambda *a, **k: R())
    monkeypatch.setattr(configure_ninja.os, "name", "posix")
    monkeypatch.delenv("MC2_ALLOW_COLD", raising=False)
    with pytest.raises(SystemExit, match="REFUSED.*make_wt.py"):
        configure_ninja.ensure_cache_server("A:/Games/mc2-lane9", {"SCCACHE_DIR": "G:/x"})
    with pytest.raises(SystemExit, match="REFUSED"):
        configure_ninja.ensure_cache_server("G:/mc2-tmp/wt-adhoc", {"SCCACHE_DIR": "G:/x"})
    monkeypatch.setenv("MC2_ALLOW_COLD", "1")
    configure_ninja.ensure_cache_server("A:/Games/mc2-lane9", {"SCCACHE_DIR": "G:/x"})
    assert "MC2_ALLOW_COLD=1" in capsys.readouterr().out
    monkeypatch.delenv("MC2_ALLOW_COLD")
    for root in ("A:/Games/mc2-slot03", "G:/mc2-tmp/wt-pool-05", "G:/mc2-tmp/wt-pool-05/build64-ninja"):
        configure_ninja.ensure_cache_server(root, {"SCCACHE_DIR": "G:/x"})
        assert "WARNING" not in capsys.readouterr().out


def test_launcher_remaps_any_foreign_root(tmp_path, monkeypatch):
    sys.path.insert(0, os.path.join(ROOT, "scripts"))
    import cc_launcher  # noqa: E402
    monkeypatch.delenv("SCCACHE_BASEDIRS", raising=False)
    own, foreign = tmp_path / "own", tmp_path / "wt" / "lane-x"
    nested = own / ".claude" / "worktrees" / "x"
    for base in (own, foreign, nested):
        (base / "code").mkdir(parents=True)
        (base / "code" / "x.h").write_text("x")
    sdk = tmp_path / "sdk" / "um" / "windows.h"
    sdk.parent.mkdir(parents=True)
    sdk.write_text("x")
    own_x = own / "code" / "x.h"
    assert cc_launcher.remap(str(foreign / "code" / "x.h"), str(own), []) == str(own_x)
    # a path under own but not own + separator (sibling prefix) is foreign, not own
    sib = tmp_path / "own-old" / "code"
    sib.mkdir(parents=True)
    (sib / "x.h").write_text("x")
    assert cc_launcher.remap(str(sib / "x.h"), str(own), []) == str(own_x)
    # nested worktree inside own is under own: kept
    assert cc_launcher.remap(str(nested / "code" / "x.h"), str(own), []) == str(nested / "code" / "x.h").replace("\\", "/")
    assert cc_launcher.remap(str(sdk), str(own), []) == str(sdk).replace("\\", "/")


# ---- slot liveness: a busy slot with no lane activity is reported STALE, never freed (claudewatch gap review fix 8)
def test_slot_stale_rules():
    busy = info(1, merged=False, claimed=True)
    assert lane_slot.slot_stale(busy, claim_age_s=9 * 3600, idle_secs=5 * 3600)[0] is True
    assert "STALE" in lane_slot.slot_stale(busy, claim_age_s=9 * 3600, idle_secs=5 * 3600)[1]
    assert lane_slot.slot_stale(busy, claim_age_s=9 * 3600, idle_secs=120)[0] is False     # fresh file activity
    assert lane_slot.slot_stale(busy, claim_age_s=300, idle_secs=5 * 3600)[0] is False     # freshly registered lane
    assert lane_slot.slot_stale(busy, claim_age_s=9 * 3600, idle_secs=5 * 3600, warm_live=True)[0] is False
    assert lane_slot.slot_stale(info(1), claim_age_s=None, idle_secs=None)[0] is False     # a free slot is never stale
    assert lane_slot.slot_stale(info(1, exists=False), None, None)[0] is False
    assert lane_slot.slot_stale(info(1, clean=False, claimed=False), None, 99999)[0] is True   # dirty, unclaimed, silent


def test_slot_idle_secs_uses_reflog_notes_and_build_logs_not_the_index(tmp_path):
    now = 1_800_000_000.0
    assert lane_slot.slot_idle_secs(str(tmp_path), now) is None
    gd = tmp_path / ".git"
    (gd / "logs").mkdir(parents=True)
    (gd / "logs" / "HEAD").write_text("x")
    os.utime(gd / "logs" / "HEAD", (now - 5 * 3600, now - 5 * 3600))
    (gd / "index").write_text("x")                                            # refreshed by git status itself: must not count
    assert int(lane_slot.slot_idle_secs(str(tmp_path), now)) == 5 * 3600
    (tmp_path / "notes").mkdir()
    (tmp_path / "notes" / "state.md").write_text("x")
    os.utime(tmp_path / "notes" / "state.md", (now - 120, now - 120))
    os.utime(tmp_path / "notes", (now - 120, now - 120))
    assert int(lane_slot.slot_idle_secs(str(tmp_path), now)) == 120


def test_slot_idle_secs_follows_a_linked_worktree_gitdir_file(tmp_path):
    now = 1_800_000_000.0
    real = tmp_path / "meta"
    (real / "logs").mkdir(parents=True)
    (real / "logs" / "HEAD").write_text("x")
    os.utime(real / "logs" / "HEAD", (now - 7200, now - 7200))
    wt = tmp_path / "wt"
    wt.mkdir()
    (wt / ".git").write_text(f"gitdir: {real}\n")
    assert int(lane_slot.slot_idle_secs(str(wt), now)) == 7200


def test_status_marks_stale_busy_slot_without_moving_columns_or_freeing(monkeypatch, capsys):
    monkeypatch.setattr(lane_slot, "strip_stale_excludes", lambda: None)
    monkeypatch.setattr(lane_slot, "claims", lambda: {lane_slot.norm(lane_slot.SLOT_PATHS[0]): ("w1-cliff-s1", 9 * 3600)})
    monkeypatch.setattr(lane_slot, "known_slots", lambda: lane_slot.SLOT_PATHS[:2])
    monkeypatch.setattr(lane_slot, "integration", lambda *a: "origin/main")
    monkeypatch.setattr(lane_slot, "slot_info", lambda p, c: info(1 if p == lane_slot.SLOT_PATHS[0] else 2, merged=p != lane_slot.SLOT_PATHS[0],
                                                                  claimed=p == lane_slot.SLOT_PATHS[0], branch="w1-cliff-s1" if p == lane_slot.SLOT_PATHS[0] else None))
    monkeypatch.setattr(lane_slot, "slot_idle_secs", lambda p, now=None: 5 * 3600)
    monkeypatch.setattr(lane_slot, "warm_build_live", lambda p: False)
    lane_slot.status()
    lines = [ln for ln in capsys.readouterr().out.splitlines() if ln.startswith("slot0")]
    assert "STALE: no activity for 5h00m" in lines[0] and lines[0][75:81].strip() == "no" and lines[0][81:].split()[0] == "w1-cliff-s1"
    assert "STALE" not in lines[1] and lines[1][75:81].strip() == "yes"


@pytest.mark.parametrize("contents", ["broken", '{"lanes": []}', None])
def test_claims_refuse_unreadable_registry(tmp_path, monkeypatch, contents):
    registry = tmp_path / "registry.json"
    monkeypatch.setenv("MC2_LANE_REGISTRY_PATH", str(registry))
    if contents is None:
        registry.mkdir()
    else:
        registry.write_text(contents)
    with pytest.raises(SystemExit, match="registry unreadable"):
        lane_slot.claimed_worktrees()


def test_stale_claim_checks_process(monkeypatch):
    import proc
    entry = {"worktree": "held", "name": "owner", "stale": True, "pid": os.getpid()}
    monkeypatch.setattr(lane_slot, "registry_lanes", lambda: [entry])
    assert lane_slot.claimed_worktrees() == {lane_slot.norm("held")}
    monkeypatch.setattr(proc, "pid_alive", lambda pid: False)
    assert not lane_slot.claimed_worktrees()


def test_claimed_missing_slot_is_never_created(monkeypatch):
    import make_wt
    missing = info(1, exists=False, claimed=True)
    assert lane_slot.pick_slot([missing]) is None
    assert lane_slot.pick_slot([missing, info(2, exists=False)]) == (info(2)["path"], True)
    monkeypatch.setattr(make_wt, "POOL", [missing["path"]])
    held = {lane_slot.norm(missing["path"]): ("lane", 0)}
    with pytest.raises(SystemExit, match="missing"):
        make_wt._pick([missing], held, "lane", None, "topic")


@pytest.mark.parametrize("marker", ["warm", "ninja"])
def test_running_slot_excluded_before_ranking_and_continuation(tmp_path, monkeypatch, marker):
    import build_tokens
    import make_wt
    from contextlib import ExitStack
    tree = tmp_path / "build64-ninja"
    tree.mkdir()
    path = str(tmp_path)
    monkeypatch.setattr(make_wt, "POOL", [path])
    monkeypatch.setattr(lane_slot, "git", lambda *args: (0, "", ""))
    with ExitStack() as stack:
        if marker == "warm":
            (tree / "warm.pid").write_text(str(os.getpid()))
        else:
            stack.enter_context(build_tokens._lock_file(tree / ".build.lock"))
        busy = lane_slot.slot_info(path, set())
        assert busy["running"] and busy["clean"] and busy["merged"]
        assert lane_slot.pick_slot([busy, info(2)], "topic") == (info(2)["path"], False)
        busy["branch"] = "topic"
        with pytest.raises(SystemExit, match="running"):
            lane_slot._continuation_slot([busy], "topic")
        with pytest.raises(SystemExit, match="running"):
            make_wt._pick([busy], {lane_slot.norm(path): ("lane", 0)}, "lane", None, "topic")
    if marker == "ninja":
        assert lane_slot.is_free(lane_slot.slot_info(path, set()))
