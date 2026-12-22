"""12-17 F: relief: the lean seed lives on A:, A: install/scratch roots count as lane images, and leaked test scratch is pruned."""
import os
import sys
import time
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
for _p in (ROOT / "tools", ROOT / "tools" / "ops", ROOT / "scripts"):
    if str(_p) not in sys.path:
        sys.path.insert(0, str(_p))

# watchdog puts MC2_WD_MAIN/tools first on sys.path; its default is the shared tools checkout, so a branch behind main then imported main's lane_slot
# with its own older smoke_lib (12-22: ImportError LANE_INSTALL_ROOTS on every branch older than 3569200e6c). This test means its own tree.
os.environ["MC2_WD_MAIN"] = str(ROOT)
import console_child  # noqa: E402
import scratch_reap  # noqa: E402
import watchdog as wd  # noqa: E402
from smoke_lib import host_os  # noqa: E402


def _seed_in_child(env_value):
    """LEAN_SEED_ROOT as a fresh interpreter sees it (a reload here would replace the shared protected tuples other tests compare by identity)."""
    import subprocess
    env = {k: v for k, v in os.environ.items() if k != "MC2_LEAN_SEED"}
    if env_value is not None:
        env["MC2_LEAN_SEED"] = env_value
    code = "import sys; sys.path.insert(0, sys.argv[1]); from smoke_lib.paths import LEAN_SEED_ROOT; print(LEAN_SEED_ROOT)"
    return subprocess.run([sys.executable, "-c", code, str(ROOT / "scripts")], env=env, capture_output=True, text=True,
                          check=True, **console_child.child_kwargs(redirected=True)).stdout.strip()


def test_lean_seed_defaults_to_a_and_honours_env():
    assert _seed_in_child(None) == "A:/mc2-seed/_lean-seed"
    assert _seed_in_child("X:\\seed\\") == "X:/seed"


def test_a_install_and_scratch_roots_are_lane_images():
    assert host_os.is_lane_image("A:\\mc2-installs\\wt-pool-03\\mc2.exe")
    assert host_os.is_lane_image("a:/mc2-tmp/slot01/mc2.exe")
    assert host_os.is_lane_image("A:/mc2-seed/wt-pool-02/mc2.exe")   # pc_run lane_install_root(): installs follow the seed
    assert not host_os.is_lane_image("A:/mc2-installs/owner-test-pilot/mc2.exe")
    assert not host_os.is_lane_image("A:/Games/mc2-opengl/mc2-win64-v0.4/mc2.exe")


def _age(path, hours):
    t = time.time() - hours * 3600
    os.utime(path, (t, t))


def test_prune_test_scratch_removes_only_old_listed_names(tmp_path):
    old = ["tmpzwhbfh0w", "mc2-environment-vfs-1234", "asset-parity-14228-14", "mc2-precheck-receipts-test-99", "simdet_ab12",
           "mc2-build-tokens-test-7", "contracts-fail-x", "mc2_regguard_q"]
    keep = ["wt-pool-01", "slot01", "merge-1217-002757", "161-tools", "jobs", "pytest-of-Joe",
            "wt-pool-11", "orch-prio", "orch-draft", "gpl-finish", "dispatch", "tree-key-1222"]   # 12-22: in use on A: after it became an old root
    for n in old + keep + ["tmpfresh01"]:
        (tmp_path / n).mkdir()
        (tmp_path / n / "f.txt").write_text("x")
    lease = tmp_path / "mc2-host-lease-test-42.queue.lock"
    lease.write_text("")
    for n in old + keep:
        _age(tmp_path / n, 3)
    _age(lease, 3)
    os.chmod(tmp_path / "simdet_ab12" / "f.txt", 0o444)   # read-only file inside: still removed
    n, gone = scratch_reap.prune_test_scratch(str(tmp_path), hours=2, apply=False)
    assert n == len(old) + 1 and all((tmp_path / x).exists() for x in old)   # dry run deletes nothing
    n, gone = scratch_reap.prune_test_scratch(str(tmp_path), hours=2, apply=True)
    assert sorted(gone) == sorted(old + [lease.name])
    assert not any((tmp_path / x).exists() for x in old) and not lease.exists()
    assert all((tmp_path / x).exists() for x in keep + ["tmpfresh01"])


