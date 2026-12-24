"""12-23 (owner 08:43: "It should only be deploying the exe to a lane folder"): a lane place keeps its install, and the next lane there starts from exactly
the seed's state. Every test compares the whole folder, not only the file it changed."""
import contextlib
import itertools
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
import lane_registry  # noqa: E402
import link_group  # noqa: E402
import pc_run  # noqa: E402
import slot_lock  # noqa: E402
import standing_install as si  # noqa: E402
from smoke_lib import deploy_lease, paths  # noqa: E402
from test_drive_a_1222 import hidden_change, tree  # noqa: E402
from test_lane_seed_d_1222 import homes, iso  # noqa: E402,F401  (fixtures: two small seeds, and the install tool that uses them)

nt_only = pytest.mark.skipif(os.name != "nt", reason="hardlinks and ChangeTime as on the lanes' drives")


POOL, SLOT = paths.SCRATCH_ROOT + "/wt-pool-22", "A:/Games/mc2-slot06"


@pytest.fixture(autouse=True)
def registry(monkeypatch, tmp_path):
    """No test sees the real claims. registry(tree, name) hands the tree out, as make_wt and lane_slot do."""
    store = tmp_path / "registry.json"
    monkeypatch.setenv("MC2_LANE_REGISTRY_PATH", str(store))
    monkeypatch.setattr(lane_registry, "_branch_of", lambda tree: "")
    store.write_text('{"lanes": {}}', encoding="utf-8")

    def hand_out(work_tree, name):
        number = lane_registry.hand_out(ROOT, name, work_tree)
        lane_registry.register_lane(ROOT, name, worktree=work_tree, note="make_wt pool root")
        return number
    return hand_out


@pytest.fixture
def place(iso, homes, monkeypatch, tmp_path, registry):  # noqa: F811
    """A standing install that lane-1 got, new, and the seed beside it."""
    registry(SLOT, "lane-1")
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
def test_a_place_that_changes_hands_unused_writes_no_file_of_the_game(place, monkeypatch, registry):
    wrote = []
    monkeypatch.setattr(si, "_swap_in", lambda make, target: wrote.append(target))
    registry(SLOT, "lane-2")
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


def test_only_the_two_names_of_a_place_are_new_lane_installs(judged, tmp_path, registry):
    refusal, _ = judged
    slot, pool = "A:/Games/mc2-slot06", "D:/mc2-tmp/wt-pool-22"
    registry(slot, "one"), registry(pool, "two")
    for name, tree_ in (("pc-lane-06", slot), ("pc-lane-06-b", slot), ("wt-pool-22", pool), ("wt-pool-22-b", pool), ("pc-lane-03", "A:/Games/mc2-maintools")):
        assert refusal(name, tree_) is None, name
    for name in ("surf-foam-moves-1222", "pc-lane-06-c", "pc-lane-07", "wt-pool-22", "mc2-slot06"):
        assert "keep-exe" in refusal(name, slot) and "/pc-lane-06," in refusal(name, slot), name
    for name in ("_lean-seed", "merge-standing-sim", "owner-test-x", "mod_smoke-stage", "x-abbefore"):     # seeds, the merge's, the owner's, pc_run's
        assert refusal(name, slot) is None, name
    assert refusal("mc2-maintools", "A:/Games/mc2-maintools") is None and refusal("my-item", "A:/Games/mc2-maintools")   # another tree: its folder's name
    clone = tree(tmp_path / "clone", {".git/HEAD": b"ref: refs/heads/claude/my-item\n"})                                # and its branch's, as pc_run picks it
    assert refusal("my-item", clone) is None and refusal("other-item", clone)


