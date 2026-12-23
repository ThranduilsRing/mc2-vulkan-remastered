"""12-23 (owner 08:43: "It should only be deploying the exe to a lane folder"): a lane place keeps its install, and the next lane there starts from exactly
the seed's state. Every test compares the whole folder, not only the file it changed."""
import contextlib
import json
import os
import subprocess
import sys
import time
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parents[2]
sys.path[:0] = [str(ROOT / "scripts"), str(ROOT / "tools"), str(ROOT / "tools/repo_intel"), str(Path(__file__).parent)]
import console_child  # noqa: E402
import deploy_coherence_gate as gate  # noqa: E402
import deploy_payload as dp  # noqa: E402
import pc_run  # noqa: E402
import slot_lock  # noqa: E402
import standing_install as si  # noqa: E402
from smoke_lib import deploy_lease, paths  # noqa: E402
from test_drive_a_1222 import hidden_change, tree  # noqa: E402
from test_lane_seed_d_1222 import homes, iso  # noqa: E402,F401  (fixtures: two small seeds, and the install tool that uses them)

nt_only = pytest.mark.skipif(os.name != "nt", reason="hardlinks and ChangeTime as on the lanes' drives")


@pytest.fixture(autouse=True)
def registry(monkeypatch, tmp_path):
    """No test sees the real claims. registry((worktree, name, hours since the hand-out), ...) writes them."""
    store = tmp_path / "registry.json"
    monkeypatch.setenv("MC2_LANE_REGISTRY_PATH", str(store))

    def write(*claims):
        utc = lambda hours: time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime(time.time() - hours * 3600))  # noqa: E731
        store.write_text(json.dumps({"lanes": {n: {"name": n, "worktree": w, "registered_utc": utc(h), "last_touch_utc": utc(h),
                                                 "note": "" if "session" in n else "make_wt pool root", "branch": n} for w, n, h in claims}}), encoding="utf-8")
    write()
    return write


def used(install, hours):
    """The install was made ready that long ago."""
    state = si.read_state(install)
    (install / si.STATE).write_text(json.dumps({**state, "at": time.time() - hours * 3600}), encoding="utf-8")


@pytest.fixture
def place(iso, homes, monkeypatch, tmp_path):  # noqa: F811
    """A standing install that lane-1 got, new, and the seed beside it."""
    a, d = homes
    monkeypatch.setattr(deploy_lease, "LEASE_REGISTRY_PATH", tmp_path / "leases.json")
    monkeypatch.setattr(si, "CRASH_ROOT", str(tmp_path / "crashes"))
    iso.main(["--copy-seed", "--from", str(a), "--to", str(d)])
    install = d.parent / "pc-lane-06"

    def get(lane="lane-1"):
        assert iso.main(["--from", str(d), "--to", str(install), "--for", lane]) == 0
        return install
    get.seed, get.path, get.crashes = d, install, tmp_path / "crashes"
    get()
    return get


def content(root):
    return {p.relative_to(root).as_posix(): (p.read_bytes(), p.stat().st_mtime_ns) for p in sorted(root.rglob("*"))
            if p.is_file() and p.name not in si.OWN and not p.name.startswith((".lane-", ".seed-"))}


def put_aside(place):
    return {p.relative_to(place.seed.parent / "_left/pc-lane-06").as_posix().split("/", 1)[1]: p.read_bytes()
            for p in (place.seed.parent / "_left").rglob("*") if p.is_file()}


def clean(place):
    return si.differences(place.path, place.seed) == [] and not (place.path / si.MARKER).exists()


@nt_only
def test_the_next_lane_finds_the_seeds_state_whatever_the_last_one_left(place):
    install, seed_before, new = place.path, content(place.seed), content(place.path)
    dp.replace_file(tree(install, {"new.tmp": b"another build"}) / "new.tmp", install / "mc2.exe")
    (install / "stock.fst").unlink()                                                          # a deploy never writes through a link: it puts a file of its own there
    tree(install, {"stock.fst": b"changed data", "options.cfg": b"fov=120", "savegame/a.sav": b"a save", "logs/run.log": b"log", "mods/mine/mod.json": b"{}",
                   "data/textures/2.txm": b"generated", "cache/prop-mesh/x.pta": b"a bake", "mc2_base.exe": b"before", "crashes/x.dmp": b"dump", "empty/dir/f": b""})
    (install / "data/textures/1.txm").write_bytes(b"the game wrote here")
    (install / "system.cfg").unlink()
    assert not clean(place)
    place("lane-2")
    assert clean(place) and content(install) == new and content(place.seed) == seed_before
    assert not (install / "empty").exists() and not (install / "cache").exists()
    assert put_aside(place) == {"mc2.exe": b"another build", "mc2_base.exe": b"before", "options.cfg": b"fov=120", "savegame/a.sav": b"a save", "logs/run.log": b"log",
                                "data/textures/1.txm": b"the game wrote here", "data/textures/2.txm": b"generated", "mods/mine/mod.json": b"{}", "stock.fst": b"changed data", "empty/dir/f": b""}
    dumps = [p.name for p in place.crashes.rglob("*") if p.is_file()]
    assert sorted(dumps) == ["mc2.exe", "x.dmp"]                                               # a dump leaves with the exe it needs