def test_install_gc_reports_test_scratch_prune(tmp_path):
    p = wd.Paths(tmp_path)
    ok, txt = wd.act_install_gc(p, 1_000_000, free_gb=200, runner=lambda: (0, "[lane_slot] gc freed 1.00 GB in 1 dirs\n"), pruner=lambda: 7)
    assert ok and "test scratch pruned 7" in txt


def test_new_install_budget_refuses_under_the_floor():
    from smoke_lib.paths import install_budget_refusal
    gib = 2**30
    assert install_budget_refusal("A:/mc2-seed/x", 20 * gib, free_bytes=60 * gib) is None
    why = install_budget_refusal("A:/mc2-seed/x", 20 * gib, free_bytes=45 * gib)
    assert why and why.startswith("SKIP:") and "30 GiB floor" in why


def test_acquire_budget_checks_the_lane_install_drive_not_full_f(monkeypatch):
    """A merge or lane slot writes its new install on the A: lane root; F: (merge-standing, scratch) only needs its 10 GiB hard floor."""
    from types import SimpleNamespace
    import pytest
    import lane_slot
    monkeypatch.delenv("MC2_MIN_FREE_GB", raising=False)
    monkeypatch.setattr(lane_slot, "LANE_INSTALLS", "A:/lane-installs")
    monkeypatch.setattr(lane_slot, "MAIN_ROOT", "A:/Games/mc2-main")
    monkeypatch.setattr(lane_slot, "SCRATCH", "D:/mc2-tmp")
    free = {"A": 100, "D": 21, "C": 50}
    monkeypatch.setattr(lane_slot.shutil, "disk_usage", lambda p: SimpleNamespace(free=free[str(p)[0].upper()] * 2**30))
    lane_slot.check_disk_budget()          # D: (was F:) at 21 GiB no longer refuses a merge (12-17 DISPATCH-REFUSED merge-1217-042948)
    free["D"] = 5
    with pytest.raises(SystemExit, match=r"D: \(scratch\)"):
        lane_slot.check_disk_budget()
    free["D"], free["A"] = 21, 25
    with pytest.raises(SystemExit, match=r"A: \(installs\)"):
        lane_slot.check_disk_budget()


def test_new_lane_install_on_f_is_refused_with_the_lane_root_path(tmp_path):
    import deploy_payload as dp
    f_root, a_root = "D:/mc2-installs", "A:/mc2-seed"
    why = dp.misplaced_new_install("D:/mc2-installs/terrain-depth-prepass-default-on-1216", f_root, a_root)
    assert why and why.startswith("SKIP:") and "A:/mc2-seed/terrain-depth-prepass-default-on-1216" in why
    assert dp.misplaced_new_install("D:/mc2-installs/merge-standing", f_root, a_root) is None          # merge installs stay on F:
    assert dp.misplaced_new_install("D:/mc2-installs/merge-gate-candidate", f_root, a_root) is None
    assert dp.misplaced_new_install("A:/mc2-seed/lane-x", f_root, a_root) is None
    assert dp.misplaced_new_install(str(tmp_path / "x"), str(tmp_path), str(tmp_path / "lane")) is None   # one volume: nothing to move