def test_an_ab_row_puts_the_before_build_into_the_second_install_of_the_place(tmp_path, monkeypatch, registry):
    """An own install from before 12-23 too: its -abbefore was a new name. In the -b install itself both arms would be one build."""
    import io
    from types import SimpleNamespace
    seen = []
    monkeypatch.setattr(pc_run, "git", lambda *a: "a" * 40)
    monkeypatch.setattr(pc_run, "_ab_before", lambda ctx, log, wt, ainst, sha: seen.append(ainst.name) or 1)
    monkeypatch.setattr(pc_run, "_ab_cleanup", lambda *a: None)
    monkeypatch.setattr(pc_run, "ab_turn", lambda *a: contextlib.nullcontext())
    step = SimpleNamespace(row="ab:main", cmds=[])
    assert pc_run._prep_ab(step, SimpleNamespace(repo="A:/Games/mc2-slot06", install=tmp_path / "my-old-item", lock_wait=1), io.BytesIO()) == 1
    assert seen == ["my-old-item-abbefore"]                                                    # no number: as before 12-23
    registry(SLOT, "one")
    for install in ("pc-lane-06", "my-old-item", "pc-lane-06-b"):
        rc = pc_run._prep_ab(step, SimpleNamespace(repo="A:/Games/mc2-slot06", install=tmp_path / install, lock_wait=1), io.BytesIO())
        assert rc == (pc_run.RC_INFRA if install.endswith("-b") else 1)
    assert seen[1:] == ["pc-lane-06-b", "pc-lane-06-b"]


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
def test_the_tool_refuses_a_lane_install_with_an_alarm_and_takes_a_named_exception(iso, homes, judged, monkeypatch, registry):  # noqa: F811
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
    install = tree(tmp_path / "wt-pool-22-b", {".deployed_manifest.csv": b"m"})
    calls, codes, waits = [], [2, 0], []

    def run(argv, **_):
        calls.append(argv[-1])
        return subprocess.CompletedProcess(argv, codes.pop(0) if codes else 0)
    registry(POOL, "one")
    si.claim(install, "claude/one", si.hand_out_of(install), {})
    assert not si.hand_over(install, "claude/one", run=run) and calls == []
    assert not si.hand_over(install, "claude/another-branch", run=run) and not si.hand_over(install, "", run=run)
    registry(POOL, "two")
    assert si.hand_over(install, "", run=run, pause=waits.append)                             # the seed was being renewed the first time
    assert calls == ["detached"] * 2 and waits == [si.SEED_BUSY_S]
    codes[:] = [5]
    with pytest.raises(SystemExit):
        si.hand_over(install, "claude/two", run=run)
    si.claim(install, "claude/two", si.hand_out_of(install))
    assert not si.hand_over(install, "claude/two", run=run)
    (install / si.MARKER).write_text("{}")
    assert si.hand_over(install, "claude/two", run=run)                                       # half done: again, whoever asks
    own = tree(tmp_path / "owner-test-x", {".deployed_manifest.csv": b"m", si.MARKER: b"{}"})
    assert not si.hand_over(own, "claude/two", run=run)


@pytest.mark.parametrize("work_tree, name", [(POOL, "wt-pool-22"), (SLOT, "pc-lane-06")])
def test_only_a_new_hand_out_refreshes_in_every_order_of_events(tmp_path, monkeypatch, work_tree, name):
    """Reviews of 54a4e052, da4e8cba and 50a600ce: three times another order of claims took a lane's install from it in the middle of its work.
    Every order of four events after a claim, and of three from nothing, in memory; `user` is the plain rule: another name, or the same after its release."""
    install = tree(tmp_path / name, {".deployed_manifest.csv": b"m"})
    os.utime(install / ".deployed_manifest.csv", (1.7e9,) * 2)                                # the install of somebody from before the first event, without a state
    data, state, asked = {}, {}, []
    monkeypatch.setattr(lane_registry, "_lock", lambda path: contextlib.nullcontext())
    monkeypatch.setattr(lane_registry, "_read", lambda path: data)
    monkeypatch.setattr(lane_registry, "_write", lambda path, d: None)
    monkeypatch.setattr(lane_registry, "store_path", lambda repo: tmp_path / "registry.json")
    monkeypatch.setattr(link_group, "cross_lane_link_clash", lambda *a, **k: [])
    monkeypatch.setattr(si, "read_state", lambda i: dict(state))
    monkeypatch.setattr(si, "_write_json", lambda path, d: (state.clear(), state.update(d)))

    def refreshed(argv, **_):
        asked.append(1)
        si.claim(install, "", si.hand_out_of(install), {})
        return subprocess.CompletedProcess(argv, 0)

    def lane(who):
        nonlocal user, last
        lane_registry.hand_out(ROOT, who, work_tree)
        lane_registry.register_lane(ROOT, who, worktree=work_tree, note="make_wt pool root")
        user, last = user + (last != who), who

    def session(who, branch):
        monkeypatch.setattr(lane_registry, "_branch_of", lambda tree: branch)
        lane_registry.register_lane(ROOT, who, worktree=work_tree, deploy_lane=str(install))

    def stale():
        for e in data["lanes"].values():
            e["registered_utc"] = e["last_touch_utc"] = "2026-01-01T00:00:00Z"

    def release():
        nonlocal last
        lane_registry.release_worktree(ROOT, work_tree)
        last = None

    def deploy(branch):
        nonlocal ready
        if user == 0 and (branch or work_tree == SLOT):                                       # no number yet: the lane has another install
            with pytest.raises(SystemExit, match="handed out again"):
                si.hand_over(install, branch, say=lambda m: None, run=None)
            return
        before = len(asked)
        si.hand_over(install, branch, say=lambda m: None, run=refreshed)
        assert (len(asked) > before) == (ready != user), order
        ready = user
    events = {"n claims or renews": lambda: lane("claude/n"), "m claims": lambda: lane("claude/m"), "a session registers": lambda: session("a-session", "claude/n"),
              "a session takes a lane's name": lambda: session("claude/z", "claude/z"), "all go stale": stale, "release": release,
              "deploy": lambda: deploy("claude/n"), "detached deploy": lambda: deploy("")}
    start, then = (("n claims or renews",), 4) if work_tree == POOL else ((), 3)
    for order in (start + rest for rest in itertools.product(events, repeat=then)):
        user, last, ready = 0, None, 0
        data.clear(), state.clear(), asked.clear()
        data["lanes"] = {}
        for event in (*order, "deploy"):
            events[event]()