@nt_only
def test_a_place_that_changes_hands_unused_writes_no_file_of_the_game(place, monkeypatch):
    wrote = []
    monkeypatch.setattr(si, "_swap_in", lambda make, target: wrote.append(target))
    place("lane-2")
    assert wrote == [] and si.read_state(place.path)["for"] == "lane-2"


@nt_only
def test_a_change_with_the_old_size_and_time_is_found(place):
    hidden_change(place.path / "data/textures/1.txm", b"transitioN")
    place("lane-2")
    assert (place.path / "data/textures/1.txm").read_bytes() == b"transition"


@nt_only
def test_a_refresh_that_was_killed_is_finished_by_the_next_and_no_game_starts_between(place, monkeypatch, capsys):
    install, real = place.path, si._swap_in
    dp.replace_file(tree(install, {"new.tmp": b"another build"}) / "new.tmp", install / "mc2.exe")
    (install / "data/textures/1.txm").write_bytes(b"the game wrote here")

    def killed(make, target):
        if target.name == "1.txm":
            raise KeyboardInterrupt
        real(make, target)
    monkeypatch.setattr(si, "_swap_in", killed)
    with pytest.raises(KeyboardInterrupt):
        place("lane-2")
    assert (install / si.MARKER).exists() and si.read_state(install)["for"] == "lane-1"
    with pytest.raises(SystemExit):
        gate.enforce(install, "a game")
    hidden = install / "SDL3.dll"                                                              # what the killed run did to it is unknown: no stamp counts now
    hidden_change(hidden, b"librarY")
    state = si.read_state(install)
    state["copies"]["SDL3.dll"] = place_stamp(hidden)
    (install / si.STATE).write_text(json.dumps(state), encoding="utf-8")
    monkeypatch.setattr(si, "_swap_in", real)
    place("lane-2")
    assert clean(place) and hidden.read_bytes() == b"library"


def place_stamp(path):
    import seed_parity
    return list(seed_parity._stamp(path))


@nt_only
def test_a_junction_goes_and_what_it_points_to_stays(place, tmp_path):
    outside = tree(tmp_path / "outside", {"keep.txt": b"keep"})
    subprocess.run(["cmd", "/c", "mklink", "/J", str(place.path / "mods_link"), str(outside)], check=True, capture_output=True, **console_child.child_kwargs(redirected=True))
    place("lane-2")
    assert not (place.path / "mods_link").exists() and (outside / "keep.txt").read_bytes() == b"keep"


@nt_only
def test_an_install_in_use_is_not_refreshed(place, monkeypatch):
    def held(folder, *_):
        raise deploy_lease.LeaseError("held by pid 1")
    monkeypatch.setattr(deploy_lease, "acquire_lease", held)
    with pytest.raises(SystemExit) as stop:
        place("lane-2")
    assert stop.value.code == 6 and si.read_state(place.path)["for"] == "lane-1"


@nt_only
def test_the_shared_mod_packs_stay_only_as_their_store_lists_them(place):
    install, store = place.path, place.seed.parent / "_compat-core/k1"
    tree(store, {"compat-core/data/tgl/a.tgl": b"model", "compat-core/data/tgl/a.ini": b"scale", "mc2x-compat/mod.json": b"{}", "mc2x-compat/a.csv": b"1"})
    listing = {p.relative_to(store).as_posix(): [p.stat().st_size, p.stat().st_mtime_ns] for p in store.rglob("*") if p.is_file()}
    (store / ".files.json").write_text(json.dumps(listing))
    (install / si.COMPAT_KEY).write_text("k1")
    for rel in listing:
        (install / "mods" / rel).parent.mkdir(parents=True, exist_ok=True)
        os.link(store / rel, install / "mods" / rel)
    place("lane-2")
    assert (install / "mods/compat-core/data/tgl/a.tgl").exists() and clean(place)
    dp.replace_file(tree(install, {"mods/n.tmp": b"{ credit }"}) / "mods/n.tmp", install / "mods/mc2x-compat/mod.json")
    tree(install, {"mods/compat-core/data/tgl/b.tgl": b"added by the lane"})
    dp.replace_file(tree(install, {"mods/n.tmp": b"tuned"}) / "mods/n.tmp", install / "mods/compat-core/data/tgl/a.ini")
    place("lane-3")
    held = {p.relative_to(install / "mods").as_posix(): p.read_bytes() for p in (install / "mods").rglob("*") if p.is_file() and "core_unlocks" not in p.parts}
    assert held == {"compat-core/data/tgl/a.tgl": b"model", "compat-core/data/tgl/a.ini": b"scale", "mc2x-compat/mod.json": b"{}", "mc2x-compat/a.csv": b"1"} and clean(place)
    assert put_aside(place) == {"mods/compat-core/data/tgl/a.ini": b"tuned"}
    assert (store / "mc2x-compat/mod.json").read_bytes() == b"{}"
    (install / "mods/compat-core/data/tgl/a.tgl").write_bytes(b"written through the link")     # the store's file too: neither is the build's any more
    place("lane-4")
    assert not any((install / "mods" / pack).exists() for pack in si.PACKS)