def test_pack_scratch_stays_on_the_install_volume(tmp_path, monkeypatch):
    import deploy_payload as dp
    iroot, lroot = tmp_path / "inst", tmp_path / "lane"
    monkeypatch.setattr(dp, "INSTALL_ROOT", str(iroot))
    monkeypatch.setattr(dp, "LANE_INSTALL_ROOT", str(lroot))
    assert dp.pack_scratch_root(lroot / "lane-x") == lroot / "_deploy-packs"
    assert dp.pack_scratch_root(iroot / "merge-standing") == iroot / "_deploy-packs"
    monkeypatch.setenv("MC2_LANE_SCRATCH", str(tmp_path / "scr"))
    assert dp.pack_scratch_root(tmp_path / "owner" / "mc2-win64-v0.4") == tmp_path / "scr"   # never inside the owner's folders


def test_lane_end_reaps_only_the_branch_install(tmp_path, monkeypatch):
    import lane_slot
    f_root, a_root = tmp_path / "f", tmp_path / "a"
    for d in (f_root / "lane-x", a_root / "lane-x", a_root / "wt-pool-02", a_root / "merge-standing", a_root / "lane-y" / "crashes"):
        d.mkdir(parents=True)
        (d / "mc2.exe").write_text("x")
    monkeypatch.setattr(lane_slot, "INSTALLS", str(f_root).replace("\\", "/"))
    monkeypatch.setattr(lane_slot, "LANE_INSTALLS", str(a_root).replace("\\", "/"))
    gone = lane_slot.reap_branch_installs("claude/lane-x", inventory=[])
    assert sorted(Path(g).parent.name for g in gone) == ["a", "f"] and not (a_root / "lane-x").exists()
    assert (a_root / "wt-pool-02").exists() and (a_root / "merge-standing").exists()           # pool install reused; merge install protected
    assert lane_slot.reap_branch_installs("claude/lane-y", inventory=[]) == [] and (a_root / "lane-y").exists()   # crash evidence kept
    held = [(1, [str(a_root / "wt-pool-02" / "mc2.exe")])]
    (a_root / "lane-z").mkdir()
    assert lane_slot.reap_branch_installs("lane-z", inventory=[(2, [str(a_root / "lane-z") + "/mc2.exe"])]) == []   # live process keeps it
    assert held


def test_an_installs_own_mods_folder_does_not_pin_it(tmp_path):
    import lane_slot
    inst = tmp_path / "lane-x"
    (inst / "data").mkdir(parents=True)
    (inst / "mods" / "mco").mkdir(parents=True)
    assert lane_slot._only_own_mods(inst)
    (inst / "mods" / "mco" / "mc2.exe").write_text("x")       # an install hidden inside mods/ stays protected
    assert not lane_slot._only_own_mods(inst)
    (inst / "mods" / "mco" / "mc2.exe").unlink()
    (inst / "owner-test-1").mkdir()
    assert not lane_slot._only_own_mods(inst)


def test_gate_install_may_sit_beside_the_real_seed(tmp_path):
    """F-FLOOR-1217: the standing merge install moved next to the lean seed's real home (A:/mc2-seed) so it hardlinks the seed; merge_gate's
    --install check must accept that parent as well as EROOT/mc2-installs, and nothing else."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("merge_gate_ffloor", ROOT / "scripts" / "merge_gate.py")   # other tests stub sys.modules["merge_gate"]
    merge_gate = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(merge_gate)
    eroot, seed_home = tmp_path / "F", tmp_path / "A" / "mc2-seed"
    (seed_home / "_lean-seed").mkdir(parents=True)
    (eroot / "mc2-installs").mkdir(parents=True)
    assert merge_gate.install_parents(str(eroot)) == {(eroot / "mc2-installs").resolve()}   # no seed link: only the install root
    if os.name == "nt":
        import subprocess
        subprocess.run(["cmd", "/c", "mklink", "/J", str(eroot / "mc2-installs" / "_lean-seed"), str(seed_home / "_lean-seed")],
                       check=True, capture_output=True, **console_child.child_kwargs(redirected=True))
        assert merge_gate.install_parents(str(eroot)) == {(eroot / "mc2-installs").resolve(), seed_home.resolve()}