@pytest.mark.parametrize("written, refreshed", [(-3600, True), (60, False)])
def test_an_install_without_a_state_is_the_lanes_only_when_it_was_written_since_the_hand_out(tmp_path, registry, written, refreshed):
    """Review of 46859615: wt-pool-23 had one from a deploy of the lane before. A lane on an older branch writes one itself and rebases later."""
    install = tree(tmp_path / "wt-pool-22", {".deployed_manifest.csv": b"m"})
    registry(POOL, "one")
    os.utime(install / ".deployed_manifest.csv", (time.time() + written,) * 2)
    assert si.hand_over(install, "", run=lambda argv, **_: subprocess.CompletedProcess(argv, 0)) == refreshed


@pytest.mark.parametrize("old_root", paths.OLD_SCRATCH_ROOTS)
def test_a_pool_tree_on_an_old_drive_has_its_hand_outs_too(tmp_path, registry, old_root):
    install = tree(tmp_path / "wt-pool-14", {".deployed_manifest.csv": b"m"})
    left = tree(tmp_path / "left", {"wt-pool-14/20260101-000000/a.sav": b"s"})
    registry(old_root + "/wt-pool-14", "one")
    si.claim(install, "", si.hand_out_of(install), {})
    si.purge_left(left)
    assert si.read_state(install)["for"] == "one" and (left / "wt-pool-14/20260101-000000/a.sav").exists()
    lane_registry.release_worktree(ROOT, old_root + "/wt-pool-14")
    registry(old_root + "/wt-pool-14", "two")
    assert si.hand_over(install, "", run=lambda argv, **_: subprocess.CompletedProcess(argv, 0))


@pytest.mark.parametrize("registry_text", [None, "{", '{"lanes": {}, "hand_outs": {"wt-pool-22": {"name": "x"}}}'])
def test_without_a_readable_number_nothing_is_changed(tmp_path, monkeypatch, registry_text):
    """Reviews of 50e9c9dc and 50a600ce: a state written while nobody could say whose it was made the lane, or the next one, somebody else."""
    install = tree(tmp_path / "wt-pool-22", {".deployed_manifest.csv": b"m", "mc2_a.exe": b"A"})
    store, waits, before = tmp_path / "registry.json", [], None
    store.unlink() if registry_text is None else store.write_text(registry_text, encoding="utf-8")
    before = content(install)
    with pytest.raises(SystemExit, match="whose it is"):
        si.hand_over(install, "claude/x", run=None, pause=waits.append)
    assert content(install) == before and waits == [si.REGISTRY_WAIT_S] * (si.REGISTRY_TRIES - 1)
    assert not si.hand_over(install, "", run=None, pause=lambda s: store.write_text('{"lanes": {}}'))      # back after a moment
    (install / si.STATE).write_text("{", encoding="utf-8")
    with pytest.raises(SystemExit, match="cannot be read"):
        si.hand_over(install, "claude/x", run=None)


@nt_only
def test_a_hand_out_during_a_refresh_is_another_user(place, registry, monkeypatch):
    registry(SLOT, "one")
    place("lane-1")
    walk = si.walk
    monkeypatch.setattr(si, "walk", lambda *a: registry(SLOT, "two") and walk(*a))
    place("lane-1")
    monkeypatch.setattr(si, "walk", walk)
    assert si.read_state(place.path)["for"] == "one"
    assert si.hand_over(place.path, "", run=lambda argv, **_: subprocess.CompletedProcess(argv, 0))