def test_a_deploy_that_skips_the_packs_keeps_their_source_times(tmp_path):
    """12-23: it wrote their rows without, so the refresh after it took 16,116 pack files for changed and removed them."""
    dp.write_manifest(str(tmp_path), {"mods/a": ("aa", 5, 111, 222), "mods/b": ("bb", 5, 111, 222)}, "s" * 40)
    hashes = {"mods/a": ("aa", 5, None, 222), "mods/b": ("bb", 5, None, 333), "new": ("cc", 1, None, 4)}
    dp.keep_source_times(hashes, str(tmp_path))
    assert hashes == {"mods/a": ("aa", 5, 111, 222), "mods/b": ("bb", 5, None, 333), "new": ("cc", 1, None, 4)}


@nt_only
def test_what_every_deploy_deletes_is_not_copied_first(place, iso, monkeypatch):  # noqa: F811
    """12-23: 1.23 GB of loose files that the pinned pak holds, copied into each new lane install and deleted by the deploy right after."""
    import pak_pin
    monkeypatch.setattr(pak_pin, "superseded", lambda src, digest: {"data/textures/1.txm": digest(Path(src) / "data/textures/1.txm"), "system.cfg": "another hash"})
    place("lane-2")
    assert not (place.path / "data/textures/1.txm").exists() and (place.path / "system.cfg").exists() and (place.seed / "data/textures/1.txm").exists()
    assert clean(place)


@pytest.fixture
def judged(monkeypatch, tmp_path):
    alarms = []
    monkeypatch.setattr(slot_lock, "alarm", lambda name, text, **k: alarms.append((name, text)))
    roots = (str(tmp_path / "mc2-seed"),)
    return lambda name, *trees: paths.new_install_refusal(tmp_path / "mc2-seed" / name, trees, roots), alarms


def test_only_the_two_names_of_a_place_are_new_lane_installs(judged, tmp_path):
    refusal, _ = judged
    slot, pool = "A:/Games/mc2-slot06", "D:/mc2-tmp/wt-pool-22"
    for name, tree_ in (("pc-lane-06", slot), ("pc-lane-06-b", slot), ("wt-pool-22", pool), ("wt-pool-22-b", pool), ("pc-lane-03", "A:/Games/mc2-maintools")):
        assert refusal(name, tree_) is None, name
    for name in ("surf-foam-moves-1222", "pc-lane-06-c", "pc-lane-07", "wt-pool-22", "mc2-slot06"):
        assert "keep-exe" in refusal(name, slot) and "/pc-lane-06," in refusal(name, slot), name
    for name in ("_lean-seed", "merge-standing-sim", "owner-test-x", "mod_smoke-stage", "x-abbefore"):     # seeds, the merge's, the owner's, pc_run's
        assert refusal(name, slot) is None, name
    assert refusal("mc2-maintools", "A:/Games/mc2-maintools") is None and refusal("my-item", "A:/Games/mc2-maintools")   # another tree: its folder's name
    clone = tree(tmp_path / "clone", {".git/HEAD": b"ref: refs/heads/claude/my-item\n"})                                # and its branch's, as pc_run picks it
    assert refusal("my-item", clone) is None and refusal("other-item", clone)


def test_an_ab_row_puts_the_before_build_into_the_second_install_of_the_place(tmp_path, monkeypatch):
    """An own install from before 12-23 too: its -abbefore was a new name. In the -b install itself both arms would be one build."""
    import io
    from types import SimpleNamespace
    seen = []
    monkeypatch.setattr(pc_run, "git", lambda *a: "a" * 40)
    monkeypatch.setattr(pc_run, "_ab_before", lambda ctx, log, wt, ainst, sha: seen.append(ainst.name) or 1)
    monkeypatch.setattr(pc_run, "_ab_cleanup", lambda *a: None)
    monkeypatch.setattr(pc_run, "ab_turn", lambda *a: contextlib.nullcontext())
    step = SimpleNamespace(row="ab:main", cmds=[])
    for install in ("pc-lane-06", "my-old-item", "pc-lane-06-b"):
        rc = pc_run._prep_ab(step, SimpleNamespace(repo="A:/Games/mc2-slot06", install=tmp_path / install, lock_wait=1), io.BytesIO())
        assert rc == (pc_run.RC_INFRA if install.endswith("-b") else 1)
    assert seen == ["pc-lane-06-b", "pc-lane-06-b"]


def test_the_clean_up_spares_both_installs_of_a_held_place(monkeypatch):
    import lane_slot
    monkeypatch.setattr(lane_slot, "running_lane_branches", lambda *a: set())
    held = [{"name": "x", "worktree": w} for w in ("D:/mc2-tmp/wt-pool-22", "A:/Games/mc2-slot06")]
    paths_ = lane_slot._protection(held)[2]
    for name in ("wt-pool-22", "wt-pool-22-b", "pc-lane-06", "pc-lane-06-b"):
        assert lane_slot.norm(f"{lane_slot.LANE_INSTALL_ROOT}/{name}") in paths_, name
    assert lane_slot.norm(f"{lane_slot.LANE_INSTALL_ROOT}/wt-pool-23") not in paths_


def test_another_folder_is_not_judged(tmp_path):
    assert paths.new_install_refusal(tmp_path / "release-check", ("A:/Games/mc2-slot06",), (str(tmp_path / "mc2-seed"),)) is None


@nt_only
def test_the_tool_refuses_a_lane_install_with_an_alarm_and_takes_a_named_exception(iso, homes, judged, monkeypatch):  # noqa: F811
    a, d = homes
    iso.main(["--copy-seed", "--from", str(a), "--to", str(d)])
    monkeypatch.setattr(paths, "LANE_INSTALL_ROOTS", (str(d.parent),))
    new = d.parent / "my-item-1223"
    with pytest.raises(SystemExit) as stop:
        iso.main(["--from", str(d), "--to", str(new)])
    assert stop.value.code == 7 and not new.exists() and judged[1][0][0] == "new_install_refused"
    assert iso.main(["--from", str(d), "--to", str(new), "--exception", "save test: untouched folder"]) == 0
    assert new.is_dir() and len(judged[1]) == 1


def test_a_deploy_of_another_lane_refreshes_first_and_the_same_lane_does_not(tmp_path, registry):
    install = tree(tmp_path / "wt-pool-22", {".deployed_manifest.csv": b"m"})
    calls, codes, waits = [], [2, 0], []

    def run(argv, **_):
        calls.append(argv[-1])
        return subprocess.CompletedProcess(argv, codes.pop(0) if codes else 0)
    registry((POOL, "one", 3))
    si.claim(install, "claude/one")
    used(install, 2)
    assert not si.hand_over(install, "claude/one", run=run) and calls == []
    registry((POOL, "two", 1))
    assert not si.hand_over(install, "claude/one", run=run)                                   # the same branch again (rework): its own work stays
    assert si.hand_over(install, "claude/two", run=run, pause=waits.append)                   # the seed was being renewed the first time
    assert calls == ["claude/two"] * 2 and waits == [si.SEED_BUSY_S]
    codes[:] = [5]
    with pytest.raises(SystemExit):
        si.hand_over(install, "claude/two", run=run)
    si.claim(install, "claude/two")
    assert not si.hand_over(install, "claude/two", run=run)
    (install / si.MARKER).write_text("{}")
    assert si.hand_over(install, "claude/two", run=run)                                       # half done: again, whoever asks
    own = tree(tmp_path / "owner-test-x", {".deployed_manifest.csv": b"m", si.MARKER: b"{}"})
    assert not si.hand_over(own, "claude/two", run=run)


def test_without_a_claim_nobody_can_say_that_another_lane_had_it(tmp_path):
    install = tree(tmp_path / "pc-lane-06", {".deployed_manifest.csv": b"m"})
    si.finish(install, "claude/one", {"system.cfg": [1]})
    si.claim(install, "claude/one")
    assert si.read_state(install)["copies"] == {"system.cfg": [1]}
    assert not any(si.hand_over(install, b, run=None) for b in ("claude/one", "claude/two", ""))
    run = lambda argv, **_: subprocess.CompletedProcess(argv, 0)  # noqa: E731
    assert si.hand_over(install, "", run=run, force=True)


POOL = paths.SCRATCH_ROOT + "/wt-pool-22"


def test_the_claim_of_the_place_says_whose_the_install_is(tmp_path, registry):
    """Two detached studies one after the other are two users; one lane that checks out a commit, or deploys from another tree, is one."""
    install, asked = tree(tmp_path / "wt-pool-22-b", {".deployed_manifest.csv": b"m"}), []
    run = lambda argv, **_: asked.append(argv[-1]) or subprocess.CompletedProcess(argv, 0)  # noqa: E731
    registry((POOL, "study-one", 3), (paths.SCRATCH_ROOT + "/wt-pool-23", "other", 0))
    si.claim(install, "")
    used(install, 2)
    assert si.read_state(install)["for"] == "study-one"
    assert not si.hand_over(install, "", run=run) and not si.hand_over(install, "claude/any-branch", run=run)
    registry((POOL, "study-two", 1))
    assert si.hand_over(install, "", run=run) and asked == ["detached"]
    (tmp_path / "registry.json").write_text("{", encoding="utf-8")
    waits = []
    with pytest.raises(SystemExit, match="whose it is"):                                       # unreadable: no refresh and no deploy into the leftovers either
        si.hand_over(install, "claude/x", run=run, pause=waits.append)
    assert len(asked) == 1 and waits == [si.REGISTRY_WAIT_S] * (si.REGISTRY_TRIES - 1)
    assert si.hand_over(install, "claude/x", run=run, pause=lambda s: registry((POOL, "study-two", 1)))      # back after a moment


@pytest.mark.parametrize("also", [
    ("G:/mc2-tmp/wt-pool-22", "a-dead-lane", 300),                                              # the same folder name on a drive that is gone
    (POOL, "a-session", 19), (POOL, "z-session", 1)])                                           # a second claim of the same lane, before and after its deploy
def test_a_lane_that_outlives_its_claim_keeps_its_install(tmp_path, registry, also):
    """Review of 54a4e052: with the claims stale the first name in the alphabet had the place, and the lane's exes and options went in the middle of its work."""
    install = tree(tmp_path / "wt-pool-22", {".deployed_manifest.csv": b"m"})
    registry((POOL, "m-lane", 20), also)
    si.claim(install, "")
    used(install, 5)
    assert not si.hand_over(install, "", run=None) and not si.hand_over(install, "claude/branch", run=None)