def test_the_registry_is_found_without_git(tmp_path, monkeypatch):
    """Review of da4e8cba: git that did not answer in time left a private registry in the tree."""
    monkeypatch.delenv("MC2_LANE_REGISTRY_PATH")
    monkeypatch.setattr(lane_registry.console_child, "run_console", lambda *a, **k: pytest.fail("git was started"))
    main = tree(tmp_path / "main", {".git/HEAD": b"ref: refs/heads/main\n", ".git/worktrees/w/commondir": b"../..\n"})
    work = tree(tmp_path / "wt-pool-22", {".git": f"gitdir: {(main / '.git/worktrees/w').as_posix()}\n".encode(), ".claude/lane_registry.json": b"{}", "sub/a": b""})
    for start in (main, work, work / "sub"):
        assert lane_registry.store_path(start) == main / ".claude/lane_registry.json"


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
    (tmp_path / "registry.json").write_text('{"lanes": {}}', encoding="utf-8")
    registry(POOL, "there")
    lane_registry.release_lane(ROOT, "there")                                                   # its claim is gone, its hand-out was not given back
    registry(paths.SCRATCH_ROOT + "/wt-pool-23", "ended")
    lane_registry.release_worktree(ROOT, paths.SCRATCH_ROOT + "/wt-pool-23")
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
    registry(SLOT, "claude/claimed")
    for name, who in (("pc-lane-06", "claude/claimed"), ("pc-lane-07", None)):
        assert iso.main(["--from", str(d), "--to", str(d.parent / name)]) == 0
        assert si.read_state(d.parent / name).get("for") == who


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


def test_a_tree_without_a_number_works_as_before_the_standing_installs(tmp_path, monkeypatch, judged):
    """Reviews of b9f3aa45, 58405e28 and 0f483a50: three ways in which a lane without a number got the install of the last one. It never gets it now."""
    monkeypatch.setattr(pc_run, "lane_install_root", lambda *a: tmp_path)
    monkeypatch.setattr(pc_run, "LANE_INSTALL_ROOTS", (str(tmp_path),))
    for work_tree, name in ((SLOT, "pc-lane-06"), (POOL, "wt-pool-22")):
        lane_registry.register_lane(ROOT, "claude/b", worktree=work_tree)
        lane_registry.register_lane(ROOT, "claude/a", worktree=work_tree)
        assert lane_registry.hand_out(ROOT, "claude/a", work_tree) is None and lane_registry.hand_out(ROOT, "claude/b", work_tree) is None      # both from before
        assert pc_run.lane_install("a", work_tree) == tmp_path / "a"
        install = tree(tmp_path / name, {".deployed_manifest.csv": b"m"})
        with pytest.raises(SystemExit, match="handed out again"):
            si.hand_over(install, "claude/a", run=None)
        si.finish(install, "claude/a", {}, si.hand_out_of(install))
        assert si.read_state(install) == {}                                                   # so the first lane with a number refreshes it
    assert pc_run.lane_install("wt-pool-22", POOL) == tmp_path / "wt-pool-22" and not si.hand_over(install, "", run=None)      # detached: its folder's, as on main
    branch = tree(tmp_path / "wt-pool-22", {".git/HEAD": b"ref: refs/heads/claude/my-item\n"})
    detached = tree(tmp_path / "x/wt-pool-22", {".git/HEAD": b"a" * 40})
    assert judged[0]("my-item", branch) is None and "or" not in judged[0]("wt-pool-22", branch).split("named ")[1].split(",")[0]
    assert judged[0]("wt-pool-22", detached) is None and "my-item" in judged[0]("wt-pool-22", branch)


def test_rows_run_in_the_install_of_the_place(tmp_path, monkeypatch, registry):
    registry("A:/Games/mc2-slot03", "one"), registry("D:/mc2-tmp/wt-pool-22", "two")
    monkeypatch.setattr(pc_run, "lane_install_root", lambda *a: tmp_path)
    monkeypatch.setattr(pc_run, "LANE_INSTALL_ROOTS", (str(tmp_path),))
    assert pc_run.lane_install("my-item", "A:/Games/mc2-slot03") == tmp_path / "pc-lane-03"
    assert pc_run.lane_install("my-item", "D:/mc2-tmp/wt-pool-22") == tmp_path / "wt-pool-22"
    assert pc_run.lane_install("my-item", "A:/Games/mc2-maintools") == tmp_path / "my-item"
    tree(tmp_path / "my-item", {".deployed_manifest.csv": b"m"})                              # a lane that began before 12-23 keeps what it has
    assert pc_run.lane_install("my-item", "A:/Games/mc2-slot03") == tmp_path / "my-item"