def test_a_dead_claim_of_the_same_tree_does_not_hide_the_next_lane(tmp_path, registry):
    install, asked = tree(tmp_path / "wt-pool-22", {".deployed_manifest.csv": b"m"}), []
    run = lambda argv, **_: asked.append(1) or subprocess.CompletedProcess(argv, 0)  # noqa: E731
    registry((POOL, "dead", 100))
    si.claim(install, "")
    used(install, 90)
    registry((POOL, "dead", 100), (POOL, "alive", 2))                                          # stale since long when the tree was handed out again
    assert si.holder(install)[0] == "alive" and si.hand_over(install, "", run=run) and asked == [1]


@pytest.mark.parametrize("deployed_hours_ago", [0, 9])
def test_an_install_from_before_the_change_is_adopted(tmp_path, registry, deployed_hours_ago):
    """It has no state. Three lanes had one on 12-23, one with three exes of its A/B in it. From the next hand-out on it is refreshed like any other."""
    install, asked = tree(tmp_path / "wt-pool-22", {".deployed_manifest.csv": b"m", "mc2_base_log.exe": b"kept"}), []
    run = lambda argv, **_: asked.append(1) or subprocess.CompletedProcess(argv, 0)  # noqa: E731
    os.utime(install / ".deployed_manifest.csv", (time.time() - deployed_hours_ago * 3600,) * 2)
    registry((POOL, "1092-r3", 4))
    assert not si.hand_over(install, "claude/x", run=run) and si.read_state(install)["for"] == "1092-r3" and asked == []
    used(install, 3)
    registry((POOL, "next", 1))
    assert si.hand_over(install, "claude/y", run=run) and asked == [1]


def test_a_name_that_gets_another_tree_has_it_since_then(registry, tmp_path):
    import lane_registry
    registry((paths.SCRATCH_ROOT + "/wt-pool-21", "study", 3))
    since = lambda: json.loads((tmp_path / "registry.json").read_text())["lanes"]["study"]["registered_utc"]  # noqa: E731
    first = since()
    lane_registry.register_lane(ROOT, "study", worktree=paths.SCRATCH_ROOT + "/wt-pool-21")
    assert since() == first
    lane_registry.register_lane(ROOT, "study", worktree=POOL)
    assert since() > first


@pytest.mark.parametrize("missing", [True, False])
def test_no_state_is_written_while_the_registry_is_out_of_reach(registry, tmp_path, monkeypatch, missing):
    """Reviews of 50e9c9dc and 50a600ce: the state then said "detached", and the lane, or the next one, was taken for somebody else."""
    install = tree(tmp_path / "wt-pool-22", {".deployed_manifest.csv": b"m", si.MARKER: b"{}"})
    monkeypatch.setattr(si, "REGISTRY_WAIT_S", 0)
    store = tmp_path / "registry.json"
    store.unlink() if missing else store.write_text("{", encoding="utf-8")
    with pytest.raises(SystemExit, match="whose it is"):
        si.finish(install, "", {"system.cfg": [1]})
    assert si.read_state(install) == {} and (install / si.MARKER).exists()                     # not ready: no game starts, the next refresh does it again


def test_an_install_that_nobody_had_a_claim_for_is_not_the_next_lanes(registry, tmp_path):
    install = tree(tmp_path / "wt-pool-22", {".deployed_manifest.csv": b"m"})
    si.finish(install, "", {})
    used(install, 5)
    registry((POOL, "next", 1))
    assert si.hand_over(install, "", run=lambda argv, **_: subprocess.CompletedProcess(argv, 0))


@pytest.mark.parametrize("work_tree, name", [(POOL, "wt-pool-22"), ("A:/Games/mc2-slot06", "pc-lane-06")])
@pytest.mark.parametrize("branch", ["", "claude/switched"])
def test_a_lane_that_renews_its_claim_after_a_session_came_is_the_same_lane(registry, tmp_path, work_tree, name, branch):
    """Review of 50a600ce: the renewed claim moved behind the session's, which then had the place."""
    install = tree(tmp_path / name, {".deployed_manifest.csv": b"m"})
    registry((work_tree, "claude/n", 24))
    si.claim(install, "claude/n")
    used(install, 23)
    registry((work_tree, "a-session", 14), (work_tree, "claude/n", 10))
    store = tmp_path / "registry.json"
    store.write_text(store.read_text().replace('"branch": "a-session"', '"branch": "claude/n"'))
    assert not si.hand_over(install, branch, run=None)
    registry((work_tree, "claude/n", 10), (work_tree, "a-session", 9))
    assert not si.hand_over(install, branch, run=None)


@pytest.mark.parametrize("work_tree, name", [(POOL, "wt-pool-22"), ("A:/Games/mc2-slot06", "pc-lane-06")])
def test_a_session_that_registers_late_with_an_install_is_no_hand_out(registry, tmp_path, work_tree, name):
    install = tree(tmp_path / name, {".deployed_manifest.csv": b"m"})
    registry((work_tree, "study", 20))
    si.claim(install, "")
    used(install, 5)
    registry((work_tree, "study", 20), (work_tree, "session", 1))
    store = tmp_path / "registry.json"
    lanes = json.loads(store.read_text())
    lanes["lanes"]["session"].update(deploy_lane=f"D:/mc2-seed/{name}", branch="claude/study")
    store.write_text(json.dumps(lanes))
    assert si.holder(install)[0] == "study" and not si.hand_over(install, "", run=None)
    registry((work_tree, "study", 20), (work_tree, "claude/next", 1))
    assert si.holder(install)[0] == "claude/next"


def test_the_registry_and_the_branch_are_found_without_git(tmp_path, monkeypatch):
    """Review of da4e8cba: git that did not answer in time left a private registry in the tree, or a slot claim without its branch."""
    import lane_registry
    monkeypatch.delenv("MC2_LANE_REGISTRY_PATH")
    monkeypatch.setattr(lane_registry.console_child, "run_console", lambda *a, **k: pytest.fail("git was started"))
    main = tree(tmp_path / "main", {".git/HEAD": b"ref: refs/heads/main\n", ".git/worktrees/w/HEAD": b"ref: refs/heads/claude/x\n", ".git/worktrees/w/commondir": b"../..\n"})
    work = tree(tmp_path / "wt-pool-22", {".git": f"gitdir: {(main / '.git/worktrees/w').as_posix()}\n".encode(), ".claude/lane_registry.json": b"{}", "sub/a": b""})
    for start in (main, work, work / "sub"):
        assert lane_registry.store_path(start) == main / ".claude/lane_registry.json"
    assert (lane_registry._branch_of(main), lane_registry._branch_of(work)) == ("main", "claude/x")
    (main / ".git/worktrees/w/HEAD").write_text("a" * 40)
    assert lane_registry._branch_of(work) == "HEAD"


@pytest.mark.parametrize("branch", [None, "claude/b"])
def test_a_slot_claim_is_a_hand_out_even_when_its_branch_was_not_read(registry, tmp_path, branch):
    install = tree(tmp_path / "pc-lane-06", {".deployed_manifest.csv": b"m"})
    slot = "A:/Games/mc2-slot06"
    registry((slot, "claude/a", 40))
    si.claim(install, "claude/a")
    used(install, 39)
    registry((slot, "claude/a", 40), (slot, "claude/b", 2))
    store = tmp_path / "registry.json"
    store.write_text(store.read_text().replace('"branch": "claude/b"', f'"branch": {json.dumps(branch)}'))
    assert si.holder(install)[0] == "claude/b"
    assert si.hand_over(install, "claude/b", run=lambda argv, **_: subprocess.CompletedProcess(argv, 0))


def test_a_dead_lanes_name_that_comes_back_to_its_old_tree_is_another_user(registry, tmp_path):
    """Review of 13d938ff: P died, A had the tree and died too, then P's item was dispatched again to the same tree and worked in A's install."""
    import lane_registry
    install, asked = tree(tmp_path / "wt-pool-22", {".deployed_manifest.csv": b"m"}), []
    run = lambda argv, **_: asked.append(1) or subprocess.CompletedProcess(argv, 0)  # noqa: E731
    registry((POOL, "p", 40), (POOL, "a", 20))
    si.claim(install, "")
    used(install, 19)
    assert si.read_state(install)["for"] == "a"
    lane_registry.register_lane(ROOT, "p", worktree=POOL, note="make_wt pool root")
    assert si.holder(install)[0] == "p" and si.hand_over(install, "claude/p", run=run) and asked == [1]


def test_a_lane_that_renews_its_own_dead_claim_is_the_same_lane(registry, tmp_path):
    import lane_registry
    install = tree(tmp_path / "wt-pool-22", {".deployed_manifest.csv": b"m"})
    registry((POOL, "p", 40))
    si.claim(install, "")
    used(install, 39)
    lane_registry.register_lane(ROOT, "p", worktree=POOL)
    assert not si.hand_over(install, "", run=None)


@nt_only
def test_two_wrong_refreshes_in_a_row_and_a_stopped_one_lose_nothing(place, monkeypatch):
    install, real = place.path, si._swap_in
    tree(install, {"savegame/a.sav": b"a save", "options.cfg": b"1", "mc2_a.exe": b"A", "mods/mine/mine.cfg": b"mod option"})
    (install / "data/textures/1.txm").write_bytes(b"changed")
    monkeypatch.setattr(si, "_swap_in", lambda make, target: (_ for _ in ()).throw(KeyboardInterrupt))
    with pytest.raises(KeyboardInterrupt):
        place("lane-2")
    monkeypatch.setattr(si, "_swap_in", real)
    tree(install, {"savegame/b.sav": b"another"})
    place("lane-2")
    tree(install, {"savegame/c.sav": b"a third"})
    place("lane-3")
    assert put_aside(place) == {"savegame/a.sav": b"a save", "savegame/b.sav": b"another", "savegame/c.sav": b"a third", "options.cfg": b"1", "mc2_a.exe": b"A",
                                "mods/mine/mine.cfg": b"mod option", "data/textures/1.txm": b"changed"} and clean(place)


@nt_only
def test_the_exe_a_deploy_wrote_is_not_put_aside(place):
    """Else every change of lane kept another copy of the build."""
    exe = place.path / "mc2.exe"
    dp.replace_file(tree(place.path, {"new.tmp": b"another build"}) / "new.tmp", exe)
    dp.write_manifest(str(place.path), {"mc2.exe": ("aa", exe.stat().st_size, 1, exe.stat().st_mtime_ns)}, "s" * 40)
    place("lane-2")
    assert put_aside(place) == {} and clean(place)


def test_what_was_put_aside_goes_after_a_day_when_nobody_has_the_place(tmp_path, registry):
    stamp = lambda hours: time.strftime("%Y%m%d-%H%M%S", time.localtime(time.time() - hours * 3600))  # noqa: E731
    old, new = stamp(30), stamp(20)
    tree(tmp_path, {f"{p}/{t}/a.sav": b"s" for p in ("wt-pool-22", "wt-pool-23-b") for t in (old, new)})
    tree(tmp_path, {"wt-pool-23-b/2099-somebody/a": b"no time: not ours"})
    left = lambda: {p.relative_to(tmp_path).as_posix() for p in tmp_path.glob("wt-pool*/*")}  # noqa: E731
    (tmp_path / "registry.json").write_text("{", encoding="utf-8")
    si.purge_left(tmp_path)
    assert len(left()) == 5
    registry((POOL, "stale-but-there", 40))
    si.purge_left(tmp_path)
    assert left() == {f"wt-pool-22/{old}", f"wt-pool-22/{new}", f"wt-pool-23-b/{new}", "wt-pool-23-b/2099-somebody"}


@nt_only
def test_read_only_shared_files_are_replaced_and_keep_their_bit(tmp_path):
    outside = tree(tmp_path / "other", {"a": b"shared", "b": b"shared"})
    for n in "ab":
        os.link(outside / n, tmp_path / n)
        os.chmod(outside / n, 0o444)
    try:
        si._swap_in(lambda pending: pending.write_bytes(b"new"), tmp_path / "a")
        si._drop(tmp_path / "b")
        assert (tmp_path / "a").read_bytes() == b"new" and not (tmp_path / "b").exists()
        assert all((outside / n).read_bytes() == b"shared" and not os.access(outside / n, os.W_OK) for n in "ab")
    finally:
        for n in "ab":
            os.chmod(outside / n, 0o666)


@nt_only
def test_make_isolated_names_the_owner_itself(iso, homes, monkeypatch, tmp_path, registry):  # noqa: F811
    a, d = homes
    monkeypatch.setattr(deploy_lease, "LEASE_REGISTRY_PATH", tmp_path / "leases.json")
    iso.main(["--copy-seed", "--from", str(a), "--to", str(d)])
    registry(("A:/Games/mc2-slot06", "claude/claimed", 1))
    for name, who in (("pc-lane-06", "claude/claimed"), ("pc-lane-07", dp.branch_of(Path.cwd()) or "detached")):
        assert iso.main(["--from", str(d), "--to", str(d.parent / name)]) == 0
        assert si.read_state(d.parent / name)["for"] == who


def test_an_old_pack_that_cannot_be_removed_stops_the_deploy(tmp_path, monkeypatch):
    install = tree(tmp_path / "mc2-seed/pc-lane-06", {"mods/compat-core/a": b"old", "art.fst": b"", "data/objects/object2.pak": b"", ".compat-key": b"old"})
    source = tree(tmp_path / "packs", {f"{m}/{f}": b"{}" for m in ("mc2x-compat", "mco-compat") for f in ("mod.json", "data/x")})
    monkeypatch.setenv("MC2_COMPAT_PACKS_DIR", str(source))
    monkeypatch.setattr(dp, "compat_store_root", lambda target: tmp_path / "store")
    monkeypatch.setattr(dp, "compat_key", lambda *a: "new")
    monkeypatch.setattr(dp.shutil, "rmtree", lambda *a, **k: None)
    with pytest.raises(SystemExit):
        dp.compat_core_payload(ROOT, str(install))


def test_packs_count_as_there_only_when_the_deploy_that_wrote_them_ended(tmp_path, monkeypatch):
    """Review of 888d3adf: the key was written first, so a deploy stopped in the middle left half a pack that every later one kept."""
    install = tree(tmp_path / "mc2-seed/pc-lane-06", {"art.fst": b"", "data/objects/object2.pak": b""})
    source = tree(tmp_path / "packs", {f"{m}/{f}": b"{}" for m in ("mc2x-compat", "mco-compat") for f in ("mod.json", "data/x")})
    built = tree(tmp_path / "store/k-1", {f"{p}/mod.json": b"{}" for p in si.PACKS})
    monkeypatch.setenv("MC2_COMPAT_PACKS_DIR", str(source))
    monkeypatch.setattr(dp, "compat_store_root", lambda target: tmp_path / "store")
    monkeypatch.setattr(dp, "compat_key", lambda *a: "k")
    monkeypatch.setattr(dp, "compat_store", lambda *a: built)
    monkeypatch.setattr(dp, "_PACKS_DUE", [None])
    key = install / si.COMPAT_KEY
    tree(install, {f"mods/{p}/half": b"" for p in si.PACKS})                                   # a stopped deploy's: folders, no key
    old, tuned = (tree(install, {f"mods/compat-core/{n}.ini": b"1"}) / f"mods/compat-core/{n}.ini" for n in ("old", "tuned"))
    dp.write_manifest(str(install), {f"mods/compat-core/{p.name}": ("aa", 1, 1, p.stat().st_mtime_ns) for p in (old, tuned)}, "s" * 40)
    tuned.write_bytes(b"the lane's own")
    whole = {rel for _, rel, _ in dp.compat_core_payload(ROOT, str(install))}
    assert {f"mods/{p}/mod.json" for p in si.PACKS} <= whole and not (install / "mods/compat-core").exists() and not key.exists()
    assert [p.read_bytes() for p in (tmp_path / "mc2-seed/_left").rglob("*") if p.is_file()] == [b"the lane's own"]
    tree(install, {f"mods/{p}/mod.json": b"{}" for p in si.PACKS})
    dp.write_packs_key()
    assert key.read_text() == "k-1" and dp.compat_core_payload(ROOT, str(install)) == []       # the folder they came from, and they stay
    dp.write_packs_key()
    assert key.read_text() == "k-1"
    monkeypatch.setattr(dp, "compat_key", lambda *a: "other")
    assert dp.compat_core_payload(ROOT, str(install)) and not key.exists()


def test_the_before_build_of_an_ab_row_never_finds_what_the_lane_left_there(tmp_path, monkeypatch):
    """The before arm with the lane's own mods or an old bake would show no difference and prove nothing."""
    import io
    from types import SimpleNamespace
    (tmp_path / "wt/.git").mkdir(parents=True)
    install = tree(tmp_path / "pc-lane-06-b", {".deployed_manifest.csv": b"m", si.STATE: json.dumps({"for": "claude/one", "copies": {}}).encode()})
    asked = []
    monkeypatch.setattr(si.subprocess, "run", None)
    real = si.hand_over
    monkeypatch.setattr(si, "hand_over", lambda i, lane, say, force: asked.append(real(i, lane, say=say, force=force, run=lambda argv, **_: subprocess.CompletedProcess(argv, 5))))
    for name, value in (("git", lambda *a: ""), ("run_cmd", lambda *a: 0), ("branch_name", lambda repo: "claude/one")):
        monkeypatch.setattr(pc_run, name, value)
    monkeypatch.setattr(pc_run.console_child, "drop_links", lambda *a: None)
    log = io.BytesIO()
    assert pc_run._ab_before(SimpleNamespace(repo=tmp_path), log, tmp_path / "wt", install, "a" * 40) == pc_run.RC_INFRA
    assert b"refresh failed rc=5" in log.getvalue()                                            # it asked for the refresh, and no build without it


@pytest.mark.parametrize("knows_the_key", [False, True])
def test_an_old_before_build_finds_no_packs_of_another_build(tmp_path, monkeypatch, knows_the_key):
    """Review of 13d938ff: a deploy from before the key leaves packs that are there, so the before arm would run with a newer build's."""
    import io
    from types import SimpleNamespace
    wt = tree(tmp_path / "wt", {".git/x": b"", "scripts/deploy_payload.py": si.COMPAT_KEY.encode() if knows_the_key else b"old"})
    install = tree(tmp_path / "pc-lane-06-b", {**{f"mods/{p}/a": b"newer" for p in si.PACKS}, "mods/stock/a": b"s", si.COMPAT_KEY: b"k"})
    seen = []
    monkeypatch.setattr(si, "hand_over", lambda *a, **k: True)
    monkeypatch.setattr(pc_run, "git", lambda *a: "")
    monkeypatch.setattr(pc_run, "branch_name", lambda repo: "x")
    monkeypatch.setattr(pc_run.console_child, "drop_links", lambda *a: None)
    monkeypatch.setattr(pc_run, "bootstrap_cmds", lambda i: ([], []))
    monkeypatch.setattr(pc_run, "run_cmd", lambda *a: seen.append({p.name for p in (install / "mods").iterdir()}) or 0)
    assert pc_run._ab_before(SimpleNamespace(repo=tmp_path, out=tmp_path, jobs=1, lock_wait=1), io.BytesIO(), wt, install, "a" * 40) == 0
    assert seen[-1] == ({"stock", *si.PACKS} if knows_the_key else {"stock"}) and (install / si.COMPAT_KEY).exists() == knows_the_key
    owners = tree(tmp_path / "owner-test-x", {"mods/compat-core/a": b"x"})
    assert si.drop_packs(owners) == 0 and (owners / "mods/compat-core/a").exists()


def test_a_before_and_an_after_exe_stand_in_one_install(tmp_path):
    install = tree(tmp_path / "pc-lane-06", {"mc2.exe": b"before"})
    kept = si.keep_exe(install, "base")
    dp.replace_file(tree(install, {"n.tmp": b"after"}) / "n.tmp", install / "mc2.exe")
    assert (kept.name, kept.read_bytes(), (install / "mc2.exe").read_bytes()) == ("mc2_base.exe", b"before", b"after")
    with pytest.raises(SystemExit):
        si.keep_exe(install, "../x")


def test_rows_run_in_the_install_of_the_place(tmp_path, monkeypatch):
    monkeypatch.setattr(pc_run, "lane_install_root", lambda *a: tmp_path)
    monkeypatch.setattr(pc_run, "LANE_INSTALL_ROOTS", (str(tmp_path),))
    assert pc_run.lane_install("my-item", "A:/Games/mc2-slot03") == tmp_path / "pc-lane-03"
    assert pc_run.lane_install("my-item", "D:/mc2-tmp/wt-pool-22") == tmp_path / "wt-pool-22"
    assert pc_run.lane_install("my-item", "A:/Games/mc2-maintools") == tmp_path / "my-item"
    tree(tmp_path / "my-item", {".deployed_manifest.csv": b"m"})                              # a lane that began before 12-23 keeps what it has
    assert pc_run.lane_install("my-item", "A:/Games/mc2-slot03") == tmp_path / "my-item"
